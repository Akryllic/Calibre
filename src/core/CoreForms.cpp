#include "PCH.h"
#include "CoreForms.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <Windows.h>

#pragma warning(push)
#pragma warning(disable : 4100)
#pragma warning(disable : 4189)
#include "PerkEntryPointExtenderAPI.h"
#pragma warning(pop)

#include "logger.h"

namespace
{
    constexpr std::string_view CORE_PLUGIN = "Calibre.esp";
    constexpr std::string_view LEGACY_CORE_PLUGIN = "Calibre - Core.esp";

    struct KeywordSpec
    {
        const char* edid;
        RE::FormID localID;
    };

    constexpr std::array<KeywordSpec, 33> kKeywordSpecs = { {
        { "Calibre_ActorExempt", 0x000800 },
        { "Calibre_BossTier", 0x000801 },
        { "Calibre_ConstructPlate", 0x000802 },
        { "CalibreDiff_KillmoveExempt", 0x000803 },
        { "CalibreDiff_CommitmentExempt", 0x000804 },
        { "GROUP__CalibreCritResist", 0x000840 },
        { "CalibreCrit_Immune", 0x000841 },
        { "CalibreCrit_ExcludeWeapon", 0x000842 },
        { "GROUP__CalibreGuardStability", 0x000880 },
        { "CalibreStam_TaxExempt", 0x000881 },
        { "CalibreStam_UnbreakableGuard", 0x000882 },
        { "GROUP__CalibreArmorPen", 0x000900 },
        { "GROUP__CalibrePlateMatchup", 0x000901 },
        { "GROUP__CalibreRangedMitigation", 0x000902 },
        { "CalibreGL_ExcludeReprice", 0x000903 },
        { "CalibreGL_ExcludeWeightValue", 0x000904 },
        { "CalibreGL_CountsAsHeavyPlate", 0x000905 },
        { "CalibreGL_CountsAsCarapace", 0x000906 },
        { "CalibreGL_SuppressExposure", 0x000907 },
        { "CalibreGL_ExemptCompanionScale", 0x000908 },
        { "GROUP__CalibreSpellAbsorb", 0x000A00 },
        { "CalibreAbsorb_ExemptSpell", 0x000A01 },
        { "GROUP__CalibreWardStability", 0x000A02 },
        { "CalibreMagic_SoftCapExempt", 0x000A03 },
        { "CalibreGC_CirclingOuter", 0x000A80 },
        { "CalibreGC_StrikeTicketHeld", 0x000A81 },
        { "CalibreGC_TicketExempt", 0x000A82 },
        { "CalibreGC_HeavyTicketCost", 0x000A83 },
        { "CalibreGC_PackSwarm", 0x000A84 },
        { "CalibreGC_GagOrderExempt", 0x000A85 },
        { "CalibreTox_Decoction", 0x000B00 },
        { "CalibreTox_CombatPotion", 0x000B01 },
        { "CalibreTox_Exempt", 0x000B02 },
    } };

    constexpr std::array<const char*, 16> kAvgNames = {
        "Calibre_BonusArmorPenPct",
        "Calibre_RangedDamageTakenMult",
        "Calibre_ExposurePenaltyMult",
        "Calibre_CritResistBonusPct",
        "Calibre_CombatTicketCost",
        "Calibre_GlancingChance",
        "Calibre_GlancingStrength",
        "Calibre_AetherialReservoir",
        "Calibre_AetherialReservoirMaxBonus",
        "Calibre_ToxicityThresholdBonus",
        "Calibre_ToxicityMaxBonus",
        "Calibre_ToxicityDecayMult",
        "Calibre_CombatRingState",
        "Calibre_PoiseMaxBonus",
        "Calibre_PoiseDamageMult",
        "Calibre_PoiseRegenMult",
    };

