#pragma once

#include <cstdint>

#include "CalibreAPI.h"
#include "Settings.h"

namespace Mitigation::Detail
{
    struct WornCoverage
    {
        float slotCeiling{ 0.38f };
        float heavyPlateCoverage{ 0.0f };
        float lightCoverage{ 0.0f };
        float wornArmorWeight{ 0.0f };
        float missingArmourWeight{ 1.0f };
        std::uint32_t wornArmourPieces{ 0 };
        bool allFourCloth{ true };
        bool suppressExposure{ false };
    };

    [[nodiscard]] WornCoverage InspectWornCoverage(
        RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    [[nodiscard]] float ComputeExposedSlotMultiplier(
        RE::Actor* a_actor,
        float a_rawAR,
        const WornCoverage& a_cov,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    [[nodiscard]] float PlateMultiplierForProfile(
        CalibreGLDamageProfile a_profile,
        float a_heavyCoverage,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    [[nodiscard]] float EvaluateGlancingMultiplier(const RE::Actor* a_target) noexcept;
    [[nodiscard]] float ComputeGlancingDamageMult(float a_strengthPct) noexcept;
}
