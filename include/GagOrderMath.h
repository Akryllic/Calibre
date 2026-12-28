#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace GroupCombatMath
{
#if defined(CALIBRE_HOST_FREE_TEST)
    using GagActorHandle = std::uint32_t;
#else
    using GagActorHandle = RE::ActorHandle;
#endif

    constexpr std::size_t MAX_GAG_SLOTS = 16u;
    constexpr std::uint64_t GAG_ALARMED_TTL_MS = 30000u;

    enum class GagInterceptAction : std::uint8_t
    {
        kPassThrough = 0,
        kBuffered = 1,
        kFlushNow = 2
    };

    struct GagOrderEntry
    {
        bool pending{ false };
        bool alarmed{ false };
        std::uint32_t groupID{ 0 };
        std::uint32_t sentryID{ 0 };
        std::uint32_t targetID{ 0 };
        GagActorHandle sentryHandle{};
        GagActorHandle targetHandle{};
        std::uint64_t startMs{ 0 };
        std::uint64_t expireMs{ 0 };
        std::uint64_t alarmedUntilMs{ 0 };
        alignas(8) std::array<std::byte, 0x48> detectionSnapshot{};
    };

    // Fixed-capacity 1.75 s sentry alarm buffer canceled if the spotting sentry dies, staggers, or Guard-Breaks.
    class GagOrderTable
    {
    public:
        void Reset() noexcept
        {
            entries_.fill(GagOrderEntry{});
        }

        [[nodiscard]] std::uint32_t PendingCount() const noexcept
        {
            std::uint32_t count = 0u;
            for (const auto& e : entries_) {
                if (e.pending) {
                    ++count;
                }
            }
            return count;
        }

        [[nodiscard]] bool HasPendingForSentry(
            std::uint32_t a_groupID,
            std::uint32_t a_sentryID,
            std::uint32_t a_targetID,
            std::uint64_t a_nowMs) const noexcept
        {
            if (a_groupID == 0u || a_sentryID == 0u || a_targetID == 0u) {
                return false;
            }
            for (const auto& e : entries_) {
                if (e.pending && e.groupID == a_groupID && e.sentryID == a_sentryID &&
                    e.targetID == a_targetID && a_nowMs < e.expireMs) {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] float PendingSecondsForActor(std::uint32_t a_actorID, std::uint64_t a_nowMs) const noexcept
        {
            if (a_actorID == 0u) {
                return 0.0f;
            }
            float best = 0.0f;
            for (const auto& e : entries_) {
                if (!e.pending || a_nowMs >= e.expireMs) {
                    continue;
                }
                if (e.sentryID == a_actorID || e.targetID == a_actorID) {
                    const float rem = static_cast<float>(e.expireMs - a_nowMs) * 0.001f;
                    best = std::max(best, rem);
                }
            }
            return best;
        }

        [[nodiscard]] GagInterceptAction EvaluateDetection(
            std::uint32_t a_groupID,
            std::uint32_t a_sentryID,
            std::uint32_t a_targetID,
            std::int32_t a_detectLevel,
            bool a_groupAlreadyKnowsTarget,
            std::uint64_t a_nowMs,
            std::uint64_t a_delayMs,
            GagOrderEntry** a_outSlot = nullptr) noexcept
        {
            if (a_outSlot) {
                *a_outSlot = nullptr;
            }
            if (a_groupID == 0u || a_sentryID == 0u || a_targetID == 0u || a_delayMs == 0u || a_detectLevel <= 0) {
                return GagInterceptAction::kPassThrough;
            }

            for (auto& e : entries_) {
                if (!e.pending && e.alarmed && a_nowMs >= e.alarmedUntilMs) {
                    e = GagOrderEntry{};
                }
            }

            GagOrderEntry* existing = nullptr;
            for (auto& e : entries_) {
                if ((e.pending || e.alarmed) && e.groupID == a_groupID && e.targetID == a_targetID) {
                    existing = &e;
                    break;
                }
            }

            if (a_groupAlreadyKnowsTarget) {
                if (existing) {
                    existing->pending = false;
                    existing->alarmed = true;
                    existing->alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                }
                return GagInterceptAction::kPassThrough;
            }

            if (existing) {
                if (existing->alarmed) {
                    existing->alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                    return GagInterceptAction::kPassThrough;
                }

                if (existing->sentryID != a_sentryID) {
                    existing->pending = false;
                    existing->alarmed = true;
                    existing->alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                    return GagInterceptAction::kPassThrough;
                }

                if (a_nowMs >= existing->expireMs) {
                    existing->pending = false;
                    existing->alarmed = true;
                    existing->alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                    return GagInterceptAction::kFlushNow;
                }

                if (a_outSlot) {
                    *a_outSlot = existing;
                }
                return GagInterceptAction::kBuffered;
            }

            GagOrderEntry* freeSlot = nullptr;
            for (auto& e : entries_) {
                if (!e.pending && !e.alarmed) {
                    freeSlot = &e;
                    break;
                }
            }
            if (!freeSlot) {
                for (auto& e : entries_) {
                    if (!e.pending) {
                        freeSlot = &e;
                        break;
                    }
                }
            }
            if (!freeSlot) {
                return GagInterceptAction::kPassThrough;
            }

            *freeSlot = GagOrderEntry{};
            freeSlot->pending = true;
            freeSlot->groupID = a_groupID;
            freeSlot->sentryID = a_sentryID;
            freeSlot->targetID = a_targetID;
            freeSlot->startMs = a_nowMs;
            freeSlot->expireMs = a_nowMs + a_delayMs;
            if (a_outSlot) {
                *a_outSlot = freeSlot;
            }
            return GagInterceptAction::kBuffered;
        }

        bool NeutralizeSentry(std::uint32_t a_sentryID) noexcept
        {
            if (a_sentryID == 0u) {
                return false;
            }
            bool canceled = false;
            for (auto& e : entries_) {
                if (e.pending && e.sentryID == a_sentryID) {
                    e = GagOrderEntry{};
                    canceled = true;
                }
            }
            return canceled;
        }

        [[nodiscard]] std::size_t PopExpired(
            std::uint64_t a_nowMs,
            std::array<GagOrderEntry, MAX_GAG_SLOTS>& a_outExpired) noexcept
        {
            std::size_t count = 0u;
            for (auto& e : entries_) {
                if (e.pending && a_nowMs >= e.expireMs) {
                    a_outExpired[count++] = e;
                    e.pending = false;
                    e.alarmed = true;
                    e.alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                }
            }
            return count;
        }

        // Flushes all pending buffered detections immediately when the player exits stealth.
        [[nodiscard]] std::size_t PopAll(
            std::uint64_t a_nowMs,
            std::array<GagOrderEntry, MAX_GAG_SLOTS>& a_outPopped) noexcept
        {
            std::size_t count = 0u;
            for (auto& e : entries_) {
                if (e.pending) {
                    a_outPopped[count++] = e;
                    e.pending = false;
                    e.alarmed = true;
                    e.alarmedUntilMs = a_nowMs + GAG_ALARMED_TTL_MS;
                }
            }
            return count;
        }

    private:
        std::array<GagOrderEntry, MAX_GAG_SLOTS> entries_{};
    };
}
