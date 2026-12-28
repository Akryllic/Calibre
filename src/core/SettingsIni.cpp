#include "PCH.h"
#include "SettingsInternal.h"

#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include "IniText.h"
#include "logger.h"

namespace
{
    using IniText::StripComment;
    using IniText::ToLower;
    using IniText::Trim;

    struct DefaultEntry
    {
        const char* section;
        const char* key;
        float value;
    };

    // Canonical Option A defaults matching Data/SKSE/Plugins/Calibre.ini (Standard standalone preset).
    constexpr DefaultEntry kDefaults[] = {
        { "General", "Enabled", 1.0f },

        { "Difficulty", "Enabled", 1.0f },
        { "Difficulty", "PatchPauseMenuDifficulty", 1.0f },
        { "Difficulty", "ActivePreset", 1.0f },
        { "Difficulty", "DefaultPreset", 1.0f },
        { "Difficulty", "DamageDealt", 1.00f },
        { "Difficulty", "DamageTaken", 1.00f },
        { "Difficulty", "WeaponDamage", 1.00f },
        { "Difficulty", "AmmoDamage", 1.00f },
        { "Difficulty", "CompanionDamage", 1.00f },
        { "Difficulty", "RangedLethality", 1.00f },
        { "Difficulty", "IsolateNpcVsNpcFromPlayerDealt", 1.0f },
        { "Difficulty", "PlayerKillmoveProtection", 1.0f },
        { "Difficulty", "AttacksOfOpportunity", 1.0f },
        { "Difficulty", "AoOMeleeOpenMult", 1.15f },
        { "Difficulty", "AoORangedCastOpenMult", 1.20f },
        { "Difficulty", "MovementCommitments", 1.0f },
        { "Difficulty", "MeleeAttackSpeedMult", 0.75f },
        { "Difficulty", "PowerAttackSpeedMult", 0.55f },
        { "Difficulty", "BowDrawSpeedMult", 0.65f },
        { "Difficulty", "SpellCastSpeedMult", 0.80f },

        { "Criticals", "Enabled", 1.0f },
        { "Criticals", "CritDamage", 0.50f },
        { "Criticals", "NpcCrits", 1.0f },
        { "Criticals", "NpcCritDamage", 0.50f },
        { "Criticals", "ChanceLimit", 2.0f },
        { "Criticals", "ChanceSoftKnee", 35.0f },
        { "Criticals", "ChanceCeiling", 65.0f },
        { "Criticals", "CritResist", 1.0f },
        { "Criticals", "CritResistFloor", 0.10f },
        { "Criticals", "MagicCrits", 0.0f },
        { "Criticals", "MagicCritChance", 5.0f },
        { "Criticals", "MagicCritShare", 0.50f },
        { "Criticals", "LocationalCrits", 1.0f },
        { "Criticals", "HeadChance", 2.0f },
        { "Criticals", "HeadDamage", 1.5f },
        { "Criticals", "TorsoChance", 1.0f },
        { "Criticals", "TorsoDamage", 1.0f },
        { "Criticals", "LimbChance", 0.5f },
        { "Criticals", "LimbDamage", 0.75f },
        { "Criticals", "NotifyOnCrit", 1.0f },
        { "Criticals", "DaggerChance", 15.0f },
        { "Criticals", "SwordChance", 10.0f },
        { "Criticals", "UnarmedChance", 10.0f },
        { "Criticals", "WarAxeChance", 8.0f },
        { "Criticals", "MaceChance", 6.0f },
        { "Criticals", "GreatswordChance", 8.0f },
        { "Criticals", "BattleaxeChance", 7.0f },
        { "Criticals", "WarhammerChance", 5.0f },
        { "Criticals", "BowChance", 12.0f },
        { "Criticals", "CrossbowChance", 10.0f },

        { "Stamina", "Enabled", 1.0f },
        { "Stamina", "NormalSwingStamina", 1.0f },
        { "Stamina", "UnarmedSwingCost", 4.0f },
        { "Stamina", "OneHandSwingMin", 3.5f },
        { "Stamina", "OneHandSwingMax", 10.0f },
        { "Stamina", "TwoHandSwingMin", 7.5f },
        { "Stamina", "TwoHandSwingMax", 13.5f },
        { "Stamina", "ShortBreathPowerAttacks", 1.0f },
        { "Stamina", "ShortBreathMinStamina", 10.0f },
        { "Stamina", "ShortBreathMinRatio", 0.25f },
        { "Stamina", "ShortBreathExtraDelaySec", 0.75f },
        { "Stamina", "JumpStamina", 1.0f },
        { "Stamina", "JumpStaminaCost", 6.0f },
        { "Stamina", "MountedJumpPlayerCost", 10.0f },
        { "Stamina", "BlockJumpAtZeroStamina", 0.0f },
        { "Stamina", "RangedStamina", 1.0f },
        { "Stamina", "BowFireCost", 4.0f },
        { "Stamina", "BowHoldGraceSec", 2.0f },
        { "Stamina", "BowOverHoldDrainPerSec", 6.0f },
        { "Stamina", "CrossbowFireCost", 8.0f },
        { "Stamina", "ActionRegenPause", 1.0f },
        { "Stamina", "NeutralCombatRegenMult", 2.25f },
        { "Stamina", "PauseMagickaRegenOnStagger", 1.0f },
        { "Stamina", "ArmorConditioning", 1.0f },
        { "Stamina", "ArmorConditioningFloor", 0.80f },
        { "Stamina", "ShieldBlockRedirection", 1.0f },
        { "Stamina", "HeavyShieldStabilityMult", 0.85f },
        { "Stamina", "LightShieldStabilityMult", 0.95f },
        { "Stamina", "WeaponParrySplit", 1.0f },
        { "Stamina", "TwoHandChipRedirectShare", 0.50f },
        { "Stamina", "OneHandChipRedirectShare", 0.25f },
        { "Stamina", "TorchChipRedirectShare", 0.15f },
        { "Stamina", "ComposedBlockMitigation", 1.0f },
        { "Stamina", "ComposedShieldRecoil", 1.0f },
        { "Stamina", "PostureWeaponMultipliers", 1.0f },
        { "Stamina", "FrostBlockStaminaMult", 1.00f },
        { "Stamina", "ComposureMode", 2.0f },
        { "Stamina", "ExhaustedThresholdPct", 20.0f },
        { "Stamina", "ExhaustedDamageMult", 0.80f },
        { "Stamina", "ExhaustedSpellStrain", 1.0f },
        { "Stamina", "ExhaustedSpellCostMult", 1.15f },
        { "Stamina", "SpellStaminaCost", 0.0f },
        { "Stamina", "SpellStaminaCostMult", 0.25f },
        { "Stamina", "StaminaSpellScaling", 0.0f },
        { "Stamina", "StaminaSpellMaxBonus", 0.15f },
        { "Stamina", "CalibrePunishWindows", 1.0f },
        { "Stamina", "BreakPunishWindowSec", 2.5f },
        { "Stamina", "BreakBonusCritChancePct", 25.0f },
        { "Stamina", "WindUpBonusCritChancePct", 15.0f },
        { "Stamina", "PoiseEnabled", 1.0f },
        { "Stamina", "PlayerPoiseMult", 1.00f },
        { "Stamina", "NpcPoiseMult", 1.00f },
        { "Stamina", "PoiseRegenDelaySec", 2.25f },
        { "Stamina", "PoiseHyperArmorMult", 0.50f },
        { "Stamina", "PoiseBreakImmunitySec", 2.50f },
        { "Stamina", "WardPostureDefense", 1.0f },
        { "Stamina", "WardStaggerReductionMin", 0.35f },
        { "Stamina", "WardStaggerReductionMax", 0.60f },
        { "Stamina", "StaggerBreakCrowdShove", 0.0f },
        { "Stamina", "TrueHudPoiseBar", 1.0f },
        { "Stamina", "TrueHudFlashOnBreak", 1.0f },

        { "AimSway", "AimSway", 1.0f },
        { "AimSway", "AimSwayMaxDegrees", 1.75f },
        { "AimSway", "AimSwayMinSkillMult", 0.15f },
        { "AimSway", "AimSwayBaseFreqHz", 0.55f },
        { "AimSway", "AimSwayExhaustedMult", 2.25f },
        { "AimSway", "AimSwayExhaustedFreqMult", 1.80f },
        { "AimSway", "AimSwayDrawUnsettledMult", 1.25f },
        { "AimSway", "AimSwayCrossbowMult", 0.40f },
        { "AimSway", "AimSwaySneakMult", 0.70f },
        { "AimSway", "AimSwayZoomMult", 0.60f },

        { "GearMitigation", "Enabled", 1.0f },
        { "GearMitigation", "HyperbolicMitigation", 1.0f },
        { "GearMitigation", "ArmourHalfMitigationK", 240.0f },
        { "GearMitigation", "PreCapPenetration", 1.0f },
        { "GearMitigation", "HeavyArmourCeiling", 0.75f },
        { "GearMitigation", "LightArmourCeiling", 0.60f },
        { "GearMitigation", "ClothFleshCeiling", 0.38f },
        { "GearMitigation", "CreatureCarapaceCeiling", 0.65f },
        { "GearMitigation", "NegativeArmourFloor", -0.50f },
        { "GearMitigation", "HeavyShieldCeilingBonus", 0.05f },
        { "GearMitigation", "LightShieldCeilingBonus", 0.03f },
        { "GearMitigation", "SlotWeightCuirass", 0.45f },
        { "GearMitigation", "SlotWeightHelmet", 0.20f },
        { "GearMitigation", "SlotWeightGauntlets", 0.175f },
        { "GearMitigation", "SlotWeightBoots", 0.175f },
        { "GearMitigation", "PhysicalMatchups", 1.0f },
        { "GearMitigation", "MatchupIntensity", 1.00f },
        { "GearMitigation", "SlashVsHeavyPlateMult", 0.85f },
        { "GearMitigation", "BowPierceVsHeavyPlateMult", 0.85f },
        { "GearMitigation", "HybridVsHeavyPlateMult", 1.00f },
        { "GearMitigation", "BluntVsHeavyPlateMult", 1.15f },
        { "GearMitigation", "UnarmedVsHeavyPlateMult", 0.75f },
        { "GearMitigation", "CrossbowBoltVsHeavyPlateMult", 1.10f },
        { "GearMitigation", "AutomatonHeavyPlate", 1.0f },
        { "GearMitigation", "ExposedSlotPenalty", 0.0f },
        { "GearMitigation", "ExposedSlotMaxPenalty", 0.20f },
        { "GearMitigation", "FleshCoversExposedSlots", 1.0f },
        { "GearMitigation", "FleshSpellArmourThreshold", 40.0f },
        { "GearMitigation", "ArmourRepricing", 1.0f },
        { "GearMitigation", "WeaponRepricing", 1.0f },
        { "GearMitigation", "AmmoRepricing", 1.0f },
        { "GearMitigation", "RepriceWeights", 1.0f },
        { "GearMitigation", "RepriceGoldValues", 1.0f },
        { "GearMitigation", "LightArmourLadderScale", 1.00f },
        { "GearMitigation", "HeavyArmourLadderScale", 1.00f },
        { "GearMitigation", "ArmouredClothingScale", 1.00f },
        { "GearMitigation", "WeaponLadderScale", 1.00f },
        { "GearMitigation", "AmmoLadderScale", 1.00f },
        { "GearMitigation", "PreserveUniqueArtifactRatios", 1.0f },
        { "GearMitigation", "UniqueRatioMin", 0.65f },
        { "GearMitigation", "UniqueRatioMax", 1.45f },
        { "GearMitigation", "UniqueRatioSnapTolerance", 0.05f },
        { "GearMitigation", "ArmourTemperCompression", 1.0f },
        { "GearMitigation", "WeaponTemperCompression", 1.0f },
        { "GearMitigation", "ArmourLegendaryBonusShare", 0.24f },
        { "GearMitigation", "WeaponLegendaryBonusShare", 0.12f },
        { "GearMitigation", "ArmourOverTemperAsymptote", 0.36f },
        { "GearMitigation", "WeaponOverTemperAsymptote", 0.20f },
        { "GearMitigation", "ShowBottomBarMitigationPct", 1.0f },
        { "GearMitigation", "SyncDisplayedDamageToDifficulty", 1.0f },

        { "MagicDefense", "Enabled", 1.0f },
        { "MagicDefense", "HyperbolicSpellAbsorption", 1.0f },
        { "MagicDefense", "AbsorbSoftKneePct", 40.0f },
        { "MagicDefense", "AbsorbMaxPct", 75.0f },
        { "MagicDefense", "SiphonEfficiency", 0.60f },
        { "MagicDefense", "ReservoirBaseCap", 100.0f },
        { "MagicDefense", "ReservoirDecayPerSec", 2.0f },
        { "MagicDefense", "ReservoirDecayGraceSec", 15.0f },
        { "MagicDefense", "SpellDischargeMaxShare", 0.50f },
        { "MagicDefense", "WeaponDischargeAmount", 15.0f },
        { "MagicDefense", "ShoutDischargeMax", 50.0f },
        { "MagicDefense", "ShoutCooldownTrimMax", 0.25f },
        { "MagicDefense", "TimedWardParry", 1.0f },
        { "MagicDefense", "WardParryWindowSec", 0.35f },
        { "MagicDefense", "WardParryDrainMult", 0.50f },
        { "MagicDefense", "WardParryReservoirBurst", 20.0f },
        { "MagicDefense", "WardParryMagickaBurst", 15.0f },
        { "MagicDefense", "ElementalSoftCap", 1.0f },
        { "MagicDefense", "ElementalSoftKnee", 0.65f },
        { "MagicDefense", "ElementalHardCap", 0.85f },

        { "Toxicity", "Enabled", 1.0f },
        { "Toxicity", "AutoScaleFromAlchemyPerks", 1.0f },
        { "Toxicity", "BaseMaxToxicity", 100.0f },
        { "Toxicity", "PerkMaxToxicityBonus", 30.0f },
        { "Toxicity", "BaseSafeThresholdPct", 50.0f },
        { "Toxicity", "PerkSafeThresholdBonusPct", 25.0f },
        { "Toxicity", "SafeThresholdHardCapPct", 85.0f },
        { "Toxicity", "CombatPotionToxicity", 28.0f },
        { "Toxicity", "DecoctionReservedToxicity", 45.0f },
        { "Toxicity", "BaseDecayPerSec", 0.55f },
        { "Toxicity", "OutOfCombatDecayMult", 1.15f },
        { "Toxicity", "SkillMaxDecayBonusMult", 0.35f },
        { "Toxicity", "OverdoseDrainPctPerSec", 0.005f },
        { "Toxicity", "OverdoseCanKill", 0.0f },
        { "Toxicity", "BlockDrinkAtMaxToxicity", 0.0f },
        { "Toxicity", "ToxicityHudBar", 1.0f },
        { "Toxicity", "ToxicityHudStyle", 0.0f },
        { "Toxicity", "ToxicityHudBackdrop", 1.0f },
        { "Toxicity", "ToxicityHudEmblem", 1.0f },
        { "Toxicity", "ToxicityHudLabel", 1.0f },
        { "Toxicity", "ToxicityHudAlwaysShow", 0.0f },

        { "GroupCombat", "Enabled", 1.0f },
        { "GroupCombat", "MeleePoolCapacity", 100.0f },
        { "GroupCombat", "MountedMeleePoolCapacity", 500.0f },
        { "GroupCombat", "FrontMeleeTicketCost", 60.0f },
        { "GroupCombat", "BackMeleeTicketCost", 40.0f },
        { "GroupCombat", "PackSwarmTicketCost", 30.0f },
        { "GroupCombat", "HeavyBruteTicketCost", 100.0f },
        { "GroupCombat", "OffScreenMeleeGate", 1.0f },
        { "GroupCombat", "CleaveRetaliationSec", 5.0f },
        { "GroupCombat", "PlayerSeizureSec", 1.25f },
        { "GroupCombat", "RangedAimPoolCapacity", 100.0f },
        { "GroupCombat", "RangedAimTicketCost", 40.0f },
        { "GroupCombat", "RangedFirePoolCapacity", 100.0f },
        { "GroupCombat", "RangedFireTicketCost", 90.0f },
        { "GroupCombat", "RangedVolleyRotateSec", 5.0f },
        { "GroupCombat", "NormalizeCombatStyles", 1.0f },
        { "GroupCombat", "StealthAlarmDelayEnabled", 1.0f },
        { "GroupCombat", "StealthAlarmDelaySec", 1.75f },
    };

