#include "PCH.h"
#include "CombatCommitments.h"

#include <algorithm>
#include <cmath>
#include <compare>
#include <cstdint>
#include <string_view>

#include "CoreForms.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr RE::FormID IDLE_KILLMOVE_FRONT_ROOT = 0x00100E8B;
    constexpr RE::FormID IDLE_KILLMOVE_BACK_ROOT = 0x00100F16;
    constexpr int MAX_IDLE_PARENT_HOPS = 32;

    RE::TESIdleForm* g_killMoveFrontRoot{ nullptr };
    RE::TESIdleForm* g_killMoveBackRoot{ nullptr };

    [[nodiscard]] constexpr char AsciiLower(char a_ch) noexcept
    {
        return (a_ch >= 'A' && a_ch <= 'Z') ? static_cast<char>(a_ch + ('a' - 'A')) : a_ch;
    }

    [[nodiscard]] bool ContainsKillMoveCI(std::string_view a_text) noexcept
    {
        constexpr std::string_view kNeedle = "killmove"sv;
        if (a_text.size() < kNeedle.size()) {
            return false;
        }
        const std::size_t limit = a_text.size() - kNeedle.size();
        for (std::size_t i = 0; i <= limit; ++i) {
            std::size_t j = 0;
            while (j < kNeedle.size() && AsciiLower(a_text[i + j]) == kNeedle[j]) {
                ++j;
            }
            if (j == kNeedle.size()) {
                return true;
            }
        }
        return false;
    }

    // Walks TESIdleForm::parentIdle up to 32 hops checking vanilla killmove roots and KillMove/pa_*KillMove* tokens (CommonLibSSE-NG/include/RE/T/TESIdleForm.h:58,84-92).
    [[nodiscard]] bool IsKillmoveIdleChain(const RE::TESIdleForm* a_idle) noexcept
    {
        int hops = 0;
        for (const auto* cur = a_idle; cur && hops < MAX_IDLE_PARENT_HOPS; cur = cur->parentIdle, ++hops) {
            if (CoreForms::IsKillmoveRootIdle(cur) || cur == g_killMoveFrontRoot || cur == g_killMoveBackRoot) {
                return true;
            }
            const RE::FormID fid = cur->GetFormID();
            if (fid == IDLE_KILLMOVE_FRONT_ROOT || fid == IDLE_KILLMOVE_BACK_ROOT) {
                return true;
            }
            if (cur->animEventName.c_str() &&
                ContainsKillMoveCI(std::string_view(cur->animEventName.c_str(), cur->animEventName.size()))) {
                return true;
            }
            if (cur->formEditorID.c_str() &&
                ContainsKillMoveCI(std::string_view(cur->formEditorID.c_str(), cur->formEditorID.size()))) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool ShouldBlockPlayerKillmove(
        const RE::TESIdleForm* a_idle,
        const RE::Actor* a_actor,
        const RE::TESObjectREFR* a_target) noexcept
    {
        if (!a_idle || !a_target || !a_target->IsPlayerRef() || !Settings::IsActive()) {
            return false;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.difficultyEnabled || !tuning.playerKillmoveProtection) {
            return false;
        }
        if (CoreForms::IsActorExempt(a_actor) || CoreForms::IsKillmoveExempt(a_actor)) {
            return false;
        }
        return IsKillmoveIdleChain(a_idle);
    }

    // Converts ActorState* back to Actor* using runtime-versioned base offset (+0xB8 on SE/VR < 1.6.629, +0xC0 on AE >= 1.6.629) instead of static_cast (CommonLibSSE-NG/include/RE/A/Actor.h:152,874, CommonLibSSE-NG/include/REL/Relocation.h:1051-1056).
    [[nodiscard]] RE::Actor* ActorFromActorState(RE::ActorState* a_state) noexcept
    {
        if (!a_state) {
            return nullptr;
        }
        static const std::ptrdiff_t s_offset =
            (REL::Module::get().version().compare(SKSE::RUNTIME_SSE_1_6_629) == std::strong_ordering::less)
                ? static_cast<std::ptrdiff_t>(0xB8)
                : static_cast<std::ptrdiff_t>(0xC0);
        return reinterpret_cast<RE::Actor*>(reinterpret_cast<std::uintptr_t>(a_state) - s_offset);
    }

    void ApplyMovementCommitments(RE::ActorState* a_state, RE::Movement::MaxSpeeds& a_maxSpeeds) noexcept
    {
        if (!a_state || !Settings::IsActive()) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.difficultyEnabled || !tuning.movementCommitments) {
            return;
        }
        auto* actor = ActorFromActorState(a_state);
        if (!actor || CoreForms::IsActorExempt(actor) || CoreForms::IsCommitmentExempt(actor)) {
            return;
        }

        float mult = 1.0f;
        const auto atk = a_state->GetAttackState();
        if (atk == RE::ATTACK_STATE_ENUM::kDraw ||
            atk == RE::ATTACK_STATE_ENUM::kSwing ||
            atk == RE::ATTACK_STATE_ENUM::kHit ||
            atk == RE::ATTACK_STATE_ENUM::kBash) {
            const float meleeMult = actor->IsPowerAttacking() ? tuning.powerAttackSpeedMult : tuning.meleeAttackSpeedMult;
            mult = std::min(mult, meleeMult);
        } else if (atk == RE::ATTACK_STATE_ENUM::kBowDraw ||
                   atk == RE::ATTACK_STATE_ENUM::kBowAttached ||
                   atk == RE::ATTACK_STATE_ENUM::kBowDrawn) {
            bool aimingRanged = true;
            if (atk == RE::ATTACK_STATE_ENUM::kBowAttached) {
                const auto* rightForm = actor->GetEquippedObject(false);
                const auto* weapon = rightForm ? rightForm->As<RE::TESObjectWEAP>() : nullptr;
                if (weapon && weapon->IsCrossbow()) {
                    const bool zoomed = actor->IsPlayerRef() && RE::PlayerCamera::GetSingleton() &&
                                        RE::PlayerCamera::GetSingleton()->GetRuntimeData2().bowZoomedIn;
                    aimingRanged = (a_state->actorState2.wantBlocking != 0) || zoomed;
                }
            }
            if (aimingRanged) {
                mult = std::min(mult, tuning.bowDrawSpeedMult);
            }
        }

        if (actor->IsCasting(nullptr)) {
            mult = std::min(mult, tuning.spellCastSpeedMult);
        }

        if (mult >= 0.999f) {
            return;
        }
        const float clamped = std::clamp(mult, 0.10f, 1.50f);
        for (std::uint32_t dir = 0; dir < RE::Movement::SPEED_DIRECTIONS::kTotal; ++dir) {
            for (std::uint32_t mode = 0; mode < RE::Movement::MaxSpeeds::kTotal; ++mode) {
                a_maxSpeeds.speeds[dir][mode] *= clamped;
            }
        }
        a_maxSpeeds.rotateWhileMovingRun *= clamped;
    }

    template <std::uint32_t Tag>
    struct KillmoveCheckConditionsHook
    {
        static bool thunk(
            RE::TESIdleForm* a_idle,
            RE::Actor* a_actor,
            RE::TESObjectREFR* a_target,
            bool a_checkParentIdle)
        {
            if (ShouldBlockPlayerKillmove(a_idle, a_actor, a_target)) {
                return false;
            }
            return func(a_idle, a_actor, a_target, a_checkParentIdle);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    template <std::uint32_t Tag>
    struct DoGetCurrentMaxSpeedsHook
    {
        static bool thunk(RE::ActorState* a_this, RE::Movement::MaxSpeeds& a_maxSpeeds)
        {
            const bool ok = func(a_this, a_maxSpeeds);
            if (ok) {
                ApplyMovementCommitments(a_this, a_maxSpeeds);
            }
            return ok;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace CombatCommitments
{
    void LoadForms()
    {
        g_killMoveFrontRoot = RE::TESForm::LookupByID<RE::TESIdleForm>(IDLE_KILLMOVE_FRONT_ROOT);
        g_killMoveBackRoot = RE::TESForm::LookupByID<RE::TESIdleForm>(IDLE_KILLMOVE_BACK_ROOT);
        logger::info(
            "CombatCommitments: cached KillMove roots (front={}, back={}).",
            g_killMoveFrontRoot != nullptr,
            g_killMoveBackRoot != nullptr);
    }

    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto a1 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(14137, 14242) }.address() + 0x7D;
        if (Util::IsCallSite(a1)) {
            // patchsite 14242+0x7D/5, 1.7.104:14242+0x7D/5, 1.5.97:14137+0x7D/5
            KillmoveCheckConditionsHook<1>::func = trampoline.write_call<5>(a1, KillmoveCheckConditionsHook<1>::thunk);
            logger::info("Hooks: installed A1 KillmoveCheckConditionsHook at SkyrimSE.exe+{:X}.", a1 - base);
        } else {
            logger::error("Hooks: A1 KillmoveCheckConditionsHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", a1 - base);
        }

        const auto a2 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(14138, 14243) }.address() + 0x78;
        if (Util::IsCallSite(a2)) {
            // patchsite 14243+0x78/5, 1.7.104:14243+0x78/5, 1.5.97:14138+0x78/5
            KillmoveCheckConditionsHook<2>::func = trampoline.write_call<5>(a2, KillmoveCheckConditionsHook<2>::thunk);
            logger::info("Hooks: installed A2 KillmoveCheckConditionsHook at SkyrimSE.exe+{:X}.", a2 - base);
        } else {
            logger::error("Hooks: A2 KillmoveCheckConditionsHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", a2 - base);
        }

        // V04/V05: VTABLE_Character[6] and VTABLE_PlayerCharacter[6] slot 0x08 (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2215,2231, CommonLibSSE-NG/include/RE/A/ActorState.h:118).
        REL::Relocation<std::uintptr_t> charStateVtbl{ RE::VTABLE_Character[6] };
        DoGetCurrentMaxSpeedsHook<4>::func = charStateVtbl.write_vfunc(0x08, &DoGetCurrentMaxSpeedsHook<4>::thunk);
        logger::info("Hooks: installed V04 Character::DoGetCurrentMaxSpeeds movement commitment hook.");

        REL::Relocation<std::uintptr_t> pcStateVtbl{ RE::VTABLE_PlayerCharacter[6] };
        DoGetCurrentMaxSpeedsHook<5>::func = pcStateVtbl.write_vfunc(0x08, &DoGetCurrentMaxSpeedsHook<5>::thunk);
        logger::info("Hooks: installed V05 PlayerCharacter::DoGetCurrentMaxSpeeds movement commitment hook.");
    }
}
