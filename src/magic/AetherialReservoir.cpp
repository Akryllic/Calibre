#include "PCH.h"
#include "AetherialReservoir.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

#include "CoreForms.h"
#include "Poise.h"
#include "Settings.h"
#include "SpellStamina.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t RESERVOIR_TABLE_CAPACITY = 64u;
    constexpr std::uint64_t PENDING_SPELL_REFUND_TTL_MS = 2500u;
    constexpr std::uint64_t PENDING_SHOUT_TRIM_TTL_MS = 3000u;
    constexpr std::uint64_t REAP_STALE_SLOTS_INTERVAL_MS = 1000u;
    constexpr float MAX_DECAY_DT = 0.25f;

    struct ReservoirSlot
    {
        std::atomic<RE::FormID> formID{ 0 };
        std::atomic<std::uint64_t> lastTouchMs{ 0 };
        std::atomic<std::uint64_t> lastCombatOrDepositMs{ 0 };
        std::atomic<std::uint64_t> lastConcAbsorbMs{ 0 };
        std::atomic<std::uint64_t> vfxReadyMs{ 0 };
        std::atomic<float> current{ 0.0f };
        std::atomic<float> pendingMagickaRefund{ 0.0f };
        std::atomic<std::uint64_t> pendingRefundExpireMs{ 0 };
        std::atomic<float> pendingShoutTrimFrac{ 0.0f };
        std::atomic<float> pendingShoutSpent{ 0.0f };
        std::atomic<std::uint64_t> pendingShoutExpireMs{ 0 };
        std::atomic_bool countedActive{ false };
        std::atomic_bool avgDirty{ false };

        void ClearValues() noexcept
        {
            lastCombatOrDepositMs.store(0u, std::memory_order_relaxed);
            lastConcAbsorbMs.store(0u, std::memory_order_relaxed);
            vfxReadyMs.store(0u, std::memory_order_relaxed);
            current.store(0.0f, std::memory_order_relaxed);
            pendingMagickaRefund.store(0.0f, std::memory_order_relaxed);
            pendingRefundExpireMs.store(0u, std::memory_order_relaxed);
            pendingShoutTrimFrac.store(0.0f, std::memory_order_relaxed);
            pendingShoutSpent.store(0.0f, std::memory_order_relaxed);
            pendingShoutExpireMs.store(0u, std::memory_order_relaxed);
            countedActive.store(false, std::memory_order_relaxed);
            avgDirty.store(false, std::memory_order_relaxed);
        }
    };

    std::array<ReservoirSlot, RESERVOIR_TABLE_CAPACITY> g_slots{};
    std::atomic_flag g_tableLock = ATOMIC_FLAG_INIT;
    // Short-circuits TickActorFromRegenHook on a single relaxed load whenever zero actors hold Reservoir charge or pending cast discharges.
    std::atomic<std::uint32_t> g_activeSlotCount{ 0 };
    std::atomic<std::uint32_t> g_dirtyAvgCount{ 0 };
    std::atomic<std::uint64_t> g_nextReapMs{ 0 };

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

    void MarkSlotActive(ReservoirSlot& a_slot) noexcept
    {
        if (!a_slot.countedActive.exchange(true, std::memory_order_acq_rel)) {
            g_activeSlotCount.fetch_add(1u, std::memory_order_release);
        }
    }

    // Queues AVG mirror updates for the player main-thread tick so worker threads never call SetActorValue on ExtraValueStorage (NoahBoddie/actor-value-generator/src/ExtraValueStorage.cpp:80-112).
    void MarkAvgDirty(ReservoirSlot& a_slot) noexcept
    {
        if (!a_slot.avgDirty.exchange(true, std::memory_order_acq_rel)) {
            g_dirtyAvgCount.fetch_add(1u, std::memory_order_release);
        }
        MarkSlotActive(a_slot);
    }

    void RefreshSlotActiveFlag(ReservoirSlot& a_slot) noexcept
    {
        const bool stillActive =
            a_slot.current.load(std::memory_order_relaxed) > 0.0f ||
            a_slot.pendingMagickaRefund.load(std::memory_order_relaxed) > 0.0f ||
            a_slot.pendingShoutTrimFrac.load(std::memory_order_relaxed) > 0.0f ||
            a_slot.avgDirty.load(std::memory_order_relaxed);
        if (!stillActive && a_slot.countedActive.exchange(false, std::memory_order_acq_rel)) {
            g_activeSlotCount.fetch_sub(1u, std::memory_order_release);
        }
    }

    [[nodiscard]] ReservoirSlot* FindSlot(RE::FormID a_id) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        for (auto& slot : g_slots) {
            if (slot.formID.load(std::memory_order_acquire) == a_id) {
                return std::addressof(slot);
            }
        }
        return nullptr;
    }

    [[nodiscard]] ReservoirSlot* AcquireSlot(RE::FormID a_id, std::uint64_t a_nowMs) noexcept
    {
        if (a_id == 0) {
            return nullptr;
        }
        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        ScopedSpinLock guard(g_tableLock);
        if (auto* existing = FindSlot(a_id)) {
            existing->lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
            return existing;
        }

        for (auto& slot : g_slots) {
            if (slot.formID.load(std::memory_order_relaxed) == 0) {
                slot.ClearValues();
                slot.lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
                slot.formID.store(a_id, std::memory_order_release);
                return std::addressof(slot);
            }
        }

        std::size_t victimIdx = 0;
        std::uint64_t oldest = UINT64_MAX;
        for (std::size_t i = 0; i < g_slots.size(); ++i) {
            const RE::FormID id = g_slots[i].formID.load(std::memory_order_relaxed);
            if (id == 0x14) {
                continue;
            }
            const std::uint64_t touched = g_slots[i].lastTouchMs.load(std::memory_order_relaxed);
            if (touched < oldest) {
                oldest = touched;
                victimIdx = i;
            }
        }

        auto& victim = g_slots[victimIdx];
        if (victim.avgDirty.exchange(false, std::memory_order_acq_rel)) {
            g_dirtyAvgCount.fetch_sub(1u, std::memory_order_release);
        }
        if (victim.countedActive.exchange(false, std::memory_order_acq_rel)) {
            g_activeSlotCount.fetch_sub(1u, std::memory_order_release);
        }
        victim.formID.store(0, std::memory_order_release);
        victim.ClearValues();
        victim.lastTouchMs.store(a_nowMs, std::memory_order_relaxed);
        victim.formID.store(a_id, std::memory_order_release);
        return std::addressof(victim);
    }

    [[nodiscard]] bool IsCasterIdle(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return true;
        }
        const auto& rt = a_actor->GetActorRuntimeData();
        for (std::size_t i = 0; i < RE::Actor::SlotTypes::kTotal; ++i) {
            if (const auto* caster = rt.magicCasters[i]) {
                if (caster->state.get() != RE::MagicCaster::State::kNone) {
                    return false;
                }
            }
        }
        return true;
    }

    // V10: hooks VTABLE_ActorMagicCaster[0] slot 0x06 StartCastImpl (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:1862, CommonLibSSE-NG/include/RE/A/ActorMagicCaster.h:47).
    // StartCastImpl fires before SpellCast (slot 0x09) deducts Fire-and-Forget Magicka and before VoiceSpellFireHandler assigns voiceRecoveryTime (+0x18).
    struct ActorMagicCasterStartCastHook
    {
        static void thunk(RE::ActorMagicCaster* a_this)
        {
            SpellStamina::NoteStartCast(a_this);
            func(a_this);

            if (!a_this || !Settings::IsActive()) {
                return;
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.magicDefenseEnabled) {
                return;
            }

            auto* caster = a_this->GetCasterAsActor();
            auto* spell = a_this->currentSpell;
            if (!caster || !spell || CoreForms::IsActorExempt(caster)) {
                return;
            }
            if (a_this->state.get() == RE::MagicCaster::State::kNone) {
                return;
            }

            const auto spellType = spell->GetSpellType();
            if (spell->GetFormType() == RE::FormType::Spell &&
                spellType == RE::MagicSystem::SpellType::kSpell) {
                if (tuning.spellDischargeMaxShare <= 0.0f) {
                    return;
                }
                const float curRes = AetherialReservoir::GetReservoirCurrent(caster, tuning);
                if (curRes <= 0.0f) {
                    return;
                }
                const float castCost = std::max(0.0f, a_this->GetCurrentSpellCost());
                if (!std::isfinite(castCost) || castCost <= 0.0f) {
                    return;
                }
                const float maxRefund = tuning.spellDischargeMaxShare * castCost;
                const float spent = AetherialReservoir::Spend(caster, maxRefund, tuning);
                if (spent <= 0.0f) {
                    return;
                }

                const float maxMp = Util::GetActorValueMaxSafe(caster, RE::ActorValue::kMagicka);
                const float curMp = Util::GetActorValueSafe(caster, RE::ActorValue::kMagicka);
                const float missingNow = std::max(0.0f, maxMp - curMp);
                const float immediate = std::min(spent, missingNow);
                if (immediate > 0.0f) {
                    if (auto* owner = caster->AsActorValueOwner()) {
                        owner->RestoreActorValue(RE::ActorValue::kMagicka, immediate);
                    }
                }

                const float deferred = spent - immediate;
                if (deferred > 0.01f) {
                    const std::uint64_t nowMs = Util::NowMs();
                    if (auto* slot = AcquireSlot(caster->GetFormID(), nowMs)) {
                        const float prev = slot->pendingMagickaRefund.load(std::memory_order_relaxed);
                        slot->pendingMagickaRefund.store(prev + deferred, std::memory_order_relaxed);
                        slot->pendingRefundExpireMs.store(nowMs + PENDING_SPELL_REFUND_TTL_MS, std::memory_order_release);
                        MarkSlotActive(*slot);
                    }
                }
                return;
            }

            if (spellType == RE::MagicSystem::SpellType::kVoicePower) {
                if (tuning.shoutDischargeMax <= 0.0f || tuning.shoutCooldownTrimMax <= 0.0f) {
                    return;
                }
                const float spent = AetherialReservoir::Spend(caster, tuning.shoutDischargeMax, tuning);
                if (spent <= 0.0f) {
                    return;
                }
                const float trimFrac = std::clamp(
                    (spent / tuning.shoutDischargeMax) * tuning.shoutCooldownTrimMax,
                    0.0f,
                    tuning.shoutCooldownTrimMax);
                const std::uint64_t nowMs = Util::NowMs();
                if (auto* slot = AcquireSlot(caster->GetFormID(), nowMs)) {
                    slot->pendingShoutTrimFrac.store(trimFrac, std::memory_order_relaxed);
                    slot->pendingShoutSpent.store(spent, std::memory_order_relaxed);
                    slot->pendingShoutExpireMs.store(nowMs + PENDING_SHOUT_TRIM_TTL_MS, std::memory_order_release);
                    MarkSlotActive(*slot);
                }
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace AetherialReservoir
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> casterVtbl{ RE::VTABLE_ActorMagicCaster[0] };
        ActorMagicCasterStartCastHook::func = casterVtbl.write_vfunc(0x06, &ActorMagicCasterStartCastHook::thunk);
        logger::info("Hooks: installed V10 ActorMagicCaster::StartCastImpl Reservoir discharge hook.");
    }

    void ResetTransientState() noexcept
    {
        ScopedSpinLock guard(g_tableLock);
        for (auto& slot : g_slots) {
            slot.formID.store(0, std::memory_order_release);
            slot.lastTouchMs.store(0u, std::memory_order_relaxed);
            slot.ClearValues();
        }
        g_activeSlotCount.store(0u, std::memory_order_release);
        g_dirtyAvgCount.store(0u, std::memory_order_release);
        g_nextReapMs.store(0u, std::memory_order_release);
    }

    float GetReservoirCap(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        const float bonus = CoreForms::GetReservoirMaxBonus(a_actor);
        return std::max(1.0f, a_tuning.reservoirBaseCap + bonus);
    }

    float GetReservoirCurrent(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor) {
            return 0.0f;
        }
        const float cap = GetReservoirCap(a_actor, a_tuning);
        if (const auto* slot = FindSlot(a_actor->GetFormID())) {
            const float cur = slot->current.load(std::memory_order_acquire);
            return std::isfinite(cur) ? std::clamp(cur, 0.0f, cap) : 0.0f;
        }
        return 0.0f;
    }

    float Deposit(RE::Actor* a_actor, float a_amount, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || !std::isfinite(a_amount) || a_amount <= 0.0f) {
            return 0.0f;
        }
        const std::uint64_t nowMs = Util::NowMs();
        auto* slot = AcquireSlot(a_actor->GetFormID(), nowMs);
        if (!slot) {
            return 0.0f;
        }

        const float cap = GetReservoirCap(a_actor, a_tuning);
        float cur = slot->current.load(std::memory_order_acquire);
        float next = 0.0f;
        do {
            const float cleanCur = std::isfinite(cur) ? std::clamp(cur, 0.0f, cap) : 0.0f;
            next = std::min(cap, cleanCur + a_amount);
        } while (!slot->current.compare_exchange_weak(
            cur, next, std::memory_order_acq_rel, std::memory_order_acquire));

        slot->lastCombatOrDepositMs.store(nowMs, std::memory_order_release);
        if (next > 0.0f) {
            MarkSlotActive(*slot);
        }
        MarkAvgDirty(*slot);
        return next;
    }

    float Spend(RE::Actor* a_actor, float a_maxSpend, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_actor || !std::isfinite(a_maxSpend) || a_maxSpend <= 0.0f) {
            return 0.0f;
        }
        auto* slot = FindSlot(a_actor->GetFormID());
        if (!slot) {
            return 0.0f;
        }

        const float cap = GetReservoirCap(a_actor, a_tuning);
        float cur = slot->current.load(std::memory_order_acquire);
        float spent = 0.0f;
        float next = 0.0f;
        do {
            const float cleanCur = std::isfinite(cur) ? std::clamp(cur, 0.0f, cap) : 0.0f;
            if (cleanCur <= 0.0f) {
                return 0.0f;
            }
            spent = std::min(cleanCur, a_maxSpend);
            next = cleanCur - spent;
        } while (!slot->current.compare_exchange_weak(
            cur, next, std::memory_order_acq_rel, std::memory_order_acquire));

        MarkAvgDirty(*slot);
        RefreshSlotActiveFlag(*slot);
        return spent;
    }

    float MeasureAndStampConcentrationDt(RE::FormID a_actorID, std::uint64_t a_nowMs) noexcept
    {
        auto* slot = AcquireSlot(a_actorID, a_nowMs);
        if (!slot) {
            return 0.10f;
        }
        const std::uint64_t prevMs = slot->lastConcAbsorbMs.exchange(a_nowMs, std::memory_order_acq_rel);
        if (prevMs == 0u || a_nowMs <= prevMs) {
            return 0.10f;
        }
        const std::uint64_t elapsedMs = a_nowMs - prevMs;
        if (elapsedMs > 1000u) {
            return 0.10f;
        }
        return std::clamp(static_cast<float>(elapsedMs) * 0.001f, 0.0f, 0.50f);
    }

    bool TryClaimAbsorbVfxCooldown(RE::FormID a_actorID, std::uint64_t a_nowMs, std::uint64_t a_cooldownMs) noexcept
    {
        auto* slot = AcquireSlot(a_actorID, a_nowMs);
        if (!slot) {
            return false;
        }
        const std::uint64_t readyMs = slot->vfxReadyMs.load(std::memory_order_acquire);
        if (a_nowMs < readyMs) {
            return false;
        }
        slot->vfxReadyMs.store(a_nowMs + a_cooldownMs, std::memory_order_release);
        return true;
    }

    void OnWeaponHitDischarge(RE::Actor* a_target, RE::HitData* a_hitData)
    {
        if (!a_target || !a_hitData || a_hitData->flags.any(RE::HitData::Flag::kPredictDamage)) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.magicDefenseEnabled || tuning.weaponDischargeAmount <= 0.0f) {
            return;
        }
        if (a_target->IsDead()) {
            return;
        }

        auto* aggressor = a_hitData->aggressor.get().get();
        if (!aggressor || aggressor == a_target ||
            CoreForms::IsActorExempt(aggressor) || CoreForms::IsActorExempt(a_target)) {
            return;
        }
        if (GetReservoirCurrent(aggressor, tuning) <= 0.0f) {
            return;
        }
        // Obtain MagicTarget explicitly via AsMagicTarget so multi-runtime TESObjectREFR size differences never misalign the vptr (CommonLibSSE-NG/include/RE/T/TESObjectREFR.h:567-580, CommonLibSSE-NG/include/RE/A/Actor.h:148-154).
        if (auto* targetMagic = a_target->AsMagicTarget(); targetMagic && targetMagic->IsInvulnerable()) {
            return;
        }

        const bool isPowerAttack = a_hitData->flags.any(RE::HitData::Flag::kPowerAttack);
        const auto* weapon = a_hitData->weapon;
        const bool isBound = weapon && weapon->IsBound();

        bool isLeft = false;
        const auto* state = aggressor->AsActorState();
        if (state && state->actorState1.meleeAttackState != RE::ATTACK_STATE_ENUM::kNone) {
            if (const auto* high = aggressor->GetHighProcess(); high && high->attackData) {
                isLeft = high->attackData->IsLeftAttack();
            }
        }
        RE::InventoryEntryData* matchedEntry = nullptr;
        if (weapon) {
            if (auto* primary = aggressor->GetEquippedEntryData(isLeft); primary && primary->object == weapon) {
                matchedEntry = primary;
            } else if (auto* alt = aggressor->GetEquippedEntryData(!isLeft); alt && alt->object == weapon) {
                matchedEntry = alt;
                isLeft = !isLeft;
            }
        }
        const bool isEnchanted = (matchedEntry && matchedEntry->IsEnchanted()) || (weapon && weapon->formEnchanting != nullptr);
        if (!isPowerAttack && !isBound && !isEnchanted) {
            return;
        }

        const float spent = Spend(aggressor, tuning.weaponDischargeAmount, tuning);
        if (spent <= 0.0f) {
            return;
        }

        // Player-involved hits pass a_dontAdjustDifficulty = true for exact 1:1 Aetherial discharge, while NPC-vs-NPC passes false so H18 CompanionDoDamageHook preserves 1:1 isolation.
        const bool skipDiffAdjust = aggressor->IsPlayerRef() || a_target->IsPlayerRef();
        (void)a_target->DoDamage(spent, aggressor, skipDiffAdjust);
        Poise::OnAetherialWeaponDischarge(a_target, aggressor, spent);
        if (TryClaimAbsorbVfxCooldown(aggressor->GetFormID(), Util::NowMs(), 500u)) {
            CoreForms::PlayReservoirDischargeFeedback(a_target);
        }

        if (isEnchanted && matchedEntry) {
            if (auto* owner = aggressor->AsActorValueOwner()) {
                // Restores equipped weapon enchantment charge through kLeftItemCharge / kRightItemCharge (ItzIvy05/One-Handed-Crossbow-Framework/src/Fire.cpp:106-111).
                const auto chargeAv = isLeft ? RE::ActorValue::kLeftItemCharge : RE::ActorValue::kRightItemCharge;
                owner->RestoreActorValue(chargeAv, spent);
            }
        }
    }

    void TickActorFromRegenHook(RE::Actor* a_actor, float a_delta, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (g_activeSlotCount.load(std::memory_order_relaxed) == 0u || !a_actor) {
            return;
        }

        const std::uint64_t nowMs = Util::NowMs();
        if (a_actor->IsPlayerRef()) {
            if (g_dirtyAvgCount.load(std::memory_order_acquire) != 0u) {
                for (auto& candidate : g_slots) {
                    if (!candidate.avgDirty.exchange(false, std::memory_order_acq_rel)) {
                        continue;
                    }
                    g_dirtyAvgCount.fetch_sub(1u, std::memory_order_acq_rel);
                    const RE::FormID id = candidate.formID.load(std::memory_order_acquire);
                    if (id != 0u) {
                        RE::Actor* ownerActor = (id == 0x14u) ? a_actor : RE::TESForm::LookupByID<RE::Actor>(id);
                        if (ownerActor) {
                            CoreForms::SyncAetherialReservoirAvg(
                                ownerActor,
                                candidate.current.load(std::memory_order_acquire));
                        }
                    }
                    RefreshSlotActiveFlag(candidate);
                }
            }

            std::uint64_t nextReap = g_nextReapMs.load(std::memory_order_relaxed);
            if (nowMs >= nextReap &&
                g_nextReapMs.compare_exchange_strong(
                    nextReap, nowMs + REAP_STALE_SLOTS_INTERVAL_MS, std::memory_order_acq_rel)) {
                for (auto& candidate : g_slots) {
                    if (!candidate.countedActive.load(std::memory_order_acquire)) {
                        continue;
                    }
                    const RE::FormID id = candidate.formID.load(std::memory_order_acquire);
                    if (id == 0 || id == 0x14) {
                        continue;
                    }
                    auto* npc = RE::TESForm::LookupByID<RE::Actor>(id);
                    if (!npc || npc->IsDead() || !npc->GetHighProcess()) {
                        candidate.current.store(0.0f, std::memory_order_release);
                        candidate.pendingMagickaRefund.store(0.0f, std::memory_order_relaxed);
                        candidate.pendingShoutTrimFrac.store(0.0f, std::memory_order_relaxed);
                        candidate.pendingShoutSpent.store(0.0f, std::memory_order_relaxed);
                        if (npc) {
                            CoreForms::SyncAetherialReservoirAvg(npc, 0.0f);
                        }
                        RefreshSlotActiveFlag(candidate);
                    }
                }
            }
        }

        auto* slot = FindSlot(a_actor->GetFormID());
        if (!slot || !slot->countedActive.load(std::memory_order_acquire)) {
            return;
        }

        if (!a_tuning.enabled || !a_tuning.magicDefenseEnabled) {
            slot->current.store(0.0f, std::memory_order_release);
            slot->pendingMagickaRefund.store(0.0f, std::memory_order_relaxed);
            slot->pendingShoutTrimFrac.store(0.0f, std::memory_order_relaxed);
            slot->pendingShoutSpent.store(0.0f, std::memory_order_relaxed);
            if (a_actor->IsPlayerRef()) {
                CoreForms::SyncAetherialReservoirAvg(a_actor, 0.0f);
            } else {
                MarkAvgDirty(*slot);
            }
            RefreshSlotActiveFlag(*slot);
            return;
        }

        // Complete deferred SpellFire Magicka refunds once SpellCast / concentration Update spends Magicka.
        float pendingMp = slot->pendingMagickaRefund.load(std::memory_order_acquire);
        if (pendingMp > 0.0f) {
            const float maxMp = Util::GetActorValueMaxSafe(a_actor, RE::ActorValue::kMagicka);
            const float curMp = Util::GetActorValueSafe(a_actor, RE::ActorValue::kMagicka);
            const float missingMp = std::max(0.0f, maxMp - curMp);
            if (missingMp > 0.01f) {
                const float grant = std::min(pendingMp, missingMp);
                if (auto* owner = a_actor->AsActorValueOwner()) {
                    owner->RestoreActorValue(RE::ActorValue::kMagicka, grant);
                }
                pendingMp = std::max(0.0f, pendingMp - grant);
                slot->pendingMagickaRefund.store(pendingMp < 0.01f ? 0.0f : pendingMp, std::memory_order_release);
            }
            if (pendingMp > 0.0f &&
                nowMs > slot->pendingRefundExpireMs.load(std::memory_order_acquire) &&
                IsCasterIdle(a_actor)) {
                slot->pendingMagickaRefund.store(0.0f, std::memory_order_release);
                (void)Deposit(a_actor, pendingMp, a_tuning);
            }
        }

        // Apply deferred Shout cooldown trim once VoiceSpellFireHandler assigns HighProcessData::voiceRecoveryTime (+0x18, CommonLibSSE-NG/include/RE/H/HighProcessData.h:154).
        const float trimFrac = slot->pendingShoutTrimFrac.load(std::memory_order_acquire);
        if (trimFrac > 0.0f) {
            if (auto* high = a_actor->GetHighProcess(); high && high->voiceRecoveryTime > 0.0f) {
                high->voiceRecoveryTime *= std::clamp(1.0f - trimFrac, 0.10f, 1.0f);
                slot->pendingShoutTrimFrac.store(0.0f, std::memory_order_release);
                slot->pendingShoutSpent.store(0.0f, std::memory_order_relaxed);
                if (TryClaimAbsorbVfxCooldown(a_actor->GetFormID(), nowMs, 500u)) {
                    CoreForms::PlayReservoirDischargeFeedback(a_actor);
                }
            } else if (nowMs > slot->pendingShoutExpireMs.load(std::memory_order_acquire)) {
                const float refundRes = slot->pendingShoutSpent.exchange(0.0f, std::memory_order_acq_rel);
                slot->pendingShoutTrimFrac.store(0.0f, std::memory_order_release);
                if (refundRes > 0.0f) {
                    (void)Deposit(a_actor, refundRes, a_tuning);
                }
            }
        }

        const float curRes = slot->current.load(std::memory_order_acquire);
        if (curRes > 0.0f) {
            if (a_actor->IsInCombat()) {
                slot->lastCombatOrDepositMs.store(nowMs, std::memory_order_release);
            } else if (a_tuning.reservoirDecayPerSec > 0.0f && std::isfinite(a_delta) && a_delta > 0.0f) {
                const std::uint64_t lastMs = slot->lastCombatOrDepositMs.load(std::memory_order_acquire);
                const std::uint64_t graceMs = Util::SecToMs(a_tuning.reservoirDecayGraceSec);
                if (nowMs >= lastMs && (nowMs - lastMs) >= graceMs) {
                    const float dt = std::min(a_delta, MAX_DECAY_DT);
                    (void)Spend(a_actor, a_tuning.reservoirDecayPerSec * dt, a_tuning);
                    return;
                }
            }
        }

        RefreshSlotActiveFlag(*slot);
    }
}
