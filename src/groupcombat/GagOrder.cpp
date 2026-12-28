#include "PCH.h"
#include "GagOrder.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <optional>

#include "CombatStyles.h"
#include "CoreForms.h"
#include "GagOrderMath.h"
#include "RangedVolley.h"
#include "Settings.h"
#include "TicketArbiter.h"
#include "Util.h"
#include "logger.h"

namespace
{
    static_assert(sizeof(RE::DetectionState) == 0x48);
    static_assert(static_cast<std::int32_t>(RE::DETECTION_PRIORITY::kNormal) == 3);

    std::atomic_flag g_gagLock = ATOMIC_FLAG_INIT;
    GroupCombatMath::GagOrderTable g_gagTable{};
    // Fast idle short-circuit counter so TickFromRegenHook exits on one relaxed load when zero sentry alarms are pending.
    std::atomic<std::uint32_t> g_pendingCount{ 0 };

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

    [[nodiscard]] bool GroupAlreadyKnowsTarget(
        RE::CombatGroup* a_group,
        RE::Actor* a_target,
        bool a_callerHoldsGroupLock) noexcept
    {
        if (!a_group || !a_target) {
            return false;
        }
        std::optional<RE::BSReadLockGuard> readGuard;
        if (!a_callerHoldsGroupLock) {
            readGuard.emplace(a_group->lock);
        }

        const auto targetHandle = a_target->GetHandle();
        constexpr std::size_t kMaxGroupTargets = 64u;
        std::size_t inspected = 0u;
        for (const auto& ct : a_group->targets) {
            if (++inspected > kMaxGroupTargets) {
                break;
            }
            if (ct.targetHandle == targetHandle) {
                if (ct.flags.any(RE::CombatTarget::Flags::kTargetKnown) || ct.detectLevel > 0) {
                    return true;
                }
                break;
            }
        }
        return false;
    }

    // Buffers initial single-sentry squad alarm propagation while the player is sneaking unless the group already knows the target.
    [[nodiscard]] bool ShouldSuppressSquadDetection(
        RE::CombatGroup* a_group,
        RE::Actor* a_sentry,
        RE::Actor* a_target,
        const RE::DetectionState* a_state,
        bool a_callerHoldsGroupLock) noexcept
    {
        if (!a_group || !a_sentry || !a_target || !a_state || !Settings::IsActive()) {
            return false;
        }
        if (a_state->level <= 0 || !a_target->IsPlayerRef()) {
            return false;
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.groupCombatEnabled || !tuning.stealthAlarmDelayEnabled ||
            tuning.stealthAlarmDelaySec <= 0.0f) {
            return false;
        }

        // Unconditionally require the player to be sneaking on both V18 and D3 so standing combat alerts never buffer.
        const auto* targetState = a_target->AsActorState();
        if (!targetState || !targetState->IsSneaking()) {
            return false;
        }

        if (a_sentry->IsDead() || CoreForms::IsActorExempt(a_sentry) || CoreForms::IsActorExempt(a_target) ||
            CoreForms::IsGagOrderExempt(a_sentry)) {
            return false;
        }

        if (const auto* actorState = a_sentry->AsActorState(); actorState && actorState->IsStaggered()) {
            return true;
        }

        const std::uint64_t nowMs = Util::NowMs();
        bool alreadyPending = false;
        if (g_pendingCount.load(std::memory_order_relaxed) != 0u) {
            ScopedSpinLock guard(g_gagLock);
            alreadyPending = g_gagTable.HasPendingForSentry(
                a_group->groupID,
                a_sentry->GetFormID(),
                a_target->GetFormID(),
                nowMs);
        }

        // Gate new alarm buffers strictly to pre-combat stealth detections so Actor::StartCombat transitions pass straight through.
        if (!alreadyPending) {
            if (a_sentry->IsInCombat() || a_sentry->GetActorRuntimeData().combatController != nullptr) {
                return false;
            }
        }

        const bool groupKnows = GroupAlreadyKnowsTarget(a_group, a_target, a_callerHoldsGroupLock);
        const std::uint64_t delayMs = Util::SecToMs(tuning.stealthAlarmDelaySec);

        ScopedSpinLock guard(g_gagLock);
        GroupCombatMath::GagOrderEntry* slot = nullptr;
        const auto action = g_gagTable.EvaluateDetection(
            a_group->groupID,
            a_sentry->GetFormID(),
            a_target->GetFormID(),
            a_state->level,
            groupKnows,
            nowMs,
            delayMs,
            &slot);

        if (action == GroupCombatMath::GagInterceptAction::kBuffered && slot != nullptr) {
            slot->sentryHandle = a_sentry->GetHandle();
            slot->targetHandle = a_target->GetHandle();
            // D3 passes a stack-allocated DetectionState ([RSP+0x50]) and destroys it on return, so copy the 0x48-byte snapshot by value and pin _refCount (+0x08).
            std::memcpy(slot->detectionSnapshot.data(), a_state, sizeof(RE::DetectionState));
            const std::uint32_t pinnedRefCount = 0x100u;
            std::memcpy(slot->detectionSnapshot.data() + 0x08, std::addressof(pinnedRefCount), sizeof(pinnedRefCount));
            if (!alreadyPending) {
                logger::info(
                    "StealthAlarmDelay: buffered sentry 0x{:08X} squad alarm for {:.2f}s.",
                    a_sentry->GetFormID(),
                    tuning.stealthAlarmDelaySec);
            }
        }

        g_pendingCount.store(g_gagTable.PendingCount(), std::memory_order_release);
        return action == GroupCombatMath::GagInterceptAction::kBuffered;
    }

