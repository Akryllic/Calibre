#include "PCH.h"
#include "TicketArbiter.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "ActorScope.h"
#include "CombatStyles.h"
#include "CoreForms.h"
#include "GroupCombatMath.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float CLOSE_CONTACT_BYPASS_DIST = 112.0f;
    constexpr float PLAYER_SEIZURE_SCAN_RADIUS = 300.0f;
    constexpr float PLAYER_SEIZURE_COS_HALF_ARC = 0.34202014f;
    constexpr std::size_t MAX_HIGH_ACTOR_SCAN = 256u;

    std::atomic_flag g_meleeLock = ATOMIC_FLAG_INIT;
    GroupCombatMath::MeleeTicketTable g_meleeTable{};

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

    [[nodiscard]] GroupCombatMath::MeleeArchetype ClassifyActorArchetype(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return GroupCombatMath::MeleeArchetype::kStandard;
        }
        if (CoreForms::IsGroupHeavyTicketCost(a_actor) || ActorScope::IsBossTier(a_actor)) {
            return GroupCombatMath::MeleeArchetype::kHeavyBrute;
        }
        if (CoreForms::IsGroupPackSwarm(a_actor)) {
            return GroupCombatMath::MeleeArchetype::kPackSwarm;
        }

        if (const auto* race = a_actor->GetRace()) {
            const auto size = race->data.raceSize.get();
            if ((size == RE::RACE_SIZE::kLarge || size == RE::RACE_SIZE::kExtraLarge) && race->data.baseMass >= 2.5f) {
                return GroupCombatMath::MeleeArchetype::kHeavyBrute;
            }
        }
        return GroupCombatMath::MeleeArchetype::kStandard;
    }

    [[nodiscard]] bool IsPlayerLockedOutForMelee(const RE::Actor* a_player) noexcept
    {
        if (!a_player) {
            return false;
        }
        if (a_player->IsInKillMove() || a_player->IsInRagdollState()) {
            return true;
        }
        if (const auto* state = a_player->AsActorState()) {
            if (state->GetKnockState() != RE::KNOCK_STATE_ENUM::kNormal) {
                return true;
            }
        }
        return false;
    }

    // Projects the attacker torso through the active camera matrix to reject off-camera melee cheap shots (ersh1/TrueDirectionalMovement/src/Offsets.h:15-16, ersh1/TrueDirectionalMovement/src/Widgets/TargetLockReticle.cpp:104).
    [[nodiscard]] bool IsAttackerInPlayerCameraFrame(const RE::Actor* a_player, const RE::Actor* a_attacker, float a_distUnits) noexcept
    {
        if (!a_player || !a_attacker) {
            return true;
        }
        if (a_distUnits <= CLOSE_CONTACT_BYPASS_DIST) {
            return true;
        }

        if (!REL::Module::IsVR()) {
            static const auto* s_worldToCam =
                reinterpret_cast<const float(*)[4]>(RELOCATION_ID(519579, 406126).address());
            static const auto* s_viewPort =
                reinterpret_cast<const RE::NiRect<float>*>(RELOCATION_ID(519618, 406160).address());
            if (s_worldToCam && s_viewPort && (s_viewPort->GetWidth() > 0.0f)) {
                const RE::NiPoint3 torsoWorld = a_attacker->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 64.0f };
                float sx = 0.5f;
                float sy = 0.5f;
                float sz = 1.0f;
                const bool inFront = RE::NiCamera::WorldPtToScreenPt3(
                    s_worldToCam,
                    *s_viewPort,
                    torsoWorld,
                    sx,
                    sy,
                    sz,
                    1.0e-5f);
                if (inFront && sz > 0.0f && sx >= -0.15f && sx <= 1.15f && sy >= -0.15f && sy <= 1.15f) {
                    return true;
                }
                return false;
            }
        }

        const float yaw = a_player->GetAngleZ();
        const float fwdX = std::sin(yaw);
        const float fwdY = std::cos(yaw);
        const auto pPos = a_player->GetPosition();
        const auto aPos = a_attacker->GetPosition();
        const float dx = aPos.x - pPos.x;
        const float dy = aPos.y - pPos.y;
        const float len = std::hypot(dx, dy);
        if (len <= 1.0e-3f) {
            return true;
        }
        const float dot = (fwdX * dx + fwdY * dy) / len;
        return dot >= -0.173648f;
    }

    [[nodiscard]] RE::Actor* FindPlayerImmediateMeleeTarget(RE::Actor* a_player) noexcept
    {
        if (!a_player) {
            return nullptr;
        }
        if (auto* cross = RE::CrosshairPickData::GetSingleton()) {
            const auto targetHandle = cross->GetActiveTarget();
            if (const auto refPtr = targetHandle.get()) {
                if (auto* actor = refPtr->As<RE::Actor>()) {
                    if (actor != a_player && !actor->IsDead() && actor->IsHostileToActor(a_player) &&
                        actor->GetPosition().GetDistance(a_player->GetPosition()) <= PLAYER_SEIZURE_SCAN_RADIUS) {
                        return actor;
                    }
                }
            }
        }

        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) {
            return nullptr;
        }

        const auto origin = a_player->GetPosition();
        const float yaw = a_player->GetAngleZ();
        const float fwdX = std::sin(yaw);
        const float fwdY = std::cos(yaw);
        const float maxDistSq = PLAYER_SEIZURE_SCAN_RADIUS * PLAYER_SEIZURE_SCAN_RADIUS;

        RE::Actor* best = nullptr;
        float bestDistSq = maxDistSq;
        std::size_t scanned = 0u;
        for (auto& handle : lists->highActorHandles) {
            if (++scanned > MAX_HIGH_ACTOR_SCAN) {
                break;
            }
            auto candPtr = handle.get();
            auto* cand = candPtr.get();
            if (!cand || cand == a_player || cand->IsDead() || cand->IsDisabled() || !cand->Is3DLoaded()) {
                continue;
            }
            if (!cand->IsHostileToActor(a_player) || ActorScope::IsPlayerAllyOrSummon(cand)) {
                continue;
            }
            const auto pos = cand->GetPosition();
            const float distSq = pos.GetSquaredDistance(origin);
            if (distSq > bestDistSq) {
                continue;
            }
            const float dx = pos.x - origin.x;
            const float dy = pos.y - origin.y;
            const float xyLen = std::hypot(dx, dy);
            if (xyLen > 1.0e-3f) {
                const float dot = (fwdX * dx + fwdY * dy) / xyLen;
                if (dot < PLAYER_SEIZURE_COS_HALF_ARC) {
                    continue;
                }
            }
            bestDistSq = distSq;
            best = cand;
        }
        return best;
    }

    using StartAttackFn = bool (*)(RE::CombatBehaviorContextMelee*);

    [[nodiscard]] bool EvaluateMeleeStartAttack(RE::CombatBehaviorContextMelee* a_ctx, StartAttackFn a_orig)
    {
        if (!a_ctx || !Settings::IsActive()) {
            return a_orig(a_ctx);
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.groupCombatEnabled) {
            return a_orig(a_ctx);
        }

        // attackerHandle (+0x28) and targetHandle (+0x2C) stay at identical offsets across SE and AE (CommonLibSSE-NG/include/RE/C/CombatController.h:74-75).
        auto* ctrl = RE::CombatBehaviorController::GetCurrentCombatController();
        if (!ctrl) {
            return a_orig(a_ctx);
        }
        const auto attackerPtr = ctrl->attackerHandle.get();
        const auto targetPtr = ctrl->targetHandle.get();
        auto* attacker = attackerPtr.get();
        auto* target = targetPtr.get();

        if (!attacker || !target || attacker == target || attacker->IsPlayerRef() ||
            attacker->IsDead() || target->IsDead()) {
            return a_orig(a_ctx);
        }
        if (CoreForms::IsActorExempt(attacker) || CoreForms::IsActorExempt(target) ||
            CoreForms::IsGroupTicketExempt(attacker)) {
            return a_orig(a_ctx);
        }

        const auto targetPos = target->GetPosition();
        const auto attackerPos = attacker->GetPosition();
        const float distUnits = attackerPos.GetDistance(targetPos);
        const float targetYaw = target->GetAngleZ();
        const bool isRear = GroupCombatMath::IsInRearBlindWedge(
            std::sin(targetYaw),
            std::cos(targetYaw),
            attackerPos.x - targetPos.x,
            attackerPos.y - targetPos.y);

        GroupCombatMath::MeleeRequestParams req{};
        req.attackerID = attacker->GetFormID();
        req.targetID = target->GetFormID();
        req.targetIsPlayer = target->IsPlayerRef();
        req.targetIsMounted = target->IsOnMount();
        req.targetLockedOut = req.targetIsPlayer && IsPlayerLockedOutForMelee(target);
        req.inCameraFrame = !req.targetIsPlayer || IsAttackerInPlayerCameraFrame(target, attacker, distUnits);
        req.isRearFlanker = isRear;
        req.archetype = ClassifyActorArchetype(attacker);
        req.avgCostOverride = CoreForms::GetCombatTicketCostOverride(attacker);
        req.distanceUnits = distUnits;
        req.nowMs = Util::NowMs();
        req.leaseDurationMs = GroupCombatMath::DEFAULT_MELEE_LEASE_MS;
        req.footPoolCapacity = tuning.meleePoolCapacity;
        req.mountedPoolCapacity = tuning.mountedMeleePoolCapacity;
        req.frontCost = tuning.frontMeleeTicketCost;
        req.backCost = tuning.backMeleeTicketCost;
        req.packSwarmCost = tuning.packSwarmTicketCost;
        req.heavyBruteCost = tuning.heavyBruteTicketCost;
        req.offScreenGate = tuning.offScreenMeleeGate;

        bool granted = false;
        {
            ScopedSpinLock guard(g_meleeLock);
            granted = g_meleeTable.TryAcquire(req);
        }

        if (!granted) {
            CombatStyles::SyncActorRingState(attacker, tuning);
            return false;
        }

        const bool started = a_orig(a_ctx);
        if (!started) {
            ScopedSpinLock guard(g_meleeLock);
            (void)g_meleeTable.RevokeActor(req.attackerID, req.nowMs);
        }
        CombatStyles::SyncActorRingState(attacker, tuning);
        return started;
    }

    // D1: wraps CombatBehaviorContextMelee::StartAttack (48139/49170) inside close-melee attack node (CommonLibSSE-NG/include/RE/C/CombatBehaviorContextMelee.h:43).
    struct MeleeStartAttackHookD1
    {
        static bool thunk(RE::CombatBehaviorContextMelee* a_this)
        {
            return EvaluateMeleeStartAttack(a_this, func.get());
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // D2: wraps CombatBehaviorContextMelee::StartAttack (48139/49170) inside moving/flanking melee attack node (CommonLibSSE-NG/include/RE/C/CombatBehaviorContextMelee.h:43).
    struct MeleeStartAttackHookD2
    {
        static bool thunk(RE::CombatBehaviorContextMelee* a_this)
        {
            return EvaluateMeleeStartAttack(a_this, func.get());
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace TicketArbiter
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto d1 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(46638, 47841) }.address() +
                        REL::Relocate(0x160, 0x144);
        if (Util::IsCallSite(d1)) {
            // patchsite 47841+0x144/5, 1.7.104:47841+0x144/5, 1.5.97:46638+0x160/5
            MeleeStartAttackHookD1::func = trampoline.write_call<5>(d1, MeleeStartAttackHookD1::thunk);
            logger::info("Hooks: installed D1 MeleeStartAttackHookD1 at SkyrimSE.exe+{:X}.", d1 - base);
        } else {
            logger::error("Hooks: D1 MeleeStartAttackHookD1 failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", d1 - base);
        }

        const auto d2 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(48147, 49178) }.address() +
                        REL::Relocate(0x164, 0x148);
        if (Util::IsCallSite(d2)) {
            // patchsite 49178+0x148/5, 1.7.104:49178+0x148/5, 1.5.97:48147+0x164/5
            MeleeStartAttackHookD2::func = trampoline.write_call<5>(d2, MeleeStartAttackHookD2::thunk);
            logger::info("Hooks: installed D2 MeleeStartAttackHookD2 at SkyrimSE.exe+{:X}.", d2 - base);
        } else {
            logger::error("Hooks: D2 MeleeStartAttackHookD2 failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", d2 - base);
        }
    }

    void LoadForms()
    {
        // Pack-swarm and heavy-brute race lists are resolved from Calibre.esp FormLists in CoreForms::Resolve().
        logger::info("TicketArbiter: using Calibre.esp FormLists and race size/mass fallback for melee archetypes.");
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_meleeLock);
        g_meleeTable.Reset();
    }

    void OnActorInterruptedId(RE::FormID a_actorID) noexcept
    {
        if (a_actorID == 0u) {
            return;
        }
        ScopedSpinLock guard(g_meleeLock);
        (void)g_meleeTable.RevokeActor(a_actorID, Util::NowMs());
    }

    void OnActorInterrupted(RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return;
        }
        bool revoked = false;
        {
            ScopedSpinLock guard(g_meleeLock);
            revoked = g_meleeTable.RevokeActor(a_actor->GetFormID(), Util::NowMs());
        }
        if (revoked) {
            CombatStyles::SyncActorRingState(a_actor, Settings::Snapshot());
        }
    }

    void OnPlayerOffensiveSwing(RE::Actor* a_player) noexcept
    {
        if (!a_player || !a_player->IsPlayerRef()) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.groupCombatEnabled || tuning.playerSeizureSec <= 0.0f) {
            return;
        }
        auto* target = FindPlayerImmediateMeleeTarget(a_player);
        if (!target) {
            return;
        }
        const std::uint64_t durMs = Util::SecToMs(tuning.playerSeizureSec);
        ScopedSpinLock guard(g_meleeLock);
        g_meleeTable.RecordPlayerSeizure(target->GetFormID(), Util::NowMs(), durMs);
    }

    void OnCombatHit(RE::Actor* a_target, RE::HitData* a_hitData) noexcept
    {
        if (!a_target || !a_hitData || a_hitData->flags.any(RE::HitData::Flag::kPredictDamage)) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.groupCombatEnabled) {
            return;
        }

        const auto aggressorPtr = a_hitData->aggressor.get();
        auto* aggressor = aggressorPtr.get();
        if (!aggressor || aggressor == a_target) {
            return;
        }

        const std::uint64_t nowMs = Util::NowMs();

        // Parrying a melee attacker immediately revokes that attacker's active melee ticket.
        if (a_hitData->flags.any(RE::HitData::Flag::kBlocked) &&
            a_hitData->flags.any(RE::HitData::Flag::kMeleeAttack) &&
            !aggressor->IsPlayerRef()) {
            bool revoked = false;
            {
                ScopedSpinLock guard(g_meleeLock);
                revoked = g_meleeTable.RevokeActor(aggressor->GetFormID(), nowMs);
            }
            if (revoked) {
                CombatStyles::SyncActorRingState(aggressor, tuning);
            }
        }

        // Player strikes seize target priority for 1.25 s and spike unticketed circlers for 5.0 s cleave retaliation.
        if (aggressor->IsPlayerRef() && !a_target->IsPlayerRef() && !a_target->IsDead()) {
            const std::uint64_t seizureMs = Util::SecToMs(tuning.playerSeizureSec);
            const std::uint64_t cleaveMs = Util::SecToMs(tuning.cleaveRetaliationSec);
            ScopedSpinLock guard(g_meleeLock);
            if (seizureMs > 0u) {
                g_meleeTable.RecordPlayerSeizure(a_target->GetFormID(), nowMs, seizureMs);
            }
            if (cleaveMs > 0u && !CoreForms::IsActorExempt(a_target) && !CoreForms::IsGroupTicketExempt(a_target)) {
                g_meleeTable.RecordCleaveHit(a_target->GetFormID(), aggressor->GetFormID(), nowMs, cleaveMs);
            }
        }
    }

    bool HasMeleeTicket(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        ScopedSpinLock guard(g_meleeLock);
        return g_meleeTable.HasActiveLease(a_actor->GetFormID(), Util::NowMs());
    }

    std::int32_t ActiveMeleePoolUsed(const RE::Actor* a_target) noexcept
    {
        if (!a_target) {
            return 0;
        }
        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_meleeLock);
        g_meleeTable.ReapExpired(nowMs);
        return g_meleeTable.ActivePoolUsed(a_target->GetFormID(), nowMs);
    }

    std::uint32_t ActiveMeleeHolderCount(const RE::Actor* a_target) noexcept
    {
        if (!a_target) {
            return 0u;
        }
        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_meleeLock);
        g_meleeTable.ReapExpired(nowMs);
        return g_meleeTable.ActiveHolderCount(a_target->GetFormID(), nowMs);
    }

    bool IsPlayerSeizureActive() noexcept
    {
        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_meleeLock);
        g_meleeTable.ReapExpired(nowMs);
        return g_meleeTable.IsPlayerSeizureActive(nowMs);
    }
}
