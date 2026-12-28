#include "PCH.h"
#include "Settings.h"
#include "SettingsInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Bridges.h"
#include "CombatStyles.h"
#include "CoreForms.h"
#include "Crit.h"
#include "Difficulty.h"
#include "GearRepricer.h"
#include "Mitigation.h"
#include "Poise.h"
#include "SpellAbsorption.h"
#include "Toxicity.h"
#include "ToxicityHud.h"
#include "logger.h"

namespace
{
    using Settings::Detail::FormatIniValue;
    using Settings::Detail::MakeKey;

    std::recursive_mutex g_lock;
    std::unordered_map<std::string, float> g_values;
    std::vector<std::tuple<std::string, std::string, float>> g_pendingIniWrites;

    static_assert(std::is_trivially_copyable_v<Settings::RuntimeTuning>);
    constexpr std::size_t TUNING_WORDS =
        (sizeof(Settings::RuntimeTuning) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);

    // Word-atomic seqlock prevents torn reads and C++23 data-race UB on hot combat and UI hooks.
    std::array<std::atomic<std::uint64_t>, TUNING_WORDS> g_tuningWords{};
    std::atomic<std::uint32_t> g_tuningSeq{ 0 };
    std::atomic_bool g_enabled{ true };
    std::atomic_bool g_spellStaminaCostActive{ false };
    std::atomic_bool g_staminaSpellScalingActive{ false };
    std::atomic<float> g_damagedStaminaRegenDelay{ 0.75f };
    std::atomic<std::uint64_t> g_loadGeneration{ 1 };
    std::atomic_bool g_applyQueued{ false };
    std::atomic_bool g_inGameSession{ false };

    [[nodiscard]] float ReadLocked(std::string_view a_section, std::string_view a_key, float a_fallback) noexcept
    {
        const auto it = g_values.find(MakeKey(a_section, a_key));
        if (it == g_values.end() || !std::isfinite(it->second)) {
            return a_fallback;
        }
        return it->second;
    }

    [[nodiscard]] float ReadWithLegacyLocked(
        std::string_view a_section,
        std::string_view a_key,
        std::string_view a_legacyKey,
        float a_fallback) noexcept
    {
        if (const auto it = g_values.find(MakeKey(a_section, a_key)); it != g_values.end() && std::isfinite(it->second)) {
            return it->second;
        }
        return ReadLocked(a_section, a_legacyKey, a_fallback);
    }

    [[nodiscard]] bool ReadBoolLocked(std::string_view a_section, std::string_view a_key, bool a_fallback) noexcept
    {
        return ReadLocked(a_section, a_key, a_fallback ? 1.0f : 0.0f) != 0.0f;
    }

    [[nodiscard]] float ReadClampedLocked(
        std::string_view a_section,
        std::string_view a_key,
        float a_fallback,
        float a_min,
        float a_max) noexcept
    {
        return std::clamp(ReadLocked(a_section, a_key, a_fallback), a_min, a_max);
    }

    [[nodiscard]] std::int32_t ReadIntLocked(
        std::string_view a_section,
        std::string_view a_key,
        std::int32_t a_fallback,
        std::int32_t a_min,
        std::int32_t a_max) noexcept
    {
        const float raw = ReadLocked(a_section, a_key, static_cast<float>(a_fallback));
        return std::clamp(static_cast<std::int32_t>(std::lround(raw)), a_min, a_max);
    }

