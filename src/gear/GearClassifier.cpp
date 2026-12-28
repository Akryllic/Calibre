#include "PCH.h"
#include "GearClassifier.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <string>
#include <string_view>
#include <unordered_map>

#include "CoreForms.h"
#include "GearMatchUtil.h"
#include "logger.h"

namespace
{
    using namespace GearClassifier::Detail;

    constexpr RE::FormID KW_ACTOR_TYPE_NPC = 0x00013794;
    constexpr RE::FormID KW_ACTOR_TYPE_DWARVEN = 0x0001397A;
    constexpr RE::FormID WEAP_UNARMED = 0x000001F4;
    constexpr RE::FormID AMMO_BOUND_ARROW = 0x0010B0A7;

    RE::BGSKeyword* g_kwActorTypeNpc{ nullptr };
    RE::BGSKeyword* g_kwActorTypeDwarven{ nullptr };

    // Populated once at post-KID startup before g_profilesReady releases, then read-only on combat threads.
    std::unordered_map<RE::FormID, std::uint8_t> g_weaponProfileMap;
    std::atomic_bool g_profilesReady{ false };

    struct TierRule
    {
        std::int8_t tier;
        std::initializer_list<std::string_view> keywords;
    };

    [[nodiscard]] GearClassifier::ArmourSlot ClassifyArmourSlot(std::uint32_t a_slotMask) noexcept
    {
        using GearClassifier::ArmourSlot;
        if ((a_slotMask & (1u << 9)) != 0u) return ArmourSlot::kShield;
        if ((a_slotMask & (1u << 2)) != 0u) return ArmourSlot::kCuirass;
        if ((a_slotMask & ((1u << 7) | (1u << 8))) != 0u) return ArmourSlot::kBoots;
        if ((a_slotMask & ((1u << 3) | (1u << 4))) != 0u) return ArmourSlot::kGauntlets;
        if ((a_slotMask & ((1u << 0) | (1u << 1) | (1u << 12))) != 0u) return ArmourSlot::kHelmet;
        return ArmourSlot::kAccessory;
    }

    [[nodiscard]] std::int8_t MatchLightArmourMaterial(const KeywordSet& a_kws) noexcept
    {
        static constexpr TierRule kRules[] = {
            { 6, { "armormaterialdragonscale", "ccbgssse025_armormaterialamber", "ocf_armormaterialdragonscale", "ocf_armormaterialamber" } },
            { 5, { "armormaterialglass", "dlc2armormaterialstalhrimlight", "ocf_armormaterialglass", "ocf_armormaterialstalhrim" } },
            { 4, { "armormaterialscaled", "armormaterialelvengilded", "ccbgssse025_armormaterialdark", "armornightingale", "armormaterialthievesguildleader", "ocf_armormaterialscaled", "ocf_armormaterialdarkseducer" } },
            { 3, { "armormaterialelven", "dlc2armormaterialchitinlight", "dlc1armormaterialdawnguard", "ocf_armormaterialelven", "ocf_armormaterialchitin", "ocf_armormaterialdawnguard" } },
            { 2, { "armormaterialleather", "waf_armormaterialforsworn", "armormaterialforsworn", "cyrarmormaterialchainmail", "ocf_armormaterialchainmail", "dlc2armormaterialbonemoldlight", "dlc1armormaterialvampire", "dlc2armormaterialmoragtong", "armordarkbrotherhood", "armormaterialthievesguild", "ocf_armormaterialleather", "ocf_armormaterialforsworn" } },
            { 1, { "armormaterialstudded", "armormaterialimperiallight", "armormaterialimperialstudded", "armormaterialstormcloak", "armormaterialguard", "waf_armormaterialguard", "ocf_armormaterialstudded" } },
            { 0, { "armormaterialhide", "waf_armormaterialfur", "armormaterialfur", "ocf_armormaterialhide", "ocf_armormaterialfur" } },
        };
        for (const auto& rule : kRules) {
            if (a_kws.HasAny(rule.keywords)) {
                return rule.tier;
            }
        }
        return -1;
    }