    enum KwIdx : std::size_t
    {
        kActorExempt = 0,
        kBossTier = 1,
        kConstructPlate = 2,
        kKillmoveExempt = 3,
        kCommitmentExempt = 4,
        kCritResistGroup = 5,
        kCritImmune = 6,
        kCritExcludeWeapon = 7,
        kGuardStabilityGroup = 8,
        kStamTaxExempt = 9,
        kStamUnbreakableGuard = 10,
        kExcludeReprice = 14,
        kExcludeWeightValue = 15,
        kCountsAsHeavyPlate = 16,
        kCountsAsCarapace = 17,
        kSuppressExposure = 18,
        kExemptCompanionScale = 19,
        kSpellAbsorbGroup = 20,
        kSpellAbsorbExempt = 21,
        kWardStabilityGroup = 22,
        kMagicSoftCapExempt = 23,
        kGcTicketExempt = 26,
        kGcHeavyTicketCost = 27,
        kGcPackSwarm = 28,
        kGcGagOrderExempt = 29,
        kToxDecoction = 30,
        kToxCombatPotion = 31,
        kToxExempt = 32,
    };

    enum AvgIdx : std::size_t
    {
        kAvBonusArmorPen = 0,
        kAvRangedDamageTaken = 1,
        kAvExposurePenalty = 2,
        kAvCritResistBonus = 3,
        kAvCombatTicketCost = 4,
        kAvGlancingChance = 5,
        kAvGlancingStrength = 6,
        kAvAetherialReservoir = 7,
        kAvAetherialReservoirMaxBonus = 8,
        kAvToxicityThresholdBonus = 9,
        kAvToxicityMaxBonus = 10,
        kAvToxicityDecayMult = 11,
        kAvCombatRingState = 12,
        kAvPoiseMaxBonus = 13,
        kAvPoiseDamageMult = 14,
        kAvPoiseRegenMult = 15,
    };

    PerkEntryPointExtenderAPI::CurrentInterface* g_pepe{ nullptr };
    std::array<RE::BGSKeyword*, kKeywordSpecs.size()> g_keywords{};
    std::array<RE::ActorValue, kAvgNames.size()> g_avgValues{};

    [[nodiscard]] RE::BGSKeyword* ResolveKeyword(
        RE::TESDataHandler* a_data,
        std::string_view a_edid,
        RE::FormID a_localID)
    {
        if (a_data) {
            if (auto* kw = a_data->LookupForm<RE::BGSKeyword>(a_localID, CORE_PLUGIN)) {
                return kw;
            }
        }
        if (auto* kw = RE::TESForm::LookupByEditorID<RE::BGSKeyword>(a_edid)) {
            return kw;
        }
        return a_data ? a_data->LookupForm<RE::BGSKeyword>(a_localID, LEGACY_CORE_PLUGIN) : nullptr;
    }

    [[nodiscard]] RE::ActorValue ResolveAvgValue(const char* a_name) noexcept
    {
        const auto av = RE::ActorValueList::LookupActorValueByName(a_name);
        if (av == RE::ActorValue::kNone || av == RE::ActorValue::kTotal) {
            return RE::ActorValue::kNone;
        }
        return av;
    }

    [[nodiscard]] float ReadAvgSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor || a_av == RE::ActorValue::kNone) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        // Actor Value Generator Adaptive values soft-default to 0.0f without per-actor storage allocation (NoahBoddie/actor-value-generator/src/ExtraValueInfo.h:960-961, NoahBoddie/actor-value-generator/src/ExtraValueInfo.h:993-1000, NoahBoddie/actor-value-generator/src/ExtraValueInfo.cpp:88-103).
        const float val = owner->GetActorValue(a_av);
        return std::isfinite(val) ? val : 0.0f;
    }
}

