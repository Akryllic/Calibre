#include "PCH.h"
#include "GearRepricer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

#include "Difficulty.h"
#include "GearClassifier.h"
#include "GearLadders.h"
#include "Settings.h"
#include "logger.h"

namespace
{
    using GearClassifier::ArmourClass;
    using GearClassifier::ArmourSlot;
    using GearClassifier::WeaponArchetype;

    struct RawArmourRecord
    {
        RE::TESObjectARMO* form{ nullptr };
        std::uint32_t rawRatingX100{ 0 };
        float rawAR{ 0.0f };
        float rawWeight{ 0.0f };
        std::int32_t rawValue{ 0 };
        ArmourClass armourClass{ ArmourClass::kClothing };
        ArmourSlot slot{ ArmourSlot::kAccessory };
        std::int8_t materialTier{ -1 };
        bool excluded{ true };
        bool excludeWeightValue{ false };
        bool isArtifact{ false };
        float cellOrigARMedian{ 0.0f };
        float cellOrigWeightMedian{ 0.0f };
        float cellOrigGoldMedian{ 0.0f };
        float twoAxisBaseAR{ 0.0f };
        float twoAxisBaseWeight{ 0.0f };
        float twoAxisBaseGold{ 0.0f };
        bool roundGoldTo5{ false };
    };

    struct RawWeaponRecord
    {
        RE::TESObjectWEAP* form{ nullptr };
        std::uint16_t rawDamage{ 0 };
        float rawWeight{ 0.0f };
        std::int32_t rawValue{ 0 };
        WeaponArchetype archetype{ WeaponArchetype::kSword1H };
        std::int8_t materialTier{ -1 };
        bool excluded{ true };
        bool excludeWeightValue{ false };
        bool isArtifact{ false };
        float cellOrigDamageMedian{ 0.0f };
        float cellOrigWeightMedian{ 0.0f };
        float cellOrigGoldMedian{ 0.0f };
        float twoAxisBaseDamage{ 0.0f };
        float twoAxisBaseWeight{ 0.0f };
        float twoAxisBaseGold{ 0.0f };
    };

    struct RawAmmoRecord
    {
        RE::TESAmmo* form{ nullptr };
        float rawDamage{ 0.0f };
        std::int32_t rawValue{ 0 };
        bool isBolt{ false };
        std::int8_t materialTier{ -1 };
        bool excluded{ true };
        bool excludeWeightValue{ false };
        float twoAxisBaseDamage{ 0.0f };
        std::int32_t twoAxisBaseGold{ 0 };
    };

    std::vector<RawArmourRecord> g_armours;
    std::vector<RawWeaponRecord> g_weapons;
    std::vector<RawAmmoRecord> g_ammos;
    std::atomic_bool g_baselinesCaptured{ false };
    std::atomic_bool g_classified{ false };

    [[nodiscard]] float ComputeMedian(std::vector<float>& a_values, float a_fallback) noexcept
    {
        if (a_values.empty()) {
            return a_fallback;
        }
        std::ranges::sort(a_values);
        const std::size_t n = a_values.size();
        if ((n & 1u) != 0u) {
            return a_values[n / 2u];
        }
        return 0.5f * (a_values[(n / 2u) - 1u] + a_values[n / 2u]);
    }

    [[nodiscard]] std::int32_t ComputeTargetGold(
        std::int32_t a_rawValue,
        float a_origMedian,
        float a_twoAxisGold,
        bool a_isArtifact,
        bool a_isEnchanted,
        bool a_hasTier,
        bool a_isArmour,
        bool a_armourRoundTo5,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        auto roundFn = [&](float a_val) noexcept -> std::int32_t {
            return a_isArmour ? GearLadders::RoundArmourGold(a_val, a_armourRoundTo5) : GearLadders::RoundWeaponGold(a_val);
        };

        if (a_isArtifact) {
            const float ratio = (a_tuning.preserveUniqueArtifactRatios && a_origMedian > 0.0f && a_rawValue > 0)
                                    ? std::clamp(static_cast<float>(a_rawValue) / a_origMedian, 1.0f, 3.0f)
                                    : 1.0f;
            return std::max(a_rawValue, roundFn(a_twoAxisGold * ratio));
        }

        if (a_hasTier && !a_isEnchanted && a_rawValue > 0 && a_origMedian > 0.0f) {
            const float scaled = GearLadders::ApplyUniquenessRatio(
                static_cast<float>(a_rawValue),
                a_origMedian,
                a_twoAxisGold,
                false,
                a_tuning);
            return roundFn(scaled);
        }

        return roundFn(a_twoAxisGold);
    }

