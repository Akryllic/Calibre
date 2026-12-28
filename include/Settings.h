#pragma once

#include <cstdint>
#include <mutex>
#include <string_view>

namespace Settings
{
    // Trivially copyable tuning snapshot stored in word-atomic seqlock storage so combat, magic, and UI hooks read lock-free.
    struct RuntimeTuning
    {
        bool enabled{ true };

        // Pillar 4: Difficulty & Combat Commitments
        bool difficultyEnabled{ true };
        bool patchPauseMenuDifficulty{ true };
        std::uint8_t activePreset{ 1u };
        std::uint8_t defaultPreset{ 1u };
        float damageDealt{ 1.00f };
        float damageTaken{ 1.00f };
        float weaponDamage{ 1.00f };
        float ammoDamage{ 1.00f };
        float companionDamage{ 1.00f };
        float rangedLethality{ 1.00f };
        bool isolateNpcVsNpcFromPlayerDealt{ true };
        bool playerKillmoveProtection{ true };
        bool attacksOfOpportunity{ true };
        float aooMeleeOpenMult{ 1.15f };
        float aooRangedCastOpenMult{ 1.20f };
        bool movementCommitments{ true };
        float meleeAttackSpeedMult{ 0.75f };
        float powerAttackSpeedMult{ 0.55f };
        float bowDrawSpeedMult{ 0.65f };
        float spellCastSpeedMult{ 0.80f };

        // Pillar 1: Criticals & Precision
        bool criticalsEnabled{ true };
        float critDamage{ 0.50f };
        bool npcCrits{ true };
        float npcCritDamage{ 0.50f };
        std::int32_t chanceLimit{ 2 };
        float chanceSoftKnee{ 35.0f };
        float chanceCeiling{ 65.0f };
        bool critResist{ true };
        float critResistFloor{ 0.10f };
        bool magicCrits{ false };
        float magicCritChance{ 5.0f };
        float magicCritShare{ 0.50f };
        bool locationalCrits{ true };
        float headChance{ 2.0f };
        float headDamage{ 1.5f };
        float torsoChance{ 1.0f };
        float torsoDamage{ 1.0f };
        float limbChance{ 0.5f };
        float limbDamage{ 0.75f };
        bool notifyOnCrit{ true };
        float daggerChance{ 15.0f };
        float swordChance{ 10.0f };
        float unarmedChance{ 10.0f };
        float warAxeChance{ 8.0f };
        float maceChance{ 6.0f };
        float greatswordChance{ 8.0f };
        float battleaxeChance{ 7.0f };
        float warhammerChance{ 5.0f };
        float bowChance{ 12.0f };
        float crossbowChance{ 10.0f };
        float daggerShare{ 1.0f };
        float swordShare{ 1.0f };
        float unarmedShare{ 1.0f };
        float warAxeShare{ 1.0f };
        float maceShare{ 1.0f };
        float greatswordShare{ 1.0f };
        float battleaxeShare{ 1.0f };
        float warhammerShare{ 1.0f };
        float bowShare{ 1.0f };
        float crossbowShare{ 1.0f };

