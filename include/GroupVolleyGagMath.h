#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace GroupCombatMath
{
    constexpr std::size_t MAX_RANGED_SLOTS = 48u;
    constexpr std::size_t MAX_VOLLEY_TARGETS = 16u;

    constexpr std::uint64_t DEFAULT_AIM_LEASE_MS = 12000u;
    constexpr std::uint64_t DEFAULT_RANGE_LEASE_MS = 2500u;
    constexpr std::uint64_t RANGED_ACTIVE_WINDOW_MS = 1500u;
    constexpr std::uint64_t RANGED_STALE_MS = 12000u;

    struct RangedSlot
    {
        std::uint32_t attackerID{ 0 };
        std::uint32_t targetID{ 0 };
        std::int32_t aimCost{ 0 };
        std::int32_t rangeCost{ 0 };
        std::uint64_t aimStartMs{ 0 };
        std::uint64_t aimExpireMs{ 0 };
        std::uint64_t lastAimRequestMs{ 0 };
        std::uint64_t lastExitMs{ 0 };
        std::uint64_t rangeExpireMs{ 0 };
        std::uint64_t lastFireRequestMs{ 0 };
        std::uint64_t lastShotMs{ 0 };
        bool hasAim{ false };
        bool hasRange{ false };
        bool activelyShooting{ false };
        bool hasShotOnce{ false };
        bool hasExitedOnce{ false };
    };

    struct VolleyTargetWindow
    {
        std::uint32_t targetID{ 0 };
        std::uint64_t windowStartMs{ 0 };
        std::uint32_t shotsInWindow{ 0 };
    };

    // Separates TICKET_Aim (2..3 drawing/aiming) from TICKET_Range (1 active shooter on foot, 2 mounted, ~5s squad volley cadence).
    class RangedVolleyTable
    {
    public:
        void Reset() noexcept
        {
            slots_.fill(RangedSlot{});
            windows_.fill(VolleyTargetWindow{});
        }

        void ReapExpired(std::uint64_t a_nowMs) noexcept
        {
            for (auto& s : slots_) {
                if (s.attackerID == 0u) {
                    continue;
                }
                if (s.hasAim && a_nowMs >= s.aimExpireMs) {
                    s.hasAim = false;
                    s.aimCost = 0;
                }
                if (s.hasRange && a_nowMs >= s.rangeExpireMs) {
                    s.hasRange = false;
                    s.activelyShooting = false;
                    s.rangeCost = 0;
                }
                const std::uint64_t latest = std::max({ s.aimStartMs, s.lastAimRequestMs, s.lastFireRequestMs, s.lastShotMs });
                if (!s.hasAim && !s.hasRange && a_nowMs > latest && (a_nowMs - latest) > RANGED_STALE_MS) {
                    s = RangedSlot{};
                }
            }
            for (auto& w : windows_) {
                if (w.targetID != 0u && a_nowMs > w.windowStartMs && (a_nowMs - w.windowStartMs) > RANGED_STALE_MS) {
                    w = VolleyTargetWindow{};
                }
            }
        }

        [[nodiscard]] std::int32_t ActiveAimUsed(std::uint32_t a_targetID, std::uint64_t a_nowMs) const noexcept
        {
            std::int32_t sum = 0;
            for (const auto& s : slots_) {
                if (s.attackerID != 0u && s.targetID == a_targetID && s.hasAim && a_nowMs < s.aimExpireMs) {
                    sum += s.aimCost;
                }
            }
            return sum;
        }

        [[nodiscard]] std::uint32_t ActiveAimerCount(std::uint32_t a_targetID, std::uint64_t a_nowMs) const noexcept
        {
            std::uint32_t count = 0u;
            for (const auto& s : slots_) {
                if (s.attackerID != 0u && s.targetID == a_targetID && s.hasAim && a_nowMs < s.aimExpireMs) {
                    ++count;
                }
            }
            return count;
        }

        [[nodiscard]] std::int32_t ActiveRangeUsed(std::uint32_t a_targetID, std::uint64_t a_nowMs) const noexcept
        {
            std::int32_t sum = 0;
            for (const auto& s : slots_) {
                if (s.attackerID != 0u && s.targetID == a_targetID && s.hasRange && a_nowMs < s.rangeExpireMs) {
                    sum += s.rangeCost;
                }
            }
            return sum;
        }

        [[nodiscard]] bool HasAimTicket(std::uint32_t a_attackerID, std::uint64_t a_nowMs) const noexcept
        {
            for (const auto& s : slots_) {
                if (s.attackerID == a_attackerID && s.hasAim && a_nowMs < s.aimExpireMs) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] bool HasRangeTicket(std::uint32_t a_attackerID, std::uint64_t a_nowMs) const noexcept
        {
            for (const auto& s : slots_) {
                if (s.attackerID == a_attackerID && s.hasRange && a_nowMs < s.rangeExpireMs) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] bool IsActivelyShooting(std::uint32_t a_attackerID, std::uint64_t a_nowMs) const noexcept
        {
            for (const auto& s : slots_) {
                if (s.attackerID == a_attackerID && s.hasRange && s.activelyShooting && a_nowMs < s.rangeExpireMs) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] bool TryAcquireAim(
            std::uint32_t a_attackerID,
            std::uint32_t a_targetID,
            std::uint64_t a_nowMs,
            std::int32_t a_aimPoolCapacity,
            std::int32_t a_aimTicketCost,
            std::uint64_t a_aimLeaseMs = DEFAULT_AIM_LEASE_MS) noexcept
        {
            if (a_attackerID == 0u || a_targetID == 0u || a_attackerID == a_targetID) {
                return false;
            }
            ReapExpired(a_nowMs);

            auto* slot = FindOrAcquireSlot(a_attackerID, a_targetID, a_nowMs);
            if (!slot) {
                return false;
            }

            if (slot->targetID != a_targetID) {
                slot->hasAim = false;
                slot->aimCost = 0;
                slot->targetID = a_targetID;
            }
            slot->lastAimRequestMs = a_nowMs;

            if (slot->hasAim && a_nowMs < slot->aimExpireMs) {
                slot->aimExpireMs = a_nowMs + std::max<std::uint64_t>(1000u, a_aimLeaseMs);
                return true;
            }

            const std::int32_t cap = std::max(1, a_aimPoolCapacity);
            const std::int32_t cost = std::clamp(std::max(1, a_aimTicketCost), 1, cap);
            const std::int32_t used = ActiveAimUsed(a_targetID, a_nowMs);
            if (used + cost > cap) {
                return false;
            }

            if (slot->hasExitedOnce && a_nowMs >= slot->lastExitMs &&
                (a_nowMs - slot->lastExitMs) < RANGED_ACTIVE_WINDOW_MS &&
                (used + cost * 2) > cap) {
                for (const auto& other : slots_) {
                    if (other.attackerID == 0u ||
                        other.attackerID == a_attackerID ||
                        other.targetID != a_targetID ||
                        other.hasAim) {
                        continue;
                    }
                    const bool otherWaiting =
                        a_nowMs >= other.lastAimRequestMs &&
                        (a_nowMs - other.lastAimRequestMs) <= RANGED_ACTIVE_WINDOW_MS;
                    const bool otherMoreDeserving =
                        (!other.hasShotOnce && slot->hasShotOnce) ||
                        (other.hasShotOnce && slot->hasShotOnce && other.lastShotMs < slot->lastShotMs);
                    if (otherWaiting && otherMoreDeserving) {
                        return false;
                    }
                }
            }

            slot->hasAim = true;
            slot->aimCost = cost;
            slot->aimStartMs = a_nowMs;
            slot->aimExpireMs = a_nowMs + std::max<std::uint64_t>(1000u, a_aimLeaseMs);
            return true;
        }

        [[nodiscard]] bool TryAcquireRange(
            std::uint32_t a_attackerID,
            std::uint32_t a_targetID,
            bool a_targetMounted,
            std::uint64_t a_nowMs,
            std::int32_t a_firePoolCapacity,
            std::int32_t a_fireTicketCost,
            std::uint64_t a_volleyRotateMs,
            std::uint64_t a_rangeLeaseMs = DEFAULT_RANGE_LEASE_MS) noexcept
        {
            if (a_attackerID == 0u || a_targetID == 0u || a_attackerID == a_targetID) {
                return false;
            }
            ReapExpired(a_nowMs);

            auto* slot = FindOrAcquireSlot(a_attackerID, a_targetID, a_nowMs);
            if (!slot) {
                return false;
            }

            if (slot->targetID != a_targetID) {
                slot->hasRange = false;
                slot->activelyShooting = false;
                slot->rangeCost = 0;
                slot->targetID = a_targetID;
            }

            slot->lastFireRequestMs = a_nowMs;
            if (slot->hasAim && a_nowMs < slot->aimExpireMs) {
                slot->aimExpireMs = std::max(slot->aimExpireMs, a_nowMs + 2000u);
            }

            if (slot->hasRange && slot->activelyShooting && a_nowMs < slot->rangeExpireMs) {
                return true;
            }

            const std::int32_t baseCap = std::max(1, a_firePoolCapacity);
            const std::int32_t cap = a_targetMounted ? (baseCap * 2) : baseCap;
            const std::int32_t cost = std::clamp(std::max(1, a_fireTicketCost), 1, cap);
            const std::int32_t used = ActiveRangeUsed(a_targetID, a_nowMs);
            const std::int32_t avail = std::max(0, cap - used);

            if (cost > avail) {
                return false;
            }

            std::uint32_t otherActiveSquad = 0u;
            const float myScore = ScoreRangedWaiter(*slot, a_nowMs, a_volleyRotateMs);
            for (const auto& other : slots_) {
                if (other.attackerID == 0u ||
                    other.attackerID == a_attackerID ||
                    other.targetID != a_targetID) {
                    continue;
                }
                // ReapExpired already cleared slots inactive beyond RANGED_STALE_MS, so any other slot on this target is an active squadmate.
                ++otherActiveSquad;
                if (other.hasRange) {
                    continue;
                }
                const bool activelyWaiting =
                    (other.hasAim && a_nowMs < other.aimExpireMs) ||
                    (other.lastFireRequestMs > 0u && a_nowMs >= other.lastFireRequestMs &&
                     (a_nowMs - other.lastFireRequestMs) <= RANGED_ACTIVE_WINDOW_MS);
                if (!activelyWaiting) {
                    continue;
                }
                if ((avail - cost) < cost) {
                    const float otherScore = ScoreRangedWaiter(other, a_nowMs, a_volleyRotateMs);
                    if (otherScore > myScore + 10.0f) {
                        return false;
                    }
                }
            }

            // Serialize multi-archer squads to 1 volley release per rotateMs on foot (or cap/cost mounted) while letting lone 1v1 archers shoot freely.
            const std::uint64_t rotateMs = std::max<std::uint64_t>(500u, a_volleyRotateMs);
            const std::uint32_t maxShotsPerWindow = static_cast<std::uint32_t>(std::max(1, cap / cost));
            auto* win = FindOrAcquireWindow(a_targetID, a_nowMs);
            if (otherActiveSquad > 0u && win != nullptr) {
                if (win->shotsInWindow > 0u && a_nowMs >= win->windowStartMs &&
                    (a_nowMs - win->windowStartMs) < rotateMs &&
                    win->shotsInWindow >= maxShotsPerWindow) {
                    return false;
                }
            }

            if (win != nullptr) {
                if (win->shotsInWindow == 0u || a_nowMs < win->windowStartMs ||
                    (a_nowMs - win->windowStartMs) >= rotateMs) {
                    win->windowStartMs = a_nowMs;
                    win->shotsInWindow = 1u;
                } else {
                    ++win->shotsInWindow;
                }
            }

            const std::uint64_t leaseMs = std::max<std::uint64_t>(500u, a_rangeLeaseMs);
            slot->hasRange = true;
            slot->activelyShooting = true;
            slot->rangeCost = cost;
            slot->lastShotMs = a_nowMs;
            slot->hasShotOnce = true;
            slot->rangeExpireMs = a_nowMs + leaseMs;
            return true;
        }

        // V15 Exit releases both TICKET_Aim and TICKET_Range immediately so lone archers and queries never carry stale leases.
        void OnNodeExit(std::uint32_t a_attackerID, std::uint64_t a_nowMs = 0u) noexcept
        {
            if (a_attackerID == 0u) {
                return;
            }
            for (auto& s : slots_) {
                if (s.attackerID == a_attackerID) {
                    const bool hadActiveNode = s.hasAim || s.hasRange || s.activelyShooting;
                    s.hasAim = false;
                    s.aimCost = 0;
                    s.aimExpireMs = 0u;
                    s.hasRange = false;
                    s.rangeCost = 0;
                    s.rangeExpireMs = 0u;
                    s.activelyShooting = false;
                    if (hadActiveNode) {
                        s.lastExitMs = a_nowMs;
                        s.hasExitedOnce = true;
                    }
                }
            }
        }

        bool RevokeActor(std::uint32_t a_attackerID) noexcept
        {
            if (a_attackerID == 0u) {
                return false;
            }
            bool changed = false;
            for (auto& s : slots_) {
                if (s.attackerID == a_attackerID) {
                    if (s.hasAim || s.hasRange) {
                        changed = true;
                    }
                    s.hasAim = false;
                    s.aimCost = 0;
                    s.aimExpireMs = 0u;
                    s.hasRange = false;
                    s.activelyShooting = false;
                    s.rangeCost = 0;
                    s.rangeExpireMs = 0u;
                }
            }
            return changed;
        }

    private:
        [[nodiscard]] static float ScoreRangedWaiter(
            const RangedSlot& a_slot,
            std::uint64_t a_nowMs,
            std::uint64_t a_rotateMs) noexcept
        {
            const float desiredSec = std::max(0.5f, static_cast<float>(a_rotateMs) * 0.001f);
            const float sinceShotSec =
                !a_slot.hasShotOnce
                    ? (desiredSec * 6.0f)
                    : (a_nowMs > a_slot.lastShotMs ? static_cast<float>(a_nowMs - a_slot.lastShotMs) * 0.001f : 0.0f);
            const float aimWaitSec =
                a_slot.aimStartMs > 0u && a_nowMs > a_slot.aimStartMs
                    ? static_cast<float>(a_nowMs - a_slot.aimStartMs) * 0.001f
                    : 0.0f;
            return 100.0f +
                   100.0f * std::clamp(sinceShotSec / desiredSec, 0.0f, 6.0f) +
                   15.0f * std::clamp(aimWaitSec / 2.0f, 0.0f, 2.0f);
        }

        [[nodiscard]] RangedSlot* FindOrAcquireSlot(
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
                    s = RangedSlot{};
                    s.attackerID = a_attackerID;
                    s.targetID = a_targetID;
                    s.aimStartMs = a_nowMs;
                    return &s;
                }
            }

            std::size_t victimIdx = slots_.size();
            std::uint64_t oldest = UINT64_MAX;
            for (std::size_t i = 0; i < slots_.size(); ++i) {
                if (slots_[i].hasAim || slots_[i].hasRange) {
                    continue;
                }
                const std::uint64_t stamp = std::max(slots_[i].lastFireRequestMs, slots_[i].lastShotMs);
                if (stamp < oldest) {
                    oldest = stamp;
                    victimIdx = i;
                }
            }
            if (victimIdx >= slots_.size()) {
                return nullptr;
            }
            auto& victim = slots_[victimIdx];
            victim = RangedSlot{};
            victim.attackerID = a_attackerID;
            victim.targetID = a_targetID;
            victim.aimStartMs = a_nowMs;
            return &victim;
        }

        [[nodiscard]] VolleyTargetWindow* FindOrAcquireWindow(std::uint32_t a_targetID, std::uint64_t a_nowMs) noexcept
        {
            std::size_t freeIdx = windows_.size();
            std::size_t oldestIdx = 0u;
            std::uint64_t oldestMs = UINT64_MAX;
            for (std::size_t i = 0u; i < windows_.size(); ++i) {
                if (windows_[i].targetID == a_targetID) {
                    return &windows_[i];
                }
                if (windows_[i].targetID == 0u && freeIdx == windows_.size()) {
                    freeIdx = i;
                }
                if (windows_[i].windowStartMs < oldestMs) {
                    oldestMs = windows_[i].windowStartMs;
                    oldestIdx = i;
                }
            }
            auto& w = windows_[freeIdx < windows_.size() ? freeIdx : oldestIdx];
            w = VolleyTargetWindow{ a_targetID, a_nowMs, 0u };
            return &w;
        }

        std::array<RangedSlot, MAX_RANGED_SLOTS> slots_{};
        std::array<VolleyTargetWindow, MAX_VOLLEY_TARGETS> windows_{};
    };
}
