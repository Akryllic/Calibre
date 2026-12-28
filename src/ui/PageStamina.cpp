#include "PCH.h"
#include "FlickMenuInternal.h"

#include <array>
#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

#include "Bridges.h"
#include "Poise.h"
#include "Util.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    constexpr ImVec4 COL_CRIMSON{ 0.788f, 0.251f, 0.220f, 1.0f };
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    constexpr std::array<const char*, 3> kComposureModes = {
        "Off",
        "Exhausted Only",
        "Full 3-Band Composure",
    };

    constexpr std::array<const char*, 3> kTrueHudBarModes = {
        "Off",
        "Auto Yield",
        "Always On",
    };

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0u };

    void DrawPlayerPoiseBanner()
    {
        const auto preview = Poise::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(COL_STEEL, "%s", "Player Poise: Load a character to inspect live poise");
            return;
        }
        const char* status = !preview.poiseEnabled
                                 ? "Disabled"
                                 : (preview.poiseBroken ? "Recovering" : (preview.hyperArmorActive ? "Poise Armor" : "Ready"));
        const ImVec4 col = preview.poiseBroken ? COL_CRIMSON : COL_GOOD;
        FUCK::TextColored(col, "Player Poise: %.0f / %.0f (%s)", preview.currentPoise, preview.maxPoise, status);
    }

    // FLICK Draw runs on the render thread and reads the local UI mirror synced on open; OnClose flushes debounced INI writes.
    class StaminaPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Stamina & Blocking"; }
        const char* Group() const override { return "Calibre"; }

        void OnOpen() override
        {
            FlickMenu::Detail::g_settingsDirty.store(true, std::memory_order_release);
            FlickMenu::Detail::QueuePlayerPreviewRefresh();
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

            const std::uint64_t nowMs = Util::NowMs();
            if (nowMs - g_lastPreviewMs.load(std::memory_order_acquire) >= PREVIEW_REFRESH_INTERVAL_MS) {
                g_lastPreviewMs.store(nowMs, std::memory_order_release);
                QueuePlayerPreviewRefresh();
            }

            DrawPlayerPoiseBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Stamina, Blocking & Poise",
                &g_ui.staminaEnabled,
                "Stamina",
                "Enabled",
                "Enables swing stamina, Short-Breath power attacks, block redirection, continuous poise, directional stagger, and bow aim sway.",
                true);

            FUCK::BeginDisabled(!g_ui.staminaEnabled);

            if (FUCK::CollapsingHeader("Swings, Short-Breath & Jumps")) {
                ToggleWidget("Normal Swing Stamina", &g_ui.normalSwingStamina, "Stamina", "NormalSwingStamina",
                    "Charges weapon-weight-scaled Stamina on normal swings without locking out 0-Stamina attacks.");
                SliderFloatWidget("Unarmed Swing Cost", &g_ui.unarmedSwingCost, "Stamina", "UnarmedSwingCost",
                    0.0f, 30.0f, "%.1f SP", "Stamina spent per unarmed punch.", false, 0.5f);
                SliderFloatWidget("1H Swing Min Cost", &g_ui.oneHandSwingMin, "Stamina", "OneHandSwingMin",
                    0.0f, 30.0f, "%.1f SP", "Minimum Stamina spent on a one-handed swing.", false, 0.5f);
                SliderFloatWidget("1H Swing Max Cost", &g_ui.oneHandSwingMax, "Stamina", "OneHandSwingMax",
                    g_ui.oneHandSwingMin, 40.0f, "%.1f SP", "Maximum Stamina spent on a one-handed swing.", false, 0.5f);
                SliderFloatWidget("2H Swing Min Cost", &g_ui.twoHandSwingMin, "Stamina", "TwoHandSwingMin",
                    0.0f, 30.0f, "%.1f SP", "Minimum Stamina spent on a two-handed swing.", false, 0.5f);
                SliderFloatWidget("2H Swing Max Cost", &g_ui.twoHandSwingMax, "Stamina", "TwoHandSwingMax",
                    g_ui.twoHandSwingMin, 50.0f, "%.1f SP", "Maximum Stamina spent on a two-handed swing.", false, 0.5f);
                ToggleWidget("Short-Breath Power Attacks & Bashes", &g_ui.shortBreathPowerAttacks, "Stamina", "ShortBreathPowerAttacks",
                    "Requires a minimum amount of Stamina to start a power attack or bash, scaling damage and stagger down when you cannot pay the full cost.");
                SliderFloatWidget("Short-Breath Floor", &g_ui.shortBreathMinStamina, "Stamina", "ShortBreathMinStamina",
                    1.0f, 50.0f, "%.1f SP", "Minimum absolute Stamina required to fire a Short-Breath power attack or bash (whichever of this floor or Min Ratio is higher).", false, 1.0f);
                SliderPctWidget("Short-Breath Min Ratio", &g_ui.shortBreathMinRatio, "Stamina", "ShortBreathMinRatio",
                    10, 90, 5, "Minimum fraction of full power attack cost required to initiate (whichever of this ratio or Short-Breath Floor is higher).", false);
                SliderFloatWidget("Short-Breath Extra Delay", &g_ui.shortBreathExtraDelaySec, "Stamina", "ShortBreathExtraDelaySec",
                    0.0f, 5.0f, "%.2f s", "Extra delay before Stamina starts recovering after a low-Stamina power attack or bash.", false, 0.05f);
                ToggleWidget("In-Combat Jump Stamina", &g_ui.jumpStamina, "Stamina", "JumpStamina",
                    "Taxes Stamina on jumps while in combat; out-of-combat exploration jumps remain free.");
                SliderFloatWidget("Jump Stamina Cost", &g_ui.jumpStaminaCost, "Stamina", "JumpStaminaCost",
                    0.0f, 40.0f, "%.1f SP", "Stamina spent when jumping on foot during combat.", false, 0.5f);
                SliderFloatWidget("Mounted Jump Rider Cost", &g_ui.mountedJumpPlayerCost, "Stamina", "MountedJumpPlayerCost",
                    0.0f, 40.0f, "%.1f SP", "Stamina spent by the rider when jumping mounted during combat.", false, 0.5f);
                ToggleWidget("Block Jump At Zero Stamina", &g_ui.blockJumpAtZeroStamina, "Stamina", "BlockJumpAtZeroStamina",
                    "Prevents in-combat foot jumps when Stamina is completely depleted.");
            }

            if (FUCK::CollapsingHeader("Ranged Stamina & Aim Sway")) {
                ToggleWidget("Ranged Stamina Costs", &g_ui.rangedStamina, "Stamina", "RangedStamina",
                    "Charges Stamina on bow and crossbow fire and drains Stamina after holding full draw past the grace window.");
                SliderFloatWidget("Bow Fire Cost", &g_ui.bowFireCost, "Stamina", "BowFireCost",
                    0.0f, 30.0f, "%.1f SP", "Stamina spent when releasing a bow shot.", false, 0.5f);
                SliderFloatWidget("Bow Hold Grace", &g_ui.bowHoldGraceSec, "Stamina", "BowHoldGraceSec",
                    0.0f, 10.0f, "%.2f s", "Grace duration at full draw before over-hold Stamina drain begins.", false, 0.25f);
                SliderFloatWidget("Bow Over-Hold Drain", &g_ui.bowOverHoldDrainPerSec, "Stamina", "BowOverHoldDrainPerSec",
                    0.0f, 30.0f, "%.1f SP/s", "Stamina drained per second after exceeding the bow hold grace window.", false, 0.5f);
                SliderFloatWidget("Crossbow Fire Cost", &g_ui.crossbowFireCost, "Stamina", "CrossbowFireCost",
                    0.0f, 30.0f, "%.1f SP", "Stamina spent when firing a crossbow bolt.", false, 0.5f);
                ToggleWidget("Bow & Crossbow Aim Sway", &g_ui.aimSway, "AimSway", "AimSway",
                    "Applies natural breathing and fatigue aim sway scaled by Archery skill and Stamina while drawing bows or aiming crossbows.");
                SliderFloatWidget("Aim Sway Max Degrees", &g_ui.aimSwayMaxDegrees, "AimSway", "AimSwayMaxDegrees",
                    0.0f, 6.0f, "%.2f deg", "Maximum bow aim sway at low Archery skill.", false, 0.05f);
                SliderPctWidget("Aim Sway Mastery Floor", &g_ui.aimSwayMinSkillMult, "AimSway", "AimSwayMinSkillMult",
                    5, 100, 5, "How much aim sway remains at 100 Archery skill.", false);
                SliderFloatWidget("Aim Sway Exhausted Mult", &g_ui.aimSwayExhaustedMult, "AimSway", "AimSwayExhaustedMult",
                    1.0f, 5.0f, "%.2fx", "How much stronger aim sway becomes when drawing at zero Stamina.", false, 0.05f);
            }

            if (FUCK::CollapsingHeader("Spell Stamina (Player Only)")) {
                ToggleWidget("Spell Stamina Cost", &g_ui.spellStaminaCost, "Stamina", "SpellStaminaCost",
                    "Player spells cost Stamina alongside Magicka while charging and channeling, blocking casts without enough Stamina and stopping concentration at zero Stamina. Excludes Wards, Shouts, powers, scrolls, and staves.",
                    false);
                FUCK::BeginDisabled(!g_ui.spellStaminaCost);
                SliderPctWidget("Spell Stamina Cost Ratio", &g_ui.spellStaminaCostMult, "Stamina", "SpellStaminaCostMult",
                    0, 200, 5, "Stamina cost as a percentage of the spell's effective Magicka cost.", false);
                FUCK::EndDisabled();
                ToggleWidget("Stamina Spell Scaling", &g_ui.staminaSpellScaling, "Stamina", "StaminaSpellScaling",
                    "Grants up to the max bonus to player spell magnitude and duration based on your remaining Stamina percentage (0% bonus at empty Stamina up to full bonus at 100% Stamina).",
                    false);
                FUCK::BeginDisabled(!g_ui.staminaSpellScaling);
                SliderPctWidget("Max Spell Bonus", &g_ui.staminaSpellMaxBonus, "Stamina", "StaminaSpellMaxBonus",
                    0, 100, 1, "Maximum bonus to player spell magnitude and duration at 100% Stamina.", false);
                FUCK::EndDisabled();
            }

            if (FUCK::CollapsingHeader("Regeneration, Blocking & Guard-Break")) {
                SliderFloatWidget("Neutral Combat Regen Mult", &g_ui.neutralCombatRegenMult, "Stamina", "NeutralCombatRegenMult",
                    0.5f, 5.0f, "%.2fx", "Stamina regeneration multiplier when fighting in neutral stance.", false, 0.05f);
                ToggleWidget("Armor Conditioning", &g_ui.armorConditioning, "Stamina", "ArmorConditioning",
                    "Slows combat Stamina recovery based on worn armor weight, reduced by Heavy or Light Armor skill.");
                SliderPctWidget("Armor Conditioning Floor", &g_ui.armorConditioningFloor, "Stamina", "ArmorConditioningFloor",
                    20, 100, 5, "Minimum combat Stamina regen multiplier under maximum armor weight.", false);
                ToggleWidget("Shield Block Redirection", &g_ui.shieldBlockRedirection, "Stamina", "ShieldBlockRedirection",
                    "Redirects blocked damage into Stamina and triggers Guard-Break when Stamina hits zero.");
                SliderFloatWidget("Heavy Shield Block Stamina Mult", &g_ui.heavyShieldStabilityMult, "Stamina", "HeavyShieldStabilityMult",
                    0.25f, 2.0f, "%.2fx", "Stamina cost multiplier when blocking with a Heavy Shield (lower values drain less Stamina).", false, 0.05f);
                SliderFloatWidget("Light Shield Block Stamina Mult", &g_ui.lightShieldStabilityMult, "Stamina", "LightShieldStabilityMult",
                    0.25f, 2.0f, "%.2fx", "Stamina cost multiplier when blocking with a Light Shield (lower values drain less Stamina).", false, 0.05f);
                ToggleWidget("Weapon & Torch Parry Split", &g_ui.weaponParrySplit, "Stamina", "WeaponParrySplit",
                    "Splits blocked weapon and torch hits between Stamina and chip health damage.");
                SliderPctWidget("2H Parry Redirect Share", &g_ui.twoHandChipRedirectShare, "Stamina", "TwoHandChipRedirectShare",
                    0, 95, 5, "Share of post-block chip damage absorbed by Stamina on two-handed parries.", false);
                SliderPctWidget("1H Parry Redirect Share", &g_ui.oneHandChipRedirectShare, "Stamina", "OneHandChipRedirectShare",
                    0, 95, 5, "Share of post-block chip damage absorbed by Stamina on one-handed parries.", false);
                SliderPctWidget("Torch Parry Redirect Share", &g_ui.torchChipRedirectShare, "Stamina", "TorchChipRedirectShare",
                    0, 95, 5, "Share of post-block chip damage absorbed by Stamina when blocking with a torch.", false);
                SliderFloatWidget("Frost Block Stamina Mult", &g_ui.frostBlockStaminaMult, "Stamina", "FrostBlockStaminaMult",
                    1.0f, 3.0f, "%.2fx", "Extra Stamina drain multiplier when Frost spells strike a blocking actor (default 1.00x adds no extra drain).", false, 0.05f);
            }

            if (FUCK::CollapsingHeader("Composure, Poise & TrueHUD")) {
                ComboWidget("Composure Band Mode", &g_ui.composureMode, kComposureModes.data(), static_cast<int>(kComposureModes.size()),
                    "Stamina", "ComposureMode", "Off, Exhausted-only (below Exhausted Threshold), or full 3-band Fresh (80%+ Stamina, +15% outgoing poise impact), Composed, and Exhausted.");
                SliderFloatWidget("Exhausted Threshold", &g_ui.exhaustedThresholdPct, "Stamina", "ExhaustedThresholdPct",
                    5.0f, 50.0f, "%.0f%%", "Stamina percentage below which an actor becomes Exhausted.", false, 1.0f);
                SliderPctWidget("Exhausted Damage Mult", &g_ui.exhaustedDamageMult, "Stamina", "ExhaustedDamageMult",
                    25, 100, 5, "Outgoing physical damage multiplier while Exhausted.", false);
                SliderPctWidget("Exhausted Spell Cost Mult", &g_ui.exhaustedSpellCostMult, "Stamina", "ExhaustedSpellCostMult",
                    100, 250, 5, "Spell Magicka cost multiplier while Exhausted.", false);
                SliderFloatWidget("Break Punish Duration", &g_ui.breakPunishWindowSec, "Stamina", "BreakPunishWindowSec",
                    0.5f, 10.0f, "%.2f s", "Duration of the critical punish window after Guard-Break or Frost-Break.", false, 0.25f);
                SliderFloatWidget("Guard-Break Crit Bonus", &g_ui.breakBonusCritChancePct, "Stamina", "BreakBonusCritChancePct",
                    0.0f, 100.0f, "+%.0f%%", "Flat critical chance bonus added during Guard-Break and Frost-Break windows.", false, 1.0f);
                SliderFloatWidget("Wind-Up Crit Bonus", &g_ui.windUpBonusCritChancePct, "Stamina", "WindUpBonusCritChancePct",
                    0.0f, 100.0f, "+%.0f%%", "Flat critical chance bonus added when interrupting an enemy wind-up.", false, 1.0f);
                ToggleWidget("Continuous Poise & Stagger", &g_ui.poiseEnabled, "Stamina", "PoiseEnabled",
                    "Replaces random stagger loops with a continuous poise bar that breaks into directional staggers when depleted.", true);
                SliderFloatWidget("Player Poise Scale", &g_ui.playerPoiseMult, "Stamina", "PlayerPoiseMult",
                    0.25f, 3.00f, "%.2fx", "Multiplier on your total poise pool from worn armor, shields, and Flesh spells.", false, 0.05f);
                SliderFloatWidget("Enemy Poise Scale", &g_ui.npcPoiseMult, "Stamina", "NpcPoiseMult",
                    0.25f, 3.00f, "%.2fx", "Multiplier on enemy and boss poise pools.", false, 0.05f);
                SliderFloatWidget("Poise Recovery Delay", &g_ui.poiseRegenDelaySec, "Stamina", "PoiseRegenDelaySec",
                    0.50f, 6.00f, "%.2f s", "Delay after taking a hit before poise begins recovering.", false, 0.05f);
                SliderFloatWidget("Heavy Swing Poise Armor", &g_ui.poiseHyperArmorMult, "Stamina", "PoiseHyperArmorMult",
                    0.10f, 1.00f, "%.2fx", "Incoming poise damage multiplier during committed power attacks and heavy two-handed swings (lower values grant stronger poise protection).", false, 0.05f);
                SliderFloatWidget("Post-Break Recovery Window", &g_ui.poiseBreakImmunitySec, "Stamina", "PoiseBreakImmunitySec",
                    0.50f, 6.00f, "%.2f s", "Brief poise recovery window after a poise break so hits cannot stunlock indefinitely.", false, 0.10f);
                ToggleWidget("Ward Posture Defense", &g_ui.wardPostureDefense, "Stamina", "WardPostureDefense",
                    "Reduces incoming physical poise impact while holding an active magical Ward.");
                ToggleWidget("Stagger-Break Crowd Shove", &g_ui.staggerBreakCrowdShove, "Stamina", "StaggerBreakCrowdShove",
                    "Pushes nearby enemies back when your poise breaks so you are not cornered during recovery.");
                ComboWidget("TrueHUD Poise Bar", &g_ui.trueHudPoiseBar, kTrueHudBarModes.data(), static_cast<int>(kTrueHudBarModes.size()),
                    "Stamina", "TrueHudPoiseBar", "Controls TrueHUD Poise Bar display on players and enemies (Auto Yield defers if an external poise bar mod is active).", true);
                ToggleWidget("TrueHUD Flash On Break", &g_ui.trueHudFlashOnBreak, "Stamina", "TrueHudFlashOnBreak",
                    "Flashes the Stamina bar on Poise Break, Guard-Break, and Frost-Break when TrueHUD is installed.");
                FUCK::Text("TrueHUD Poise Bar: %s", Bridges::TrueHudBarStateLabel());
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    StaminaPage g_staminaPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetStaminaPage() noexcept
    {
        return &g_staminaPage;
    }
}
