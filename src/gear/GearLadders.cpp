#include "PCH.h"
#include "GearLadders.h"

#include <algorithm>
#include <cmath>

namespace
{
    using namespace GearLadders;

    // 17-tier symmetric Two-Axis armour ladders (Gauntlets == Boots across every tier; {Cuirass, Helmet, Gauntlets, Boots, Shield}).
    constexpr std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS> kLightArmourAR = { {
        { 34.0f, 16.0f, 14.0f, 14.0f, 22.0f },  // L1 Hide / Fur (78)
        { 40.0f, 18.0f, 16.0f, 16.0f, 25.0f },  // L2 Studded / Imp. Light / Stormcloak (90)
        { 47.0f, 21.0f, 18.0f, 18.0f, 29.0f },  // L3 Leather / Forsworn / Chainmail / Bonemold L (104)
        { 55.0f, 25.0f, 22.0f, 22.0f, 35.0f },  // L4 Elven / Chitin L / Dawnguard L (124)
        { 65.0f, 29.0f, 25.0f, 25.0f, 40.0f },  // L5 Scaled / Elven Gilded / Dark Seducer / Nightingale (144)
        { 76.0f, 34.0f, 29.0f, 29.0f, 47.0f },  // L6 Glass / Stalhrim L (168)
        { 86.0f, 38.0f, 33.0f, 33.0f, 53.0f },  // L7 Dragonscale / Amber (190)
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS> kHeavyArmourAR = { {
        { 54.0f, 24.0f, 21.0f, 21.0f, 34.0f },   // H1 Iron / Imp. Heavy / Ancient Nord (120)
        { 61.0f, 27.0f, 24.0f, 24.0f, 38.0f },   // H2 Banded Iron / Bonemold H / Falmer Orig (136)
        { 68.0f, 30.0f, 27.0f, 27.0f, 43.0f },   // H3 Steel (152)
        { 78.0f, 34.0f, 30.0f, 30.0f, 48.0f },   // H4 Dwarven / Dawnguard H / Falmer Hardened (172)
        { 86.0f, 38.0f, 34.0f, 34.0f, 54.0f },   // H5 Steel Plate / Chitin H / Blades (192)
        { 97.0f, 43.0f, 37.0f, 37.0f, 60.0f },   // H6 Orcish / Nordic Carved / Golden Saint (214)
        { 106.0f, 48.0f, 42.0f, 42.0f, 67.0f },  // H7 Ebony / Falmer Heavy (238)
        { 116.0f, 52.0f, 46.0f, 46.0f, 73.0f },  // H8 Dragonplate / Stalhrim Heavy (260)
        { 126.0f, 56.0f, 49.0f, 49.0f, 78.0f },  // H9 Daedric (280)
        { 133.0f, 59.0f, 51.0f, 51.0f, 82.0f },  // H10 Madness (294)
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS> kLightArmourWeight = { {
        { 5.0f, 1.5f, 1.00f, 1.00f, 4.0f },
        { 5.5f, 1.5f, 1.25f, 1.25f, 4.5f },
        { 6.0f, 2.0f, 1.50f, 1.50f, 5.0f },
        { 6.5f, 2.0f, 1.75f, 1.75f, 5.5f },
        { 7.5f, 2.5f, 2.00f, 2.00f, 6.0f },
        { 8.5f, 2.5f, 2.25f, 2.25f, 6.5f },
        { 10.0f, 3.0f, 2.50f, 2.50f, 7.5f },
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS> kHeavyArmourWeight = { {
        { 24.0f, 5.0f, 4.5f, 4.5f, 10.0f },
        { 26.0f, 5.5f, 4.5f, 4.5f, 10.5f },
        { 28.0f, 6.0f, 5.0f, 5.0f, 11.0f },
        { 30.0f, 6.5f, 5.5f, 5.5f, 11.5f },
        { 32.0f, 7.0f, 5.5f, 5.5f, 12.0f },
        { 34.0f, 7.5f, 6.0f, 6.0f, 12.5f },
        { 36.0f, 8.0f, 6.5f, 6.5f, 13.0f },
        { 38.0f, 8.5f, 6.5f, 6.5f, 13.5f },
        { 40.0f, 9.0f, 7.0f, 7.0f, 14.5f },
        { 42.0f, 9.5f, 7.0f, 7.0f, 15.0f },
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS> kLightArmourGold = { {
        { 50.0f, 22.0f, 19.0f, 19.0f, 31.0f },
        { 72.0f, 32.0f, 28.0f, 28.0f, 45.0f },
        { 112.0f, 50.0f, 44.0f, 44.0f, 70.0f },
        { 216.0f, 96.0f, 84.0f, 84.0f, 134.0f },
        { 365.0f, 165.0f, 145.0f, 145.0f, 230.0f },
        { 740.0f, 330.0f, 290.0f, 290.0f, 460.0f },
        { 1310.0f, 580.0f, 505.0f, 505.0f, 810.0f },
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS> kHeavyArmourGold = { {
        { 76.0f, 34.0f, 30.0f, 30.0f, 48.0f },
        { 116.0f, 52.0f, 46.0f, 46.0f, 73.0f },
        { 176.0f, 78.0f, 68.0f, 68.0f, 109.0f },
        { 290.0f, 130.0f, 110.0f, 110.0f, 180.0f },
        { 455.0f, 205.0f, 180.0f, 180.0f, 285.0f },
        { 700.0f, 310.0f, 275.0f, 275.0f, 435.0f },
        { 1120.0f, 500.0f, 440.0f, 440.0f, 700.0f },
        { 1580.0f, 700.0f, 610.0f, 610.0f, 980.0f },
        { 2160.0f, 960.0f, 840.0f, 840.0f, 1345.0f },
        { 2610.0f, 1160.0f, 1015.0f, 1015.0f, 1625.0f },
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS> kVanillaLightFallbackAR = { {
        { 20.0f, 10.0f, 5.0f, 5.0f, 15.0f },
        { 23.0f, 11.0f, 6.0f, 6.0f, 17.0f },
        { 26.0f, 12.0f, 7.0f, 7.0f, 19.0f },
        { 29.0f, 13.0f, 8.0f, 8.0f, 21.0f },
        { 32.0f, 14.0f, 9.0f, 9.0f, 23.0f },
        { 38.0f, 16.0f, 11.0f, 11.0f, 27.0f },
        { 41.0f, 17.0f, 12.0f, 12.0f, 29.0f },
    } };

    constexpr std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS> kVanillaHeavyFallbackAR = { {
        { 25.0f, 15.0f, 10.0f, 10.0f, 20.0f },
        { 28.0f, 16.0f, 11.0f, 11.0f, 22.0f },
        { 31.0f, 17.0f, 12.0f, 12.0f, 24.0f },
        { 34.0f, 18.0f, 13.0f, 13.0f, 26.0f },
        { 40.0f, 19.0f, 14.0f, 14.0f, 28.0f },
        { 40.0f, 20.0f, 15.0f, 15.0f, 30.0f },
        { 43.0f, 21.0f, 16.0f, 16.0f, 32.0f },
        { 46.0f, 22.0f, 17.0f, 17.0f, 34.0f },
        { 49.0f, 23.0f, 18.0f, 18.0f, 36.0f },
        { 53.0f, 25.0f, 19.0f, 19.0f, 38.0f },
    } };

    // 11-tier weapon progression (T0 Primitive .. T10 Madness) with zero damage flatlines across all 23 archetypes.
    constexpr std::array<float, WEAPON_TIERS> kWeaponTierMults = {
        0.86f, 1.00f, 1.18f, 1.35f, 1.52f, 1.70f, 1.88f, 2.06f, 2.24f, 2.38f, 2.52f
    };

    constexpr std::array<float, WEAPON_TIERS> kWeaponWeightMults = {
        0.90f, 1.00f, 1.08f, 1.16f, 1.24f, 1.32f, 1.40f, 1.48f, 1.56f, 1.65f, 1.74f
    };

    constexpr std::array<float, WEAPON_TIERS> kWeaponGoldMults = {
        0.60f, 1.00f, 1.80f, 3.40f, 6.00f, 10.50f, 18.50f, 32.00f, 46.00f, 64.00f, 78.00f
    };

    constexpr std::array<float, ARCHETYPE_COUNT> kWeaponIronBase = {
        7.0f, 8.0f, 8.0f, 8.5f, 10.0f, 10.0f, 11.0f, 11.0f, 11.0f, 12.0f, 13.0f,
        13.0f, 15.0f, 18.0f, 19.0f, 19.0f, 20.0f, 21.0f, 23.0f, 10.0f, 12.0f, 16.0f, 19.0f
    };

    constexpr std::array<float, ARCHETYPE_COUNT> kWeaponIronWeight = {
        2.5f, 4.5f, 3.0f, 5.5f, 8.0f, 8.5f, 9.0f, 10.0f, 9.5f, 11.0f, 13.0f,
        14.0f, 11.0f, 15.0f, 17.5f, 16.5f, 16.0f, 18.0f, 20.0f, 5.0f, 7.0f, 10.0f, 14.0f
    };

    constexpr std::array<float, ARCHETYPE_COUNT> kWeaponIronGold = {
        12.0f, 18.0f, 16.0f, 22.0f, 28.0f, 26.0f, 25.0f, 26.0f, 26.0f, 30.0f, 35.0f,
        40.0f, 35.0f, 52.0f, 55.0f, 52.0f, 50.0f, 55.0f, 60.0f, 25.0f, 30.0f, 42.0f, 120.0f
    };

    constexpr std::array<float, WEAPON_TIERS> kVanillaWeapTierScale = {
        0.86f, 1.00f, 1.14f, 1.28f, 1.43f, 1.57f, 1.71f, 1.86f, 2.00f, 2.14f, 2.24f
    };

    constexpr std::array<float, ARCHETYPE_COUNT> kVanillaWeapIronFallback = {
        4.0f, 5.0f, 5.0f, 5.5f, 7.0f, 7.0f, 7.0f, 7.0f, 7.5f, 8.0f, 9.0f,
        9.0f, 10.0f, 14.0f, 15.0f, 15.0f, 15.0f, 16.0f, 18.0f, 6.0f, 7.0f, 10.0f, 15.0f
    };

    constexpr std::array<float, AMMO_TIERS> kArrowDamage = {
        7.0f, 9.0f, 11.0f, 13.0f, 15.0f, 17.0f, 19.0f, 21.0f, 23.0f, 25.0f, 27.0f
    };

    constexpr std::array<float, AMMO_TIERS> kBoltDamage = {
        9.0f, 11.0f, 13.0f, 15.0f, 17.0f, 19.0f, 21.0f, 23.0f, 25.0f, 27.0f, 29.0f
    };

    constexpr std::array<std::int32_t, AMMO_TIERS> kArrowGold = {
        1, 1, 2, 3, 4, 5, 6, 8, 10, 12, 14
    };

    constexpr std::array<std::int32_t, AMMO_TIERS> kBoltGold = {
        1, 2, 3, 4, 5, 7, 9, 11, 13, 15, 18
    };
}

namespace GearLadders
{
    const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourAR() noexcept { return kLightArmourAR; }
    const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourAR() noexcept { return kHeavyArmourAR; }
    const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourWeight() noexcept { return kLightArmourWeight; }
    const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourWeight() noexcept { return kHeavyArmourWeight; }
    const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourGold() noexcept { return kLightArmourGold; }
    const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourGold() noexcept { return kHeavyArmourGold; }
    const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& VanillaLightFallbackAR() noexcept { return kVanillaLightFallbackAR; }
    const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& VanillaHeavyFallbackAR() noexcept { return kVanillaHeavyFallbackAR; }

    float TwoAxisWeaponDamage(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept
    {
        const auto aIdx = static_cast<std::size_t>(a_arch);
        const auto tIdx = static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10));
        return static_cast<float>(std::lround(kWeaponIronBase[aIdx] * kWeaponTierMults[tIdx]));
    }

    float TwoAxisWeaponWeight(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept
    {
        const auto aIdx = static_cast<std::size_t>(a_arch);
        const auto tIdx = static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10));
        return SnapWeight(kWeaponIronWeight[aIdx] * kWeaponWeightMults[tIdx], 0.5f);
    }

    std::int32_t TwoAxisWeaponGold(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept
    {
        const auto aIdx = static_cast<std::size_t>(a_arch);
        const auto tIdx = static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10));
        return RoundWeaponGold(kWeaponIronGold[aIdx] * kWeaponGoldMults[tIdx]);
    }

    float VanillaWeaponFallbackDamage(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept
    {
        const auto aIdx = static_cast<std::size_t>(a_arch);
        const auto tIdx = static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10));
        return kVanillaWeapIronFallback[aIdx] * kVanillaWeapTierScale[tIdx];
    }

    float ArrowDamage(std::int8_t a_tier) noexcept
    {
        return kArrowDamage[static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10))];
    }

    float BoltDamage(std::int8_t a_tier) noexcept
    {
        return kBoltDamage[static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10))];
    }

    std::int32_t ArrowGold(std::int8_t a_tier) noexcept
    {
        return kArrowGold[static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10))];
    }

    std::int32_t BoltGold(std::int8_t a_tier) noexcept
    {
        return kBoltGold[static_cast<std::size_t>(std::clamp<int>(a_tier, 0, 10))];
    }

    float SnapWeight(float a_weight, float a_step) noexcept
    {
        if (!std::isfinite(a_weight) || a_weight <= 0.0f) {
            return 0.0f;
        }
        const float inv = (a_step > 0.0f) ? (1.0f / a_step) : 2.0f;
        return std::max(a_step, std::round(a_weight * inv) * a_step);
    }

    std::int32_t RoundArmourGold(float a_gold, bool a_roundTo5) noexcept
    {
        if (!std::isfinite(a_gold) || a_gold <= 0.0f) {
            return 0;
        }
        const long v = a_roundTo5 ? (std::lround(a_gold / 5.0f) * 5L) : std::lround(a_gold);
        return static_cast<std::int32_t>(std::clamp(v, 1L, 1000000L));
    }

    std::int32_t RoundWeaponGold(float a_gold) noexcept
    {
        if (!std::isfinite(a_gold) || a_gold <= 0.0f) {
            return 0;
        }
        const long v = (a_gold >= 50.0f) ? (std::lround(a_gold / 5.0f) * 5L) : std::lround(a_gold);
        return static_cast<std::int32_t>(std::clamp(v, 1L, 1000000L));
    }

    // Monotonically interpolates missing-material forms along the sorted (origMedian -> calibreTarget) curve.
    float InterpolateAlongCurve(
        float a_rawStat,
        const float* a_origCurve,
        const float* a_targetCurve,
        std::size_t a_count) noexcept
    {
        if (a_count == 0u || !std::isfinite(a_rawStat) || a_rawStat <= 0.0f) {
            return a_rawStat;
        }
        if (a_rawStat <= a_origCurve[0]) {
            const float denom = std::max(0.5f, a_origCurve[0]);
            return a_rawStat * (a_targetCurve[0] / denom);
        }
        for (std::size_t i = 1; i < a_count; ++i) {
            if (a_rawStat <= a_origCurve[i]) {
                const float loOrig = a_origCurve[i - 1u];
                const float hiOrig = a_origCurve[i];
                const float span = hiOrig - loOrig;
                const float t = span > 1e-3f ? std::clamp((a_rawStat - loOrig) / span, 0.0f, 1.0f) : 1.0f;
                return a_targetCurve[i - 1u] + t * (a_targetCurve[i] - a_targetCurve[i - 1u]);
            }
        }
        const float denom = std::max(0.5f, a_origCurve[a_count - 1u]);
        return a_rawStat * (a_targetCurve[a_count - 1u] / denom);
    }

    float ApplyUniquenessRatio(
        float a_rawStat,
        float a_origMedian,
        float a_twoAxisTarget,
        bool a_isArtifact,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.preserveUniqueArtifactRatios || a_origMedian <= 0.0f || !std::isfinite(a_rawStat) || a_rawStat <= 0.0f) {
            return a_twoAxisTarget;
        }
        const float lo = std::min(a_tuning.uniqueRatioMin, a_tuning.uniqueRatioMax);
        const float hi = std::max(a_tuning.uniqueRatioMin, a_tuning.uniqueRatioMax);
        const float rawRatio = std::clamp(a_rawStat / a_origMedian, lo, hi);
        if (!a_isArtifact && std::fabs(rawRatio - 1.0f) <= a_tuning.uniqueRatioSnapTolerance) {
            return a_twoAxisTarget;
        }
        return a_twoAxisTarget * rawRatio;
    }
}
