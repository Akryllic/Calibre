#include "PCH.h"
#include "ToxicityHud.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <type_traits>

#include <FUCK_API.h>

#include "FlickHudKit.h"
#include "Settings.h"
#include "Toxicity.h"
#include "ToxicityMath.h"

namespace
{
    constexpr float FADE_SECONDS = 1.0f;
    constexpr float BAR_WIDTH_BASE = 224.0f;
    constexpr float BAR_HEIGHT_BASE = 10.0f;
    constexpr float PAD_X_BASE = 12.0f;
    constexpr float PAD_Y_BASE = 9.0f;
    constexpr float OUTER_MARGIN_BASE = 8.0f;
    constexpr float EMBLEM_RADIUS_BASE = 13.5f;
    constexpr float EMBLEM_GAP_BASE = 9.0f;

    // Fortiche Arcane toxicity accents harmonized with live Vel'dun chrome tokens from FlickHudKit.
    constexpr ImVec4 COL_DECOCTION{ 0.180f, 0.525f, 0.482f, 1.0f };
    constexpr ImVec4 COL_SAFE_POTION{ 0.243f, 0.620f, 0.447f, 1.0f };
    constexpr ImVec4 COL_SAFE_VALUE{ 0.360f, 0.780f, 0.580f, 0.98f };
    constexpr ImVec4 COL_OVERDOSE{ 0.769f, 0.212f, 0.306f, 1.0f };
    constexpr ImVec4 COL_OVERDOSE_TEXT{ 0.941f, 0.706f, 0.745f, 0.98f };

    std::atomic<std::uint64_t> g_readingBits{ 0u };
    FlickHudKit::FadeController g_fade{};
    FlickHudKit::DiskAtlas g_vialAtlas{ "Data/Interface/Calibre/toxicity_atlas.png", 1u, 1u };

    static_assert(std::is_trivially_copyable_v<Toxicity::PlayerToxicityPreview>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(Toxicity::PlayerToxicityPreview) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0u };

    // Standalone Vel'dun FLICK HUD window displaying reserved Decoction load, decaying Potion load, vial emblem, and Overdose notch (Fuzzlesz/FUCK_API/FUCK_API.h:506-530).
    class ToxicityWidget final : public FUCK::IWindow
    {
    public:
        const char* Id() const override { return "CalibreToxicity"; }
        const char* Title() const override { return "Alchemical Toxicity"; }

        bool IsOpen() const override
        {
            const auto reading = ToxicityMath::UnpackToxicityHudReading(g_readingBits.load(std::memory_order_acquire));
            return g_fade.ComputeAlpha(reading.wanted, FADE_SECONDS) > 0.0f;
        }

        void SetOpen(bool) override {}

        FUCK::WindowFlags GetFlags() const override
        {
            return FUCK::WindowFlags::kNoDecoration | FUCK::WindowFlags::kNoBackground |
                   FUCK::WindowFlags::kAutoResize | FUCK::WindowFlags::kPassInputToGame |
                   FUCK::WindowFlags::kCloseOnGameMenu | FUCK::WindowFlags::kEditable |
                   FUCK::WindowFlags::kScalable | FUCK::WindowFlags::kHideWithHUD;
        }

        ImVec2 GetDefaultSize() const override
        {
            return ImVec2(FUCK::UIScale(312.0f), FUCK::UIScale(56.0f));
        }

        // Positioned near bottom-center above standard status bars; drag and scale freely while F7 is open (Fuzzlesz/FUCK/src/FUCK-Windows.cpp:572-580).
        ImVec2 GetDefaultPos() const override
        {
            const auto screen = FUCK::GetDisplaySize();
            const auto size = GetDefaultSize();
            return ImVec2((screen.x - size.x) * 0.5f, screen.y * 0.86f - size.y);
        }

