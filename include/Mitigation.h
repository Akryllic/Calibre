#pragma once

#include "CalibreAPI.h"
#include "Settings.h"

namespace Mitigation
{
    struct ActorMitigationEval
    {
        float rawArmourRating{ 0.0f };
        float slotCeiling{ 0.38f };
        float effectiveMitigation{ 0.0f };
        float heavyPlateCoverage{ 0.0f };
        float lightCoverage{ 0.0f };
        float wornArmorWeight{ 0.0f };
        bool allFourCloth{ true };
        float exposedSlotMultiplier{ 1.0f };
        float linearScalingPerAr{ 0.0012f };
        float linearBaseFactorSum{ 0.0f };
    };

    struct PlayerPreviewSnapshot
    {
        bool valid{ false };
        float rawArmourRating{ 0.0f };
        float slotCeiling{ 0.38f };
        float effectiveMitigation{ 0.0f };
        float heavyPlateCoverage{ 0.0f };
    };

    // Linked stack-allocated hit context for U02 and H01..H06 callers of HitData::ApplyDamageReduction.
    struct ScopedHitContext
    {
        RE::HitData* hitData{ nullptr };
        RE::Actor* target{ nullptr };
        ScopedHitContext* prev{ nullptr };
        float armourMitigation{ 0.0f };
        float postMitigationMult{ 1.0f };
        float slotCeiling{ 0.75f };
        float negativeFloor{ -0.50f };
        float netMitigation{ 0.0f };
        bool deferToH08{ false };
        bool computed{ false };
        bool evaluatingEp37{ false };

        explicit ScopedHitContext(RE::HitData* a_hitData) noexcept;
        ~ScopedHitContext() noexcept;

        ScopedHitContext(const ScopedHitContext&) = delete;
        ScopedHitContext& operator=(const ScopedHitContext&) = delete;
    };

    void CaptureBaselineGmsts();
    void SyncArmourGmstsOnMainThread(const Settings::RuntimeTuning& a_tuning);

    [[nodiscard]] ActorMitigationEval EvaluateActorMitigation(
        RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept;

    [[nodiscard]] float ComputeHyperbolicMitigation(
        float a_effectiveAR,
        float a_slotCeiling,
        float a_halfMitigationK,
        float a_negativeFloor) noexcept;

    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] PlayerPreviewSnapshot ReadPlayerPreview() noexcept;

    // Installs H01, H03-H08 onto the shared SKSE trampoline; U02 installs H02 in Hooks.cpp.
    void InstallHooks();
}
