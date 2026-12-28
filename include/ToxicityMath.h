#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ToxicityMath
{
    constexpr std::size_t MAX_PERK_TREE_NODES = 1024u;
    constexpr std::size_t MAX_NEXT_PERK_CHAIN = 32u;

    struct EffectiveToxicityParams
    {
        float effectiveSafeThresholdPct{ 50.0f };
        float effectiveSafeThresholdPoints{ 50.0f };
        float effectiveMaxToxicity{ 100.0f };
        float effectiveDecayPerSec{ 0.55f };
        float effectiveRankRatio{ 0.0f };
    };

    // Performs an iterative diamond- and cycle-safe BFS over an Alchemy perk tree and BGSPerk::nextPerk rank chains.
    template <class NodeT, class PerkT, class ChildrenRangeFn, class NodePerkFn, class NextPerkFn, class PerkIdFn, class IsPlayableFn>
    [[nodiscard]] inline std::vector<PerkT*> TraversePerkTreeRanks(
        const NodeT* a_root,
        ChildrenRangeFn&& a_getChildren,
        NodePerkFn&& a_getNodePerk,
        NextPerkFn&& a_getNextPerk,
        PerkIdFn&& a_getPerkId,
        IsPlayableFn&& a_isPlayableRank,
        std::size_t* a_outVisitedNodeCount = nullptr)
    {
        std::vector<PerkT*> collected;
        if (!a_root) {
            if (a_outVisitedNodeCount) {
                *a_outVisitedNodeCount = 0u;
            }
            return collected;
        }

        std::vector<const NodeT*> queue;
        std::vector<const NodeT*> visitedNodes;
        std::vector<std::uint32_t> visitedIds;
        queue.reserve(64u);
        visitedNodes.reserve(64u);
        visitedIds.reserve(64u);

        queue.push_back(a_root);
        visitedNodes.push_back(a_root);

        std::size_t head = 0u;
        while (head < queue.size() && visitedNodes.size() <= MAX_PERK_TREE_NODES) {
            const NodeT* node = queue[head++];
            if (!node) {
                continue;
            }

            std::size_t chainSteps = 0u;
            for (PerkT* p = a_getNodePerk(node);
                 p != nullptr && chainSteps < MAX_NEXT_PERK_CHAIN;
                 p = a_getNextPerk(p), ++chainSteps) {
                const std::uint32_t fid = static_cast<std::uint32_t>(a_getPerkId(p));
                if (fid == 0u) {
                    continue;
                }
                if (std::find(visitedIds.begin(), visitedIds.end(), fid) != visitedIds.end()) {
                    break;
                }
                visitedIds.push_back(fid);
                if (a_isPlayableRank(p)) {
                    collected.push_back(p);
                }
            }

            for (const NodeT* child : a_getChildren(node)) {
                if (!child) {
                    continue;
                }
                if (visitedNodes.size() >= MAX_PERK_TREE_NODES) {
                    break;
                }
                if (std::find(visitedNodes.begin(), visitedNodes.end(), child) == visitedNodes.end()) {
                    visitedNodes.push_back(child);
                    queue.push_back(child);
                }
            }
        }

        if (a_outVisitedNodeCount) {
            *a_outVisitedNodeCount = visitedNodes.size();
        }
        return collected;
    }

    [[nodiscard]] inline float ComputeAlchemySkillRatio(float a_alchemySkill) noexcept
    {
        if (!std::isfinite(a_alchemySkill)) {
            return 0.0f;
        }
        return std::clamp((a_alchemySkill - 15.0f) / 85.0f, 0.0f, 1.0f);
    }

    [[nodiscard]] inline EffectiveToxicityParams ComputeEffectiveToxicityParams(
        bool a_autoScaleFromPerks,
        float a_perkRankRatio,
        float a_alchemySkill,
        float a_baseMaxTox,
        float a_perkMaxBonus,
        float a_baseSafePct,
        float a_perkSafeBonusPct,
        float a_safeHardCapPct,
        float a_baseDecayPerSec,
        float a_outOfCombatDecayMult,
        float a_skillMaxDecayBonusMult,
        float a_avgThresholdBonusPct,
        float a_avgMaxBonus,
        float a_avgDecayMultBonus,
        bool a_inCombat) noexcept
    {
        EffectiveToxicityParams out{};
        const float r = a_autoScaleFromPerks && std::isfinite(a_perkRankRatio)
                            ? std::clamp(a_perkRankRatio, 0.0f, 1.0f)
                            : 0.0f;
        const float s = ComputeAlchemySkillRatio(a_alchemySkill);

        const float hardCapPct = std::clamp(
            std::isfinite(a_safeHardCapPct) ? a_safeHardCapPct : 85.0f,
            25.0f,
            100.0f);
        const float rawSafePct =
            (std::isfinite(a_baseSafePct) ? a_baseSafePct : 50.0f) +
            (std::isfinite(a_perkSafeBonusPct) ? a_perkSafeBonusPct : 25.0f) * r +
            (std::isfinite(a_avgThresholdBonusPct) ? a_avgThresholdBonusPct : 0.0f);

        out.effectiveRankRatio = r;
        out.effectiveSafeThresholdPct = std::clamp(rawSafePct, 25.0f, hardCapPct);
        out.effectiveMaxToxicity = std::max(
            10.0f,
            (std::isfinite(a_baseMaxTox) ? a_baseMaxTox : 100.0f) +
                (std::isfinite(a_perkMaxBonus) ? a_perkMaxBonus : 30.0f) * r +
                (std::isfinite(a_avgMaxBonus) ? a_avgMaxBonus : 0.0f));
        out.effectiveSafeThresholdPoints = (out.effectiveSafeThresholdPct * 0.01f) * out.effectiveMaxToxicity;

        const float baseDecay = std::isfinite(a_baseDecayPerSec) ? std::max(0.0f, a_baseDecayPerSec) : 0.55f;
        const float skillBonus = std::isfinite(a_skillMaxDecayBonusMult) ? std::max(0.0f, a_skillMaxDecayBonusMult) : 0.35f;
        const float avgDecayMult = std::max(
            0.10f,
            1.0f + (std::isfinite(a_avgDecayMultBonus) ? a_avgDecayMultBonus : 0.0f));
        const float oocMult = a_inCombat
                                  ? 1.0f
                                  : std::max(0.10f, std::isfinite(a_outOfCombatDecayMult) ? a_outOfCombatDecayMult : 1.15f);

        out.effectiveDecayPerSec = baseDecay * (1.0f + skillBonus * s) * avgDecayMult * oocMult;
        return out;
    }

    [[nodiscard]] inline float ComputeDecayingAfterSleepHours(float a_decayingTox, float a_elapsedGameHours) noexcept
    {
        const float cleanTox = std::isfinite(a_decayingTox) ? std::max(0.0f, a_decayingTox) : 0.0f;
        if (!std::isfinite(a_elapsedGameHours) || a_elapsedGameHours <= 0.0f) {
            return cleanTox;
        }
        if (a_elapsedGameHours >= 1.0f) {
            return 0.0f;
        }
        return cleanTox * (1.0f - a_elapsedGameHours);
    }

    [[nodiscard]] inline float ComputeOverdoseVitalityDrain(
        float a_totalTox,
        float a_safeThresholdPoints,
        float a_curHp,
        float a_maxHp,
        float a_drainPctPerSec,
        float a_dt,
        bool a_canKill) noexcept
    {
        if (!std::isfinite(a_totalTox) || !std::isfinite(a_safeThresholdPoints) ||
            a_totalTox <= a_safeThresholdPoints) {
            return 0.0f;
        }
        if (!std::isfinite(a_curHp) || !std::isfinite(a_maxHp) ||
            !std::isfinite(a_drainPctPerSec) || !std::isfinite(a_dt) ||
            a_curHp <= 0.0f || a_maxHp <= 0.0f || a_drainPctPerSec <= 0.0f || a_dt <= 0.0f) {
            return 0.0f;
        }

        const float rawDrain = a_maxHp * a_drainPctPerSec * a_dt;
        if (!a_canKill) {
            return a_curHp > 1.0f ? std::min(rawDrain, a_curHp - 1.0f) : 0.0f;
        }
        return rawDrain;
    }

    struct ToxicityHudReading
    {
        float reserved{ 0.0f };
        float decaying{ 0.0f };
        float safeThreshold{ 50.0f };
        float maxToxicity{ 100.0f };
        bool overdosed{ false };
        bool wanted{ false };
        std::uint8_t style{ 0u };
        std::uint8_t backdrop{ 1u };
        bool showEmblem{ true };
        bool showLabel{ true };
    };

    // Packs Toxicity HUD metrics and appearance chrome into one 64-bit word for lock-free render-thread reads.
    [[nodiscard]] inline std::uint64_t PackToxicityHudReading(const ToxicityHudReading& a_in) noexcept
    {
        auto quantize = [](float v) noexcept -> std::uint64_t {
            if (!std::isfinite(v) || v <= 0.0f) {
                return 0u;
            }
            const auto q = static_cast<std::uint64_t>(std::lround(std::clamp(v, 0.0f, 819.1f) * 10.0f));
            return std::min<std::uint64_t>(q, 0x1FFFu);
        };
        const std::uint64_t res = quantize(a_in.reserved);
        const std::uint64_t dec = quantize(a_in.decaying);
        const std::uint64_t safe = quantize(a_in.safeThreshold);
        const std::uint64_t maxV = quantize(a_in.maxToxicity);
        const std::uint64_t backdropBits = static_cast<std::uint64_t>(std::min<std::uint8_t>(a_in.backdrop, 2u)) & 0x3u;
        const std::uint64_t styleBits = static_cast<std::uint64_t>(std::min<std::uint8_t>(a_in.style, 2u)) & 0x3u;
        return res |
               (dec << 13u) |
               (safe << 26u) |
               (maxV << 39u) |
               (static_cast<std::uint64_t>(a_in.overdosed ? 1u : 0u) << 52u) |
               (static_cast<std::uint64_t>(a_in.wanted ? 1u : 0u) << 53u) |
               (backdropBits << 54u) |
               (static_cast<std::uint64_t>(a_in.showEmblem ? 1u : 0u) << 56u) |
               (static_cast<std::uint64_t>(a_in.showLabel ? 1u : 0u) << 57u) |
               (styleBits << 58u);
    }

    [[nodiscard]] inline ToxicityHudReading UnpackToxicityHudReading(std::uint64_t a_bits) noexcept
    {
        ToxicityHudReading out{};
        out.reserved = static_cast<float>(a_bits & 0x1FFFu) * 0.1f;
        out.decaying = static_cast<float>((a_bits >> 13u) & 0x1FFFu) * 0.1f;
        out.safeThreshold = static_cast<float>((a_bits >> 26u) & 0x1FFFu) * 0.1f;
        out.maxToxicity = static_cast<float>((a_bits >> 39u) & 0x1FFFu) * 0.1f;
        out.overdosed = ((a_bits >> 52u) & 1u) != 0u;
        out.wanted = ((a_bits >> 53u) & 1u) != 0u;
        out.backdrop = static_cast<std::uint8_t>((a_bits >> 54u) & 0x3u);
        if (out.backdrop > 2u) {
            out.backdrop = 1u;
        }
        out.showEmblem = ((a_bits >> 56u) & 1u) != 0u;
        out.showLabel = ((a_bits >> 57u) & 1u) != 0u;
        out.style = static_cast<std::uint8_t>((a_bits >> 58u) & 0x3u);
        if (out.style > 2u) {
            out.style = 0u;
        }
        return out;
    }
}