    void PopulateDifficultyAndCritLocked(Settings::RuntimeTuning& t) noexcept
    {
        t.enabled = ReadBoolLocked("General", "Enabled", true);

        t.difficultyEnabled = ReadBoolLocked("Difficulty", "Enabled", true);
        t.patchPauseMenuDifficulty = ReadBoolLocked("Difficulty", "PatchPauseMenuDifficulty", true);
        t.activePreset = static_cast<std::uint8_t>(ReadIntLocked("Difficulty", "ActivePreset", 1, 0, 4));
        t.defaultPreset = static_cast<std::uint8_t>(ReadIntLocked("Difficulty", "DefaultPreset", 1, 1, 4));
        t.damageDealt = ReadClampedLocked("Difficulty", "DamageDealt", 1.00f, 0.25f, 3.00f);
        t.damageTaken = ReadClampedLocked("Difficulty", "DamageTaken", 1.00f, 0.25f, 4.00f);
        t.weaponDamage = ReadClampedLocked("Difficulty", "WeaponDamage", 1.00f, 0.50f, 2.00f);
        t.ammoDamage = ReadClampedLocked("Difficulty", "AmmoDamage", 1.00f, 0.50f, 2.00f);
        t.companionDamage = ReadClampedLocked("Difficulty", "CompanionDamage", 1.00f, 0.25f, 2.00f);
        t.rangedLethality = ReadClampedLocked("Difficulty", "RangedLethality", 1.00f, 0.50f, 2.50f);
        t.isolateNpcVsNpcFromPlayerDealt = ReadBoolLocked("Difficulty", "IsolateNpcVsNpcFromPlayerDealt", true);
        t.playerKillmoveProtection = ReadBoolLocked("Difficulty", "PlayerKillmoveProtection", true);
        t.attacksOfOpportunity = ReadBoolLocked("Difficulty", "AttacksOfOpportunity", true);
        t.aooMeleeOpenMult = ReadClampedLocked("Difficulty", "AoOMeleeOpenMult", 1.15f, 1.00f, 2.50f);
        t.aooRangedCastOpenMult = ReadClampedLocked("Difficulty", "AoORangedCastOpenMult", 1.20f, 1.00f, 2.50f);
        t.movementCommitments = ReadBoolLocked("Difficulty", "MovementCommitments", true);
        t.meleeAttackSpeedMult = ReadClampedLocked("Difficulty", "MeleeAttackSpeedMult", 0.75f, 0.25f, 1.25f);
        t.powerAttackSpeedMult = ReadClampedLocked("Difficulty", "PowerAttackSpeedMult", 0.55f, 0.20f, 1.25f);
        t.bowDrawSpeedMult = ReadClampedLocked("Difficulty", "BowDrawSpeedMult", 0.65f, 0.25f, 1.25f);
        t.spellCastSpeedMult = ReadClampedLocked("Difficulty", "SpellCastSpeedMult", 0.80f, 0.25f, 1.25f);

        t.criticalsEnabled = ReadBoolLocked("Criticals", "Enabled", true);
        t.critDamage = ReadClampedLocked("Criticals", "CritDamage", 0.50f, 0.00f, 5.00f);
        t.npcCrits = ReadBoolLocked("Criticals", "NpcCrits", true);
        t.npcCritDamage = ReadClampedLocked("Criticals", "NpcCritDamage", 0.50f, 0.00f, 5.00f);
        t.chanceLimit = ReadIntLocked("Criticals", "ChanceLimit", 2, 0, 2);
        t.chanceSoftKnee = ReadClampedLocked("Criticals", "ChanceSoftKnee", 35.0f, 0.0f, 100.0f);
        t.chanceCeiling = ReadClampedLocked("Criticals", "ChanceCeiling", 65.0f, 1.0f, 100.0f);
        t.critResist = ReadBoolLocked("Criticals", "CritResist", true);
        t.critResistFloor = ReadClampedLocked("Criticals", "CritResistFloor", 0.10f, 0.00f, 1.00f);
        t.magicCrits = ReadBoolLocked("Criticals", "MagicCrits", false);
        t.magicCritChance = ReadClampedLocked("Criticals", "MagicCritChance", 5.0f, 0.0f, 100.0f);
        t.magicCritShare = ReadClampedLocked("Criticals", "MagicCritShare", 0.50f, 0.0f, 3.0f);
        t.locationalCrits = ReadBoolLocked("Criticals", "LocationalCrits", true);
        t.headChance = ReadClampedLocked("Criticals", "HeadChance", 2.0f, 0.0f, 5.0f);
        t.headDamage = ReadClampedLocked("Criticals", "HeadDamage", 1.5f, 0.0f, 5.0f);
        t.torsoChance = ReadClampedLocked("Criticals", "TorsoChance", 1.0f, 0.0f, 5.0f);
        t.torsoDamage = ReadClampedLocked("Criticals", "TorsoDamage", 1.0f, 0.0f, 5.0f);
        t.limbChance = ReadClampedLocked("Criticals", "LimbChance", 0.5f, 0.0f, 5.0f);
        t.limbDamage = ReadClampedLocked("Criticals", "LimbDamage", 0.75f, 0.0f, 5.0f);
        t.notifyOnCrit = ReadBoolLocked("Criticals", "NotifyOnCrit", true);
        t.daggerChance = ReadClampedLocked("Criticals", "DaggerChance", 15.0f, 0.0f, 100.0f);
        t.swordChance = ReadClampedLocked("Criticals", "SwordChance", 10.0f, 0.0f, 100.0f);
        t.unarmedChance = ReadClampedLocked("Criticals", "UnarmedChance", 10.0f, 0.0f, 100.0f);
        t.warAxeChance = ReadClampedLocked("Criticals", "WarAxeChance", 8.0f, 0.0f, 100.0f);
        t.maceChance = ReadClampedLocked("Criticals", "MaceChance", 6.0f, 0.0f, 100.0f);
        t.greatswordChance = ReadClampedLocked("Criticals", "GreatswordChance", 8.0f, 0.0f, 100.0f);
        t.battleaxeChance = ReadClampedLocked("Criticals", "BattleaxeChance", 7.0f, 0.0f, 100.0f);
        t.warhammerChance = ReadClampedLocked("Criticals", "WarhammerChance", 5.0f, 0.0f, 100.0f);
        t.bowChance = ReadClampedLocked("Criticals", "BowChance", 12.0f, 0.0f, 100.0f);
        t.crossbowChance = ReadClampedLocked("Criticals", "CrossbowChance", 10.0f, 0.0f, 100.0f);
        t.daggerShare = ReadClampedLocked("Criticals", "DaggerShare", 1.0f, 0.0f, 5.0f);
        t.swordShare = ReadClampedLocked("Criticals", "SwordShare", 1.0f, 0.0f, 5.0f);
        t.unarmedShare = ReadClampedLocked("Criticals", "UnarmedShare", 1.0f, 0.0f, 5.0f);
        t.warAxeShare = ReadClampedLocked("Criticals", "WarAxeShare", 1.0f, 0.0f, 5.0f);
        t.maceShare = ReadClampedLocked("Criticals", "MaceShare", 1.0f, 0.0f, 5.0f);
        t.greatswordShare = ReadClampedLocked("Criticals", "GreatswordShare", 1.0f, 0.0f, 5.0f);
        t.battleaxeShare = ReadClampedLocked("Criticals", "BattleaxeShare", 1.0f, 0.0f, 5.0f);
        t.warhammerShare = ReadClampedLocked("Criticals", "WarhammerShare", 1.0f, 0.0f, 5.0f);
        t.bowShare = ReadClampedLocked("Criticals", "BowShare", 1.0f, 0.0f, 5.0f);
        t.crossbowShare = ReadClampedLocked("Criticals", "CrossbowShare", 1.0f, 0.0f, 5.0f);
    }

