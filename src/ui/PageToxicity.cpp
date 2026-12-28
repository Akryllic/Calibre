#include "PCH.h"
#include "FlickMenuInternal.h"

#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

#include "Toxicity.h"
#include "Util.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    constexpr ImVec4 COL_CRIMSON{ 0.788f, 0.251f, 0.220f, 1.0f };
    // Throttles main-thread AddTask preview snapshots so render-thread Draw reads seqlock-cached Toxicity and Alchemy perk state safely.
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0 };

    void DrawToxicityPreviewBanner()
    {
        const auto preview = Toxicity::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(COL_STEEL, "%s", "Alchemical Toxicity: Load a character to inspect live potion load and Alchemy perk scaling");
            return;
        }
        const float totalTox = preview.state.decayingToxicity + preview.state.reservedToxicity;
        const ImVec4 col = preview.state.overdoseActive ? COL_CRIMSON : COL_GOOD;
        FUCK::TextColored(
            col,
            "Toxicity: %.1f / %.0f (%.1f Decaying + %.0f Reserved, %u Decoctions) | Safe: %.0f (%.0f%%) | Alchemy Perks: %u / %u",
            totalTox,
            preview.state.effectiveMaxToxicity,
            preview.state.decayingToxicity,
            preview.state.reservedToxicity,
            preview.activeDecoctionCount,
            preview.state.effectiveSafeThreshold,
            preview.effectiveSafeThresholdPct,
            preview.ownedAlchemyRanks,
            preview.totalAlchemyRanks);
    }

    class ToxicityPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Toxicity"; }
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

            DrawToxicityPreviewBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Alchemical Toxicity",
                &g_ui.toxicityEnabled,
                "Toxicity",
                "Enabled",
                "Replaces pause-menu potion chugging with decaying Combat Potion Toxicity, reserved Decoctions, and Overdose Health drain.",
                true);

            FUCK::BeginDisabled(!g_ui.toxicityEnabled);

            if (FUCK::CollapsingHeader("Tolerance & Alchemy Perk Scaling")) {
                SliderFloatWidget("Base Max Toxicity", &g_ui.baseMaxToxicity,
                    "Toxicity", "BaseMaxToxicity", 20.0f, 500.0f, "%.0f",
                    "Baseline maximum Toxicity capacity at 0 Alchemy perks.", false, 5.0f);
                SliderFloatWidget("Max Toxicity Perk Bonus", &g_ui.perkMaxToxicityBonus,
                    "Toxicity", "PerkMaxToxicityBonus", 0.0f, 200.0f, "+%.0f",
                    "Bonus maximum Toxicity granted at 100% Alchemy perk investment (applies when AutoScaleFromAlchemyPerks is enabled in Calibre.ini).", false, 5.0f);
                SliderFloatWidget("Base Safe Threshold", &g_ui.baseSafeThresholdPct,
                    "Toxicity", "BaseSafeThresholdPct", 10.0f, 90.0f, "%.0f%%",
                    "Percentage of Max Toxicity below which Overdose Health drain does not occur.", false, 1.0f);
                SliderFloatWidget("Safe Threshold Perk Bonus", &g_ui.perkSafeThresholdBonusPct,
                    "Toxicity", "PerkSafeThresholdBonusPct", 0.0f, 50.0f, "+%.0f%%",
                    "Additional Safe Threshold percentage granted at 100% Alchemy perk investment (applies when AutoScaleFromAlchemyPerks is enabled in Calibre.ini).", false, 1.0f);
            }

            if (FUCK::CollapsingHeader("Potion Loads & Clearance Rates")) {
                SliderFloatWidget("Combat Potion Toxicity", &g_ui.combatPotionToxicity,
                    "Toxicity", "CombatPotionToxicity", 0.0f, 100.0f, "%.1f",
                    "Decaying Toxicity added per beneficial combat potion consumed; food, alcohol, poisons, and disease cures add 0.", false, 1.0f);
                SliderFloatWidget("Decoction Reserved Toxicity", &g_ui.decoctionReservedToxicity,
                    "Toxicity", "DecoctionReservedToxicity", 0.0f, 100.0f, "%.1f",
                    "Non-decaying Toxicity reserved while an active Decoction effect remains on the player.", false, 1.0f);
                SliderFloatWidget("Base Decay Rate", &g_ui.baseDecayPerSec,
                    "Toxicity", "BaseDecayPerSec", 0.05f, 10.0f, "%.2f /s",
                    "Combat Potion Toxicity cleared per second in combat at novice Alchemy skill.", false, 0.05f);
                SliderFloatWidget("Out-Of-Combat Decay Mult", &g_ui.outOfCombatDecayMult,
                    "Toxicity", "OutOfCombatDecayMult", 0.50f, 5.0f, "%.2fx",
                    "Multiplier applied to Toxicity clearance while out of combat; sleeping or waiting 1 hour clears 100%.", false, 0.05f);
                SliderPctWidget("Master Alchemy Decay Bonus", &g_ui.skillMaxDecayBonusMult,
                    "Toxicity", "SkillMaxDecayBonusMult", 0, 200, 5,
                    "Bonus Toxicity clearance speed granted at 100 Alchemy skill.", false);
            }

            if (FUCK::CollapsingHeader("Overdose & Drinking Limits")) {
                SliderFloatWidget("Overdose Health Drain", &g_ui.overdoseDrainPctPerSec,
                    "Toxicity", "OverdoseDrainPctPerSec", 0.0f, 0.10f, "%.1f%% /s",
                    "Percentage of Max Health drained per second while Total Toxicity is above your Safe Threshold.", false, 0.001f, 100.0f);
                ToggleWidget("Overdose Can Kill", &g_ui.overdoseCanKill,
                    "Toxicity", "OverdoseCanKill",
                    "Allows Overdose Health drain to kill the player instead of stopping at a 1.0 Health floor.");
                ToggleWidget("Block Drinking At Max Toxicity", &g_ui.blockDrinkAtMaxToxicity,
                    "Toxicity", "BlockDrinkAtMaxToxicity",
                    "Prevents drinking potions whose Toxicity load would exceed your maximum Toxicity.");
            }

            if (FUCK::CollapsingHeader("HUD Appearance")) {
                ToggleWidget("Toxicity HUD", &g_ui.toxicityHudBar,
                    "Toxicity", "ToxicityHudBar",
                    "Displays a dedicated Toxicity dial or bar showing Decoction reservation, decaying potion load, and your Safe Threshold marker (draggable and scalable while FLICK is open; shows a live sample preview at 0 Toxicity).",
                    true);
                FUCK::BeginDisabled(!g_ui.toxicityHudBar);
                static constexpr const char* kStyleItems[] = { "Diamond Dial", "Round Dial", "Classic Bar" };
                ComboWidget("HUD Style", &g_ui.toxicityHudStyle, kStyleItems, 3,
                    "Toxicity", "ToxicityHudStyle",
                    "Diamond Dial: pointed-arc sweep split at the Safe Threshold around a rotated diamond core.\nRound Dial: pointed-arc sweep around a circular core.\nClassic Bar: horizontal chamfered bar with vial crest and title.",
                    true);
                const bool isClassicBar = (g_ui.toxicityHudStyle == 2);
                FUCK::BeginDisabled(!isClassicBar);
                static constexpr const char* kBackdropItems[] = { "Off", "Glass Plate", "Soft Vignette" };
                ComboWidget("Backdrop", &g_ui.toxicityHudBackdrop, kBackdropItems, 3,
                    "Toxicity", "ToxicityHudBackdrop",
                    "Applies to Classic Bar only; Dial styles float cleanly without a backing card.",
                    true);
                ToggleWidget("Vial Emblem", &g_ui.toxicityHudEmblem,
                    "Toxicity", "ToxicityHudEmblem",
                    "Applies to Classic Bar only; Dial styles always show the alchemy vial inside the core.",
                    true);
                FUCK::EndDisabled();
                ToggleWidget("Numeric Readout", &g_ui.toxicityHudLabel,
                    "Toxicity", "ToxicityHudLabel",
                    "Shows the compact toxicity percentage beside the dial (e.g. 73%), or the title and load readout above Classic Bar.",
                    true);
                ToggleWidget("Always Show", &g_ui.toxicityHudAlwaysShow,
                    "Toxicity", "ToxicityHudAlwaysShow",
                    "Keeps the Toxicity HUD visible on screen at 0 Toxicity instead of auto-fading out.",
                    true);
                FUCK::EndDisabled();
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    ToxicityPage g_toxicityPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetToxicityPage() noexcept
    {
        return &g_toxicityPage;
    }
}
