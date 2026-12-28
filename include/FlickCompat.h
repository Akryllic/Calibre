#pragma once

#include <atomic>
#include <cstdint>

#include <FUCK_API.h>

// Runtime ABI version gating over FLICK's append-only FUCK_Interface table (Fuzzlesz/FUCK_API/FUCK_API.h:436-446,945-957).
// Keeps v7 as the minimum host floor while enabling v8 game-font faces and v9 themed primitives on newer hosts.

namespace FlickCompat
{
    namespace Detail
    {
        inline std::atomic<int> g_apiVersion{ 0 };
    }

    inline void CacheVersion() noexcept
    {
        const auto* iface = FUCK::GetInterface();
        Detail::g_apiVersion.store(iface ? static_cast<int>(iface->version) : 0, std::memory_order_release);
    }

    [[nodiscard]] inline int ApiVersion() noexcept
    {
        return Detail::g_apiVersion.load(std::memory_order_acquire);
    }

    [[nodiscard]] inline bool HasV8() noexcept
    {
        return ApiVersion() >= 8;
    }

    [[nodiscard]] inline bool HasV9() noexcept
    {
        return ApiVersion() >= 9;
    }
}
