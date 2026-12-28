#include "PCH.h"
#include "FlickMenuInternal.h"

#include <array>
#include <cstdint>

#include <FUCK_API.h>

#include "CalibreAPI.h"
#include "Difficulty.h"
#include "Settings.h"

namespace
{
    constexpr std::array<const char*, 5> kPresetLabels = {
        "Custom",
        "Standard",
        "Hardened",
        "Death March",
        "Lethal",
    };

    // FLICK Draw runs on the render thread; all mutations sync through Settings::Lock and queue game-state updates on AddTask.
    class DifficultyPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Difficulty"; }
        const char* Group() const override { return "Calibre"; }

        void OnOpen() override
        {
            FlickMenu::Detail::g_settingsDirty.store(true, std::memory_order_release);
        }

        void OnClose() override
        {
            FlickMenu::Detail::FlushPendingSlider();
        }

        void Draw() override
        {
            using namespace FlickMenu::Detail;
            if (g_settingsDirty.exchange(false, std::memory_order_acquire)) {
                SyncFromSettings();
            }

            ToggleWidget(
                "Enable Calibre Master Switch",
                &g_ui.enabled,
                "General",
                "Enabled",
                "Master switch for all Calibre combat systems; restores raw weapon, armor, and game setting baselines when disabled.",
                true);

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Difficulty & Commitments",
                &g_ui.difficultyEnabled,
                "Difficulty",
                "Enabled",
                "Enables unified difficulty presets, pause-menu difficulty selection, companion isolation, killmove protection, attacks of opportunity, and movement commitments.",
                true);

            FUCK::BeginDisabled(!g_ui.difficultyEnabled);

            int presetIdx = static_cast<int>(Difficulty::DetectActivePreset(g_ui));
            if (FUCK::Combo(
                    "Difficulty Preset",
                    &presetIdx,
                    kPresetLabels.data(),
                    static_cast<int>(kPresetLabels.size()))) {
                if (presetIdx >= static_cast<int>(kCalibreGLPreset_Standard) &&
                    presetIdx <= static_cast<int>(kCalibreGLPreset_Lethal)) {
                    const auto guard = Settings::Lock();
                    FlushPendingSlider(false);
                    const auto id = static_cast<std::uint8_t>(presetIdx);
                    if (Settings::ApplyDifficultyPreset(id, true)) {
                        SyncFromSettings();
                        QueueVanillaDifficultySync(id);
                        Settings::QueueMainThreadApply();
                        Difficulty::QueuePresetBroadcast(id);
                    }
                }
            }
            FUCK::SetTooltip(
                "Pick Standard, Hardened, Death March, or Lethal; editing any lethality slider switches to Custom automatically.");

            FUCK::SeparatorText("Combat Lethality");
            SliderPctWidget(
                "Damage You Deal",
                &g_ui.damageDealt,
                "Difficulty",
                "DamageDealt",
                25,
                300,
                5,
                "Controls player outgoing physical and magical damage without distorting NPC-versus-NPC fights.",
                true,
                true);
            SliderPctWidget(
                "Damage You Take",
                &g_ui.damageTaken,
                "Difficulty",
                "DamageTaken",
                25,
                400,
                5,
                "Controls incoming physical, magical, poison, and bleed damage taken by the player.",
                true,
                true);
            SliderPctWidget(
                "Follower & Summon Damage",
                &g_ui.companionDamage,
                "Difficulty",
                "CompanionDamage",
                25,
                200,
                5,
                "Scales damage dealt by followers and player or teammate summons across melee, ranged, spells, shouts, poisons, and bleeds.",
                true,
                true);
            SliderPctWidget(
                "Ranged & Crossbow Lethality",
                &g_ui.rangedLethality,
                "Difficulty",
                "RangedLethality",
                50,
                250,
                5,
                "Scales incoming bow and crossbow damage for players and NPCs while updating ranged inventory cards.",
                true,
                true);
            SliderPctWidget(
                "Armour Matchup Intensity",
                &g_ui.matchupIntensity,
                "GearMitigation",
                "MatchupIntensity",
                0,
                200,
                5,
                "Scales how strongly Heavy Plate resists slashing or arrows and yields to blunt weapons and crossbow bolts.",
                true,
                true);
            float effectiveExposure = g_ui.exposedSlotPenalty ? g_ui.exposedSlotMaxPenalty : 0.0f;
            const float beforeExposure = effectiveExposure;
            SliderPctWidget(
                "Unarmoured Slot Exposure",
                &effectiveExposure,
                "GearMitigation",
                "ExposedSlotMaxPenalty",
                0,
                50,
                5,
                "Extra physical damage taken for missing armor pieces (setting above 0% enables the penalty; 0% turns it off).",
                true,
                true,
                true);
            if (effectiveExposure != beforeExposure) {
                g_ui.exposedSlotPenalty = effectiveExposure > 0.0f;
                g_ui.exposedSlotMaxPenalty = effectiveExposure;
            }

