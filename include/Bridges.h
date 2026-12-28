#pragma once

namespace Bridges
{
    enum class TrueHudBarState : std::uint8_t
    {
        kAbsent = 0,
        kDisabled,
        kYielded,
        kOwned
    };

    // Connects optional TrueHUD and TrueDirectionalMovement APIs at SKSE kDataLoaded.
    void Register();

    // Updates TrueHUD special bar ownership on the main thread when [Stamina] TrueHudPoiseBar or Enabled changes.
    void SyncTrueHudBarOnMainThread();

    void FlashStaminaOnBreak(RE::Actor* a_actor) noexcept;
    void FlashPoiseSpecialBar(RE::Actor* a_actor, bool a_bLong = false) noexcept;

    [[nodiscard]] bool CalibreApiConnected() noexcept;
    [[nodiscard]] bool TrueHudAvailable() noexcept;
    [[nodiscard]] TrueHudBarState GetTrueHudBarState() noexcept;
    [[nodiscard]] const char* TrueHudBarStateLabel() noexcept;
    [[nodiscard]] bool TdmAvailable() noexcept;
    [[nodiscard]] bool IsTdmTargetLocked() noexcept;
}
