#include "PCH.h"
#include "PauseDifficultyUI.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "CalibreAPI.h"
#include "Difficulty.h"
#include "FlickMenu.h"
#include "Settings.h"
#include "logger.h"

namespace
{
    constexpr std::array<const char*, 4> kNamedLabels = {
        "Standard",
        "Hardened",
        "Death March",
        "Lethal",
    };

    std::atomic<RE::FxDelegateHandler::CallbackFn*> g_origRequestGameplay{ nullptr };
    std::atomic<RE::FxDelegateHandler::CallbackFn*> g_origOptionChange{ nullptr };
    std::atomic<RE::FxDelegateHandler::CallbackFn*> g_origSaveSettings{ nullptr };
    std::atomic<int> g_cachedDifficultyOptionId{ -1 };
    std::atomic_bool g_pauseDirty{ false };
    std::atomic_bool g_sinkRegistered{ false };

    [[nodiscard]] int ExpectedDifficultyOptionId() noexcept
    {
        const int cached = g_cachedDifficultyOptionId.load(std::memory_order_acquire);
        if (cached >= 0) {
            return cached;
        }
        return REL::Module::IsAE() ? 6 : 5;
    }

    void OnRequestGameplayOptions(const RE::FxDelegateArgs& a_params)
    {
        if (auto* orig = g_origRequestGameplay.load(std::memory_order_acquire)) {
            orig(a_params);
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.difficultyEnabled || !tuning.patchPauseMenuDifficulty) {
            return;
        }
        if (a_params.GetArgCount() < 1u || !a_params[0].IsArray()) {
            return;
        }
        auto* movie = a_params.GetMovie();
        if (!movie) {
            return;
        }

        RE::GFxValue arr = a_params[0];
        const std::uint32_t count = arr.GetArraySize();
        for (std::uint32_t i = 0; i < count; ++i) {
            RE::GFxValue entry;
            if (!arr.GetElement(i, &entry) || !entry.IsObject()) {
                continue;
            }
            RE::GFxValue textVal;
            if (!entry.GetMember("text", &textVal) || !textVal.IsString() || !textVal.GetString()) {
                continue;
            }
            if (std::string_view(textVal.GetString()) != "$Difficulty"sv) {
                continue;
            }

            RE::GFxValue idVal;
            const int diffId = (entry.GetMember("ID", &idVal) && idVal.IsNumber() && std::isfinite(idVal.GetNumber()))
                                   ? static_cast<int>(std::lround(idVal.GetNumber()))
                                   : (REL::Module::IsAE() ? 6 : 5);
            g_cachedDifficultyOptionId.store(diffId, std::memory_order_release);

            const std::uint8_t activePreset = Difficulty::DetectActivePreset(tuning);
            const std::uint8_t defPreset = std::clamp<std::uint8_t>(tuning.defaultPreset, 1u, 4u);

            RE::GFxValue opts;
            movie->CreateArray(&opts);
            for (const char* label : kNamedLabels) {
                opts.PushBack(RE::GFxValue(label));
            }
            if (activePreset == kCalibreGLPreset_Custom) {
                opts.PushBack(RE::GFxValue("Custom"));
            }

            const double uiVal = (activePreset >= kCalibreGLPreset_Standard && activePreset <= kCalibreGLPreset_Lethal)
                                     ? static_cast<double>(activePreset - 1u)
                                     : 4.0;
            const double defVal = static_cast<double>(defPreset - 1u);

            entry.SetMember("options", opts);
            entry.SetMember("value", RE::GFxValue(uiVal));
            entry.SetMember("defaultVal", RE::GFxValue(defVal));
            break;
        }
    }

    void OnOptionChange(const RE::FxDelegateArgs& a_params)
    {
        const auto tuning = Settings::Snapshot();
        if (tuning.enabled && tuning.difficultyEnabled && tuning.patchPauseMenuDifficulty &&
            a_params.GetArgCount() >= 2u && a_params[0].IsNumber() && a_params[1].IsNumber() &&
            std::isfinite(a_params[0].GetNumber()) && std::isfinite(a_params[1].GetNumber())) {
            const int optId = static_cast<int>(std::lround(a_params[0].GetNumber()));
            if (optId == ExpectedDifficultyOptionId()) {
                const int idx = static_cast<int>(std::lround(a_params[1].GetNumber()));
                if (idx >= 0 && idx <= 3) {
                    const auto presetId = static_cast<std::uint8_t>(idx + 1);
                    bool applied = false;
                    {
                        const auto guard = Settings::Lock();
                        FlickMenu::FlushPendingSliderLocked();
                        if (Settings::ApplyDifficultyPreset(presetId, false)) {
                            g_pauseDirty.store(true, std::memory_order_release);
                            Difficulty::SyncVanillaDifficultyState(presetId);
                            Difficulty::QueuePresetBroadcast(presetId);
                            FlickMenu::MarkSettingsDirty();
                            applied = true;
                        }
                    }
                    if (applied) {
                        Settings::ApplyAllOnMainThread();
                    }
                }
                return;
            }
        }

        if (auto* orig = g_origOptionChange.load(std::memory_order_acquire)) {
            orig(a_params);
        }
    }