            FUCK::SeparatorText("Killmoves & Combat Commitments");
            ToggleWidget(
                "Player Killmove Protection",
                &g_ui.playerKillmoveProtection,
                "Difficulty",
                "PlayerKillmoveProtection",
                "Prevents enemies from triggering instant-death killcams against the player while keeping all player killcams intact.",
                false);
            ToggleWidget(
                "Attacks of Opportunity",
                &g_ui.attacksOfOpportunity,
                "Difficulty",
                "AttacksOfOpportunity",
                "Amplifies physical damage landed against targets caught mid-swing, mid-bash, drawing a bow, or casting a spell.",
                true);
            SliderPctWidget(
                "Melee Opening Multiplier",
                &g_ui.aooMeleeOpenMult,
                "Difficulty",
                "AoOMeleeOpenMult",
                100,
                200,
                5,
                "Physical damage multiplier when striking a target mid-swing or mid-bash.",
                false);
            SliderPctWidget(
                "Ranged & Cast Opening Multiplier",
                &g_ui.aooRangedCastOpenMult,
                "Difficulty",
                "AoORangedCastOpenMult",
                100,
                200,
                5,
                "Physical damage multiplier when striking a target drawing a bow or casting a spell.",
                false);
            ToggleWidget(
                "Attack, Draw & Cast Movement Commitments",
                &g_ui.movementCommitments,
                "Difficulty",
                "MovementCommitments",
                "Slows movement speed during swings, power attacks, bow draws, and spell casts for players and NPCs.",
                false);
            SliderPctWidget(
                "Melee Swing Movement Speed",
                &g_ui.meleeAttackSpeedMult,
                "Difficulty",
                "MeleeAttackSpeedMult",
                25,
                100,
                5,
                "Movement speed multiplier while performing normal melee swings or bashes.",
                false);
            SliderPctWidget(
                "Power Attack Movement Speed",
                &g_ui.powerAttackSpeedMult,
                "Difficulty",
                "PowerAttackSpeedMult",
                20,
                100,
                5,
                "Movement speed multiplier while committing to a power attack.",
                false);
            SliderPctWidget(
                "Bow Draw Movement Speed",
                &g_ui.bowDrawSpeedMult,
                "Difficulty",
                "BowDrawSpeedMult",
                25,
                100,
                5,
                "Movement speed multiplier while drawing a bow or aiming a crossbow.",
                false);
            SliderPctWidget(
                "Spell Cast Movement Speed",
                &g_ui.spellCastSpeedMult,
                "Difficulty",
                "SpellCastSpeedMult",
                25,
                100,
                5,
                "Movement speed multiplier while charging or channelling a spell.",
                false);

            if (FUCK::CollapsingHeader("Advanced")) {
                SliderPctWidget(
                    "Global Melee Lethality",
                    &g_ui.weaponDamage,
                    "Difficulty",
                    "WeaponDamage",
                    50,
                    200,
                    5,
                    "Scales base weapon damage across all playable weapons for players and NPCs.",
                    true,
                    true);
                SliderPctWidget(
                    "Global Ammo Lethality",
                    &g_ui.ammoDamage,
                    "Difficulty",
                    "AmmoDamage",
                    50,
                    200,
                    5,
                    "Scales base damage across all playable arrows and crossbow bolts.",
                    true,
                    true);
            }
            FUCK::EndDisabled();
            FUCK::EndDisabled();

            FUCK::SeparatorText("Quick Reset");
            if (FUCK::Button("Reset Difficulty To Standard")) {
                const auto guard = Settings::Lock();
                FlushPendingSlider(false);
                Settings::ResetDifficultyToStandard();
                SyncFromSettings();
                QueueVanillaDifficultySync(kCalibreGLPreset_Standard);
                Settings::QueueMainThreadApply();
                Difficulty::QueuePresetBroadcast(kCalibreGLPreset_Standard);
            }
            FUCK::SetTooltip(
                "Restores the Combat Lethality, Global Melee/Ammo Lethality, Armour Matchup Intensity, and Unarmoured Slot Exposure sliders to Standard.");

            if (FUCK::Button("Reset All Calibre Settings To Defaults")) {
                const auto guard = Settings::Lock();
                FlushPendingSlider(false);
                Settings::ResetToDefaults();
                SyncFromSettings();
                QueueVanillaDifficultySync(kCalibreGLPreset_Standard);
                Settings::QueueMainThreadApply();
                Difficulty::QueuePresetBroadcast(kCalibreGLPreset_Standard);
            }
            FUCK::SetTooltip("Restores every section in Calibre.ini to the standalone Standard defaults.");
        }
    };

    DifficultyPage g_difficultyPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetDifficultyPage() noexcept
    {
        return &g_difficultyPage;
    }
}