    [[nodiscard]] std::int8_t MatchHeavyArmourMaterial(const KeywordSet& a_kws) noexcept
    {
        // Order SteelPlate and IronBanded ahead of plain Steel and Iron so compound tags never mis-tier down.
        static constexpr TierRule kRules[] = {
            { 9, { "ccbgssse025_armormaterialmadness", "ocf_armormaterialmadness" } },
            { 8, { "armormaterialdaedric", "ocf_armormaterialdaedric" } },
            { 7, { "armormaterialdragonplate", "dlc2armormaterialstalhrimheavy", "ocf_armormaterialdragonplate", "ocf_armormaterialstalhrim" } },
            { 6, { "armormaterialebony", "dlc1armormaterielfalmerheavy", "dlc1armormaterialfalmerheavy", "ocf_armormaterialebony" } },
            { 5, { "armormaterialorcish", "dlc2armormaterialnordicheavy", "ccbgssse025_armormaterialgolden", "ocf_armormaterialorcish", "ocf_armormaterialnordic", "ocf_armormaterialgoldensaint" } },
            { 4, { "armormaterialsteelplate", "dlc2armormaterialchitinheavy", "waf_armormaterialblades", "armormaterialblades", "ocf_armormaterialsteelplate", "ocf_armormaterialblades" } },
            { 3, { "armormaterialdwarven", "dlc1armormaterialdawnguard", "dlc1armormaterialfalmerhardened", "ocf_armormaterialdwarven", "ocf_armormaterialdawnguard" } },
            { 2, { "armormaterialsteel", "ocf_armormaterialsteel" } },
            { 1, { "armormaterialironbanded", "dlc2armormaterialbonemoldheavy", "dlc1armormaterielfalmerheavyoriginal", "dlc1armormaterialfalmerheavyoriginal", "ocf_armormaterialbonemold" } },
            { 0, { "armormaterialiron", "armormaterialimperialheavy", "dlc1armormaterialhunter", "waf_armormaterialdraugr", "armormaterialdraugr", "ocf_armormaterialiron", "ocf_armormaterialancientnord" } },
        };
        for (const auto& rule : kRules) {
            if (a_kws.HasAny(rule.keywords)) {
                return rule.tier;
            }
        }
        return -1;
    }

    // Returns 0..9 corresponding to T1 Iron .. T10 Madness, or -1 if untagged.
    [[nodiscard]] std::int8_t MatchWeaponMaterialT1ToT10(const KeywordSet& a_kws) noexcept
    {
        static constexpr TierRule kRules[] = {
            { 9, { "ccbgssse025_weapmaterialmadness", "ocf_weapmaterialmadness" } },
            { 8, { "dlc1weapmaterialdragonbone", "weapmaterialdragonbone", "ccbgssse025_weapmaterialamber", "ocf_weapmaterialdragonbone", "ocf_weapmaterialamber" } },
            { 7, { "weapmaterialdaedric", "ocf_weapmaterialdaedric" } },
            { 6, { "weapmaterialebony", "dlc2weaponmaterialstalhrim", "weapmaterialstalhrim", "ocf_weapmaterialebony", "ocf_weapmaterialstalhrim" } },
            { 5, { "weapmaterialglass", "weapmaterialfalmerhoned", "ccbgssse025_weapmaterialdark", "ocf_weapmaterialglass", "ocf_weapmaterialdarkseducer" } },
            { 4, { "weapmaterialelven", "waf_weapmaterialskyforgesteel", "ccbgssse025_weapmaterialgolden", "ocf_weapmaterialelven", "ocf_weapmaterialgoldensaint" } },
            { 3, { "weapmaterialdwarven", "dlc2weaponmaterialnordic", "weapmaterialdraugrhoned", "dlc1dawnguarditem", "waf_weapmaterialdawnguard", "ocf_weapmaterialdwarven", "ocf_weapmaterialnordic", "ocf_weapmaterialdawnguard" } },
            { 2, { "weapmaterialorcish", "weapmaterialfalmer", "waf_weapmaterialbonemold", "ocf_weapmaterialorcish", "ocf_weapmaterialfalmer", "ocf_weapmaterialbonemold" } },
            { 1, { "weapmaterialsteel", "weapmaterialimperial", "weapmaterialsilver", "weapmaterialdraugr", "ocf_weapmaterialsteel", "ocf_weapmaterialsilver" } },
            { 0, { "weapmaterialiron", "weapmaterialwood", "waf_weapmaterialforsworn", "waf_weapmaterialancientnord", "ocf_weapmaterialiron", "ocf_weapmaterialwood", "ocf_weapmaterialforsworn" } },
        };
        for (const auto& rule : kRules) {
            if (a_kws.HasAny(rule.keywords)) {
                return rule.tier;
            }
        }
        return -1;
    }

