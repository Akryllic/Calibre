#pragma once

namespace SpellStamina
{
    // Installs player-only V19 CheckCast (0x0A), V20 Update (0x1D/0x1F), and V21 SpellCast (0x09) hooks on ActorMagicCaster.
    void InstallHooks();

    // Caches fMagicDualCastingCostBase and fMagicDualCastingCostMult pointers once on kDataLoaded.
    void CacheGameSettings();

    // Clears cached player hand charge state and projectile pre-cast ratio snapshots on load, revert, or new game.
    void ResetTransientState() noexcept;

    // Latches player dual-cast and skip-check flags from V10 ActorMagicCaster::StartCastImpl before FinishCastImpl clears them.
    void NoteStartCast(const RE::ActorMagicCaster* a_caster) noexcept;

    // True while the player is charging, holding ready, or channeling an eligible hand spell in left or right hand.
    [[nodiscard]] bool IsCastingEligibleSpell(const RE::Actor* a_actor) noexcept;

    // Scales outgoing player SpellType::kSpell magnitude and non-concentration duration from inside ActiveEffect::AdjustForPerks (+0x60).
    void ApplyOutgoingSpellScaling(RE::Actor* a_caster, RE::MagicItem* a_spell, float& a_magnitude) noexcept;
}