    void ClassifyArmours()
    {
        using namespace GearLadders;

        std::array<std::array<std::vector<float>, ARMOUR_SLOTS>, LIGHT_TIERS> lightArS{}, lightWtS{}, lightAuS{};
        std::array<std::array<std::vector<float>, ARMOUR_SLOTS>, HEAVY_TIERS> heavyArS{}, heavyWtS{}, heavyAuS{};

        for (auto& rec : g_armours) {
            const auto cls = GearClassifier::ClassifyArmour(rec.form, rec.rawRatingX100);
            rec.excluded = cls.excluded || rec.rawRatingX100 == 0u;
            rec.excludeWeightValue = cls.excludeWeightValue;
            rec.armourClass = cls.armourClass;
            rec.slot = cls.slot;
            rec.materialTier = cls.materialTier;
            rec.isArtifact = cls.isArtifact;
            if (rec.excluded) {
                continue;
            }

            const auto slotIdx = static_cast<std::size_t>(rec.slot);
            if (slotIdx < ARMOUR_SLOTS && rec.materialTier >= 0 && rec.form->formEnchanting == nullptr && !rec.isArtifact) {
                const auto t = static_cast<std::size_t>(rec.materialTier);
                if (rec.armourClass == ArmourClass::kLight && t < LIGHT_TIERS) {
                    lightArS[t][slotIdx].push_back(rec.rawAR);
                    if (rec.rawWeight > 0.0f) lightWtS[t][slotIdx].push_back(rec.rawWeight);
                    if (rec.rawValue > 0) lightAuS[t][slotIdx].push_back(static_cast<float>(rec.rawValue));
                } else if (rec.armourClass == ArmourClass::kHeavy && t < HEAVY_TIERS) {
                    heavyArS[t][slotIdx].push_back(rec.rawAR);
                    if (rec.rawWeight > 0.0f) heavyWtS[t][slotIdx].push_back(rec.rawWeight);
                    if (rec.rawValue > 0) heavyAuS[t][slotIdx].push_back(static_cast<float>(rec.rawValue));
                }
            }
        }

        std::array<std::array<float, ARMOUR_SLOTS>, LIGHT_TIERS> lightArM{}, lightWtM{}, lightAuM{};
        for (std::size_t t = 0; t < LIGHT_TIERS; ++t) {
            for (std::size_t s = 0; s < ARMOUR_SLOTS; ++s) {
                lightArM[t][s] = ComputeMedian(lightArS[t][s], VanillaLightFallbackAR()[t][s]);
                lightWtM[t][s] = ComputeMedian(lightWtS[t][s], LightArmourWeight()[t][s]);
                lightAuM[t][s] = ComputeMedian(lightAuS[t][s], LightArmourGold()[t][s]);
            }
        }

        std::array<std::array<float, ARMOUR_SLOTS>, HEAVY_TIERS> heavyArM{}, heavyWtM{}, heavyAuM{};
        for (std::size_t t = 0; t < HEAVY_TIERS; ++t) {
            for (std::size_t s = 0; s < ARMOUR_SLOTS; ++s) {
                heavyArM[t][s] = ComputeMedian(heavyArS[t][s], VanillaHeavyFallbackAR()[t][s]);
                heavyWtM[t][s] = ComputeMedian(heavyWtS[t][s], HeavyArmourWeight()[t][s]);
                heavyAuM[t][s] = ComputeMedian(heavyAuS[t][s], HeavyArmourGold()[t][s]);
            }
        }

        for (auto& rec : g_armours) {
            if (rec.excluded || rec.armourClass == ArmourClass::kClothing) {
                rec.twoAxisBaseAR = rec.rawAR;
                rec.twoAxisBaseWeight = rec.rawWeight;
                rec.twoAxisBaseGold = static_cast<float>(rec.rawValue);
                continue;
            }

            const std::size_t sIdx = rec.slot == ArmourSlot::kAccessory
                                         ? static_cast<std::size_t>(ArmourSlot::kHelmet)
                                         : static_cast<std::size_t>(rec.slot);
            if (rec.armourClass == ArmourClass::kLight) {
                if (rec.materialTier >= 0 && static_cast<std::size_t>(rec.materialTier) < LIGHT_TIERS) {
                    const auto t = static_cast<std::size_t>(rec.materialTier);
                    rec.cellOrigARMedian = lightArM[t][sIdx];
                    rec.cellOrigWeightMedian = lightWtM[t][sIdx];
                    rec.cellOrigGoldMedian = lightAuM[t][sIdx];
                    rec.twoAxisBaseAR = LightArmourAR()[t][sIdx];
                    rec.twoAxisBaseWeight = LightArmourWeight()[t][sIdx];
                    rec.twoAxisBaseGold = LightArmourGold()[t][sIdx];
                    rec.roundGoldTo5 = (t >= 4u);
                } else {
                    std::array<float, LIGHT_TIERS> origAr{}, targAr{}, targWt{}, targAu{};
                    for (std::size_t t = 0; t < LIGHT_TIERS; ++t) {
                        origAr[t] = VanillaLightFallbackAR()[t][sIdx];
                        targAr[t] = LightArmourAR()[t][sIdx];
                        targWt[t] = LightArmourWeight()[t][sIdx];
                        targAu[t] = LightArmourGold()[t][sIdx];
                    }
                    rec.twoAxisBaseAR = InterpolateAlongCurve(rec.rawAR, origAr.data(), targAr.data(), LIGHT_TIERS);
                    rec.twoAxisBaseWeight = InterpolateAlongCurve(rec.rawAR, origAr.data(), targWt.data(), LIGHT_TIERS);
                    rec.twoAxisBaseGold = InterpolateAlongCurve(rec.rawAR, origAr.data(), targAu.data(), LIGHT_TIERS);
                    rec.roundGoldTo5 = (rec.twoAxisBaseGold >= 145.0f);
                }
            } else {
                if (rec.materialTier >= 0 && static_cast<std::size_t>(rec.materialTier) < HEAVY_TIERS) {
                    const auto t = static_cast<std::size_t>(rec.materialTier);
                    rec.cellOrigARMedian = heavyArM[t][sIdx];
                    rec.cellOrigWeightMedian = heavyWtM[t][sIdx];
                    rec.cellOrigGoldMedian = heavyAuM[t][sIdx];
                    rec.twoAxisBaseAR = HeavyArmourAR()[t][sIdx];
                    rec.twoAxisBaseWeight = HeavyArmourWeight()[t][sIdx];
                    rec.twoAxisBaseGold = HeavyArmourGold()[t][sIdx];
                    rec.roundGoldTo5 = (t >= 3u);
                } else {
                    std::array<float, HEAVY_TIERS> origAr{}, targAr{}, targWt{}, targAu{};
                    for (std::size_t t = 0; t < HEAVY_TIERS; ++t) {
                        origAr[t] = VanillaHeavyFallbackAR()[t][sIdx];
                        targAr[t] = HeavyArmourAR()[t][sIdx];
                        targWt[t] = HeavyArmourWeight()[t][sIdx];
                        targAu[t] = HeavyArmourGold()[t][sIdx];
                    }
                    rec.twoAxisBaseAR = InterpolateAlongCurve(rec.rawAR, origAr.data(), targAr.data(), HEAVY_TIERS);
                    rec.twoAxisBaseWeight = InterpolateAlongCurve(rec.rawAR, origAr.data(), targWt.data(), HEAVY_TIERS);
                    rec.twoAxisBaseGold = InterpolateAlongCurve(rec.rawAR, origAr.data(), targAu.data(), HEAVY_TIERS);
                    rec.roundGoldTo5 = (rec.twoAxisBaseGold >= 110.0f);
                }
            }
        }
    }

