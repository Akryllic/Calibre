#include "PCH.h"
#include "SpellStamina.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "ActorScope.h"
#include "Settings.h"
#include "SpellStaminaMath.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::uint64_t PRE_CAST_PROJECTILE_TTL_MS = 4000u;
    constexpr std::uint64_t STAMINA_DENY_TOAST_COOLDOWN_MS = 400u;
    constexpr std::uint32_t MAX_SPELL_EFFECTS_SCAN = 64u;
    constexpr float COST_EPSILON = 1.0e-3f;
    constexpr float REMAINDER_DRAIN_EPSILON = 0.05f;
    constexpr const char* STAMINA_DENY_MESSAGE = "You do not have enough Stamina";

    static_assert(offsetof(RE::ActiveEffect, duration) == 0x74);
    static_assert(offsetof(RE::ActiveEffect, magnitude) == 0x78);
    static_assert(offsetof(RE::ActorMagicCaster, actor) == 0xB8);
    static_assert(offsetof(RE::ActorMagicCaster, costCharged) == 0xF0);
    static_assert(offsetof(RE::ActorMagicCaster, castingSource) == 0xF4);
    static_assert(offsetof(RE::ActorMagicCaster, flags) == 0xF8);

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

    // Per-hand charge and scaling state for the player only (0 = kLeftHand, 1 = kRightHand).
    struct PlayerHandState
    {
        RE::FormID spellID{ 0u };
        float staminaCharged{ 0.0f };
        float preChargeStaminaRatio{ -1.0f };
        bool dualCastLatched{ false };
        bool skipCheckLatched{ false };
    };

    struct PlayerProjectileSnapshot
    {
        RE::FormID spellID{ 0u };
        float preChargeStaminaRatio{ -1.0f };
        std::uint64_t expireMs{ 0u };
    };

    std::array<PlayerHandState, 2> g_playerHands{};
    std::array<PlayerProjectileSnapshot, 2> g_lastProjectiles{};
    std::atomic_flag g_stateLock = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> g_lastStaminaDenyMs{ 0u };
    std::atomic<RE::Setting*> g_dualCastCostBase{ nullptr };
    std::atomic<RE::Setting*> g_dualCastCostMult{ nullptr };

    [[nodiscard]] bool IsEligibleHandSource(RE::MagicSystem::CastingSource a_source) noexcept
    {
        return a_source == RE::MagicSystem::CastingSource::kLeftHand ||
               a_source == RE::MagicSystem::CastingSource::kRightHand;
    }

    [[nodiscard]] std::size_t HandIndex(RE::MagicSystem::CastingSource a_source) noexcept
    {
        return a_source == RE::MagicSystem::CastingSource::kRightHand ? 1u : 0u;
    }

    [[nodiscard]] bool IsWardSpell(const RE::MagicItem* a_spell) noexcept
    {
        if (!a_spell) {
            return false;
        }
        const auto count = std::min<std::uint32_t>(a_spell->effects.size(), MAX_SPELL_EFFECTS_SCAN);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto* base = a_spell->effects[i] ? a_spell->effects[i]->baseEffect : nullptr;
            if (base && (base->GetArchetype() == RE::EffectArchetypes::ArchetypeID::kAccumulateMagnitude ||
                         base->data.primaryAV == RE::ActorValue::kWardPower ||
                         base->data.secondaryAV == RE::ActorValue::kWardPower)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsEligibleCostSpell(const RE::MagicItem* a_spell) noexcept
    {
        if (!a_spell || a_spell->GetFormType() != RE::FormType::Spell ||
            a_spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell || a_spell->IsFood()) {
            return false;
        }
        const auto ct = a_spell->GetCastingType();
        return (ct == RE::MagicSystem::CastingType::kFireAndForget ||
                ct == RE::MagicSystem::CastingType::kConcentration) && !IsWardSpell(a_spell);
    }

    [[nodiscard]] bool IsProjectileDeliverySpell(const RE::MagicItem* a_spell) noexcept
    {
        if (!a_spell) {
            return false;
        }
        const auto delivery = a_spell->GetDelivery();
        if (delivery == RE::MagicSystem::Delivery::kAimed) {
            return true;
        }
        if (delivery != RE::MagicSystem::Delivery::kTargetLocation) {
            return false;
        }
        const auto count = std::min<std::uint32_t>(a_spell->effects.size(), MAX_SPELL_EFFECTS_SCAN);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto* base = a_spell->effects[i] ? a_spell->effects[i]->baseEffect : nullptr;
            if (base && base->data.projectileBase != nullptr) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] float ReadDualCastCostBase() noexcept
    {
        if (const auto* setting = g_dualCastCostBase.load(std::memory_order_acquire)) {
            const float val = setting->GetFloat();
            if (std::isfinite(val)) {
                return val;
            }
        }
        return SpellStaminaMath::DEFAULT_DUAL_CAST_COST_BASE;
    }

    [[nodiscard]] float ReadDualCastCostMult() noexcept
    {
        if (const auto* setting = g_dualCastCostMult.load(std::memory_order_acquire)) {
            const float val = setting->GetFloat();
            if (std::isfinite(val) && val > 0.0f) {
                return val;
            }
        }
        return SpellStaminaMath::DEFAULT_DUAL_CAST_COST_MULT;
    }

    void NotifyInsufficientStamina() noexcept
    {
        const std::uint64_t nowMs = Util::NowMs();
        std::uint64_t prevMs = g_lastStaminaDenyMs.load(std::memory_order_relaxed);
        if (nowMs < prevMs + STAMINA_DENY_TOAST_COOLDOWN_MS) {
            return;
        }
        if (!g_lastStaminaDenyMs.compare_exchange_strong(prevMs, nowMs, std::memory_order_acq_rel)) {
            return;
        }
        // Flash Stamina meter via native HUDMenu::FlashMeter and show HUD toast (CommonLibSSE-NG/include/RE/H/HUDMenu.h:101).
        RE::HUDMenu::FlashMeter(RE::ActorValue::kStamina);
        RE::SendHUDMessage::ShowHUDMessage(STAMINA_DENY_MESSAGE);
    }

    [[nodiscard]] float ComputeRequiredSpellStamina(
        RE::Actor* a_player,
        const RE::MagicItem* a_spell,
        bool a_dualCast,
        float a_costMult) noexcept
    {
        // CalculateMagickaCost (11213/11321) includes H14 ExhaustedSpellCostMult; apply dual-cast scaling from kDataLoaded GMST pointers (CommonLibSSE-NG/src/RE/M/MagicFormulas.cpp:10-20).
        const float singleCost = a_spell->CalculateMagickaCost(a_player);
        const float effectiveCost = SpellStaminaMath::ComputeDualCastEffectiveCost(
            singleCost,
            a_dualCast,
            ReadDualCastCostBase(),
            ReadDualCastCostMult());
        return SpellStaminaMath::ComputeSpellStaminaDrain(effectiveCost, a_costMult);
    }

    // V19: hooks VTABLE_ActorMagicCaster[0] slot 0x0A CheckCast (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1862, CommonLibSSE-NG/include/RE/A/ActorMagicCaster.h:51).
    // Mirrors vanilla Magicka gating on player hand spells only so NPC mages with low Stamina are never blocked.
    struct ActorMagicCasterCheckCastHook
    {
        static bool thunk(
            RE::ActorMagicCaster* a_this,
            RE::MagicItem* a_spell,
            bool a_dualCast,
            float* a_effectStrength,
            RE::MagicSystem::CannotCastReason* a_reason,
            bool a_useBaseValueForCost)
        {
            const bool ok = func(a_this, a_spell, a_dualCast, a_effectStrength, a_reason, a_useBaseValueForCost);
            if (!ok || !a_this || !Settings::IsSpellStaminaCostActive()) {
                return ok;
            }
            if (a_this->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast) ||
                !IsEligibleHandSource(a_this->castingSource)) {
                return true;
            }

            RE::Actor* caster = a_this->GetCasterAsActor();
            if (!caster || !caster->IsPlayerRef() || !ActorScope::IsActionTaxEligible(caster)) {
                return true;
            }
            // God mode skips Stamina checks on player casts (CommonLibSSE-NG/include/RE/P/PlayerCharacter.h:867).
            if (RE::PlayerCharacter::IsGodMode()) {
                return true;
            }

            RE::MagicItem* spell = a_spell ? a_spell : a_this->currentSpell;
            if (!IsEligibleCostSpell(spell)) {
                return true;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.staminaEnabled || !tuning.spellStaminaCost || tuning.spellStaminaCostMult <= 0.0f) {
                return true;
            }

            const bool dualCast = (a_spell == nullptr) ? a_this->GetIsDualCasting() : a_dualCast;
            const float fullStaminaCost = ComputeRequiredSpellStamina(caster, spell, dualCast, tuning.spellStaminaCostMult);
            if (fullStaminaCost <= 0.0f) {
                return true;
            }

            const float curSp = a_useBaseValueForCost
                                    ? Util::GetActorValueMaxSafe(caster, RE::ActorValue::kStamina)
                                    : Util::GetActorValueSafe(caster, RE::ActorValue::kStamina);
            const auto state = a_this->state.get();
            const int stateInt = static_cast<int>(state);
            const auto castingType = spell->GetCastingType();

            bool enoughStamina = true;
            if (castingType == RE::MagicSystem::CastingType::kConcentration) {
                if (state == RE::MagicCaster::State::kNone ||
                    state == RE::MagicCaster::State::kUnk01 ||
                    state == RE::MagicCaster::State::kUnk04 ||
                    state == RE::MagicCaster::State::kCasting) {
                    enoughStamina = (curSp > 0.0f);
                }
            } else {
                if (stateInt < 2) {
                    enoughStamina = (curSp + COST_EPSILON >= fullStaminaCost);
                } else if (dualCast && !a_this->GetIsDualCasting()) {
                    float alreadyPaid = 0.0f;
                    {
                        ScopedSpinLock guard(g_stateLock);
                        const auto& hand = g_playerHands[HandIndex(a_this->castingSource)];
                        if (hand.spellID == spell->GetFormID()) {
                            alreadyPaid = hand.staminaCharged;
                        }
                    }
                    enoughStamina = (curSp + alreadyPaid + COST_EPSILON >= fullStaminaCost);
                }
            }

            if (enoughStamina) {
                return true;
            }

            // Setting kOK suppresses vanilla's Magicka meter flash and insufficient-Magicka toast while keeping the magic failure sound (RELOCATION_ID(33402, 34147), CommonLibSSE-NG/include/RE/M/MagicSystem.h:14).
            if (a_reason != nullptr) {
                *a_reason = RE::MagicSystem::CannotCastReason::kOK;
                auto* ui = RE::UI::GetSingleton();
                if (!a_useBaseValueForCost && (!ui || !ui->GameIsPaused())) {
                    NotifyInsufficientStamina();
                }
            }
            return false;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V20: hooks VTABLE_ActorMagicCaster[0] slot 0x1D (SE/AE) / 0x1F (VR) Update (CommonLibSSE-NG/include/RE/A/ActorMagicCaster.h:71).
    // Drains player Stamina in lockstep with vanilla costCharged during F&F charge-up and per-second during Concentration channeling.
    struct ActorMagicCasterUpdateHook
    {
        static void thunk(RE::ActorMagicCaster* a_this, float a_delta)
        {
            if (!a_this || !Settings::IsSpellStaminaCostActive()) {
                func(a_this, a_delta);
                return;
            }
            if (!IsEligibleHandSource(a_this->castingSource)) {
                func(a_this, a_delta);
                return;
            }
            RE::Actor* caster = a_this->GetCasterAsActor();
            if (!caster || !caster->IsPlayerRef()) {
                func(a_this, a_delta);
                return;
            }

            const std::size_t idx = HandIndex(a_this->castingSource);
            const auto preState = a_this->state.get();
            RE::MagicItem* preSpell = a_this->currentSpell;
            const float preCostCharged = std::isfinite(a_this->costCharged) ? a_this->costCharged : 0.0f;
            const bool preSkip = a_this->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast);

            if (preSkip || !preSpell || !IsEligibleCostSpell(preSpell) ||
                !ActorScope::IsActionTaxEligible(caster) || RE::PlayerCharacter::IsGodMode()) {
                func(a_this, a_delta);
                if (a_this->state.get() == RE::MagicCaster::State::kNone) {
                    ScopedSpinLock guard(g_stateLock);
                    g_playerHands[idx] = {};
                }
                return;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.staminaEnabled || !tuning.spellStaminaCost || tuning.spellStaminaCostMult <= 0.0f) {
                func(a_this, a_delta);
                return;
            }

            const auto castingType = preSpell->GetCastingType();
            if (castingType == RE::MagicSystem::CastingType::kConcentration) {
                const bool wasCasting = (preState == RE::MagicCaster::State::kCasting);
                const float costPerSec = wasCasting ? a_this->GetCurrentSpellCost() : 0.0f;
                func(a_this, a_delta);

                if (!wasCasting || !std::isfinite(costPerSec) || costPerSec <= 0.0f) {
                    return;
                }
                const float drain = SpellStaminaMath::ComputeConcentrationStaminaDrain(
                    costPerSec,
                    tuning.spellStaminaCostMult,
                    a_delta);
                if (drain > 0.0f) {
                    (void)Util::DrainStaminaClamped(caster, drain);
                    Util::EnsureMinStaminaRegenDelay(caster, Settings::DamagedStaminaRegenDelayGmst());
                    if (Util::GetActorValueSafe(caster, RE::ActorValue::kStamina) <= 0.0f &&
                        a_this->state.get() == RE::MagicCaster::State::kCasting) {
                        a_this->InterruptCast(false);
                        NotifyInsufficientStamina();
                    }
                }
                return;
            }

            // Fire-and-Forget charge-up: snapshot pre-charge Stamina ratio before the first charge step drains Stamina.
            const RE::FormID preSpellID = preSpell->GetFormID();
            if (preState == RE::MagicCaster::State::kUnk01 || preState == RE::MagicCaster::State::kUnk02) {
                ScopedSpinLock guard(g_stateLock);
                auto& hand = g_playerHands[idx];
                if (hand.spellID != preSpellID || preCostCharged <= 0.0f) {
                    hand.spellID = preSpellID;
                    hand.staminaCharged = 0.0f;
                    hand.preChargeStaminaRatio = Util::GetStaminaRatio(caster);
                    hand.dualCastLatched = false;
                    hand.skipCheckLatched = false;
                }
            }

            func(a_this, a_delta);

            const auto postState = a_this->state.get();
            const float postCostCharged = std::isfinite(a_this->costCharged) ? a_this->costCharged : 0.0f;
            if (postCostCharged > preCostCharged) {
                const float neededSp = (postCostCharged - preCostCharged) * tuning.spellStaminaCostMult;
                if (std::isfinite(neededSp) && neededSp > 0.0f) {
                    const float curSp = Util::GetActorValueSafe(caster, RE::ActorValue::kStamina);
                    if (curSp + COST_EPSILON < neededSp) {
                        (void)Util::DrainStaminaClamped(caster, curSp);
                        Util::EnsureMinStaminaRegenDelay(caster, Settings::DamagedStaminaRegenDelayGmst());
                        {
                            ScopedSpinLock guard(g_stateLock);
                            g_playerHands[idx] = {};
                        }
                        if (postState != RE::MagicCaster::State::kNone) {
                            a_this->InterruptCast(false);
                        }
                        NotifyInsufficientStamina();
                        return;
                    }
                    (void)Util::DrainStaminaClamped(caster, neededSp);
                    Util::EnsureMinStaminaRegenDelay(caster, Settings::DamagedStaminaRegenDelayGmst());
                    ScopedSpinLock guard(g_stateLock);
                    auto& hand = g_playerHands[idx];
                    if (hand.spellID != preSpellID) {
                        hand.spellID = preSpellID;
                        hand.staminaCharged = 0.0f;
                    }
                    hand.staminaCharged += neededSp;
                }
            }

            if (postState == RE::MagicCaster::State::kNone ||
                static_cast<int>(postState) >= static_cast<int>(RE::MagicCaster::State::kUnk08)) {
                ScopedSpinLock guard(g_stateLock);
                g_playerHands[idx] = {};
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V21: hooks VTABLE_ActorMagicCaster[0] slot 0x09 SpellCast (CommonLibSSE-NG/include/RE/A/ActorMagicCaster.h:50).
    // Drains any unpaid F&F remainder (e.g. instant 0-second spells or post-ready dual-cast upgrades) and publishes pre-charge ratio for aimed projectiles.
    struct ActorMagicCasterSpellCastHook
    {
        static void thunk(RE::ActorMagicCaster* a_this, bool a_doCast, std::uint32_t a_arg2, RE::MagicItem* a_spell)
        {
            if (!Settings::IsSpellStaminaCostActive()) {
                func(a_this, a_doCast, a_arg2, a_spell);
                return;
            }

            RE::MagicItem* resolvedSpell = a_spell ? a_spell : (a_this ? a_this->currentSpell : nullptr);
            const auto source = a_this ? a_this->castingSource : RE::MagicSystem::CastingSource::kOther;
            RE::Actor* caster = a_this ? a_this->GetCasterAsActor() : nullptr;
            const bool preDual = a_this && a_this->GetIsDualCasting();
            const bool preSkip = a_this && a_this->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast);

            func(a_this, a_doCast, a_arg2, a_spell);

            if (!a_this || !caster || !caster->IsPlayerRef() || !IsEligibleHandSource(source)) {
                return;
            }

            const std::size_t idx = HandIndex(source);
            PlayerHandState handSnap{};
            {
                ScopedSpinLock guard(g_stateLock);
                handSnap = g_playerHands[idx];
                g_playerHands[idx] = {};
            }

            if (!a_doCast || !resolvedSpell) {
                return;
            }

            const RE::FormID spellID = resolvedSpell->GetFormID();
            const bool handMatches = (handSnap.spellID == spellID);
            const float preRatio = (handMatches && handSnap.preChargeStaminaRatio >= 0.0f)
                                       ? handSnap.preChargeStaminaRatio
                                       : Util::GetStaminaRatio(caster);

            if (Settings::IsStaminaSpellScalingActive() && IsProjectileDeliverySpell(resolvedSpell)) {
                ScopedSpinLock guard(g_stateLock);
                g_lastProjectiles[idx] = { spellID, preRatio, Util::NowMs() + PRE_CAST_PROJECTILE_TTL_MS };
            }

            if (!Settings::IsSpellStaminaCostActive()) {
                return;
            }
            const bool skipCheck = preSkip || (handMatches && handSnap.skipCheckLatched);
            if (skipCheck || RE::PlayerCharacter::IsGodMode() || !ActorScope::IsActionTaxEligible(caster)) {
                return;
            }
            if (resolvedSpell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget ||
                !IsEligibleCostSpell(resolvedSpell)) {
                return;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.staminaEnabled || !tuning.spellStaminaCost || tuning.spellStaminaCostMult <= 0.0f) {
                return;
            }

            const bool isDual = preDual || (handMatches && handSnap.dualCastLatched);
            const float totalRequired = ComputeRequiredSpellStamina(caster, resolvedSpell, isDual, tuning.spellStaminaCostMult);
            const float alreadyPaid = handMatches ? handSnap.staminaCharged : 0.0f;
            if (totalRequired > alreadyPaid + REMAINDER_DRAIN_EPSILON) {
                (void)Util::DrainStaminaClamped(caster, totalRequired - alreadyPaid);
            }
            Util::EnsureMinStaminaRegenDelay(caster, Settings::DamagedStaminaRegenDelayGmst());
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace SpellStamina
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> casterVtbl{ RE::VTABLE_ActorMagicCaster[0] };
        ActorMagicCasterCheckCastHook::func = casterVtbl.write_vfunc(0x0A, &ActorMagicCasterCheckCastHook::thunk);
        const auto updateSlot = REL::Relocate<std::size_t>(0x1D, 0x1D, 0x1F);
        ActorMagicCasterUpdateHook::func = casterVtbl.write_vfunc(updateSlot, &ActorMagicCasterUpdateHook::thunk);
        ActorMagicCasterSpellCastHook::func = casterVtbl.write_vfunc(0x09, &ActorMagicCasterSpellCastHook::thunk);
        logger::info(
            "Hooks: installed V19 CheckCast (0x0A), V20 Update (0x{:X}), and V21 SpellCast (0x09) player-only spell Stamina hooks.",
            updateSlot);
    }

    void CacheGameSettings()
    {
        if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
            g_dualCastCostBase.store(gmsts->GetSetting("fMagicDualCastingCostBase"), std::memory_order_release);
            g_dualCastCostMult.store(gmsts->GetSetting("fMagicDualCastingCostMult"), std::memory_order_release);
        }
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_stateLock);
        g_playerHands = {};
        g_lastProjectiles = {};
        g_lastStaminaDenyMs.store(0u, std::memory_order_relaxed);
    }

    void NoteStartCast(const RE::ActorMagicCaster* a_caster) noexcept
    {
        if (!a_caster || !Settings::IsSpellStaminaCostActive()) {
            return;
        }
        if (!IsEligibleHandSource(a_caster->castingSource)) {
            return;
        }
        const auto* actor = a_caster->GetCasterAsActor();
        if (!actor || !actor->IsPlayerRef()) {
            return;
        }
        const auto* spell = a_caster->currentSpell;
        if (!spell || spell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget) {
            return;
        }

        const std::size_t idx = HandIndex(a_caster->castingSource);
        const RE::FormID spellID = spell->GetFormID();
        const bool isDual = a_caster->GetIsDualCasting();
        const bool skipCheck = a_caster->flags.any(RE::ActorMagicCaster::Flags::kSkipCheckCast);
        const float liveRatio = Util::GetStaminaRatio(actor);

        ScopedSpinLock guard(g_stateLock);
        auto& hand = g_playerHands[idx];
        if (hand.spellID != spellID) {
            hand.spellID = spellID;
            hand.staminaCharged = 0.0f;
            hand.preChargeStaminaRatio = liveRatio;
        } else if (hand.preChargeStaminaRatio < 0.0f) {
            hand.preChargeStaminaRatio = liveRatio;
        }
        hand.dualCastLatched = isDual;
        hand.skipCheckLatched = skipCheck;
    }

    bool IsCastingEligibleSpell(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || !a_actor->IsPlayerRef() || !Settings::IsSpellStaminaCostActive() ||
            !ActorScope::IsActionTaxEligible(a_actor)) {
            return false;
        }
        const auto& rt = a_actor->GetActorRuntimeData();
        constexpr std::array<std::size_t, 2> kHandSlots = {
            RE::Actor::SlotTypes::kLeftHand,
            RE::Actor::SlotTypes::kRightHand,
        };
        for (const auto slot : kHandSlots) {
            const auto* caster = rt.magicCasters[slot];
            if (!caster) {
                continue;
            }
            const auto st = static_cast<std::uint32_t>(caster->state.get());
            if (st >= static_cast<std::uint32_t>(RE::MagicCaster::State::kUnk01) &&
                st <= static_cast<std::uint32_t>(RE::MagicCaster::State::kCasting) &&
                IsEligibleCostSpell(caster->currentSpell)) {
                return true;
            }
        }
        return false;
    }

    void ApplyOutgoingSpellScaling(RE::Actor* a_caster, RE::MagicItem* a_spell, float& a_magnitude) noexcept
    {
        if (!a_caster || !a_caster->IsPlayerRef() || !a_spell || !Settings::IsStaminaSpellScalingActive()) {
            return;
        }
        if (a_spell->GetFormType() != RE::FormType::Spell ||
            a_spell->GetSpellType() != RE::MagicSystem::SpellType::kSpell ||
            a_spell->IsFood()) {
            return;
        }
        const auto castingType = a_spell->GetCastingType();
        if (castingType != RE::MagicSystem::CastingType::kFireAndForget &&
            castingType != RE::MagicSystem::CastingType::kConcentration) {
            return;
        }

        // Recover owning ActiveEffect from &this->magnitude passed by ActiveEffect::AdjustForPerks RELOCATION_ID(33278, 34053) +0x60 (CommonLibSSE-NG/include/RE/A/ActiveEffect.h:111-112).
        auto* activeEffect = reinterpret_cast<RE::ActiveEffect*>(
            reinterpret_cast<std::byte*>(std::addressof(a_magnitude)) - offsetof(RE::ActiveEffect, magnitude));
        if (!activeEffect || activeEffect->spell != a_spell || !activeEffect->effect || !activeEffect->effect->baseEffect) {
            return;
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.staminaSpellScaling || tuning.staminaSpellMaxBonus <= 0.0f) {
            return;
        }

        float ratio = Util::GetStaminaRatio(a_caster);
        if (tuning.spellStaminaCost && castingType == RE::MagicSystem::CastingType::kFireAndForget) {
            const RE::FormID spellID = a_spell->GetFormID();
            float preRatio = -1.0f;
            {
                ScopedSpinLock guard(g_stateLock);
                if (IsProjectileDeliverySpell(a_spell)) {
                    const std::uint64_t nowMs = Util::NowMs();
                    for (const auto& proj : g_lastProjectiles) {
                        if (proj.spellID == spellID && proj.expireMs > nowMs && proj.preChargeStaminaRatio > preRatio) {
                            preRatio = proj.preChargeStaminaRatio;
                        }
                    }
                } else {
                    for (const auto& hand : g_playerHands) {
                        if (hand.spellID == spellID && hand.preChargeStaminaRatio > preRatio) {
                            preRatio = hand.preChargeStaminaRatio;
                        }
                    }
                }
            }
            if (preRatio > ratio) {
                ratio = preRatio;
            }
        }

        const float mult = SpellStaminaMath::ComputeStaminaSpellScalingMult(ratio, tuning.staminaSpellMaxBonus);
        if (mult <= 1.0f) {
            return;
        }

        const auto flags = activeEffect->effect->baseEffect->data.flags;
        // Detrimental ValueModifierEffects store negative magnitude, so gate on nonzero rather than positive (CommonLibSSE-NG/include/RE/E/EffectSetting.h:61-62).
        if (flags.any(RE::EffectSetting::EffectSettingData::Flag::kPowerAffectsMagnitude) &&
            !flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoMagnitude) &&
            std::isfinite(a_magnitude) && a_magnitude != 0.0f) {
            a_magnitude *= mult;
        }
        if (castingType != RE::MagicSystem::CastingType::kConcentration &&
            flags.any(RE::EffectSetting::EffectSettingData::Flag::kPowerAffectsDuration) &&
            !flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoDuration) &&
            std::isfinite(activeEffect->duration) && activeEffect->duration > 0.0f) {
            activeEffect->duration *= mult;
        }
    }
}
