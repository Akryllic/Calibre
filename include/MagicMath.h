#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MagicMath
{
    // Evaluates deterministic C1-continuous rational soft-knee spell absorption in [0.0f, a_maxPct / 100.0f).
    [[nodiscard]] inline float ComputeHyperbolicAbsorbFraction(
        float a_rawAbsorbPct,
        float a_softKneePct,
        float a_maxPct) noexcept
    {
        if (!std::isfinite(a_rawAbsorbPct) || !std::isfinite(a_softKneePct) || !std::isfinite(a_maxPct) ||
            a_rawAbsorbPct <= 0.0f || a_maxPct <= 0.0f) {
            return 0.0f;
        }

        const float maxClamped = std::min(a_maxPct, 99.0f);
        const float knee = std::clamp(a_softKneePct, 0.0f, maxClamped);
        if (a_rawAbsorbPct <= knee) {
            return a_rawAbsorbPct * 0.01f;
        }

        const float h = (maxClamped - knee) * 0.01f;
        if (h <= 1e-6f) {
            return knee * 0.01f;
        }

        const float excess = (a_rawAbsorbPct - knee) * 0.01f;
        return (knee * 0.01f) + (h * excess) / (h + excess);
    }

    // Applies C1-continuous rational soft-cap to hostile resisted damage multipliers (0.0f <= a_vanillaMult < 1.0f), leaving weakness (>= 1.0f) untouched.
    [[nodiscard]] inline float ComputeElementalSoftCapMult(
        float a_vanillaMult,
        float a_softKnee,
        float a_hardCap,
        bool a_softCapEnabled) noexcept
    {
        if (!std::isfinite(a_vanillaMult)) {
            return 1.0f;
        }
        if (!a_softCapEnabled || a_vanillaMult >= 1.0f) {
            return a_vanillaMult;
        }

        const float clampedMult = std::max(0.0f, a_vanillaMult);
        const float mitigation = 1.0f - clampedMult;
        const float cap = std::clamp(std::isfinite(a_hardCap) ? a_hardCap : 0.85f, 0.05f, 0.99f);
        const float knee = std::clamp(std::isfinite(a_softKnee) ? a_softKnee : 0.65f, 0.0f, cap);
        if (mitigation <= knee) {
            return clampedMult;
        }

        const float headroom = cap - knee;
        if (headroom <= 1e-6f) {
            return 1.0f - knee;
        }

        const float excess = mitigation - knee;
        const float effectiveMitigation = knee + (headroom * excess) / (headroom + excess);
        return std::clamp(1.0f - effectiveMitigation, 1.0f - cap, 1.0f);
    }

    // Calibrates incoming spell energy for Reservoir deposits, falling back to magnitude on 0-cost NPC spells and rate-limiting concentration ticks.
    [[nodiscard]] inline float ComputeCalibratedIncomingEnergy(
        float a_effectCost,
        float a_magnitude,
        std::uint32_t a_durationSec,
        bool a_isConcentration,
        float a_rateDtSec) noexcept
    {
        float baseEnergy = 0.0f;
        if (std::isfinite(a_effectCost) && a_effectCost > 0.0f) {
            baseEnergy = std::min(a_effectCost, 150.0f);
        } else if (std::isfinite(a_magnitude)) {
            const float mag = std::abs(a_magnitude);
            const float durScale = a_durationSec > 1u
                                       ? std::min(static_cast<float>(a_durationSec), 5.0f) * 0.5f
                                       : 1.0f;
            baseEnergy = std::clamp(mag * durScale, 0.0f, 120.0f);
        }

        if (a_isConcentration) {
            const float dt = std::isfinite(a_rateDtSec) ? std::clamp(a_rateDtSec, 0.0f, 0.50f) : 0.0f;
            return baseEnergy * dt;
        }
        return baseEnergy;
    }

    // Computes net post-parry Ward drain and refund so a parried spell drains WardParryDrainMult * PEPE without collapsing kWardPower to 0.
    [[nodiscard]] inline float ComputeWardParryDesiredDrain(
        float a_preWardPower,
        float a_actualDrain,
        float a_drainMult,
        float a_pepeStabilityMult) noexcept
    {
        if (!std::isfinite(a_preWardPower) || a_preWardPower <= 0.0f ||
            !std::isfinite(a_actualDrain) || a_actualDrain <= 0.0f) {
            return 0.0f;
        }
        const float mult = std::clamp(
            (std::isfinite(a_drainMult) ? a_drainMult : 0.50f) *
                (std::isfinite(a_pepeStabilityMult) ? a_pepeStabilityMult : 1.0f),
            0.0f,
            1.0f);
        const float rawDesired = a_actualDrain * mult;
        const float maxNonBreakingDrain = a_preWardPower > 1.0f ? (a_preWardPower - 1.0f) : (a_preWardPower * 0.5f);
        return std::clamp(rawDesired, 0.0f, std::max(0.0f, maxNonBreakingDrain));
    }
}
