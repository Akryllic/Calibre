#pragma once

#include "CalibreAPI.h"
#include "Settings.h"

namespace SpellAbsorption
{
    struct PlayerMagicPreview
    {
        bool valid{ false };
        float rawAbsorbPct{ 0.0f };
        CalibreMagicDefenseState state{};
    };

    // Installs V06 (VTABLE_Character[4][0x0B]) and V07 (VTABLE_PlayerCharacter[4][0x0B]) CheckAbsorb hooks.
    void InstallHooks();

    void ResetTransientState() noexcept;

    // Consumes the synchronous thread-local residual multiplier recorded by CheckAbsorb inside MagicTarget::AddTarget.
    [[nodiscard]] float ConsumePendingResidual(
        const RE::Actor* a_target,
        const RE::MagicItem* a_magicItem,
        const RE::Effect* a_effect) noexcept;

    [[nodiscard]] float EvaluateActorAbsorbFraction(
        RE::Actor* a_actor,
        RE::MagicItem* a_magicItem,
        const Settings::RuntimeTuning& a_tuning);

    void QueryActorState(RE::Actor* a_actor, CalibreMagicDefenseState& a_outState) noexcept;

    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] PlayerMagicPreview ReadPlayerPreview() noexcept;
}
