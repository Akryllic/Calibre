#include "PCH.h"
#include "Poise.h"
#include "PoiseInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "ActorScope.h"
#include "ApiInternal.h"
#include "Bridges.h"
#include "Composure.h"
#include "CoreForms.h"
#include "GagOrder.h"
#include "Mitigation.h"
#include "PoiseMath.h"
#include "RangedVolley.h"
#include "Settings.h"
#include "TicketArbiter.h"
#include "Toxicity.h"
#include "Util.h"

namespace
{
    constexpr std::size_t POISE_TABLE_CAPACITY = 64u;
    constexpr float BOSS_BREAK_IMMUNITY_SEC = 3.50f;

    struct PoiseSlot
    {
        std::atomic<RE::FormID> formID{ 0u };
        std::atomic<std::uint32_t> currentPoiseBits{ std::bit_cast<std::uint32_t>(22.0f) };
        std::atomic<std::uint32_t> maxPoiseBits{ std::bit_cast<std::uint32_t>(22.0f) };
        std::atomic<std::uint32_t> regenPerSecBits{ std::bit_cast<std::uint32_t>(8.8f) };
        std::atomic<std::uint64_t> lastDamageMs{ 0u };
        std::atomic<std::uint64_t> lastEvalMs{ 0u };
        std::atomic<std::uint64_t> regenDelayMs{ 2250u };
        std::atomic<std::uint64_t> breakImmunityUntilMs{ 0u };
        std::atomic<std::uint64_t> externalImmunityUntilMs{ 0u };
        std::atomic<std::uint64_t> lastTouchMs{ 0u };
        std::atomic<std::uint32_t> lastStaggerDirBits{ 0u };
        std::atomic<std::uint8_t> lastStaggerTier{ 0u };
        std::atomic<std::uint8_t> initState{ 0u };
        std::atomic_bool poiseBroken{ false };
        std::atomic_bool hyperArmorCached{ false };

        void ClearValues() noexcept
        {
            initState.store(0u, std::memory_order_release);
            currentPoiseBits.store(std::bit_cast<std::uint32_t>(22.0f), std::memory_order_relaxed);
            maxPoiseBits.store(std::bit_cast<std::uint32_t>(22.0f), std::memory_order_relaxed);
            regenPerSecBits.store(std::bit_cast<std::uint32_t>(8.8f), std::memory_order_relaxed);
            lastDamageMs.store(0u, std::memory_order_relaxed);
            lastEvalMs.store(0u, std::memory_order_relaxed);
            regenDelayMs.store(2250u, std::memory_order_relaxed);
            breakImmunityUntilMs.store(0u, std::memory_order_relaxed);
            externalImmunityUntilMs.store(0u, std::memory_order_relaxed);
            lastTouchMs.store(0u, std::memory_order_relaxed);
            lastStaggerDirBits.store(0u, std::memory_order_relaxed);
            lastStaggerTier.store(0u, std::memory_order_relaxed);
            poiseBroken.store(false, std::memory_order_relaxed);
            hyperArmorCached.store(false, std::memory_order_relaxed);
        }
    };

    std::array<PoiseSlot, POISE_TABLE_CAPACITY> g_slots{};
    std::atomic_flag g_tableLock = ATOMIC_FLAG_INIT;
    std::atomic<std::uint64_t> g_loadClampUntilMs{ 0u };

    struct ScopedSpinLock
    {
        std::atomic_flag& flag;

        explicit ScopedSpinLock(std::atomic_flag& a_flag) noexcept : flag(a_flag)
        {
            while (flag.test_and_set(std::memory_order_acquire)) {
                flag.wait(true, std::memory_order_relaxed);
            }
        }

        ~ScopedSpinLock() noexcept
        {
            flag.clear(std::memory_order_release);
            flag.notify_one();
        }
    };