        // Pillar 2: Stamina, Blocking, Parry, Poise & Aim Sway
        bool staminaEnabled{ true };
        bool normalSwingStamina{ true };
        float unarmedSwingCost{ 4.0f };
        float oneHandSwingBase{ 3.0f };
        float twoHandSwingBase{ 3.5f };
        float swingWeightMult{ 0.25f };
        float twoHandSwingMult{ 1.15f };
        float oneHandSwingMin{ 3.5f };
        float oneHandSwingMax{ 10.0f };
        float twoHandSwingMin{ 7.5f };
        float twoHandSwingMax{ 13.5f };
        bool shortBreathPowerAttacks{ true };
        float shortBreathMinStamina{ 10.0f };
        float shortBreathMinRatio{ 0.25f };
        float shortBreathExtraDelaySec{ 0.75f };
        bool jumpStamina{ true };
        float jumpStaminaCost{ 6.0f };
        float mountedJumpPlayerCost{ 10.0f };
        bool blockJumpAtZeroStamina{ false };
        bool rangedStamina{ true };
        float bowFireCost{ 4.0f };
        float bowHoldGraceSec{ 2.0f };
        float bowOverHoldDrainPerSec{ 6.0f };
        float crossbowFireCost{ 8.0f };
        bool actionRegenPause{ true };
        float neutralCombatRegenMult{ 2.25f };
        bool pauseMagickaRegenOnStagger{ true };
        bool armorConditioning{ true };
        float armorWeightRegenFactor{ 0.0035f };
        float armorConditioningFloor{ 0.80f };
        bool shieldBlockRedirection{ true };
        float heavyShieldStabilityMult{ 0.85f };
        float lightShieldStabilityMult{ 0.95f };
        bool weaponParrySplit{ true };
        float twoHandChipRedirectShare{ 0.50f };
        float oneHandChipRedirectShare{ 0.25f };
        float torchChipRedirectShare{ 0.15f };
        float twoHandParryDrainMult{ 0.95f };
        float oneHandParryDrainMult{ 1.15f };
        float torchParryDrainMult{ 1.35f };
        bool composedBlockMitigation{ true };
        float composedShieldMitigationMult{ 0.50f };
        float composedWeaponMitigationMult{ 0.75f };
        bool composedShieldRecoil{ true };
        bool postureWeaponMultipliers{ true };
        float bluntBlockStaminaMult{ 1.35f };
        float unarmedBlockStaminaMult{ 1.30f };
        float axeBlockStaminaMult{ 1.15f };
        float powerAttackBlockStaminaMult{ 1.25f };
        float frostBlockStaminaMult{ 1.00f };
        std::int32_t composureMode{ 2 };
        float exhaustedThresholdPct{ 20.0f };
        float exhaustedDamageMult{ 0.80f };
        float exhaustedBlockDrainMult{ 1.25f };
        float exhaustedIncomingStaggerMult{ 1.25f };
        bool exhaustedSpellStrain{ true };
        float exhaustedSpellCostMult{ 1.15f };
        bool spellStaminaCost{ false };
        float spellStaminaCostMult{ 0.25f };
        bool staminaSpellScaling{ false };
        float staminaSpellMaxBonus{ 0.15f };
        bool calibrePunishWindows{ true };
        float breakStaggerCooldownSec{ 8.0f };
        float breakPunishWindowSec{ 2.5f };
        float breakBonusCritChancePct{ 25.0f };
        float windUpBonusCritChancePct{ 15.0f };
        float windUpBonusStaggerMult{ 1.35f };
        bool poiseEnabled{ true };
        float playerPoiseMult{ 1.00f };
        float npcPoiseMult{ 1.00f };
        float poiseRegenDelaySec{ 2.25f };
        float poiseHyperArmorMult{ 0.50f };
        float poiseBreakImmunitySec{ 2.50f };
        bool wardPostureDefense{ true };
        float wardStaggerReductionMin{ 0.35f };
        float wardStaggerReductionMax{ 0.60f };
        bool staggerBreakCrowdShove{ false };
        float crowdShoveRadius{ 220.0f };
        float crowdShoveSpeedMps{ 4.5f };
        float crowdShoveCooldownSec{ 12.0f };
        std::int32_t trueHudPoiseBar{ 1 };
        bool trueHudFlashOnBreak{ true };
        bool aimSway{ true };
        float aimSwayMaxDegrees{ 1.75f };
        float aimSwayMinSkillMult{ 0.15f };
        float aimSwayBaseFreqHz{ 0.55f };
        float aimSwayExhaustedMult{ 2.25f };
        float aimSwayExhaustedFreqMult{ 1.80f };
        float aimSwayDrawUnsettledMult{ 1.25f };
        float aimSwayCrossbowMult{ 0.40f };
        float aimSwaySneakMult{ 0.70f };
        float aimSwayZoomMult{ 0.60f };