    void OnSaveSettings(const RE::FxDelegateArgs& a_params)
    {
        PauseDifficultyUI::FlushIfDirty();
        if (auto* orig = g_origSaveSettings.load(std::memory_order_acquire)) {
            orig(a_params);
        }
    }

    // Intercepts Journal_SystemTab::Accept registrations so Calibre chains cleanly ahead of JournalMenu::AdvanceMovie hooks.
    class SystemTabCallbackProxy final : public RE::FxDelegateHandler::CallbackProcessor
    {
    public:
        explicit SystemTabCallbackProxy(RE::FxDelegateHandler::CallbackProcessor* a_inner) noexcept :
            _inner(a_inner)
        {}

        void Process(const RE::GString& a_methodName, RE::FxDelegateHandler::CallbackFn* a_method) override
        {
            if (!_inner) {
                return;
            }
            const std::string_view name = a_methodName.c_str() ? std::string_view(a_methodName.c_str()) : std::string_view{};
            if (name == "RequestGameplayOptions"sv && a_method && a_method != &OnRequestGameplayOptions) {
                g_origRequestGameplay.store(a_method, std::memory_order_release);
                _inner->Process(a_methodName, &OnRequestGameplayOptions);
                return;
            }
            if (name == "OptionChange"sv && a_method && a_method != &OnOptionChange) {
                g_origOptionChange.store(a_method, std::memory_order_release);
                _inner->Process(a_methodName, &OnOptionChange);
                return;
            }
            if (name == "SaveSettings"sv && a_method && a_method != &OnSaveSettings) {
                g_origSaveSettings.store(a_method, std::memory_order_release);
                _inner->Process(a_methodName, &OnSaveSettings);
                return;
            }
            _inner->Process(a_methodName, a_method);
        }

    private:
        RE::FxDelegateHandler::CallbackProcessor* _inner;
    };

    // V03: hooks VTABLE_Journal_SystemTab[0] slot 0x01 (Accept 52365/53261, CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:4193, CommonLibSSE-NG/include/RE/F/FxDelegateHandler.h:26-34).
    struct JournalSystemTabAcceptHook
    {
        static void thunk(RE::Journal_SystemTab* a_this, RE::FxDelegateHandler::CallbackProcessor* a_cbReg)
        {
            if (!a_cbReg) {
                func(a_this, a_cbReg);
                return;
            }
            SystemTabCallbackProxy proxy(a_cbReg);
            func(a_this, &proxy);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    class JournalCloseSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        static JournalCloseSink* GetSingleton() noexcept
        {
            static JournalCloseSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::MenuOpenCloseEvent* a_event,
            RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (a_event && !a_event->opening && a_event->menuName == RE::JournalMenu::MENU_NAME) {
                PauseDifficultyUI::FlushIfDirty();
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

namespace PauseDifficultyUI
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> vtbl{ RE::VTABLE_Journal_SystemTab[0] };
        JournalSystemTabAcceptHook::func = vtbl.write_vfunc(0x01, &JournalSystemTabAcceptHook::thunk);
        logger::info("Hooks: installed V03 Journal_SystemTab::Accept pause-menu Difficulty stepper hook.");
    }

    void RegisterSink()
    {
        if (g_sinkRegistered.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        if (auto* ui = RE::UI::GetSingleton()) {
            ui->AddEventSink(JournalCloseSink::GetSingleton());
        }
    }

    void FlushIfDirty()
    {
        if (!g_pauseDirty.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        const auto guard = Settings::Lock();
        Settings::FlushPendingIniLocked();
        logger::info("PauseDifficultyUI: flushed pause-menu Difficulty selection to Calibre.ini.");
    }
}