    [[nodiscard]] std::size_t HashSlotIndex(RE::FormID a_id) noexcept
    {
        std::uint32_t h = 2166136261u ^ a_id;
        h *= 16777619u;
        return 1u + (static_cast<std::size_t>(h) % (POISE_TABLE_CAPACITY - 1u));
    }

    [[nodiscard]] PoiseSlot* FindSlot(RE::FormID a_id) noexcept
    {
        if (a_id == 0u) {
            return nullptr;
        }
        if (a_id == 0x14u) {
            return g_slots[0].formID.load(std::memory_order_acquire) == 0x14u ? &g_slots[0] : nullptr;
        }
        const std::size_t start = HashSlotIndex(a_id);
        for (std::size_t offset = 0u; offset < POISE_TABLE_CAPACITY - 1u; ++offset) {
            const std::size_t idx = 1u + ((start - 1u + offset) % (POISE_TABLE_CAPACITY - 1u));
            if (g_slots[idx].formID.load(std::memory_order_acquire) == a_id) {
                return &g_slots[idx];
            }
        }
        return nullptr;
    }

    [[nodiscard]] PoiseSlot* AcquireSlot(RE::FormID a_id, std::uint64_t a_nowMs) noexcept
    {
        if (a_id == 0u) {
            return nullptr;
        }
        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        ScopedSpinLock guard(g_tableLock);
        if (a_id == 0x14u) {
            if (g_slots[0].formID.load(std::memory_order_relaxed) != 0x14u) {
                g_slots[0].ClearValues();
                g_slots[0].lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
                g_slots[0].formID.store(0x14u, std::memory_order_release);
            }
            return &g_slots[0];
        }

        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        const std::size_t start = HashSlotIndex(a_id);
        std::size_t victimIdx = start;
        std::uint64_t oldest = UINT64_MAX;
        for (std::size_t offset = 0u; offset < POISE_TABLE_CAPACITY - 1u; ++offset) {
            const std::size_t idx = 1u + ((start - 1u + offset) % (POISE_TABLE_CAPACITY - 1u));
            if (g_slots[idx].formID.load(std::memory_order_relaxed) == 0u) {
                g_slots[idx].ClearValues();
                g_slots[idx].lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
                g_slots[idx].formID.store(a_id, std::memory_order_release);
                return &g_slots[idx];
            }
            const std::uint64_t touched = g_slots[idx].lastTouchMs.load(std::memory_order_relaxed);
            if (touched < oldest) {
                oldest = touched;
                victimIdx = idx;
            }
        }

        auto& victim = g_slots[victimIdx];
        victim.formID.store(0u, std::memory_order_release);
        victim.ClearValues();
        victim.lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
        victim.formID.store(a_id, std::memory_order_release);
        return &victim;
    }