    // Updates an existing key in place while preserving Option A enum legend lines, or appends inside the target section.
    void ApplyKeyToLines(
        std::vector<std::string>& a_lines,
        std::string_view a_section,
        std::string_view a_key,
        const std::string& a_formatted)
    {
        const auto wantedSection = ToLower(std::string(a_section));
        const auto wantedKey = ToLower(std::string(a_key));

        std::string section;
        bool written = false;
        std::size_t sectionEnd = 0;
        bool sawSection = false;

        for (std::size_t i = 0; i < a_lines.size() && !written; ++i) {
            const auto bare = Trim(StripComment(a_lines[i]));
            if (!bare.empty() && bare.front() == '[' && bare.back() == ']') {
                section = ToLower(Trim(bare.substr(1, bare.size() - 2)));
                if (section == wantedSection) {
                    sawSection = true;
                    sectionEnd = i + 1;
                }
                continue;
            }
            if (section != wantedSection) {
                continue;
            }
            if (!bare.empty()) {
                sectionEnd = i + 1;
            }

            const auto eq = bare.find('=');
            if (eq != std::string::npos && ToLower(Trim(bare.substr(0, eq))) == wantedKey) {
                a_lines[i] = a_formatted;
                written = true;
            }
        }

        if (!written) {
            if (sawSection) {
                a_lines.insert(a_lines.begin() + static_cast<std::ptrdiff_t>(sectionEnd), a_formatted);
            } else {
                if (!a_lines.empty() && !a_lines.back().empty()) {
                    a_lines.emplace_back();
                }
                a_lines.push_back(std::format("[{}]", a_section));
                a_lines.push_back(a_formatted);
            }
        }
    }

