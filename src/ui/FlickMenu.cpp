#include "PCH.h"
#include "FlickMenu.h"
#include "FlickMenuInternal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include <FUCK_API.h>

#include "CombatStyles.h"
#include "Crit.h"
#include "Difficulty.h"
#include "FlickCompat.h"
#include "FlickHudKit.h"
#include "Mitigation.h"
#include "Poise.h"
#include "Settings.h"
#include "SpellAbsorption.h"
#include "Toxicity.h"
#include "ToxicityHud.h"
#include "logger.h"

namespace FlickMenu::Detail
{
    Settings::RuntimeTuning g_ui{};
    std::atomic_bool g_settingsDirty{ true };
}

namespace
{
    constexpr std::size_t TOOLTIP_WRAP_COLS = 68u;

    // FLICK's text-only SetTooltip omits PushTextWrapPos, so insert soft line breaks before forwarding (Fuzzlesz/FUCK/src/ImGui/Util.cpp:469-494).
    void ShowWrappedTooltip(const char* a_help)
    {
        if (!a_help || !a_help[0]) {
            return;
        }
        const std::string_view text{ a_help };
        if (text.size() <= TOOLTIP_WRAP_COLS && text.find('\n') == std::string_view::npos) {
            FUCK::SetTooltip(a_help);
            return;
        }

        std::string wrapped;
        wrapped.reserve(text.size() + 16u);
        std::size_t lineLen = 0u;
        std::size_t i = 0u;
        while (i < text.size()) {
            if (text[i] == '\n') {
                wrapped.push_back('\n');
                lineLen = 0u;
                ++i;
                continue;
            }
            while (i < text.size() && text[i] == ' ') {
                ++i;
            }
            if (i >= text.size()) {
                break;
            }
            std::size_t wordEnd = i;
            while (wordEnd < text.size() && text[wordEnd] != ' ' && text[wordEnd] != '\n') {
                ++wordEnd;
            }
            const std::size_t wordLen = wordEnd - i;
            if (lineLen > 0u) {
                if (lineLen + 1u + wordLen > TOOLTIP_WRAP_COLS) {
                    wrapped.push_back('\n');
                    lineLen = 0u;
                } else {
                    wrapped.push_back(' ');
                    ++lineLen;
                }
            }
            wrapped.append(text.substr(i, wordLen));
            lineLen += wordLen;
            i = wordEnd;
        }
        FUCK::SetTooltip(wrapped.c_str());
    }

    // Pending drag edit guarded by Settings::Lock() so Draw (render thread) and OnClose (UI/game thread) never race (Fuzzlesz/FUCK/src/FUCK-Man.cpp:801-810, Fuzzlesz/FUCK/src/FUCK-Sidebar.cpp:1314-1324).
    struct PendingSlider
    {
        bool active{ false };
        std::string section;
        std::string key;
        float value{ 0.0f };
        bool needsMainThreadApply{ false };
        bool syncDifficultyPreset{ false };
        bool enableExposedOnPositive{ false };
    };

    PendingSlider g_pending{};

    void CommitSliderLocked(
        std::string_view a_section,
        std::string_view a_key,
        float a_value,
        bool a_needsMainThreadApply,
        bool a_syncDifficultyPreset,
        bool a_enableExposedOnPositive,
        bool a_syncUi)
    {
        logger::info("FlickMenu: [{}] {} = {:.4f}", a_section, a_key, a_value);
        if (a_enableExposedOnPositive) {
            Settings::SaveSetting("GearMitigation", "ExposedSlotPenalty", a_value > 0.0f ? 1.0f : 0.0f);
        }
        Settings::SaveSetting(a_section, a_key, a_value);
        if (a_syncDifficultyPreset) {
            Settings::SyncDetectedPresetToIni(true);
        }
        if (a_syncUi) {
            FlickMenu::Detail::SyncFromSettings();
        }
        if (a_needsMainThreadApply) {
            Settings::QueueMainThreadApply();
        } else {
            FlickMenu::Detail::QueuePlayerPreviewRefresh();
        }
    }
}

namespace FlickMenu::Detail
{
    void SyncFromSettings()
    {
        g_ui = Settings::Snapshot();
    }

