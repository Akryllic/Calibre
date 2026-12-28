#pragma once

#include <cstdint>

#include "CalibreAPI.h"

namespace GearClassifier
{
    enum class ArmourClass : std::uint8_t
    {
        kLight = 0,
        kHeavy = 1,
        kClothing = 2
    };

    enum class ArmourSlot : std::uint8_t
    {
        kCuirass = 0,
        kHelmet = 1,
        kGauntlets = 2,
        kBoots = 3,
        kShield = 4,
        kAccessory = 5
    };

    enum class WeaponArchetype : std::uint8_t
    {
        kDagger1H = 0,
        kRapier1H,
        kClaw1H,
        kWhip1H,
        kKatana1H,
        kCurvedSword1H,
        kSword1H,
        kWarPick1H,
        kShortspear1H,
        kWarAxe1H,
        kMace1H,
        kPikeFast2H,
        kQuarterstaff2H,
        kDaiKatana2H,
        kHalberd2H,
        kSpearHeavy2H,
        kGreatsword2H,
        kBattleaxe2H,
        kWarhammer2H,
        kShortbow,
        kStandardBow,
        kLongbow,
        kCrossbow,
        kCount
    };

    struct ArmourClassification
    {
        bool excluded{ true };
        bool excludeWeightValue{ false };
        ArmourClass armourClass{ ArmourClass::kClothing };
        ArmourSlot slot{ ArmourSlot::kAccessory };
        std::int8_t materialTier{ -1 };
        bool isArtifact{ false };
    };

    struct WeaponClassification
    {
        bool excluded{ true };
        bool excludeWeightValue{ false };
        WeaponArchetype archetype{ WeaponArchetype::kSword1H };
        std::int8_t materialTier{ -1 };
        CalibreGLDamageProfile damageProfile{ kCalibreGLProfile_Hybrid };
        bool isArtifact{ false };
    };

    struct AmmoClassification
    {
        bool excluded{ true };
        bool excludeWeightValue{ false };
        bool isBolt{ false };
        std::int8_t materialTier{ -1 };
    };

    void BeginClassification(std::size_t a_weaponCapacity);
    void PublishWeaponProfile(RE::FormID a_formId, CalibreGLDamageProfile a_profile);
    void FinalizeClassification();

    [[nodiscard]] ArmourClassification ClassifyArmour(const RE::TESObjectARMO* a_armour, std::uint32_t a_rawRatingX100);
    [[nodiscard]] WeaponClassification ClassifyWeapon(const RE::TESObjectWEAP* a_weapon, std::uint16_t a_rawAttackDamage);
    [[nodiscard]] AmmoClassification ClassifyAmmo(const RE::TESAmmo* a_ammo, float a_rawDamage);

    [[nodiscard]] CalibreGLDamageProfile ResolveHitDamageProfile(
        const RE::TESObjectWEAP* a_weapon,
        const RE::TESAmmo* a_ammo) noexcept;

    [[nodiscard]] CalibreGLDamageProfile ClassifyFormDamageProfile(
        const RE::TESForm* a_form,
        bool& a_outValid) noexcept;

    [[nodiscard]] bool IsDwarvenAutomaton(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsHumanoidNpcOrPlayer(const RE::Actor* a_actor) noexcept;
}
