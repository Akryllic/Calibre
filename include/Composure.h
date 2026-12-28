#pragma once

#include <cstdint>

#include "CalibreAPI.h"

namespace Composure
{
    enum class WindUpKind : std::uint8_t
    {
        kNone = 0,
        kPowerAttack,
        kBowDraw,
        kSpellCast
    };

    struct ActorPunishSnapshot
    {
        bool punishActive{ false };
        float punishRemainingSec{ 0.0f };
    };

    void ResetTransientState() noexcept;

    inline constexpr std::uint8_t kAttackKindNormal = 0u;
    inline constexpr std::uint8_t kAttackKindPower = 1u << 0;
    inline constexpr std::uint8_t kAttackKindBash = 1u << 1;

    [[nodiscard]] CalibreComposureBand EvaluateBandForRatio(
        float a_staminaRatio,
        std::int32_t a_composureMode,
        float a_exhaustedThresholdPct) noexcept;
    [[nodiscard]] CalibreComposureBand EvaluateBand(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsExhausted(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] bool IsFresh(const RE::Actor* a_actor) noexcept;

    void RecordPreSwingBand(RE::FormID a_actorID, CalibreComposureBand a_band, std::uint8_t a_attackKindMask) noexcept;
    void ClearPreSwingBand(RE::FormID a_actorID) noexcept;

    [[nodiscard]] CalibreComposureBand EvaluateAttackBand(
        const RE::Actor* a_actor,
        bool a_hasAttackData,
        std::uint8_t a_attackKindMask) noexcept;
    [[nodiscard]] WindUpKind DetectWindUp(const RE::Actor* a_actor) noexcept;
    [[nodiscard]] const char* WindUpLabel(WindUpKind a_kind) noexcept;
    // Aborts active offensive spell casts, bow draws, or power-attack wind-ups on the main game thread.
    void InterruptWindUpOnMainThread(RE::Actor* a_actor, bool a_interruptSpell, bool a_interruptBow, bool a_interruptMelee) noexcept;

    void SetThreadLocalHitBlockTag(RE::FormID a_targetID, bool a_blocked, bool a_blockWithWeapon) noexcept;
    void ClearThreadLocalHitBlockTag() noexcept;

    // Direct in-DLL pre-crit modifier invoked by Crit::Apply before external C-ABI listeners.
    void ApplyPreCritModifiers(CalibrePreCritContext& a_context) noexcept;

    [[nodiscard]] bool TryArmBreak(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        CalibrePostureEventKind a_kind,
        const char* a_subtype,
        float& a_outPunishSec) noexcept;

    [[nodiscard]] bool HasPendingForcedBreak(RE::FormID a_actorID) noexcept;
    [[nodiscard]] bool TryConsumeForcedBreak(RE::FormID a_actorID) noexcept;
    void ClearForcedBreak(RE::FormID a_actorID) noexcept;

    void QueuePendingExtraRegenDelay(RE::FormID a_actorID, float a_extraSeconds) noexcept;
    [[nodiscard]] float TakePendingExtraRegenDelay(RE::FormID a_actorID) noexcept;

    [[nodiscard]] bool TryConsumeCrowdShoveCooldown(RE::FormID a_actorID, float a_cooldownSec) noexcept;
    [[nodiscard]] float GetCachedArmorConditioningMult(RE::Actor* a_actor) noexcept;
    [[nodiscard]] ActorPunishSnapshot QueryPunishSnapshot(const RE::Actor* a_actor) noexcept;
}