    void EnsureSlotInitialized(
        PoiseSlot* a_slot,
        float a_maxPoise,
        std::uint64_t a_delayMs,
        float a_regenPerSec,
        std::uint64_t a_nowMs) noexcept
    {
        if (!a_slot) {
            return;
        }
        std::uint8_t state = a_slot->initState.load(std::memory_order_acquire);
        while (state != 2u) {
            if (state == 0u) {
                if (a_slot->initState.compare_exchange_weak(state, 1u, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    a_slot->maxPoiseBits.store(std::bit_cast<std::uint32_t>(a_maxPoise), std::memory_order_relaxed);
                    a_slot->currentPoiseBits.store(std::bit_cast<std::uint32_t>(a_maxPoise), std::memory_order_relaxed);
                    a_slot->regenDelayMs.store(a_delayMs, std::memory_order_relaxed);
                    a_slot->regenPerSecBits.store(std::bit_cast<std::uint32_t>(a_regenPerSec), std::memory_order_relaxed);
                    a_slot->lastEvalMs.store(a_nowMs, std::memory_order_relaxed);
                    a_slot->poiseBroken.store(false, std::memory_order_relaxed);
                    a_slot->initState.store(2u, std::memory_order_release);
                    return;
                }
            } else {
                state = a_slot->initState.load(std::memory_order_acquire);
            }
        }
    }

    void UpdateMaxAndClampCurrentCas(
        PoiseSlot* a_slot,
        float a_newMax,
        std::uint64_t a_delayMs,
        float a_regenPerSec,
        bool a_hyperArmor) noexcept
    {
        if (!a_slot) {
            return;
        }
        const float prevMax = std::bit_cast<float>(a_slot->maxPoiseBits.load(std::memory_order_acquire));
        a_slot->maxPoiseBits.store(std::bit_cast<std::uint32_t>(a_newMax), std::memory_order_release);
        a_slot->regenDelayMs.store(a_delayMs, std::memory_order_relaxed);
        a_slot->regenPerSecBits.store(std::bit_cast<std::uint32_t>(a_regenPerSec), std::memory_order_relaxed);
        a_slot->hyperArmorCached.store(a_hyperArmor, std::memory_order_relaxed);

        std::uint32_t expected = a_slot->currentPoiseBits.load(std::memory_order_acquire);
        for (;;) {
            const float cur = std::bit_cast<float>(expected);
            float next = cur;
            if (!a_slot->poiseBroken.load(std::memory_order_acquire)) {
                if (cur > a_newMax) {
                    next = a_newMax;
                } else if (a_newMax > prevMax && cur >= prevMax - 0.05f) {
                    next = a_newMax;
                }
            }
            const std::uint32_t desired = std::bit_cast<std::uint32_t>(next);
            if (desired == expected ||
                a_slot->currentPoiseBits.compare_exchange_weak(expected, desired, std::memory_order_acq_rel, std::memory_order_acquire)) {
                break;
            }
        }
    }
}

namespace Poise::Detail
{
    ActorPoiseMetrics EvaluateActorMetrics(
        const RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        ActorPoiseMetrics out{};
        if (!a_actor) {
            return out;
        }

        auto* mutableActor = const_cast<RE::Actor*>(a_actor);
        const auto mit = Mitigation::EvaluateActorMitigation(mutableActor, a_tuning);
        out.heavyPlateCoverage = mit.heavyPlateCoverage;
        out.lightCoverage = mit.lightCoverage;
        out.isBoss = ActorScope::IsBossTier(a_actor);

        const float armorWeight = std::isfinite(mit.wornArmorWeight) ? std::max(0.0f, mit.wornArmorWeight) : 0.0f;
        const RE::ActorValue dominantSkillAv =
            mit.heavyPlateCoverage >= mit.lightCoverage ? RE::ActorValue::kHeavyArmor : RE::ActorValue::kLightArmor;
        const float armorSkill = Util::GetActorValueSafe(a_actor, dominantSkillAv);

        float shieldBonus = 0.0f;
        if (const auto* shield = ActorScope::GetEquippedShield(a_actor)) {
            shieldBonus = shield->IsHeavyArmor() ? 18.0f : 10.0f;
        }

        const bool allClothFlesh = mit.allFourCloth && mit.rawArmourRating >= a_tuning.fleshSpellArmourThreshold;
        const float baseMass = a_actor->GetRace() ? a_actor->GetRace()->data.baseMass : 1.0f;

        PoiseMath::MaxPoiseInput in{};
        in.equippedArmorWeight = armorWeight;
        in.heavyPlateCoverage = mit.heavyPlateCoverage;
        in.lightCoverage = mit.lightCoverage;
        in.effectiveArmorSkill = armorSkill;
        in.shieldBonus = shieldBonus;
        in.allClothWithFlesh = allClothFlesh;
        in.raceBaseMass = baseMass;
        in.isBossOrMassive = out.isBoss;
        in.avgMaxBonus = CoreForms::GetPoiseMaxBonus(a_actor);
        in.actorScaleMult = a_actor->IsPlayerRef() ? a_tuning.playerPoiseMult : a_tuning.npcPoiseMult;

        out.maxPoise = PoiseMath::ComputeMaxPoise(in);

        const bool exhausted = Composure::IsExhausted(a_actor);
        const bool overdosed = a_actor->IsPlayerRef() && Toxicity::IsOverdosed();
        const auto rec = PoiseMath::ComputePoiseRecovery(
            out.maxPoise,
            out.heavyPlateCoverage,
            out.lightCoverage,
            a_tuning.poiseRegenDelaySec,
            CoreForms::GetPoiseRegenMultBonus(a_actor),
            exhausted,
            overdosed);
        out.regenDelaySec = rec.delaySec;
        out.regenPerSec = rec.regenPerSec;
        return out;
    }

