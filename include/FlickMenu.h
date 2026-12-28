#pragma once

namespace FlickMenu
{
    // Connects FLICK and registers active Calibre pages under sidebar group "Calibre".
    void Register();

    // Signals Present-thread UI snapshots to reload from Settings::Snapshot() on next Draw.
    void MarkSettingsDirty() noexcept;

    // Resets session-only preview caches on save load or new game.
    void ResetSessionState() noexcept;
}
