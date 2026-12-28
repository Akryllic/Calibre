#pragma once

#include <cstdint>

namespace RangedVolley
{
    void InstallHooks();
    void ResetTransientState() noexcept;

    // Immediately revokes both TICKET_Aim and TICKET_Range leases on stagger, Guard-Break, or death.
    void OnActorInterrupted(RE::Actor* a_actor) noexcept;
    void OnActorInterruptedId(RE::FormID a_actorID) noexcept;

    [[nodiscard]] bool HasAimTicket(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool HasRangeTicket(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsActivelyShooting(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] std::uint32_t ActiveAimerCount(const RE::Actor* a_target) noexcept;
    [[nodiscard]] std::int32_t ActiveRangePoolUsed(const RE::Actor* a_target) noexcept;
}
