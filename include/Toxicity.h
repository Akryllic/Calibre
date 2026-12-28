#pragma once

#include <cstdint>

#include "CalibreAPI.h"
#include "Settings.h"

namespace Toxicity
{
    enum class PotionKind : std::uint8_t
    {
        kExempt = 0,
        kCombatPotion,
        kDecoction
    };

    struct PlayerToxicityPreview
    {
        bool valid{ false };
        std::uint32_t ownedAlchemyRanks{ 0 };
        std::uint32_t totalAlchemyRanks{ 0 };
        std::uint32_t activeDecoctionCount{ 0 };
        float alchemySkill{ 15.0f };
        float effectiveSafeThresholdPct{ 50.0f };
        float effectiveDecayPerSec{ 0.55f };
        CalibreToxicityState state{};
    };

    // Installs V12 (PlayerCharacter::DrinkPotion) and V13 (PlayerCharacter::EffectRemoved) hooks.
    void InstallHooks();

    void LoadForms();
    void RegisterSinks();
    void ResetTransientState() noexcept;

    // Rebuilds reserved Decoction Toxicity from active player effects after save load.
    void ReconcileActiveDecoctionsOnLoad();

    [[nodiscard]] PotionKind ClassifyPotion(const RE::AlchemyItem* a_potion) noexcept;
    [[nodiscard]] bool HasActiveToxicity() noexcept;
    [[nodiscard]] bool IsOverdosed() noexcept;
    [[nodiscard]] std::uint64_t LastDrinkMs() noexcept;

    // Idle-zero per-frame tick handling combat potion decay and Overdose Vitality drain.
    void TickPlayerFromRegenHook(RE::Actor* a_player, float a_delta, const Settings::RuntimeTuning& a_tuning) noexcept;

    void QueryPlayerState(CalibreToxicityState& a_outState) noexcept;

    void RefreshPlayerPreviewOnMainThread();
    [[nodiscard]] PlayerToxicityPreview ReadPlayerPreview() noexcept;
}