namespace CoreForms
{
    void Resolve()
    {
        // Guard RequestInterface behind GetModuleHandleW so standalone runs without PEPE never emit spdlog::critical.
        g_pepe = (::GetModuleHandleW(L"PerkEntryPointExtender.dll") != nullptr)
                     ? PerkEntryPointExtenderAPI::RequestInterface()
                     : nullptr;

        auto* data = RE::TESDataHandler::GetSingleton();
        std::size_t kwCount = 0;
        for (std::size_t i = 0; i < kKeywordSpecs.size(); ++i) {
            g_keywords[i] = ResolveKeyword(data, kKeywordSpecs[i].edid, kKeywordSpecs[i].localID);
            if (g_keywords[i]) {
                ++kwCount;
            }
        }

        g_avgValues.fill(RE::ActorValue::kNone);
        std::size_t avCount = 0;
        // Actor Value Generator hooks LookupActorValueByName (RELOCATION_ID(26570, 27203)) during kPostPostLoad before kDataLoaded (NoahBoddie/actor-value-generator/src/Hooks.h:497-557, NoahBoddie/actor-value-generator/src/main.cpp:358-360, NoahBoddie/actor-value-generator/src/main.cpp:498-500, NoahBoddie/lexicon-skse/src/main.cpp:136-152, CommonLibSSE-NG/src/RE/A/ActorValueList.cpp:12-18).
        if (::GetModuleHandleW(L"ActorValueGenerator.dll") != nullptr) {
            for (std::size_t i = 0; i < kAvgNames.size(); ++i) {
                g_avgValues[i] = ResolveAvgValue(kAvgNames[i]);
                if (g_avgValues[i] != RE::ActorValue::kNone) {
                    ++avCount;
                }
            }
        }

        if (kwCount == kKeywordSpecs.size() && avCount == kAvgNames.size() && g_pepe != nullptr) {
            logger::info(
                "CoreForms: resolved Calibre.esp keywords ({}/{}), Calibre_AVG.toml AVs ({}/{}), and PEPE.",
                kwCount,
                kKeywordSpecs.size(),
                avCount,
                kAvgNames.size());
        } else {
            logger::info(
                "CoreForms: resolved Calibre.esp keywords ({}/{}), Calibre_AVG.toml AVs ({}/{}), PEPE {}.",
                kwCount,
                kKeywordSpecs.size(),
                avCount,
                kAvgNames.size(),
                g_pepe != nullptr ? "active" : "absent");
        }
        Detail::ResolveExtendedForms(data);
    }