        // Pillar 3: Gear Progression, Tempering & Physical Mitigation
        bool gearMitigationEnabled{ true };
        bool hyperbolicMitigation{ true };
        float armourHalfMitigationK{ 240.0f };
        bool preCapPenetration{ true };
        float heavyArmourCeiling{ 0.75f };
        float lightArmourCeiling{ 0.60f };
        float clothFleshCeiling{ 0.38f };
        float creatureCarapaceCeiling{ 0.65f };
        float negativeArmourFloor{ -0.50f };
        float heavyShieldCeilingBonus{ 0.05f };
        float lightShieldCeilingBonus{ 0.03f };
        float slotWeightCuirass{ 0.45f };
        float slotWeightHelmet{ 0.20f };
        float slotWeightGauntlets{ 0.175f };
        float slotWeightBoots{ 0.175f };
        bool physicalMatchups{ true };
        float matchupIntensity{ 1.00f };
        float slashVsHeavyPlateMult{ 0.85f };
        float bowPierceVsHeavyPlateMult{ 0.85f };
        float hybridVsHeavyPlateMult{ 1.00f };
        float bluntVsHeavyPlateMult{ 1.15f };
        float unarmedVsHeavyPlateMult{ 0.75f };
        float crossbowBoltVsHeavyPlateMult{ 1.10f };
        bool automatonHeavyPlate{ true };
        bool exposedSlotPenalty{ false };
        float exposedSlotMaxPenalty{ 0.20f };
        bool fleshCoversExposedSlots{ true };
        float fleshSpellArmourThreshold{ 40.0f };
        bool armourRepricing{ true };
        bool weaponRepricing{ true };
        bool ammoRepricing{ true };
        bool repriceWeights{ true };
        bool repriceGoldValues{ true };
        float lightArmourLadderScale{ 1.00f };
        float heavyArmourLadderScale{ 1.00f };
        float armouredClothingScale{ 1.00f };
        float weaponLadderScale{ 1.00f };
        float ammoLadderScale{ 1.00f };
        bool preserveUniqueArtifactRatios{ true };
        float uniqueRatioMin{ 0.65f };
        float uniqueRatioMax{ 1.45f };
        float uniqueRatioSnapTolerance{ 0.05f };
        bool armourTemperCompression{ true };
        bool weaponTemperCompression{ true };
        float armourLegendaryBonusShare{ 0.24f };
        float weaponLegendaryBonusShare{ 0.12f };
        float armourOverTemperAsymptote{ 0.36f };
        float weaponOverTemperAsymptote{ 0.20f };
        bool showBottomBarMitigationPct{ true };
        bool syncDisplayedDamageToDifficulty{ true };

        // Pillar 5: Magic Defense
        bool magicDefenseEnabled{ true };
        bool hyperbolicSpellAbsorption{ true };
        float absorbSoftKneePct{ 40.0f };
        float absorbMaxPct{ 75.0f };
        float siphonEfficiency{ 0.60f };
        float reservoirBaseCap{ 100.0f };
        float reservoirDecayPerSec{ 2.0f };
        float reservoirDecayGraceSec{ 15.0f };
        float spellDischargeMaxShare{ 0.50f };
        float weaponDischargeAmount{ 15.0f };
        float shoutDischargeMax{ 50.0f };
        float shoutCooldownTrimMax{ 0.25f };
        bool timedWardParry{ true };
        float wardParryWindowSec{ 0.35f };
        float wardParryDrainMult{ 0.50f };
        float wardParryReservoirBurst{ 20.0f };
        float wardParryMagickaBurst{ 15.0f };
        bool elementalSoftCap{ true };
        float elementalSoftKnee{ 0.65f };
        float elementalHardCap{ 0.85f };

