#pragma once

#include <atomic>
#include <cstdint>
#include <string_view>

#include <FUCK_API.h>

#include "Settings.h"

namespace FlickMenu::Detail
{
    extern Settings::RuntimeTuning g_ui;
    extern std::atomic_bool g_settingsDirty;

    void SyncFromSettings();
    void QueuePlayerPreviewRefresh();
    void QueueVanillaDifficultySync(std::uint8_t a_presetId);
    void FlushPendingSlider(bool a_markDirty = true);

    void ToggleWidget(
        const char* a_label,
        bool* a_val,
        std::string_view a_section,
        std::string_view a_key,
        const char* a_help,
        bool a_needsMainThreadApply = false,
        bool a_syncDifficultyPreset = false);

    void SliderFloatWidget(
        const char* a_label,
        float* a_val,
        std::string_view a_section,
        std::string_view a_key,
        float a_min,
        float a_max,
        const char* a_format,
        const char* a_help,
        bool a_needsMainThreadApply = false,
        float a_stepSnap = 0.0f,
        float a_displayScale = 1.0f);

    void SliderIntWidget(
        const char* a_label,
        std::int32_t* a_val,
        std::string_view a_section,
        std::string_view a_key,
        int a_min,
        int a_max,
        const char* a_help,
        bool a_needsMainThreadApply = false);

    void SliderPctWidget(
        const char* a_label,
        float* a_val,
        std::string_view a_section,
        std::string_view a_key,
        int a_minPct,
        int a_maxPct,
        int a_stepPct,
        const char* a_help,
        bool a_needsMainThreadApply = true,
        bool a_syncDifficultyPreset = false,
        bool a_enableExposedToggleOnPositive = false);

    void ComboWidget(
        const char* a_label,
        std::int32_t* a_val,
        const char* const* a_items,
        int a_count,
        std::string_view a_section,
        std::string_view a_key,
        const char* a_help,
        bool a_needsMainThreadApply = false);

    [[nodiscard]] FUCK::ITool* GetDifficultyPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetStaminaPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetGearPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetCriticalsPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetMagicPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetToxicityPage() noexcept;
    [[nodiscard]] FUCK::ITool* GetGroupCombatPage() noexcept;
}