    [[nodiscard]] std::vector<std::string> ReadIniLinesLocked()
    {
        std::vector<std::string> lines;
        std::ifstream in(Settings::Detail::INI_PATH);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            lines.push_back(std::move(line));
        }
        return lines;
    }

    [[nodiscard]] bool FlushIniLinesLocked(const std::vector<std::string>& a_lines)
    {
        std::ofstream out(Settings::Detail::INI_PATH, std::ios::trunc);
        if (!out.is_open()) {
            return false;
        }
        for (const auto& line : a_lines) {
            out << line << '\n';
        }
        return true;
    }
}

namespace Settings::Detail
{
    std::string MakeKey(std::string_view a_section, std::string_view a_key)
    {
        std::string out;
        out.reserve(a_section.size() + 1 + a_key.size());
        out.append(a_section);
        out.push_back('.');
        out.append(a_key);
        return ToLower(std::move(out));
    }

    std::string FormatIniValue(float a_value)
    {
        const float clean = std::isfinite(a_value) ? (a_value + 0.0f) : 0.0f;
        return std::format("{}", clean);
    }

    bool ParseIniFileLocked(std::unordered_map<std::string, float>& a_outMap)
    {
        std::ifstream in(INI_PATH);
        if (!in.is_open()) {
            return false;
        }

        std::string line;
        std::string section;
        while (std::getline(in, line)) {
            const auto bare = Trim(StripComment(line));
            if (bare.empty()) {
                continue;
            }
            if (bare.front() == '[' && bare.back() == ']') {
                section = ToLower(Trim(bare.substr(1, bare.size() - 2)));
                continue;
            }
            if (section.empty()) {
                continue;
            }

            const auto eq = bare.find('=');
            if (eq == std::string::npos) {
                continue;
            }

            const auto key = ToLower(Trim(bare.substr(0, eq)));
            const auto text = Trim(bare.substr(eq + 1));
            try {
                std::size_t pos = 0;
                const float parsed = std::stof(text, &pos);
                if (pos == text.size() && std::isfinite(parsed)) {
                    a_outMap[MakeKey(section, key)] = parsed + 0.0f;
                } else {
                    logger::warn("Settings: {} is not a finite number, ignoring [{}] {} in {}.", text, section, key, INI_PATH);
                }
            } catch (const std::exception&) {
                logger::warn("Settings: {} is not a number, ignoring [{}] {} in {}.", text, section, key, INI_PATH);
            }
        }
        return true;
    }

