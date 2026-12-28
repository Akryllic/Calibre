#pragma once

#include <cstdint>

#include "CalibreAPI.h"
#include "Settings.h"

namespace Difficulty
{
    struct PresetValues
    {
        std::uint8_t id{ kCalibreGLPreset_Standard };
        const char* name{ "Standard" };
        float damageDealt{ 1.00f };
        float damageTaken{ 1.00f };
        float companionDamage{ 1.00f };
        float rangedLethality{ 1.00f };
        float matchupIntensity{ 1.00f };
        bool exposedSlotPenalty{ false };
        float exposedSlotMaxPenalty{ 0.20f };
        float weaponDamage{ 1.00f };
        float ammoDamage{ 1.00f };
    };

    void CaptureBaselineGmsts();
    void ApplyGmstsOnMainThread(const Settings::RuntimeTuning& a_tuning);
    [[nodiscard]] float LivePlayerDealtGmst() noexcept;

    [[nodiscard]] const PresetValues* FindPreset(std::uint8_t a_presetId) noexcept;
    [[nodiscard]] const char* PresetName(std::uint8_t a_presetId) noexcept;
    [[nodiscard]] std::uint8_t DetectActivePreset(const Settings::RuntimeTuning& a_tuning) noexcept;

    // Syncs PlayerCharacter::difficulty and iDifficulty:Gameplay to Adept..Legendary (2..5) for named presets 1..4.
    void SyncVanillaDifficultyState(std::uint8_t a_presetId) noexcept;

    // Dispatches both Calibre_DifficultyPresetApplied and CalibreGL_DifficultyPresetApplied on the main thread.
    void QueuePresetBroadcast(std::uint8_t a_presetId);

    [[nodiscard]] float EffectiveDamageDealtMult(const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float EffectiveDamageTakenMult(const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float EffectiveCompanionDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float EffectiveRangedLethalityMult(const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float EffectiveWeaponDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept;
    [[nodiscard]] float EffectiveAmmoDamageMult(const Settings::RuntimeTuning& a_tuning) noexcept;
}
