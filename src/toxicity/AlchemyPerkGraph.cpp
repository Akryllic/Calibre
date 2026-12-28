#include "PCH.h"
#include "AlchemyPerkGraph.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>

#include "Toxicity.h"
#include "ToxicityHud.h"
#include "ToxicityMath.h"
#include "Util.h"
#include "logger.h"

namespace
{
    std::vector<RE::BGSPerk*> g_alchemyPerks;
    std::atomic<std::uint32_t> g_ownedRanks{ 0 };
    std::atomic<std::uint32_t> g_totalRanks{ 0 };
    std::atomic<float> g_rankRatio{ 0.0f };
    std::atomic<float> g_alchemySkill{ 15.0f };

    [[nodiscard]] bool IsPlayableNonHiddenPerk(const RE::BGSPerk* a_perk) noexcept
    {
        if (!a_perk || a_perk->GetFormID() == 0) {
            return false;
        }
        // Filter out non-playable and hidden internal perks (CommonLibSSE-NG/include/RE/B/BGSPerk.h:22-23,38-39).
        if (!a_perk->data.playable || a_perk->data.hidden) {
            return false;
        }
        if ((a_perk->formFlags & RE::BGSPerk::RecordFlags::kNonPlayable) != 0 ||
            (a_perk->formFlags & RE::BGSPerk::RecordFlags::kDeleted) != 0) {
            return false;
        }
        return true;
    }

    class StatsMenuCloseSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
    {
    public:
        static StatsMenuCloseSink* GetSingleton() noexcept
        {
            static StatsMenuCloseSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::MenuOpenCloseEvent* a_event,
            RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
        {
            if (a_event && !a_event->opening && a_event->menuName == RE::StatsMenu::MENU_NAME) {
                AlchemyPerkGraph::RefreshPlayerState();
                Toxicity::RefreshPlayerPreviewOnMainThread();
                ToxicityHud::SyncOnMainThread();
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };
}

namespace AlchemyPerkGraph
{
    void BuildFromAlchemyTree()
    {
        g_alchemyPerks.clear();

        // Introspects kAlchemy perkTree at runtime without AVIF record edits (CommonLibSSE-NG/include/RE/A/ActorValueList.h:17, CommonLibSSE-NG/include/RE/A/ActorValueInfo.h:166).
        const auto* avInfo = RE::ActorValueList::GetActorValueInfo(RE::ActorValue::kAlchemy);
        const auto* root = avInfo ? avInfo->perkTree : nullptr;
        if (!root) {
            g_totalRanks.store(0u, std::memory_order_release);
            g_ownedRanks.store(0u, std::memory_order_release);
            g_rankRatio.store(0.0f, std::memory_order_release);
            logger::warn("AlchemyPerkGraph: ActorValue::kAlchemy perkTree is null; perk scaling defaults to 0 ranks.");
            return;
        }

        std::size_t visitedNodes = 0u;
        // Traverses BGSSkillPerkTreeNode::children (+0x10), perk (+0x40), and BGSPerk::nextPerk (+0x78) (CommonLibSSE-NG/include/RE/B/BGSSkillPerkTreeNode.h:25-29, CommonLibSSE-NG/include/RE/B/BGSPerk.h:94).
        g_alchemyPerks = ToxicityMath::TraversePerkTreeRanks<RE::BGSSkillPerkTreeNode, RE::BGSPerk>(
            root,
            [](const RE::BGSSkillPerkTreeNode* a_node) -> const RE::BSTArray<RE::BGSSkillPerkTreeNode*>& {
                return a_node->children;
            },
            [](const RE::BGSSkillPerkTreeNode* a_node) -> RE::BGSPerk* {
                return a_node->perk;
            },
            [](RE::BGSPerk* a_perk) -> RE::BGSPerk* {
                return a_perk->nextPerk;
            },
            [](const RE::BGSPerk* a_perk) -> std::uint32_t {
                return a_perk->GetFormID();
            },
            [](const RE::BGSPerk* a_perk) -> bool {
                return IsPlayableNonHiddenPerk(a_perk);
            },
            std::addressof(visitedNodes));

        const auto total = static_cast<std::uint32_t>(g_alchemyPerks.size());
        g_totalRanks.store(total, std::memory_order_release);
        g_ownedRanks.store(0u, std::memory_order_release);
        g_rankRatio.store(0.0f, std::memory_order_release);
        logger::info(
            "AlchemyPerkGraph: indexed {} playable non-hidden Alchemy perk ranks across {} tree nodes.",
            total,
            visitedNodes);
    }

    void RegisterSink()
    {
        if (auto* ui = RE::UI::GetSingleton()) {
            ui->AddEventSink(StatsMenuCloseSink::GetSingleton());
        }
    }

    void RefreshPlayerState() noexcept
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return;
        }

        const float skill = std::max(0.0f, Util::GetActorValueSafe(player, RE::ActorValue::kAlchemy));
        g_alchemySkill.store(skill, std::memory_order_release);

        const auto total = static_cast<std::uint32_t>(g_alchemyPerks.size());
        g_totalRanks.store(total, std::memory_order_release);
        if (total == 0u) {
            g_ownedRanks.store(0u, std::memory_order_release);
            g_rankRatio.store(0.0f, std::memory_order_release);
            return;
        }

        std::uint32_t owned = 0u;
        for (auto* perk : g_alchemyPerks) {
            if (perk && player->HasPerk(perk)) {
                ++owned;
            }
        }

        const float ratio = std::clamp(
            static_cast<float>(owned) / static_cast<float>(std::max<std::uint32_t>(1u, total)),
            0.0f,
            1.0f);
        g_ownedRanks.store(owned, std::memory_order_release);
        g_rankRatio.store(ratio, std::memory_order_release);
    }

    CachedPerkScaling ReadCachedState() noexcept
    {
        CachedPerkScaling out{};
        out.ownedRanks = g_ownedRanks.load(std::memory_order_acquire);
        out.totalRanks = g_totalRanks.load(std::memory_order_acquire);
        out.rankRatio = g_rankRatio.load(std::memory_order_acquire);
        out.alchemySkill = g_alchemySkill.load(std::memory_order_acquire);
        return out;
    }
}
