#include "PCH.h"
#include "Papyrus.h"

#include "FlickMenu.h"
#include "Settings.h"
#include "logger.h"

namespace
{
    constexpr std::string_view SCRIPT_NAME = "CalibreNative";
    constexpr std::string_view LEGACY_SCRIPT_NAME = "CalibreCriticalOverhaulNative";

    float GetSectionSetting(
        RE::StaticFunctionTag*,
        RE::BSFixedString a_section,
        RE::BSFixedString a_key,
        float a_fallback)
    {
        return Settings::GetSetting(a_section.c_str(), a_key.c_str(), a_fallback);
    }

    void SetSectionSetting(
        RE::StaticFunctionTag*,
        RE::BSFixedString a_section,
        RE::BSFixedString a_key,
        float a_value)
    {
        {
            const auto guard = Settings::Lock();
            Settings::SaveSetting(a_section.c_str(), a_key.c_str(), a_value);
        }
        Settings::QueueMainThreadApply();
        FlickMenu::MarkSettingsDirty();
    }

    float LegacyGetSetting(RE::StaticFunctionTag*, RE::BSFixedString a_key, float a_fallback)
    {
        return Settings::GetSetting("Criticals", a_key.c_str(), a_fallback);
    }

    void LegacySetSetting(RE::StaticFunctionTag*, RE::BSFixedString a_key, float a_value)
    {
        {
            const auto guard = Settings::Lock();
            Settings::SaveSetting("Criticals", a_key.c_str(), a_value);
        }
        Settings::QueueMainThreadApply();
        FlickMenu::MarkSettingsDirty();
    }

    bool Bind(RE::BSScript::IVirtualMachine* a_vm)
    {
        a_vm->RegisterFunction("GetSetting", SCRIPT_NAME, GetSectionSetting);
        a_vm->RegisterFunction("SetSetting", SCRIPT_NAME, SetSectionSetting);
        a_vm->RegisterFunction("GetSetting", LEGACY_SCRIPT_NAME, LegacyGetSetting);
        a_vm->RegisterFunction("SetSetting", LEGACY_SCRIPT_NAME, LegacySetSetting);
        return true;
    }
}

namespace Papyrus
{
    void Register()
    {
        if (SKSE::GetPapyrusInterface()->Register(Bind)) {
            logger::info("Papyrus: functions bound to {} and {}.", SCRIPT_NAME, LEGACY_SCRIPT_NAME);
        } else {
            logger::error("Papyrus: binding failed.");
        }
    }
}
