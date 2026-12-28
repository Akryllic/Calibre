#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "GearClassifier.h"
#include "Settings.h"

namespace GearLadders
{
    inline constexpr std::size_t LIGHT_TIERS = 7u;
    inline constexpr std::size_t HEAVY_TIERS = 10u;
    inline constexpr std::size_t ARMOUR_SLOTS = 5u;
    inline constexpr std::size_t WEAPON_TIERS = 11u;
    inline constexpr std::size_t AMMO_TIERS = 11u;
    inline constexpr std::size_t ARCHETYPE_COUNT = static_cast<std::size_t>(GearClassifier::WeaponArchetype::kCount);

    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourAR() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourAR() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourWeight() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourWeight() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& LightArmourGold() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& HeavyArmourGold() noexcept;

    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS>& VanillaLightFallbackAR() noexcept;
    [[nodiscard]] const std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS>& VanillaHeavyFallbackAR() noexcept;

    [[nodiscard]] float TwoAxisWeaponDamage(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept;
    [[nodiscard]] float TwoAxisWeaponWeight(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept;
    [[nodiscard]] std::int32_t TwoAxisWeaponGold(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept;
    [[nodiscard]] float VanillaWeaponFallbackDamage(GearClassifier::WeaponArchetype a_arch, std::int8_t a_tier) noexcept;

    [[nodiscard]] float ArrowDamage(std::int8_t a_tier) noexcept;
    [[nodiscard]] float BoltDamage(std::int8_t a_tier) noexcept;
    [[nodiscard]] std::int32_t ArrowGold(std::int8_t a_tier) noexcept;
    [[nodiscard]] std::int32_t BoltGold(std::int8_t a_tier) noexcept;

    [[nodiscard]] float SnapWeight(float a_weight, float a_step) noexcept;
    [[nodiscard]] std::int32_t RoundArmourGold(float a_gold, bool a_roundTo5) noexcept;
    [[nodiscard]] std::int32_t RoundWeaponGold(float a_gold) noexcept;

    [[nodiscard]] float InterpolateAlongCurve(
        float a_rawStat,
        const float* a_origCurve,
        const float* a_targetCurve,
        std::size_t a_count) noexcept;

    [[nodiscard]] float ApplyUniquenessRatio(
        float a_rawStat,
        float a_origMedian,
        float a_twoAxisTarget,
        bool a_isArtifact,
        const Settings::RuntimeTuning& a_tuning) noexcept;
}
