#pragma once

#include <FUCK_API.h>

#include "Toxicity.h"

namespace ToxicityHud
{
    // Returns the standalone lock-free FLICK HUD window registered under CalibreToxicity.
    [[nodiscard]] FUCK::IWindow* GetWindow() noexcept;

    // Publishes current Toxicity metrics into the single-atomic HUD reading on the main thread.
    void SyncOnMainThread() noexcept;

    // Clears the HUD reading and fade timestamp on save revert or load transition.
    void Clear() noexcept;

    // Seqlock storage for cross-thread FLICK UI preview snapshots written on the main thread.
    void WritePlayerPreview(const Toxicity::PlayerToxicityPreview& a_preview) noexcept;
    [[nodiscard]] Toxicity::PlayerToxicityPreview ReadPlayerPreview() noexcept;
}