    [[nodiscard]] bool IsPrimitiveWeapon(
        const KeywordSet& a_kws,
        std::string_view a_edid,
        std::string_view a_name) noexcept
    {
        return a_kws.HasAny({ "weapmaterialwood", "ocf_weapmaterialwood", "waf_weapmaterialforsworn", "ocf_weapmaterialforsworn" }) ||
               HasAnySubstr(a_edid, a_name, { "forsworn", "practice", "rusted", "rusty", "shiv" });
    }

    [[nodiscard]] bool IsExcludedWeapon(
        const RE::TESObjectWEAP* a_weapon,
        std::uint16_t a_rawAttackDamage,
        const KeywordSet& a_kws)
    {
        if (!a_weapon) {
            return true;
        }
        if ((a_weapon->formFlags & (RE::TESObjectWEAP::RecordFlags::kDeleted |
                                    RE::TESObjectWEAP::RecordFlags::kIgnored |
                                    RE::TESObjectWEAP::RecordFlags::kNonPlayable)) != 0u) {
            return true;
        }
        if (!a_weapon->GetPlayable() ||
            a_weapon->weaponData.flags.any(RE::TESObjectWEAP::Data::Flag::kNonPlayable) ||
            a_weapon->weaponData.flags.any(RE::TESObjectWEAP::Data::Flag::kEmbeddedWeapon)) {
            return true;
        }
        // Never exclude Flag2::kNotUsedInNormalCombat (0x40); DLC2BloodskalBlade, Sunder, and Keening set it.
        if (a_weapon->GetFormID() == WEAP_UNARMED) {
            return true;
        }
        if (a_weapon->IsStaff() || a_kws.HasAny({ "weaptypestaff", "ocf_weaptypestaff2h" })) {
            return true;
        }
        if (CoreForms::IsExcludedGearForm(a_weapon)) {
            return true;
        }
        if (a_weapon->IsBound() ||
            a_kws.HasAny({ "poe_k_boundweapon", "ocf_weapbound", "lc_boundweapon", "mag_weaptypebound" })) {
            return true;
        }
        if (a_rawAttackDamage == 0u || a_rawAttackDamage >= 500u) {
            return true;
        }
        const bool isMartialFist = a_kws.HasAny({ "weaptypeclaw", "ocf_weaptypeclaw1h", "weaptypecestus", "ocf_weaptypecestus1h" });
        if (a_weapon->IsHandToHandMelee() && !isMartialFist) {
            return true;
        }
        if (a_kws.HasAny({ "ocf_weaptypefishingrod1h", "ocf_weaptypecutlery1h" })) {
            return true;
        }
        if (a_rawAttackDamage <= 7u && a_kws.HasAny({ "vendoritemtool", "ocf_weaptypetool1h" })) {
            return true;
        }

        const auto edid = LowerAscii(a_weapon->GetFormEditorID());
        const auto name = LowerAscii(a_weapon->GetFullName());
        if (name.empty() && a_weapon->GetWeight() <= 0.0f) {
            return true;
        }
        if (ContainsCI(edid, "fishingrod") || ContainsCI(name, "fishing rod") || ContainsCI(edid, "fishingpole") ||
            ContainsCI(edid, "dummy") || ContainsCI(edid, "gastrap") || ContainsCI(edid, "darttrap")) {
            return true;
        }
        if (edid.starts_with("crgiant") || edid.starts_with("dlc1frostgiant") ||
            edid.starts_with("crdraugr") || edid.starts_with("cratronach") ||
            edid.starts_with("crdwarven") || edid.starts_with("crfalmer")) {
            return true;
        }
        if (a_rawAttackDamage <= 7u &&
            (edid == "weappickaxe" || edid == "axe01" || edid == "dunvolunruudpickaxe" ||
             edid == "dlc2dunkolbjornralispickaxe" || edid == "dlc2rr03nordpickaxe" || edid == "dlc2ancientnordpickaxe" ||
             ContainsCI(name, "pickaxe") || name == "woodcutter's axe")) {
            return true;
        }
        if (a_rawAttackDamage <= 5u &&
            (ContainsCI(edid, "woodensword") || ContainsCI(edid, "toysword") ||
             ContainsCI(edid, "forkofhorripilation") || ContainsCI(edid, "weapbasicfork") ||
             ContainsCI(edid, "weapbasicknife") ||
             name == "fork" || name == "knife" || name == "wooden sword")) {
            return true;
        }
        return false;
    }

