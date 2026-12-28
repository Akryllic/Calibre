#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace PoiseMath
{
    inline constexpr float kMinMaxPoise = 15.0f;
    inline constexpr float kPi = 3.14159265358979323846f;
    inline constexpr float kTwoPi = 6.28318530717958647692f;
    inline constexpr std::uint64_t kPostDrinkGlanceMs = 1750u;
    inline constexpr std::uint64_t kFullPoiseCombatHoldMs = 1500u;

    enum class HudBarMode : std::uint8_t
    {
        kIdlePoiseFull = 0,
        kActivePoise = 1,
        kToxicity = 2
    };

    enum class WeaponPoiseClass : std::uint8_t
    {
        kDagger = 0,
        kSword = 1,
        kWarAxe = 2,
        kMace = 3,
        kGreatsword = 4,
        kBattleaxe = 5,
        kWarhammer = 6,
        kUnarmed = 7,
        kArrow = 8,
        kBolt = 9
    };

    enum class PlateMatchupKind : std::uint8_t
    {
        kHybrid = 0,
        kSlash = 1,
        kBowPierce = 2,
        kBlunt = 3,
        kUnarmed = 4,
        kCrossbowBolt = 5
    };

    struct MaxPoiseInput
    {
        float equippedArmorWeight{ 0.0f };
        float heavyPlateCoverage{ 0.0f };
        float lightCoverage{ 0.0f };
        float effectiveArmorSkill{ 15.0f };
        float shieldBonus{ 0.0f };
        bool allClothWithFlesh{ false };
        float raceBaseMass{ 1.0f };
        bool isBossOrMassive{ false };
        float avgMaxBonus{ 0.0f };
        float actorScaleMult{ 1.0f };
    };

    struct PoiseRecoveryEnvelope
    {
        float delaySec{ 2.25f };
        float regenPerSec{ 10.0f };
    };

    struct LazyPoiseState
    {
        float currentPoise{ 22.0f };
        bool poiseBroken{ false };
        std::uint64_t lastEvalMs{ 0u };
    };

    struct PhysicalPoiseDamageInput
    {
        WeaponPoiseClass weaponClass{ WeaponPoiseClass::kSword };
        PlateMatchupKind plateProfile{ PlateMatchupKind::kHybrid };
        float weaponWeight{ 8.0f };
        float ammoDamage{ 0.0f };
        float unarmedSkill{ 15.0f };
        bool isBash{ false };
        bool isHeavyShieldBash{ false };
        bool isLightShieldBash{ false };
        bool isPowerAttack{ false };
        float shortBreathPaidRatio{ 1.0f };
        float attackerPoiseDamageAvg{ 0.0f };
        bool attackerFresh{ false };
        float defenderHeavyPlateCoverage{ 0.0f };
        std::uint8_t hitPart{ 0u };
        bool defenderStartupCounter{ false };
        bool defenderCommittedHyperArmor{ false };
        float hyperArmorMult{ 0.50f };
        bool defenderExhausted{ false };
        float defenderWardReduction{ 0.0f };
        bool crowdDampened{ false };
        bool isBlockedClean{ false };
        float blockChipFactor{ 1.0f };
        float pepeGuardStability{ 1.0f };
    };

    struct BreakTierResult
    {
        std::uint8_t tier{ 1u };
        float staggerMag{ 0.25f };
    };

    struct Vec2
    {
        float x{ 0.0f };
        float y{ 0.0f };
    };

    [[nodiscard]] inline float ComputeMaxPoise(const MaxPoiseInput& a_in) noexcept
    {
        const float wt = std::isfinite(a_in.equippedArmorWeight) ? std::max(0.0f, a_in.equippedArmorWeight) : 0.0f;
        const float heavyCov = std::clamp(std::isfinite(a_in.heavyPlateCoverage) ? a_in.heavyPlateCoverage : 0.0f, 0.0f, 1.0f);
        const float lightCov = std::clamp(std::isfinite(a_in.lightCoverage) ? a_in.lightCoverage : 0.0f, 0.0f, 1.0f);
        const float skill = std::clamp(std::isfinite(a_in.effectiveArmorSkill) ? a_in.effectiveArmorSkill : 0.0f, 0.0f, 100.0f);
        const float shieldB = std::isfinite(a_in.shieldBonus) ? std::max(0.0f, a_in.shieldBonus) : 0.0f;
        const float fleshB = a_in.allClothWithFlesh ? 20.0f : 0.0f;
        const float massDelta = std::clamp((std::isfinite(a_in.raceBaseMass) ? a_in.raceBaseMass : 1.0f) - 1.0f, 0.0f, 4.0f);
        const float massB = 24.0f * massDelta + (a_in.isBossOrMassive ? 65.0f : 0.0f);
        const float avgB = std::isfinite(a_in.avgMaxBonus) ? a_in.avgMaxBonus : 0.0f;
        const float scale = std::clamp(std::isfinite(a_in.actorScaleMult) ? a_in.actorScaleMult : 1.0f, 0.25f, 3.00f);

        const float raw = 22.0f + (1.15f * wt + 28.0f * heavyCov + 12.0f * lightCov) +
                          (0.20f * skill) + shieldB + fleshB + massB + avgB;
        return std::max(kMinMaxPoise, raw * scale);
    }

    [[nodiscard]] inline PoiseRecoveryEnvelope ComputePoiseRecovery(
        float a_maxPoise,
        float a_heavyPlateCoverage,
        float a_lightCoverage,
        float a_baseRegenDelaySec,
        float a_avgRegenMult,
        bool a_isExhausted,
        bool a_isOverdosed) noexcept
    {
        const float maxP = std::max(kMinMaxPoise, std::isfinite(a_maxPoise) ? a_maxPoise : kMinMaxPoise);
        const float heavyCov = std::clamp(std::isfinite(a_heavyPlateCoverage) ? a_heavyPlateCoverage : 0.0f, 0.0f, 1.0f);
        const float lightCov = std::clamp(std::isfinite(a_lightCoverage) ? a_lightCoverage : 0.0f, 0.0f, 1.0f);
        const float baseDelay = std::clamp(std::isfinite(a_baseRegenDelaySec) ? a_baseRegenDelaySec : 2.25f, 0.50f, 6.00f);

        const float delayScale = std::clamp(0.67f + 0.56f * heavyCov + 0.22f * lightCov, 0.65f, 1.35f);
        const float basePctPerSec = std::clamp(0.40f - 0.22f * heavyCov - 0.05f * lightCov, 0.16f, 0.42f);
        const float avgMult = std::max(0.10f, 1.0f + (std::isfinite(a_avgRegenMult) ? a_avgRegenMult : 0.0f));
        const float exMult = a_isExhausted ? 0.50f : 1.0f;
        const float odMult = a_isOverdosed ? 0.80f : 1.0f;

        return {
            baseDelay * delayScale,
            maxP * basePctPerSec * avgMult * exMult * odMult
        };
    }

    // Evaluates lazy timestamp regeneration associatively across repeated reads by advancing from max(lastEvalMs, lastDamageMs + regenDelayMs).
    [[nodiscard]] inline LazyPoiseState AdvanceLazyPoise(
        float a_currentPoise,
        float a_maxPoise,
        bool a_poiseBroken,
        std::uint64_t a_lastDamageMs,
        std::uint64_t a_lastEvalMs,
        std::uint64_t a_regenDelayMs,
        std::uint64_t a_breakImmunityUntilMs,
        float a_regenPerSec,
        std::uint64_t a_nowMs) noexcept
    {
        const float maxP = std::max(kMinMaxPoise, std::isfinite(a_maxPoise) ? a_maxPoise : kMinMaxPoise);
        float cur = std::isfinite(a_currentPoise) ? std::clamp(a_currentPoise, 0.0f, maxP) : maxP;
        bool broken = a_poiseBroken;

        if (broken) {
            if (a_nowMs >= a_breakImmunityUntilMs) {
                return { maxP, false, a_nowMs };
            }
            return { 0.0f, true, a_nowMs };
        }

        if (cur >= maxP || a_lastDamageMs == 0u || a_regenPerSec <= 0.0f) {
            return { cur, false, a_nowMs };
        }

        const std::uint64_t regenStartMs = a_lastDamageMs + a_regenDelayMs;
        const std::uint64_t fromMs = std::max(a_lastEvalMs, regenStartMs);
        if (a_nowMs > fromMs) {
            const float elapsedSec = static_cast<float>(a_nowMs - fromMs) * 0.001f;
            cur = std::min(maxP, cur + a_regenPerSec * elapsedSec);
        }
        return { cur, false, a_nowMs };
    }

    [[nodiscard]] inline float ComputePhysicalPoiseDamage(const PhysicalPoiseDamageInput& a_in) noexcept
    {
        float base = 0.0f;
        if (a_in.isBash) {
            if (a_in.isHeavyShieldBash) {
                base = 32.0f;
            } else if (a_in.isLightShieldBash) {
                base = 22.0f;
            } else {
                base = 18.0f;
            }
            if (a_in.isPowerAttack) {
                base *= 1.60f;
            }
        } else {
            const float wt = std::max(0.0f, std::isfinite(a_in.weaponWeight) ? a_in.weaponWeight : 0.0f);
            const float ammoDmg = std::max(0.0f, std::isfinite(a_in.ammoDamage) ? a_in.ammoDamage : 0.0f);
            const float skill = std::clamp(std::isfinite(a_in.unarmedSkill) ? a_in.unarmedSkill : 15.0f, 0.0f, 100.0f);
            switch (a_in.weaponClass) {
            case WeaponPoiseClass::kDagger: base = 2.4f * wt + 4.0f; break;
            case WeaponPoiseClass::kSword: base = 2.4f * wt + 7.0f; break;
            case WeaponPoiseClass::kWarAxe: base = 2.4f * wt + 8.5f; break;
            case WeaponPoiseClass::kMace: base = 2.4f * wt + 10.5f; break;
            case WeaponPoiseClass::kGreatsword: base = 2.4f * wt + 12.0f; break;
            case WeaponPoiseClass::kBattleaxe: base = 2.4f * wt + 13.5f; break;
            case WeaponPoiseClass::kWarhammer: base = 2.4f * wt + 16.0f; break;
            case WeaponPoiseClass::kUnarmed: base = 10.0f + 0.12f * skill; break;
            case WeaponPoiseClass::kArrow: base = 11.0f + 0.35f * ammoDmg; break;
            case WeaponPoiseClass::kBolt: base = 18.0f + 0.45f * ammoDmg; break;
            }
            if (a_in.isPowerAttack) {
                base *= 1.65f;
            }
        }

        const float avgAtt = std::max(0.10f, 1.0f + (std::isfinite(a_in.attackerPoiseDamageAvg) ? a_in.attackerPoiseDamageAvg : 0.0f));
        base *= avgAtt;

        if (a_in.attackerFresh) {
            base *= 1.15f;
        }

        const float paid = std::clamp(std::isfinite(a_in.shortBreathPaidRatio) ? a_in.shortBreathPaidRatio : 1.0f, 0.0f, 1.0f);
        if (paid < 0.999f) {
            base *= (0.35f + 0.65f * paid);
        }

        const float heavyCov = std::clamp(std::isfinite(a_in.defenderHeavyPlateCoverage) ? a_in.defenderHeavyPlateCoverage : 0.0f, 0.0f, 1.0f);
        if (heavyCov > 0.0f && !a_in.isBash) {
            float fullPlateMult = 1.05f;
            switch (a_in.plateProfile) {
            case PlateMatchupKind::kBlunt: fullPlateMult = 1.35f; break;
            case PlateMatchupKind::kCrossbowBolt: fullPlateMult = 1.20f; break;
            case PlateMatchupKind::kHybrid: fullPlateMult = 1.05f; break;
            case PlateMatchupKind::kSlash: fullPlateMult = 0.75f; break;
            case PlateMatchupKind::kBowPierce: fullPlateMult = 0.70f; break;
            case PlateMatchupKind::kUnarmed: fullPlateMult = 0.65f; break;
            }
            base *= std::max(0.25f, 1.0f + heavyCov * (fullPlateMult - 1.0f));
        }

        if (a_in.hitPart == 1u) {
            base *= 1.25f;
        } else if (a_in.hitPart == 3u) {
            base *= 0.85f;
        }

        if (a_in.defenderStartupCounter) {
            base *= 1.35f;
        } else if (a_in.defenderCommittedHyperArmor) {
            base *= std::clamp(a_in.hyperArmorMult, 0.10f, 1.00f);
        }

        if (a_in.defenderExhausted) {
            base *= 1.25f;
        }

        const float wardRed = std::clamp(std::isfinite(a_in.defenderWardReduction) ? a_in.defenderWardReduction : 0.0f, 0.0f, 0.95f);
        if (wardRed > 0.0f) {
            base *= (1.0f - wardRed);
        }

        if (a_in.crowdDampened) {
            base *= 0.40f;
        }

        if (a_in.isBlockedClean) {
            const float chip = std::clamp(a_in.blockChipFactor, 0.05f, 1.0f);
            const float stab = std::clamp(a_in.pepeGuardStability, 0.20f, 3.00f);
            base *= chip * stab;
        }

        return std::max(0.0f, base);
    }

    [[nodiscard]] inline float ComputeMagicPoiseDamage(
        float a_healthDamage,
        float a_maxPoise,
        bool a_isFrost,
        bool a_isConcentration) noexcept
    {
        if (!std::isfinite(a_healthDamage) || a_healthDamage <= 0.0f) {
            return 0.0f;
        }
        float dmg = 0.45f * a_healthDamage * (a_isFrost ? 1.25f : 1.0f);
        if (a_isConcentration) {
            const float cap = 0.18f * std::max(kMinMaxPoise, a_maxPoise);
            dmg = std::min(dmg, cap);
        }
        return std::max(0.0f, dmg);
    }

    [[nodiscard]] inline float ComputeExternalStaggerPoiseDamage(
        float a_staggerMag,
        float a_maxPoise,
        float a_wardReduction,
        bool a_clampSpike) noexcept
    {
        if (!std::isfinite(a_staggerMag) || a_staggerMag <= 0.0f) {
            return 0.0f;
        }
        const float maxP = std::max(kMinMaxPoise, a_maxPoise);
        const float wardRed = std::clamp(a_wardReduction, 0.0f, 0.95f);
        float dmg = a_staggerMag * 0.85f * maxP * (1.0f - wardRed);
        if (a_clampSpike) {
            dmg = std::min(dmg, 0.35f * maxP);
        }
        return std::max(0.0f, dmg);
    }

    [[nodiscard]] inline BreakTierResult SelectBreakTier(
        float a_overkillExcess,
        float a_incomingDamage,
        float a_maxPoise,
        bool a_isHeavyBruteOrBossPowerSlam,
        bool a_isGuardOrFrostBreak) noexcept
    {
        const float maxP = std::max(kMinMaxPoise, a_maxPoise);
        const float overkillRatio = std::max(0.0f, a_overkillExcess) / maxP;
        const float dmgRatio = std::max(0.0f, a_incomingDamage) / maxP;

        if (overkillRatio >= 0.35f || a_isHeavyBruteOrBossPowerSlam) {
            return { 4u, 1.00f };
        }
        if (a_isGuardOrFrostBreak || overkillRatio >= 0.15f || dmgRatio >= 0.45f) {
            return { 3u, 0.75f };
        }
        if (dmgRatio >= 0.22f) {
            return { 2u, 0.50f };
        }
        return { 1u, 0.25f };
    }

    [[nodiscard]] inline bool Normalize2D(Vec2& a_v) noexcept
    {
        const float lenSq = a_v.x * a_v.x + a_v.y * a_v.y;
        if (!std::isfinite(lenSq) || lenSq <= 1.0e-6f) {
            a_v = { 0.0f, 0.0f };
            return false;
        }
        const float inv = 1.0f / std::sqrt(lenSq);
        a_v.x *= inv;
        a_v.y *= inv;
        return true;
    }

    // Computes Skyrim staggerDirection in [0.0, 1.0): 0.0 front (backward stagger), 0.25 right, 0.5 back (forward stagger), 0.75 left.
    // Blends 65% target-to-origin position with 35% negated swing velocity on melee sweeps so horizontal front swings never invert to rear staggers.
    [[nodiscard]] inline float ComputeStaggerDirection(
        Vec2 a_targetPos,
        float a_targetYawRad,
        bool a_hasOriginPos,
        Vec2 a_originPos,
        bool a_hasVelocity,
        Vec2 a_impactVel,
        bool a_isProjectile) noexcept
    {
        Vec2 s{ 0.0f, 0.0f };
        bool hasS = false;

        if (a_isProjectile && a_hasVelocity) {
            s = { -a_impactVel.x, -a_impactVel.y };
            hasS = Normalize2D(s);
        }

        if (!hasS) {
            Vec2 posDir{ a_originPos.x - a_targetPos.x, a_originPos.y - a_targetPos.y };
            const bool hasPos = a_hasOriginPos && Normalize2D(posDir);

            Vec2 velDir{ -a_impactVel.x, -a_impactVel.y };
            const bool hasVel = a_hasVelocity && Normalize2D(velDir);

            if (hasPos && hasVel) {
                s = { 0.65f * posDir.x + 0.35f * velDir.x, 0.65f * posDir.y + 0.35f * velDir.y };
                hasS = Normalize2D(s);
                if (!hasS) {
                    s = posDir;
                    hasS = true;
                }
            } else if (hasPos) {
                s = posDir;
                hasS = true;
            } else if (hasVel) {
                s = velDir;
                hasS = true;
            }
        }

        if (!hasS || !std::isfinite(a_targetYawRad)) {
            return 0.0f;
        }

        // Skyrim yaw rotates clockwise from +Y: forward = (sin(yaw), cos(yaw)), right = (cos(yaw), -sin(yaw)).
        const float sinYaw = std::sin(a_targetYawRad);
        const float cosYaw = std::cos(a_targetYawRad);
        const float dotFwd = s.x * sinYaw + s.y * cosYaw;
        const float dotRight = s.x * cosYaw - s.y * sinYaw;
        const float theta = std::atan2(dotRight, dotFwd);
        float dir = std::fmod(theta / kTwoPi + 1.0f, 1.0f);
        if (!std::isfinite(dir) || dir < 0.0f || dir >= 1.0f) {
            dir = 0.0f;
        }
        return dir;
    }

    // 3-state arbiter coordinating player Poise and Toxicity on TrueHUD's single Special Resource Bar.
    [[nodiscard]] inline HudBarMode SelectPlayerHudMode(
        bool a_poiseBarEnabled,
        bool a_toxBarEnabled,
        bool a_hasActiveToxicity,
        bool a_poiseBroken,
        float a_currentPoise,
        float a_maxPoise,
        bool a_inCombat,
        std::uint64_t a_lastDrinkMs,
        std::uint64_t a_lastPoiseFullMs,
        std::uint64_t a_nowMs) noexcept
    {
        if (!a_poiseBarEnabled) {
            return a_toxBarEnabled ? HudBarMode::kToxicity : HudBarMode::kIdlePoiseFull;
        }

        const float maxP = std::max(kMinMaxPoise, a_maxPoise);
        const bool recentDrink =
            a_toxBarEnabled && a_hasActiveToxicity && a_lastDrinkMs > 0u &&
            a_nowMs >= a_lastDrinkMs && (a_nowMs - a_lastDrinkMs) <= kPostDrinkGlanceMs;
        if (recentDrink && !a_poiseBroken && a_currentPoise >= 0.30f * maxP) {
            return HudBarMode::kToxicity;
        }

        const bool combatHold =
            a_inCombat && a_lastPoiseFullMs > 0u &&
            a_nowMs >= a_lastPoiseFullMs && (a_nowMs - a_lastPoiseFullMs) <= kFullPoiseCombatHoldMs;
        if (a_poiseBroken || a_currentPoise < (maxP - 0.05f) || combatHold) {
            return HudBarMode::kActivePoise;
        }

        if (a_toxBarEnabled && a_hasActiveToxicity) {
            return HudBarMode::kToxicity;
        }
        return HudBarMode::kIdlePoiseFull;
    }
}
