#pragma once

namespace GearRepricer
{
    // Snapshots raw pre-mutator ARMO, WEAP, and AMMO stats, weights, and gold values at the start of kDataLoaded.
    void CaptureRawBaselines();

    // Classifies all snapshotted playable gear post-KID and computes immutable Two-Axis target stats and uniqueness medians.
    void ClassifyAndPriceFromBaselines();

    [[nodiscard]] bool IsClassified() noexcept;

    // Recomputes live ARMO, WEAP, and AMMO stats, weights, and base gold values on the main thread, or restores baselines cleanly.
    void ReapplyAllOnMainThread();

    // Invalidates cached worn armor rating and equippedWeight (-1.0f) across the player and loaded high-process NPCs.
    void InvalidateLoadedActorArmourCachesOnMainThread();
}
