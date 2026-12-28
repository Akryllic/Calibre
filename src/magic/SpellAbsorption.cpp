#include "PCH.h"
#include "SpellAbsorption.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "AetherialReservoir.h"
#include "CoreForms.h"
#include "MagicMath.h"
#include "Settings.h"
#include "Util.h"
#include "WardParry.h"
#include "logger.h"

#ifdef GetObject
#undef GetObject
#endif

namespace
{
    constexpr std::uint64_t RESIDUAL_TTL_MS = 50u;
    constexpr std::uint64_t ABSORB_VFX_COOLDOWN_MS = 1500u;

    struct PendingAbsorbResidual
    {
        RE::FormID targetID{ 0 };
        const RE::MagicItem* magicItem{ nullptr };
        const RE::Effect* effect{ nullptr };
        std::uint64_t stampMs{ 0 };
        float residualMult{ 1.0f };
    };

    thread_local PendingAbsorbResidual tl_residual{};

    static_assert(std::is_trivially_copyable_v<SpellAbsorption::PlayerMagicPreview>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(SpellAbsorption::PlayerMagicPreview) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0 };

    [[nodiscard]] bool IsNonCombatMagicType(RE::MagicSystem::SpellType a_type) noexcept
    {
        using ST = RE::MagicSystem::SpellType;
        return a_type == ST::kPotion ||
               a_type == ST::kWortCraft ||
               a_type == ST::kAbility ||
               a_type == ST::kAddiction;
    }

    [[nodiscard]] bool ShouldSkipDeterministicAbsorb(
        const RE::Actor* a_target,
        const RE::TESObjectREFR* a_casterRef,
        const RE::MagicItem* a_magicItem,
        const RE::Effect* a_effect) noexcept
    {
        if (!a_target || !a_magicItem || !a_effect || !a_effect->baseEffect) {
            return true;
        }
        if (a_casterRef == static_cast<const RE::TESObjectREFR*>(a_target)) {
            return true;
        }
        if (IsNonCombatMagicType(a_magicItem->GetSpellType())) {
            return true;
        }
        if (a_magicItem->GetNoAbsorb() || CoreForms::IsSpellAbsorbExempt(a_magicItem)) {
            return true;
        }

        const auto* base = a_effect->baseEffect;
        const auto arch = base->GetArchetype();
        if (arch == RE::EffectArchetypes::ArchetypeID::kSummonCreature ||
            arch == RE::EffectArchetypes::ArchetypeID::kCommandSummoned) {
            return true;
        }

        if (!const_cast<RE::Effect*>(a_effect)->IsHostile() && !base->IsHostile()) {
            return true;
        }
        return false;
    }

    void PlayAbsorbVisualIfReady(RE::Actor* a_target, std::uint64_t a_nowMs)
    {
        if (!a_target || !a_target->Is3DLoaded() || !a_target->GetHighProcess()) {
            return;
        }
        if (!AetherialReservoir::TryClaimAbsorbVfxCooldown(a_target->GetFormID(), a_nowMs, ABSORB_VFX_COOLDOWN_MS)) {
            return;
        }
        // DefaultObjectManager resolves runtime-shifted kArtObjectAbsorbEffect (203 on SE/1.6.1170, 204 on 1.7.104, CommonLibSSE-NG/include/RE/B/BGSDefaultObjectManager.h:792).
        if (auto* dom = RE::BGSDefaultObjectManager::GetSingleton()) {
            if (auto* artPtr = dom->GetObject<RE::BGSArtObject>(RE::DefaultObjectID::kArtObjectAbsorbEffect); artPtr && *artPtr) {
                (void)a_target->ApplyArtObject(*artPtr, -1.0f, nullptr, false, false, nullptr, false);
            }
        }
    }

