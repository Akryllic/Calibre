#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include <FUCK_API.h>

// Header-only FLICK v11 (version >= 7 floor) Vel'dun HUD kit for Skyrim SE SKSE plugins.
// Supports Vel'dun Lato typography, live Vel'dun.ini theme lookup, <= 2.0f chamfered multi-segment bars,
// threshold notches, double-bevel diamond emblem sockets, 1px shadowed text, F7 preview, and idle-zero auto-fade.

namespace FlickHudKit
{
    inline constexpr std::uint32_t kMinHostApiVersion = 7u;
    inline constexpr float kMaxBarChamferPx = 2.0f;

    namespace Detail
    {
        inline std::atomic<int> g_apiVersion{ 0 };

        [[nodiscard]] inline std::int64_t NowTicks() noexcept
        {
            return std::chrono::steady_clock::now().time_since_epoch().count();
        }

        [[nodiscard]] inline float SecondsSince(std::int64_t a_thenTicks) noexcept
        {
            const std::chrono::steady_clock::duration gap{ NowTicks() - a_thenTicks };
            return std::chrono::duration<float>(gap).count();
        }
    }

    // Connects to FUCK.dll with a configurable runtime ABI floor (default v7) instead of hard-failing below FUCK_API_VERSION (Fuzzlesz/FUCK_API/FUCK_API.h:4,1022-1047).
    // Call once on the game thread after SKSE kDataLoaded; returns false when FUCK.dll is absent or older than a_minVersion.
    [[nodiscard]] inline bool ConnectWithFloor(const char* a_pluginName, std::uint32_t a_minVersion = kMinHostApiVersion)
    {
        if (!a_pluginName || a_pluginName[0] == '\0') {
            return false;
        }
        auto handle = GetModuleHandleW(L"FUCK.dll");
        if (!handle) {
            return false;
        }
        auto fetcher = reinterpret_cast<void* (*)()>(GetProcAddress(handle, "RequestFUCK"));
        if (!fetcher) {
            return false;
        }
        auto* iface = static_cast<FUCK_Interface*>(fetcher());
        if (!iface || iface->version < a_minVersion) {
            return false;
        }
        FUCK::GetInterface() = iface;
        FUCK::g_pluginName = a_pluginName;
        if (iface->LoadTranslation) {
            iface->LoadTranslation(a_pluginName);
        }
        Detail::g_apiVersion.store(static_cast<int>(iface->version), std::memory_order_release);
        return true;
    }

    // Caches the active host ABI version after an external FUCK::Connect call so draw-thread checks stay lock-free.
    inline void CacheVersion() noexcept
    {
        const auto* iface = FUCK::GetInterface();
        Detail::g_apiVersion.store(iface ? static_cast<int>(iface->version) : 0, std::memory_order_release);
    }

    [[nodiscard]] inline int ApiVersion() noexcept
    {
        return Detail::g_apiVersion.load(std::memory_order_acquire);
    }

    [[nodiscard]] inline bool HasV8() noexcept { return ApiVersion() >= 8; }
    [[nodiscard]] inline bool HasV9() noexcept { return ApiVersion() >= 9; }
    [[nodiscard]] inline bool HasV10() noexcept { return ApiVersion() >= 10; }
    [[nodiscard]] inline bool HasV11() noexcept { return ApiVersion() >= 11; }

    // Resolves Vel'dun Lato and game-icon faces on v8+ hosts and falls back cleanly on v7 hosts (Fuzzlesz/FUCK/src/FUCK-Host.cpp:56-71).
    [[nodiscard]] inline ImFont* Font(FUCK::Font a_font) noexcept
    {
        if (!FUCK::GetInterface()) {
            return nullptr;
        }
        if (a_font == FUCK::Font::kRegular || a_font == FUCK::Font::kLarge) {
            return FUCK::GetFont(a_font);
        }
#if defined(FUCK_API_VERSION) && FUCK_API_VERSION >= 8
        if (!HasV8()) {
            return a_font == FUCK::Font::kGameIcons ? nullptr : FUCK::GetFont(FUCK::Font::kRegular);
        }
        if (ImFont* resolved = FUCK::GetFont(a_font)) {
            return resolved;
        }
        return a_font == FUCK::Font::kGameIcons ? nullptr : FUCK::GetFont(FUCK::Font::kRegular);
#else
        return FUCK::GetFont(FUCK::Font::kRegular);
#endif
    }