    bool IsActorExempt(const RE::Actor* a_actor) noexcept
    {
        return a_actor && ((g_keywords[kActorExempt] && a_actor->HasKeyword(g_keywords[kActorExempt])) ||
                           Detail::IsActorExemptListMatch(a_actor));
    }
    bool IsBossTier(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kBossTier] && a_actor->HasKeyword(g_keywords[kBossTier]); }
    bool IsConstructPlate(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kConstructPlate] && a_actor->HasKeyword(g_keywords[kConstructPlate]); }
    bool IsKillmoveExempt(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kKillmoveExempt] && a_actor->HasKeyword(g_keywords[kKillmoveExempt]); }
    bool IsCommitmentExempt(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kCommitmentExempt] && a_actor->HasKeyword(g_keywords[kCommitmentExempt]); }
    bool IsTargetCritImmune(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kCritImmune] && a_actor->HasKeyword(g_keywords[kCritImmune]); }
    bool IsWeaponCritExcluded(const RE::TESObjectWEAP* a_weapon) noexcept { return a_weapon && g_keywords[kCritExcludeWeapon] && a_weapon->HasKeyword(g_keywords[kCritExcludeWeapon]); }

    // Evaluates incoming critical resistance through PEPE channel 1 on kModIncomingDamage requiring { aggressor, source } (NoahBoddie/perk-entry-point-extender/src/EntryPoint.h:163,686).
    // Guarding on HasPerkEntries skips PEPE's internal std::vector allocation whenever the victim owns no kModIncomingDamage perks (NoahBoddie/perk-entry-point-extender/src/PerkEntryPointExtenderAPI.cpp:41).
    float EvalIncomingCritResist(
        RE::Actor* a_victim,
        RE::Actor* a_aggressor,
        RE::TESForm* a_source,
        bool a_resistEnabled,
        float a_resistFloor)
    {
        if (!a_resistEnabled || !a_victim) {
            return 1.0f;
        }

        float multiplier = 1.0f;
        bool applied = false;

        if (g_pepe && a_victim->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingDamage)) {
            std::array<RE::TESForm*, 2> args{ { a_aggressor, a_source } };
            if (g_pepe->ApplyPerkEntryPoint(
                    a_victim,
                    RE::PerkEntryPoint::kModIncomingDamage,
                    args,
                    {},
                    std::addressof(multiplier),
                    "CalibreCritResist",
                    1,
                    PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
                std::isfinite(multiplier)) {
                applied = true;
            } else {
                multiplier = 1.0f;
            }
        }

        const float bonusPct = ReadAvgSafe(a_victim, g_avgValues[kAvCritResistBonus]);
        if (bonusPct != 0.0f) {
            multiplier *= std::max(0.0f, 1.0f - bonusPct * 0.01f);
            applied = true;
        }

        return applied ? std::clamp(multiplier, a_resistFloor, 1.0f) : 1.0f;
    }

    bool IsStaminaTaxExempt(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kStamTaxExempt] && a_actor->HasKeyword(g_keywords[kStamTaxExempt]);
    }

    bool HasUnbreakableGuard(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kStamUnbreakableGuard] && a_actor->HasKeyword(g_keywords[kStamUnbreakableGuard]);
    }

    float EvalPepeGuardStability(RE::Actor* a_defender, RE::Actor* a_aggressor, RE::TESForm* a_source)
    {
        if (!g_pepe || !a_defender) {
            return 1.0f;
        }
        if (!a_defender->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingDamage)) {
            return 1.0f;
        }
        float mult = 1.0f;
        std::array<RE::TESForm*, 2> args{ { a_aggressor, a_source } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_defender,
                RE::PerkEntryPoint::kModIncomingDamage,
                args,
                {},
                std::addressof(mult),
                "CalibreGuardStability",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(mult)) {
            return std::clamp(mult, 0.20f, 3.00f);
        }
        return 1.0f;
    }

    float GetPoiseMaxBonus(const RE::Actor* a_actor) noexcept
    {
        return ReadAvgSafe(a_actor, g_avgValues[kAvPoiseMaxBonus]);
    }

    float GetPoiseDamageMultBonus(const RE::Actor* a_actor) noexcept
    {
        return ReadAvgSafe(a_actor, g_avgValues[kAvPoiseDamageMult]);
    }

    float GetPoiseRegenMultBonus(const RE::Actor* a_actor) noexcept
    {
        return ReadAvgSafe(a_actor, g_avgValues[kAvPoiseRegenMult]);
    }

    bool IsRepriceExcluded(const RE::BGSKeywordForm* a_kwForm) noexcept
    {
        return a_kwForm && g_keywords[kExcludeReprice] && a_kwForm->HasKeyword(g_keywords[kExcludeReprice]);
    }

    bool IsWeightValueExcluded(const RE::BGSKeywordForm* a_kwForm) noexcept
    {
        return a_kwForm && g_keywords[kExcludeWeightValue] && a_kwForm->HasKeyword(g_keywords[kExcludeWeightValue]);
    }

    bool CountsAsHeavyPlate(const RE::BGSKeywordForm* a_kwForm) noexcept
    {
        return a_kwForm && g_keywords[kCountsAsHeavyPlate] && a_kwForm->HasKeyword(g_keywords[kCountsAsHeavyPlate]);
    }

    bool CountsAsHeavyPlate(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kCountsAsHeavyPlate] && a_actor->HasKeyword(g_keywords[kCountsAsHeavyPlate]);
    }

    bool CountsAsCarapace(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kCountsAsCarapace] && a_actor->HasKeyword(g_keywords[kCountsAsCarapace]);
    }

    bool SuppressesExposure(const RE::BGSKeywordForm* a_kwForm) noexcept
    {
        return a_kwForm && g_keywords[kSuppressExposure] && a_kwForm->HasKeyword(g_keywords[kSuppressExposure]);
    }

    bool SuppressesExposure(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kSuppressExposure] && a_actor->HasKeyword(g_keywords[kSuppressExposure]);
    }

    bool IsCompanionScaleExempt(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kExemptCompanionScale] && a_actor->HasKeyword(g_keywords[kExemptCompanionScale]);
    }

    void ApplyPepeArmorPen(RE::Actor* a_aggressor, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target, float& a_effAR)
    {
        if (!g_pepe || !a_aggressor || !a_weapon || !a_target) {
            return;
        }
        if (!a_aggressor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModTargetDamageResistance)) {
            return;
        }
        float nextAR = a_effAR;
        std::array<RE::TESForm*, 2> args{ { a_weapon, a_target } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_aggressor,
                RE::PerkEntryPoint::kModTargetDamageResistance,
                args,
                {},
                std::addressof(nextAR),
                "CalibreArmorPen",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(nextAR)) {
            a_effAR = nextAR;
        }
    }

    float EvalPepePlateMatchup(RE::Actor* a_aggressor, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target)
    {
        if (!g_pepe || !a_aggressor || !a_weapon || !a_target) {
            return 1.0f;
        }
        if (!a_aggressor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModAttackDamage)) {
            return 1.0f;
        }
        float mult = 1.0f;
        std::array<RE::TESForm*, 2> args{ { a_weapon, a_target } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_aggressor,
                RE::PerkEntryPoint::kModAttackDamage,
                args,
                {},
                std::addressof(mult),
                "CalibrePlateMatchup",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(mult)) {
            return std::clamp(mult, 0.25f, 3.00f);
        }
        return 1.0f;
    }

    float EvalPepeRangedMitigation(RE::Actor* a_victim, RE::Actor* a_aggressor, RE::TESForm* a_source)
    {
        if (!g_pepe || !a_victim) {
            return 1.0f;
        }
        if (!a_victim->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingDamage)) {
            return 1.0f;
        }
        float mult = 1.0f;
        std::array<RE::TESForm*, 2> args{ { a_aggressor, a_source } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_victim,
                RE::PerkEntryPoint::kModIncomingDamage,
                args,
                {},
                std::addressof(mult),
                "CalibreRangedMitigation",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(mult)) {
            return std::clamp(mult, 0.10f, 3.00f);
        }
        return 1.0f;
    }

    float EvalBonusArmorPenMult(const RE::Actor* a_aggressor) noexcept
    {
        const float penPct = ReadAvgSafe(a_aggressor, g_avgValues[kAvBonusArmorPen]);
        return penPct == 0.0f ? 1.0f : std::clamp(1.0f - penPct * 0.01f, 0.0f, 2.0f);
    }

    float EvalRangedDamageTakenMult(const RE::Actor* a_victim) noexcept
    {
        const float delta = ReadAvgSafe(a_victim, g_avgValues[kAvRangedDamageTaken]);
        return delta == 0.0f ? 1.0f : std::clamp(1.0f + delta, 0.10f, 3.00f);
    }

    float EvalExposurePenaltyMult(const RE::Actor* a_victim) noexcept
    {
        const float delta = ReadAvgSafe(a_victim, g_avgValues[kAvExposurePenalty]);
        return delta == 0.0f ? 1.0f : std::clamp(1.0f + delta, 0.0f, 3.00f);
    }

    bool HasAvgGlancing() noexcept
    {
        return g_avgValues[kAvGlancingChance] != RE::ActorValue::kNone;
    }

    float GetGlancingChancePct(const RE::Actor* a_victim) noexcept
    {
        if (!a_victim || g_avgValues[kAvGlancingChance] == RE::ActorValue::kNone || IsActorExempt(a_victim)) {
            return 0.0f;
        }
        const float pct = ReadAvgSafe(a_victim, g_avgValues[kAvGlancingChance]);
        return pct > 0.0f ? std::clamp(pct, 0.0f, 100.0f) : 0.0f;
    }

    float GetGlancingStrengthPct(const RE::Actor* a_victim) noexcept
    {
        if (!a_victim || g_avgValues[kAvGlancingStrength] == RE::ActorValue::kNone) {
            return 0.0f;
        }
        return ReadAvgSafe(a_victim, g_avgValues[kAvGlancingStrength]);
    }

    bool IsSpellAbsorbExempt(const RE::MagicItem* a_item) noexcept
    {
        return a_item && g_keywords[kSpellAbsorbExempt] && a_item->HasKeyword(g_keywords[kSpellAbsorbExempt]);
    }

    bool IsMagicSoftCapExempt(const RE::MagicItem* a_item) noexcept
    {
        return a_item && g_keywords[kMagicSoftCapExempt] && a_item->HasKeyword(g_keywords[kMagicSoftCapExempt]);
    }

    bool IsMagicSoftCapExempt(const RE::Actor* a_actor) noexcept
    {
        return a_actor && g_keywords[kMagicSoftCapExempt] && a_actor->HasKeyword(g_keywords[kMagicSoftCapExempt]);
    }

    // Evaluates PEPE channel 1 on kModIncomingSpellMagnitude taking 1 secondary form { magicItem } (NoahBoddie/perk-entry-point-extender/src/EntryPoint.h:192,684-702).
    void EvalPepeSpellAbsorb(RE::Actor* a_defender, RE::MagicItem* a_magicItem, float& a_absorbPct)
    {
        if (!g_pepe || !a_defender || !a_magicItem) {
            return;
        }
        if (!a_defender->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModIncomingSpellMagnitude)) {
            return;
        }
        float nextPct = a_absorbPct;
        std::array<RE::TESForm*, 1> args{ { a_magicItem } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_defender,
                RE::PerkEntryPoint::kModIncomingSpellMagnitude,
                args,
                {},
                std::addressof(nextPct),
                "CalibreSpellAbsorb",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(nextPct)) {
            a_absorbPct = std::max(0.0f, nextPct);
        }
    }

    // Evaluates PEPE channel 1 on kModWardMagickaAbsorptionPct taking 1 secondary form { magicItem } (NoahBoddie/perk-entry-point-extender/src/EntryPoint.h:216,684-702).
    float EvalPepeWardStability(RE::Actor* a_defender, RE::MagicItem* a_magicItem)
    {
        if (!g_pepe || !a_defender || !a_magicItem) {
            return 1.0f;
        }
        if (!a_defender->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kModWardMagickaAbsorptionPct)) {
            return 1.0f;
        }
        float mult = 1.0f;
        std::array<RE::TESForm*, 1> args{ { a_magicItem } };
        if (g_pepe->ApplyPerkEntryPoint(
                a_defender,
                RE::PerkEntryPoint::kModWardMagickaAbsorptionPct,
                args,
                {},
                std::addressof(mult),
                "CalibreWardStability",
                1,
                PEPE::EntryPointFlag::None) == PEPE::RequestResult::Success &&
            std::isfinite(mult)) {
            return std::clamp(mult, 0.10f, 2.00f);
        }
        return 1.0f;
    }

    float GetReservoirMaxBonus(const RE::Actor* a_actor) noexcept
    {
        return ReadAvgSafe(a_actor, g_avgValues[kAvAetherialReservoirMaxBonus]);
    }

    void SyncAetherialReservoirAvg(RE::Actor* a_actor, float a_value) noexcept
    {
        const auto av = g_avgValues[kAvAetherialReservoir];
        if (!a_actor || av == RE::ActorValue::kNone) {
            return;
        }
        auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return;
        }
        const float clean = std::isfinite(a_value) && a_value > 0.0f ? a_value : 0.0f;
        const float current = owner->GetActorValue(av);
        if (!std::isfinite(current) || std::fabs(current - clean) > 0.01f) {
            owner->SetActorValue(av, clean);
        }
    }

    bool IsToxicityDecoction(const RE::BGSKeywordForm* a_kwForm) noexcept { return a_kwForm && g_keywords[kToxDecoction] && a_kwForm->HasKeyword(g_keywords[kToxDecoction]); }
    bool IsToxicityCombatPotion(const RE::BGSKeywordForm* a_kwForm) noexcept { return a_kwForm && g_keywords[kToxCombatPotion] && a_kwForm->HasKeyword(g_keywords[kToxCombatPotion]); }
    bool IsToxicityExempt(const RE::BGSKeywordForm* a_kwForm) noexcept { return a_kwForm && g_keywords[kToxExempt] && a_kwForm->HasKeyword(g_keywords[kToxExempt]); }

    float GetToxicityThresholdBonus(const RE::Actor* a_player) noexcept { return ReadAvgSafe(a_player, g_avgValues[kAvToxicityThresholdBonus]); }
    float GetToxicityMaxBonus(const RE::Actor* a_player) noexcept { return ReadAvgSafe(a_player, g_avgValues[kAvToxicityMaxBonus]); }
    float GetToxicityDecayMultBonus(const RE::Actor* a_player) noexcept { return ReadAvgSafe(a_player, g_avgValues[kAvToxicityDecayMult]); }

    bool IsGroupTicketExempt(const RE::Actor* a_actor) noexcept
    {
        return a_actor && ((g_keywords[kGcTicketExempt] && a_actor->HasKeyword(g_keywords[kGcTicketExempt])) ||
                           Detail::IsGroupTicketExemptListMatch(a_actor));
    }
    bool IsGroupHeavyTicketCost(const RE::Actor* a_actor) noexcept
    {
        return a_actor && ((g_keywords[kGcHeavyTicketCost] && a_actor->HasKeyword(g_keywords[kGcHeavyTicketCost])) ||
                           Detail::IsGroupHeavyListMatch(a_actor));
    }
    bool IsGroupPackSwarm(const RE::Actor* a_actor) noexcept
    {
        return a_actor && ((g_keywords[kGcPackSwarm] && a_actor->HasKeyword(g_keywords[kGcPackSwarm])) ||
                           Detail::IsGroupPackSwarmListMatch(a_actor));
    }
    bool IsGagOrderExempt(const RE::Actor* a_actor) noexcept { return a_actor && g_keywords[kGcGagOrderExempt] && a_actor->HasKeyword(g_keywords[kGcGagOrderExempt]); }

    float GetCombatTicketCostOverride(const RE::Actor* a_actor) noexcept
    {
        return ReadAvgSafe(a_actor, g_avgValues[kAvCombatTicketCost]);
    }

    bool HasCombatRingStateAvg() noexcept
    {
        return g_avgValues[kAvCombatRingState] != RE::ActorValue::kNone;
    }

    void SyncCombatRingStateAvg(RE::Actor* a_actor, std::uint8_t a_ringState) noexcept
    {
        const auto av = g_avgValues[kAvCombatRingState];
        if (!a_actor || av == RE::ActorValue::kNone) {
            return;
        }
        auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return;
        }
        const float target = static_cast<float>(std::min<std::uint8_t>(a_ringState, 3u));
        const float current = owner->GetActorValue(av);
        if (!std::isfinite(current) || std::fabs(current - target) > 0.01f) {
            owner->SetActorValue(av, target);
        }
    }

    bool HasPepe() noexcept
    {
        return g_pepe != nullptr;
    }

    RE::BGSKeyword* KeywordByIndex(std::size_t a_index) noexcept
    {
        return a_index < g_keywords.size() ? g_keywords[a_index] : nullptr;
    }

    RE::ActorValue AvgActorValue(std::size_t a_index) noexcept
    {
        return a_index < g_avgValues.size() ? g_avgValues[a_index] : RE::ActorValue::kNone;
    }
}