    [[nodiscard]] CalibreGLDamageProfile ProfileForArchetype(
        GearClassifier::WeaponArchetype a_archetype,
        bool a_isCestus) noexcept
    {
        static constexpr std::array<CalibreGLDamageProfile, static_cast<std::size_t>(GearClassifier::WeaponArchetype::kCount)> kProfiles = {
            kCalibreGLProfile_Slash,         // kDagger1H
            kCalibreGLProfile_Slash,         // kRapier1H
            kCalibreGLProfile_Slash,         // kClaw1H
            kCalibreGLProfile_Slash,         // kWhip1H
            kCalibreGLProfile_Slash,         // kKatana1H
            kCalibreGLProfile_Slash,         // kCurvedSword1H
            kCalibreGLProfile_Slash,         // kSword1H
            kCalibreGLProfile_Blunt,         // kWarPick1H
            kCalibreGLProfile_Hybrid,        // kShortspear1H
            kCalibreGLProfile_Hybrid,        // kWarAxe1H
            kCalibreGLProfile_Blunt,         // kMace1H
            kCalibreGLProfile_Hybrid,        // kPikeFast2H
            kCalibreGLProfile_Blunt,         // kQuarterstaff2H
            kCalibreGLProfile_Slash,         // kDaiKatana2H
            kCalibreGLProfile_Hybrid,        // kHalberd2H
            kCalibreGLProfile_Hybrid,        // kSpearHeavy2H
            kCalibreGLProfile_Slash,         // kGreatsword2H
            kCalibreGLProfile_Hybrid,        // kBattleaxe2H
            kCalibreGLProfile_Blunt,         // kWarhammer2H
            kCalibreGLProfile_BowPierce,     // kShortbow
            kCalibreGLProfile_BowPierce,     // kStandardBow
            kCalibreGLProfile_BowPierce,     // kLongbow
            kCalibreGLProfile_CrossbowBolt,  // kCrossbow
        };
        if (a_isCestus) return kCalibreGLProfile_Unarmed;
        const auto idx = static_cast<std::size_t>(a_archetype);
        return idx < kProfiles.size() ? kProfiles[idx] : kCalibreGLProfile_Hybrid;
    }

    [[nodiscard]] CalibreGLDamageProfile FallbackWeaponTypeProfile(const RE::TESObjectWEAP* a_weapon) noexcept
    {
        if (!a_weapon) return kCalibreGLProfile_Hybrid;
        if (a_weapon->GetFormID() == WEAP_UNARMED || a_weapon->IsHandToHandMelee()) return kCalibreGLProfile_Unarmed;
        switch (a_weapon->GetWeaponType()) {
        case RE::WEAPON_TYPE::kOneHandSword:
        case RE::WEAPON_TYPE::kOneHandDagger:
        case RE::WEAPON_TYPE::kTwoHandSword: return kCalibreGLProfile_Slash;
        case RE::WEAPON_TYPE::kOneHandMace: return kCalibreGLProfile_Blunt;
        case RE::WEAPON_TYPE::kBow: return kCalibreGLProfile_BowPierce;
        case RE::WEAPON_TYPE::kCrossbow: return kCalibreGLProfile_CrossbowBolt;
        default: return kCalibreGLProfile_Hybrid;
        }
    }
}