    void PopulateStaminaLocked(Settings::RuntimeTuning& t) noexcept
    {
        t.staminaEnabled = ReadBoolLocked("Stamina", "Enabled", true);
        t.normalSwingStamina = ReadBoolLocked("Stamina", "NormalSwingStamina", true);
        t.unarmedSwingCost = ReadClampedLocked("Stamina", "UnarmedSwingCost", 4.0f, 0.0f, 30.0f);
        t.oneHandSwingBase = ReadClampedLocked("Stamina", "OneHandSwingBase", 3.0f, 0.0f, 20.0f);
        t.twoHandSwingBase = ReadClampedLocked("Stamina", "TwoHandSwingBase", 3.5f, 0.0f, 20.0f);
        t.swingWeightMult = ReadClampedLocked("Stamina", "SwingWeightMult", 0.25f, 0.0f, 2.0f);
        t.twoHandSwingMult = ReadClampedLocked("Stamina", "TwoHandSwingMult", 1.15f, 0.5f, 3.0f);
        t.oneHandSwingMin = ReadClampedLocked("Stamina", "OneHandSwingMin", 3.5f, 0.0f, 30.0f);
        t.oneHandSwingMax = ReadClampedLocked("Stamina", "OneHandSwingMax", 10.0f, t.oneHandSwingMin, 40.0f);
        t.twoHandSwingMin = ReadClampedLocked("Stamina", "TwoHandSwingMin", 7.5f, 0.0f, 30.0f);
        t.twoHandSwingMax = ReadClampedLocked("Stamina", "TwoHandSwingMax", 13.5f, t.twoHandSwingMin, 50.0f);

        t.shortBreathPowerAttacks = ReadBoolLocked("Stamina", "ShortBreathPowerAttacks", true);
        t.shortBreathMinStamina = ReadClampedLocked("Stamina", "ShortBreathMinStamina", 10.0f, 1.0f, 50.0f);
        t.shortBreathMinRatio = ReadClampedLocked("Stamina", "ShortBreathMinRatio", 0.25f, 0.10f, 0.90f);
        t.shortBreathExtraDelaySec = ReadClampedLocked("Stamina", "ShortBreathExtraDelaySec", 0.75f, 0.0f, 5.0f);

        t.jumpStamina = ReadBoolLocked("Stamina", "JumpStamina", true);
        t.jumpStaminaCost = ReadClampedLocked("Stamina", "JumpStaminaCost", 6.0f, 0.0f, 40.0f);
        t.mountedJumpPlayerCost = ReadClampedLocked("Stamina", "MountedJumpPlayerCost", 10.0f, 0.0f, 40.0f);
        t.blockJumpAtZeroStamina = ReadBoolLocked("Stamina", "BlockJumpAtZeroStamina", false);

        t.rangedStamina = ReadBoolLocked("Stamina", "RangedStamina", true);
        t.bowFireCost = ReadClampedLocked("Stamina", "BowFireCost", 4.0f, 0.0f, 30.0f);
        t.bowHoldGraceSec = ReadClampedLocked("Stamina", "BowHoldGraceSec", 2.0f, 0.0f, 10.0f);
        t.bowOverHoldDrainPerSec = ReadClampedLocked("Stamina", "BowOverHoldDrainPerSec", 6.0f, 0.0f, 30.0f);
        t.crossbowFireCost = ReadClampedLocked("Stamina", "CrossbowFireCost", 8.0f, 0.0f, 30.0f);

        t.actionRegenPause = ReadBoolLocked("Stamina", "ActionRegenPause", true);
        t.neutralCombatRegenMult = ReadClampedLocked("Stamina", "NeutralCombatRegenMult", 2.25f, 0.5f, 5.0f);
        t.pauseMagickaRegenOnStagger = ReadBoolLocked("Stamina", "PauseMagickaRegenOnStagger", true);
        t.armorConditioning = ReadBoolLocked("Stamina", "ArmorConditioning", true);
        t.armorWeightRegenFactor = ReadClampedLocked("Stamina", "ArmorWeightRegenFactor", 0.0035f, 0.0f, 0.02f);
        t.armorConditioningFloor = ReadClampedLocked("Stamina", "ArmorConditioningFloor", 0.80f, 0.20f, 1.0f);

        t.shieldBlockRedirection = ReadBoolLocked("Stamina", "ShieldBlockRedirection", true);
        t.heavyShieldStabilityMult = ReadClampedLocked("Stamina", "HeavyShieldStabilityMult", 0.85f, 0.25f, 2.0f);
        t.lightShieldStabilityMult = ReadClampedLocked("Stamina", "LightShieldStabilityMult", 0.95f, 0.25f, 2.0f);
        t.weaponParrySplit = ReadBoolLocked("Stamina", "WeaponParrySplit", true);
        t.twoHandChipRedirectShare = ReadClampedLocked("Stamina", "TwoHandChipRedirectShare", 0.50f, 0.0f, 0.95f);
        t.oneHandChipRedirectShare = ReadClampedLocked("Stamina", "OneHandChipRedirectShare", 0.25f, 0.0f, 0.95f);
        t.torchChipRedirectShare = ReadClampedLocked("Stamina", "TorchChipRedirectShare", 0.15f, 0.0f, 0.95f);
        t.twoHandParryDrainMult = ReadClampedLocked("Stamina", "TwoHandParryDrainMult", 0.95f, 0.25f, 3.0f);
        t.oneHandParryDrainMult = ReadClampedLocked("Stamina", "OneHandParryDrainMult", 1.15f, 0.25f, 3.0f);
        t.torchParryDrainMult = ReadClampedLocked("Stamina", "TorchParryDrainMult", 1.35f, 0.25f, 3.0f);

        t.composedBlockMitigation = ReadBoolLocked("Stamina", "ComposedBlockMitigation", true);
        t.composedShieldMitigationMult = ReadClampedLocked("Stamina", "ComposedShieldMitigationMult", 0.50f, 0.10f, 1.0f);
        t.composedWeaponMitigationMult = ReadClampedLocked("Stamina", "ComposedWeaponMitigationMult", 0.75f, 0.10f, 1.0f);
        t.composedShieldRecoil = ReadBoolLocked("Stamina", "ComposedShieldRecoil", true);
        t.postureWeaponMultipliers = ReadBoolLocked("Stamina", "PostureWeaponMultipliers", true);
        t.bluntBlockStaminaMult = ReadClampedLocked("Stamina", "BluntBlockStaminaMult", 1.35f, 0.5f, 3.0f);
        t.unarmedBlockStaminaMult = ReadClampedLocked("Stamina", "UnarmedBlockStaminaMult", 1.30f, 0.5f, 3.0f);
        t.axeBlockStaminaMult = ReadClampedLocked("Stamina", "AxeBlockStaminaMult", 1.15f, 0.5f, 3.0f);
        t.powerAttackBlockStaminaMult = ReadClampedLocked("Stamina", "PowerAttackBlockStaminaMult", 1.25f, 0.5f, 3.0f);
        t.frostBlockStaminaMult = ReadClampedLocked("Stamina", "FrostBlockStaminaMult", 1.00f, 0.5f, 3.0f);

        t.composureMode = ReadIntLocked("Stamina", "ComposureMode", 2, 0, 2);
        t.exhaustedThresholdPct = ReadClampedLocked("Stamina", "ExhaustedThresholdPct", 20.0f, 5.0f, 50.0f);
        t.exhaustedDamageMult = ReadClampedLocked("Stamina", "ExhaustedDamageMult", 0.80f, 0.25f, 1.0f);
        t.exhaustedBlockDrainMult = ReadClampedLocked("Stamina", "ExhaustedBlockDrainMult", 1.25f, 1.0f, 3.0f);
        t.exhaustedIncomingStaggerMult = ReadClampedLocked("Stamina", "ExhaustedIncomingStaggerMult", 1.25f, 1.0f, 3.0f);
        t.exhaustedSpellStrain = ReadBoolLocked("Stamina", "ExhaustedSpellStrain", true);
        t.exhaustedSpellCostMult = ReadClampedLocked("Stamina", "ExhaustedSpellCostMult", 1.15f, 1.0f, 2.5f);
        t.spellStaminaCost = ReadBoolLocked("Stamina", "SpellStaminaCost", false);
        t.spellStaminaCostMult = ReadClampedLocked("Stamina", "SpellStaminaCostMult", 0.25f, 0.0f, 2.0f);
        t.staminaSpellScaling = ReadBoolLocked("Stamina", "StaminaSpellScaling", false);
        t.staminaSpellMaxBonus = ReadClampedLocked("Stamina", "StaminaSpellMaxBonus", 0.15f, 0.0f, 1.0f);

        t.calibrePunishWindows = ReadBoolLocked("Stamina", "CalibrePunishWindows", true);
        t.breakStaggerCooldownSec = ReadClampedLocked("Stamina", "BreakStaggerCooldownSec", 8.0f, 1.0f, 30.0f);
        t.breakPunishWindowSec = ReadClampedLocked("Stamina", "BreakPunishWindowSec", 2.5f, 0.5f, 10.0f);
        t.breakBonusCritChancePct = ReadClampedLocked("Stamina", "BreakBonusCritChancePct", 25.0f, 0.0f, 100.0f);
        t.windUpBonusCritChancePct = ReadClampedLocked("Stamina", "WindUpBonusCritChancePct", 15.0f, 0.0f, 100.0f);
        t.windUpBonusStaggerMult = ReadClampedLocked("Stamina", "WindUpBonusStaggerMult", 1.35f, 1.0f, 3.0f);

        t.poiseEnabled = ReadBoolLocked("Stamina", "PoiseEnabled", true);
        t.playerPoiseMult = ReadClampedLocked("Stamina", "PlayerPoiseMult", 1.00f, 0.25f, 3.00f);
        t.npcPoiseMult = ReadClampedLocked("Stamina", "NpcPoiseMult", 1.00f, 0.25f, 3.00f);
        t.poiseRegenDelaySec = ReadClampedLocked("Stamina", "PoiseRegenDelaySec", 2.25f, 0.50f, 6.00f);
        t.poiseHyperArmorMult = ReadClampedLocked("Stamina", "PoiseHyperArmorMult", 0.50f, 0.10f, 1.00f);
        t.poiseBreakImmunitySec = ReadClampedLocked("Stamina", "PoiseBreakImmunitySec", 2.50f, 0.50f, 6.00f);
        t.wardPostureDefense = ReadBoolLocked("Stamina", "WardPostureDefense", true);
        t.wardStaggerReductionMin = ReadClampedLocked("Stamina", "WardStaggerReductionMin", 0.35f, 0.0f, 0.90f);
        t.wardStaggerReductionMax = ReadClampedLocked("Stamina", "WardStaggerReductionMax", 0.60f, t.wardStaggerReductionMin, 0.95f);
        t.staggerBreakCrowdShove = ReadBoolLocked("Stamina", "StaggerBreakCrowdShove", false);
        t.trueHudPoiseBar = ReadIntLocked("Stamina", "TrueHudPoiseBar", 1, 0, 2);
        t.trueHudFlashOnBreak = ReadBoolLocked("Stamina", "TrueHudFlashOnBreak", true);

        t.aimSway = ReadBoolLocked("AimSway", "AimSway", true);
        t.aimSwayMaxDegrees = ReadClampedLocked("AimSway", "AimSwayMaxDegrees", 1.75f, 0.0f, 6.0f);
        t.aimSwayMinSkillMult = ReadClampedLocked("AimSway", "AimSwayMinSkillMult", 0.15f, 0.05f, 1.0f);
        t.aimSwayBaseFreqHz = ReadClampedLocked("AimSway", "AimSwayBaseFreqHz", 0.55f, 0.10f, 2.5f);
        t.aimSwayExhaustedMult = ReadClampedLocked("AimSway", "AimSwayExhaustedMult", 2.25f, 1.0f, 5.0f);
        t.aimSwayExhaustedFreqMult = ReadClampedLocked("AimSway", "AimSwayExhaustedFreqMult", 1.80f, 1.0f, 4.0f);
        t.aimSwayDrawUnsettledMult = ReadClampedLocked("AimSway", "AimSwayDrawUnsettledMult", 1.25f, 1.0f, 3.0f);
        t.aimSwayCrossbowMult = ReadClampedLocked("AimSway", "AimSwayCrossbowMult", 0.40f, 0.0f, 1.5f);
        t.aimSwaySneakMult = ReadClampedLocked("AimSway", "AimSwaySneakMult", 0.70f, 0.10f, 1.5f);
        t.aimSwayZoomMult = ReadClampedLocked("AimSway", "AimSwayZoomMult", 0.60f, 0.10f, 1.5f);
    }