        void Draw() override
        {
            auto reading = ToxicityMath::UnpackToxicityHudReading(g_readingBits.load(std::memory_order_acquire));
            const float alpha = g_fade.ComputeAlpha(reading.wanted, FADE_SECONDS);
            if (alpha <= 0.0f) {
                return;
            }

            const float scale = std::max(0.25f, FUCK::GetWindowScale());
            const float u = FUCK::UIScale(1.0f) * scale;
            if (u <= 0.0f) {
                return;
            }

            // Show live sample segments while F7 is open at 0 Toxicity so the player can position and scale the bar.
            if (FlickHudKit::FadeController::IsPreviewMode(reading.wanted)) {
                reading.reserved = 45.0f;
                reading.decaying = 28.0f;
                reading.safeThreshold = 50.0f;
                reading.maxToxicity = 100.0f;
                reading.overdosed = true;
            }

            const auto pal = FlickHudKit::ResolveVeldunPalette(true);
            const float maxTox = std::max(10.0f, reading.maxToxicity);
            const float reserved = std::clamp(reading.reserved, 0.0f, maxTox);
            const float decaying = std::clamp(reading.decaying, 0.0f, std::max(0.0f, maxTox - reserved));
            const float total = reserved + decaying;
            const float safeFrac = std::clamp(reading.safeThreshold / maxTox, 0.05f, 1.0f);
            const float resFrac = std::clamp(reserved / maxTox, 0.0f, 1.0f);
            const float totFrac = std::clamp(total / maxTox, 0.0f, 1.0f);

            const bool frameless = (reading.backdrop == 0u);
            const float barW = BAR_WIDTH_BASE * u;
            const float barH = BAR_HEIGHT_BASE * u;
            const float padX = (frameless ? 3.0f : PAD_X_BASE) * u;
            const float padY = (frameless ? 2.0f : PAD_Y_BASE) * u;
            const float margin = OUTER_MARGIN_BASE * u;
            const float emblemR = EMBLEM_RADIUS_BASE * u;
            const float emblemGap = EMBLEM_GAP_BASE * u;
            const float emblemBlockW = reading.showEmblem ? (emblemR * 2.0f + emblemGap) : 0.0f;
            const float labelGap = reading.showLabel ? (5.0f * u) : 0.0f;
            const float shadowOff = std::max(1.0f, 1.0f * u);

            const char* title = reading.overdosed ? "Alchemical Overdose" : "Alchemical Toxicity";
            std::string valueText;
            ImFont* labelFont = nullptr;
            ImVec2 valSz{ 0.0f, 0.0f };
            float labelH = 0.0f;
            float minLabelW = 0.0f;

            if (reading.showLabel) {
                valueText = std::format("{:.0f} / {:.0f}", std::round(total), std::round(maxTox));
                labelFont = FlickHudKit::Font(reading.overdosed ? FUCK::Font::kBold : FUCK::Font::kMedium);
                const float fontSize = std::max(10.0f, 13.5f * u);
                if (labelFont) {
                    FUCK::PushFont(labelFont, fontSize);
                }
                const ImVec2 titleSz = FUCK::CalcTextSize(title);
                valSz = FUCK::CalcTextSize(valueText.c_str());
                labelH = std::max(titleSz.y, valSz.y);
                minLabelW = titleSz.x + 16.0f * u + valSz.x;
            }

            const float rightColW = std::max(barW, minLabelW);
            const float rightColH = labelH + labelGap + barH;
            const float contentW = emblemBlockW + rightColW;
            const float contentH = std::max(reading.showEmblem ? (emblemR * 2.0f) : 0.0f, rightColH);

            const float boxW = contentW + padX * 2.0f;
            const float boxH = contentH + padY * 2.0f;
            const float totalW = boxW + margin * 2.0f;
            const float totalH = boxH + margin * 2.0f;

            const ImVec2 origin = FUCK::GetCursorScreenPos();
            FUCK::Dummy(ImVec2(totalW, totalH));

            const ImVec2 boxMin{ origin.x + margin, origin.y + margin };
            const ImVec2 boxMax{ boxMin.x + boxW, boxMin.y + boxH };

            const float pulse = reading.overdosed
                                    ? (0.5f + 0.5f * std::sin(static_cast<float>(FUCK::GetTime()) * 5.0f))
                                    : 0.0f;

            if (reading.backdrop == 1u) {
                const float plateRounding = FlickHudKit::HasV9() ? std::min(5.0f, 3.5f * u) : std::min(2.0f, 2.0f * u);
                FlickHudKit::DrawThemedRectFilled(boxMin, boxMax, FlickHudKit::WithAlpha(pal.plateBg, alpha), plateRounding);
                const ImVec4 borderCol =
                    reading.overdosed
                        ? ImVec4(COL_OVERDOSE.x, COL_OVERDOSE.y, COL_OVERDOSE.z, (0.74f + 0.24f * pulse) * alpha)
                        : FlickHudKit::WithAlpha(pal.frameOuter, alpha);
                FlickHudKit::DrawThemedRect(boxMin, boxMax, borderCol, plateRounding, std::max(1.0f, 1.0f * u));
            } else if (reading.backdrop == 2u) {
                const float baseRound = std::min(boxH * 0.45f, 14.0f * u);
                for (int pass = 4; pass >= 0; --pass) {
                    const float expand = static_cast<float>(pass) * 1.6f * u;
                    FUCK::DrawRectFilled(
                        ImVec2(boxMin.x - expand, boxMin.y - expand),
                        ImVec2(boxMax.x + expand, boxMax.y + expand),
                        ImVec4(0.03f, 0.025f, 0.02f, 0.075f * alpha),
                        baseRound + expand);
                }
            }

            if (reading.showEmblem) {
                const ImVec2 emblemCenter{ boxMin.x + padX + emblemR, boxMin.y + boxH * 0.5f };
                FlickHudKit::DrawDiamondEmblemSocket(emblemCenter, emblemR, pal, alpha, u, reading.overdosed, COL_OVERDOSE);
                const ImVec4 vialBase = reading.overdosed ? COL_OVERDOSE_TEXT : pal.textPrimary;
                const ImVec4 vialTint{ vialBase.x, vialBase.y, vialBase.z, (reading.overdosed ? 0.98f : 0.95f) * alpha };
                if (!g_vialAtlas.DrawCell(0u, emblemCenter, emblemR * 0.76f, vialTint, 0.75f * alpha, shadowOff)) {
                    FlickHudKit::DrawDiamond(emblemCenter, emblemR * 0.40f, vialTint, ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
                }
            }

            const float colLeft = boxMin.x + padX + emblemBlockW;
            const float colRight = boxMax.x - padX;
            const float labelY = boxMin.y + (boxH - rightColH) * 0.5f;

            if (reading.showLabel) {
                const ImVec4 titleCol =
                    reading.overdosed ? FlickHudKit::WithAlpha(COL_OVERDOSE_TEXT, alpha) : FlickHudKit::WithAlpha(pal.textPrimary, alpha);
                const ImVec4 valCol =
                    reading.overdosed ? FlickHudKit::WithAlpha(COL_OVERDOSE_TEXT, alpha) : FlickHudKit::WithAlpha(COL_SAFE_VALUE, alpha);
                const ImVec4 shadowCol = FlickHudKit::WithAlpha(pal.shadow, alpha);

                FlickHudKit::DrawShadowedText(ImVec2(colLeft, labelY), titleCol, shadowCol, shadowOff, title);
                FlickHudKit::DrawShadowedText(ImVec2(colRight - valSz.x, labelY), valCol, shadowCol, shadowOff, valueText.c_str());

                if (labelFont) {
                    FUCK::PopFont();
                }
            }

            const float barY = labelY + labelH + labelGap;
            const ImVec2 trackMin{ colLeft, barY };
            const ImVec2 trackMax{ colRight, barY + barH };

            std::array<FlickHudKit::BarSegment, 4> segs{};
            std::size_t segCount = 0u;
            const float resSafeEnd = std::min(resFrac, safeFrac);
            if (resSafeEnd > 0.001f) {
                segs[segCount++] = { 0.0f, resSafeEnd, COL_DECOCTION };
            }
            if (resFrac > safeFrac + 0.001f) {
                segs[segCount++] = { safeFrac, resFrac, COL_OVERDOSE };
            }
            const float potSafeEnd = std::min(totFrac, safeFrac);
            if (potSafeEnd > resFrac + 0.001f) {
                segs[segCount++] = { resFrac, potSafeEnd, COL_SAFE_POTION };
            }
            const float potOverStart = std::max(resFrac, safeFrac);
            if (totFrac > potOverStart + 0.001f) {
                segs[segCount++] = { potOverStart, totFrac, COL_OVERDOSE };
            }

            FlickHudKit::DrawMultiSegmentBar(
                trackMin,
                trackMax,
                std::span<const FlickHudKit::BarSegment>{ segs.data(), segCount },
                pal,
                alpha,
                u,
                FlickHudKit::kMaxBarChamferPx,
                safeFrac,
                0,
                reading.overdosed,
                COL_OVERDOSE);
        }
    };

