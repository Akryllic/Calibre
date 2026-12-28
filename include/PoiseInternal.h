#pragma once

#include <cstdint>

#include "Settings.h"

namespace Poise::Detail
{
    struct ActorPoiseMetrics
    {
        float maxPoise{ 22.0f };
        float heavyPlateCoverage{ 0.0f };
        float lightCoverage{ 0.0f };
        float regenDelaySec{ 2.25f };
        float regenPerSec{ 8.8f };
        bool isBoss{ false };
    };

    struct DeductionOutcome
    {
        bool broke{ false };
        bool heavyNonBreak{ false };
        std::uint8_t tier{ 0u };
        float staggerMag{ 0.0f };
        float staggerDir{ 0.0f };
    };

    [[nodiscard]] ActorPoiseMetrics EvaluateActorMetrics(
        const RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    [[nodiscard]] bool IsCommittedHyperArmor(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] std::uint64_t LoadClampUntilMs() noexcept;

    [[nodiscard]] DeductionOutcome DeductPoiseInternal(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        float a_poiseDamage,
        bool a_forceShatter,
        bool a_isGuardOrFrostBreak,
        bool a_isHeavyPowerSlam,
        bool a_hyperArmorAbsorbed,
        float a_staggerDir,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    void RestorePoiseFraction(RE::Actor* a_actor, float a_fraction, const Settings::RuntimeTuning& a_tuning) noexcept;
    void QueueCrowdShove(RE::Actor* a_player, float a_radius, float a_speedMps) noexcept;
    void FireDirectionalStagger(RE::Actor* a_target, RE::Actor* a_aggressor, float a_staggerMag, float a_staggerDir) noexcept;
}
