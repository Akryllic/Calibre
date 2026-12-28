#include "PCH.h"
#include "WardParry.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "AetherialReservoir.h"
#include "CoreForms.h"
#include "MagicMath.h"
#include "Poise.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t WARD_TABLE_CAPACITY = 64u;
    constexpr float WARD_PARRY_CREDIT_MULT = 5.0f;
    constexpr float WARD_PARRY_SAFE_MARGIN = 500.0f;
    constexpr float WARD_PARRY_MIN_TARGET = 1000.0f;

    struct WardOnsetSlot
    {
        std::atomic<RE::FormID> formID{ 0 };
        std::atomic<std::uint64_t> onsetMs{ 0 };
        std::atomic<std::uint64_t> rewardedOnsetMs{ 0 };
    };

    std::array<WardOnsetSlot, WARD_TABLE_CAPACITY> g_wardSlots{};
    std::atomic_flag g_wardLock = ATOMIC_FLAG_INIT;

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

    [[nodiscard]] const WardOnsetSlot* FindWardSlot(RE::FormID a_id) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        for (const auto& slot : g_wardSlots) {
            if (slot.formID.load(std::memory_order_acquire) == a_id) {
                return std::addressof(slot);
            }
        }
        return nullptr;
    }

    [[nodiscard]] WardOnsetSlot* AcquireWardSlot(RE::FormID a_id) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        for (auto& slot : g_wardSlots) {
            if (slot.formID.load(std::memory_order_acquire) == a_id) {
                return std::addressof(slot);
            }
        }

        ScopedSpinLock guard(g_wardLock);
        for (auto& slot : g_wardSlots) {
            if (slot.formID.load(std::memory_order_relaxed) == a_id) {
                return std::addressof(slot);
            }
        }
        for (auto& slot : g_wardSlots) {
            if (slot.formID.load(std::memory_order_relaxed) == 0) {
                slot.onsetMs.store(0u, std::memory_order_relaxed);
                slot.rewardedOnsetMs.store(0u, std::memory_order_relaxed);
                slot.formID.store(a_id, std::memory_order_release);
                return std::addressof(slot);
            }
        }

        std::size_t victimIdx = 0;
        std::uint64_t oldest = UINT64_MAX;
        for (std::size_t i = 0; i < g_wardSlots.size(); ++i) {
            const RE::FormID id = g_wardSlots[i].formID.load(std::memory_order_relaxed);
            if (id == 0x14) {
                continue;
            }
            const std::uint64_t onset = g_wardSlots[i].onsetMs.load(std::memory_order_relaxed);
            if (onset < oldest) {
                oldest = onset;
                victimIdx = i;
            }
        }

        auto& victim = g_wardSlots[victimIdx];
        victim.formID.store(0, std::memory_order_release);
        victim.onsetMs.store(0u, std::memory_order_relaxed);
        victim.rewardedOnsetMs.store(0u, std::memory_order_relaxed);
        victim.formID.store(a_id, std::memory_order_release);
        return std::addressof(victim);
    }

    // Mirrors Actor::CheckWardHit RELOCATION_ID(37833, 38787) incoming magnitude calculation so temporary pre-credit always clears WardState::kAbsorb.
    [[nodiscard]] float EstimateIncomingWardPower(RE::MagicItem* a_magicItem, RE::Effect* a_effect) noexcept
    {
        if (!a_magicItem || a_magicItem->hostileCount <= 0) {
            return 0.0f;
        }
        if (a_effect) {
            return a_effect->IsHostile() ? std::max(0.0f, a_effect->GetMagnitude()) : 0.0f;
        }

        float sum = 0.0f;
        std::size_t count = 0;
        for (auto* eff : a_magicItem->effects) {
            if (++count > 64u) {
                break;
            }
            if (eff && eff->IsHostile()) {
                const float mag = eff->GetMagnitude();
                if (std::isfinite(mag) && mag > 0.0f) {
                    sum += mag;
                }
            }
        }

        if (a_magicItem->GetCastingType() == RE::MagicSystem::CastingType::kConcentration &&
            a_magicItem->GetDelivery() == RE::MagicSystem::Delivery::kAimed) {
            if (const auto* avEff = a_magicItem->GetAVEffect(); avEff && avEff->data.projectileBase) {
                const float interval = avEff->data.projectileBase->data.relaunchInterval;
                if (std::isfinite(interval) && interval > 0.0f) {
                    sum *= interval;
                }
            }
        }
        return sum;
    }

    // V11: hooks VTABLE_AccumulatingValueModifierEffect[0] slot 0x14 Start (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1851, CommonLibSSE-NG/include/RE/A/AccumulatingValueModifierEffect.h:18).
    struct AccumulatingWardStartHook
    {
        static void thunk(RE::AccumulatingValueModifierEffect* a_this)
        {
            func(a_this);

            if (!a_this || a_this->actorValue != RE::ActorValue::kWardPower) {
                return;
            }
            auto* actor = a_this->GetTargetActor();
            if (!actor) {
                return;
            }
            const std::uint64_t nowMs = std::max<std::uint64_t>(1u, Util::NowMs());
            if (auto* slot = AcquireWardSlot(actor->GetFormID())) {
                slot->onsetMs.store(nowMs, std::memory_order_release);
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    template <std::uint32_t Tag>
    struct CheckWardHitHook
    {
        using CheckWardHitFn = bool (*)(
            RE::Actor*,
            RE::TESObjectREFR*,
            RE::MagicItem*,
            float*,
            RE::Effect*);

        static bool thunk(
            RE::Actor* a_defender,
            RE::TESObjectREFR* a_caster,
            RE::MagicItem* a_magicItem,
            float* a_outPowerScale,
            RE::Effect* a_effect)
        {
            if (!a_defender || !a_magicItem || a_magicItem->hostileCount <= 0 || !Settings::IsActive()) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.magicDefenseEnabled || !tuning.timedWardParry ||
                CoreForms::IsActorExempt(a_defender)) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            if (const auto* vats = RE::VATS::GetSingleton();
                vats && vats->mode != RE::VATS::VATS_MODE::kNone && !a_defender->IsPlayerRef()) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            auto* slot = AcquireWardSlot(a_defender->GetFormID());
            if (!slot) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            const std::uint64_t onsetMs = slot->onsetMs.load(std::memory_order_acquire);
            const std::uint64_t nowMs = Util::NowMs();
            const std::uint64_t windowMs = Util::SecToMs(tuning.wardParryWindowSec);
            if (onsetMs == 0u || nowMs < onsetMs || (nowMs - onsetMs) > windowMs) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            auto* owner = a_defender->AsActorValueOwner();
            if (!owner) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            const float preWardPower = owner->GetActorValue(RE::ActorValue::kWardPower);
            if (!std::isfinite(preWardPower) || preWardPower <= 0.0f) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            const float incomingEstimate = EstimateIncomingWardPower(a_magicItem, a_effect);
            if (incomingEstimate <= 0.0f) {
                return func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);
            }

            const float safeTargetWard = std::max(
                incomingEstimate * WARD_PARRY_CREDIT_MULT + WARD_PARRY_SAFE_MARGIN,
                WARD_PARRY_MIN_TARGET);
            const float tempCredit = std::max(0.0f, safeTargetWard - preWardPower);
            if (tempCredit > 0.0f) {
                owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kWardPower, tempCredit);
            }

            const bool absorbed = func(a_defender, a_caster, a_magicItem, a_outPowerScale, a_effect);

            if (tempCredit > 0.0f) {
                owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kTemporary, RE::ActorValue::kWardPower, -tempCredit);
            }

            if (!absorbed) {
                return false;
            }

            const float postWardPower = owner->GetActorValue(RE::ActorValue::kWardPower);
            const float actualDrain = std::max(0.0f, preWardPower - (std::isfinite(postWardPower) ? postWardPower : 0.0f));
            const float pepeStability = CoreForms::EvalPepeWardStability(a_defender, a_magicItem);
            const float desiredDrain = MagicMath::ComputeWardParryDesiredDrain(
                preWardPower,
                actualDrain,
                tuning.wardParryDrainMult,
                pepeStability);
            const float refundWard = std::max(0.0f, actualDrain - desiredDrain);
            if (refundWard > 0.0f) {
                owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kWardPower, refundWard);
            }

            // Grant Reservoir and Magicka bursts at most once per Ward raise so multi-effect spells and 60-Hz beams cannot farm free Magicka.
            std::uint64_t expectedRewardOnset = slot->rewardedOnsetMs.load(std::memory_order_acquire);
            if (expectedRewardOnset != onsetMs &&
                slot->rewardedOnsetMs.compare_exchange_strong(
                    expectedRewardOnset, onsetMs, std::memory_order_acq_rel, std::memory_order_acquire)) {
                if (tuning.wardParryReservoirBurst > 0.0f) {
                    (void)AetherialReservoir::Deposit(a_defender, tuning.wardParryReservoirBurst, tuning);
                }
                if (tuning.wardParryMagickaBurst > 0.0f) {
                    owner->RestoreActorValue(RE::ActorValue::kMagicka, tuning.wardParryMagickaBurst);
                }
                Poise::OnTimedWardParry(a_defender, a_caster);
                CoreForms::PlayWardParryFeedback(a_defender);
            }

            return true;
        }

        static inline REL::Relocation<CheckWardHitFn> func;
    };
}

