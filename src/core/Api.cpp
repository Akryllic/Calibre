#include "PCH.h"
#include "CalibreAPI.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <string_view>

#include "ApiInternal.h"
#include "CombatStyles.h"
#include "Composure.h"
#include "Crit.h"
#include "Difficulty.h"
#include "FlickMenu.h"
#include "GearClassifier.h"
#include "Mitigation.h"
#include "Poise.h"
#include "Regen.h"
#include "Settings.h"
#include "SpellAbsorption.h"
#include "Toxicity.h"
#include "logger.h"

namespace
{
    // Append-only atomic listener tables keep hit-path dispatch lock-free and accept both v1 and v2 callers.
    std::array<std::atomic<CalibrePreCritCallback>, CALIBRE_API_MAX_LISTENERS> g_preCallbacks{};
    std::atomic<std::uint32_t> g_preCount{ 0 };

    std::array<std::atomic<CalibrePostCritCallback>, CALIBRE_API_MAX_LISTENERS> g_postCallbacks{};
    std::atomic<std::uint32_t> g_postCount{ 0 };

    std::array<std::atomic<CalibrePostureEventCallback>, CALIBRE_STAMINA_API_MAX_LISTENERS> g_postureCallbacks{};
    std::atomic<std::uint32_t> g_postureCount{ 0 };

    constexpr std::size_t MAX_INI_TOKEN_LEN = 64u;

    constexpr std::array<std::string_view, 9> kKnownIniSections = {
        "General"sv,
        "Difficulty"sv,
        "Criticals"sv,
        "Stamina"sv,
        "AimSway"sv,
        "GearMitigation"sv,
        "MagicDefense"sv,
        "Toxicity"sv,
        "GroupCombat"sv,
    };

    [[nodiscard]] bool IsSupportedApiVersion(std::uint32_t a_version) noexcept
    {
        return a_version == 1u || a_version == CALIBRE_API_VERSION;
    }

    [[nodiscard]] bool IsValidIniToken(std::string_view a_token) noexcept
    {
        if (a_token.empty() || a_token.size() > MAX_INI_TOKEN_LEN) {
            return false;
        }
        for (const char ch : a_token) {
            const bool isAlpha = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
            const bool isDigit = (ch >= '0' && ch <= '9');
            if (!isAlpha && !isDigit && ch != '_') {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] std::string_view ResolveCanonicalSection(std::string_view a_section) noexcept
    {
        for (const std::string_view known : kKnownIniSections) {
            if (known.size() == a_section.size() && _strnicmp(known.data(), a_section.data(), known.size()) == 0) {
                return known;
            }
        }
        return {};
    }

    template <class CallbackFn, std::size_t Capacity>
    [[nodiscard]] CalibreApiResult RegisterInTable(
        std::uint32_t a_apiVersion,
        CallbackFn a_callback,
        std::array<std::atomic<CallbackFn>, Capacity>& a_table,
        std::atomic<std::uint32_t>& a_count,
        const char* a_label) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_callback) {
            return kCalibreApi_InvalidArg;
        }

        for (;;) {
            const std::uint32_t count = a_count.load(std::memory_order_acquire);
            for (std::uint32_t i = 0; i < count && i < Capacity; ++i) {
                if (a_table[i].load(std::memory_order_acquire) == a_callback) {
                    return kCalibreApi_AlreadyRegistered;
                }
            }
            if (count >= Capacity) {
                logger::warn("API: {} table full ({} listeners).", a_label, Capacity);
                return kCalibreApi_TableFull;
            }

            CallbackFn expected = nullptr;
            if (a_table[count].compare_exchange_strong(
                    expected, a_callback, std::memory_order_release, std::memory_order_relaxed)) {
                a_count.fetch_add(1u, std::memory_order_release);
                logger::info("API: registered {} listener #{}.", a_label, count + 1u);
                return kCalibreApi_OK;
            }
        }
    }
}

namespace Api
{
    bool HasPreModifiers() noexcept
    {
        return g_preCount.load(std::memory_order_acquire) != 0u;
    }

    bool HasPostCallbacks() noexcept
    {
        return g_postCount.load(std::memory_order_acquire) != 0u;
    }

    void DispatchPreCrit(CalibrePreCritContext& a_context) noexcept
    {
        const std::uint32_t count = g_preCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < count && i < CALIBRE_API_MAX_LISTENERS; ++i) {
            if (const auto fn = g_preCallbacks[i].load(std::memory_order_acquire)) {
                fn(std::addressof(a_context));
            }
        }
    }

    void DispatchPostCrit(const CalibrePostCritEvent& a_event) noexcept
    {
        const std::uint32_t count = g_postCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < count && i < CALIBRE_API_MAX_LISTENERS; ++i) {
            if (const auto fn = g_postCallbacks[i].load(std::memory_order_acquire)) {
                fn(std::addressof(a_event));
            }
        }
    }

    void DispatchPostureEvent(const CalibrePostureEvent& a_event, const char*) noexcept
    {
        const std::uint32_t count = g_postureCount.load(std::memory_order_acquire);
        for (std::uint32_t i = 0; i < count && i < CALIBRE_STAMINA_API_MAX_LISTENERS; ++i) {
            if (const auto fn = g_postureCallbacks[i].load(std::memory_order_acquire)) {
                fn(std::addressof(a_event));
            }
        }
    }
}