    void WriteKeyLocked(std::string_view a_section, std::string_view a_key, const std::string& a_formatted)
    {
        auto lines = ReadIniLinesLocked();
        ApplyKeyToLines(lines, a_section, a_key, a_formatted);
        if (!FlushIniLinesLocked(lines)) {
            logger::error("Settings: could not write [{}] {} to {}.", a_section, a_key, INI_PATH);
            return;
        }
        logger::info("Settings: saved [{}] {} to {}.", a_section, a_formatted, INI_PATH);
    }

    void WriteBatchLocked(const std::vector<std::tuple<std::string_view, std::string_view, float>>& a_entries)
    {
        auto lines = ReadIniLinesLocked();
        for (const auto& [section, key, val] : a_entries) {
            ApplyKeyToLines(lines, section, key, std::format("{} = {}", key, FormatIniValue(val)));
        }
        if (!FlushIniLinesLocked(lines)) {
            logger::error("Settings: failed to flush batch update to {}.", INI_PATH);
        }
    }

    std::size_t ApplyDefaultsLocked(std::unordered_map<std::string, float>& a_outMap)
    {
        a_outMap.clear();
        auto lines = ReadIniLinesLocked();
        for (const auto& entry : kDefaults) {
            a_outMap[MakeKey(entry.section, entry.key)] = entry.value;
            ApplyKeyToLines(lines, entry.section, entry.key, std::format("{} = {}", entry.key, FormatIniValue(entry.value)));
        }
        if (!FlushIniLinesLocked(lines)) {
            logger::error("Settings: failed to flush default settings to {}.", INI_PATH);
        }
        return std::size(kDefaults);
    }
}
