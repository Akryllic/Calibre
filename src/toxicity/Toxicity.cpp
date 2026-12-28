#include "PCH.h"
#include "Toxicity.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "AlchemyPerkGraph.h"
#include "CoreForms.h"
#include "Settings.h"
#include "ToxicityHud.h"
#include "ToxicityMath.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t MAX_ACTIVE_DECOCTIONS = 16u;
    constexpr std::size_t MAX_POTION_EFFECTS = 64u;
    constexpr float MAX_TOXICITY_DT = 0.25f;

    RE::BGSKeyword* g_vendorItemDrink{ nullptr };

    std::atomic_flag g_toxLock = ATOMIC_FLAG_INIT;
    std::array<RE::FormID, MAX_ACTIVE_DECOCTIONS> g_decoctionForms{};
    std::atomic<std::uint32_t> g_decoctionCount{ 0 };
    std::atomic<float> g_decayingToxicity{ 0.0f };
    std::atomic<float> g_reservedToxicity{ 0.0f };
    std::atomic<float> g_cachedSafeThresholdPct{ 50.0f };
    std::atomic<float> g_cachedSafeThresholdPts{ 50.0f };
    std::atomic<float> g_cachedMaxToxicity{ 100.0f };
    std::atomic<float> g_cachedDecayPerSec{ 0.55f };
    std::atomic_bool g_overdoseActive{ false };
    // Fast idle short-circuit flag so TickPlayerFromRegenHook executes a single relaxed load when TotalToxicity == 0.
    std::atomic_bool g_hasActiveToxicity{ false };
    std::atomic<std::uint64_t> g_lastDrinkMs{ 0u };

    std::atomic<float> g_sleepWaitStartHours{ -1.0f };

    struct ScopedSpinLock
    {
        std::atomic_flag& flag;

        explicit ScopedSpinLock(std::atomic_flag& a_flag) noexcept : flag(a_flag)
        {
            while (flag.test_and_set(std::memory_order_acquire)) {
                flag.wait(true, std::memory_order_relaxed);
            }
        }

        ~ScopedSpinLock() noexcept
        {
            flag.clear(std::memory_order_release);
            flag.notify_one();
        }
    };

    [[nodiscard]] ToxicityMath::EffectiveToxicityParams EvaluatePlayerParams(
        const RE::Actor* a_player,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        const auto perks = AlchemyPerkGraph::ReadCachedState();
        const float avgThresh = CoreForms::GetToxicityThresholdBonus(a_player);
        const float avgMax = CoreForms::GetToxicityMaxBonus(a_player);
        const float avgDecay = CoreForms::GetToxicityDecayMultBonus(a_player);
        const bool inCombat = a_player && a_player->IsInCombat();

        const auto params = ToxicityMath::ComputeEffectiveToxicityParams(
            a_tuning.autoScaleFromAlchemyPerks, perks.rankRatio, perks.alchemySkill,
            a_tuning.baseMaxToxicity, a_tuning.perkMaxToxicityBonus,
            a_tuning.baseSafeThresholdPct, a_tuning.perkSafeThresholdBonusPct, a_tuning.safeThresholdHardCapPct,
            a_tuning.baseDecayPerSec, a_tuning.outOfCombatDecayMult, a_tuning.skillMaxDecayBonusMult,
            avgThresh, avgMax, avgDecay, inCombat);

        g_cachedSafeThresholdPct.store(params.effectiveSafeThresholdPct, std::memory_order_relaxed);
        g_cachedSafeThresholdPts.store(params.effectiveSafeThresholdPoints, std::memory_order_relaxed);
        g_cachedMaxToxicity.store(params.effectiveMaxToxicity, std::memory_order_relaxed);
        g_cachedDecayPerSec.store(params.effectiveDecayPerSec, std::memory_order_relaxed);
        return params;
    }

    [[nodiscard]] bool IsBeneficialCombatEffect(const RE::EffectSetting* a_base) noexcept
    {
        if (!a_base || a_base->IsHostile() || a_base->IsDetrimental()) {
            return false;
        }
        using Arch = RE::EffectArchetypes::ArchetypeID;
        const auto arch = a_base->GetArchetype();
        if (arch == Arch::kCureDisease) {
            return false;
        }
        return arch == Arch::kValueModifier ||
               arch == Arch::kPeakValueModifier ||
               arch == Arch::kDualValueModifier ||
               arch == Arch::kInvisibility ||
               arch == Arch::kEtherealize ||
               arch == Arch::kCureParalysis ||
               arch == Arch::kAbsorb;
    }

    [[nodiscard]] bool HasDecoctionLocked(RE::FormID a_formID) noexcept
    {
        const std::uint32_t count = g_decoctionCount.load(std::memory_order_relaxed);
        for (std::uint32_t i = 0; i < count && i < MAX_ACTIVE_DECOCTIONS; ++i) {
            if (g_decoctionForms[i] == a_formID) {
                return true;
            }
        }
        return false;
    }

    void SyncToxicityFlagsLocked(const ToxicityMath::EffectiveToxicityParams& a_params, float a_decoctionCost) noexcept
    {
        const std::uint32_t count = g_decoctionCount.load(std::memory_order_relaxed);
        const float reserved = std::min(
            a_params.effectiveMaxToxicity,
            static_cast<float>(count) * std::max(0.0f, a_decoctionCost));
        float decaying = g_decayingToxicity.load(std::memory_order_relaxed);
        if (!std::isfinite(decaying) || decaying < 0.0f) {
            decaying = 0.0f;
        }
        decaying = std::min(decaying, std::max(0.0f, a_params.effectiveMaxToxicity - reserved));
        if (decaying < 1e-4f) {
            decaying = 0.0f;
        }

        const float total = reserved + decaying;
        g_reservedToxicity.store(reserved, std::memory_order_release);
        g_decayingToxicity.store(decaying, std::memory_order_release);
        g_overdoseActive.store(total > a_params.effectiveSafeThresholdPoints, std::memory_order_release);
        g_hasActiveToxicity.store(total > 0.0f, std::memory_order_release);
    }

    void StampSleepWaitStartNow() noexcept
    {
        if (const auto* cal = RE::Calendar::GetSingleton()) {
            const float hrs = cal->GetHoursPassed();
            if (std::isfinite(hrs) && hrs >= 0.0f) {
                g_sleepWaitStartHours.store(hrs, std::memory_order_release);
            }
        }
    }

    void FlushSleepOrWaitStop() noexcept
    {
        const float startHrs = g_sleepWaitStartHours.exchange(-1.0f, std::memory_order_acq_rel);
        if (startHrs < 0.0f) {
            return;
        }
        const auto* cal = RE::Calendar::GetSingleton();
        if (!cal) {
            return;
        }
        const float nowHrs = cal->GetHoursPassed();
        if (!std::isfinite(nowHrs) || nowHrs <= startHrs) {
            return;
        }
        const float elapsedHours = nowHrs - startHrs;
        const auto tuning = Settings::Snapshot();
        const auto* player = RE::PlayerCharacter::GetSingleton();
        const auto params = EvaluatePlayerParams(player, tuning);

        {
            ScopedSpinLock guard(g_toxLock);
            const float curDecaying = g_decayingToxicity.load(std::memory_order_relaxed);
            const float nextDecaying = ToxicityMath::ComputeDecayingAfterSleepHours(curDecaying, elapsedHours);
            g_decayingToxicity.store(nextDecaying, std::memory_order_relaxed);
            SyncToxicityFlagsLocked(params, tuning.decoctionReservedToxicity);
        }

        CoreForms::SyncToxicityOverdoseSpellOnMainThread(
            RE::PlayerCharacter::GetSingleton(),
            tuning.enabled && tuning.toxicityEnabled && g_overdoseActive.load(std::memory_order_acquire));
        ToxicityHud::SyncOnMainThread();
        Toxicity::RefreshPlayerPreviewOnMainThread();
    }

    // Tracks exact elapsed game hours across both sleep and wait sessions without arming on cancelled SleepWaitMenu opens (CommonLibSSE-NG/include/RE/S/ScriptEventSourceHolder.h:55,68,108-119).
    class SleepWaitEventSink final :
        public RE::BSTEventSink<RE::TESSleepStartEvent>,
        public RE::BSTEventSink<RE::TESWaitStartEvent>,
        public RE::BSTEventSink<RE::TESSleepStopEvent>,
        public RE::BSTEventSink<RE::TESWaitStopEvent>
    {
    public:
        static SleepWaitEventSink* GetSingleton() noexcept
        {
            static SleepWaitEventSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESSleepStartEvent*,
            RE::BSTEventSource<RE::TESSleepStartEvent>*) override
        {
            StampSleepWaitStartNow();
            return RE::BSEventNotifyControl::kContinue;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESWaitStartEvent*,
            RE::BSTEventSource<RE::TESWaitStartEvent>*) override
        {
            StampSleepWaitStartNow();
            return RE::BSEventNotifyControl::kContinue;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESSleepStopEvent*,
            RE::BSTEventSource<RE::TESSleepStopEvent>*) override
        {
            FlushSleepOrWaitStop();
            return RE::BSEventNotifyControl::kContinue;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESWaitStopEvent*,
            RE::BSTEventSource<RE::TESWaitStopEvent>*) override
        {
            FlushSleepOrWaitStop();
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // V12: hooks VTABLE_PlayerCharacter[0] DrinkPotion at SE/AE slot 0x10F and VR slot 0x111 (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2231, CommonLibSSE-NG/include/RE/P/PlayerCharacter.h:808).
    struct PlayerDrinkPotionHook
    {
        static bool thunk(RE::PlayerCharacter* a_this, RE::AlchemyItem* a_potion, RE::ExtraDataList* a_extraList)
        {
            if (!a_this || !a_potion || !Settings::IsActive()) {
                return func(a_this, a_potion, a_extraList);
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.toxicityEnabled || CoreForms::IsActorExempt(a_this)) {
                return func(a_this, a_potion, a_extraList);
            }

            AlchemyPerkGraph::RefreshPlayerState();
            const auto kind = Toxicity::ClassifyPotion(a_potion);
            if (kind == Toxicity::PotionKind::kExempt) {
                return func(a_this, a_potion, a_extraList);
            }

            const auto params = EvaluatePlayerParams(a_this, tuning);
            const RE::FormID potionID = a_potion->GetFormID();

            float incomingLoad = 0.0f;
            {
                ScopedSpinLock guard(g_toxLock);
                const float curTotal =
                    g_reservedToxicity.load(std::memory_order_relaxed) +
                    g_decayingToxicity.load(std::memory_order_relaxed);
                if (kind == Toxicity::PotionKind::kDecoction) {
                    incomingLoad = HasDecoctionLocked(potionID) ? 0.0f : tuning.decoctionReservedToxicity;
                } else {
                    incomingLoad = tuning.combatPotionToxicity;
                }

                if (tuning.blockDrinkAtMaxToxicity &&
                    incomingLoad > 0.0f &&
                    (curTotal + incomingLoad) > (params.effectiveMaxToxicity + 1e-3f)) {
                    RE::SendHUDMessage::ShowHUDMessage("Toxicity is too high to consume another potion.");
                    return false;
                }
            }

            const bool consumed = func(a_this, a_potion, a_extraList);
            if (!consumed) {
                return false;
            }

            {
                ScopedSpinLock guard(g_toxLock);
                if (kind == Toxicity::PotionKind::kDecoction) {
                    if (potionID != 0 && !HasDecoctionLocked(potionID)) {
                        const std::uint32_t count = g_decoctionCount.load(std::memory_order_relaxed);
                        if (count < MAX_ACTIVE_DECOCTIONS) {
                            g_decoctionForms[count] = potionID;
                            g_decoctionCount.store(count + 1u, std::memory_order_release);
                        }
                    }
                } else {
                    const float prev = g_decayingToxicity.load(std::memory_order_relaxed);
                    g_decayingToxicity.store(prev + tuning.combatPotionToxicity, std::memory_order_relaxed);
                }
                SyncToxicityFlagsLocked(params, tuning.decoctionReservedToxicity);
            }
            if (incomingLoad > 0.0f) {
                g_lastDrinkMs.store(Util::NowMs(), std::memory_order_release);
            }

            CoreForms::SyncToxicityOverdoseSpellOnMainThread(
                a_this,
                g_overdoseActive.load(std::memory_order_acquire));
            ToxicityHud::SyncOnMainThread();
            Toxicity::RefreshPlayerPreviewOnMainThread();
            return true;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V13: hooks VTABLE_PlayerCharacter[4] slot 0x09 MagicTarget::EffectRemoved (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2231, CommonLibSSE-NG/include/RE/M/MagicTarget.h:130).
    struct PlayerEffectRemovedHook
    {
        static void thunk(RE::MagicTarget* a_this, RE::ActiveEffect* a_effect)
        {
            const RE::FormID removedSpellID = (a_effect && a_effect->spell) ? a_effect->spell->GetFormID() : 0u;
            func(a_this, a_effect);

            if (removedSpellID == 0u || g_decoctionCount.load(std::memory_order_acquire) == 0u) {
                return;
            }

            bool matchedReserved = false;
            {
                ScopedSpinLock guard(g_toxLock);
                matchedReserved = HasDecoctionLocked(removedSpellID);
            }
            if (!matchedReserved || !a_this) {
                return;
            }

            bool stillActiveOnPlayer = false;
            a_this->VisitActiveEffects([&](RE::ActiveEffect* a_cur) {
                if (!a_cur || a_cur == a_effect || !a_cur->spell) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (a_cur->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (a_cur->duration > 0.0f && a_cur->elapsedSeconds >= a_cur->duration) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (a_cur->spell->GetFormID() == removedSpellID) {
                    stillActiveOnPlayer = true;
                    return RE::BSContainer::ForEachResult::kStop;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });

            if (stillActiveOnPlayer) {
                return;
            }

            const auto tuning = Settings::Snapshot();
            auto* player = a_this->GetTargetAsActor();
            const auto params = EvaluatePlayerParams(player, tuning);

            {
                ScopedSpinLock guard(g_toxLock);
                const std::uint32_t count = g_decoctionCount.load(std::memory_order_relaxed);
                for (std::uint32_t i = 0; i < count && i < MAX_ACTIVE_DECOCTIONS; ++i) {
                    if (g_decoctionForms[i] == removedSpellID) {
                        for (std::uint32_t j = i + 1u; j < count && j < MAX_ACTIVE_DECOCTIONS; ++j) {
                            g_decoctionForms[j - 1u] = g_decoctionForms[j];
                        }
                        g_decoctionForms[count - 1u] = 0u;
                        g_decoctionCount.store(count - 1u, std::memory_order_release);
                        break;
                    }
                }
                SyncToxicityFlagsLocked(params, tuning.decoctionReservedToxicity);
            }

            CoreForms::SyncToxicityOverdoseSpellOnMainThread(
                player,
                tuning.enabled && tuning.toxicityEnabled && g_overdoseActive.load(std::memory_order_acquire));
            ToxicityHud::SyncOnMainThread();
            Toxicity::RefreshPlayerPreviewOnMainThread();
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Toxicity
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> pcVtbl{ RE::VTABLE_PlayerCharacter[0] };
        const auto drinkSlot = REL::Relocate<std::size_t>(0x10F, 0x10F, 0x111);
        PlayerDrinkPotionHook::func = pcVtbl.write_vfunc(drinkSlot, &PlayerDrinkPotionHook::thunk);
        logger::info("Hooks: installed V12 PlayerCharacter::DrinkPotion Toxicity hook at slot 0x{:X}.", drinkSlot);

        REL::Relocation<std::uintptr_t> pcMagicVtbl{ RE::VTABLE_PlayerCharacter[4] };
        PlayerEffectRemovedHook::func = pcMagicVtbl.write_vfunc(0x09, &PlayerEffectRemovedHook::thunk);
        logger::info("Hooks: installed V13 PlayerCharacter::EffectRemoved Decoction release hook.");
    }

    void LoadForms()
    {
        g_vendorItemDrink = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("VendorItemDrink");
    }

    void RegisterSinks()
    {
        auto* sink = SleepWaitEventSink::GetSingleton();
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESSleepStartEvent>(sink);
            holder->AddEventSink<RE::TESWaitStartEvent>(sink);
            holder->AddEventSink<RE::TESSleepStopEvent>(sink);
            holder->AddEventSink<RE::TESWaitStopEvent>(sink);
        }
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_toxLock);
        g_decoctionForms.fill(0u);
        g_decoctionCount.store(0u, std::memory_order_release);
        g_decayingToxicity.store(0.0f, std::memory_order_release);
        g_reservedToxicity.store(0.0f, std::memory_order_release);
        g_overdoseActive.store(false, std::memory_order_release);
        g_hasActiveToxicity.store(false, std::memory_order_release);
        g_lastDrinkMs.store(0u, std::memory_order_release);
        g_sleepWaitStartHours.store(-1.0f, std::memory_order_release);
    }

    void ReconcileActiveDecoctionsOnLoad()
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        auto* magicTarget = player ? player->AsMagicTarget() : nullptr;
        const auto tuning = Settings::Snapshot();

        std::array<RE::FormID, MAX_ACTIVE_DECOCTIONS> activeIds{};
        std::uint32_t foundCount = 0u;

        if (magicTarget && tuning.enabled && tuning.toxicityEnabled) {
            magicTarget->VisitActiveEffects([&](RE::ActiveEffect* a_eff) {
                if (!a_eff || !a_eff->spell || a_eff->flags.any(RE::ActiveEffect::Flag::kDispelled)) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                if (a_eff->duration > 0.0f && a_eff->elapsedSeconds >= a_eff->duration) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                const auto* alch = a_eff->spell->As<RE::AlchemyItem>();
                if (!alch || ClassifyPotion(alch) != PotionKind::kDecoction) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                const RE::FormID fid = alch->GetFormID();
                if (fid == 0u) {
                    return RE::BSContainer::ForEachResult::kContinue;
                }
                for (std::uint32_t i = 0; i < foundCount; ++i) {
                    if (activeIds[i] == fid) {
                        return RE::BSContainer::ForEachResult::kContinue;
                    }
                }
                if (foundCount < MAX_ACTIVE_DECOCTIONS) {
                    activeIds[foundCount++] = fid;
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
        }

        const auto params = EvaluatePlayerParams(player, tuning);
        {
            ScopedSpinLock guard(g_toxLock);
            g_decoctionForms = activeIds;
            g_decoctionCount.store(foundCount, std::memory_order_release);
            g_decayingToxicity.store(0.0f, std::memory_order_relaxed);
            SyncToxicityFlagsLocked(params, tuning.decoctionReservedToxicity);
        }

        CoreForms::SyncToxicityOverdoseSpellOnMainThread(
            player,
            tuning.enabled && tuning.toxicityEnabled && g_overdoseActive.load(std::memory_order_acquire));
        ToxicityHud::SyncOnMainThread();
        RefreshPlayerPreviewOnMainThread();
    }

    PotionKind ClassifyPotion(const RE::AlchemyItem* a_potion) noexcept
    {
        // Explicit CalibreTox_Exempt keyword or exact ALCH exclusion wins first, then explicit Decoction and Combat Potion lists before IsPoison/IsFood (CommonLibSSE-NG/include/RE/A/AlchemyItem.h:71-73).
        if (!a_potion || CoreForms::IsToxicityExempt(a_potion) || CoreForms::IsToxicityExactExcluded(a_potion)) {
            return PotionKind::kExempt;
        }
        if (CoreForms::IsToxicityDecoction(a_potion) || CoreForms::IsToxicityIncludedDecoction(a_potion)) {
            return PotionKind::kDecoction;
        }
        if (CoreForms::IsToxicityCombatPotion(a_potion) || CoreForms::IsToxicityIncludedPotion(a_potion)) {
            return PotionKind::kCombatPotion;
        }
        if (CoreForms::IsToxicityKeywordExcluded(a_potion) || a_potion->IsPoison() || a_potion->IsFood()) {
            return PotionKind::kExempt;
        }

        bool hasCureDisease = false;
        bool hasBeneficialCombat = false;
        std::size_t inspected = 0u;
        for (const auto* eff : a_potion->effects) {
            if (++inspected > MAX_POTION_EFFECTS) {
                break;
            }
            if (!eff || !eff->baseEffect) {
                continue;
            }
            if (eff->baseEffect->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kCureDisease) {
                hasCureDisease = true;
            } else if (IsBeneficialCombatEffect(eff->baseEffect)) {
                hasBeneficialCombat = true;
            }
        }

        if (hasCureDisease && !hasBeneficialCombat) {
            return PotionKind::kExempt;
        }

        const bool isDrinkOrAddictive =
            (g_vendorItemDrink && a_potion->HasKeyword(g_vendorItemDrink)) ||
            (a_potion->data.addictionItem != nullptr);
        if (isDrinkOrAddictive && !hasBeneficialCombat) {
            return PotionKind::kExempt;
        }

        if (a_potion->IsMedicine() || hasBeneficialCombat) {
            return PotionKind::kCombatPotion;
        }
        return PotionKind::kExempt;
    }

    bool HasActiveToxicity() noexcept { return g_hasActiveToxicity.load(std::memory_order_acquire); }
    bool IsOverdosed() noexcept { return g_overdoseActive.load(std::memory_order_acquire); }
    std::uint64_t LastDrinkMs() noexcept { return g_lastDrinkMs.load(std::memory_order_acquire); }

    void TickPlayerFromRegenHook(RE::Actor* a_player, float a_delta, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!g_hasActiveToxicity.load(std::memory_order_relaxed) && !CoreForms::IsToxicityOverdoseSpellApplied()) {
            return;
        }
        if (!a_player || !std::isfinite(a_delta) || a_delta <= 0.0f) {
            return;
        }

        if (!a_tuning.enabled || !a_tuning.toxicityEnabled || CoreForms::IsActorExempt(a_player)) {
            ResetTransientState();
            CoreForms::TeardownToxicityOverdoseSpellOnMainThread();
            ToxicityHud::SyncOnMainThread();
            return;
        }

        const float dt = std::min(a_delta, MAX_TOXICITY_DT);
        const auto params = EvaluatePlayerParams(a_player, a_tuning);
        float totalTox = 0.0f;
        bool nowOverdosed = false;

        {
            ScopedSpinLock guard(g_toxLock);
            const float curDecaying = g_decayingToxicity.load(std::memory_order_relaxed);
            if (curDecaying > 0.0f) {
                const float nextDecaying = std::max(0.0f, curDecaying - params.effectiveDecayPerSec * dt);
                g_decayingToxicity.store(nextDecaying, std::memory_order_relaxed);
            }
            SyncToxicityFlagsLocked(params, a_tuning.decoctionReservedToxicity);
            totalTox = g_reservedToxicity.load(std::memory_order_relaxed) +
                       g_decayingToxicity.load(std::memory_order_relaxed);
            nowOverdosed = g_overdoseActive.load(std::memory_order_relaxed);
        }

        if (nowOverdosed && !a_player->IsDead() && a_tuning.overdoseDrainPctPerSec > 0.0f) {
            const float maxHp = Util::GetActorValueMaxSafe(a_player, RE::ActorValue::kHealth);
            const float curHp = Util::GetActorValueSafe(a_player, RE::ActorValue::kHealth);
            const float drain = ToxicityMath::ComputeOverdoseVitalityDrain(
                totalTox, params.effectiveSafeThresholdPoints, curHp, maxHp,
                a_tuning.overdoseDrainPctPerSec, dt, a_tuning.overdoseCanKill);
            if (drain > 0.0f) {
                if (a_tuning.overdoseCanKill) {
                    (void)a_player->DoDamage(drain, nullptr, true);
                } else if (auto* owner = a_player->AsActorValueOwner()) {
                    owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth, -drain);
                }
            }
        }

        CoreForms::SyncToxicityOverdoseSpellOnMainThread(a_player, nowOverdosed);
        ToxicityHud::SyncOnMainThread();
    }

    void QueryPlayerState(CalibreToxicityState& a_outState) noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool active = tuning.enabled && tuning.toxicityEnabled;
        const auto perks = AlchemyPerkGraph::ReadCachedState();

        a_outState.toxicityActive = active;
        a_outState.overdoseActive = active && g_overdoseActive.load(std::memory_order_acquire);
        a_outState.decayingToxicity = active ? g_decayingToxicity.load(std::memory_order_acquire) : 0.0f;
        a_outState.reservedToxicity = active ? g_reservedToxicity.load(std::memory_order_acquire) : 0.0f;
        a_outState.effectiveSafeThreshold = g_cachedSafeThresholdPts.load(std::memory_order_acquire);
        a_outState.effectiveMaxToxicity = g_cachedMaxToxicity.load(std::memory_order_acquire);
        a_outState.alchemyPerkRatio = perks.rankRatio;
    }

    void RefreshPlayerPreviewOnMainThread()
    {
        PlayerToxicityPreview snap{};
        const auto tuning = Settings::Snapshot();
        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);

        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                AlchemyPerkGraph::RefreshPlayerState();
                const auto params = EvaluatePlayerParams(player, tuning);
                {
                    ScopedSpinLock guard(g_toxLock);
                    SyncToxicityFlagsLocked(params, tuning.decoctionReservedToxicity);
                }
                const auto perks = AlchemyPerkGraph::ReadCachedState();
                snap.valid = true;
                snap.ownedAlchemyRanks = perks.ownedRanks;
                snap.totalAlchemyRanks = perks.totalRanks;
                snap.activeDecoctionCount = g_decoctionCount.load(std::memory_order_acquire);
                snap.alchemySkill = perks.alchemySkill;
                snap.effectiveSafeThresholdPct = params.effectiveSafeThresholdPct;
                snap.effectiveDecayPerSec = params.effectiveDecayPerSec;
                snap.state.apiVersion = CALIBRE_API_VERSION;
                QueryPlayerState(snap.state);
            }
        } else {
            const auto params = EvaluatePlayerParams(nullptr, tuning);
            snap.effectiveSafeThresholdPct = params.effectiveSafeThresholdPct;
            snap.effectiveDecayPerSec = params.effectiveDecayPerSec;
            snap.state.apiVersion = CALIBRE_API_VERSION;
            QueryPlayerState(snap.state);
        }

        ToxicityHud::WritePlayerPreview(snap);
        if (snap.valid) {
            ToxicityHud::SyncOnMainThread();
        }
    }

    PlayerToxicityPreview ReadPlayerPreview() noexcept { return ToxicityHud::ReadPlayerPreview(); }
}