extern "C"
{
    CalibreApiResult __cdecl Calibre_RegisterPreCritModifier(
        std::uint32_t a_apiVersion,
        CalibrePreCritCallback a_callback) noexcept
    {
        return RegisterInTable(a_apiVersion, a_callback, g_preCallbacks, g_preCount, "pre-crit");
    }

    CalibreApiResult __cdecl Calibre_RegisterPostCritCallback(
        std::uint32_t a_apiVersion,
        CalibrePostCritCallback a_callback) noexcept
    {
        return RegisterInTable(a_apiVersion, a_callback, g_postCallbacks, g_postCount, "post-crit");
    }

    CalibreApiResult __cdecl Calibre_QueryActorCritStats(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreActorCritStats* a_outStats) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_actor || !a_outStats) {
            return kCalibreApi_InvalidArg;
        }
        *a_outStats = CalibreActorCritStats{};
        a_outStats->apiVersion = a_apiVersion;
        Crit::QueryActorStats(a_actor, *a_outStats);
        return kCalibreApi_OK;
    }

    CalibreStaminaApiResult __cdecl CalibreStamina_QueryActorState(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreActorStaminaState* a_outState) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreStaminaApi_VersionMismatch;
        }
        if (!a_actor || !a_outState) {
            return kCalibreStaminaApi_InvalidArg;
        }

        const auto tuning = Settings::Snapshot();
        const bool active = tuning.enabled && tuning.staminaEnabled;
        const auto punish = Composure::QueryPunishSnapshot(a_actor);
        CalibrePoiseState poise{};
        poise.apiVersion = CALIBRE_API_VERSION;
        Poise::QueryActorPoiseState(a_actor, poise);

        std::uint8_t depletedQuartiles = 0u;
        if (active && poise.poiseActive && poise.maxPoise > 0.0f) {
            const float depletedFrac = std::clamp(1.0f - (poise.currentPoise / poise.maxPoise), 0.0f, 1.0f);
            depletedQuartiles = poise.poiseBroken
                                    ? 4u
                                    : static_cast<std::uint8_t>(std::clamp(static_cast<int>(std::floor(depletedFrac * 4.0f + 1.0e-4f)), 0, 4));
        }

        *a_outState = CalibreActorStaminaState{};
        a_outState->apiVersion = a_apiVersion;
        a_outState->systemActive = active;
        a_outState->composureBand = active ? Composure::EvaluateBand(a_actor) : kCalibreComposure_Composed;
        a_outState->regenPausedByAction = active && tuning.actionRegenPause && Regen::IsRegenPausedByAction(a_actor);
        a_outState->poiseImmune = active && (poise.poiseBroken || poise.breakImmunityRemainingSec > 0.0f);
        a_outState->punishWindowActive = active && punish.punishActive;
        a_outState->currentStaggerChain = depletedQuartiles;
        a_outState->maxStaggerChain = 4u;
        a_outState->poiseRemainingSec = active ? poise.breakImmunityRemainingSec : 0.0f;
        a_outState->punishRemainingSec = active ? punish.punishRemainingSec : 0.0f;
        a_outState->effectiveCombatRegenMult = active
                                                   ? tuning.neutralCombatRegenMult *
                                                         (tuning.armorConditioning
                                                              ? Composure::GetCachedArmorConditioningMult(a_actor)
                                                              : 1.0f)
                                                   : 1.0f;
        a_outState->currentPoise = active ? poise.currentPoise : poise.maxPoise;
        a_outState->maxPoise = poise.maxPoise;
        return kCalibreStaminaApi_OK;
    }

    CalibreStaminaApiResult __cdecl CalibreStamina_RegisterPostureCallback(
        std::uint32_t a_apiVersion,
        CalibrePostureEventCallback a_callback) noexcept
    {
        return RegisterInTable(a_apiVersion, a_callback, g_postureCallbacks, g_postureCount, "posture");
    }

    CalibreStaminaApiResult __cdecl CalibreStamina_GrantPoiseImmunity(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        float a_durationSec) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreStaminaApi_VersionMismatch;
        }
        if (!a_actor || !std::isfinite(a_durationSec) || a_durationSec <= 0.0f) {
            return kCalibreStaminaApi_InvalidArg;
        }
        Poise::GrantPoiseImmunity(a_actor->GetFormID(), a_durationSec);
        return kCalibreStaminaApi_OK;
    }

    CalibreGLApiResult __cdecl CalibreGL_QueryActorArmourStats(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreActorArmourStats* a_outStats) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreGLApi_VersionMismatch;
        }
        if (!a_actor || !a_outStats) {
            return kCalibreGLApi_InvalidArg;
        }

        const auto tuning = Settings::Snapshot();
        const auto eval = Mitigation::EvaluateActorMitigation(a_actor, tuning);

        *a_outStats = CalibreActorArmourStats{};
        a_outStats->apiVersion = a_apiVersion;
        a_outStats->systemActive = tuning.enabled && tuning.gearMitigationEnabled;
        a_outStats->hyperbolicActive = tuning.enabled && tuning.gearMitigationEnabled && tuning.hyperbolicMitigation;
        a_outStats->rawArmourRating = eval.rawArmourRating;
        a_outStats->slotCeiling = eval.slotCeiling;
        a_outStats->effectiveMitigation = eval.effectiveMitigation;
        a_outStats->heavyPlateCoverage = eval.heavyPlateCoverage;
        a_outStats->exposedSlotMultiplier = eval.exposedSlotMultiplier;
        return kCalibreGLApi_OK;
    }

    CalibreGLApiResult __cdecl CalibreGL_QueryDifficultyState(
        std::uint32_t a_apiVersion,
        CalibreDifficultyState* a_outState) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreGLApi_VersionMismatch;
        }
        if (!a_outState) {
            return kCalibreGLApi_InvalidArg;
        }

        const auto tuning = Settings::Snapshot();
        *a_outState = CalibreDifficultyState{};
        a_outState->apiVersion = a_apiVersion;
        a_outState->difficultyActive = tuning.enabled && tuning.difficultyEnabled;
        a_outState->activePreset = Difficulty::DetectActivePreset(tuning);
        a_outState->damageDealtMult = Difficulty::EffectiveDamageDealtMult(tuning);
        a_outState->damageTakenMult = Difficulty::EffectiveDamageTakenMult(tuning);
        a_outState->weaponDamageMult = Difficulty::EffectiveWeaponDamageMult(tuning);
        a_outState->ammoDamageMult = Difficulty::EffectiveAmmoDamageMult(tuning);
        a_outState->companionDamageMult = Difficulty::EffectiveCompanionDamageMult(tuning);
        a_outState->rangedLethalityMult = Difficulty::EffectiveRangedLethalityMult(tuning);
        return kCalibreGLApi_OK;
    }

    CalibreGLApiResult __cdecl CalibreGL_ClassifyDamageProfile(
        std::uint32_t a_apiVersion,
        RE::TESForm* a_form,
        std::uint8_t* a_outProfile) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreGLApi_VersionMismatch;
        }
        if (!a_form || !a_outProfile) {
            return kCalibreGLApi_InvalidArg;
        }

        bool valid = false;
        const auto profile = GearClassifier::ClassifyFormDamageProfile(a_form, valid);
        if (!valid) {
            return kCalibreGLApi_InvalidArg;
        }
        *a_outProfile = profile;
        return kCalibreGLApi_OK;
    }

    CalibreApiResult __cdecl Calibre_QueryMagicDefenseState(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreMagicDefenseState* a_outState) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_actor || !a_outState) {
            return kCalibreApi_InvalidArg;
        }
        *a_outState = CalibreMagicDefenseState{};
        a_outState->apiVersion = a_apiVersion;
        SpellAbsorption::QueryActorState(a_actor, *a_outState);
        return kCalibreApi_OK;
    }

    CalibreApiResult __cdecl Calibre_QueryPlayerToxicityState(
        std::uint32_t a_apiVersion,
        CalibreToxicityState* a_outState) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_outState) {
            return kCalibreApi_InvalidArg;
        }
        *a_outState = CalibreToxicityState{};
        a_outState->apiVersion = a_apiVersion;
        Toxicity::QueryPlayerState(*a_outState);
        return kCalibreApi_OK;
    }

    CalibreApiResult __cdecl Calibre_QueryGroupCombatState(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibreGroupCombatState* a_outState) noexcept
    {
        if (!IsSupportedApiVersion(a_apiVersion)) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_actor || !a_outState) {
            return kCalibreApi_InvalidArg;
        }
        *a_outState = CalibreGroupCombatState{};
        a_outState->apiVersion = a_apiVersion;
        CombatStyles::QueryActorGroupCombatState(a_actor, *a_outState);
        return kCalibreApi_OK;
    }

    CalibreApiResult __cdecl Calibre_QueryActorPoiseState(
        std::uint32_t a_apiVersion,
        RE::Actor* a_actor,
        CalibrePoiseState* a_outState) noexcept
    {
        if (a_apiVersion != CALIBRE_API_VERSION) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_actor || !a_outState) {
            return kCalibreApi_InvalidArg;
        }
        *a_outState = CalibrePoiseState{};
        a_outState->apiVersion = a_apiVersion;
        Poise::QueryActorPoiseState(a_actor, *a_outState);
        return kCalibreApi_OK;
    }

    CalibreApiResult __cdecl Calibre_DamageActorPoise(
        std::uint32_t a_apiVersion,
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        float a_poiseDamage,
        bool a_allowStagger) noexcept
    {
        if (a_apiVersion != CALIBRE_API_VERSION) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_target || !std::isfinite(a_poiseDamage) || a_poiseDamage <= 0.0f) {
            return kCalibreApi_InvalidArg;
        }
        (void)Poise::ApplyDirectPoiseDamage(a_target, a_aggressor, a_poiseDamage, a_allowStagger);
        return kCalibreApi_OK;
    }

    CalibreApiResult __cdecl Calibre_ApplyDifficultyPreset(
        std::uint32_t a_apiVersion,
        std::uint8_t a_presetId) noexcept
    {
        if (a_apiVersion != CALIBRE_API_VERSION) {
            return kCalibreApi_VersionMismatch;
        }
        if (!Difficulty::FindPreset(a_presetId)) {
            return kCalibreApi_InvalidArg;
        }

        try {
            {
                // Hold Settings::Lock across commit and task queueing so FIFO broadcasts and vanilla sync match INI order (ianpatt/skse64/skse64/Hooks_Threads.cpp:25-29).
                const auto guard = Settings::Lock();
                FlickMenu::FlushPendingSliderLocked();
                if (!Settings::ApplyDifficultyPreset(a_presetId, true)) {
                    return kCalibreApi_InvalidArg;
                }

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
                Settings::QueueMainThreadApply();
                Difficulty::QueuePresetBroadcast(a_presetId);
                FlickMenu::MarkSettingsDirty();
            }
            logger::info("API: applied Difficulty preset {} ({}).", a_presetId, Difficulty::PresetName(a_presetId));
            return kCalibreApi_OK;
        } catch (const std::exception& e) {
            logger::error("API: Calibre_ApplyDifficultyPreset({}) failed: {}.", a_presetId, e.what());
            return kCalibreApi_InvalidArg;
        } catch (...) {
            logger::error("API: Calibre_ApplyDifficultyPreset({}) threw an unknown exception.", a_presetId);
            return kCalibreApi_InvalidArg;
        }
    }

    CalibreApiResult __cdecl Calibre_SetSetting(
        std::uint32_t a_apiVersion,
        const char* a_section,
        const char* a_key,
        float a_value) noexcept
    {
        if (a_apiVersion != CALIBRE_API_VERSION) {
            return kCalibreApi_VersionMismatch;
        }
        if (!a_section || !a_key || !std::isfinite(a_value)) {
            return kCalibreApi_InvalidArg;
        }

        const std::size_t secLen = ::strnlen(a_section, MAX_INI_TOKEN_LEN + 1u);
        const std::size_t keyLen = ::strnlen(a_key, MAX_INI_TOKEN_LEN + 1u);
        if (secLen == 0u || secLen > MAX_INI_TOKEN_LEN || keyLen == 0u || keyLen > MAX_INI_TOKEN_LEN) {
            return kCalibreApi_InvalidArg;
        }

        const std::string_view section = ResolveCanonicalSection(std::string_view(a_section, secLen));
        const std::string_view key(a_key, keyLen);
        if (section.empty() || !IsValidIniToken(key)) {
            return kCalibreApi_InvalidArg;
        }

        const float clean = a_value + 0.0f;
        try {
            bool changed = true;
            {
                const auto guard = Settings::Lock();
                FlickMenu::FlushPendingSliderLocked();
                const float existing = Settings::GetSetting(section, key, std::numeric_limits<float>::quiet_NaN());
                if (std::isfinite(existing) && std::fabs(existing - clean) <= 1.0e-6f) {
                    changed = false;
                } else {
                    Settings::SaveSetting(section, key, clean);
                    Settings::SyncDetectedPresetToIni(true);
                    Settings::QueueMainThreadApply();
                    FlickMenu::MarkSettingsDirty();
                }
            }

            if (changed) {
                logger::info("API: set [{}] {} = {}.", section, key, clean);
            }
            return kCalibreApi_OK;
        } catch (const std::exception& e) {
            logger::error("API: Calibre_SetSetting([{}] {}) failed: {}.", section, key, e.what());
            return kCalibreApi_InvalidArg;
        } catch (...) {
            logger::error("API: Calibre_SetSetting([{}] {}) threw an unknown exception.", section, key);
            return kCalibreApi_InvalidArg;
        }
    }
}
