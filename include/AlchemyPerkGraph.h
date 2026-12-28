#pragma once

#include <cstdint>

namespace AlchemyPerkGraph
{
    struct CachedPerkScaling
    {
        std::uint32_t ownedRanks{ 0 };
        std::uint32_t totalRanks{ 0 };
        float rankRatio{ 0.0f };
        float alchemySkill{ 15.0f };
    };

    // Walks ActorValueList::GetActorValueInfo(ActorValue::kAlchemy)->perkTree once on kDataLoaded.
    void BuildFromAlchemyTree();

    // Registers MenuOpenCloseEvent listener refreshing cached Alchemy perk ranks on StatsMenu close.
    void RegisterSink();

    // Recomputes owned Alchemy perk ranks and current Alchemy skill on load, new game, StatsMenu close, or potion intake.
    void RefreshPlayerState() noexcept;

    [[nodiscard]] CachedPerkScaling ReadCachedState() noexcept;
}
