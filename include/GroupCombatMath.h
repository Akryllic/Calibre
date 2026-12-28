#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace GroupCombatMath
{
    constexpr std::size_t MAX_MELEE_SLOTS = 64u;

    constexpr std::uint64_t DEFAULT_MELEE_LEASE_MS = 1800u;
    constexpr std::uint64_t CONTENDER_ACTIVE_WINDOW_MS = 1500u;
    constexpr std::uint64_t CONTENDER_STALE_MS = 6000u;
    constexpr float REAR_WEDGE_COS_150_DEG = -0.8660254f;
    constexpr float INNER_RING_RADIUS_UNITS = 384.0f;

    enum class MeleeArchetype : std::uint8_t
    {
        kStandard = 0,
        kPackSwarm = 1,
        kHeavyBrute = 2
    };

    enum class CombatRingState : std::uint8_t
    {
        kInactive = 0,
        kInnerRing = 1,
        kOuterStrafe = 2,
        kTicketGranted = 3
    };

    // Tests whether the attacker sits in the 60-degree rear blind wedge (> 150 degrees off the target's forward vector).
    [[nodiscard]] inline bool IsInRearBlindWedge(
        float a_targetForwardX,
        float a_targetForwardY,
        float a_toAttackerX,
        float a_toAttackerY) noexcept
    {
        const float fwdLen = std::hypot(a_targetForwardX, a_targetForwardY);
        const float dirLen = std::hypot(a_toAttackerX, a_toAttackerY);
        if (fwdLen <= 1.0e-4f || dirLen <= 1.0e-4f) {
            return false;
        }
        const float dot =
            (a_targetForwardX * a_toAttackerX + a_targetForwardY * a_toAttackerY) / (fwdLen * dirLen);
        return dot < REAR_WEDGE_COS_150_DEG;
    }

    [[nodiscard]] inline std::int32_t ResolveMeleeTicketCost(
        MeleeArchetype a_archetype,
        bool a_isRearFlanker,
        float a_avgCostOverride,
        std::int32_t a_poolCapacity,
        std::int32_t a_availableCapacity,
        std::int32_t a_frontCost,
        std::int32_t a_backCost,
        std::int32_t a_packSwarmCost,
        std::int32_t a_heavyBruteCost) noexcept
    {
        const std::int32_t cap = std::max(1, a_poolCapacity);
        if (std::isfinite(a_avgCostOverride) && a_avgCostOverride > 0.0f) {
            return std::clamp(static_cast<std::int32_t>(std::lround(a_avgCostOverride)), 1, cap);
        }

        switch (a_archetype) {
        case MeleeArchetype::kHeavyBrute:
            return std::clamp(std::max(1, a_heavyBruteCost), 1, cap);
        case MeleeArchetype::kPackSwarm: {
            const std::int32_t basePack = std::clamp(std::max(1, a_packSwarmCost), 1, cap);
            const std::int32_t pincerCost = std::max(1, basePack / 3);
            if (a_isRearFlanker && a_availableCapacity < basePack && a_availableCapacity >= pincerCost) {
                return pincerCost;
            }
            return basePack;
        }
        case MeleeArchetype::kStandard:
        default: {
            const std::int32_t raw = a_isRearFlanker ? a_backCost : a_frontCost;
            return std::clamp(std::max(1, raw), 1, cap);
        }
        }
    }

    [[nodiscard]] inline float ComputeMeleeImportance(
        float a_distanceUnits,
        float a_waitSeconds,
        float a_sinceReleaseSeconds,
        bool a_isRearFlanker,
        bool a_isCleaved,
        bool a_hasActiveLease) noexcept
    {
        const float cleanDist = std::isfinite(a_distanceUnits) ? std::max(0.0f, a_distanceUnits) : 200.0f;
        const float cleanWait = std::isfinite(a_waitSeconds) ? std::max(0.0f, a_waitSeconds) : 0.0f;
        const float distBonus = 25.0f * std::clamp(1.0f - (cleanDist / 600.0f), 0.0f, 1.0f);
        const float fairnessBonus = 100.0f * std::clamp(cleanWait / 4.0f, 0.0f, 3.0f);
        const float rearBonus = a_isRearFlanker ? 10.0f : 0.0f;
        const float cleaveBonus = a_isCleaved ? 250.0f : 0.0f;
        const float activeBonus = a_hasActiveLease ? 50.0f : 0.0f;
        const float recentPenalty =
            (!a_hasActiveLease && !a_isCleaved && std::isfinite(a_sinceReleaseSeconds) &&
             a_sinceReleaseSeconds >= 0.0f && a_sinceReleaseSeconds < 0.75f)
                ? 40.0f
                : 0.0f;
        return 100.0f + distBonus + fairnessBonus + rearBonus + cleaveBonus + activeBonus - recentPenalty;
    }

    [[nodiscard]] inline CombatRingState ClassifyCombatRing(
        bool a_inCombat,
        bool a_hasOffensiveTicket,
        float a_distanceToTargetUnits) noexcept
    {
        if (!a_inCombat) {
            return CombatRingState::kInactive;
        }
        if (a_hasOffensiveTicket) {
            return CombatRingState::kTicketGranted;
        }
        const float dist = std::isfinite(a_distanceToTargetUnits) ? a_distanceToTargetUnits : 0.0f;
        return dist <= INNER_RING_RADIUS_UNITS ? CombatRingState::kInnerRing : CombatRingState::kOuterStrafe;
    }

    struct MeleeRequestParams
    {
        std::uint32_t attackerID{ 0 };
        std::uint32_t targetID{ 0 };
        bool targetIsPlayer{ false };
        bool targetIsMounted{ false };
        bool targetLockedOut{ false };
        bool inCameraFrame{ true };
        bool isRearFlanker{ false };
        MeleeArchetype archetype{ MeleeArchetype::kStandard };
        float avgCostOverride{ 0.0f };
        float distanceUnits{ 160.0f };
        std::uint64_t nowMs{ 0 };
        std::uint64_t leaseDurationMs{ DEFAULT_MELEE_LEASE_MS };

        std::int32_t footPoolCapacity{ 100 };
        std::int32_t mountedPoolCapacity{ 500 };
        std::int32_t frontCost{ 60 };
        std::int32_t backCost{ 40 };
        std::int32_t packSwarmCost{ 30 };
        std::int32_t heavyBruteCost{ 100 };
        bool offScreenGate{ true };
    };

    struct MeleeContenderSlot
    {
        std::uint32_t attackerID{ 0 };
        std::uint32_t targetID{ 0 };
        std::int32_t leaseCost{ 0 };
        std::int32_t lastRequestedCost{ 60 };
        std::uint64_t firstWaitMs{ 0 };
        std::uint64_t lastRequestMs{ 0 };
        std::uint64_t lastReleaseMs{ 0 };
        std::uint64_t leaseExpireMs{ 0 };
        std::uint64_t cleaveUntilMs{ 0 };
        float lastDistanceUnits{ 160.0f };
        bool lastRearFlanker{ false };
        bool lastEligibleGate{ false };
        bool hasActiveLease{ false };
        bool hasReleasedOnce{ false };
    };

    // Fixed-capacity per-target TICKET_Melee arbiter with fairness rotation, cleave spikes, and player target seizure.
    class MeleeTicketTable
    {
    public:
        void Reset() noexcept
        {
            slots_.fill(MeleeContenderSlot{});
            seizedTargetID_ = 0u;
            seizureUntilMs_ = 0u;
        }

        void ReapExpired(std::uint64_t a_nowMs) noexcept
        {
            for (auto& s : slots_) {
                if (s.attackerID == 0u) {
                    continue;
                }
                if (s.hasActiveLease && a_nowMs >= s.leaseExpireMs) {
                    s.hasActiveLease = false;
                    s.leaseCost = 0;
                    s.lastReleaseMs = a_nowMs;
                    s.hasReleasedOnce = true;
                    s.firstWaitMs = a_nowMs;
                }
                if (!s.hasActiveLease &&
                    a_nowMs > s.lastRequestMs &&
                    (a_nowMs - s.lastRequestMs) > CONTENDER_STALE_MS &&
                    a_nowMs >= s.cleaveUntilMs) {
                    s = MeleeContenderSlot{};
                }
            }
            if (seizedTargetID_ != 0u && a_nowMs >= seizureUntilMs_) {
                seizedTargetID_ = 0u;
                seizureUntilMs_ = 0u;
            }
        }

        [[nodiscard]] bool HasActiveLease(std::uint32_t a_attackerID, std::uint64_t a_nowMs) const noexcept
        {
            if (a_attackerID == 0u) {
                return false;
            }
            for (const auto& s : slots_) {
                if (s.attackerID == a_attackerID && s.hasActiveLease && a_nowMs < s.leaseExpireMs) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::int32_t ActivePoolUsed(std::uint32_t a_targetID, std::uint64_t a_nowMs) const noexcept
        {
            if (a_targetID == 0u) {
                return 0;
            }
            std::int32_t sum = 0;
            for (const auto& s : slots_) {
                if (s.attackerID != 0u && s.targetID == a_targetID && s.hasActiveLease && a_nowMs < s.leaseExpireMs) {
                    sum += s.leaseCost;
                }
            }
            return sum;
        }

        [[nodiscard]] std::uint32_t ActiveHolderCount(std::uint32_t a_targetID, std::uint64_t a_nowMs) const noexcept
        {
            if (a_targetID == 0u) {
                return 0u;
            }
            std::uint32_t count = 0u;
            for (const auto& s : slots_) {
                if (s.attackerID != 0u && s.targetID == a_targetID && s.hasActiveLease && a_nowMs < s.leaseExpireMs) {
                    ++count;
                }
            }
            return count;
        }

        bool RevokeActor(std::uint32_t a_attackerID, std::uint64_t a_nowMs) noexcept
        {
            if (a_attackerID == 0u) {
                return false;
            }
            bool revoked = false;
            for (auto& s : slots_) {
                if (s.attackerID == a_attackerID) {
                    if (s.hasActiveLease) {
                        s.hasActiveLease = false;
                        s.leaseCost = 0;
                        s.leaseExpireMs = 0u;
                        s.lastReleaseMs = a_nowMs;
                        s.hasReleasedOnce = true;
                        s.firstWaitMs = a_nowMs;
                        revoked = true;
                    }
                    s.lastEligibleGate = false;
                }
            }
            return revoked;
        }

        void RecordCleaveHit(std::uint32_t a_attackerID, std::uint32_t a_targetID, std::uint64_t a_nowMs, std::uint64_t a_durationMs) noexcept
        {
            if (a_attackerID == 0u || a_durationMs == 0u) {
                return;
            }
            ReapExpired(a_nowMs);
            auto* slot = FindOrAcquireSlot(a_attackerID, a_targetID, a_nowMs);
            if (!slot || slot->hasActiveLease) {
                return;
            }
            slot->cleaveUntilMs = a_nowMs + a_durationMs;
            slot->lastEligibleGate = true;
        }

        void RecordPlayerSeizure(std::uint32_t a_seizedTargetID, std::uint64_t a_nowMs, std::uint64_t a_durationMs) noexcept
        {
            if (a_seizedTargetID == 0u || a_durationMs == 0u) {
                seizedTargetID_ = 0u;
                seizureUntilMs_ = 0u;
                return;
            }
            seizedTargetID_ = a_seizedTargetID;
            seizureUntilMs_ = a_nowMs + a_durationMs;
        }

        [[nodiscard]] bool IsPlayerSeizureActive(std::uint64_t a_nowMs) const noexcept
        {
            return seizedTargetID_ != 0u && a_nowMs < seizureUntilMs_;
        }

        [[nodiscard]] bool TryAcquire(const MeleeRequestParams& a_req) noexcept
        {
            if (a_req.attackerID == 0u || a_req.targetID == 0u || a_req.attackerID == a_req.targetID) {
                return false;
            }

            ReapExpired(a_req.nowMs);

            auto* slot = FindOrAcquireSlot(a_req.attackerID, a_req.targetID, a_req.nowMs);
            if (!slot) {
                return false;
            }

            if (slot->targetID != a_req.targetID) {
                if (slot->hasActiveLease) {
                    slot->hasActiveLease = false;
                    slot->leaseCost = 0;
                }
                slot->targetID = a_req.targetID;
                slot->firstWaitMs = a_req.nowMs;
            }

            slot->lastRequestMs = a_req.nowMs;
            slot->lastDistanceUnits = a_req.distanceUnits;
            slot->lastRearFlanker = a_req.isRearFlanker;

            if (a_req.targetLockedOut) {
                slot->lastEligibleGate = false;
                return false;
            }

            const bool isCleaved = a_req.nowMs < slot->cleaveUntilMs;

            if (slot->hasActiveLease && a_req.nowMs < slot->leaseExpireMs) {
                slot->lastEligibleGate = true;
                return true;
            }

            if (a_req.targetIsPlayer && !isCleaved) {
                if (a_req.offScreenGate && !a_req.inCameraFrame) {
                    slot->lastEligibleGate = false;
                    return false;
                }
                if (seizedTargetID_ != 0u &&
                    a_req.nowMs < seizureUntilMs_ &&
                    a_req.attackerID != seizedTargetID_) {
                    slot->lastEligibleGate = false;
                    return false;
                }
            }

            const std::int32_t capacity = std::max(
                1,
                a_req.targetIsMounted ? a_req.mountedPoolCapacity : a_req.footPoolCapacity);
            const std::int32_t used = ActivePoolUsed(a_req.targetID, a_req.nowMs);
            const std::int32_t avail = std::max(0, capacity - used);

            const std::int32_t cost = ResolveMeleeTicketCost(
                a_req.archetype,
                a_req.isRearFlanker,
                a_req.avgCostOverride,
                capacity,
                avail,
                a_req.frontCost,
                a_req.backCost,
                a_req.packSwarmCost,
                a_req.heavyBruteCost);
            slot->lastRequestedCost = cost;
            slot->lastEligibleGate = true;

            if (cost > avail) {
                return false;
            }

            const float myImportance = ScoreSlot(*slot, a_req.nowMs);
            if (!isCleaved) {
                for (const auto& other : slots_) {
                    if (other.attackerID == 0u ||
                        other.attackerID == a_req.attackerID ||
                        other.targetID != a_req.targetID ||
                        other.hasActiveLease ||
                        !other.lastEligibleGate) {
                        continue;
                    }
                    if (a_req.nowMs > other.lastRequestMs &&
                        (a_req.nowMs - other.lastRequestMs) > CONTENDER_ACTIVE_WINDOW_MS) {
                        continue;
                    }
                    if (other.lastRequestedCost <= avail && (avail - cost) < other.lastRequestedCost) {
                        const float otherImp = ScoreSlot(other, a_req.nowMs);
                        if (otherImp > myImportance + 15.0f) {
                            return false;
                        }
                    }
                }
            }

            const std::uint64_t leaseMs = std::max<std::uint64_t>(250u, a_req.leaseDurationMs);
            slot->hasActiveLease = true;
            slot->leaseCost = cost;
            slot->leaseExpireMs = a_req.nowMs + leaseMs;
            slot->cleaveUntilMs = 0u;
            return true;
        }

        [[nodiscard]] float QueryContenderImportance(std::uint32_t a_attackerID, std::uint64_t a_nowMs) const noexcept
        {
            for (const auto& s : slots_) {
                if (s.attackerID == a_attackerID) {
                    return ScoreSlot(s, a_nowMs);
                }
            }
            return 0.0f;
        }

    private:
        [[nodiscard]] static float ScoreSlot(const MeleeContenderSlot& a_slot, std::uint64_t a_nowMs) noexcept
        {
            const float waitSec = a_nowMs > a_slot.firstWaitMs
                                      ? static_cast<float>(a_nowMs - a_slot.firstWaitMs) * 0.001f
                                      : 0.0f;
            const float sinceRelSec = (a_slot.hasReleasedOnce && a_nowMs >= a_slot.lastReleaseMs)
                                          ? static_cast<float>(a_nowMs - a_slot.lastReleaseMs) * 0.001f
                                          : 10.0f;
            const bool isCleaved = a_nowMs < a_slot.cleaveUntilMs;
            return ComputeMeleeImportance(
                a_slot.lastDistanceUnits,
                waitSec,
                sinceRelSec,
                a_slot.lastRearFlanker,
                isCleaved,
                a_slot.hasActiveLease && a_nowMs < a_slot.leaseExpireMs);
        }

        [[nodiscard]] MeleeContenderSlot* FindOrAcquireSlot(
            std::uint32_t a_attackerID,
            std::uint32_t a_targetID,
            std::uint64_t a_nowMs) noexcept
        {
            for (auto& s : slots_) {
                if (s.attackerID == a_attackerID) {
                    return &s;
                }
            }
            for (auto& s : slots_) {
                if (s.attackerID == 0u) {
                    s = MeleeContenderSlot{};
                    s.attackerID = a_attackerID;
                    s.targetID = a_targetID;
                    s.firstWaitMs = a_nowMs;
                    s.lastRequestMs = a_nowMs;
                    return &s;
                }
            }

            std::size_t victimIdx = slots_.size();
            std::uint64_t oldestTouch = UINT64_MAX;
            for (std::size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].hasActiveLease) {
                    continue;
                }
                if (slots_[i].lastRequestMs < oldestTouch) {
                    oldestTouch = slots_[i].lastRequestMs;
                    victimIdx = i;
                }
            }
            if (victimIdx >= slots_.size()) {
                return nullptr;
            }
            auto& victim = slots_[victimIdx];
            victim = MeleeContenderSlot{};
            victim.attackerID = a_attackerID;
            victim.targetID = a_targetID;
            victim.firstWaitMs = a_nowMs;
            victim.lastRequestMs = a_nowMs;
            return &victim;
        }

        std::array<MeleeContenderSlot, MAX_MELEE_SLOTS> slots_{};
        std::uint32_t seizedTargetID_{ 0 };
        std::uint64_t seizureUntilMs_{ 0 };
    };
}