    [[nodiscard]] inline ImVec4 StyleColor(ImGuiCol a_col, const ImVec4& a_fallback)
    {
        const auto* iface = FUCK::GetInterface();
        if (iface && iface->GetStyleColorVec4) {
            ImVec4 col{};
            iface->GetStyleColorVec4(a_col, &col.x, &col.y, &col.z, &col.w);
            return col;
        }
        return a_fallback;
    }

#if defined(FUCK_API_VERSION) && FUCK_API_VERSION >= 9
    // Reads FLICK theme colors on v9+ hosts; falls back to ImGuiCol slots for border keys omitted by upstream GetColorVec4 (Fuzzlesz/FUCK/src/ImGui/Styles.cpp:87-123,564-569).
    [[nodiscard]] inline ImVec4 ThemeColor(FUCK::ThemeColor a_which, const ImVec4& a_fallback)
    {
        if (a_which == FUCK::ThemeColor::kWidgetBorder) {
            const ImVec4 grip = StyleColor(ImGuiCol_ResizeGrip, a_fallback);
            return grip.w > 0.05f ? grip : StyleColor(ImGuiCol_Border, a_fallback);
        }
        if (a_which == FUCK::ThemeColor::kWidgetBorderActive) {
            return StyleColor(ImGuiCol_ResizeGripHovered, a_fallback);
        }
        if (a_which == FUCK::ThemeColor::kSeparator) {
            return StyleColor(ImGuiCol_Separator, a_fallback);
        }
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->GetThemeColor) {
            ImVec4 col{};
            iface->GetThemeColor(static_cast<int>(a_which), &col.x, &col.y, &col.z, &col.w);
            return col;
        }
        return a_fallback;
    }
#endif

    // Draws a filled rect honoring FLICK's active inverted-corner theme on v9+ hosts (Fuzzlesz/FUCK/src/ImGui/Widgets/Corners.cpp:115-121).
    inline void DrawThemedRectFilled(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_col, float a_rounding,
                                     int a_corners = ImDrawFlags_RoundCornersAll)
    {
        if (a_col.w <= 0.0f) {
            return;
        }
#if defined(FUCK_API_VERSION) && FUCK_API_VERSION >= 9
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->DrawThemedRectFilled) {
            iface->DrawThemedRectFilled(a_min, a_max, a_col, a_rounding, a_corners);
            return;
        }
#else
        (void)a_corners;
