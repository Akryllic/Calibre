#pragma once

#include <cstdint>

// Resolves hit body parts and directional impact vectors through Precision's pre-hit callback with zero hot-path allocations or locks.
namespace Locational
{
    enum class Part : std::uint8_t
    {
        Unknown = 0,
        Head = 1,
        Torso = 2,
        Limb = 3
    };

    struct ImpactPacket
    {
        RE::FormID attackerID{ 0u };
        RE::FormID targetID{ 0u };
        std::uint64_t stampMs{ 0u };
        Part part{ Part::Unknown };
        RE::NiPoint3 hitPos{};
        RE::NiPoint3 hitVelocity{};
        bool hasHitPos{ false };
        bool hasVelocity{ false };
        bool valid{ false };
    };

    // Connects to Precision V1 on kDataLoaded; without Precision every hit resolves to Unknown with fallback stagger direction.
    void Register();

    // Consumes the thread-local Precision pre-hit packet once at U01 entry so Crit and Poise share the exact same hit context cleanly.
    struct ScopedHitScope
    {
        ImpactPacket previous{};

        ScopedHitScope(const RE::Actor* a_target, const RE::Actor* a_aggressor) noexcept;
        ~ScopedHitScope() noexcept;

        ScopedHitScope(const ScopedHitScope&) = delete;
        ScopedHitScope& operator=(const ScopedHitScope&) = delete;
    };

    // Returns the body part struck on a_target from the active U01 scope (or consumes any pending packet outside a scope).
    [[nodiscard]] Part PartFor(const RE::Actor* a_target) noexcept;

    // Returns the active U01 Precision impact packet for a_target when available, or nullptr otherwise.
    [[nodiscard]] const ImpactPacket* CurrentImpact(const RE::Actor* a_target) noexcept;

    // Clears any unconsumed thread-local hit packet on save load or new game.
    void Reset() noexcept;

    [[nodiscard]] bool Available() noexcept;
}