    ToxicityWidget g_widget;
}

namespace ToxicityHud
{
    FUCK::IWindow* GetWindow() noexcept
    {
        return &g_widget;
    }

    void SyncOnMainThread() noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool enabled = tuning.enabled && tuning.toxicityEnabled && tuning.toxicityHudBar;
        g_fade.enabled.store(enabled, std::memory_order_release);
        g_fade.alwaysShow.store(tuning.toxicityHudAlwaysShow, std::memory_order_release);

        if (!enabled) {
            g_fade.Reset();
            g_readingBits.store(0u, std::memory_order_release);
            return;
        }

        CalibreToxicityState st{};
        st.apiVersion = CALIBRE_API_VERSION;
        Toxicity::QueryPlayerState(st);

        ToxicityMath::ToxicityHudReading r{};
        r.reserved = std::max(0.0f, st.reservedToxicity);
        r.decaying = std::max(0.0f, st.decayingToxicity);
        r.safeThreshold = std::max(1.0f, st.effectiveSafeThreshold);
        r.maxToxicity = std::max(10.0f, st.effectiveMaxToxicity);
        r.overdosed = st.overdoseActive;
        r.wanted = (r.reserved + r.decaying) > 0.0f;
        r.backdrop = static_cast<std::uint8_t>(std::clamp(tuning.toxicityHudBackdrop, 0, 2));
        r.showEmblem = tuning.toxicityHudEmblem;
        r.showLabel = tuning.toxicityHudLabel;

