#include "PCH.h"
#include "CompanionDamage.h"

#include <atomic>
#include <cmath>
#include <cstdint>

#include "CoreForms.h"
#include "Difficulty.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    std::atomic_bool g_h18Installed{ false };

    // H18: wraps Actor::SetActorValueModifiers (37523/38468) inside Actor::DoDamage (36345+0x11D / 37335+0x151).
    struct CompanionDoDamageHook
    {
        static void thunk(
            RE::Actor* a_victim,
            RE::ACTOR_VALUE_MODIFIER a_mod,
            RE::ActorValue a_av,
            float a_delta,
            RE::Actor* a_source)
        {
            if (Settings::IsActive() &&
                a_mod == RE::ACTOR_VALUE_MODIFIER::kDamage &&
                a_av == RE::ActorValue::kHealth &&
                a_delta < 0.0f &&
                a_victim &&
                !a_victim->IsPlayerRef() &&
                a_source &&
                !a_source->IsPlayerRef()) {
                const auto tuning = Settings::Snapshot();
                const bool isCompanion = CompanionDamage::IsPlayerAllyOrSummon(a_source);
                const bool isExemptCompanion = isCompanion && CoreForms::IsCompanionScaleExempt(a_source);
                const float scale = CompanionDamage::ComputeDoDamageScale(
                    tuning.enabled,
                    tuning.difficultyEnabled,
                    false,
                    true,
                    false,
                    CoreForms::IsActorExempt(a_source),
                    isCompanion,
                    isExemptCompanion,
                    Difficulty::LivePlayerDealtGmst(),
                    Difficulty::EffectiveCompanionDamageMult(tuning),
                    tuning.isolateNpcVsNpcFromPlayerDealt);

                if (std::isfinite(scale) && std::fabs(scale - 1.0f) > 1e-5f) {
                    const float adjusted = a_delta * scale;
                    if (std::isfinite(adjusted)) {
                        a_delta = adjusted;
                    }
                }
            }
            func(a_victim, a_mod, a_av, a_delta, a_source);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace CompanionDamage
{
    bool IsPlayerAllyOrSummon(const RE::Actor* a_actor) noexcept
    {
        // Mirrors TrueHUD teammate and commanded-summon filtering (ersh1/TrueHUD/src/Utils.cpp:69-85).
        if (!a_actor) {
            return false;
        }
        if (a_actor->IsPlayerTeammate()) {
            return true;
        }
        if (a_actor->IsCommandedActor()) {
            const auto commander = a_actor->GetCommandingActor();
            if (commander && (commander->IsPlayerRef() || commander->IsPlayerTeammate())) {
                return true;
            }
        }
        return false;
    }

    float ComputeDoDamageScale(
        bool a_systemEnabled,
        bool a_difficultyEnabled,
        bool a_isPlayerVictim,
        bool a_hasSource,
        bool a_isPlayerSource,
        bool a_isSourceActorExempt,
        bool a_isCompanion,
        bool a_isCompanionScaleExempt,
        float a_appliedDealt,
        float a_companionDamageMult,
        bool a_isolateNpcVsNpc) noexcept
    {
        if (!a_systemEnabled || !a_difficultyEnabled || a_isPlayerVictim ||
            !a_hasSource || a_isPlayerSource || a_isSourceActorExempt) {
            return 1.0f;
        }
        const float denom = (std::isfinite(a_appliedDealt) && a_appliedDealt > 0.01f) ? a_appliedDealt : 1.0f;
        if (a_isCompanion && !a_isCompanionScaleExempt) {
            const float compMult = std::isfinite(a_companionDamageMult) ? a_companionDamageMult : 1.0f;
            return compMult / denom;
        }
        if (a_isolateNpcVsNpc) {
            return 1.0f / denom;
        }
        return 1.0f;
    }

    void EnsureInstalled()
    {
        if (g_h18Installed.exchange(true, std::memory_order_acq_rel)) {
            return;
        }

        const auto base = REL::Module::get().base();
        const auto h18 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36345, 37335) }.address() +
                         Util::ResolveOffset(0x11D, 0x151, 0x151);

        if (!Util::IsCallSite(h18)) {
            logger::error("Hooks: CompanionDoDamageHook (H18) failed 0xE8 call-site validation; aborting install.");
            g_h18Installed.store(false, std::memory_order_release);
            return;
        }

        // Deferred past kDataLoaded so FortifyAttributeFixNG.dll scans pristine .text sites before H18 chains outside its thunk.
        // patchsite 37335+0x151/5, 1.7.104:37335+0x151/5, 1.5.97:36345+0x11D/5
        CompanionDoDamageHook::func = SKSE::GetTrampoline().write_call<5>(h18, CompanionDoDamageHook::thunk);
        logger::info("Hooks: installed H18 CompanionDoDamageHook at +{:X} (post-kDataLoaded).", h18 - base);
    }

    void QueuePostDataLoadedInstall()
    {
        if (g_h18Installed.load(std::memory_order_acquire)) {
            return;
        }
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([]() {
                EnsureInstalled();
            });
            logger::info("Hooks: queued deferred post-kDataLoaded H18 CompanionDoDamageHook install.");
        } else {
            EnsureInstalled();
        }
    }

    bool IsInstalled() noexcept
    {
        return g_h18Installed.load(std::memory_order_acquire);
    }
}
