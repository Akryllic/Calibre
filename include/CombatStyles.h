#pragma once

#include <cstdint>

#include "CalibreAPI.h"
#include "Settings.h"

namespace CombatStyles
{
    struct GroupCombatPreview
    {
        bool valid{ false };
        bool groupCombatActive{ true };
        bool stylesNormalized{ false };
        bool playerSeizureActive{ false };
        std::int32_t playerMeleePoolUsed{ 0 };
        std::int32_t playerMeleePoolCap{ 100 };
        std::int32_t playerRangePoolUsed{ 0 };
        std::int32_t playerRangePoolCap{ 100 };
        std::uint32_t activeMeleeAttackers{ 0 };
        std::uint32_t activeRangedAimers{ 0 };
        std::uint32_t pendingGagAlarms{ 0 };
        std::uint32_t capturedStyleCount{ 0 };
    };

    void CaptureBaselines();
    void ResetTransientState() noexcept;
    void ApplyOnMainThread(const Settings::RuntimeTuning& a_tuning);

    void SyncActorRingState(RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;
    void ClearActorRingState(RE::Actor* a_actor) noexcept;
    void TickActorFromRegenHook(RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;
    void FlushDirtyRingStatesOnMainThread() noexcept;

    [[nodiscard]] std::uint8_t QueryActorRingState(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;
    void QueryActorGroupCombatState(RE::Actor* a_actor, CalibreGroupCombatState& a_outState) noexcept;

    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] GroupCombatPreview ReadPlayerPreview() noexcept;
}
