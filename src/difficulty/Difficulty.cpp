#include "PCH.h"
#include "Difficulty.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "logger.h"

namespace
{
    constexpr std::array<const char*, 6> kByPcNames = {
        "fDiffMultHPByPCVE",
        "fDiffMultHPByPCE",
        "fDiffMultHPByPCN",
        "fDiffMultHPByPCH",
        "fDiffMultHPByPCVH",
        "fDiffMultHPByPCL",
    };

    constexpr std::array<const char*, 6> kToPcNames = {
        "fDiffMultHPToPCVE",
        "fDiffMultHPToPCE",
        "fDiffMultHPToPCN",
        "fDiffMultHPToPCH",
        "fDiffMultHPToPCVH",
        "fDiffMultHPToPCL",
    };

    constexpr std::array<Difficulty::PresetValues, 4> kNamedPresets = { {
        { kCalibreGLPreset_Standard, "Standard", 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, false, 0.20f, 1.00f, 1.00f },
        { kCalibreGLPreset_Hardened, "Hardened", 1.00f, 1.35f, 0.85f, 1.10f, 1.10f, true, 0.15f, 1.00f, 1.00f },
        { kCalibreGLPreset_DeathMarch, "Death March", 1.00f, 1.75f, 0.75f, 1.15f, 1.25f, true, 0.20f, 1.00f, 1.00f },
        { kCalibreGLPreset_Lethal, "Lethal", 1.25f, 2.25f, 0.75f, 1.25f, 1.25f, true, 0.30f, 1.00f, 1.00f },
    } };

    constexpr float PRESET_MATCH_TOLERANCE = 0.005f;

    std::array<float, 6> g_baselineByPc{ 2.0f, 1.5f, 1.0f, 0.75f, 0.5f, 0.25f };
    std::array<float, 6> g_baselineToPc{ 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f };
    RE::Setting* g_gmstByPcNormal{ nullptr };
    bool g_captured{ false };

    void WriteGmstFloat(RE::GameSettingCollection* a_gmsts, const char* a_name, float a_value) noexcept
    {
        if (!a_gmsts || !std::isfinite(a_value)) {
            return;
        }
        if (auto* setting = a_gmsts->GetSetting(a_name)) {
            setting->data.f = a_value;
        }
    }

    [[nodiscard]] bool WithinTol(float a_a, float a_b) noexcept
    {
        return std::isfinite(a_a) && std::fabs(a_a - a_b) <= PRESET_MATCH_TOLERANCE;
    }
}

namespace Difficulty
{
    void CaptureBaselineGmsts()
    {
        if (g_captured) {
            return;
        }
        auto* gmsts = RE::GameSettingCollection::GetSingleton();
        if (!gmsts) {
            return;
        }

        for (std::size_t i = 0; i < kByPcNames.size(); ++i) {
            if (auto* s = gmsts->GetSetting(kByPcNames[i])) {
                const float val = s->GetFloat();
                if (std::isfinite(val) && val > 0.0f) {
                    g_baselineByPc[i] = val;
                }
                if (i == 2u) {
                    g_gmstByPcNormal = s;
                }
            }
            if (auto* s = gmsts->GetSetting(kToPcNames[i])) {
                const float val = s->GetFloat();
                if (std::isfinite(val) && val > 0.0f) {
                    g_baselineToPc[i] = val;
                }
            }
        }
        g_captured = true;
        logger::info(
            "Difficulty: captured baseline GMSTs (Normal ByPC={:.2f}, ToPC={:.2f}).",
            g_baselineByPc[2],
            g_baselineToPc[2]);
    }

    void ApplyGmstsOnMainThread(const Settings::RuntimeTuning& a_tuning)
    {
        auto* gmsts = RE::GameSettingCollection::GetSingleton();
        if (!gmsts) {
            return;
        }
        if (!g_captured) {
            CaptureBaselineGmsts();
        }

        if (a_tuning.enabled && a_tuning.difficultyEnabled) {
            const float dealt = EffectiveDamageDealtMult(a_tuning);
            const float taken = EffectiveDamageTakenMult(a_tuning);
            for (const char* name : kByPcNames) {
                WriteGmstFloat(gmsts, name, dealt);
            }
            for (const char* name : kToPcNames) {
                WriteGmstFloat(gmsts, name, taken);
            }
            return;
        }

        for (std::size_t i = 0; i < kByPcNames.size(); ++i) {
            WriteGmstFloat(gmsts, kByPcNames[i], g_baselineByPc[i]);
            WriteGmstFloat(gmsts, kToPcNames[i], g_baselineToPc[i]);
        }
    }

