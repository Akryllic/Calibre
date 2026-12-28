#include "PCH.h"
#include "FlickMenuInternal.h"

#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

#include "CombatStyles.h"
#include "Util.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    constexpr ImVec4 COL_CRIMSON{ 0.788f, 0.251f, 0.220f, 1.0f };
    // Throttles main-thread AddTask preview snapshots so render-thread Draw reads seqlock-cached Group Combat telemetry safely.
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0 };

    void DrawGroupCombatPreviewBanner()
    {
        const auto preview = CombatStyles::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(
                COL_STEEL,
                "%s",
                "Group Combat: Load a character to inspect active attackers and stealth alarm status");
            return;
        }

        const ImVec4 col = preview.pendingGagAlarms > 0u ? COL_CRIMSON : COL_GOOD;
        FUCK::TextColored(
            col,
            "Active Attackers: %u Melee%s | %u Ranged Aiming | Stealth Alarms Buffered: %u",
            preview.activeMeleeAttackers,
            preview.playerSeizureActive ? " (Focus Locked)" : "",
            preview.activeRangedAimers,
            preview.pendingGagAlarms);
    }

    class GroupCombatPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Group Combat"; }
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

            DrawGroupCombatPreviewBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Group Combat & Stealth Alarm Delay",
                &g_ui.groupCombatEnabled,
                "GroupCombat",
                "Enabled",
                "Coordinates multi-enemy melee pacing, ranged volleys, enemy circling spacing, and Stealth Alarm Delay.",
                true);

            FUCK::BeginDisabled(!g_ui.groupCombatEnabled);

            if (FUCK::CollapsingHeader("Combat Pacing & Volleys")) {
                SliderFloatWidget("Cleave Retaliation Window", &g_ui.cleaveRetaliationSec,
                    "GroupCombat", "CleaveRetaliationSec", 0.0f, 15.0f, "%.2f s",
                    "How long a circling enemy gets priority to swing back after you hit them.", false, 0.25f);
                SliderFloatWidget("Melee Focus Lock Window", &g_ui.playerSeizureSec,
                    "GroupCombat", "PlayerSeizureSec", 0.0f, 5.0f, "%.2f s",
                    "How long nearby enemies hold back from swinging while you stay on the offensive against one target.", false, 0.05f);
                SliderFloatWidget("Volley Rotation Cadence", &g_ui.rangedVolleyRotateSec,
                    "GroupCombat", "RangedVolleyRotateSec", 0.5f, 15.0f, "%.2f s",
                    "Volley spacing window rotating ranged projectile releases across waiting archers and mages.", false, 0.25f);
            }

            if (FUCK::CollapsingHeader("Stealth Alarm Delay")) {
                ToggleWidget("Enable Stealth Alarm Delay", &g_ui.stealthAlarmDelayEnabled,
                    "GroupCombat", "StealthAlarmDelayEnabled",
                    "Delays a camp-wide alert when a lone sentry first spots you while sneaking; standing up alerts nearby enemies immediately.",
                    true);
                SliderFloatWidget("Alarm Delay Window", &g_ui.stealthAlarmDelaySec,
                    "GroupCombat", "StealthAlarmDelaySec", 0.25f, 5.0f, "%.2f s",
                    "Window to silence, stagger, or Guard-Break a spotting sentry before they alert their camp or squad.", false, 0.05f);
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    GroupCombatPage g_groupCombatPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetGroupCombatPage() noexcept
    {
        return &g_groupCombatPage;
    }
}
