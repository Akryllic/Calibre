#pragma once

#include <cstdint>

namespace GagOrder
{
    void InstallHooks();
    void RegisterSinks();
    void ResetTransientState() noexcept;

    // Cancels any pending 1.75 s squad alarm owned by a_sentry when killed, staggered, or Guard-Broken before expiry.
    void OnSentryNeutralized(RE::Actor* a_sentry) noexcept;
    void OnSentryNeutralizedId(RE::FormID a_sentryID) noexcept;

    // Flushes expired sentry alarms on the main thread; exits on one relaxed atomic load when zero alarms are pending.
    void TickFromRegenHook(RE::Actor* a_actor) noexcept;

    [[nodiscard]] std::uint32_t PendingAlarmCount() noexcept;
    [[nodiscard]] float PendingSecondsForActor(const RE::Actor* a_actor) noexcept;
}
