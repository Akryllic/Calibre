#include "PCH.h"
#include "CombatStyles.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <utility>
#include <vector>

#include "CoreForms.h"
#include "GagOrder.h"
#include "GroupCombatMath.h"
#include "RangedVolley.h"
#include "Settings.h"
#include "TicketArbiter.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t TRACKED_RING_ACTORS = 64u;
    constexpr std::uint64_t RING_REAP_INTERVAL_MS = 1000u;
    constexpr std::uint64_t RING_REAP_IDLE_MS = 2000u;
    constexpr std::uint64_t RING_EVICT_STALE_MS = 6000u;

    struct RawStyleBaseline
    {
        RE::TESCombatStyle* form{ nullptr };
        RE::CombatStyleCloseRangeData closeRange{};
        RE::CombatStyleLongRangeData longRange{};
        std::uint32_t rawFlags{ 0 };
        bool isFlightStyle{ false };
    };

    struct GmstSpec
    {
        const char* name;
        float fallback;
        float normalized;
    };

    // Group circling, fallback, strafe, and surround GMSTs verified against SkyrimSE.exe GameSettingCollection defaults (DavidJCobb/DovahKit/native/src/DovahKit/dovah/data/game_settings.cpp:498-509,613-620,951-958).
    constexpr std::array<GmstSpec, 12> kGroupGmstSpecs = { {
        { "fCombatCircleChanceMin", 0.0f, 0.35f },
        { "fCombatCircleChanceMax", 0.75f, 0.90f },
        { "fCombatCircleDistantChanceMin", 0.25f, 0.45f },
        { "fCombatCircleDistantChanceMax", 0.75f, 0.90f },
        { "fCombatCircleAngleMin", 30.0f, 40.0f },
        { "fCombatCircleAngleMax", 90.0f, 95.0f },
        { "fCombatFallbackChanceMin", 0.0f, 0.20f },
        { "fCombatFallbackChanceMax", 0.50f, 0.65f },
        { "fCombatStrafeChanceMin", 0.0f, 0.30f },
        { "fCombatStrafeChanceMax", 0.75f, 0.85f },
        { "fCombatSurroundDistanceMin", 128.0f, 192.0f },
        { "fCombatSurroundDistanceMax", 384.0f, 560.0f },
    } };

    std::vector<RawStyleBaseline> g_styleBaselines;
    std::array<RE::Setting*, kGroupGmstSpecs.size()> g_gmstPtrs{};
    std::array<float, kGroupGmstSpecs.size()> g_gmstBaselines{};
    bool g_capturedBaselines{ false };
    std::atomic_bool g_stylesCurrentlyNormalized{ false };

    struct RingTrackSlot
    {
        RE::FormID actorID{ 0 };
        std::uint64_t lastTouchMs{ 0 };
        std::uint8_t desiredState{ 0 };
        std::uint8_t syncedState{ 0 };
        bool dirty{ false };
    };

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

    std::atomic_flag g_ringLock = ATOMIC_FLAG_INIT;
    std::array<RingTrackSlot, TRACKED_RING_ACTORS> g_ringSlots{};
    // Lock-free FormID mirror so out-of-combat NPCs skip g_ringLock completely when not tracked.
    std::array<std::atomic<RE::FormID>, TRACKED_RING_ACTORS> g_ringSlotIds{};
    std::atomic<std::uint32_t> g_activeRingCount{ 0 };
    std::atomic<std::uint32_t> g_dirtyRingCount{ 0 };
    std::atomic<std::uint64_t> g_lastRingReapMs{ 0 };

    static_assert(std::is_trivially_copyable_v<CombatStyles::GroupCombatPreview>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(CombatStyles::GroupCombatPreview) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0 };

    [[nodiscard]] bool IsActorTrackedFast(RE::FormID a_id) noexcept
    {
        if (a_id == 0u || g_activeRingCount.load(std::memory_order_relaxed) == 0u) {
            return false;
        }
        for (const auto& idSlot : g_ringSlotIds) {
            if (idSlot.load(std::memory_order_relaxed) == a_id) {
                return true;
            }
        }
        return false;
    }

    void RefreshRingCountersLocked() noexcept
    {
        std::uint32_t active = 0u;
        std::uint32_t dirty = 0u;
        for (std::size_t i = 0u; i < g_ringSlots.size(); ++i) {
            const auto& slot = g_ringSlots[i];
            g_ringSlotIds[i].store(slot.actorID, std::memory_order_release);
            if (slot.actorID == 0u) {
                continue;
            }
            if (slot.desiredState != 0u || slot.syncedState != 0u) {
                ++active;
            }
            if (slot.dirty) {
                ++dirty;
            }
        }
        g_activeRingCount.store(active, std::memory_order_release);
        g_dirtyRingCount.store(dirty, std::memory_order_release);
    }

    [[nodiscard]] RE::Actor* ResolveCombatTarget(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return nullptr;
        }
        const auto& rt = a_actor->GetActorRuntimeData();
        if (const auto* ctrl = rt.combatController) {
            if (const auto ptr = ctrl->targetHandle.get()) {
                return ptr.get();
            }
        }
        if (const auto ptr = rt.currentCombatTarget.get()) {
            return ptr.get();
        }
        return nullptr;
    }

    // Queues Calibre_CombatRingState transitions in a fixed table so AI worker threads never invoke ActorValueGenerator heap storage or locks directly.
    void RecordTrackedRingState(RE::Actor* a_actor, std::uint8_t a_state) noexcept
    {
        if (!a_actor || !CoreForms::HasCombatRingStateAvg()) {
            return;
        }
        const RE::FormID id = a_actor->GetFormID();
        if (id == 0u) {
            return;
        }
        if (a_state == 0u && !IsActorTrackedFast(id)) {
            return;
        }

        const std::uint64_t nowMs = Util::NowMs();
        ScopedSpinLock guard(g_ringLock);
        for (auto& slot : g_ringSlots) {
            if (slot.actorID == id) {
                slot.lastTouchMs = nowMs;
                if (slot.desiredState == a_state) {
                    return;
                }
                slot.desiredState = a_state;
                if (a_state == 0u && slot.syncedState == 0u) {
                    slot = RingTrackSlot{};
                } else {
                    slot.dirty = (slot.desiredState != slot.syncedState);
                }
                RefreshRingCountersLocked();
                return;
            }
        }

        if (a_state == 0u) {
            return;
        }

        std::size_t freeIdx = g_ringSlots.size();
        std::size_t staleIdx = g_ringSlots.size();
        std::uint64_t oldestTouch = UINT64_MAX;
        for (std::size_t i = 0u; i < g_ringSlots.size(); ++i) {
            if (g_ringSlots[i].actorID == 0u) {
                freeIdx = i;
                break;
            }
            if (nowMs >= g_ringSlots[i].lastTouchMs &&
                (nowMs - g_ringSlots[i].lastTouchMs) >= RING_EVICT_STALE_MS &&
                g_ringSlots[i].lastTouchMs < oldestTouch) {
                oldestTouch = g_ringSlots[i].lastTouchMs;
                staleIdx = i;
            }
        }

        const std::size_t targetIdx = freeIdx < g_ringSlots.size() ? freeIdx : staleIdx;
        if (targetIdx < g_ringSlots.size()) {
            auto& slot = g_ringSlots[targetIdx];
            slot = RingTrackSlot{};
            slot.actorID = id;
            slot.lastTouchMs = nowMs;
            slot.desiredState = a_state;
            slot.syncedState = 0u;
            slot.dirty = true;
            RefreshRingCountersLocked();
        }
    }

    void ClearAllTrackedRingStatesOnMainThread() noexcept
    {
        std::array<RE::FormID, TRACKED_RING_ACTORS> toReset{};
        std::size_t resetCount = 0u;
        {
            ScopedSpinLock guard(g_ringLock);
            for (std::size_t i = 0u; i < g_ringSlots.size(); ++i) {
                auto& slot = g_ringSlots[i];
                if (slot.actorID != 0u && (slot.syncedState != 0u || slot.desiredState != 0u)) {
                    toReset[resetCount++] = slot.actorID;
                }
                slot = RingTrackSlot{};
                g_ringSlotIds[i].store(0u, std::memory_order_release);
            }
            g_activeRingCount.store(0u, std::memory_order_release);
            g_dirtyRingCount.store(0u, std::memory_order_release);
            g_lastRingReapMs.store(0u, std::memory_order_release);
        }

        for (std::size_t i = 0u; i < resetCount; ++i) {
            if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(toReset[i])) {
                CoreForms::SyncCombatRingStateAvg(actor, 0u);
            }
        }
    }
}

