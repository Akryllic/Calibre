#pragma once

#include <cstdint>

namespace TicketArbiter
{
    void InstallHooks();
    void LoadForms();
    void ResetTransientState() noexcept;

    // Immediately revokes any active melee ticket held by a_actor on parry, Guard-Break, Frost-Break, stagger, or death.
    void OnActorInterrupted(RE::Actor* a_actor) noexcept;
    void OnActorInterruptedId(RE::FormID a_actorID) noexcept;

    // Records 1.25 s player offensive target seizure when the player initiates a melee swing, power attack, or bash.
    void OnPlayerOffensiveSwing(RE::Actor* a_player) noexcept;

    // Records player hit target seizure, 5.0 s cleave retaliation on unticketed circlers, and parry revocation on blocked attackers.
    void OnCombatHit(RE::Actor* a_target, RE::HitData* a_hitData) noexcept;

    [[nodiscard]] bool HasMeleeTicket(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] std::int32_t ActiveMeleePoolUsed(const RE::Actor* a_target) noexcept;
    [[nodiscard]] std::uint32_t ActiveMeleeHolderCount(const RE::Actor* a_target) noexcept;
    [[nodiscard]] bool IsPlayerSeizureActive() noexcept;
}
