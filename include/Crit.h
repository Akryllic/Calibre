#pragma once

#include <cstdint>

#include "CalibreAPI.h"

namespace Crit
{
    struct DeferredWeaponCrit
    {
        bool active{ false };
        bool targetWasDead{ false };
        bool effectOnDeathOnly{ false };
        RE::Actor* aggressor{ nullptr };
        RE::SpellItem* criticalSpell{ nullptr };
    };

    struct PlayerPreviewSnapshot
    {
        bool valid{ false };
        CalibreActorCritStats stats{};
    };

    // Installs EngineCritChanceHook (42844/44016) and SpellMagnitudeHook (33278/34053); U01 invokes Apply directly.
    void InstallHooks(bool a_u01Valid);

    void Register();
    [[nodiscard]] bool IsEnabled() noexcept;
    [[nodiscard]] bool IsLocationalActive() noexcept;

    [[nodiscard]] DeferredWeaponCrit Apply(RE::Actor* a_target, RE::HitData* a_hitData);
    void CompleteDeferredWeaponCrit(RE::Actor* a_target, RE::HitData* a_hitData, const DeferredWeaponCrit& a_deferred);
    void ApplyMagic(RE::Actor* a_caster, RE::MagicItem* a_spell, RE::Actor* a_target, float& a_damage);

    void QueryActorStats(RE::Actor* a_actor, CalibreActorCritStats& a_outStats) noexcept;
    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] PlayerPreviewSnapshot ReadPlayerPreview() noexcept;

    [[nodiscard]] std::int32_t CritCount() noexcept;
    void ResetSessionStats() noexcept;
}