    float LivePlayerDealtGmst() noexcept
    {
        if (!g_gmstByPcNormal) {
            if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
                g_gmstByPcNormal = gmsts->GetSetting(kByPcNames[2]);
            }
        }
        if (g_gmstByPcNormal) {
            const float val = g_gmstByPcNormal->GetFloat();
            if (std::isfinite(val) && val > 0.01f) {
                return val;
            }
        }
        return EffectiveDamageDealtMult(Settings::Snapshot());
    }

    const PresetValues* FindPreset(std::uint8_t a_presetId) noexcept
    {
        for (const auto& preset : kNamedPresets) {
            if (preset.id == a_presetId) {
                return &preset;
            }
        }
        return nullptr;
    }

    const char* PresetName(std::uint8_t a_presetId) noexcept
    {
        if (const auto* preset = FindPreset(a_presetId)) {
            return preset->name;
        }
        return "Custom";
    }

    std::uint8_t DetectActivePreset(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        const float effectiveExposed = a_tuning.exposedSlotPenalty ? a_tuning.exposedSlotMaxPenalty : 0.0f;
        for (const auto& preset : kNamedPresets) {
            const float presetExposed = preset.exposedSlotPenalty ? preset.exposedSlotMaxPenalty : 0.0f;
            if (WithinTol(a_tuning.damageDealt, preset.damageDealt) &&
                WithinTol(a_tuning.damageTaken, preset.damageTaken) &&
                WithinTol(a_tuning.companionDamage, preset.companionDamage) &&
                WithinTol(a_tuning.rangedLethality, preset.rangedLethality) &&
                WithinTol(a_tuning.matchupIntensity, preset.matchupIntensity) &&
                WithinTol(effectiveExposed, presetExposed) &&
                WithinTol(a_tuning.weaponDamage, preset.weaponDamage) &&
                WithinTol(a_tuning.ammoDamage, preset.ammoDamage)) {
                return preset.id;
            }
        }
        return kCalibreGLPreset_Custom;
    }

    void SyncVanillaDifficultyState(std::uint8_t a_presetId) noexcept
    {
        if (a_presetId < kCalibreGLPreset_Standard || a_presetId > kCalibreGLPreset_Lethal) {
            return;
        }
        // Map Standard..Lethal (1..4) onto vanilla Adept..Legendary (2..5) (CommonLibSSE-NG/include/RE/P/PlayerCharacter.h:1265).
        const std::int32_t vanillaDiff = static_cast<std::int32_t>(a_presetId) + 1;
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            player->GetGameStatsData().difficulty = vanillaDiff;
        }
        if (auto* prefs = RE::INIPrefSettingCollection::GetSingleton()) {
            if (auto* setting = prefs->GetSetting("iDifficulty:Gameplay")) {
                setting->data.i = vanillaDiff;
            }
        }
    }

    void QueuePresetBroadcast(std::uint8_t a_presetId)
    {
        const char* name = PresetName(a_presetId);
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([a_presetId, name, gen]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                if (auto* src = SKSE::GetModCallbackEventSource()) {
                    // ModCallbackEvent delivers { eventName, strArg, numArg, sender } on the main thread (CommonLibSSE-NG/include/SKSE/Events.h:12-20).
                    SKSE::ModCallbackEvent unifiedEvt{
                        CalibreAPI::PRESET_APPLIED_EVENT,
                        name,
                        static_cast<float>(a_presetId),
                        nullptr
                    };
                    src->SendEvent(&unifiedEvt);

                    SKSE::ModCallbackEvent legacyEvt{
                        CalibreGearLethalityAPI::PRESET_APPLIED_EVENT,
                        name,
                        static_cast<float>(a_presetId),
                        nullptr
                    };
                    src->SendEvent(&legacyEvt);

                    logger::info(
                        "Difficulty: dispatched {} and {} ({}, id={}).",
                        CalibreAPI::PRESET_APPLIED_EVENT,
                        CalibreGearLethalityAPI::PRESET_APPLIED_EVENT,
                        name,
                        a_presetId);
                }
            });
        }
    }

    float EffectiveDamageDealtMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.damageDealt) ? std::clamp(a_tuning.damageDealt, 0.25f, 3.00f) : 1.0f;
    }

    float EffectiveDamageTakenMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.damageTaken) ? std::clamp(a_tuning.damageTaken, 0.25f, 4.00f) : 1.0f;
    }

    float EffectiveCompanionDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.companionDamage) ? std::clamp(a_tuning.companionDamage, 0.25f, 2.00f) : 1.0f;
    }

    float EffectiveRangedLethalityMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.rangedLethality) ? std::clamp(a_tuning.rangedLethality, 0.50f, 2.50f) : 1.0f;
    }

    float EffectiveWeaponDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.weaponDamage) ? std::clamp(a_tuning.weaponDamage, 0.50f, 2.00f) : 1.0f;
    }

    float EffectiveAmmoDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.difficultyEnabled) {
            return 1.0f;
        }
        return std::isfinite(a_tuning.ammoDamage) ? std::clamp(a_tuning.ammoDamage, 0.50f, 2.00f) : 1.0f;
    }
}