    bool IsCommittedHyperArmor(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        const auto* state = a_actor->AsActorState();
        if (!state) {
            return false;
        }
        const auto atk = state->GetAttackState();
        if (atk != RE::ATTACK_STATE_ENUM::kSwing && atk != RE::ATTACK_STATE_ENUM::kBash) {
            return false;
        }
        if (a_actor->IsPowerAttacking()) {
            return true;
        }
        if (const auto* rightForm = a_actor->GetEquippedObject(false)) {
            if (const auto* weap = rightForm->As<RE::TESObjectWEAP>()) {
                return weap->IsTwoHandedSword() || weap->IsTwoHandedAxe();
            }
        }
        return false;
    }

    std::uint64_t LoadClampUntilMs() noexcept
    {
        return g_loadClampUntilMs.load(std::memory_order_acquire);
    }

    DeductionOutcome DeductPoiseInternal(
        RE::Actor* a_target,
        RE::Actor* a_aggressor,
        float a_poiseDamage,
        bool a_forceShatter,
        bool a_isGuardOrFrostBreak,
        bool a_isHeavyPowerSlam,
        bool a_hyperArmorAbsorbed,
        float a_staggerDir,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        DeductionOutcome out{};
        if (!a_target || a_target->IsDead() || CoreForms::IsActorExempt(a_target)) {
            return out;
        }

        const std::uint64_t nowMs = Util::NowMs();
        auto* slot = AcquireSlot(a_target->GetFormID(), nowMs);
        if (!slot) {
            return out;
        }

        if (!a_isGuardOrFrostBreak && nowMs < slot->externalImmunityUntilMs.load(std::memory_order_acquire)) {
            return out;
        }

        const auto metrics = EvaluateActorMetrics(a_target, a_tuning);
        const std::uint64_t delayMs = Util::SecToMs(metrics.regenDelaySec);
        EnsureSlotInitialized(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, nowMs);
        UpdateMaxAndClampCurrentCas(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, IsCommittedHyperArmor(a_target));

        const bool unbreakableGuard = !a_isGuardOrFrostBreak && CoreForms::HasUnbreakableGuard(a_target);
        float appliedDmg = 0.0f;
        float overkill = 0.0f;
        bool willBreak = false;

        std::uint32_t expectedBits = slot->currentPoiseBits.load(std::memory_order_acquire);
        for (;;) {
            const float curStored = std::bit_cast<float>(expectedBits);
            const bool brokenStored = slot->poiseBroken.load(std::memory_order_acquire);
            const std::uint64_t lastDmg = slot->lastDamageMs.load(std::memory_order_acquire);
            const std::uint64_t lastEval = slot->lastEvalMs.load(std::memory_order_acquire);
            const std::uint64_t immUntil = slot->breakImmunityUntilMs.load(std::memory_order_acquire);

            const auto eval = PoiseMath::AdvanceLazyPoise(
                curStored,
                metrics.maxPoise,
                brokenStored,
                lastDmg,
                lastEval,
                delayMs,
                immUntil,
                metrics.regenPerSec,
                nowMs);

            if (brokenStored && !eval.poiseBroken) {
                slot->poiseBroken.store(false, std::memory_order_release);
            }
            if (eval.poiseBroken && !a_isGuardOrFrostBreak) {
                return out;
            }

            appliedDmg = a_forceShatter ? std::max(eval.currentPoise, a_poiseDamage) : std::max(0.0f, a_poiseDamage);
            const float next = eval.currentPoise - appliedDmg;
            willBreak = (appliedDmg > 0.0f) && (next <= 0.0f) && !unbreakableGuard;
            overkill = willBreak ? std::max(0.0f, -next) : 0.0f;

            float newCur = eval.currentPoise;
            if (appliedDmg > 0.0f) {
                newCur = willBreak ? 0.0f : (next > 0.0f ? next : 1.0f);
            }

            const std::uint32_t desiredBits = std::bit_cast<std::uint32_t>(newCur);
            if (slot->currentPoiseBits.compare_exchange_weak(
                    expectedBits, desiredBits, std::memory_order_acq_rel, std::memory_order_acquire)) {
                break;
            }
        }

        slot->lastEvalMs.store(nowMs, std::memory_order_release);
        if (appliedDmg <= 0.0f) {
            return out;
        }
        slot->lastDamageMs.store(nowMs, std::memory_order_release);

        if (!willBreak) {
            if (appliedDmg >= 0.35f * metrics.maxPoise || a_hyperArmorAbsorbed) {
                out.heavyNonBreak = true;
                Bridges::FlashPoiseSpecialBar(a_target, false);
            }
            return out;
        }

        // Arbitrate a single break winner across concurrent job-thread and main-thread hits.
        const bool alreadyBroken = slot->poiseBroken.exchange(true, std::memory_order_acq_rel);
        if (alreadyBroken && !a_isGuardOrFrostBreak) {
            return out;
        }

        const auto tier = PoiseMath::SelectBreakTier(
            overkill,
            appliedDmg,
            metrics.maxPoise,
            a_isHeavyPowerSlam,
            a_isGuardOrFrostBreak);
        const float immSec = metrics.isBoss ? std::max(BOSS_BREAK_IMMUNITY_SEC, a_tuning.poiseBreakImmunitySec)
                                            : a_tuning.poiseBreakImmunitySec;

        slot->breakImmunityUntilMs.store(nowMs + Util::SecToMs(immSec), std::memory_order_release);
        slot->lastStaggerTier.store(tier.tier, std::memory_order_relaxed);
        slot->lastStaggerDirBits.store(std::bit_cast<std::uint32_t>(a_staggerDir), std::memory_order_relaxed);

        if (!a_isGuardOrFrostBreak) {
            if (a_tuning.groupCombatEnabled) {
                TicketArbiter::OnActorInterrupted(a_target);
                RangedVolley::OnActorInterrupted(a_target);
                GagOrder::OnSentryNeutralized(a_target);
            }

            // Flash Stamina bar on break (covers Mode 0 Toxicity-only users); never emit duplicate FlashActorSpecialBar at <= 0 (ersh1/TrueHUD/swf/Widgets/TrueHUD_PlayerWidget.as:738-746).
            Bridges::FlashStaminaOnBreak(a_target);

            CalibrePostureEvent ev{};
            ev.apiVersion = CALIBRE_API_VERSION;
            ev.kind = kCalibrePostureEvent_PoiseBreak;
            ev.target = a_target;
            ev.aggressor = a_aggressor;
            ev.windowDurationSec = immSec;
            ev.magnitude = tier.staggerMag;
            Api::DispatchPostureEvent(ev, metrics.isBoss ? "Boss" : (a_target->IsPlayerRef() ? "Player" : "NPC"));
        }

        if (a_tuning.staggerBreakCrowdShove &&
            a_target->IsPlayerRef() &&
            Composure::TryConsumeCrowdShoveCooldown(a_target->GetFormID(), a_tuning.crowdShoveCooldownSec)) {
            QueueCrowdShove(a_target, a_tuning.crowdShoveRadius, a_tuning.crowdShoveSpeedMps);
        }

        out.broke = true;
        out.tier = tier.tier;
        out.staggerMag = tier.staggerMag;
        out.staggerDir = a_staggerDir;
        return out;
    }

