#include "PCH.h"
#include "FlickMenuInternal.h"

#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

#include "Crit.h"
#include "Locational.h"
#include "Util.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    // Throttles main-thread AddTask preview snapshots so render-thread Draw only reads atomic cached player crit stats.
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0 };

    void DrawCritPreviewBanner()
    {
        const auto preview = Crit::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(COL_STEEL, "%s", "Player Critical Stats: Load a character to inspect live crit rate");
            return;
        }
        FUCK::TextColored(
            COL_GOOD,
            "Player Crit: %.1f%% Chance | +%.0f%% Bonus Damage | Incoming Crit Resist %.0f%% (Session Crits: %d)",
            preview.stats.effectiveCritChancePct,
            preview.stats.effectiveCritDamageShare * 100.0f,
            (1.0f - preview.stats.incomingCritResistMult) * 100.0f,
            Crit::CritCount());
    }

    class CriticalsPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Criticals"; }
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

            DrawCritPreviewBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Critical Hits",
                &g_ui.criticalsEnabled,
                "Criticals",
                "Enabled",
                "Replaces vanilla flat critical damage with landed-damage critical hits, smooth diminishing returns, and Precision locational scaling.",
                false);

            FUCK::BeginDisabled(!g_ui.criticalsEnabled);

            if (FUCK::CollapsingHeader("Core Critical Scaling")) {
                SliderPctWidget("Player Critical Bonus Damage", &g_ui.critDamage, "Criticals", "CritDamage",
                    0, 300, 5, "Added fraction of landed damage on a player critical hit.", false);
                ToggleWidget("Enemy Critical Hits", &g_ui.npcCrits, "Criticals", "NpcCrits",
                    "Allows enemies to roll landed-damage critical hits.");
                SliderPctWidget("Enemy Critical Bonus Damage", &g_ui.npcCritDamage, "Criticals", "NpcCritDamage",
                    0, 300, 5, "Added fraction of landed damage on an enemy critical hit.", false);
                SliderFloatWidget("Chance Ceiling", &g_ui.chanceCeiling, "Criticals", "ChanceCeiling",
                    1.0f, 100.0f, "%.0f%%", "Maximum critical hit chance approached after diminishing returns.", false, 1.0f);
                SliderPctWidget("Minimum Crit Damage Floor", &g_ui.critResistFloor, "Criticals", "CritResistFloor",
                    0, 100, 5, "Minimum remaining critical damage multiplier after critical resistance.", false);
                ToggleWidget("Critical Hit Notifications", &g_ui.notifyOnCrit, "Criticals", "NotifyOnCrit",
                    "Displays Skyrim's Critical Strike HUD toast on player critical hits.");
            }

            if (FUCK::CollapsingHeader("Spell & Precision Locational Criticals")) {
                ToggleWidget("Spell Critical Hits", &g_ui.magicCrits, "Criticals", "MagicCrits",
                    "Allows fire-and-forget spells and powers to roll critical hits.");
                SliderFloatWidget("Spell Crit Chance", &g_ui.magicCritChance, "Criticals", "MagicCritChance",
                    0.0f, 100.0f, "%.1f%%", "Base critical chance for fire-and-forget spells.", false, 0.5f);
                SliderPctWidget("Spell Crit Damage Share", &g_ui.magicCritShare, "Criticals", "MagicCritShare",
                    0, 200, 5, "Share of your Critical Bonus Damage applied when a spell critical lands (50% of +50% = +25% bonus spell damage).", false);
                ToggleWidget("Precision Locational Criticals", &g_ui.locationalCrits, "Criticals", "LocationalCrits",
                    "Scales critical chance and damage by hit location (Head, Torso, or Limb) when Precision is installed.");
                FUCK::Text("Precision Integration: %s", Locational::Available() ? "Active" : "Absent");
                SliderFloatWidget("Head Chance Mult", &g_ui.headChance, "Criticals", "HeadChance",
                    0.0f, 5.0f, "%.2fx", "Critical chance multiplier on headshots.", false, 0.05f);
                SliderFloatWidget("Head Damage Mult", &g_ui.headDamage, "Criticals", "HeadDamage",
                    0.0f, 5.0f, "%.2fx", "Critical damage multiplier on headshots.", false, 0.05f);
                SliderFloatWidget("Torso Chance Mult", &g_ui.torsoChance, "Criticals", "TorsoChance",
                    0.0f, 5.0f, "%.2fx", "Critical chance multiplier on torso hits.", false, 0.05f);
                SliderFloatWidget("Torso Damage Mult", &g_ui.torsoDamage, "Criticals", "TorsoDamage",
                    0.0f, 5.0f, "%.2fx", "Critical damage multiplier on torso hits.", false, 0.05f);
                SliderFloatWidget("Limb Chance Mult", &g_ui.limbChance, "Criticals", "LimbChance",
                    0.0f, 5.0f, "%.2fx", "Critical chance multiplier on limb hits.", false, 0.05f);
                SliderFloatWidget("Limb Damage Mult", &g_ui.limbDamage, "Criticals", "LimbDamage",
                    0.0f, 5.0f, "%.2fx", "Critical damage multiplier on limb hits.", false, 0.05f);
            }

            if (FUCK::CollapsingHeader("Weapon Class Base Chances")) {
                SliderFloatWidget("Dagger", &g_ui.daggerChance, "Criticals", "DaggerChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for daggers.", false, 0.5f);
                SliderFloatWidget("Sword", &g_ui.swordChance, "Criticals", "SwordChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for one-handed swords.", false, 0.5f);
                SliderFloatWidget("Unarmed", &g_ui.unarmedChance, "Criticals", "UnarmedChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for unarmed strikes.", false, 0.5f);
                SliderFloatWidget("War Axe", &g_ui.warAxeChance, "Criticals", "WarAxeChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for war axes.", false, 0.5f);
                SliderFloatWidget("Mace", &g_ui.maceChance, "Criticals", "MaceChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for maces.", false, 0.5f);
                SliderFloatWidget("Greatsword", &g_ui.greatswordChance, "Criticals", "GreatswordChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for greatswords.", false, 0.5f);
                SliderFloatWidget("Battleaxe", &g_ui.battleaxeChance, "Criticals", "BattleaxeChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for battleaxes.", false, 0.5f);
                SliderFloatWidget("Warhammer", &g_ui.warhammerChance, "Criticals", "WarhammerChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for warhammers.", false, 0.5f);
                SliderFloatWidget("Bow", &g_ui.bowChance, "Criticals", "BowChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for bows.", false, 0.5f);
                SliderFloatWidget("Crossbow", &g_ui.crossbowChance, "Criticals", "CrossbowChance", 0.0f, 100.0f, "%.1f%%", "Base critical chance for crossbows.", false, 0.5f);
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    CriticalsPage g_criticalsPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetCriticalsPage() noexcept
    {
        return &g_criticalsPage;
    }
}
