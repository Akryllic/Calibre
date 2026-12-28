#pragma once

namespace CoreForms
{
    // Resolves all Calibre.esp keywords, FormLists, VFX/SFX forms, 16 Calibre_AVG.toml ActorValues, and PEPE interface on kDataLoaded.
    void Resolve();

    namespace Detail
    {
        void ResolveExtendedForms(RE::TESDataHandler* a_data);
        [[nodiscard]] bool IsActorExemptListMatch(const RE::Actor* a_actor) noexcept;
        [[nodiscard]] bool IsGroupTicketExemptListMatch(const RE::Actor* a_actor) noexcept;
        [[nodiscard]] bool IsGroupHeavyListMatch(const RE::Actor* a_actor) noexcept;
        [[nodiscard]] bool IsGroupPackSwarmListMatch(const RE::Actor* a_actor) noexcept;
    }

    // Shared & Difficulty keywords and lists (0x800..0x804, 0xB90, 0xB94)
    [[nodiscard]] bool IsActorExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsBossTier(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsConstructPlate(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsKillmoveExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsKillmoveRootIdle(const RE::TESIdleForm* a_idle) noexcept;
    [[nodiscard]] bool IsCommitmentExempt(const RE::Actor* a_actor) noexcept;

    // Criticals keywords & AVG/PEPE (0x840..0x842)
    [[nodiscard]] bool IsTargetCritImmune(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsWeaponCritExcluded(const RE::TESObjectWEAP* a_weapon) noexcept;
    [[nodiscard]] float EvalIncomingCritResist(
        RE::Actor* a_victim,
        RE::Actor* a_aggressor,
        RE::TESForm* a_source,
        bool a_resistEnabled,
        float a_resistFloor);

    // Stamina, Blocking & Continuous Poise keywords, lists, SFX, PEPE & AVG (0x880..0x882, 0xB91..0xB93, 0xB9C)
    [[nodiscard]] bool IsStaminaTaxExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool HasUnbreakableGuard(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsStaminaNonLivingExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsStaminaMassiveCreature(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsStaminaPushImmune(const RE::Actor* a_actor) noexcept;
    void PlayGuardBreakFeedback(RE::Actor* a_actor) noexcept;
    [[nodiscard]] float EvalPepeGuardStability(RE::Actor* a_defender, RE::Actor* a_aggressor, RE::TESForm* a_source);
    [[nodiscard]] float GetPoiseMaxBonus(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] float GetPoiseDamageMultBonus(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] float GetPoiseRegenMultBonus(const RE::Actor* a_actor) noexcept;

    // Gear & Mitigation keywords, lists & AVG/PEPE (0x900..0x908, 0xBA0..0xBAB)
    [[nodiscard]] bool IsRepriceExcluded(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool IsExcludedGearForm(const RE::TESForm* a_form) noexcept;
    [[nodiscard]] std::int8_t LookupAmmoTierFromLists(const RE::TESForm* a_ammo) noexcept;
    [[nodiscard]] bool IsWeightValueExcluded(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool CountsAsHeavyPlate(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool CountsAsHeavyPlate(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool CountsAsCarapace(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool SuppressesExposure(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool SuppressesExposure(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsCompanionScaleExempt(const RE::Actor* a_actor) noexcept;

    void ApplyPepeArmorPen(RE::Actor* a_aggressor, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target, float& a_effAR);
    [[nodiscard]] float EvalPepePlateMatchup(RE::Actor* a_aggressor, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target);
    [[nodiscard]] float EvalPepeRangedMitigation(RE::Actor* a_victim, RE::Actor* a_aggressor, RE::TESForm* a_source);

    [[nodiscard]] float EvalBonusArmorPenMult(const RE::Actor* a_aggressor) noexcept;
    [[nodiscard]] float EvalRangedDamageTakenMult(const RE::Actor* a_victim) noexcept;
    [[nodiscard]] float EvalExposurePenaltyMult(const RE::Actor* a_victim) noexcept;
    [[nodiscard]] bool HasAvgGlancing() noexcept;
    [[nodiscard]] float GetGlancingChancePct(const RE::Actor* a_victim) noexcept;
    [[nodiscard]] float GetGlancingStrengthPct(const RE::Actor* a_victim) noexcept;

    // Magic Defense keywords, payoff VFX/SFX & AVG/PEPE (0xA00..0xA03, 0xB98..0xB9B)
    [[nodiscard]] bool IsSpellAbsorbExempt(const RE::MagicItem* a_item) noexcept;
    [[nodiscard]] bool IsMagicSoftCapExempt(const RE::MagicItem* a_item) noexcept;
    [[nodiscard]] bool IsMagicSoftCapExempt(const RE::Actor* a_actor) noexcept;
    void PlayWardParryFeedback(RE::Actor* a_defender) noexcept;
    void PlayReservoirDischargeFeedback(RE::Actor* a_actor) noexcept;
    void EvalPepeSpellAbsorb(RE::Actor* a_defender, RE::MagicItem* a_magicItem, float& a_absorbPct);
    [[nodiscard]] float EvalPepeWardStability(RE::Actor* a_defender, RE::MagicItem* a_magicItem);
    [[nodiscard]] float GetReservoirMaxBonus(const RE::Actor* a_actor) noexcept;
    void SyncAetherialReservoirAvg(RE::Actor* a_actor, float a_value) noexcept;

    // Alchemical Toxicity keywords, lists, Overdose Ability & AVG (0xB00..0xB02, 0xB80..0xB85)
    [[nodiscard]] bool IsToxicityDecoction(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool IsToxicityCombatPotion(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool IsToxicityExempt(const RE::BGSKeywordForm* a_kwForm) noexcept;
    [[nodiscard]] bool IsToxicityExactExcluded(const RE::AlchemyItem* a_potion) noexcept;
    [[nodiscard]] bool IsToxicityKeywordExcluded(const RE::AlchemyItem* a_potion) noexcept;
    [[nodiscard]] bool IsToxicityIncludedDecoction(const RE::AlchemyItem* a_potion) noexcept;
    [[nodiscard]] bool IsToxicityIncludedPotion(const RE::AlchemyItem* a_potion) noexcept;
    [[nodiscard]] RE::SpellItem* GetToxicityOverdoseSpell() noexcept;
    [[nodiscard]] bool IsToxicityOverdoseSpellApplied() noexcept;
    void SyncToxicityOverdoseSpellOnMainThread(RE::Actor* a_player, bool a_overdosed) noexcept;
    void TeardownToxicityOverdoseSpellOnMainThread() noexcept;
    void QueueToxicityOverdoseSpellTeardown() noexcept;
    void ResetToxicityOverdoseSpellState() noexcept;
    [[nodiscard]] float GetToxicityThresholdBonus(const RE::Actor* a_player) noexcept;
    [[nodiscard]] float GetToxicityMaxBonus(const RE::Actor* a_player) noexcept;
    [[nodiscard]] float GetToxicityDecayMultBonus(const RE::Actor* a_player) noexcept;

    // Group Combat keywords, lists & AVG (0xA80..0xA85, 0xB95..0xB97)
    [[nodiscard]] bool IsGroupTicketExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsGroupHeavyTicketCost(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsGroupPackSwarm(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsGagOrderExempt(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] float GetCombatTicketCostOverride(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool HasCombatRingStateAvg() noexcept;
    void SyncCombatRingStateAvg(RE::Actor* a_actor, std::uint8_t a_ringState) noexcept;

    [[nodiscard]] bool HasPepe() noexcept;
    [[nodiscard]] RE::BGSKeyword* KeywordByIndex(std::size_t a_index) noexcept;
    [[nodiscard]] RE::ActorValue AvgActorValue(std::size_t a_index) noexcept;
}