    void QueuePlayerPreviewRefresh()
    {
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([gen]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                Poise::RefreshPlayerPreviewOnMainThread();
                Mitigation::RefreshPlayerPreviewOnMainThread();
                Crit::RefreshPlayerPreviewOnMainThread();
                SpellAbsorption::RefreshPlayerPreviewOnMainThread();
                Toxicity::RefreshPlayerPreviewOnMainThread();
                CombatStyles::RefreshPlayerPreviewOnMainThread();
            });
        }
    }

    void QueueVanillaDifficultySync(std::uint8_t)
    {
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([gen]() {
                if (Settings::LoadGeneration() == gen) {
                    const auto livePreset = Settings::Snapshot().activePreset;
                    if (livePreset >= kCalibreGLPreset_Standard && livePreset <= kCalibreGLPreset_Lethal) {
                        Difficulty::SyncVanillaDifficultyState(livePreset);
                    }
                }
            });
        }
    }

    void FlushPendingSlider(bool a_markDirty)
    {
        const auto guard = Settings::Lock();
        if (!g_pending.active) {
            return;
        }
        const PendingSlider snap = std::move(g_pending);
        g_pending.active = false;
        CommitSliderLocked(
            snap.section,
            snap.key,
            snap.value,
            snap.needsMainThreadApply,
            snap.syncDifficultyPreset,
            snap.enableExposedOnPositive,
            false);
        if (a_markDirty) {
            g_settingsDirty.store(true, std::memory_order_release);
        }
    }

    void ToggleWidget(
        const char* a_label,
        bool* a_val,
        std::string_view a_section,
        std::string_view a_key,
        const char* a_help,
        bool a_needsMainThreadApply,
        bool a_syncDifficultyPreset)
    {
        if (FUCK::Checkbox(a_label, a_val)) {
            const auto guard = Settings::Lock();
            if (g_pending.active) {
                FlushPendingSlider(false);
            }
            logger::info("FlickMenu: [{}] {} = {}", a_section, a_key, *a_val ? 1 : 0);
            Settings::SaveSetting(a_section, a_key, *a_val ? 1.0f : 0.0f);
            if (a_syncDifficultyPreset) {
                Settings::SyncDetectedPresetToIni(true);
            }
            SyncFromSettings();
            if (a_needsMainThreadApply) {
                Settings::QueueMainThreadApply();
            } else {
                QueuePlayerPreviewRefresh();
            }
        }
        if (a_help) {
            ShowWrappedTooltip(a_help);
        }
    }

    // Hover WASD nudges edit ThinSliderScalar without activating it, so commit on deactivation or when inactive (Fuzzlesz/FUCK/src/ImGui/Widgets/Sliders.cpp:228-265).
    void SliderFloatWidget(
        const char* a_label,
        float* a_val,
        std::string_view a_section,
        std::string_view a_key,
        float a_min,
        float a_max,
        const char* a_format,
        const char* a_help,
        bool a_needsMainThreadApply,
        float a_stepSnap,
        float a_displayScale)
    {
        const float scale = (a_displayScale > 0.0f) ? a_displayScale : 1.0f;
        const float dispMin = a_min * scale;
        const float dispMax = a_max * scale;
        float dispVal = std::clamp((*a_val) * scale, dispMin, dispMax);
        const bool changed = FUCK::SliderFloat(a_label, &dispVal, dispMin, dispMax, a_format);
        const bool commit = FUCK::IsItemDeactivatedAfterEdit() || (changed && !FUCK::IsItemActive());
        if (changed) {
            float v = dispVal / scale;
            if (a_stepSnap > 0.0f) {
                v = std::round(v / a_stepSnap) * a_stepSnap;
            }
            *a_val = std::clamp(v, a_min, a_max) + 0.0f;
            if (!commit) {
                const auto guard = Settings::Lock();
                if (g_pending.active && (g_pending.section != a_section || g_pending.key != a_key)) {
                    FlushPendingSlider(false);
                }
                g_pending = { true, std::string(a_section), std::string(a_key), *a_val, a_needsMainThreadApply, false, false };
            }
        }
        if (commit) {
            const auto guard = Settings::Lock();
            if (g_pending.active) {
                if (g_pending.section == a_section && g_pending.key == a_key) {
                    g_pending.active = false;
                } else {
                    FlushPendingSlider(false);
                }
            }
            CommitSliderLocked(a_section, a_key, *a_val, a_needsMainThreadApply, false, false, true);
        }
        if (a_help) {
            ShowWrappedTooltip(a_help);
        }
    }

    void SliderIntWidget(
        const char* a_label,
        std::int32_t* a_val,
        std::string_view a_section,
        std::string_view a_key,
        int a_min,
        int a_max,
        const char* a_help,
        bool a_needsMainThreadApply)
    {
        int v = std::clamp(static_cast<int>(*a_val), a_min, a_max);
        const bool changed = FUCK::SliderInt(a_label, &v, a_min, a_max);
        const bool commit = FUCK::IsItemDeactivatedAfterEdit() || (changed && !FUCK::IsItemActive());
        if (changed) {
            *a_val = std::clamp(v, a_min, a_max);
            if (!commit) {
                const auto guard = Settings::Lock();
                if (g_pending.active && (g_pending.section != a_section || g_pending.key != a_key)) {
                    FlushPendingSlider(false);
                }
                g_pending = {
                    true,
                    std::string(a_section),
                    std::string(a_key),
                    static_cast<float>(*a_val),
                    a_needsMainThreadApply,
                    false,
                    false
                };
            }
        }
        if (commit) {
            const auto guard = Settings::Lock();
            if (g_pending.active) {
                if (g_pending.section == a_section && g_pending.key == a_key) {
                    g_pending.active = false;
                } else {
                    FlushPendingSlider(false);
                }
            }
            CommitSliderLocked(a_section, a_key, static_cast<float>(*a_val), a_needsMainThreadApply, false, false, true);
        }
        if (a_help) {
            ShowWrappedTooltip(a_help);
        }
    }

    void SliderPctWidget(
        const char* a_label,
        float* a_val,
        std::string_view a_section,
        std::string_view a_key,
        int a_minPct,
        int a_maxPct,
        int a_stepPct,
        const char* a_help,
        bool a_needsMainThreadApply,
        bool a_syncDifficultyPreset,
        bool a_enableExposedToggleOnPositive)
    {
        const float minF = static_cast<float>(a_minPct);
        const float maxF = static_cast<float>(a_maxPct);
        const float stepF = static_cast<float>(std::max(1, a_stepPct));
        float pct = std::clamp(std::round(*a_val * 100.0f), minF, maxF);
        const bool changed = FUCK::SliderFloat(a_label, &pct, minF, maxF, "%.0f%%");
        const bool commit = FUCK::IsItemDeactivatedAfterEdit() || (changed && !FUCK::IsItemActive());
        if (changed) {
            const int snapped = std::clamp(
                static_cast<int>(std::lround(std::round(pct / stepF) * stepF)),
                a_minPct,
                a_maxPct);
            *a_val = (static_cast<float>(snapped) / 100.0f) + 0.0f;
            if (!commit) {
                const auto guard = Settings::Lock();
                if (g_pending.active && (g_pending.section != a_section || g_pending.key != a_key)) {
                    FlushPendingSlider(false);
                }
                g_pending = {
                    true,
                    std::string(a_section),
                    std::string(a_key),
                    *a_val,
                    a_needsMainThreadApply,
                    a_syncDifficultyPreset,
                    a_enableExposedToggleOnPositive
                };
            }
        }
        if (commit) {
            const auto guard = Settings::Lock();
            if (g_pending.active) {
                if (g_pending.section == a_section && g_pending.key == a_key) {
                    g_pending.active = false;
                } else {
                    FlushPendingSlider(false);
                }
            }
            CommitSliderLocked(
                a_section,
                a_key,
                *a_val,
                a_needsMainThreadApply,
                a_syncDifficultyPreset,
                a_enableExposedToggleOnPositive,
                true);
        }
        if (a_help) {
            ShowWrappedTooltip(a_help);
        }
    }

    void ComboWidget(
        const char* a_label,
        std::int32_t* a_val,
        const char* const* a_items,
        int a_count,
        std::string_view a_section,
        std::string_view a_key,
        const char* a_help,
        bool a_needsMainThreadApply)
    {
        int idx = std::clamp(static_cast<int>(*a_val), 0, std::max(0, a_count - 1));
        if (FUCK::Combo(a_label, &idx, a_items, a_count)) {
            const auto guard = Settings::Lock();
            if (g_pending.active) {
                FlushPendingSlider(false);
            }
            *a_val = idx;
            Settings::SaveSetting(a_section, a_key, static_cast<float>(idx));
            SyncFromSettings();
            if (a_needsMainThreadApply) {
                Settings::QueueMainThreadApply();
            } else {
                QueuePlayerPreviewRefresh();
            }
        }
        if (a_help) {
            ShowWrappedTooltip(a_help);
        }
    }
}