#endif
        FUCK::DrawRectFilled(a_min, a_max, a_col, a_rounding);
    }

    // Draws a rect border honoring FLICK's active inverted-corner theme on v9+ hosts (Fuzzlesz/FUCK/src/ImGui/Widgets/Corners.cpp:123-129).
    inline void DrawThemedRect(const ImVec2& a_min, const ImVec2& a_max, const ImVec4& a_col, float a_rounding,
                               float a_thickness = 1.0f)
    {
        if (a_col.w <= 0.0f || a_thickness <= 0.0f) {
            return;
        }
#if defined(FUCK_API_VERSION) && FUCK_API_VERSION >= 9
        const auto* iface = FUCK::GetInterface();
        if (HasV9() && iface && iface->DrawThemedRect) {
            iface->DrawThemedRect(a_min, a_max, a_col, a_rounding, a_thickness);
            return;
        }
#endif
        FUCK::DrawRect(a_min, a_max, a_col, a_rounding, a_thickness);
    }

    [[nodiscard]] inline ImVec4 WithAlpha(const ImVec4& a_col, float a_alpha) noexcept
    {
        return { a_col.x, a_col.y, a_col.z, std::clamp(a_col.w * a_alpha, 0.0f, 1.0f) };
    }

    [[nodiscard]] inline ImVec4 LiftTone(const ImVec4& a_col, float a_lift, float a_alphaMul) noexcept
    {
        return {
            std::clamp(a_col.x + (1.0f - a_col.x) * a_lift, 0.0f, 1.0f),
            std::clamp(a_col.y + (1.0f - a_col.y) * a_lift, 0.0f, 1.0f),
            std::clamp(a_col.z + (1.0f - a_col.z) * a_lift, 0.0f, 1.0f),
            std::clamp(a_col.w * a_alphaMul, 0.0f, 1.0f),
        };
    }

    // Vel'dun obsidian/parchment chrome defaults matching Vel'dun.ini, overridden live when inheritFlickTheme is enabled.
    struct Palette
    {
        ImVec4 plateBg{ 0.114f, 0.102f, 0.090f, 0.957f };      // #1D1A17F4
        ImVec4 trackBg{ 0.098f, 0.098f, 0.098f, 0.922f };      // #191919EB
        ImVec4 frameOuter{ 0.820f, 0.780f, 0.682f, 0.925f };   // #D1C7AEEC
        ImVec4 frameInner{ 0.490f, 0.467f, 0.404f, 1.000f };   // #7D7767FF
        ImVec4 emblemFill{ 0.086f, 0.078f, 0.071f, 0.950f };
        ImVec4 textPrimary{ 0.918f, 0.894f, 0.863f, 0.960f };
        ImVec4 textMuted{ 0.667f, 0.627f, 0.478f, 1.000f };    // #AAA07AFF
        ImVec4 textDisabled{ 0.729f, 0.737f, 0.745f, 0.651f }; // #BABCBEA6
        ImVec4 notch{ 0.918f, 0.894f, 0.863f, 0.960f };
        ImVec4 shadow{ 0.000f, 0.000f, 0.000f, 0.880f };
    };

    [[nodiscard]] inline Palette ResolveVeldunPalette(bool a_inheritFlickTheme = true)
    {
        Palette p{};
        if (a_inheritFlickTheme && HasV9()) {
            const ImVec4 winBg = StyleColor(ImGuiCol_WindowBg, p.plateBg);
            if (winBg.w > 0.05f) {
                p.plateBg = winBg;
            }
#if defined(FUCK_API_VERSION) && FUCK_API_VERSION >= 9
            const ImVec4 wBorder = ThemeColor(FUCK::ThemeColor::kWidgetBorder, p.frameOuter);
            if (wBorder.w > 0.05f) {
                p.frameOuter = wBorder;
            }
            const ImVec4 tBorder = ThemeColor(FUCK::ThemeColor::kTabBorder, p.frameInner);
            if (tBorder.w > 0.05f) {
                p.frameInner = tBorder;
            }
            const ImVec4 hdrText = ThemeColor(FUCK::ThemeColor::kHeaderText, p.textMuted);
            if (hdrText.w > 0.05f) {
                p.textMuted = hdrText;
            }
#else
            const ImVec4 grip = StyleColor(ImGuiCol_ResizeGrip, p.frameOuter);
            if (grip.w > 0.05f) {
                p.frameOuter = grip;
            }
#endif
            const ImVec4 disText = StyleColor(ImGuiCol_TextDisabled, p.textDisabled);
            if (disText.w > 0.05f) {
                p.textDisabled = disText;
            }
        }
        return p;
    }

    // Lock-free HUD auto-fade state shared between the game thread (RecordWanted) and the FLICK draw thread (ComputeAlpha).
    // Short-circuits on g_lastWantedTicks == 0 so idle frames perform zero steady_clock calls.
    struct FadeController
    {
        std::atomic<std::int64_t> g_lastWantedTicks{ 0 };
        std::atomic<bool> enabled{ true };
        std::atomic<bool> alwaysShow{ false };
        bool wasWanted{ false };

        // Call on the game thread whenever HUD state refreshes.
        void RecordWanted(bool a_wanted) noexcept
        {
            if (a_wanted || wasWanted) {
                g_lastWantedTicks.store(Detail::NowTicks(), std::memory_order_relaxed);
            }
            wasWanted = a_wanted;
        }

        // Call on save load, revert, or widget disable to return immediately to idle-zero.
        void Reset() noexcept
        {
            wasWanted = false;
            g_lastWantedTicks.store(0, std::memory_order_release);
        }

        // Call on the FLICK draw thread from IsOpen() and Draw().
        // Returns 1.0f while the F7 FLICK menu is open so players can position and scale idle widgets.
        [[nodiscard]] float ComputeAlpha(bool a_wanted, float a_fadeSeconds = 1.0f) noexcept
        {
            if (!enabled.load(std::memory_order_relaxed)) {
                return 0.0f;
            }
            if (FUCK::IsMenuOpen() || alwaysShow.load(std::memory_order_relaxed) || a_wanted) {
                return 1.0f;
            }
            std::int64_t lastWanted = g_lastWantedTicks.load(std::memory_order_relaxed);
            if (lastWanted == 0) {
                return 0.0f;
            }
            const float fadeDur = std::max(0.05f, a_fadeSeconds);
            const float elapsed = Detail::SecondsSince(lastWanted);
            if (elapsed >= fadeDur) {
                g_lastWantedTicks.compare_exchange_strong(lastWanted, 0, std::memory_order_relaxed);
                return 0.0f;
            }
            return std::clamp(1.0f - elapsed / fadeDur, 0.0f, 1.0f);
        }

        [[nodiscard]] static bool IsPreviewMode(bool a_wanted) noexcept
        {
            return FUCK::IsMenuOpen() && !a_wanted;
        }
    };

    // Draws 1px drop-shadowed text in screen space while suppressing ImGui's secondary text shadow pass.
    inline void DrawShadowedText(const ImVec2& a_pos, const ImVec4& a_ink, const ImVec4& a_shadow, float a_shadowOffset,
                                 const char* a_text)
    {
        if (!a_text || !*a_text || a_ink.w <= 0.0f) {
            return;
        }
        FUCK::PushStyleColor(ImGuiCol_TextShadow, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        if (a_shadow.w > 0.0f && a_shadowOffset > 0.0f) {
            FUCK::SetCursorScreenPos(ImVec2(a_pos.x + a_shadowOffset, a_pos.y + a_shadowOffset));
            FUCK::TextColored(a_shadow, "%s", a_text);
        }
        FUCK::SetCursorScreenPos(a_pos);
        FUCK::TextColored(a_ink, "%s", a_text);
        FUCK::PopStyleColor();
    }

    inline void DrawDiamond(const ImVec2& a_center, float a_radius, const ImVec4& a_fill, const ImVec4& a_border,
                            float a_thickness)
    {
        const ImVec2 top{ a_center.x, a_center.y - a_radius };
        const ImVec2 right{ a_center.x + a_radius, a_center.y };
        const ImVec2 bottom{ a_center.x, a_center.y + a_radius };
        const ImVec2 left{ a_center.x - a_radius, a_center.y };
        if (a_fill.w > 0.0f) {
            FUCK::DrawQuadFilled(top, right, bottom, left, a_fill);
        }
        if (a_border.w > 0.0f && a_thickness > 0.0f) {
            FUCK::DrawQuad(top, right, bottom, left, a_border, a_thickness);
        }
    }

    // Draws a horizontally chamfered bar fill with bevel clamped to <= 2.0f * u for crisp HUD geometry.
    inline void DrawChamferBarFilled(const ImVec2& a_min, const ImVec2& a_max, float a_chamfer, const ImVec4& a_col)
    {
        if (a_col.w <= 0.0f || a_max.x <= a_min.x || a_max.y <= a_min.y) {
            return;
        }
        const float ch = std::min({ a_chamfer, (a_max.x - a_min.x) * 0.45f, (a_max.y - a_min.y) * 0.5f });
        if (ch <= 0.5f) {
            FUCK::DrawRectFilled(a_min, a_max, a_col, 0.0f);
            return;
        }
        const float midY = (a_min.y + a_max.y) * 0.5f;
        FUCK::DrawTriangleFilled(ImVec2(a_min.x, midY), ImVec2(a_min.x + ch, a_min.y), ImVec2(a_min.x + ch, a_max.y),
                                 a_col);
        FUCK::DrawRectFilled(ImVec2(a_min.x + ch, a_min.y), ImVec2(a_max.x - ch, a_max.y), a_col, 0.0f);
        FUCK::DrawTriangleFilled(ImVec2(a_max.x, midY), ImVec2(a_max.x - ch, a_max.y), ImVec2(a_max.x - ch, a_min.y),
                                 a_col);
    }

    inline void DrawChamferBarOutline(const ImVec2& a_min, const ImVec2& a_max, float a_chamfer, const ImVec4& a_col,
                                      float a_thickness)
    {
        if (a_col.w <= 0.0f || a_thickness <= 0.0f || a_max.x <= a_min.x || a_max.y <= a_min.y) {
            return;
        }
        const float ch = std::min({ a_chamfer, (a_max.x - a_min.x) * 0.45f, (a_max.y - a_min.y) * 0.5f });
        if (ch <= 0.5f) {
            FUCK::DrawRect(a_min, a_max, a_col, 0.0f, a_thickness);
            return;
        }
        const float midY = (a_min.y + a_max.y) * 0.5f;
        const std::array<ImVec2, 6> pts{ {
            { a_min.x, midY },
            { a_min.x + ch, a_min.y },
            { a_max.x - ch, a_min.y },
            { a_max.x, midY },
            { a_max.x - ch, a_max.y },
            { a_min.x + ch, a_max.y },
        } };
        for (std::size_t i = 0; i < pts.size(); ++i) {
            FUCK::DrawLine(pts[i], pts[(i + 1) % pts.size()], a_col, a_thickness);
        }
    }

    struct BarSegment
    {
        float startFrac{ 0.0f };
        float endFrac{ 0.0f };
        ImVec4 color{ 0.243f, 0.620f, 0.447f, 1.0f };
    };

    // Draws a Vel'dun <= 2.0f chamfered multi-segment bar with recessed track, specular top sheen, double-bevel frame,
    // optional discrete division ticks, and an optional threshold notch diamond/hairline.
    inline void DrawMultiSegmentBar(const ImVec2& a_barMin, const ImVec2& a_barMax, std::span<const BarSegment> a_segments,
                                    const Palette& a_pal, float a_alpha, float a_u, float a_chamferBase = 2.0f,
                                    float a_thresholdFrac = -1.0f, int a_dividers = 0, bool a_alert = false,
                                    const ImVec4& a_alertCol = ImVec4(0.788f, 0.251f, 0.220f, 1.0f))
    {
        if (a_alpha <= 0.0f || a_u <= 0.0f) {
            return;
        }
        const float chamfer = std::min(kMaxBarChamferPx, std::max(0.0f, a_chamferBase)) * a_u;
        const float stroke = std::max(1.0f, 1.0f * a_u);
        const float shadowOff = std::max(1.0f, 1.0f * a_u);

        DrawChamferBarFilled(ImVec2(a_barMin.x + shadowOff, a_barMin.y + shadowOff),
                             ImVec2(a_barMax.x + shadowOff, a_barMax.y + shadowOff), chamfer,
                             ImVec4(0.0f, 0.0f, 0.0f, 0.52f * a_alpha));
        DrawChamferBarOutline(ImVec2(a_barMin.x - stroke, a_barMin.y - stroke),
                              ImVec2(a_barMax.x + stroke, a_barMax.y + stroke), chamfer + stroke * 0.5f,
                              ImVec4(0.0f, 0.0f, 0.0f, 0.85f * a_alpha), stroke);

        DrawChamferBarFilled(a_barMin, a_barMax, chamfer, WithAlpha(a_pal.trackBg, a_alpha));

        const float inset = std::max(1.0f, 1.1f * a_u);
        const ImVec2 innerMin{ a_barMin.x + inset, a_barMin.y + inset };
        const ImVec2 innerMax{ a_barMax.x - inset, a_barMax.y - inset };
        const float innerW = std::max(1.0f, innerMax.x - innerMin.x);
        const float innerH = std::max(1.0f, innerMax.y - innerMin.y);
        const float innerCh = std::max(0.0f, chamfer - inset * 0.65f);
        const float sheenH = std::max(1.25f, innerH * 0.36f);

        for (const auto& seg : a_segments) {
            const float f0 = std::clamp(seg.startFrac, 0.0f, 1.0f);
            const float f1 = std::clamp(seg.endFrac, f0, 1.0f);
            if (f1 - f0 <= 0.001f) {
                continue;
            }
            const float x0 = innerMin.x + innerW * f0;
            const float x1 = innerMin.x + innerW * f1;
            const ImVec4 bodyCol = WithAlpha(seg.color, 0.94f * a_alpha);
            const ImVec4 sheenCol = LiftTone(seg.color, 0.22f, 0.86f * a_alpha);
            const float leftClip = (f0 <= 0.001f) ? innerCh : 0.0f;
            const float rightClip = (f1 >= 0.999f) ? innerCh : 0.0f;
            const float midY = (innerMin.y + innerMax.y) * 0.5f;

            if (leftClip > 0.5f) {
                FUCK::DrawTriangleFilled(ImVec2(x0, midY), ImVec2(x0 + leftClip, innerMin.y),
                                         ImVec2(x0 + leftClip, innerMax.y), bodyCol);
            }
            if (rightClip > 0.5f) {
                FUCK::DrawTriangleFilled(ImVec2(x1, midY), ImVec2(x1 - rightClip, innerMax.y),
                                         ImVec2(x1 - rightClip, innerMin.y), bodyCol);
            }
            const float rx0 = x0 + leftClip;
            const float rx1 = x1 - rightClip;
            if (rx1 > rx0) {
                FUCK::DrawRectFilled(ImVec2(rx0, innerMin.y), ImVec2(rx1, innerMax.y), bodyCol, 0.0f);
                FUCK::DrawRectFilled(ImVec2(rx0, innerMin.y), ImVec2(rx1, innerMin.y + sheenH), sheenCol, 0.0f);
            }
        }

        if (a_dividers > 1) {
            const float step = innerW / static_cast<float>(a_dividers);
            for (int i = 1; i < a_dividers; ++i) {
                const float dx = std::floor(innerMin.x + static_cast<float>(i) * step);
                FUCK::DrawLine(ImVec2(dx, innerMin.y), ImVec2(dx, innerMax.y),
                               ImVec4(0.0f, 0.0f, 0.0f, 0.78f * a_alpha), stroke);
                FUCK::DrawLine(ImVec2(dx + stroke, innerMin.y), ImVec2(dx + stroke, innerMax.y),
                               WithAlpha(a_pal.frameInner, 0.55f * a_alpha), stroke);
            }
        }

        const ImVec4 outerCol = a_alert ? WithAlpha(a_alertCol, 0.92f * a_alpha) : WithAlpha(a_pal.frameOuter, 0.92f * a_alpha);
        DrawChamferBarOutline(innerMin, innerMax, innerCh, WithAlpha(a_pal.frameInner, 0.65f * a_alpha), stroke);
        DrawChamferBarOutline(a_barMin, a_barMax, chamfer, outerCol, a_alert ? std::max(1.25f, 1.35f * a_u) : stroke);

        if (a_thresholdFrac > 0.01f && a_thresholdFrac < 0.99f) {
            const float nx = innerMin.x + innerW * a_thresholdFrac;
            const float midY = (a_barMin.y + a_barMax.y) * 0.5f;
            const float ext = 2.0f * a_u;
            FUCK::DrawLine(ImVec2(nx, a_barMin.y - ext), ImVec2(nx, a_barMax.y + ext), WithAlpha(a_pal.notch, a_alpha),
                           std::max(1.25f, 1.4f * a_u));
            DrawDiamond(ImVec2(nx, midY), 2.8f * a_u, WithAlpha(a_pal.notch, a_alpha),
                        ImVec4(0.0f, 0.0f, 0.0f, 0.85f * a_alpha), std::max(0.8f, 0.8f * a_u));
        }
    }

    // Draws a double-bevel Vel'dun diamond emblem socket ready for an atlas icon or game-icons glyph.
    inline void DrawDiamondEmblemSocket(const ImVec2& a_center, float a_radius, const Palette& a_pal, float a_alpha,
                                        float a_u, bool a_alert = false,
                                        const ImVec4& a_alertCol = ImVec4(0.788f, 0.251f, 0.220f, 1.0f))
    {
        if (a_alpha <= 0.0f || a_radius <= 0.0f) {
            return;
        }
        const ImVec4 outerCol = a_alert ? WithAlpha(a_alertCol, 0.94f * a_alpha) : WithAlpha(a_pal.frameOuter, 0.94f * a_alpha);
        DrawDiamond(a_center, a_radius + 1.3f * a_u, ImVec4(0.0f, 0.0f, 0.0f, 0.78f * a_alpha),
                    ImVec4(0.0f, 0.0f, 0.0f, 0.0f), 0.0f);
        DrawDiamond(a_center, a_radius, WithAlpha(a_pal.emblemFill, a_alpha), outerCol,
                    a_alert ? std::max(1.4f, 1.5f * a_u) : std::max(1.1f, 1.2f * a_u));
        if (a_radius > 4.0f * a_u) {
            DrawDiamond(a_center, a_radius - 2.2f * a_u, ImVec4(0.0f, 0.0f, 0.0f, 0.0f),
                        WithAlpha(a_pal.frameInner, 0.55f * a_alpha), std::max(0.8f, 0.85f * a_u));
        }
    }

    // Descriptor matching the C++23 RGBA8 atlas headers emitted by tools/ui_assets/svg_to_atlas.py.
    struct EmbeddedRgbaAtlas
    {
        std::uint32_t width{ 0 };
        std::uint32_t height{ 0 };
        std::uint32_t cellSize{ 0 };
        std::uint32_t cols{ 1 };
        std::uint32_t rows{ 1 };
        std::span<const std::uint8_t> rgba{};
    };

    // Draw-thread-only FLICK disk atlas cache; keeps a raw host handle so process shutdown never calls an unloaded FUCK.dll (Fuzzlesz/FUCK_API/FUCK_API.h:374-389,1891-1895).
    class DiskAtlas
    {
    public:
        constexpr DiskAtlas(const char* a_pngPath, std::uint32_t a_cols, std::uint32_t a_rows) noexcept :
            _path(a_pngPath), _cols(a_cols), _rows(a_rows)
        {}

        [[nodiscard]] bool DrawCell(std::uint32_t a_index, const ImVec2& a_center, float a_radius,
                                    const ImVec4& a_tint, float a_shadowAlpha, float a_shadowOffset)
        {
            if (!_path || _cols == 0 || _rows == 0 || a_index >= (_cols * _rows) || a_radius <= 0.0f ||
                a_tint.w <= 0.0f) {
                return false;
            }
            void* handle = EnsureReady();
            if (!handle) {
                return false;
            }
            const auto tex = reinterpret_cast<ImTextureID>(handle);
            const std::uint32_t col = a_index % _cols;
            const std::uint32_t row = a_index / _cols;
            const ImVec2 uv0{ static_cast<float>(col) / static_cast<float>(_cols),
                              static_cast<float>(row) / static_cast<float>(_rows) };
            const ImVec2 uv1{ static_cast<float>(col + 1) / static_cast<float>(_cols),
                              static_cast<float>(row + 1) / static_cast<float>(_rows) };
            const ImVec2 p0{ a_center.x - a_radius, a_center.y - a_radius };
            const ImVec2 p1{ a_center.x + a_radius, a_center.y + a_radius };
            if (a_shadowAlpha > 0.0f && a_shadowOffset > 0.0f) {
                FUCK::AddImage(tex, ImVec2(p0.x + a_shadowOffset, p0.y + a_shadowOffset),
                               ImVec2(p1.x + a_shadowOffset, p1.y + a_shadowOffset), uv0, uv1,
                               ImVec4(0.0f, 0.0f, 0.0f, a_shadowAlpha));
            }
            FUCK::AddImage(tex, p0, p1, uv0, uv1, a_tint);
            return true;
        }

    private:
        [[nodiscard]] void* EnsureReady()
        {
            if (!_requested) {
                _requested = true;
                FUCK::ImageRequest req{};
                req.path = _path;
                req.scale = 1.0f;
                req.background = true;
                req.urgent = true;
                _handle = FUCK::RequestImage(req);
            }
            if (!_handle) {
                return nullptr;
            }
            return FUCK::GetImageState(_handle) == FUCK::ImageState::kReady ? _handle : nullptr;
        }

        const char* _path{ nullptr };
        std::uint32_t _cols{ 1 };
        std::uint32_t _rows{ 1 };
        void* _handle{ nullptr };
        bool _requested{ false };
    };
}