    // V06/V07: hooks VTABLE_Character[4] and VTABLE_PlayerCharacter[4] slot 0x0B CheckAbsorb (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2215,2231, CommonLibSSE-NG/include/RE/M/MagicTarget.h:132).
    // Note RDX arrives from AddTargetData::caster (TESObjectREFR*, nullable or trap activator) and RCX is the runtime-offset MagicTarget base subobject.
    template <std::uint32_t Tag>
    struct CheckAbsorbHook
    {
        static bool thunk(
            RE::MagicTarget* a_this,
            RE::Actor* a_casterArg,
            RE::MagicItem* a_magicItem,
            const RE::Effect* a_effect)
        {
            tl_residual = {};

            auto* target = a_this ? a_this->GetTargetAsActor() : nullptr;
            if (!target || !Settings::IsActive()) {
                return func(a_this, a_casterArg, a_magicItem, a_effect);
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.magicDefenseEnabled || CoreForms::IsActorExempt(target)) {
                return func(a_this, a_casterArg, a_magicItem, a_effect);
            }
            if (!tuning.hyperbolicSpellAbsorption) {
                if (ShouldSkipDeterministicAbsorb(
                        target,
                        reinterpret_cast<const RE::TESObjectREFR*>(a_casterArg),
                        a_magicItem,
                        a_effect)) {
                    return false;
                }
                return func(a_this, a_casterArg, a_magicItem, a_effect);
            }

            if (ShouldSkipDeterministicAbsorb(
                    target,
                    reinterpret_cast<const RE::TESObjectREFR*>(a_casterArg),
                    a_magicItem,
                    a_effect)) {
                return false;
            }

            const float alpha = SpellAbsorption::EvaluateActorAbsorbFraction(target, a_magicItem, tuning);
            if (alpha <= 0.0f) {
                return false;
            }

            const std::uint64_t nowMs = Util::NowMs();
            const bool isConc =
                (a_magicItem->GetCastingType() == RE::MagicSystem::CastingType::kConcentration) ||
                (a_effect->baseEffect->data.castingType == RE::MagicSystem::CastingType::kConcentration);
            const float concDt = isConc
                                     ? AetherialReservoir::MeasureAndStampConcentrationDt(target->GetFormID(), nowMs)
                                     : 0.0f;

            const float energyIn = MagicMath::ComputeCalibratedIncomingEnergy(
                a_effect->cost,
                a_effect->GetMagnitude(),
                a_effect->GetDuration(),
                isConc,
                concDt);
            const float deltaReservoir = alpha * tuning.siphonEfficiency * energyIn;
            if (deltaReservoir > 0.0f) {
                (void)AetherialReservoir::Deposit(target, deltaReservoir, tuning);
            }

            tl_residual.targetID = target->GetFormID();
            tl_residual.magicItem = a_magicItem;
            tl_residual.effect = a_effect;
            tl_residual.stampMs = nowMs;
            tl_residual.residualMult = std::clamp(1.0f - alpha, 0.01f, 1.0f);

            PlayAbsorbVisualIfReady(target, nowMs);
            return false;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace SpellAbsorption
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> charMagicVtbl{ RE::VTABLE_Character[4] };
        CheckAbsorbHook<6>::func = charMagicVtbl.write_vfunc(0x0B, &CheckAbsorbHook<6>::thunk);
        logger::info("Hooks: installed V06 Character::CheckAbsorb deterministic hyperbolic hook.");

        REL::Relocation<std::uintptr_t> pcMagicVtbl{ RE::VTABLE_PlayerCharacter[4] };
        CheckAbsorbHook<7>::func = pcMagicVtbl.write_vfunc(0x0B, &CheckAbsorbHook<7>::thunk);
        logger::info("Hooks: installed V07 PlayerCharacter::CheckAbsorb deterministic hyperbolic hook.");
    }

    void ResetTransientState() noexcept
    {
        tl_residual = {};
    }

    float ConsumePendingResidual(
        const RE::Actor* a_target,
        const RE::MagicItem* a_magicItem,
        const RE::Effect* a_effect) noexcept
    {
        const PendingAbsorbResidual snap = tl_residual;
        tl_residual = {};

        if (!a_target || snap.targetID == 0 || snap.targetID != a_target->GetFormID()) {
            return 1.0f;
        }
        if (snap.magicItem != a_magicItem || snap.effect != a_effect) {
            return 1.0f;
        }
        if (Util::NowMs() - snap.stampMs > RESIDUAL_TTL_MS) {
            return 1.0f;
        }
        return std::isfinite(snap.residualMult) ? std::clamp(snap.residualMult, 0.01f, 1.0f) : 1.0f;
    }

    float EvaluateActorAbsorbFraction(
        RE::Actor* a_actor,
        RE::MagicItem* a_magicItem,
        const Settings::RuntimeTuning& a_tuning)
    {
        if (!a_actor || !a_tuning.enabled || !a_tuning.magicDefenseEnabled) {
            return 0.0f;
        }
        float rawPct = Util::GetActorValueSafe(a_actor, RE::ActorValue::kAbsorbChance);
        if (a_magicItem) {
            CoreForms::EvalPepeSpellAbsorb(a_actor, a_magicItem, rawPct);
        }
        if (!a_tuning.hyperbolicSpellAbsorption) {
            return std::clamp(rawPct * 0.01f, 0.0f, 1.0f);
        }
        return MagicMath::ComputeHyperbolicAbsorbFraction(
            rawPct,
            a_tuning.absorbSoftKneePct,
            a_tuning.absorbMaxPct);
    }

    void QueryActorState(RE::Actor* a_actor, CalibreMagicDefenseState& a_outState) noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool active = tuning.enabled && tuning.magicDefenseEnabled;
        a_outState.magicDefenseActive = active;
        a_outState.elementalSoftCapActive = active && tuning.elementalSoftCap;

        if (!a_actor) {
            return;
        }
        a_outState.wardParryWindowActive = active && tuning.timedWardParry && WardParry::IsParryWindowActive(a_actor, tuning);
        a_outState.reservoirCap = AetherialReservoir::GetReservoirCap(a_actor, tuning);
        a_outState.reservoirCurrent = active ? AetherialReservoir::GetReservoirCurrent(a_actor, tuning) : 0.0f;
        a_outState.effectiveAbsorbFrac = active ? EvaluateActorAbsorbFraction(a_actor, nullptr, tuning) : 0.0f;
    }

    void RefreshPlayerPreviewOnMainThread()
    {
        PlayerMagicPreview snap{};
        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                snap.valid = true;
                snap.rawAbsorbPct = std::max(0.0f, Util::GetActorValueSafe(player, RE::ActorValue::kAbsorbChance));
                snap.state.apiVersion = CALIBRE_API_VERSION;
                QueryActorState(player, snap.state);
            }
        }

        std::array<std::uint64_t, PREVIEW_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(snap), sizeof(snap));
        const std::uint32_t seq = g_previewSeq.load(std::memory_order_relaxed);
        g_previewSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
            g_previewWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_previewSeq.store(seq + 2u, std::memory_order_release);
    }

    PlayerMagicPreview ReadPlayerPreview() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_previewSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, PREVIEW_WORDS> raw{};
            for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
                raw[i] = g_previewWords[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_previewSeq.load(std::memory_order_relaxed) == seq1) {
                PlayerMagicPreview copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }
}