namespace WardParry
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> avmeVtbl{ RE::VTABLE_AccumulatingValueModifierEffect[0] };
        AccumulatingWardStartHook::func = avmeVtbl.write_vfunc(0x14, &AccumulatingWardStartHook::thunk);
        logger::info("Hooks: installed V11 AccumulatingValueModifierEffect::Start Ward-onset hook.");

        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto b1 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(43014, 44205) }.address() + 0x112;
        if (Util::IsCallSite(b1)) {
            // patchsite 44205+0x112/5, 1.7.104:44205+0x112/5, 1.5.97:43014+0x112/5
            CheckWardHitHook<1>::func = trampoline.write_call<5>(b1, CheckWardHitHook<1>::thunk);
            logger::info("Hooks: installed B1 Projectile CheckWardHitHook at SkyrimSE.exe+{:X}.", b1 - base);
        } else {
            logger::error("Hooks: B1 CheckWardHitHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", b1 - base);
        }

        const auto b2 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37834, 38788) }.address() + 0x9B;
        if (Util::IsCallSite(b2)) {
            // patchsite 38788+0x9B/5, 1.7.104:38788+0x9B/5, 1.5.97:37834+0x9B/5
            CheckWardHitHook<2>::func = trampoline.write_call<5>(b2, CheckWardHitHook<2>::thunk);
            logger::info("Hooks: installed B2 Caster/Touch CheckWardHitHook at SkyrimSE.exe+{:X}.", b2 - base);
        } else {
            logger::error("Hooks: B2 CheckWardHitHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", b2 - base);
        }

        if (REL::Module::IsAE()) {
            const auto b3 = REL::Relocation<std::uintptr_t>{ REL::ID(38786) }.address() + 0x150;
            if (Util::IsCallSite(b3)) {
                // patchsite 38786+0x150/5, 1.7.104:38786+0x150/5
                CheckWardHitHook<3>::func = trampoline.write_call<5>(b3, CheckWardHitHook<3>::thunk);
                logger::info("Hooks: installed B3 AE AoE CheckWardHitHook at SkyrimSE.exe+{:X}.", b3 - base);
            } else {
                logger::error("Hooks: B3 CheckWardHitHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", b3 - base);
            }
        }
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_wardLock);
        for (auto& slot : g_wardSlots) {
            slot.formID.store(0, std::memory_order_release);
            slot.onsetMs.store(0u, std::memory_order_relaxed);
            slot.rewardedOnsetMs.store(0u, std::memory_order_relaxed);
        }
    }

    bool IsParryWindowActive(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || !a_tuning.enabled || !a_tuning.magicDefenseEnabled || !a_tuning.timedWardParry) {
            return false;
        }
        if (Util::GetActorValueSafe(a_actor, RE::ActorValue::kWardPower) <= 0.0f) {
            return false;
        }
        const auto* slot = FindWardSlot(a_actor->GetFormID());
        if (!slot) {
            return false;
        }
        const std::uint64_t onsetMs = slot->onsetMs.load(std::memory_order_acquire);
        const std::uint64_t nowMs = Util::NowMs();
        return onsetMs > 0u && nowMs >= onsetMs && (nowMs - onsetMs) <= Util::SecToMs(a_tuning.wardParryWindowSec);
    }
}