    void ClassifyWeapons()
    {
        using namespace GearLadders;

        std::array<std::array<std::vector<float>, WEAPON_TIERS>, ARCHETYPE_COUNT> dmgS{}, wtS{}, auS{};
        for (auto& rec : g_weapons) {
            const auto cls = GearClassifier::ClassifyWeapon(rec.form, rec.rawDamage);
            if (rec.form) {
                GearClassifier::PublishWeaponProfile(rec.form->GetFormID(), cls.damageProfile);
            }
            rec.excluded = cls.excluded || rec.rawDamage == 0u;
            rec.excludeWeightValue = cls.excludeWeightValue;
            rec.archetype = cls.archetype;
            rec.materialTier = cls.materialTier;
            rec.isArtifact = cls.isArtifact;
            if (rec.excluded) {
                continue;
            }

            if (rec.materialTier >= 0 && static_cast<std::size_t>(rec.materialTier) < WEAPON_TIERS &&
                rec.form->formEnchanting == nullptr && !rec.isArtifact) {
                const auto a = static_cast<std::size_t>(rec.archetype);
                const auto t = static_cast<std::size_t>(rec.materialTier);
                dmgS[a][t].push_back(static_cast<float>(rec.rawDamage));
                if (rec.rawWeight > 0.0f) wtS[a][t].push_back(rec.rawWeight);
                if (rec.rawValue > 0) auS[a][t].push_back(static_cast<float>(rec.rawValue));
            }
        }

        std::array<std::array<float, WEAPON_TIERS>, ARCHETYPE_COUNT> dmgM{}, wtM{}, auM{};
        for (std::size_t a = 0; a < ARCHETYPE_COUNT; ++a) {
            const auto arch = static_cast<WeaponArchetype>(a);
            for (std::size_t t = 0; t < WEAPON_TIERS; ++t) {
                const auto ti = static_cast<std::int8_t>(t);
                dmgM[a][t] = ComputeMedian(dmgS[a][t], VanillaWeaponFallbackDamage(arch, ti));
                wtM[a][t] = ComputeMedian(wtS[a][t], TwoAxisWeaponWeight(arch, ti));
                auM[a][t] = ComputeMedian(auS[a][t], static_cast<float>(TwoAxisWeaponGold(arch, ti)));
            }
        }

        for (auto& rec : g_weapons) {
            if (rec.excluded) {
                continue;
            }
            const auto a = static_cast<std::size_t>(rec.archetype);
            if (rec.materialTier >= 0 && static_cast<std::size_t>(rec.materialTier) < WEAPON_TIERS) {
                const auto t = static_cast<std::size_t>(rec.materialTier);
                rec.cellOrigDamageMedian = dmgM[a][t];
                rec.cellOrigWeightMedian = wtM[a][t];
                rec.cellOrigGoldMedian = auM[a][t];
                rec.twoAxisBaseDamage = TwoAxisWeaponDamage(rec.archetype, rec.materialTier);
                rec.twoAxisBaseWeight = TwoAxisWeaponWeight(rec.archetype, rec.materialTier);
                rec.twoAxisBaseGold = static_cast<float>(TwoAxisWeaponGold(rec.archetype, rec.materialTier));
            } else {
                std::array<float, WEAPON_TIERS> origRow{}, targDmg{}, targWt{}, targAu{};
                for (std::size_t t = 0; t < WEAPON_TIERS; ++t) {
                    const auto ti = static_cast<std::int8_t>(t);
                    origRow[t] = VanillaWeaponFallbackDamage(rec.archetype, ti);
                    targDmg[t] = TwoAxisWeaponDamage(rec.archetype, ti);
                    targWt[t] = TwoAxisWeaponWeight(rec.archetype, ti);
                    targAu[t] = static_cast<float>(TwoAxisWeaponGold(rec.archetype, ti));
                }
                const float rawD = static_cast<float>(rec.rawDamage);
                rec.twoAxisBaseDamage = InterpolateAlongCurve(rawD, origRow.data(), targDmg.data(), WEAPON_TIERS);
                rec.twoAxisBaseWeight = InterpolateAlongCurve(rawD, origRow.data(), targWt.data(), WEAPON_TIERS);
                rec.twoAxisBaseGold = InterpolateAlongCurve(rawD, origRow.data(), targAu.data(), WEAPON_TIERS);
            }
        }
    }