    void RestorePoiseFraction(RE::Actor* a_actor, float a_fraction, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || !std::isfinite(a_fraction) || a_fraction <= 0.0f) {
            return;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (auto* slot = AcquireSlot(a_actor->GetFormID(), nowMs)) {
            const auto metrics = EvaluateActorMetrics(a_actor, a_tuning);
            const std::uint64_t delayMs = Util::SecToMs(metrics.regenDelaySec);
            EnsureSlotInitialized(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, nowMs);
            UpdateMaxAndClampCurrentCas(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, IsCommittedHyperArmor(a_actor));

            std::uint32_t expectedBits = slot->currentPoiseBits.load(std::memory_order_acquire);
            for (;;) {
                const float cur = std::bit_cast<float>(expectedBits);
                const float restored = std::min(metrics.maxPoise, std::max(0.0f, cur) + a_fraction * metrics.maxPoise);
                const std::uint32_t desiredBits = std::bit_cast<std::uint32_t>(restored);
                if (slot->currentPoiseBits.compare_exchange_weak(
                        expectedBits, desiredBits, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    break;
                }
            }
            slot->poiseBroken.store(false, std::memory_order_release);
            slot->lastEvalMs.store(nowMs, std::memory_order_release);
        }
    }
}

namespace Poise
{
    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_tableLock);
        for (auto& slot : g_slots) {
            slot.formID.store(0u, std::memory_order_release);
            slot.ClearValues();
        }
        ArmLoadSpikeClamp(2000u);
        Direction::ClearThreadLocalOverride();
    }