    // V18: hooks VTABLE_CombatGroupDetectionListener[0] slot 0x02 returning RE::DETECTION_PRIORITY (0..5) for ActorKnowledge::AddListener and UpdateListeners (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2865, CommonLibSSE-NG/include/RE/D/DetectionPriorities.h:5-13, CommonLibSSE-NG/include/RE/A/ActorKnowledge.h:65-70).
    struct GroupDetectionListenerHook
    {
        static std::int32_t thunk(RE::CombatGroupDetectionListener* a_this, RE::ActorKnowledge* a_knowledge)
        {
            if (a_this && a_knowledge && a_this->unk10 != nullptr) {
                auto* group = static_cast<RE::CombatGroup*>(a_this->unk10);
                const auto sentryPtr = a_knowledge->owner.get();
                const auto targetPtr = a_knowledge->target.get();
                const auto* state = a_knowledge->detectionState.get();
                if (ShouldSuppressSquadDetection(group, sentryPtr.get(), targetPtr.get(), state, false)) {
                    return static_cast<std::int32_t>(RE::DETECTION_PRIORITY::kNormal);
                }
            }
            return std::clamp(func(a_this, a_knowledge), 0, 5);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // D3: wraps CombatGroup::UpdateTargetFromDetection (43501/44725) inside CombatGroup::Update (CommonLibSSE-NG/include/RE/C/CombatGroup.h:74-79).
    struct GroupUpdateTargetDetectionHook
    {
        static std::int32_t thunk(
            RE::CombatGroup* a_group,
            RE::Actor* a_member,
            RE::Actor* a_target,
            RE::DetectionState* a_state)
        {
            if (ShouldSuppressSquadDetection(a_group, a_member, a_target, a_state, true)) {
                return 0;
            }
            return func(a_group, a_member, a_target, a_state);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // Revokes Group Combat tickets and cancels pending Stealth Alarm Delay alarms immediately when an actor dies (CommonLibSSE-NG/include/RE/T/TESDeathEvent.h:12-18).
    class GroupCombatDeathSink final : public RE::BSTEventSink<RE::TESDeathEvent>
    {
    public:
        static GroupCombatDeathSink* GetSingleton() noexcept
        {
            static GroupCombatDeathSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESDeathEvent* a_event,
            RE::BSTEventSource<RE::TESDeathEvent>*) override
        {
            // Cancels pending Stealth Alarm Delay alarms, revokes tickets, and removes Overdose spell on player death.
            if (a_event && a_event->actorDying) {
                if (auto* dying = a_event->actorDying->As<RE::Actor>()) {
                    if (dying->IsPlayerRef()) {
                        CoreForms::QueueToxicityOverdoseSpellTeardown();
                    }
                    GagOrder::OnSentryNeutralized(dying);
                    TicketArbiter::OnActorInterrupted(dying);
                    RangedVolley::OnActorInterrupted(dying);
                    CombatStyles::ClearActorRingState(dying);
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

namespace GagOrder
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> listenerVtbl{ RE::VTABLE_CombatGroupDetectionListener[0] };
        GroupDetectionListenerHook::func =
            listenerVtbl.write_vfunc(0x02, &GroupDetectionListenerHook::thunk);
        logger::info("Hooks: installed V18 CombatGroupDetectionListener slot 0x02 Stealth Alarm Delay hook.");

        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();
        const auto d3 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(43572, 44804) }.address() + 0x143;
        if (Util::IsCallSite(d3)) {
            // patchsite 44804+0x143/5, 1.7.104:44804+0x143/5, 1.5.97:43572+0x143/5
            GroupUpdateTargetDetectionHook::func =
                trampoline.write_call<5>(d3, GroupUpdateTargetDetectionHook::thunk);
            logger::info("Hooks: installed D3 GroupUpdateTargetDetectionHook at SkyrimSE.exe+{:X}.", d3 - base);
        } else {
            logger::error(
                "Hooks: D3 GroupUpdateTargetDetectionHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.",
                d3 - base);
        }
    }

    void RegisterSinks()
    {
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESDeathEvent>(GroupCombatDeathSink::GetSingleton());
        }
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_gagLock);
        g_gagTable.Reset();
        g_pendingCount.store(0u, std::memory_order_release);
    }

    void OnSentryNeutralizedId(RE::FormID a_sentryID) noexcept
    {
        if (a_sentryID == 0u || g_pendingCount.load(std::memory_order_relaxed) == 0u) {
            return;
        }
        ScopedSpinLock guard(g_gagLock);
        if (g_gagTable.NeutralizeSentry(a_sentryID)) {
            g_pendingCount.store(g_gagTable.PendingCount(), std::memory_order_release);
            logger::info("StealthAlarmDelay: canceled buffered alarm for neutralized sentry 0x{:08X}.", a_sentryID);
        }
    }

    void OnSentryNeutralized(RE::Actor* a_sentry) noexcept
    {
        if (!a_sentry) {
            return;
        }
        OnSentryNeutralizedId(a_sentry->GetFormID());
    }

    void TickFromRegenHook(RE::Actor* a_actor) noexcept
    {
        if (g_pendingCount.load(std::memory_order_relaxed) == 0u || !a_actor || !a_actor->IsPlayerRef()) {
            return;
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.groupCombatEnabled || !tuning.stealthAlarmDelayEnabled) {
            ResetTransientState();
            return;
        }

        const auto* playerState = a_actor->AsActorState();
        const bool playerSneaking = playerState && playerState->IsSneaking();

        std::array<GroupCombatMath::GagOrderEntry, GroupCombatMath::MAX_GAG_SLOTS> toFlush{};
        std::size_t flushCount = 0u;
        {
            ScopedSpinLock guard(g_gagLock);
            const std::uint64_t nowMs = Util::NowMs();
            flushCount = playerSneaking
                             ? g_gagTable.PopExpired(nowMs, toFlush)
                             : g_gagTable.PopAll(nowMs, toFlush);
            g_pendingCount.store(g_gagTable.PendingCount(), std::memory_order_release);
        }

        if (flushCount > 0u) {
            logger::info(
                "StealthAlarmDelay: flushed {} pending alarm(s) ({}).",
                flushCount,
                playerSneaking ? "timer expired" : "player exited stealth");
        }

        for (std::size_t i = 0u; i < flushCount; ++i) {
            auto& entry = toFlush[i];
            const auto sentryPtr = entry.sentryHandle.get();
            const auto targetPtr = entry.targetHandle.get();
            auto* sentry = sentryPtr.get();
            auto* target = targetPtr.get();
            if (!sentry || !target || sentry->IsDead() || target->IsDead() || !sentry->Is3DLoaded()) {
                continue;
            }
            if (const auto* st = sentry->AsActorState(); st && st->IsStaggered()) {
                continue;
            }
            auto* group = sentry->GetCombatGroup();
            if (!group || group->groupID != entry.groupID) {
                continue;
            }

            auto* stateSnap = reinterpret_cast<RE::DetectionState*>(entry.detectionSnapshot.data());
            const std::int32_t liveLevel = sentry->RequestDetectionLevel(target);
            if (liveLevel > stateSnap->level) {
                stateSnap->level = liveLevel;
            }
            if (stateSnap->level <= 0) {
                continue;
            }

            RE::BSWriteLockGuard groupGuard{ group->lock };
            (void)group->UpdateTargetFromDetection(sentry, target, stateSnap);
        }
    }

    std::uint32_t PendingAlarmCount() noexcept
    {
        return g_pendingCount.load(std::memory_order_acquire);
    }

    float PendingSecondsForActor(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor || g_pendingCount.load(std::memory_order_acquire) == 0u) {
            return 0.0f;
        }
        ScopedSpinLock guard(g_gagLock);
        return g_gagTable.PendingSecondsForActor(a_actor->GetFormID(), Util::NowMs());
    }
}