    void ClassifyAmmos()
    {
        using namespace GearLadders;

        constexpr std::array<float, 2> kOrigArrowAnchor = { 8.0f, 24.0f };
        constexpr std::array<float, 2> kTargArrowAnchor = { 9.0f, 23.0f };
        constexpr std::array<float, 2> kOrigBoltAnchor = { 10.0f, 14.0f };
        constexpr std::array<float, 2> kTargBoltAnchor = { 11.0f, 17.0f };
        constexpr std::array<float, 2> kTargArrowGoldAnchor = { 1.0f, 10.0f };
        constexpr std::array<float, 2> kTargBoltGoldAnchor = { 2.0f, 7.0f };

        for (auto& rec : g_ammos) {
            const auto cls = GearClassifier::ClassifyAmmo(rec.form, rec.rawDamage);
            rec.excluded = cls.excluded || rec.rawDamage <= 0.0f;
            rec.excludeWeightValue = cls.excludeWeightValue;
            rec.isBolt = cls.isBolt;
            rec.materialTier = cls.materialTier;
            if (rec.excluded) {
                continue;
            }

            if (rec.materialTier >= 0 && static_cast<std::size_t>(rec.materialTier) < AMMO_TIERS) {
                rec.twoAxisBaseDamage = rec.isBolt ? BoltDamage(rec.materialTier) : ArrowDamage(rec.materialTier);
                rec.twoAxisBaseGold = rec.isBolt ? BoltGold(rec.materialTier) : ArrowGold(rec.materialTier);
            } else if (rec.isBolt) {
                rec.twoAxisBaseDamage = std::round(
                    InterpolateAlongCurve(rec.rawDamage, kOrigBoltAnchor.data(), kTargBoltAnchor.data(), 2u));
                rec.twoAxisBaseGold = static_cast<std::int32_t>(std::max(1L, std::lround(
                    InterpolateAlongCurve(rec.rawDamage, kOrigBoltAnchor.data(), kTargBoltGoldAnchor.data(), 2u))));
            } else {
                rec.twoAxisBaseDamage = std::round(
                    InterpolateAlongCurve(rec.rawDamage, kOrigArrowAnchor.data(), kTargArrowAnchor.data(), 2u));
                rec.twoAxisBaseGold = static_cast<std::int32_t>(std::max(1L, std::lround(
                    InterpolateAlongCurve(rec.rawDamage, kOrigArrowAnchor.data(), kTargArrowGoldAnchor.data(), 2u))));
            }
        }
    }
}