        g_fade.RecordWanted(r.wanted);
        g_readingBits.store(ToxicityMath::PackToxicityHudReading(r), std::memory_order_release);
    }

    void Clear() noexcept
    {
        const auto tuning = Settings::Snapshot();
        g_fade.alwaysShow.store(false, std::memory_order_release);
        g_fade.Reset();
        ToxicityMath::ToxicityHudReading r{};
        r.backdrop = static_cast<std::uint8_t>(std::clamp(tuning.toxicityHudBackdrop, 0, 2));
        r.showEmblem = tuning.toxicityHudEmblem;
        r.showLabel = tuning.toxicityHudLabel;
        g_readingBits.store(ToxicityMath::PackToxicityHudReading(r), std::memory_order_release);
    }

    void WritePlayerPreview(const Toxicity::PlayerToxicityPreview& a_preview) noexcept
    {
        std::array<std::uint64_t, PREVIEW_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(a_preview), sizeof(a_preview));
        const std::uint32_t seq = g_previewSeq.load(std::memory_order_relaxed);
        g_previewSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0u; i < PREVIEW_WORDS; ++i) {
            g_previewWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_previewSeq.store(seq + 2u, std::memory_order_release);
    }

    Toxicity::PlayerToxicityPreview ReadPlayerPreview() noexcept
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
                Toxicity::PlayerToxicityPreview copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }
}
