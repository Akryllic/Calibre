#include "PCH.h"
#include "RangedVolley.h"

#include <atomic>
#include <cfloat>
#include <cstdint>

#include "CombatStyles.h"
#include "CoreForms.h"
#include "GroupVolleyGagMath.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float HOLD_AIM_RETRY_SEC = 0.25f;
    constexpr float HOLD_AIM_TIMESTAMP_SAFETY_SEC = 8.0f;
    constexpr float HOLD_AIM_TIMESTAMP_REWIND_SEC = 4.0f;
    constexpr std::uint64_t MAGE_RANGE_LEASE_MS = 1500u;

    std::atomic_flag g_rangedLock = ATOMIC_FLAG_INIT;
    GroupCombatMath::RangedVolleyTable g_rangedTable{};

    struct ScopedSpinLock
    {
        std::atomic_flag& flag;

        explicit ScopedSpinLock(std::atomic_flag& a_flag) noexcept : flag(a_flag)
        {
            while (flag.test_and_set(std::memory_order_acquire)) {
                flag.wait(true, std::memory_order_relaxed);
            }
        }

        ~ScopedSpinLock() noexcept
        {
            flag.clear(std::memory_order_release);
            flag.notify_one();
        }
    };

    [[nodiscard]] RE::CombatController* ResolveCombatController(const RE::CombatBehaviorThread* a_thread) noexcept
    {
        if (a_thread && a_thread->controller && a_thread->controller->combatController) {
            return a_thread->controller->combatController;
        }
        return RE::CombatBehaviorController::GetCurrentCombatController();
    }

    [[nodiscard]] bool ResolveCombatPair(
        const RE::CombatController* a_ctrl,
        RE::Actor*& a_outAttacker,
        RE::Actor*& a_outTarget) noexcept
    {
        a_outAttacker = nullptr;
        a_outTarget = nullptr;
        if (!a_ctrl) {
            return false;
        }
        const auto attackerPtr = a_ctrl->attackerHandle.get();
        const auto targetPtr = a_ctrl->targetHandle.get();
        a_outAttacker = attackerPtr.get();
        a_outTarget = targetPtr.get();
        if (!a_outAttacker || !a_outTarget || a_outAttacker == a_outTarget || a_outAttacker->IsPlayerRef()) {
            return false;
        }
        if (a_outAttacker->IsDead() || a_outTarget->IsDead()) {
            return false;
        }
        if (CoreForms::IsActorExempt(a_outAttacker) || CoreForms::IsActorExempt(a_outTarget) ||
            CoreForms::IsGroupTicketExempt(a_outAttacker)) {
            return false;
        }
        return true;
    }

    // V14: hooks VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorRangedAttack_[0] slot 0x02 Enter (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1790, CommonLibSSE-NG/include/RE/C/CombatBehaviorTreeNode.h:22).
    struct RangedAttackEnterHook
    {
        static void thunk(RE::CombatBehaviorTreeNode* a_node, RE::CombatBehaviorThread* a_thread)
        {
            if (!a_thread || !Settings::IsActive()) {
                func(a_node, a_thread);
                return;
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.groupCombatEnabled) {
                func(a_node, a_thread);
                return;
            }

            RE::Actor* attacker = nullptr;
            RE::Actor* target = nullptr;
            if (!ResolveCombatPair(ResolveCombatController(a_thread), attacker, target)) {
                func(a_node, a_thread);
                return;
            }

            bool aimGranted = false;
            {
                ScopedSpinLock guard(g_rangedLock);
                aimGranted = g_rangedTable.TryAcquireAim(
                    attacker->GetFormID(),
                    target->GetFormID(),
                    Util::NowMs(),
                    tuning.rangedAimPoolCapacity,
                    tuning.rangedAimTicketCost);
            }

            if (aimGranted) {
                func(a_node, a_thread);
                CombatStyles::SyncActorRingState(attacker, tuning);
                return;
            }

            // CombatBehaviorThread::Update unconditionally runs Exit (which pops 0xC bytes from stack.size) when Enter ascends; reserve 0xC in place when capacity exists to avoid starting a bow draw or mixing CRT malloc with Skyrim's allocator.
            constexpr auto kFrameBytes = static_cast<std::uint32_t>(sizeof(RE::CombatBehaviorRangedAttack));
            if (a_thread->stack.buffer && (a_thread->stack.size + kFrameBytes) <= a_thread->stack.bufferSize) {
                const std::uint32_t offset = a_thread->stack.size;
                a_thread->stack.size = offset + kFrameBytes;
                auto* ra = reinterpret_cast<RE::CombatBehaviorRangedAttack*>(a_thread->stack.buffer + offset);
                ra->timer00.aiTimer = 0.0f;
                ra->timer00.timer = 0.0f;
                ra->timeStamp08.timeStamp = -FLT_MAX;
            } else {
                func(a_node, a_thread);
            }

            a_thread->SetFailed(true);
            a_thread->Ascend();
            CombatStyles::SyncActorRingState(attacker, tuning);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V15: hooks VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorRangedAttack_[0] slot 0x03 Exit (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1790, CommonLibSSE-NG/include/RE/C/CombatBehaviorTreeNode.h:23).
    struct RangedAttackExitHook
    {
        static void thunk(RE::CombatBehaviorTreeNode* a_node, RE::CombatBehaviorThread* a_thread)
        {
            RE::Actor* attacker = nullptr;
            if (const auto* ctrl = ResolveCombatController(a_thread)) {
                if (const auto ptr = ctrl->attackerHandle.get()) {
                    attacker = ptr.get();
                }
            }
            if (attacker) {
                {
                    ScopedSpinLock guard(g_rangedLock);
                    g_rangedTable.OnNodeExit(attacker->GetFormID(), Util::NowMs());
                }
                CombatStyles::SyncActorRingState(attacker, Settings::Snapshot());
            }
            func(a_node, a_thread);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V16: hooks VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorRangedAttack_[0] slot 0x04 Update (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1790, CommonLibSSE-NG/include/RE/C/CombatBehaviorRangedAttack.h:11-14).
    struct RangedAttackUpdateHook
    {
        static void thunk(RE::CombatBehaviorTreeNode* a_node, RE::CombatBehaviorThread* a_thread)
        {
            if (!a_thread || !Settings::IsActive()) {
                func(a_node, a_thread);
                return;
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.groupCombatEnabled) {
                func(a_node, a_thread);
                return;
            }

            RE::Actor* attacker = nullptr;
            RE::Actor* target = nullptr;
            if (!ResolveCombatPair(ResolveCombatController(a_thread), attacker, target)) {
                func(a_node, a_thread);
                return;
            }

            constexpr auto kFrameBytes = static_cast<std::uint32_t>(sizeof(RE::CombatBehaviorRangedAttack));
            if (!a_thread->stack.buffer || (a_thread->stackPos + kFrameBytes) > a_thread->stack.size) {
                func(a_node, a_thread);
                return;
            }

            if (const auto* state = attacker->AsActorState()) {
                const auto atk = state->GetAttackState();
                if (atk == RE::ATTACK_STATE_ENUM::kNone || atk == RE::ATTACK_STATE_ENUM::kBowFollowThrough) {
                    func(a_node, a_thread);
                    return;
                }
            }

            auto& ra = a_thread->GetCurrentStackObject<RE::CombatBehaviorRangedAttack>();
            if (ra.timer00.timer > 0.0f) {
                const float aiNow = RE::AITimer::QTimer();
                if ((aiNow - ra.timer00.aiTimer) > ra.timer00.timer) {
                    bool fireGranted = false;
                    {
                        ScopedSpinLock guard(g_rangedLock);
                        fireGranted = g_rangedTable.TryAcquireRange(
                            attacker->GetFormID(),
                            target->GetFormID(),
                            target->IsOnMount(),
                            Util::NowMs(),
                            tuning.rangedFirePoolCapacity,
                            tuning.rangedFireTicketCost,
                            Util::SecToMs(tuning.rangedVolleyRotateSec));
                    }

                    if (!fireGranted) {
                        // Refreshing timer00 to 0.25 s matches Skyrim's native aim-hold retry loop without animation stalls (CommonLibSSE-NG/include/RE/A/AITimer.h:9-11).
                        ra.timer00.aiTimer = aiNow;
                        ra.timer00.timer = HOLD_AIM_RETRY_SEC;
                        if (ra.timeStamp08.timeStamp > -1.0e+30f &&
                            (aiNow - ra.timeStamp08.timeStamp) > HOLD_AIM_TIMESTAMP_SAFETY_SEC) {
                            ra.timeStamp08.timeStamp = aiNow - HOLD_AIM_TIMESTAMP_REWIND_SEC;
                        }
                        CombatStyles::SyncActorRingState(attacker, tuning);
                        func(a_node, a_thread);
                        return;
                    }
                    CombatStyles::SyncActorRingState(attacker, tuning);
                }
            }

            func(a_node, a_thread);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // V17: hooks VTABLE_CombatMagicCasterOffensive[0] slot 0x06 CheckStartCast (43959/45351), which checks the +0x28 AITimer named stopCastTimer in CommonLib (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:3085, CommonLibSSE-NG/include/RE/C/CombatMagicCasterOffensive.h:21,30).
    struct OffensiveMagicCheckStartCastHook
    {
        static bool thunk(RE::CombatMagicCasterOffensive* a_this, RE::CombatController* a_combatController)
        {
            if (!func(a_this, a_combatController)) {
                return false;
            }
            if (!a_this || !Settings::IsActive()) {
                return true;
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.groupCombatEnabled) {
                return true;
            }

            RE::Actor* attacker = nullptr;
            RE::Actor* target = nullptr;
            if (!ResolveCombatPair(a_combatController, attacker, target)) {
                return true;
            }

            bool fireGranted = false;
            {
                ScopedSpinLock guard(g_rangedLock);
                fireGranted = g_rangedTable.TryAcquireRange(
                    attacker->GetFormID(),
                    target->GetFormID(),
                    target->IsOnMount(),
                    Util::NowMs(),
                    tuning.rangedFirePoolCapacity,
                    tuning.rangedFireTicketCost,
                    Util::SecToMs(tuning.rangedVolleyRotateSec),
                    MAGE_RANGE_LEASE_MS);
            }

            if (!fireGranted) {
                // CheckStartCast (43959/45351) tests +0x28/+0x2C (CommonLib's stopCastTimer field) against AITimer::QTimer() across SE and AE.
                a_this->stopCastTimer.aiTimer = RE::AITimer::QTimer();
                a_this->stopCastTimer.timer = HOLD_AIM_RETRY_SEC;
                CombatStyles::SyncActorRingState(attacker, tuning);
                return false;
            }

            CombatStyles::SyncActorRingState(attacker, tuning);
            return true;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace RangedVolley
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> rangedVtbl{
            RE::VTABLE_CombatBehaviorTreeNodeObject_CombatBehaviorRangedAttack_[0]
        };
        RangedAttackEnterHook::func = rangedVtbl.write_vfunc(0x02, &RangedAttackEnterHook::thunk);
        RangedAttackExitHook::func = rangedVtbl.write_vfunc(0x03, &RangedAttackExitHook::thunk);
        RangedAttackUpdateHook::func = rangedVtbl.write_vfunc(0x04, &RangedAttackUpdateHook::thunk);
        logger::info("Hooks: installed V14..V16 CombatBehaviorRangedAttack Enter/Exit/Update volley hooks.");

        REL::Relocation<std::uintptr_t> magicVtbl{ RE::VTABLE_CombatMagicCasterOffensive[0] };
        OffensiveMagicCheckStartCastHook::func =
            magicVtbl.write_vfunc(0x06, &OffensiveMagicCheckStartCastHook::thunk);
        logger::info("Hooks: installed V17 CombatMagicCasterOffensive::CheckStartCast volley hook.");
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_rangedLock);
        g_rangedTable.Reset();
    }

    void OnActorInterruptedId(RE::FormID a_actorID) noexcept
    {
        if (a_actorID == 0u) {
            return;
        }
        ScopedSpinLock guard(g_rangedLock);
        (void)g_rangedTable.RevokeActor(a_actorID);
    }

    void OnActorInterrupted(RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return;
        }
        bool revoked = false;
        {
            ScopedSpinLock guard(g_rangedLock);
            revoked = g_rangedTable.RevokeActor(a_actor->GetFormID());
        }
        if (revoked) {
            CombatStyles::SyncActorRingState(a_actor, Settings::Snapshot());
        }
    }

    bool HasAimTicket(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        ScopedSpinLock guard(g_rangedLock);
        return g_rangedTable.HasAimTicket(a_actor->GetFormID(), Util::NowMs());
    }

    bool HasRangeTicket(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        ScopedSpinLock guard(g_rangedLock);
        return g_rangedTable.HasRangeTicket(a_actor->GetFormID(), Util::NowMs());
    }

    bool IsActivelyShooting(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        ScopedSpinLock guard(g_rangedLock);
        return g_rangedTable.IsActivelyShooting(a_actor->GetFormID(), Util::NowMs());
    }

    std::uint32_t ActiveAimerCount(const RE::Actor* a_target) noexcept
    {
        if (!a_target) {
            return 0u;
        }
        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_rangedLock);
        g_rangedTable.ReapExpired(nowMs);
        return g_rangedTable.ActiveAimerCount(a_target->GetFormID(), nowMs);
    }

    std::int32_t ActiveRangePoolUsed(const RE::Actor* a_target) noexcept
    {
        if (!a_target) {
            return 0;
        }
        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_rangedLock);
        g_rangedTable.ReapExpired(nowMs);
        return g_rangedTable.ActiveRangeUsed(a_target->GetFormID(), nowMs);
    }
}
