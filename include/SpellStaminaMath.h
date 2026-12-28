#pragma once

#include <algorithm>
#include <cmath>

namespace SpellStaminaMath
{
    inline constexpr float DEFAULT_MAX_CONCENTRATION_DT = 0.25f;
    inline constexpr float DEFAULT_DUAL_CAST_COST_BASE = 0.0f;
    inline constexpr float DEFAULT_DUAL_CAST_COST_MULT = 2.8f;

    [[nodiscard]] inline float ComputeDualCastEffectiveCost(
        float a_baseMagickaCost,
        bool a_dualCast,
        float a_dualBase,
        float a_dualMult) noexcept
    {
        if (!std::isfinite(a_baseMagickaCost) || a_baseMagickaCost <= 0.0f) {
            return 0.0f;
        }
        if (!a_dualCast) {
            return a_baseMagickaCost;
        }
        const float base = std::isfinite(a_dualBase) ? a_dualBase : DEFAULT_DUAL_CAST_COST_BASE;
        const float mult = (std::isfinite(a_dualMult) && a_dualMult > 0.0f) ? a_dualMult : DEFAULT_DUAL_CAST_COST_MULT;
        const float scaled = base + (mult * a_baseMagickaCost);
        return (std::isfinite(scaled) && scaled > 0.0f) ? scaled : 0.0f;
    }

    [[nodiscard]] inline float ComputeSpellStaminaDrain(float a_effectiveMagickaCost, float a_costMult) noexcept
    {
        if (!std::isfinite(a_effectiveMagickaCost) || !std::isfinite(a_costMult) ||
            a_effectiveMagickaCost <= 0.0f || a_costMult <= 0.0f) {
            return 0.0f;
        }
        const float drain = a_effectiveMagickaCost * a_costMult;
        return (std::isfinite(drain) && drain > 0.0f) ? drain : 0.0f;
    }

    [[nodiscard]] inline float ComputeConcentrationStaminaDrain(
        float a_effectiveCostPerSec,
        float a_costMult,
        float a_deltaSec,
        float a_maxDt = DEFAULT_MAX_CONCENTRATION_DT) noexcept
    {
        if (!std::isfinite(a_deltaSec) || a_deltaSec <= 0.0f || !std::isfinite(a_maxDt) || a_maxDt <= 0.0f) {
            return 0.0f;
        }
        const float dt = std::min(a_deltaSec, a_maxDt);
        return ComputeSpellStaminaDrain(a_effectiveCostPerSec, a_costMult) * dt;
    }

    // Maps remaining Stamina fraction [0, 1] linearly from 1.00x at 0% Stamina up to 1.0 + maxBonus at 100% Stamina.
    [[nodiscard]] inline float ComputeStaminaSpellScalingMult(float a_staminaRatio, float a_maxBonus) noexcept
    {
        if (!std::isfinite(a_maxBonus) || a_maxBonus <= 0.0f) {
            return 1.0f;
        }
        const float ratio = std::isfinite(a_staminaRatio) ? std::clamp(a_staminaRatio, 0.0f, 1.0f) : 0.0f;
        return 1.0f + (a_maxBonus * ratio);
    }
}