namespace CombatStyles
{
    void CaptureBaselines()
    {
        if (g_capturedBaselines) {
            return;
        }

        if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
            for (std::size_t i = 0; i < kGroupGmstSpecs.size(); ++i) {
                g_gmstBaselines[i] = kGroupGmstSpecs[i].fallback;
                g_gmstPtrs[i] = gmsts->GetSetting(kGroupGmstSpecs[i].name);
                if (g_gmstPtrs[i]) {
                    const float val = g_gmstPtrs[i]->GetFloat();
                    if (std::isfinite(val)) {
                        g_gmstBaselines[i] = val;
                    }
                }
            }
        }

        g_styleBaselines.clear();
        if (auto* data = RE::TESDataHandler::GetSingleton()) {
            const auto& styles = data->GetFormArray<RE::TESCombatStyle>();
            g_styleBaselines.reserve(styles.size());
            for (auto* style : styles) {
                if (!style) {
                    continue;
                }
                RawStyleBaseline snap{};
                snap.form = style;
                snap.closeRange = style->closeRangeData;
                snap.longRange = style->longRangeData;
                snap.rawFlags = style->flags.underlying();
                snap.isFlightStyle =
                    (style->flightData.flyingAttackChance > 0.0f) ||
                    (style->flightData.hoverChance > 0.0f) ||
                    (style->flightData.diveBombChance > 0.0f);
                g_styleBaselines.push_back(snap);
            }
        }