namespace GearClassifier
{
    void BeginClassification(std::size_t a_weaponCapacity)
    {
        g_profilesReady.store(false, std::memory_order_release);
        g_weaponProfileMap.clear();
        g_weaponProfileMap.reserve(a_weaponCapacity + 1u);
        g_weaponProfileMap[WEAP_UNARMED] = kCalibreGLProfile_Unarmed;

        g_kwActorTypeNpc = RE::TESForm::LookupByID<RE::BGSKeyword>(KW_ACTOR_TYPE_NPC);
        g_kwActorTypeDwarven = RE::TESForm::LookupByID<RE::BGSKeyword>(KW_ACTOR_TYPE_DWARVEN);
    }

    void PublishWeaponProfile(RE::FormID a_formId, CalibreGLDamageProfile a_profile)
    {
        g_weaponProfileMap[a_formId] = a_profile;
    }

    void FinalizeClassification()
    {
        g_profilesReady.store(true, std::memory_order_release);
        logger::info(
            "GearClassifier: indexed {} weapon matchup profiles (ActorTypeNPC={}, ActorTypeDwarven={}).",
            g_weaponProfileMap.size(),
            g_kwActorTypeNpc != nullptr,
            g_kwActorTypeDwarven != nullptr);
    }

    ArmourClassification ClassifyArmour(const RE::TESObjectARMO* a_armour, std::uint32_t a_rawRatingX100)
    {
        ArmourClassification out{};
        if (!a_armour || CoreForms::IsRepriceExcluded(a_armour)) {
            return out;
        }
        if ((a_armour->formFlags & (RE::TESObjectARMO::RecordFlags::kDeleted |
                                    RE::TESObjectARMO::RecordFlags::kIgnored |
                                    RE::TESObjectARMO::RecordFlags::kNonPlayable)) != 0u) {
            return out;
        }
        if (!a_armour->GetPlayable() || a_rawRatingX100 == 0u) {
            return out;
        }
        const std::uint32_t mask = static_cast<std::uint32_t>(a_armour->GetSlotMask().underlying());
        if (mask == 0u) {
            return out;
        }

        const auto kws = ExtractKeywords(a_armour);
        out.excluded = false;
        out.excludeWeightValue = CoreForms::IsWeightValueExcluded(a_armour);
        out.slot = ClassifyArmourSlot(mask);
        out.isArtifact = IsArtifactKeywords(kws);

        if (a_armour->IsClothing()) {
            out.armourClass = ArmourClass::kClothing;
            return out;
        }
        if (a_armour->IsHeavyArmor()) {
            out.armourClass = ArmourClass::kHeavy;
            out.materialTier = MatchHeavyArmourMaterial(kws);
            if (out.materialTier < 0 && a_armour->templateArmor) {
                out.materialTier = MatchHeavyArmourMaterial(ExtractKeywords(a_armour->templateArmor));
            }
            return out;
        }

        out.armourClass = ArmourClass::kLight;
        out.materialTier = MatchLightArmourMaterial(kws);
        if (out.materialTier < 0 && a_armour->templateArmor) {
            out.materialTier = MatchLightArmourMaterial(ExtractKeywords(a_armour->templateArmor));
        }
        return out;
    }

