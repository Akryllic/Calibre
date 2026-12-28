#include "PCH.h"
#include "Poise.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "PoiseMath.h"
#include "Settings.h"

namespace
{
    static_assert(std::is_trivially_copyable_v<Poise::PlayerPoisePreview>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(Poise::PlayerPoisePreview) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0u };
}

namespace Poise::Hud
{
    // Poise-only TrueHUD Special Resource Bar callback; returning maxPoise when idle lets TrueHUD auto-hide the bar (ersh1/TrueHUD/swf/Widgets/TrueHUD_InfoBarBase.as:294).
    float GetCurrentSpecialResource(RE::Actor* a_actor) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!a_actor || !tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled || tuning.trueHudPoiseBar == 0) {
            return 0.0f;
        }
        CalibrePoiseState poise{};
        poise.apiVersion = CALIBRE_API_VERSION;
        Poise::QueryActorPoiseState(a_actor, poise);
        return poise.poiseBroken ? 0.0f : poise.currentPoise;
    }

    float GetMaxSpecialResource(RE::Actor* a_actor) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!a_actor || !tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled || tuning.trueHudPoiseBar == 0) {
            return 0.0f;
        }
        CalibrePoiseState poise{};
        poise.apiVersion = CALIBRE_API_VERSION;
        Poise::QueryActorPoiseState(a_actor, poise);
        return std::max(PoiseMath::kMinMaxPoise, poise.maxPoise);
    }
}

namespace Poise
{
    void RefreshPlayerPreviewOnMainThread()
    {
        PlayerPoisePreview snap{};
        const auto tuning = Settings::Snapshot();
        snap.poiseEnabled = tuning.enabled && tuning.staminaEnabled && tuning.poiseEnabled;
        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);

        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                SyncPlayerMetricsOnMainThread(player);
                CalibrePoiseState state{};
                state.apiVersion = CALIBRE_API_VERSION;
                QueryActorPoiseState(player, state);
                snap.valid = true;
                snap.poiseBroken = state.poiseBroken;
                snap.hyperArmorActive = state.hyperArmorActive;
                snap.currentPoise = state.currentPoise;
                snap.maxPoise = state.maxPoise;
            }
        }

        std::array<std::uint64_t, PREVIEW_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(snap), sizeof(snap));
        const std::uint32_t seq = g_previewSeq.load(std::memory_order_relaxed);
        g_previewSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0u; i < PREVIEW_WORDS; ++i) {
            g_previewWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_previewSeq.store(seq + 2u, std::memory_order_release);
    }

    PlayerPoisePreview ReadPlayerPreview() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_previewSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, PREVIEW_WORDS> raw{};
            for (std::size_t i = 0u; i < PREVIEW_WORDS; ++i) {
                raw[i] = g_previewWords[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_previewSeq.load(std::memory_order_relaxed) == seq1) {
                PlayerPoisePreview copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }
}