    void PopulateGearAndFutureLocked(Settings::RuntimeTuning& t) noexcept
    {
        t.gearMitigationEnabled = ReadBoolLocked("GearMitigation", "Enabled", true);
        t.hyperbolicMitigation = ReadBoolLocked("GearMitigation", "HyperbolicMitigation", true);
        t.armourHalfMitigationK = ReadClampedLocked("GearMitigation", "ArmourHalfMitigationK", 240.0f, 20.0f, 2000.0f);
        t.preCapPenetration = ReadBoolLocked("GearMitigation", "PreCapPenetration", true);
        t.heavyArmourCeiling = ReadClampedLocked("GearMitigation", "HeavyArmourCeiling", 0.75f, 0.10f, 0.90f);
        t.lightArmourCeiling = ReadClampedLocked("GearMitigation", "LightArmourCeiling", 0.60f, 0.10f, t.heavyArmourCeiling);
        t.clothFleshCeiling = ReadClampedLocked("GearMitigation", "ClothFleshCeiling", 0.38f, 0.05f, t.lightArmourCeiling);
        t.creatureCarapaceCeiling = ReadClampedLocked("GearMitigation", "CreatureCarapaceCeiling", 0.65f, 0.10f, 0.90f);
        t.negativeArmourFloor = ReadClampedLocked("GearMitigation", "NegativeArmourFloor", -0.50f, -2.00f, 0.00f);
        t.heavyShieldCeilingBonus = ReadClampedLocked("GearMitigation", "HeavyShieldCeilingBonus", 0.05f, 0.00f, 0.25f);
        t.lightShieldCeilingBonus = ReadClampedLocked("GearMitigation", "LightShieldCeilingBonus", 0.03f, 0.00f, 0.25f);
        t.slotWeightCuirass = ReadClampedLocked("GearMitigation", "SlotWeightCuirass", 0.45f, 0.05f, 1.00f);
        t.slotWeightHelmet = ReadClampedLocked("GearMitigation", "SlotWeightHelmet", 0.20f, 0.05f, 1.00f);
        t.slotWeightGauntlets = ReadClampedLocked("GearMitigation", "SlotWeightGauntlets", 0.175f, 0.05f, 1.00f);
        t.slotWeightBoots = ReadClampedLocked("GearMitigation", "SlotWeightBoots", 0.175f, 0.05f, 1.00f);

        t.physicalMatchups = ReadBoolLocked("GearMitigation", "PhysicalMatchups", true);
        t.matchupIntensity = ReadClampedLocked("GearMitigation", "MatchupIntensity", 1.00f, 0.00f, 2.00f);
        t.slashVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "SlashVsHeavyPlateMult", 0.85f, 0.25f, 2.00f);
        t.bowPierceVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "BowPierceVsHeavyPlateMult", 0.85f, 0.25f, 2.00f);
        t.hybridVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "HybridVsHeavyPlateMult", 1.00f, 0.25f, 2.00f);
        t.bluntVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "BluntVsHeavyPlateMult", 1.15f, 0.25f, 2.00f);
        t.unarmedVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "UnarmedVsHeavyPlateMult", 0.75f, 0.25f, 2.00f);
        t.crossbowBoltVsHeavyPlateMult = ReadClampedLocked("GearMitigation", "CrossbowBoltVsHeavyPlateMult", 1.10f, 0.25f, 2.00f);
        t.automatonHeavyPlate = ReadBoolLocked("GearMitigation", "AutomatonHeavyPlate", true);
        t.exposedSlotPenalty = ReadBoolLocked("GearMitigation", "ExposedSlotPenalty", false);
        t.exposedSlotMaxPenalty = ReadClampedLocked("GearMitigation", "ExposedSlotMaxPenalty", 0.20f, 0.00f, 0.50f);
        t.fleshCoversExposedSlots = ReadBoolLocked("GearMitigation", "FleshCoversExposedSlots", true);
        t.fleshSpellArmourThreshold = ReadClampedLocked("GearMitigation", "FleshSpellArmourThreshold", 40.0f, 0.0f, 300.0f);

        t.armourRepricing = ReadBoolLocked("GearMitigation", "ArmourRepricing", true);
        t.weaponRepricing = ReadBoolLocked("GearMitigation", "WeaponRepricing", true);
        t.ammoRepricing = ReadBoolLocked("GearMitigation", "AmmoRepricing", true);
        t.repriceWeights = ReadBoolLocked("GearMitigation", "RepriceWeights", true);
        t.repriceGoldValues = ReadBoolLocked("GearMitigation", "RepriceGoldValues", true);
        t.lightArmourLadderScale = ReadClampedLocked("GearMitigation", "LightArmourLadderScale", 1.00f, 0.25f, 3.00f);
        t.heavyArmourLadderScale = ReadClampedLocked("GearMitigation", "HeavyArmourLadderScale", 1.00f, 0.25f, 3.00f);
        t.armouredClothingScale = ReadClampedLocked("GearMitigation", "ArmouredClothingScale", 1.00f, 0.50f, 3.00f);
        t.weaponLadderScale = ReadClampedLocked("GearMitigation", "WeaponLadderScale", 1.00f, 0.25f, 3.00f);
        t.ammoLadderScale = ReadClampedLocked("GearMitigation", "AmmoLadderScale", 1.00f, 0.25f, 3.00f);
        t.preserveUniqueArtifactRatios = ReadBoolLocked("GearMitigation", "PreserveUniqueArtifactRatios", true);
        t.uniqueRatioMin = ReadClampedLocked("GearMitigation", "UniqueRatioMin", 0.65f, 0.25f, 1.00f);
        t.uniqueRatioMax = ReadClampedLocked("GearMitigation", "UniqueRatioMax", 1.45f, 1.00f, 3.00f);
        t.uniqueRatioSnapTolerance = ReadClampedLocked("GearMitigation", "UniqueRatioSnapTolerance", 0.05f, 0.00f, 0.25f);
        t.armourTemperCompression = ReadBoolLocked("GearMitigation", "ArmourTemperCompression", true);
        t.weaponTemperCompression = ReadBoolLocked("GearMitigation", "WeaponTemperCompression", true);
        t.armourLegendaryBonusShare = ReadClampedLocked("GearMitigation", "ArmourLegendaryBonusShare", 0.24f, 0.00f, 1.00f);
        t.weaponLegendaryBonusShare = ReadClampedLocked("GearMitigation", "WeaponLegendaryBonusShare", 0.12f, 0.00f, 1.00f);
        t.armourOverTemperAsymptote = ReadClampedLocked("GearMitigation", "ArmourOverTemperAsymptote", 0.36f, 0.00f, 1.50f);
        t.weaponOverTemperAsymptote = ReadClampedLocked("GearMitigation", "WeaponOverTemperAsymptote", 0.20f, 0.00f, 1.50f);
        t.showBottomBarMitigationPct = ReadBoolLocked("GearMitigation", "ShowBottomBarMitigationPct", true);
        t.syncDisplayedDamageToDifficulty = ReadBoolLocked("GearMitigation", "SyncDisplayedDamageToDifficulty", true);

        t.magicDefenseEnabled = ReadBoolLocked("MagicDefense", "Enabled", true);
        t.hyperbolicSpellAbsorption = ReadBoolLocked("MagicDefense", "HyperbolicSpellAbsorption", true);
        t.absorbSoftKneePct = ReadClampedLocked("MagicDefense", "AbsorbSoftKneePct", 40.0f, 5.0f, 80.0f);
        t.absorbMaxPct = ReadClampedLocked("MagicDefense", "AbsorbMaxPct", 75.0f, t.absorbSoftKneePct, 95.0f);
        t.siphonEfficiency = ReadClampedLocked("MagicDefense", "SiphonEfficiency", 0.60f, 0.0f, 2.0f);
        t.reservoirBaseCap = ReadClampedLocked("MagicDefense", "ReservoirBaseCap", 100.0f, 10.0f, 1000.0f);
        t.reservoirDecayPerSec = ReadClampedLocked("MagicDefense", "ReservoirDecayPerSec", 2.0f, 0.0f, 50.0f);
        t.reservoirDecayGraceSec = ReadClampedLocked("MagicDefense", "ReservoirDecayGraceSec", 15.0f, 0.0f, 120.0f);
        t.spellDischargeMaxShare = ReadClampedLocked("MagicDefense", "SpellDischargeMaxShare", 0.50f, 0.0f, 1.0f);
        t.weaponDischargeAmount = ReadClampedLocked("MagicDefense", "WeaponDischargeAmount", 15.0f, 0.0f, 200.0f);
        t.shoutDischargeMax = ReadClampedLocked("MagicDefense", "ShoutDischargeMax", 50.0f, 0.0f, 200.0f);
        t.shoutCooldownTrimMax = ReadClampedLocked("MagicDefense", "ShoutCooldownTrimMax", 0.25f, 0.0f, 0.75f);
        t.timedWardParry = ReadBoolLocked("MagicDefense", "TimedWardParry", true);
        t.wardParryWindowSec = ReadClampedLocked("MagicDefense", "WardParryWindowSec", 0.35f, 0.05f, 1.5f);
        t.wardParryDrainMult = ReadClampedLocked("MagicDefense", "WardParryDrainMult", 0.50f, 0.0f, 1.0f);
        t.wardParryReservoirBurst = ReadClampedLocked("MagicDefense", "WardParryReservoirBurst", 20.0f, 0.0f, 100.0f);
        t.wardParryMagickaBurst = ReadClampedLocked("MagicDefense", "WardParryMagickaBurst", 15.0f, 0.0f, 100.0f);
        t.elementalSoftCap = ReadBoolLocked("MagicDefense", "ElementalSoftCap", true);
        t.elementalSoftKnee = ReadClampedLocked("MagicDefense", "ElementalSoftKnee", 0.65f, 0.10f, 0.90f);
        t.elementalHardCap = ReadClampedLocked("MagicDefense", "ElementalHardCap", 0.85f, t.elementalSoftKnee, 0.95f);

        t.toxicityEnabled = ReadBoolLocked("Toxicity", "Enabled", true);
        t.autoScaleFromAlchemyPerks = ReadBoolLocked("Toxicity", "AutoScaleFromAlchemyPerks", true);
        t.baseMaxToxicity = ReadClampedLocked("Toxicity", "BaseMaxToxicity", 100.0f, 20.0f, 500.0f);
        t.perkMaxToxicityBonus = ReadClampedLocked("Toxicity", "PerkMaxToxicityBonus", 30.0f, 0.0f, 200.0f);
        t.baseSafeThresholdPct = ReadClampedLocked("Toxicity", "BaseSafeThresholdPct", 50.0f, 10.0f, 90.0f);
        t.perkSafeThresholdBonusPct = ReadClampedLocked("Toxicity", "PerkSafeThresholdBonusPct", 25.0f, 0.0f, 50.0f);
        t.safeThresholdHardCapPct = ReadClampedLocked("Toxicity", "SafeThresholdHardCapPct", 85.0f, 25.0f, 100.0f);
        t.combatPotionToxicity = ReadClampedLocked("Toxicity", "CombatPotionToxicity", 28.0f, 0.0f, 100.0f);
        t.decoctionReservedToxicity = ReadClampedLocked("Toxicity", "DecoctionReservedToxicity", 45.0f, 0.0f, 100.0f);
        t.baseDecayPerSec = ReadClampedLocked("Toxicity", "BaseDecayPerSec", 0.55f, 0.05f, 10.0f);
        t.outOfCombatDecayMult = ReadClampedLocked("Toxicity", "OutOfCombatDecayMult", 1.15f, 0.50f, 5.0f);
        t.skillMaxDecayBonusMult = ReadClampedLocked("Toxicity", "SkillMaxDecayBonusMult", 0.35f, 0.0f, 2.0f);
        t.overdoseDrainPctPerSec = ReadClampedLocked("Toxicity", "OverdoseDrainPctPerSec", 0.005f, 0.0f, 0.10f);
        t.overdoseCanKill = ReadBoolLocked("Toxicity", "OverdoseCanKill", false);
        t.blockDrinkAtMaxToxicity = ReadBoolLocked("Toxicity", "BlockDrinkAtMaxToxicity", false);
        t.toxicityHudBar = ReadWithLegacyLocked("Toxicity", "ToxicityHudBar", "ToxicityTrueHudBar", 1.0f) != 0.0f;
        t.toxicityHudStyle = ReadIntLocked("Toxicity", "ToxicityHudStyle", 0, 0, 2);
        t.toxicityHudBackdrop = ReadIntLocked("Toxicity", "ToxicityHudBackdrop", 1, 0, 2);
        t.toxicityHudEmblem = ReadBoolLocked("Toxicity", "ToxicityHudEmblem", true);
        t.toxicityHudLabel = ReadBoolLocked("Toxicity", "ToxicityHudLabel", true);
        t.toxicityHudAlwaysShow = ReadBoolLocked("Toxicity", "ToxicityHudAlwaysShow", false);

        t.groupCombatEnabled = ReadBoolLocked("GroupCombat", "Enabled", true);
        t.meleePoolCapacity = ReadIntLocked("GroupCombat", "MeleePoolCapacity", 100, 30, 500);
        t.mountedMeleePoolCapacity = ReadIntLocked("GroupCombat", "MountedMeleePoolCapacity", 500, 100, 1000);
        t.frontMeleeTicketCost = ReadIntLocked("GroupCombat", "FrontMeleeTicketCost", 60, 10, 200);
        t.backMeleeTicketCost = ReadIntLocked("GroupCombat", "BackMeleeTicketCost", 40, 10, 200);
        t.packSwarmTicketCost = ReadIntLocked("GroupCombat", "PackSwarmTicketCost", 30, 10, 200);
        t.heavyBruteTicketCost = ReadIntLocked("GroupCombat", "HeavyBruteTicketCost", 100, 10, 300);
        t.offScreenMeleeGate = ReadBoolLocked("GroupCombat", "OffScreenMeleeGate", true);
        t.cleaveRetaliationSec = ReadClampedLocked("GroupCombat", "CleaveRetaliationSec", 5.0f, 0.0f, 15.0f);
        t.playerSeizureSec = ReadClampedLocked("GroupCombat", "PlayerSeizureSec", 1.25f, 0.0f, 5.0f);
        t.rangedAimPoolCapacity = ReadIntLocked("GroupCombat", "RangedAimPoolCapacity", 100, 20, 300);
        t.rangedAimTicketCost = ReadIntLocked("GroupCombat", "RangedAimTicketCost", 40, 10, 150);
        t.rangedFirePoolCapacity = ReadIntLocked("GroupCombat", "RangedFirePoolCapacity", 100, 20, 300);
        t.rangedFireTicketCost = ReadIntLocked("GroupCombat", "RangedFireTicketCost", 90, 10, 200);
        t.rangedVolleyRotateSec = ReadClampedLocked("GroupCombat", "RangedVolleyRotateSec", 5.0f, 0.5f, 15.0f);
        t.normalizeCombatStyles = ReadBoolLocked("GroupCombat", "NormalizeCombatStyles", true);
        t.stealthAlarmDelayEnabled =
            ReadWithLegacyLocked("GroupCombat", "StealthAlarmDelayEnabled", "GagOrderEnabled", 1.0f) != 0.0f;
        t.stealthAlarmDelaySec = std::clamp(
            ReadWithLegacyLocked("GroupCombat", "StealthAlarmDelaySec", "GagOrderDelaySec", 1.75f), 0.25f, 5.0f);
    }

    void PublishSnapshotLocked() noexcept
    {
        Settings::RuntimeTuning t{};
        PopulateDifficultyAndCritLocked(t);
        PopulateStaminaLocked(t);
        PopulateGearAndFutureLocked(t);

        t.activePreset = Difficulty::DetectActivePreset(t);

        std::array<std::uint64_t, TUNING_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(t), sizeof(t));

        const std::uint32_t seq = g_tuningSeq.load(std::memory_order_relaxed);
        g_tuningSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0; i < TUNING_WORDS; ++i) {
            g_tuningWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_tuningSeq.store(seq + 2u, std::memory_order_release);
        g_enabled.store(t.enabled, std::memory_order_release);
        const bool stamOn = t.enabled && t.staminaEnabled;
        g_spellStaminaCostActive.store(stamOn && t.spellStaminaCost && t.spellStaminaCostMult > 0.0f, std::memory_order_release);
        g_staminaSpellScalingActive.store(stamOn && t.staminaSpellScaling && t.staminaSpellMaxBonus > 0.0f, std::memory_order_release);
    }

    void QueueIniWriteLocked(std::string_view a_section, std::string_view a_key, float a_value)
    {
        const std::string targetKey = MakeKey(a_section, a_key);
        for (auto& [sec, key, val] : g_pendingIniWrites) {
            if (MakeKey(sec, key) == targetKey) {
                val = a_value;
                return;
            }
        }
        g_pendingIniWrites.emplace_back(std::string(a_section), std::string(a_key), a_value);
    }

    // Immediate INI writes evict matching queued entries so a later pause-menu flush never replays stale values.
    void ErasePendingIniWriteLocked(std::string_view a_section, std::string_view a_key)
    {
        if (g_pendingIniWrites.empty()) {
            return;
        }
        const std::string targetKey = MakeKey(a_section, a_key);
        std::erase_if(g_pendingIniWrites, [&targetKey](const auto& a_entry) {
            return MakeKey(std::get<0>(a_entry), std::get<1>(a_entry)) == targetKey;
        });
    }
}