    WeaponClassification ClassifyWeapon(const RE::TESObjectWEAP* a_weapon, std::uint16_t a_rawAttackDamage)
    {
        WeaponClassification out{};
        out.damageProfile = FallbackWeaponTypeProfile(a_weapon);
        const auto kws = ExtractKeywords(a_weapon);
        const bool repriceExcluded = CoreForms::IsRepriceExcluded(a_weapon);
        const bool binaryExcluded = IsExcludedWeapon(a_weapon, a_rawAttackDamage, kws);
        if (binaryExcluded) {
            return out;
        }

        const auto type = a_weapon->GetWeaponType();
        const float speed = a_weapon->GetSpeed();
        const auto edidLower = LowerAscii(a_weapon->GetFormEditorID());
        const auto nameLower = LowerAscii(a_weapon->GetFullName());
        const bool isCestus = kws.HasAny({ "weaptypecestus", "ocf_weaptypecestus1h" });
        const bool isTwoHandAnim = (type == RE::WEAPON_TYPE::kTwoHandSword || type == RE::WEAPON_TYPE::kTwoHandAxe);

        if (type == RE::WEAPON_TYPE::kCrossbow ||
            kws.HasAny({ "poe_k_weaptypecrossbow", "ocf_weaptypecrossbow", "ocf_weaptypecrossbow2h" })) {
            out.archetype = WeaponArchetype::kCrossbow;
        } else if (type == RE::WEAPON_TYPE::kBow) {
            if (kws.HasAny({ "poe_k_longbow", "poe_k_weaptypelongbow", "ocf_weaptypelongbow", "ocf_weaptypelongbow2h" }) || speed < 0.50f) {
                out.archetype = WeaponArchetype::kLongbow;
            } else if (kws.HasAny({ "poe_k_weaptypeshortbow", "ocf_weaptypeshortbow", "ocf_weaptypeshortbow2h" }) ||
                       ContainsCI(nameLower, "shortbow") || speed >= 0.88f) {
                out.archetype = WeaponArchetype::kShortbow;
            } else {
                out.archetype = WeaponArchetype::kStandardBow;
            }
        } else if (kws.HasAny({ "weaptypewhip", "ocf_weaptypewhip1h", "ocf_weaptypeflail1h" })) out.archetype = WeaponArchetype::kWhip1H;
        else if (isCestus || kws.HasAny({ "weaptypeclaw", "ocf_weaptypeclaw1h" })) out.archetype = WeaponArchetype::kClaw1H;
        else if (kws.HasAny({ "weaptyperapier", "ocf_weaptyperapier1h", "ocf_weaptyperapier2h" })) out.archetype = WeaponArchetype::kRapier1H;
        else if (kws.HasAny({ "weaptypeqstaff", "weaptypeqtrstaff", "weaptypequarterstaff", "shweaptypequarterstaff", "ocf_weaptypequarterstaff2h" })) out.archetype = WeaponArchetype::kQuarterstaff2H;
        else if (kws.HasAny({ "weaptypehalberd", "shweaptypehalberd", "shweaptypeglaive", "ocf_weaptypehalberd2h", "ocf_weaptypeglaive2h" })) out.archetype = WeaponArchetype::kHalberd2H;
        else if (kws.HasAny({ "weaptypepike", "ocf_weaptypepike2h", "ocf_weaptypelance2h", "ocf_weaptypetrident2h" })) out.archetype = WeaponArchetype::kPikeFast2H;
        else if (kws.HasAny({ "ocf_weaptypespear1h", "shweaptypeshortspear" })) out.archetype = WeaponArchetype::kShortspear1H;
        else if (kws.HasAny({ "weaptypespear", "shweaptypespear", "ocf_weaptypespear2h" })) {
            out.archetype = !isTwoHandAnim ? WeaponArchetype::kShortspear1H : (speed >= 1.05f ? WeaponArchetype::kPikeFast2H : WeaponArchetype::kSpearHeavy2H);
        } else if (kws.HasAny({ "ocf_weaptypetanto1h" })) out.archetype = WeaponArchetype::kDagger1H;
        else if (kws.HasAny({ "ocf_weaptypekatana2h" })) out.archetype = WeaponArchetype::kDaiKatana2H;
        else if (kws.HasAny({ "weaptypekatana", "ocf_weaptypekatana1h", "ocf_weaptypewakizashi1h" })) out.archetype = isTwoHandAnim ? WeaponArchetype::kDaiKatana2H : WeaponArchetype::kKatana1H;
        else if (kws.HasAny({ "weaptypecurvedsword", "ocf_weaptypecurvedsword1h", "ocf_weaptypescimitar1h", "ocf_weaptypesaber1h" })) out.archetype = WeaponArchetype::kCurvedSword1H;
        else if (kws.HasAny({ "weaptypewarpick", "ocf_weaptypewarpick1h", "ocf_weaptypepickaxe1h" })) out.archetype = WeaponArchetype::kWarPick1H;
        else if (type == RE::WEAPON_TYPE::kOneHandDagger || kws.HasAny({ "weaptypedagger" })) out.archetype = WeaponArchetype::kDagger1H;
        else if (type == RE::WEAPON_TYPE::kOneHandSword || kws.HasAny({ "weaptypesword" })) out.archetype = WeaponArchetype::kSword1H;
        else if (type == RE::WEAPON_TYPE::kOneHandAxe || kws.HasAny({ "weaptypewaraxe" })) out.archetype = WeaponArchetype::kWarAxe1H;
        else if (type == RE::WEAPON_TYPE::kOneHandMace || kws.HasAny({ "weaptypemace" })) out.archetype = WeaponArchetype::kMace1H;
        else if (type == RE::WEAPON_TYPE::kTwoHandSword || kws.HasAny({ "weaptypegreatsword" })) out.archetype = WeaponArchetype::kGreatsword2H;
        else if (type == RE::WEAPON_TYPE::kTwoHandAxe) {
            out.archetype = kws.HasAny({ "weaptypewarhammer", "ocf_weaptypewarhammer2h" }) ? WeaponArchetype::kWarhammer2H : WeaponArchetype::kBattleaxe2H;
        }

        out.damageProfile = ProfileForArchetype(out.archetype, isCestus);
        if (repriceExcluded) {
            return out;
        }

        out.excluded = false;
        out.excludeWeightValue = CoreForms::IsWeightValueExcluded(a_weapon);
        out.isArtifact = IsArtifactKeywords(kws);

        std::int8_t t1Idx = MatchWeaponMaterialT1ToT10(kws);
        if (t1Idx < 0 && a_weapon->templateWeapon) {
            t1Idx = MatchWeaponMaterialT1ToT10(ExtractKeywords(a_weapon->templateWeapon));
        }

        const bool primitive = IsPrimitiveWeapon(kws, edidLower, nameLower);
        if (t1Idx == 0 && primitive) {
            out.materialTier = 0;
        } else if (t1Idx >= 0) {
            out.materialTier = static_cast<std::int8_t>(t1Idx + 1);
        } else if (primitive) {
            out.materialTier = 0;
        }
        return out;
    }

