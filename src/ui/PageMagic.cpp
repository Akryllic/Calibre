#include "PCH.h"
#include "FlickMenuInternal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

#include <FUCK_API.h>

#include "SpellAbsorption.h"
#include "Util.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    // Throttles main-thread AddTask preview snapshots so render-thread Draw reads seqlock-cached Magic Defense stats without touching game forms.
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0 };

    void DrawMagicPreviewBanner()
    {
        const auto preview = SpellAbsorption::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(COL_STEEL, "%s", "Player Magic Defense: Load a character to inspect live absorption and Aetherial Reservoir");
            return;
        }
        FUCK::TextColored(
            COL_GOOD,
            "Spell Absorb: %.0f%% Raw -> %.1f%% Effective | Reservoir: %.1f / %.0f | Ward Parry: %s | Elemental Cap: %s",
            preview.rawAbsorbPct,
            preview.state.effectiveAbsorbFrac * 100.0f,
            preview.state.reservoirCurrent,
            preview.state.reservoirCap,
            preview.state.wardParryWindowActive ? "Active" : "Ready",
            preview.state.elementalSoftCapActive ? "On" : "Off");
    }

    class MagicDefensePage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Magic Defense"; }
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

            DrawMagicPreviewBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Magic Defense",
                &g_ui.magicDefenseEnabled,
                "MagicDefense",
                "Enabled",
                "Enables consistent percentage spell absorption, Aetherial Reservoir discharges, Timed Ward Spell-Parry, and a combined magic resistance cap.",
                true);

            FUCK::BeginDisabled(!g_ui.magicDefenseEnabled);

            if (FUCK::CollapsingHeader("Spell Absorption & Aetherial Reservoir")) {
                SliderFloatWidget("Absorption Ceiling", &g_ui.absorbMaxPct,
                    "MagicDefense", "AbsorbMaxPct", g_ui.absorbSoftKneePct, 95.0f, "%.0f%%",
                    "Maximum share of incoming hostile spell energy absorbed (minimum floor matches the diminishing-returns start in Calibre.ini, default 40%).", false, 1.0f);
                SliderPctWidget("Siphon Efficiency", &g_ui.siphonEfficiency,
                    "MagicDefense", "SiphonEfficiency", 0, 200, 5,
                    "Share of absorbed incoming spell energy deposited into the Aetherial Reservoir.", false);
                SliderFloatWidget("Reservoir Base Capacity", &g_ui.reservoirBaseCap,
                    "MagicDefense", "ReservoirBaseCap", 10.0f, 1000.0f, "%.0f",
                    "Base Aetherial Reservoir capacity before perk or gear bonuses.", false, 5.0f);
                SliderFloatWidget("Out-Of-Combat Decay Rate", &g_ui.reservoirDecayPerSec,
                    "MagicDefense", "ReservoirDecayPerSec", 0.0f, 50.0f, "%.1f /s",
                    "Reservoir energy dissipated per second out of combat after the grace timer elapses.", false, 0.5f);
                SliderFloatWidget("Out-Of-Combat Decay Grace", &g_ui.reservoirDecayGraceSec,
                    "MagicDefense", "ReservoirDecayGraceSec", 0.0f, 120.0f, "%.0f s",
                    "Out-of-combat grace duration before stored Reservoir energy begins decaying.", false, 1.0f);
                SliderPctWidget("Spell Cast Refund Cap", &g_ui.spellDischargeMaxShare,
                    "MagicDefense", "SpellDischargeMaxShare", 0, 100, 5,
                    "Maximum fraction of a cast spell's Magicka cost refunded from stored Reservoir energy.", false);
                SliderFloatWidget("Weapon Hit Discharge", &g_ui.weaponDischargeAmount,
                    "MagicDefense", "WeaponDischargeAmount", 0.0f, 200.0f, "%.0f",
                    "Reservoir spent on power attacks, enchanted weapon hits, or bound weapon hits for bonus Aetherial damage, poise impact, and weapon charge.", false, 1.0f);
                SliderFloatWidget("Shout Max Discharge", &g_ui.shoutDischargeMax,
                    "MagicDefense", "ShoutDischargeMax", 0.0f, 200.0f, "%.0f",
                    "Maximum Reservoir spent when releasing a Shout to trim recovery cooldown.", false, 5.0f);
                SliderPctWidget("Shout Max Cooldown Trim", &g_ui.shoutCooldownTrimMax,
                    "MagicDefense", "ShoutCooldownTrimMax", 0, 75, 5,
                    "Shout cooldown reduction granted when spending the full Shout Max Discharge.", false);
            }

            if (FUCK::CollapsingHeader("Timed Ward Spell-Parry")) {
                ToggleWidget("Timed Ward Spell-Parry", &g_ui.timedWardParry,
                    "MagicDefense", "TimedWardParry",
                    "Raising a Ward shortly before spell impact forces non-breaking deflection at reduced Ward drain and grants Reservoir and Magicka.");
                SliderFloatWidget("Ward Parry Window", &g_ui.wardParryWindowSec,
                    "MagicDefense", "WardParryWindowSec", 0.05f, 1.50f, "%.2f s",
                    "Parry window duration measured from the moment you raise a Ward.", false, 0.05f);
                SliderPctWidget("Parried Ward Drain Mult", &g_ui.wardParryDrainMult,
                    "MagicDefense", "WardParryDrainMult", 0, 100, 5,
                    "Fraction of incoming spell Ward drain applied on a successful Timed Ward Parry.", false);
                SliderFloatWidget("Parry Reservoir Burst", &g_ui.wardParryReservoirBurst,
                    "MagicDefense", "WardParryReservoirBurst", 0.0f, 100.0f, "+%.0f",
                    "Aetherial Reservoir energy granted once per timed Ward raise on spell deflection.", false, 1.0f);
                SliderFloatWidget("Parry Magicka Burst", &g_ui.wardParryMagickaBurst,
                    "MagicDefense", "WardParryMagickaBurst", 0.0f, 100.0f, "+%.0f MP",
                    "Magicka restored once per timed Ward raise on spell deflection.", false, 1.0f);
            }

            if (FUCK::CollapsingHeader("Combined Magic & Elemental Resistance Cap")) {
                ToggleWidget("Combined Magic & Elemental Resistance Cap", &g_ui.elementalSoftCap,
                    "MagicDefense", "ElementalSoftCap",
                    "Smoothly tapers combined Magic and Elemental Resistance on hostile spells toward the ceiling while leaving healing and weaknesses untouched.");
                const int minHardCapPct = std::clamp(static_cast<int>(std::lround(g_ui.elementalSoftKnee * 100.0f)), 10, 95);
                SliderPctWidget("Maximum Combined Resistance", &g_ui.elementalHardCap,
                    "MagicDefense", "ElementalHardCap", minHardCapPct, 95, 5,
                    "Maximum combined Magic and Elemental Resistance before Spell Absorption applies (minimum floor matches the taper start in Calibre.ini, default 65%).", false);
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    MagicDefensePage g_magicPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetMagicPage() noexcept
    {
        return &g_magicPage;
    }
}