namespace FlickMenu
{
    void Register()
    {
        if (!FlickHudKit::ConnectWithFloor("Calibre", 7u)) {
            logger::info("FlickMenu: FLICK not connected; continuing in INI-only mode.");
            return;
        }
        FlickCompat::CacheVersion();
        Detail::SyncFromSettings();
        FUCK::RegisterTool(Detail::GetDifficultyPage());
        FUCK::RegisterTool(Detail::GetStaminaPage());
        FUCK::RegisterTool(Detail::GetGearPage());
        FUCK::RegisterTool(Detail::GetCriticalsPage());
        FUCK::RegisterTool(Detail::GetMagicPage());
        FUCK::RegisterTool(Detail::GetToxicityPage());
        FUCK::RegisterTool(Detail::GetGroupCombatPage());
        FUCK::RegisterWindow(ToxicityHud::GetWindow());
        logger::info(
            "FlickMenu: registered 7 sidebar pages and CalibreToxicity H2 dial HUD widget under Calibre (API v{}).",
            FlickHudKit::ApiVersion());
    }

    void MarkSettingsDirty() noexcept
    {
        Detail::g_settingsDirty.store(true, std::memory_order_release);
    }

    void FlushPendingSliderLocked()
    {
        Detail::FlushPendingSlider(true);
    }

    void ResetSessionState() noexcept
    {
        Detail::g_settingsDirty.store(true, std::memory_order_release);
    }
}
