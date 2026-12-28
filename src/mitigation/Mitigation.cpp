#include "PCH.h"
#include "Mitigation.h"
#include "MitigationInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "CoreForms.h"
#include "Difficulty.h"
#include "GearClassifier.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float SOFT_KNEE_ALPHA = 0.50f;
    constexpr float MAX_COMBINED_AMPLIFICATION_FLOOR = -4.00f;

    thread_local Mitigation::ScopedHitContext* tls_hitScope{ nullptr };

    RE::Setting* g_gmstArmorBaseFactor{ nullptr };
    RE::Setting* g_gmstArmorScalingFactor{ nullptr };
    RE::Setting* g_gmstMaxArmorRating{ nullptr };

    float g_baselineArmorBaseFactor{ 0.03f };
    float g_baselineArmorScalingFactor{ 0.12f };
    float g_baselineMaxArmorRating{ 80.0f };
    bool g_capturedGmsts{ false };

    static_assert(std::is_trivially_copyable_v<Mitigation::PlayerPreviewSnapshot>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(Mitigation::PlayerPreviewSnapshot) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0 };

    [[nodiscard]] float LiveArmorScalingFactor() noexcept
    {
        if (!g_gmstArmorScalingFactor) {
            if (auto* gmsts = RE::GameSettingCollection::GetSingleton()) {
                g_gmstArmorScalingFactor = gmsts->GetSetting("fArmorScalingFactor");
            }
        }
        const float val = g_gmstArmorScalingFactor ? g_gmstArmorScalingFactor->GetFloat() : g_baselineArmorScalingFactor;
        // Keep fArmorScalingFactor >= 0.01f so third-party divisions never produce 0/0 NaN (interop: colinswrath/BladeAndBlunt/include/patches/ArmorRatingScaling.h:5-8).
        return std::isfinite(val) ? std::max(0.01f, val) : 0.12f;
    }

    [[nodiscard]] bool NeedsActiveCombatOverride(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled) {
            return false;
        }
        const bool gearOn = a_tuning.gearMitigationEnabled;
        const bool exposedActive = gearOn && a_tuning.exposedSlotPenalty && a_tuning.exposedSlotMaxPenalty > 0.0f;
        const bool rangedActive = a_tuning.difficultyEnabled && std::fabs(a_tuning.rangedLethality - 1.0f) > 1e-4f;
        const bool aooActive = a_tuning.difficultyEnabled && a_tuning.attacksOfOpportunity;
        return (gearOn && (a_tuning.hyperbolicMitigation || a_tuning.physicalMatchups || exposedActive || CoreForms::HasAvgGlancing())) ||
               rangedActive || aooActive;
    }

    // Evaluates Pillar 4 Attacks of Opportunity against actors caught in melee swing/bash, bow/aimed-crossbow draw, or active spell cast.
    [[nodiscard]] float EvaluateAttackOfOpportunityMult(
        RE::Actor* a_target,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_target || !a_tuning.enabled || !a_tuning.difficultyEnabled || !a_tuning.attacksOfOpportunity) {
            return 1.0f;
        }
        if (CoreForms::IsCommitmentExempt(a_target)) {
            return 1.0f;
        }

        float mult = 1.0f;
        if (const auto* state = a_target->AsActorState()) {
            const auto atk = state->GetAttackState();
            if (atk == RE::ATTACK_STATE_ENUM::kDraw ||
                atk == RE::ATTACK_STATE_ENUM::kSwing ||
                atk == RE::ATTACK_STATE_ENUM::kHit ||
                atk == RE::ATTACK_STATE_ENUM::kBash) {
                mult = std::max(mult, a_tuning.aooMeleeOpenMult);
            } else if (atk == RE::ATTACK_STATE_ENUM::kBowDraw ||
                       atk == RE::ATTACK_STATE_ENUM::kBowAttached ||
                       atk == RE::ATTACK_STATE_ENUM::kBowDrawn) {
                bool rangedOpen = true;
                if (atk == RE::ATTACK_STATE_ENUM::kBowAttached) {
                    const auto* rightForm = a_target->GetEquippedObject(false);
                    const auto* weapon = rightForm ? rightForm->As<RE::TESObjectWEAP>() : nullptr;
                    if (weapon && weapon->IsCrossbow()) {
                        const bool zoomed = a_target->IsPlayerRef() && RE::PlayerCamera::GetSingleton() &&
                                            RE::PlayerCamera::GetSingleton()->GetRuntimeData2().bowZoomedIn;
                        rangedOpen = (state->actorState2.wantBlocking != 0) || zoomed;
                    }
                }
                if (rangedOpen) {
                    mult = std::max(mult, a_tuning.aooRangedCastOpenMult);
                }
            }
        }
        if (a_target->IsCasting(nullptr)) {
            mult = std::max(mult, a_tuning.aooRangedCastOpenMult);
        }
        return mult;
    }

    template <std::uint32_t Tag>
    struct ApplyDRCallerHook
    {
        static void thunk(RE::HitData* a_hitData, bool a_disableBlocking)
        {
            Mitigation::ScopedHitContext scope(a_hitData);
            func(a_hitData, a_disableBlocking);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct CombatGetDamageResistHook
    {
        static float thunk(RE::Actor* a_target)
        {
            const float rawAR = func(a_target);
            if (!a_target || !Settings::IsActive() || CoreForms::IsActorExempt(a_target)) {
                return rawAR;
            }

            auto* scope = tls_hitScope;
            if (!scope || !scope->hitData || scope->target != a_target || scope->evaluatingEp37) {
                return rawAR;
            }

            const auto tuning = Settings::Snapshot();
            if (!NeedsActiveCombatOverride(tuning)) {
                return rawAR;
            }

            const bool gearOn = tuning.gearMitigationEnabled;
            const bool hyperbolicOn = gearOn && tuning.hyperbolicMitigation;
            const bool matchupsOn = gearOn && tuning.physicalMatchups;

            RE::HitData* hitData = scope->hitData;
            RE::Actor* aggressor = hitData->aggressor.get().get();
            RE::TESObjectWEAP* weapon = hitData->weapon;
            RE::TESAmmo* ammo = nullptr;
            bool isBowOrCrossbowHit = false;
            const bool isBash = hitData->flags.any(RE::HitData::Flag::kBash);

            if (const auto srcRef = hitData->sourceRef.get()) {
                if (const auto* proj = srcRef->As<RE::Projectile>()) {
                    const auto& rt = proj->GetProjectileRuntimeData();
                    ammo = rt.ammoSource;
                    if (!weapon) {
                        weapon = rt.weaponSource;
                    }
                    if (!isBash && (ammo != nullptr || (weapon && (weapon->IsBow() || weapon->IsCrossbow())))) {
                        isBowOrCrossbowHit = true;
                    }
                }
            } else if (!isBash && weapon && (weapon->IsBow() || weapon->IsCrossbow())) {
                isBowOrCrossbowHit = true;
            }

            float effAR = std::isfinite(rawAR) ? rawAR : 0.0f;
            if (hyperbolicOn && tuning.preCapPenetration && aggressor && weapon) {
                scope->evaluatingEp37 = true;
                RE::BGSEntryPoint::HandleEntryPoint(
                    RE::BGSEntryPoint::ENTRY_POINT::kModTargetDamageResistance,
                    aggressor,
                    weapon,
                    a_target,
                    std::addressof(effAR));
                CoreForms::ApplyPepeArmorPen(aggressor, weapon, a_target, effAR);
                scope->evaluatingEp37 = false;
                if (!std::isfinite(effAR)) {
                    effAR = 0.0f;
                }
            }
            if (gearOn && aggressor && effAR > 0.0f) {
                effAR *= CoreForms::EvalBonusArmorPenMult(aggressor);
            }

            const auto cov = Mitigation::Detail::InspectWornCoverage(a_target, tuning);
            const float scalingFactor = LiveArmorScalingFactor();
            const float baseFactorSum = a_target->GetArmorBaseFactorSum();
            const float vanillaArmourCap = std::clamp(g_baselineMaxArmorRating * 0.01f, 0.10f, 0.95f);

            float mArmour = 0.0f;
            if (hyperbolicOn) {
                mArmour = Mitigation::ComputeHyperbolicMitigation(
                    effAR,
                    cov.slotCeiling,
                    tuning.armourHalfMitigationK,
                    tuning.negativeArmourFloor);
            } else {
                mArmour = std::clamp(effAR * (scalingFactor * 0.01f) + baseFactorSum, tuning.negativeArmourFloor, vanillaArmourCap);
            }

            CalibreGLDamageProfile profile = GearClassifier::ResolveHitDamageProfile(weapon, ammo);
            if (!weapon && !ammo && hitData->flags.any(RE::HitData::Flag::kMeleeAttack) && !isBash) {
                profile = kCalibreGLProfile_Unarmed;
            }

            float fPlate = matchupsOn
                               ? Mitigation::Detail::PlateMultiplierForProfile(profile, cov.heavyPlateCoverage, tuning)
                               : 1.0f;
            if (matchupsOn && cov.heavyPlateCoverage > 0.0f && aggressor && weapon) {
                const float pepePlate = CoreForms::EvalPepePlateMatchup(aggressor, weapon, a_target);
                if (std::fabs(pepePlate - 1.0f) > 1e-4f) {
                    fPlate = std::max(0.05f, fPlate * (1.0f + cov.heavyPlateCoverage * (pepePlate - 1.0f)));
                }
            }

            const float fExposed = gearOn
                                       ? Mitigation::Detail::ComputeExposedSlotMultiplier(a_target, rawAR, cov, tuning)
                                       : 1.0f;

            float fRanged = 1.0f;
            if (isBowOrCrossbowHit) {
                RE::TESForm* sourceForm = weapon ? static_cast<RE::TESForm*>(weapon) : static_cast<RE::TESForm*>(ammo);
                fRanged = Difficulty::EffectiveRangedLethalityMult(tuning);
                if (gearOn) {
                    fRanged *= CoreForms::EvalRangedDamageTakenMult(a_target) *
                               CoreForms::EvalPepeRangedMitigation(a_target, aggressor, sourceForm);
                }
            }

            const float fGlancing = gearOn ? Mitigation::Detail::EvaluateGlancingMultiplier(a_target) : 1.0f;
            const float fAoO = EvaluateAttackOfOpportunityMult(a_target, tuning);

            const bool preCapDone = (hyperbolicOn && tuning.preCapPenetration);
            const bool engineCallsH08 = (aggressor != nullptr && hitData->weapon != nullptr);

            scope->armourMitigation = mArmour;
            scope->postMitigationMult = std::max(0.05f, fPlate * fExposed * fRanged * fGlancing * fAoO);
            scope->slotCeiling = cov.slotCeiling;
            scope->negativeFloor = tuning.negativeArmourFloor;
            scope->deferToH08 = (!preCapDone && engineCallsH08);
            scope->computed = true;

            if (scope->deferToH08) {
                return (mArmour - baseFactorSum) / (scalingFactor * 0.01f);
            }

            const float mNet = std::clamp(
                1.0f - (1.0f - mArmour) * scope->postMitigationMult,
                MAX_COMBINED_AMPLIFICATION_FLOOR,
                0.95f);
            scope->netMitigation = mNet;

            return (mNet - baseFactorSum) / (scalingFactor * 0.01f);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    struct CombatTargetDamageResistEPHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_entryPoint,
            RE::Actor* a_aggressor,
            RE::TESObjectWEAP* a_weapon,
            RE::Actor* a_target,
            float* a_outMitigation)
        {
            auto* scope = tls_hitScope;
            if (!Settings::IsActive() || !scope || scope->target != a_target || !scope->computed || !a_outMitigation) {
                func(a_entryPoint, a_aggressor, a_weapon, a_target, a_outMitigation);
                return;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled) {
                func(a_entryPoint, a_aggressor, a_weapon, a_target, a_outMitigation);
                return;
            }

            if (!scope->deferToH08) {
                *a_outMitigation = scope->netMitigation;
                return;
            }

            *a_outMitigation = scope->armourMitigation;
            func(a_entryPoint, a_aggressor, a_weapon, a_target, a_outMitigation);

            const bool hyperbolicOn = tuning.gearMitigationEnabled && tuning.hyperbolicMitigation;
            const float armourCap = hyperbolicOn
                                        ? std::clamp(scope->slotCeiling, 0.05f, 0.90f)
                                        : std::clamp(g_baselineMaxArmorRating * 0.01f, 0.10f, 0.95f);
            const float mPostEp = std::clamp(
                std::isfinite(*a_outMitigation) ? *a_outMitigation : 0.0f,
                scope->negativeFloor,
                armourCap);
            *a_outMitigation = std::clamp(
                1.0f - (1.0f - mPostEp) * scope->postMitigationMult,
                MAX_COMBINED_AMPLIFICATION_FLOOR,
                0.95f);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Mitigation
{
    ScopedHitContext::ScopedHitContext(RE::HitData* a_hitData) noexcept :
        hitData(a_hitData),
        target(a_hitData ? a_hitData->target.get().get() : nullptr),
        prev(tls_hitScope)
    {
        tls_hitScope = this;
    }

    ScopedHitContext::~ScopedHitContext() noexcept
    {
        tls_hitScope = prev;
    }

    void CaptureBaselineGmsts()
    {
        if (g_capturedGmsts) {
            return;
        }
        auto* gmsts = RE::GameSettingCollection::GetSingleton();
        if (!gmsts) {
            return;
        }

        g_gmstArmorBaseFactor = gmsts->GetSetting("fArmorBaseFactor");
        g_gmstArmorScalingFactor = gmsts->GetSetting("fArmorScalingFactor");
        g_gmstMaxArmorRating = gmsts->GetSetting("fMaxArmorRating");

        if (g_gmstArmorBaseFactor && std::isfinite(g_gmstArmorBaseFactor->GetFloat())) {
            g_baselineArmorBaseFactor = g_gmstArmorBaseFactor->GetFloat();
        }
        if (g_gmstArmorScalingFactor && std::isfinite(g_gmstArmorScalingFactor->GetFloat())) {
            g_baselineArmorScalingFactor = std::max(0.01f, g_gmstArmorScalingFactor->GetFloat());
        }
        if (g_gmstMaxArmorRating && std::isfinite(g_gmstMaxArmorRating->GetFloat())) {
            g_baselineMaxArmorRating = g_gmstMaxArmorRating->GetFloat();
        }

        g_capturedGmsts = true;
        logger::info(
            "Mitigation: captured baseline GMSTs (fArmorBaseFactor={:.3f}, fArmorScalingFactor={:.3f}, fMaxArmorRating={:.1f}).",
            g_baselineArmorBaseFactor,
            g_baselineArmorScalingFactor,
            g_baselineMaxArmorRating);
    }

    void SyncArmourGmstsOnMainThread(const Settings::RuntimeTuning& a_tuning)
    {
        if (!g_capturedGmsts) {
            CaptureBaselineGmsts();
        }
        if (g_gmstArmorScalingFactor) {
            const float cur = g_gmstArmorScalingFactor->GetFloat();
            if (!std::isfinite(cur) || cur < 0.01f) {
                g_gmstArmorScalingFactor->data.f = std::max(0.01f, g_baselineArmorScalingFactor);
            }
        }
        if (g_gmstArmorBaseFactor) {
            g_gmstArmorBaseFactor->data.f = (a_tuning.enabled && a_tuning.gearMitigationEnabled && a_tuning.hyperbolicMitigation)
                                                ? 0.0f
                                                : g_baselineArmorBaseFactor;
        }
        if (g_gmstMaxArmorRating) {
            g_gmstMaxArmorRating->data.f = NeedsActiveCombatOverride(a_tuning) ? 95.0f : g_baselineMaxArmorRating;
        }
    }

    float ComputeHyperbolicMitigation(
        float a_effectiveAR,
        float a_slotCeiling,
        float a_halfMitigationK,
        float a_negativeFloor) noexcept
    {
        if (!std::isfinite(a_effectiveAR)) {
            return 0.0f;
        }
        const float k = std::isfinite(a_halfMitigationK) ? std::max(20.0f, a_halfMitigationK) : 240.0f;
        const float c = std::isfinite(a_slotCeiling) ? std::clamp(a_slotCeiling, 0.05f, 0.90f) : 0.75f;
        const float negFloor = std::isfinite(a_negativeFloor) ? std::clamp(a_negativeFloor, -2.00f, 0.0f) : -0.50f;

        if (a_effectiveAR <= 0.0f) {
            return std::max(negFloor, a_effectiveAR / k);
        }

        const float r0 = SOFT_KNEE_ALPHA * c;
        const float oneMinusR0 = 1.0f - r0;
        const float ar0 = (k * r0) / oneMinusR0;
        if (a_effectiveAR <= ar0) {
            return a_effectiveAR / (a_effectiveAR + k);
        }

        const float s0 = (oneMinusR0 * oneMinusR0) / k;
        const float h = c - r0;
        const float s0Delta = s0 * (a_effectiveAR - ar0);
        return std::min(c, r0 + (h * s0Delta) / (h + s0Delta));
    }

    ActorMitigationEval EvaluateActorMitigation(
        RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        ActorMitigationEval out{};
        if (!a_actor) {
            return out;
        }

        const float rawAR = Util::GetActorValueSafe(a_actor, RE::ActorValue::kDamageResist);
        const auto cov = Detail::InspectWornCoverage(a_actor, a_tuning);
        out.rawArmourRating = rawAR;
        out.slotCeiling = cov.slotCeiling;
        out.heavyPlateCoverage = cov.heavyPlateCoverage;
        out.lightCoverage = cov.lightCoverage;
        out.wornArmorWeight = cov.wornArmorWeight;
        out.allFourCloth = cov.allFourCloth;
        out.exposedSlotMultiplier = a_tuning.gearMitigationEnabled
                                        ? Detail::ComputeExposedSlotMultiplier(a_actor, rawAR, cov, a_tuning)
                                        : 1.0f;
        out.linearScalingPerAr = LiveArmorScalingFactor() * 0.01f;
        out.linearBaseFactorSum = a_actor->GetArmorBaseFactorSum();

        if (a_tuning.enabled && a_tuning.gearMitigationEnabled && a_tuning.hyperbolicMitigation) {
            out.effectiveMitigation = ComputeHyperbolicMitigation(
                rawAR,
                cov.slotCeiling,
                a_tuning.armourHalfMitigationK,
                a_tuning.negativeArmourFloor);
        } else {
            const float maxCap = std::clamp(g_baselineMaxArmorRating * 0.01f, 0.10f, 0.95f);
            out.slotCeiling = maxCap;
            out.effectiveMitigation = std::clamp(
                rawAR * out.linearScalingPerAr + out.linearBaseFactorSum,
                a_tuning.negativeArmourFloor,
                maxCap);
        }
        return out;
    }

    void RefreshPlayerPreviewOnMainThread()
    {
        PlayerPreviewSnapshot snap{};
        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                const auto tuning = Settings::Snapshot();
                const auto eval = EvaluateActorMitigation(player, tuning);
                snap.valid = true;
                snap.rawArmourRating = eval.rawArmourRating;
                snap.slotCeiling = eval.slotCeiling;
                snap.effectiveMitigation = eval.effectiveMitigation;
                snap.heavyPlateCoverage = eval.heavyPlateCoverage;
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

    PlayerPreviewSnapshot ReadPlayerPreview() noexcept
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
                PlayerPreviewSnapshot copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }

    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h01 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42831, 44000) }.address() + 0x4F;
        const auto h03 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42833, 44002) }.address() + 0x13E;
        const auto h04 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42834, 44003) }.address() + 0x71;
        const auto h05 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42835, 44004) }.address() +
                         Util::ResolveOffset(0xB3, 0xB9, 0xB9);
        const auto h06 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42836, 44005) }.address() +
                         Util::ResolveOffset(0x15C, 0x156, 0x156);

        const auto applyDRBase = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42842, 44014) }.address();
        const auto h07 = applyDRBase + Util::ResolveOffset(0xDF, 0xD7, 0xD7);
        const auto h08 = applyDRBase + Util::ResolveOffset(0x13B, 0x133, 0x133);

        if (!Util::IsCallSite(h01) || !Util::IsCallSite(h03) || !Util::IsCallSite(h04) ||
            !Util::IsCallSite(h05) || !Util::IsCallSite(h06) ||
            !Util::IsCallSite(h07) || !Util::IsCallSite(h08)) {
            logger::error("Hooks: Mitigation group (H01, H03-H08) failed 0xE8 call-site validation; aborting group install.");
            return;
        }

        // patchsite 44000+0x4F/5, 1.7.104:44000+0x4F/5, 1.5.97:42831+0x4F/5
        ApplyDRCallerHook<1>::func = trampoline.write_call<5>(h01, ApplyDRCallerHook<1>::thunk);
        // patchsite 44002+0x13E/5, 1.7.104:44002+0x13E/5, 1.5.97:42833+0x13E/5
        ApplyDRCallerHook<3>::func = trampoline.write_call<5>(h03, ApplyDRCallerHook<3>::thunk);
        // patchsite 44003+0x71/5, 1.7.104:44003+0x71/5, 1.5.97:42834+0x71/5
        ApplyDRCallerHook<4>::func = trampoline.write_call<5>(h04, ApplyDRCallerHook<4>::thunk);
        // patchsite 44004+0xB9/5, 1.7.104:44004+0xB9/5, 1.5.97:42835+0xB3/5
        ApplyDRCallerHook<5>::func = trampoline.write_call<5>(h05, ApplyDRCallerHook<5>::thunk);
        // patchsite 44005+0x156/5, 1.7.104:44005+0x156/5, 1.5.97:42836+0x15C/5
        ApplyDRCallerHook<6>::func = trampoline.write_call<5>(h06, ApplyDRCallerHook<6>::thunk);
        // patchsite 44014+0xD7/5, 1.7.104:44014+0xD7/5, 1.5.97:42842+0xDF/5
        CombatGetDamageResistHook::func = trampoline.write_call<5>(h07, CombatGetDamageResistHook::thunk);
        // patchsite 44014+0x133/5, 1.7.104:44014+0x133/5, 1.5.97:42842+0x13B/5
        CombatTargetDamageResistEPHook::func = trampoline.write_call<5>(h08, CombatTargetDamageResistEPHook::thunk);

        logger::info(
            "Hooks: installed H01, H03-H08 mitigation group (H07=+{:X}, H08=+{:X}).",
            h07 - base,
            h08 - base);
    }
}
