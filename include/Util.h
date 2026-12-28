#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>

#include "logger.h"

namespace Util
{
    [[nodiscard]] inline RE::PlayerCharacter* Player() noexcept
    {
        return RE::PlayerCharacter::GetSingleton();
    }

    // Monotonic millisecond clock used for transient poise, punish, cooldown, and cache expiry windows.
    [[nodiscard]] inline std::uint64_t NowMs() noexcept
    {
        using namespace std::chrono;
        return static_cast<std::uint64_t>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    [[nodiscard]] inline std::uint64_t SecToMs(float a_seconds) noexcept
    {
        if (!std::isfinite(a_seconds) || a_seconds <= 0.0f) {
            return 0u;
        }
        return static_cast<std::uint64_t>(std::llround(a_seconds * 1000.0f));
    }

    [[nodiscard]] inline std::string Who(const RE::Actor* a_actor)
    {
        if (!a_actor) {
            return "none";
        }
        if (const auto* base = a_actor->GetActorBase(); base && base->GetName()) {
            if (const std::string name = base->GetName(); !name.empty()) {
                return name;
            }
        }
        return std::format("{:08X}", a_actor->GetFormID());
    }

    // Applies a spell immediately without crime, projectile travel, or combat-hit events.
    inline void CastOn(RE::SpellItem* a_spell, RE::Actor* a_caster, RE::TESObjectREFR* a_target)
    {
        if (!a_spell || !a_caster) {
            return;
        }
        if (auto* caster = a_caster->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant)) {
            caster->CastSpellImmediate(
                a_spell,
                false,
                a_target ? a_target : a_caster,
                1.0f,
                false,
                0.0f,
                a_caster);
        }
    }

    // Matches Actor::GetActorValueMax (CommonLibSSE-NG/src/RE/A/Actor.cpp:358-362) while guarding null ActorValueOwner.
    [[nodiscard]] inline float GetActorValueMaxSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float maxVal = owner->GetPermanentActorValue(a_av) +
                             a_actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, a_av);
        return std::isfinite(maxVal) && maxVal > 0.0f ? maxVal : 0.0f;
    }

    [[nodiscard]] inline float GetActorValueSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float curVal = owner->GetActorValue(a_av);
        return std::isfinite(curVal) ? curVal : 0.0f;
    }

    [[nodiscard]] inline float GetBaseActorValueSafe(const RE::Actor* a_actor, RE::ActorValue a_av) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float baseVal = owner->GetBaseActorValue(a_av);
        return std::isfinite(baseVal) ? baseVal : 0.0f;
    }

    // Returns [0.0f, 1.0f] Stamina fraction, or 1.0f when maxStamina <= 0 so zero-stamina creatures never divide by zero.
    [[nodiscard]] inline float GetStaminaRatio(const RE::Actor* a_actor) noexcept
    {
        const float maxSp = GetActorValueMaxSafe(a_actor, RE::ActorValue::kStamina);
        if (maxSp <= 0.0f) {
            return 1.0f;
        }
        const float curSp = GetActorValueSafe(a_actor, RE::ActorValue::kStamina);
        return std::clamp(curSp / maxSp, 0.0f, 1.0f);
    }

    // Deducts Stamina via native kDamage modifier clamped at 0.0f and returns the exact amount removed.
    inline float DrainStaminaClamped(RE::Actor* a_actor, float a_amount) noexcept
    {
        if (!a_actor || !std::isfinite(a_amount) || a_amount <= 0.0f) {
            return 0.0f;
        }
        auto* owner = a_actor->AsActorValueOwner();
        if (!owner) {
            return 0.0f;
        }
        const float curSp = owner->GetActorValue(RE::ActorValue::kStamina);
        if (!std::isfinite(curSp) || curSp <= 0.0f) {
            return 0.0f;
        }
        const float spend = std::min(curSp, a_amount);
        owner->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -spend);
        return spend;
    }

    // Applies extra delay directly to HighProcessData::staminaRegenDelay (+0x20, CommonLibSSE-NG/include/RE/H/HighProcessData.h:156).
    inline void AddStaminaRegenDelay(RE::Actor* a_actor, float a_extraSeconds) noexcept
    {
        if (!a_actor || !std::isfinite(a_extraSeconds) || a_extraSeconds <= 0.0f) {
            return;
        }
        if (auto* high = a_actor->GetHighProcess()) {
            const float current = std::isfinite(high->staminaRegenDelay) ? std::max(0.0f, high->staminaRegenDelay) : 0.0f;
            high->staminaRegenDelay = current + a_extraSeconds;
        }
    }

    inline void EnsureMinStaminaRegenDelay(RE::Actor* a_actor, float a_minSeconds) noexcept
    {
        if (!a_actor || !std::isfinite(a_minSeconds) || a_minSeconds <= 0.0f) {
            return;
        }
        if (auto* high = a_actor->GetHighProcess()) {
            const float current = std::isfinite(high->staminaRegenDelay) ? high->staminaRegenDelay : 0.0f;
            if (current < a_minSeconds) {
                high->staminaRegenDelay = a_minSeconds;
            }
        }
    }

    // Verifies the target address lies inside .text and starts on a 5-byte relative CALL opcode (0xE8) before patching.
    [[nodiscard]] inline bool IsCallSite(std::uintptr_t a_site) noexcept
    {
        const auto text = REL::Module::get().segment(REL::Segment::textx);
        if (!a_site || a_site < text.address() || a_site + 5 > text.address() + text.size()) {
            return false;
        }
        return *reinterpret_cast<const std::uint8_t*>(a_site) == 0xE8;
    }

    // Resolves intra-function offsets across 1.5.97 (SE), 1.6.1170 (AE), and 1.7.104 (AE >= 1.6.1179).
    [[nodiscard]] inline std::ptrdiff_t ResolveOffset(
        std::ptrdiff_t a_seOff,
        std::ptrdiff_t a_ae1170Off,
        std::ptrdiff_t a_ae17104Off) noexcept
    {
        const auto& mod = REL::Module::get();
        if (mod.IsAE()) {
            if (mod.version() >= REL::Version(1, 6, 1179)) {
                return a_ae17104Off;
            }
            return a_ae1170Off;
        }
        return a_seOff;
    }
}