        g_capturedBaselines = true;
        logger::info(
            "CombatStyles: captured {} TESCombatStyle baselines and {} group fCombat* GMSTs.",
            g_styleBaselines.size(),
            kGroupGmstSpecs.size());
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_ringLock);
        g_ringSlots.fill(RingTrackSlot{});
        for (auto& idSlot : g_ringSlotIds) {
            idSlot.store(0u, std::memory_order_release);
        }
        g_activeRingCount.store(0u, std::memory_order_release);
        g_dirtyRingCount.store(0u, std::memory_order_release);
        g_lastRingReapMs.store(0u, std::memory_order_release);
    }

    void ApplyOnMainThread(const Settings::RuntimeTuning& a_tuning)
    {
        if (!g_capturedBaselines) {
            CaptureBaselines();
        }

        const bool groupOn = a_tuning.enabled && a_tuning.groupCombatEnabled;
        const bool normalizeOn = groupOn && a_tuning.normalizeCombatStyles;

        if (!groupOn) {
            TicketArbiter::ResetTransientState();
            RangedVolley::ResetTransientState();
            GagOrder::ResetTransientState();
            ClearAllTrackedRingStatesOnMainThread();
        }

        if (normalizeOn) {
            for (const auto& base : g_styleBaselines) {
                if (!base.form || base.isFlightStyle) {
                    continue;
                }
                // Normalises closeRangeData and longRangeData in memory without static CSTY overrides (CommonLibSSE-NG/include/RE/T/TESCombatStyle.h:35-48,99-100).
                base.form->closeRangeData.circleMult =
                    std::clamp(std::max(base.closeRange.circleMult, 0.65f), 0.25f, 1.0f);
                base.form->closeRangeData.fallbackMult =
                    std::clamp(std::max(base.closeRange.fallbackMult, 0.45f), 0.15f, 1.0f);
                base.form->closeRangeData.flankDistanceMult =
                    std::clamp(std::max(base.closeRange.flankDistanceMult, 0.60f), 0.25f, 1.0f);
                base.form->closeRangeData.stalkTimeMult =
                    std::clamp(std::max(base.closeRange.stalkTimeMult, 0.35f), 0.10f, 1.0f);
                base.form->longRangeData.strafeMult =
                    std::clamp(std::max(base.longRange.strafeMult, 0.55f), 0.20f, 1.0f);
            }

            for (std::size_t i = 0; i < kGroupGmstSpecs.size(); ++i) {
                if (g_gmstPtrs[i]) {
                    g_gmstPtrs[i]->data.f = std::max(g_gmstBaselines[i], kGroupGmstSpecs[i].normalized);
                }
            }
            g_stylesCurrentlyNormalized.store(true, std::memory_order_release);
        } else if (g_stylesCurrentlyNormalized.exchange(false, std::memory_order_acq_rel)) {
            for (const auto& base : g_styleBaselines) {
                if (!base.form) {
                    continue;
                }
                base.form->closeRangeData = base.closeRange;
                base.form->longRangeData = base.longRange;
                base.form->flags = static_cast<RE::TESCombatStyle::FLAG>(base.rawFlags);
            }
            for (std::size_t i = 0; i < kGroupGmstSpecs.size(); ++i) {
                if (g_gmstPtrs[i]) {
                    g_gmstPtrs[i]->data.f = g_gmstBaselines[i];
                }
            }
            logger::info("CombatStyles: restored 100% of captured TESCombatStyle and fCombat* GMST baselines.");
        }
    }

    std::uint8_t QueryActorRingState(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || a_actor->IsPlayerRef() || a_actor->IsDead() ||
            !a_tuning.enabled || !a_tuning.groupCombatEnabled ||
            CoreForms::IsActorExempt(a_actor) || CoreForms::IsGroupTicketExempt(a_actor)) {
            return static_cast<std::uint8_t>(GroupCombatMath::CombatRingState::kInactive);
        }
        if (!a_actor->IsInCombat()) {
            return static_cast<std::uint8_t>(GroupCombatMath::CombatRingState::kInactive);
        }

        const bool hasOffensiveTicket =
            TicketArbiter::HasMeleeTicket(a_actor) || RangedVolley::IsActivelyShooting(a_actor);
        float distUnits = GroupCombatMath::INNER_RING_RADIUS_UNITS + 64.0f;
        if (const auto* target = ResolveCombatTarget(a_actor)) {
            distUnits = a_actor->GetPosition().GetDistance(target->GetPosition());
        }
        return static_cast<std::uint8_t>(
            GroupCombatMath::ClassifyCombatRing(true, hasOffensiveTicket, distUnits));
    }

    void SyncActorRingState(RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || a_actor->IsPlayerRef()) {
            return;
        }
        const std::uint8_t state = QueryActorRingState(a_actor, a_tuning);
        RecordTrackedRingState(a_actor, state);
    }

    void ClearActorRingState(RE::Actor* a_actor) noexcept
    {
        if (!a_actor || a_actor->IsPlayerRef()) {
            return;
        }
        RecordTrackedRingState(a_actor, 0u);
    }

    void TickActorFromRegenHook(RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || a_actor->IsPlayerRef() || !CoreForms::HasCombatRingStateAvg()) {
            return;
        }
        if (!a_tuning.enabled || !a_tuning.groupCombatEnabled || !a_actor->IsInCombat()) {
            if (IsActorTrackedFast(a_actor->GetFormID())) {
                RecordTrackedRingState(a_actor, 0u);
            }
            return;
        }
        SyncActorRingState(a_actor, a_tuning);
    }

    void FlushDirtyRingStatesOnMainThread() noexcept
    {
        if (!CoreForms::HasCombatRingStateAvg()) {
            return;
        }
        const std::uint32_t dirtyNow = g_dirtyRingCount.load(std::memory_order_relaxed);
        const std::uint32_t activeNow = g_activeRingCount.load(std::memory_order_relaxed);
        if (dirtyNow == 0u && activeNow == 0u) {
            return;
        }

        const std::uint64_t nowMs = Util::NowMs();
        bool runReap = false;
        if (activeNow != 0u) {
            const std::uint64_t lastReap = g_lastRingReapMs.load(std::memory_order_relaxed);
            if (nowMs >= lastReap && (nowMs - lastReap) >= RING_REAP_INTERVAL_MS) {
                g_lastRingReapMs.store(nowMs, std::memory_order_relaxed);
                runReap = true;
            }
        }
        if (dirtyNow == 0u && !runReap) {
            return;
        }

        std::array<std::pair<RE::FormID, std::uint8_t>, TRACKED_RING_ACTORS> pending{};
        std::size_t pendingCount = 0u;
        std::array<RE::FormID, TRACKED_RING_ACTORS> reapCandidates{};
        std::size_t reapCandidateCount = 0u;
        {
            ScopedSpinLock guard(g_ringLock);
            for (auto& slot : g_ringSlots) {
                if (slot.actorID == 0u) {
                    continue;
                }
                if (slot.dirty) {
                    pending[pendingCount++] = { slot.actorID, slot.desiredState };
                    slot.syncedState = slot.desiredState;
                    slot.dirty = false;
                    if (slot.desiredState == 0u && slot.syncedState == 0u) {
                        slot = RingTrackSlot{};
                        continue;
                    }
                }
                if (runReap && nowMs >= slot.lastTouchMs && (nowMs - slot.lastTouchMs) >= RING_REAP_IDLE_MS) {
                    reapCandidates[reapCandidateCount++] = slot.actorID;
                }
            }
            if (pendingCount > 0u) {
                RefreshRingCountersLocked();
            }
        }

        for (std::size_t i = 0u; i < pendingCount; ++i) {
            if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(pending[i].first)) {
                CoreForms::SyncCombatRingStateAvg(actor, pending[i].second);
            }
        }

        if (reapCandidateCount > 0u) {
            std::array<RE::FormID, TRACKED_RING_ACTORS> staleIds{};
            std::size_t staleCount = 0u;
            for (std::size_t i = 0u; i < reapCandidateCount; ++i) {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(reapCandidates[i]);
                if (!actor || actor->IsDead() || !actor->Is3DLoaded() || !actor->IsInCombat()) {
                    staleIds[staleCount++] = reapCandidates[i];
                }
            }
            if (staleCount > 0u) {
                std::array<RE::FormID, TRACKED_RING_ACTORS> toZeroAvg{};
                std::size_t zeroCount = 0u;
                {
                    ScopedSpinLock guard(g_ringLock);
                    for (std::size_t i = 0u; i < staleCount; ++i) {
                        for (auto& slot : g_ringSlots) {
                            if (slot.actorID == staleIds[i] &&
                                nowMs >= slot.lastTouchMs &&
                                (nowMs - slot.lastTouchMs) >= RING_REAP_IDLE_MS) {
                                if (slot.syncedState != 0u) {
                                    toZeroAvg[zeroCount++] = slot.actorID;
                                }
                                slot = RingTrackSlot{};
                                break;
                            }
                        }
                    }
                    RefreshRingCountersLocked();
                }
                for (std::size_t i = 0u; i < zeroCount; ++i) {
                    if (auto* actor = RE::TESForm::LookupByID<RE::Actor>(toZeroAvg[i])) {
                        CoreForms::SyncCombatRingStateAvg(actor, 0u);
                    }
                }
            }
        }
    }

    void QueryActorGroupCombatState(RE::Actor* a_actor, CalibreGroupCombatState& a_outState) noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool active = tuning.enabled && tuning.groupCombatEnabled;

        a_outState.groupCombatActive = active;
        if (!active || !a_actor) {
            a_outState.ringState = 0u;
            a_outState.hasMeleeTicket = false;
            a_outState.hasAimTicket = false;
            a_outState.hasRangeTicket = false;
            a_outState.gagOrderPendingSec = 0.0f;
            a_outState.activeMeleePoolUsed = 0;
            return;
        }

        a_outState.ringState = QueryActorRingState(a_actor, tuning);
        a_outState.hasMeleeTicket = TicketArbiter::HasMeleeTicket(a_actor);
        a_outState.hasAimTicket = RangedVolley::HasAimTicket(a_actor);
        a_outState.hasRangeTicket = RangedVolley::HasRangeTicket(a_actor);
        a_outState.gagOrderPendingSec = GagOrder::PendingSecondsForActor(a_actor);

        const RE::Actor* poolOwner = a_actor->IsPlayerRef() ? a_actor : ResolveCombatTarget(a_actor);
        a_outState.activeMeleePoolUsed = TicketArbiter::ActiveMeleePoolUsed(poolOwner ? poolOwner : a_actor);
    }

    void RefreshPlayerPreviewOnMainThread()
    {
        GroupCombatPreview snap{};
        const auto tuning = Settings::Snapshot();
        snap.groupCombatActive = tuning.enabled && tuning.groupCombatEnabled;
        snap.stylesNormalized = g_stylesCurrentlyNormalized.load(std::memory_order_acquire);
        snap.capturedStyleCount = static_cast<std::uint32_t>(g_styleBaselines.size());
        snap.playerMeleePoolCap = tuning.meleePoolCapacity;
        snap.playerRangePoolCap = tuning.rangedFirePoolCapacity;

        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                const bool mounted = player->IsOnMount();
                snap.valid = true;
                snap.playerMeleePoolCap = mounted ? tuning.mountedMeleePoolCapacity : tuning.meleePoolCapacity;
                snap.playerRangePoolCap = mounted ? (tuning.rangedFirePoolCapacity * 2) : tuning.rangedFirePoolCapacity;
                snap.playerMeleePoolUsed = snap.groupCombatActive ? TicketArbiter::ActiveMeleePoolUsed(player) : 0;
                snap.playerRangePoolUsed = snap.groupCombatActive ? RangedVolley::ActiveRangePoolUsed(player) : 0;
                snap.activeMeleeAttackers = snap.groupCombatActive ? TicketArbiter::ActiveMeleeHolderCount(player) : 0u;
                snap.activeRangedAimers = snap.groupCombatActive ? RangedVolley::ActiveAimerCount(player) : 0u;
                snap.playerSeizureActive = snap.groupCombatActive && TicketArbiter::IsPlayerSeizureActive();
                snap.pendingGagAlarms = snap.groupCombatActive ? GagOrder::PendingAlarmCount() : 0u;
            }
        }

        std::array<std::uint64_t, PREVIEW_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(snap), sizeof(snap));
        const std::uint32_t seq = g_previewSeq.load(std::memory_order_relaxed);
        g_previewSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
            g_previewWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_previewSeq.store(seq + 2u, std::memory_order_release);
    }

    GroupCombatPreview ReadPlayerPreview() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_previewSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, PREVIEW_WORDS> raw{};
            for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
                raw[i] = g_previewWords[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_previewSeq.load(std::memory_order_relaxed) == seq1) {
                GroupCombatPreview copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }
}