    void ArmLoadSpikeClamp(std::uint64_t a_durationMs) noexcept
    {
        const std::uint64_t until = Util::NowMs() + a_durationMs;
        std::uint64_t cur = g_loadClampUntilMs.load(std::memory_order_acquire);
        while (until > cur && !g_loadClampUntilMs.compare_exchange_weak(cur, until, std::memory_order_acq_rel)) {
        }
    }

    bool ApplyDirectPoiseDamage(RE::Actor* a_target, RE::Actor* a_aggressor, float a_poiseDamage, bool a_allowStagger) noexcept
    {
        if (!a_target || !std::isfinite(a_poiseDamage) || a_poiseDamage <= 0.0f) {
            return false;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled) {
            return false;
        }
        const float dir = Direction::ResolveStaggerDirection(a_target, a_aggressor, false);
        const auto res = Detail::DeductPoiseInternal(
            a_target, a_aggressor, a_poiseDamage, false, false, false, false, dir, tuning);
        if (res.broke && a_allowStagger) {
            Detail::FireDirectionalStagger(a_target, a_aggressor, res.staggerMag, res.staggerDir);
        }
        return res.broke;
    }

    void GrantPoiseImmunity(RE::FormID a_actorID, float a_durationSec) noexcept
    {
        if (a_actorID == 0u || !std::isfinite(a_durationSec) || a_durationSec <= 0.0f) {
            return;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (auto* slot = AcquireSlot(a_actorID, nowMs)) {
            EnsureSlotInitialized(slot, PoiseMath::kMinMaxPoise, 2250u, 8.8f, nowMs);
            const std::uint64_t nextUntil = nowMs + Util::SecToMs(a_durationSec);
            std::uint64_t curUntil = slot->externalImmunityUntilMs.load(std::memory_order_acquire);
            while (nextUntil > curUntil &&
                   !slot->externalImmunityUntilMs.compare_exchange_weak(curUntil, nextUntil, std::memory_order_acq_rel)) {
            }
        }
    }

    void SyncPlayerMetricsOnMainThread(RE::Actor* a_player) noexcept
    {
        if (!a_player || !a_player->IsPlayerRef()) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        const std::uint64_t nowMs = Util::NowMs();
        auto* slot = AcquireSlot(0x14u, nowMs);
        if (!slot) {
            return;
        }
        const auto metrics = Detail::EvaluateActorMetrics(a_player, tuning);
        const std::uint64_t delayMs = Util::SecToMs(metrics.regenDelaySec);
        EnsureSlotInitialized(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, nowMs);
        UpdateMaxAndClampCurrentCas(slot, metrics.maxPoise, delayMs, metrics.regenPerSec, Detail::IsCommittedHyperArmor(a_player));
    }

    // Pure lock-free atomic slot read safe from any thread (TrueHUD, C-ABI v1/v2, and FLICK UI).
    void QueryActorPoiseState(const RE::Actor* a_actor, CalibrePoiseState& a_outState) noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool active = tuning.enabled && tuning.staminaEnabled && tuning.poiseEnabled;
        a_outState.poiseActive = active;
        if (!a_actor) {
            return;
        }

        const auto* slot = FindSlot(a_actor->GetFormID());
        if (!active || !slot || slot->initState.load(std::memory_order_acquire) != 2u) {
            a_outState.maxPoise = PoiseMath::kMinMaxPoise;
            a_outState.currentPoise = PoiseMath::kMinMaxPoise;
            a_outState.hyperArmorActive = false;
            return;
        }

        const std::uint64_t nowMs = Util::NowMs();
        const float maxP = std::max(PoiseMath::kMinMaxPoise, std::bit_cast<float>(slot->maxPoiseBits.load(std::memory_order_acquire)));
        const float storedCur = std::bit_cast<float>(slot->currentPoiseBits.load(std::memory_order_acquire));
        const float regenPerSec = std::max(0.0f, std::bit_cast<float>(slot->regenPerSecBits.load(std::memory_order_acquire)));
        const bool storedBroken = slot->poiseBroken.load(std::memory_order_acquire);
        const std::uint64_t lastDmg = slot->lastDamageMs.load(std::memory_order_acquire);
        const std::uint64_t lastEval = slot->lastEvalMs.load(std::memory_order_acquire);
        const std::uint64_t delayMs = slot->regenDelayMs.load(std::memory_order_acquire);
        const std::uint64_t immUntil = slot->breakImmunityUntilMs.load(std::memory_order_acquire);
        const std::uint64_t extImmUntil = slot->externalImmunityUntilMs.load(std::memory_order_acquire);

        const auto lazy = PoiseMath::AdvanceLazyPoise(
            storedCur, maxP, storedBroken, lastDmg, lastEval, delayMs, immUntil, regenPerSec, nowMs);
        a_outState.maxPoise = maxP;
        a_outState.currentPoise = lazy.currentPoise;
        a_outState.poiseBroken = lazy.poiseBroken;
        a_outState.hyperArmorActive = slot->hyperArmorCached.load(std::memory_order_relaxed);
        a_outState.lastStaggerTier = slot->lastStaggerTier.load(std::memory_order_relaxed);
        a_outState.lastStaggerDirection = std::bit_cast<float>(slot->lastStaggerDirBits.load(std::memory_order_relaxed));

        float remImmSec = 0.0f;
        if (lazy.poiseBroken && nowMs < immUntil) {
            remImmSec = static_cast<float>(immUntil - nowMs) * 0.001f;
        }
        if (nowMs < extImmUntil) {
            remImmSec = std::max(remImmSec, static_cast<float>(extImmUntil - nowMs) * 0.001f);
        }
        a_outState.breakImmunityRemainingSec = remImmSec;

        if (!lazy.poiseBroken && lazy.currentPoise < maxP && lastDmg > 0u && nowMs < (lastDmg + delayMs)) {
            a_outState.regenDelayRemainingSec = static_cast<float>((lastDmg + delayMs) - nowMs) * 0.001f;
        }
    }
}
