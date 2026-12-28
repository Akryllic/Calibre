#pragma once

#include <cstdint>

#include "Settings.h"

namespace AetherialReservoir
{
    // Installs V10 (VTABLE_ActorMagicCaster[0] slot 0x06 StartCastImpl) for spell and Shout discharges.
    void InstallHooks();

    void ResetTransientState() noexcept;

    [[nodiscard]] float GetReservoirCap(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float GetReservoirCurrent(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;

    float Deposit(RE::Actor* a_actor, float a_amount, const Settings::RuntimeTuning& a_tuning) noexcept;
    float Spend(RE::Actor* a_actor, float a_maxSpend, const Settings::RuntimeTuning& a_tuning) noexcept;

    // Measures elapsed seconds since the previous concentration absorb tick on a_actorID so 0-cost dragon breath streams cannot overfill.
    [[nodiscard]] float MeasureAndStampConcentrationDt(RE::FormID a_actorID, std::uint64_t a_nowMs) noexcept;

    // Enforces per-actor 1.5 s cooldown on kArtObjectAbsorbEffect visual playback.
    [[nodiscard]] bool TryClaimAbsorbVfxCooldown(RE::FormID a_actorID, std::uint64_t a_nowMs, std::uint64_t a_cooldownMs) noexcept;

    // Discharges Reservoir on power attacks, enchanted weapons, or bound weapons inside U01 after HitMe completes.
    void OnWeaponHitDischarge(RE::Actor* a_target, RE::HitData* a_hitData);

    // Idle-zero per-frame tick handling deferred SpellFire Magicka refunds, Shout cooldown trims, and out-of-combat Reservoir decay.
    void TickActorFromRegenHook(RE::Actor* a_actor, float a_delta, const Settings::RuntimeTuning& a_tuning) noexcept;
}