        // Pillar 6: Alchemical Toxicity
        bool toxicityEnabled{ true };
        bool autoScaleFromAlchemyPerks{ true };
        float baseMaxToxicity{ 100.0f };
        float perkMaxToxicityBonus{ 30.0f };
        float baseSafeThresholdPct{ 50.0f };
        float perkSafeThresholdBonusPct{ 25.0f };
        float safeThresholdHardCapPct{ 85.0f };
        float combatPotionToxicity{ 28.0f };
        float decoctionReservedToxicity{ 45.0f };
        float baseDecayPerSec{ 0.55f };
        float outOfCombatDecayMult{ 1.15f };
        float skillMaxDecayBonusMult{ 0.35f };
        float overdoseDrainPctPerSec{ 0.005f };
        bool overdoseCanKill{ false };
        bool blockDrinkAtMaxToxicity{ false };
        bool toxicityHudBar{ true };
        std::int32_t toxicityHudStyle{ 0 };
        std::int32_t toxicityHudBackdrop{ 1 };
        bool toxicityHudEmblem{ true };
        bool toxicityHudLabel{ true };
        bool toxicityHudAlwaysShow{ false };

        // Group Combat
        bool groupCombatEnabled{ true };
        std::int32_t meleePoolCapacity{ 100 };
        std::int32_t mountedMeleePoolCapacity{ 500 };
        std::int32_t frontMeleeTicketCost{ 60 };
        std::int32_t backMeleeTicketCost{ 40 };
        std::int32_t packSwarmTicketCost{ 30 };
        std::int32_t heavyBruteTicketCost{ 100 };
        bool offScreenMeleeGate{ true };
        float cleaveRetaliationSec{ 5.0f };
        float playerSeizureSec{ 1.25f };
        std::int32_t rangedAimPoolCapacity{ 100 };
        std::int32_t rangedAimTicketCost{ 40 };
        std::int32_t rangedFirePoolCapacity{ 100 };
        std::int32_t rangedFireTicketCost{ 90 };
        float rangedVolleyRotateSec{ 5.0f };
        bool normalizeCombatStyles{ true };
        bool stealthAlarmDelayEnabled{ true };
        float stealthAlarmDelaySec{ 1.75f };
    };

    // Reads Data/SKSE/Plugins/Calibre.ini and publishes the lock-free runtime tuning snapshot.
    void Load();

    // Caches engine stamina regen delay GMST on kDataLoaded after Load().
    void OnDataLoaded();

    [[nodiscard]] bool IsActive() noexcept;
    [[nodiscard]] bool IsSpellStaminaCostActive() noexcept;
    [[nodiscard]] bool IsStaminaSpellScalingActive() noexcept;
    [[nodiscard]] RuntimeTuning Snapshot() noexcept;
    [[nodiscard]] float DamagedStaminaRegenDelayGmst() noexcept;

    [[nodiscard]] float GetSetting(std::string_view a_section, std::string_view a_key, float a_fallback);
    void SaveSetting(std::string_view a_section, std::string_view a_key, float a_value);

    // Mutates in-memory settings and queues a deferred INI flush; caller must hold Settings::Lock().
    void SaveSettingInMemoryLocked(std::string_view a_section, std::string_view a_key, float a_value);
    void FlushPendingIniLocked();

    // Applies one of the 4 named Difficulty presets (1=Standard..4=Lethal), optionally deferring disk flush.
    bool ApplyDifficultyPreset(std::uint8_t a_presetId, bool a_flushToDisk = true);
    void SyncDetectedPresetToIni(bool a_flushToDisk = true);
    void ResetToDefaults();
    void ResetDifficultyToStandard();

    void ApplyAllOnMainThread();
    void QueueMainThreadApply();

    [[nodiscard]] std::uint64_t LoadGeneration() noexcept;
    void BumpLoadGeneration() noexcept;

    [[nodiscard]] bool IsInGameSession() noexcept;
    void SetInGameSession(bool a_inSession) noexcept;

    // Shared recursive mutex serializing INI map access, FLICK pending-slider state, and file I/O across UI and SKSE threads.
    [[nodiscard]] std::unique_lock<std::recursive_mutex> Lock();
}