    AmmoClassification ClassifyAmmo(const RE::TESAmmo* a_ammo, float a_rawDamage)
    {
        AmmoClassification out{};
        if (!a_ammo) {
            return out;
        }
        const auto* kwForm = a_ammo->AsKeywordForm();
        if (CoreForms::IsRepriceExcluded(kwForm)) {
            return out;
        }
        if ((a_ammo->formFlags & (RE::TESAmmo::RecordFlags::kDeleted |
                                  RE::TESAmmo::RecordFlags::kIgnored |
                                  RE::TESAmmo::RecordFlags::kNonPlayable)) != 0u) {
            return out;
        }
        const auto& ammoData = a_ammo->GetRuntimeData().data;
        if (!a_ammo->GetPlayable() ||
            ammoData.flags.any(RE::AMMO_DATA::Flag::kNonPlayable) ||
            a_rawDamage <= 0.0f ||
            a_rawDamage >= 60.0f ||
            a_ammo->GetFormID() == AMMO_BOUND_ARROW) {
            return out;
        }

        const auto kws = ExtractKeywords(kwForm);
        if (kws.HasAny({ "ocf_ammobound", "poe_k_boundweapon" })) {
            return out;
        }

        const auto edid = LowerAscii(a_ammo->GetFormEditorID());
        const auto name = LowerAscii(a_ammo->GetFullName());
        if (name.empty() ||
            CoreForms::IsExcludedGearForm(a_ammo) ||
            ContainsCI(edid, "boundarrow") || ContainsCI(name, "bound arrow") ||
            ContainsCI(edid, "sigdisarrowsillusion") || ContainsCI(name, "telekinesis arrow")) {
            return out;
        }

        out.excluded = false;
        out.excludeWeightValue = CoreForms::IsWeightValueExcluded(kwForm);
        out.isBolt = !ammoData.flags.any(RE::AMMO_DATA::Flag::kNonBolt);

        const std::int8_t listTier = CoreForms::LookupAmmoTierFromLists(a_ammo);
        if (listTier >= 0) {
            out.materialTier = listTier;
            return out;
        }

        const bool isT0Primitive =
            (HasAnySubstr(edid, name, { "falmer" }) && !HasAnySubstr(edid, name, { "honed" })) ||
            HasAnySubstr(edid, name, { "forsworn", "practice", "rusted", "rusty" });

        const std::int8_t weapMat = MatchWeaponMaterialT1ToT10(kws);
        if (weapMat >= 0) {
            out.materialTier = (isT0Primitive && weapMat <= 2) ? 0 : static_cast<std::int8_t>(weapMat + 1);
            return out;
        }

        if (isT0Primitive) out.materialTier = 0;
        else if (HasAnySubstr(edid, name, { "madness", "bonearrow", "bone arrow" })) out.materialTier = 10;
        else if (HasAnySubstr(edid, name, { "dragonbone", "amber" })) out.materialTier = 9;
        else if (HasAnySubstr(edid, name, { "daedric" })) out.materialTier = 8;
        else if (HasAnySubstr(edid, name, { "ebony", "stalhrim" })) out.materialTier = 7;
        else if (HasAnySubstr(edid, name, { "glass", "darkseducer", "dark seducer" })) out.materialTier = 6;
        else if (HasAnySubstr(edid, name, { "elven", "bonemold", "goldensaint", "golden saint" })) out.materialTier = 5;
        else if (HasAnySubstr(edid, name, { "dwarven", "nordic", "nord hero", "soulstealer", "soul stealer" })) out.materialTier = 4;
        else if (HasAnySubstr(edid, name, { "orcish" })) out.materialTier = 3;
        else if (HasAnySubstr(edid, name, { "steel", "silver", "corkbulb", "imperial" })) out.materialTier = 2;
        else if (HasAnySubstr(edid, name, { "iron", "draugr", "ancient nord", "riekling",
                                            "fire arrow", "ice arrow", "lightning arrow",
                                            "magicfirearrow", "magicicearrow", "magiclightningarrow" })) out.materialTier = 1;
        return out;
    }