namespace Settings
{
    void Load()
    {
        const std::scoped_lock lock(g_lock);
        g_values.clear();
        g_pendingIniWrites.clear();

        if (!Detail::ParseIniFileLocked(g_values)) {
            logger::info("Settings: {} not found, using built-in Standard defaults.", Detail::INI_PATH);
        } else {
            logger::info("Settings: loaded {} keys from {}.", g_values.size(), Detail::INI_PATH);
        }

        PublishSnapshotLocked();
    }

    void OnDataLoaded()
    {
        if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
            if (auto* setting = gmsts->GetSetting("fDamagedStaminaRegenDelay")) {
                const float val = setting->GetFloat();
                if (std::isfinite(val) && val > 0.0f) {
                    g_damagedStaminaRegenDelay.store(val, std::memory_order_release);
                }
            }
        }
    }

    bool IsActive() noexcept { return g_enabled.load(std::memory_order_acquire); }
    bool IsSpellStaminaCostActive() noexcept { return g_spellStaminaCostActive.load(std::memory_order_acquire); }
    bool IsStaminaSpellScalingActive() noexcept { return g_staminaSpellScalingActive.load(std::memory_order_acquire); }

    RuntimeTuning Snapshot() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_tuningSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, TUNING_WORDS> raw{};
            for (std::size_t i = 0; i < TUNING_WORDS; ++i) {
                raw[i] = g_tuningWords[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_tuningSeq.load(std::memory_order_relaxed) == seq1) {
                RuntimeTuning copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }

    float DamagedStaminaRegenDelayGmst() noexcept { return g_damagedStaminaRegenDelay.load(std::memory_order_acquire); }

    float GetSetting(std::string_view a_section, std::string_view a_key, float a_fallback)
    {
        const std::scoped_lock lock(g_lock);
        return ReadLocked(a_section, a_key, a_fallback);
    }

    void SaveSetting(std::string_view a_section, std::string_view a_key, float a_value)
    {
        const std::scoped_lock lock(g_lock);
        const float clean = std::isfinite(a_value) ? (a_value + 0.0f) : 0.0f;
        g_values[MakeKey(a_section, a_key)] = clean;
        ErasePendingIniWriteLocked(a_section, a_key);
        PublishSnapshotLocked();
        Detail::WriteKeyLocked(a_section, a_key, std::format("{} = {}", a_key, FormatIniValue(clean)));
    }

    void SaveSettingInMemoryLocked(std::string_view a_section, std::string_view a_key, float a_value)
    {
        const float clean = std::isfinite(a_value) ? (a_value + 0.0f) : 0.0f;
        g_values[MakeKey(a_section, a_key)] = clean;
        QueueIniWriteLocked(a_section, a_key, clean);
        PublishSnapshotLocked();
    }

    void FlushPendingIniLocked()
    {
        if (g_pendingIniWrites.empty()) {
            return;
        }
        std::vector<std::tuple<std::string_view, std::string_view, float>> batch;
        batch.reserve(g_pendingIniWrites.size());
        for (const auto& [sec, key, val] : g_pendingIniWrites) {
            batch.emplace_back(sec, key, val);
        }
        Detail::WriteBatchLocked(batch);
        g_pendingIniWrites.clear();
    }

    bool ApplyDifficultyPreset(std::uint8_t a_presetId, bool a_flushToDisk)
    {
        const auto* preset = Difficulty::FindPreset(a_presetId);
        if (!preset) {
            return false;
        }

        const std::scoped_lock lock(g_lock);
        const std::vector<std::tuple<std::string_view, std::string_view, float>> entries = {
            { "Difficulty", "ActivePreset", static_cast<float>(preset->id) },
            { "Difficulty", "DamageDealt", preset->damageDealt },
            { "Difficulty", "DamageTaken", preset->damageTaken },
            { "Difficulty", "CompanionDamage", preset->companionDamage },
            { "Difficulty", "RangedLethality", preset->rangedLethality },
            { "Difficulty", "WeaponDamage", preset->weaponDamage },
            { "Difficulty", "AmmoDamage", preset->ammoDamage },
            { "GearMitigation", "MatchupIntensity", preset->matchupIntensity },
            { "GearMitigation", "ExposedSlotPenalty", preset->exposedSlotPenalty ? 1.0f : 0.0f },
            { "GearMitigation", "ExposedSlotMaxPenalty", preset->exposedSlotMaxPenalty },
        };

        for (const auto& [sec, key, val] : entries) {
            g_values[MakeKey(sec, key)] = val;
            if (!a_flushToDisk) {
                QueueIniWriteLocked(sec, key, val);
            } else {
                ErasePendingIniWriteLocked(sec, key);
            }
        }
        PublishSnapshotLocked();
        if (a_flushToDisk) {
            Detail::WriteBatchLocked(entries);
        }
        logger::info("Settings: applied Difficulty preset {} ({}, flush={}).",
            preset->id, preset->name, a_flushToDisk ? 1 : 0);
        return true;
    }

    void SyncDetectedPresetToIni(bool a_flushToDisk)
    {
        const std::scoped_lock lock(g_lock);
        const auto snap = Snapshot();
        const float detected = static_cast<float>(snap.activePreset);
        const auto key = MakeKey("Difficulty", "ActivePreset");
        if (const auto it = g_values.find(key); it != g_values.end() && std::fabs(it->second - detected) < 0.01f) {
            return;
        }
        g_values[key] = detected;
        if (a_flushToDisk) {
            ErasePendingIniWriteLocked("Difficulty", "ActivePreset");
            Detail::WriteKeyLocked("Difficulty", "ActivePreset", std::format("ActivePreset = {}", FormatIniValue(detected)));
        } else {
            QueueIniWriteLocked("Difficulty", "ActivePreset", detected);
        }
    }

    void ResetToDefaults()
    {
        const std::scoped_lock lock(g_lock);
        g_pendingIniWrites.clear();
        const std::size_t count = Detail::ApplyDefaultsLocked(g_values);
        PublishSnapshotLocked();
        logger::info("Settings: restored {} keys to Standard defaults in {}.", count, Detail::INI_PATH);
    }

    void ResetDifficultyToStandard() { (void)ApplyDifficultyPreset(kCalibreGLPreset_Standard, true); }

    void ApplyAllOnMainThread()
    {
        const auto tuning = Snapshot();
        Mitigation::SyncArmourGmstsOnMainThread(tuning);
        Difficulty::ApplyGmstsOnMainThread(tuning);
        CombatStyles::ApplyOnMainThread(tuning);
        GearRepricer::ReapplyAllOnMainThread();
        GearRepricer::InvalidateLoadedActorArmourCachesOnMainThread();
        Bridges::SyncTrueHudBarOnMainThread();
        CoreForms::SyncToxicityOverdoseSpellOnMainThread(
            RE::PlayerCharacter::GetSingleton(),
            tuning.enabled && tuning.toxicityEnabled && Toxicity::IsOverdosed());
        Poise::RefreshPlayerPreviewOnMainThread();
        Mitigation::RefreshPlayerPreviewOnMainThread();
        Crit::RefreshPlayerPreviewOnMainThread();
        SpellAbsorption::RefreshPlayerPreviewOnMainThread();
        Toxicity::RefreshPlayerPreviewOnMainThread();
        ToxicityHud::SyncOnMainThread();
        CombatStyles::RefreshPlayerPreviewOnMainThread();
    }

    void QueueMainThreadApply()
    {
        if (g_applyQueued.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        const auto gen = LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([gen]() {
                g_applyQueued.store(false, std::memory_order_release);
                if (LoadGeneration() != gen) {
                    return;
                }
                ApplyAllOnMainThread();
            });
        } else {
            g_applyQueued.store(false, std::memory_order_release);
        }
    }

    std::uint64_t LoadGeneration() noexcept { return g_loadGeneration.load(std::memory_order_acquire); }
    void BumpLoadGeneration() noexcept { g_loadGeneration.fetch_add(1u, std::memory_order_acq_rel); }
    bool IsInGameSession() noexcept { return g_inGameSession.load(std::memory_order_acquire); }
    void SetInGameSession(bool a_inSession) noexcept { g_inGameSession.store(a_inSession, std::memory_order_release); }
    std::unique_lock<std::recursive_mutex> Lock() { return std::unique_lock<std::recursive_mutex>(g_lock); }
}
