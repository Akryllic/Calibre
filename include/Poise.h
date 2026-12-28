#pragma once

#include <cstdint>

#include "ActorScope.h"
#include "CalibreAPI.h"
#include "Settings.h"

namespace Poise
{
    struct PlayerPoisePreview
    {
        bool valid{ false };
        bool poiseEnabled{ true };
        bool poiseBroken{ false };
        bool hyperArmorActive{ false };
        float currentPoise{ 22.0f };
        float maxPoise{ 22.0f };
    };

    // Installs H13 (PerformStagger entry point hook) and H13b (staggerDirection SetGraphVariableFloat override).
    void InstallHooks();

    // Registers TESCellFullyLoadedEvent sink so cell transitions arm the 2.0 s physics/ragdoll spike clamp.
    void RegisterSinks();

    // Clears all 64 atomic poise slots and arms a 2.0 s load spike-clamp window.
    void ResetTransientState() noexcept;
    void ArmLoadSpikeClamp(std::uint64_t a_durationMs = 2000u) noexcept;

    // Scopes U01 physical/bash/projectile poise evaluation around HitMe so H13 never double-deducts or drops zero-stagger breaks.
    struct ScopedU01Hit
    {
        RE::Actor* target{ nullptr };
        RE::Actor* aggressor{ nullptr };
        RE::FormID targetID{ 0u };
        bool active{ false };

        ScopedU01Hit(
            RE::Actor* a_target,
            RE::HitData* a_hitData,
            bool a_parriedUpstream,
            bool a_guardBroke,
            ActorScope::GuardTier a_guardTier) noexcept;
        ~ScopedU01Hit() noexcept;

        ScopedU01Hit(const ScopedU01Hit&) = delete;
        ScopedU01Hit& operator=(const ScopedU01Hit&) = delete;
    };

    // Applies continuous poise drain from hostile kHealth spell/concentration ticks inside V01/V02 with zero micro-stagger while poise holds.
    void OnHostileMagicHealthTick(
        RE::Actor* a_target,
        RE::Actor* a_caster,
        float a_healthDamage,
        bool a_isFrost,
        bool a_isConcentration) noexcept;

    // Shatters poise immediately on 0-SP Frost-Break so TrueHUD and C-ABI state stay synchronized with Blocking.
    void OnFrostBreakShatter(RE::Actor* a_target, RE::Actor* a_caster) noexcept;

    // Applies plate-ignoring Aetherial weapon discharge poise damage (+1.5x spent Reservoir) inside U01.
    void OnAetherialWeaponDischarge(RE::Actor* a_target, RE::Actor* a_aggressor, float a_spentReservoir) noexcept;

    // Restores +25% MaxPoise on Timed Ward Spell-Parry and deals 35.0 close-range shock poise damage within 384 units.
    void OnTimedWardParry(RE::Actor* a_defender, RE::TESObjectREFR* a_caster) noexcept;

    // Cross-mod C-ABI v2 poise damage entry point; returns true if a_target's poise broke on this call.
    bool ApplyDirectPoiseDamage(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        float a_poiseDamage,
        bool a_allowStagger) noexcept;

    // Grants or extends post-break poise immunity via C-ABI v1 CalibreStamina_GrantPoiseImmunity.
    void GrantPoiseImmunity(RE::FormID a_actorID, float a_durationSec) noexcept;

    // Lock-free atomic state query used by TrueHUD, C-ABI v1/v2 exports, and FLICK UI.
    void QueryActorPoiseState(const RE::Actor* a_actor, CalibrePoiseState& a_outState) noexcept;

    // Refreshes cached player max poise, recovery rate, and hyperarmor state on the main thread.
    void SyncPlayerMetricsOnMainThread(RE::Actor* a_player) noexcept;

    // Refreshes seqlock-cached player poise preview on the main thread for FLICK PageStamina.
    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] PlayerPoisePreview ReadPlayerPreview() noexcept;
}

namespace Poise::Direction
{
    void InstallHook();

    // Computes lateral-sweep-safe directional stagger angle in [0.0, 1.0) from active Precision packet or aggressor fallback.
    [[nodiscard]] float ResolveStaggerDirection(
        const RE::Actor* a_target,
        const RE::Actor* a_aggressor,
        bool a_isProjectile) noexcept;

    // Arms a thread-local staggerDirection override consumed by H13b during Character::PerformStagger.
    void ArmThreadLocalOverride(RE::FormID a_targetID, float a_direction) noexcept;
    void ClearThreadLocalOverride() noexcept;
}

namespace Poise::Hud
{
    // Poise-only TrueHUD Special Resource Bar callbacks for NPC and player poise meters.
    [[nodiscard]] float GetCurrentSpecialResource(RE::Actor* a_actor) noexcept;
    [[nodiscard]] float GetMaxSpecialResource(RE::Actor* a_actor) noexcept;
}