    CalibreGLDamageProfile ResolveHitDamageProfile(
        const RE::TESObjectWEAP* a_weapon,
        const RE::TESAmmo* a_ammo) noexcept
    {
        if (a_ammo) {
            const bool isBolt = !a_ammo->GetRuntimeData().data.flags.any(RE::AMMO_DATA::Flag::kNonBolt);
            if (isBolt) {
                return kCalibreGLProfile_CrossbowBolt;
            }
            if (!a_weapon || a_weapon->IsBow()) {
                return kCalibreGLProfile_BowPierce;
            }
        }
        if (!a_weapon) {
            return kCalibreGLProfile_Hybrid;
        }
        if (a_weapon->GetFormID() == WEAP_UNARMED) {
            return kCalibreGLProfile_Unarmed;
        }
        if (g_profilesReady.load(std::memory_order_acquire)) {
            const auto it = g_weaponProfileMap.find(a_weapon->GetFormID());
            if (it != g_weaponProfileMap.end()) {
                return it->second;
            }
        }
        return FallbackWeaponTypeProfile(a_weapon);
    }

    CalibreGLDamageProfile ClassifyFormDamageProfile(
        const RE::TESForm* a_form,
        bool& a_outValid) noexcept
    {
        a_outValid = false;
        if (!a_form) {
            return kCalibreGLProfile_Hybrid;
        }
        if (const auto* weap = a_form->As<RE::TESObjectWEAP>()) {
            a_outValid = true;
            return ResolveHitDamageProfile(weap, nullptr);
        }
        if (const auto* ammo = a_form->As<RE::TESAmmo>()) {
            a_outValid = true;
            return ResolveHitDamageProfile(nullptr, ammo);
        }
        return kCalibreGLProfile_Hybrid;
    }

    bool IsDwarvenAutomaton(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_kwActorTypeDwarven && a_actor->HasKeyword(g_kwActorTypeDwarven);
    }

    bool IsHumanoidNpcOrPlayer(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        if (a_actor->IsPlayerRef()) {
            return true;
        }
        return g_kwActorTypeNpc && a_actor->HasKeyword(g_kwActorTypeNpc);
    }
}