namespace GearRepricer
{
    void CaptureRawBaselines()
    {
        if (g_baselinesCaptured.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        auto* dataHandler = RE::TESDataHandler::GetSingleton();
        if (!dataHandler) {
            return;
        }

        const auto& armours = dataHandler->GetFormArray<RE::TESObjectARMO>();
        g_armours.clear();
        g_armours.reserve(armours.size());
        for (auto* armo : armours) {
            if (!armo) {
                continue;
            }
            RawArmourRecord rec{};
            rec.form = armo;
            rec.rawRatingX100 = armo->armorRating;
            rec.rawAR = static_cast<float>(armo->armorRating) * 0.01f;
            rec.rawWeight = armo->weight;
            rec.rawValue = armo->value;
            g_armours.push_back(rec);
        }

        const auto& weapons = dataHandler->GetFormArray<RE::TESObjectWEAP>();
        g_weapons.clear();
        g_weapons.reserve(weapons.size());
        for (auto* weap : weapons) {
            if (!weap) {
                continue;
            }
            RawWeaponRecord rec{};
            rec.form = weap;
            rec.rawDamage = weap->attackDamage;
            rec.rawWeight = weap->weight;
            rec.rawValue = weap->value;
            g_weapons.push_back(rec);
        }

        const auto& ammos = dataHandler->GetFormArray<RE::TESAmmo>();
        g_ammos.clear();
        g_ammos.reserve(ammos.size());
        for (auto* ammo : ammos) {
            if (!ammo) {
                continue;
            }
            RawAmmoRecord rec{};
            rec.form = ammo;
            rec.rawDamage = ammo->GetRuntimeData().data.damage;
            rec.rawValue = ammo->value;
            g_ammos.push_back(rec);
        }

        logger::info(
            "GearRepricer: captured pre-mutator AR/damage/weight/value baselines (ARMO={}, WEAP={}, AMMO={}).",
            g_armours.size(),
            g_weapons.size(),
            g_ammos.size());
    }

    void ClassifyAndPriceFromBaselines()
    {
        if (!g_baselinesCaptured.load(std::memory_order_acquire)) {
            CaptureRawBaselines();
        }

        GearClassifier::BeginClassification(g_weapons.size());
        ClassifyArmours();
        ClassifyWeapons();
        ClassifyAmmos();
        GearClassifier::FinalizeClassification();

        std::size_t activeAr = 0, activeWeap = 0, activeAmmo = 0;
        for (const auto& r : g_armours) activeAr += !r.excluded ? 1u : 0u;
        for (const auto& r : g_weapons) activeWeap += !r.excluded ? 1u : 0u;
        for (const auto& r : g_ammos) activeAmmo += !r.excluded ? 1u : 0u;

        g_classified.store(true, std::memory_order_release);
        logger::info(
            "GearRepricer: classified playable gear post-KID (ARMO={}, WEAP={}, AMMO={}).",
            activeAr,
            activeWeap,
            activeAmmo);
    }

    bool IsClassified() noexcept
    {
        return g_classified.load(std::memory_order_acquire);
    }

    void ReapplyAllOnMainThread()
    {
        if (!g_classified.load(std::memory_order_acquire)) {
            return;
        }
        const auto tuning = Settings::Snapshot();

        for (const auto& rec : g_armours) {
            if (!rec.form || rec.excluded) {
                continue;
            }
            if (!tuning.enabled || !tuning.gearMitigationEnabled || !tuning.armourRepricing) {
                rec.form->armorRating = rec.rawRatingX100;
                rec.form->weight = rec.rawWeight;
                rec.form->value = rec.rawValue;
                continue;
            }

            float targetAR = rec.twoAxisBaseAR;
            if (rec.armourClass == ArmourClass::kClothing) {
                targetAR = rec.rawAR * tuning.armouredClothingScale;
            } else {
                if (rec.materialTier >= 0) {
                    targetAR = GearLadders::ApplyUniquenessRatio(
                        rec.rawAR,
                        rec.cellOrigARMedian,
                        rec.twoAxisBaseAR,
                        rec.isArtifact,
                        tuning);
                }
                const float ladderScale = rec.armourClass == ArmourClass::kHeavy
                                              ? tuning.heavyArmourLadderScale
                                              : tuning.lightArmourLadderScale;
                targetAR *= ladderScale;
            }

            // TESObjectARMO::armorRating (+0x200) stores CK AR * 100 read via uint16_t MOVZX in AE 16017+0x34 (CommonLibSSE-NG/include/RE/T/TESObjectARMO.h:76).
            const long scaledX100 = std::clamp(std::lround(targetAR) * 100L, 100L, 65500L);
            rec.form->armorRating = static_cast<std::uint32_t>(scaledX100);

            if (rec.armourClass != ArmourClass::kClothing && !rec.excludeWeightValue && tuning.repriceWeights && rec.rawWeight > 0.0f) {
                const float rawW = rec.materialTier >= 0
                                       ? GearLadders::ApplyUniquenessRatio(
                                             rec.rawWeight,
                                             rec.cellOrigWeightMedian,
                                             rec.twoAxisBaseWeight,
                                             rec.isArtifact,
                                             tuning)
                                       : rec.twoAxisBaseWeight;
                const float step = rec.armourClass == ArmourClass::kLight ? 0.25f : 0.5f;
                rec.form->weight = GearLadders::SnapWeight(rawW, step);
            } else {
                rec.form->weight = rec.rawWeight;
            }

            if (rec.armourClass != ArmourClass::kClothing && !rec.excludeWeightValue && tuning.repriceGoldValues) {
                rec.form->value = ComputeTargetGold(
                    rec.rawValue,
                    rec.cellOrigGoldMedian,
                    rec.twoAxisBaseGold,
                    rec.isArtifact,
                    rec.form->formEnchanting != nullptr,
                    rec.materialTier >= 0,
                    true,
                    rec.roundGoldTo5,
                    tuning);
            } else {
                rec.form->value = rec.rawValue;
            }
        }

        const float diffWeapMult = Difficulty::EffectiveWeaponDamageMult(tuning);
        for (const auto& rec : g_weapons) {
            if (!rec.form || rec.excluded) {
                continue;
            }
            if (!tuning.enabled) {
                rec.form->attackDamage = rec.rawDamage;
                rec.form->weight = rec.rawWeight;
                rec.form->value = rec.rawValue;
                continue;
            }

            float baseDmg = static_cast<float>(rec.rawDamage);
            if (tuning.gearMitigationEnabled && tuning.weaponRepricing) {
                baseDmg = rec.materialTier >= 0
                              ? GearLadders::ApplyUniquenessRatio(
                                    static_cast<float>(rec.rawDamage),
                                    rec.cellOrigDamageMedian,
                                    rec.twoAxisBaseDamage,
                                    rec.isArtifact,
                                    tuning)
                              : rec.twoAxisBaseDamage;
                baseDmg *= tuning.weaponLadderScale;
            }
            const long finalDmg = std::clamp(std::lround(baseDmg * diffWeapMult), 1L, 65535L);
            rec.form->attackDamage = static_cast<std::uint16_t>(finalDmg);

            if (tuning.gearMitigationEnabled && tuning.weaponRepricing && !rec.excludeWeightValue && tuning.repriceWeights && rec.rawWeight > 0.0f) {
                const float rawW = rec.materialTier >= 0
                                       ? GearLadders::ApplyUniquenessRatio(
                                             rec.rawWeight,
                                             rec.cellOrigWeightMedian,
                                             rec.twoAxisBaseWeight,
                                             rec.isArtifact,
                                             tuning)
                                       : rec.twoAxisBaseWeight;
                rec.form->weight = GearLadders::SnapWeight(rawW, 0.5f);
            } else {
                rec.form->weight = rec.rawWeight;
            }

            if (tuning.gearMitigationEnabled && tuning.weaponRepricing && !rec.excludeWeightValue && tuning.repriceGoldValues) {
                rec.form->value = ComputeTargetGold(
                    rec.rawValue,
                    rec.cellOrigGoldMedian,
                    rec.twoAxisBaseGold,
                    rec.isArtifact,
                    rec.form->formEnchanting != nullptr,
                    rec.materialTier >= 0,
                    false,
                    false,
                    tuning);
            } else {
                rec.form->value = rec.rawValue;
            }
        }

        const float diffAmmoMult = Difficulty::EffectiveAmmoDamageMult(tuning);
        for (const auto& rec : g_ammos) {
            if (!rec.form || rec.excluded) {
                continue;
            }
            if (!tuning.enabled) {
                rec.form->GetRuntimeData().data.damage = rec.rawDamage;
                rec.form->value = rec.rawValue;
                continue;
            }

            float baseAmmo = rec.rawDamage;
            if (tuning.gearMitigationEnabled && tuning.ammoRepricing) {
                baseAmmo = rec.twoAxisBaseDamage * tuning.ammoLadderScale;
            }
            rec.form->GetRuntimeData().data.damage = std::clamp(baseAmmo * diffAmmoMult, 0.5f, 5000.0f);

            if (tuning.gearMitigationEnabled && tuning.ammoRepricing && !rec.excludeWeightValue && tuning.repriceGoldValues) {
                rec.form->value = std::max<std::int32_t>(1, rec.twoAxisBaseGold);
            } else {
                rec.form->value = rec.rawValue;
            }
        }
    }

    void InvalidateLoadedActorArmourCachesOnMainThread()
    {
        if (!Settings::IsInGameSession()) {
            return;
        }
        auto* ui = RE::UI::GetSingleton();
        if (ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME)) {
            return;
        }

        // Negative equippedWeight forces Actor::GetEquippedWeight to recompute CalcEquippedWeight on next query (CommonLibSSE-NG/src/RE/A/Actor.cpp:550-556).
        auto invalidateActor = [](RE::Actor* a_actor) {
            if (!a_actor) {
                return;
            }
            a_actor->GetActorRuntimeData().equippedWeight = -1.0f;
            a_actor->OnArmorActorValueChanged();
        };

        invalidateActor(RE::PlayerCharacter::GetSingleton());

        if (auto* lists = RE::ProcessLists::GetSingleton()) {
            constexpr std::size_t MAX_HIGH_ACTORS = 256u;
            std::size_t visited = 0;
            for (auto& handle : lists->highActorHandles) {
                if (++visited > MAX_HIGH_ACTORS) {
                    break;
                }
                if (const auto actor = handle.get()) {
                    invalidateActor(actor.get());
                }
            }
        }
    }
}
