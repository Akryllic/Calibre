#include "PCH.h"
#include "BottomBarUI.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

#include "Difficulty.h"
#include "Mitigation.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr const char* kWrappedPerItemGuard = "__calibreWrappedPerItem";
    constexpr const char* kWrappedBarterGuard = "__calibreWrappedBarterPerItem";
    constexpr const char* kOrigUpdatePerItem = "__calibreOrigUpdatePerItemInfo";
    constexpr const char* kOrigUpdateBarterPerItem = "__calibreOrigUpdateBarterPerItemInfo";

    [[nodiscard]] bool IsObjOrDisplay(const RE::GFxValue& a_val) noexcept
    {
        return a_val.IsObject() || a_val.IsDisplayObject();
    }

    [[nodiscard]] std::string_view TrimRightWs(std::string_view a_text) noexcept
    {
        while (!a_text.empty() && (a_text.back() == ' ' || a_text.back() == '\t' ||
                                   a_text.back() == '\r' || a_text.back() == '\n')) {
            a_text.remove_suffix(1u);
        }
        return a_text;
    }

    // Strips Scaleform GFx trailing closing tags such as </FONT></P></TEXTFORMAT> before checking or inserting our suffix.
    [[nodiscard]] std::size_t FindInnerHtmlEnd(std::string_view a_text) noexcept
    {
        std::string_view view = TrimRightWs(a_text);
        while (view.ends_with('>')) {
            const auto open = view.rfind('<');
            if (open == std::string_view::npos || open + 2u >= view.size() || view[open + 1u] != '/') {
                break;
            }
            view = TrimRightWs(view.substr(0u, open));
        }
        return view.size();
    }

    [[nodiscard]] bool HasMitigationSuffix(std::string_view a_text) noexcept
    {
        const std::size_t endPos = FindInnerHtmlEnd(a_text);
        return a_text.substr(0u, endPos).ends_with("%)");
    }

    [[nodiscard]] int ComputeDisplayedMitigationPct(
        const Mitigation::ActorMitigationEval& a_baseEval,
        double a_armorDelta,
        bool a_hasArmorDelta,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        float mit = a_baseEval.effectiveMitigation;
        if (a_hasArmorDelta && std::isfinite(a_armorDelta) && std::fabs(a_armorDelta) >= 0.5) {
            const float previewAR = a_baseEval.rawArmourRating + static_cast<float>(a_armorDelta);
            if (a_tuning.gearMitigationEnabled && a_tuning.hyperbolicMitigation) {
                mit = Mitigation::ComputeHyperbolicMitigation(
                    previewAR,
                    a_baseEval.slotCeiling,
                    a_tuning.armourHalfMitigationK,
                    a_tuning.negativeArmourFloor);
            } else {
                mit = std::clamp(
                    previewAR * a_baseEval.linearScalingPerAr + a_baseEval.linearBaseFactorSum,
                    a_tuning.negativeArmourFloor,
                    a_baseEval.slotCeiling);
            }
        }
        return static_cast<int>(std::lround(std::clamp(mit, a_tuning.negativeArmourFloor, 0.95f) * 100.0f));
    }

    void ReflowSkyUIArmorLabel(RE::GFxValue& a_bottomBar, RE::GFxValue& a_infoCard, RE::GFxValue& a_armorValue)
    {
        if (!IsObjOrDisplay(a_infoCard) || !IsObjOrDisplay(a_armorValue)) {
            return;
        }

        RE::GFxValue armorLabel;
        if (!a_infoCard.GetMember("ArmorRatingLabel", &armorLabel) || !IsObjOrDisplay(armorLabel)) {
            return;
        }

        RE::GFxValue valX, labelW, getLineMetricsFn;
        if (!a_armorValue.GetMember("_x", &valX) || !valX.IsNumber() ||
            !armorLabel.GetMember("_width", &labelW) || !labelW.IsNumber() ||
            !a_armorValue.GetMember("getLineMetrics", &getLineMetricsFn) || !getLineMetricsFn.IsObject()) {
            return;
        }

        RE::GFxValue lineIdx(0.0);
        RE::GFxValue metrics;
        if (!a_armorValue.Invoke("getLineMetrics", &metrics, &lineIdx, 1) || !metrics.IsObject()) {
            return;
        }

        RE::GFxValue metricX;
        if (!metrics.GetMember("x", &metricX) || !metricX.IsNumber()) {
            return;
        }

        // Matches SkyUI / Vel'dun UI BottomBar left-flow layout so ArmorRatingLabel shifts cleanly left of widened text.
        const double nextLabelX = valX.GetNumber() + metricX.GetNumber() - labelW.GetNumber();
        if (std::isfinite(nextLabelX)) {
            armorLabel.SetMember("_x", RE::GFxValue(nextLabelX));
        }

        if (IsObjOrDisplay(a_bottomBar)) {
            RE::GFxValue frostfallFn;
            if (a_bottomBar.GetMember("updateFrostfallElementPositions", &frostfallFn) && frostfallFn.IsObject()) {
                a_bottomBar.Invoke("updateFrostfallElementPositions", nullptr, nullptr, 0);
            }
        }
    }

    void FormatArmorRatingField(
        RE::GFxValue& a_bottomBar,
        RE::GFxValue& a_infoCard,
        const RE::GFxValue* a_itemUpdateObj)
    {
        if (!Settings::IsActive() || !IsObjOrDisplay(a_infoCard)) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.gearMitigationEnabled || !tuning.showBottomBarMitigationPct) {
            return;
        }

        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) {
            return;
        }

        RE::GFxValue armorValField;
        if (!a_infoCard.GetMember("ArmorRatingValue", &armorValField) || !IsObjOrDisplay(armorValField)) {
            return;
        }

        std::string plainText;
        RE::GFxValue plainMember;
        if (armorValField.GetMember("text", &plainMember) && plainMember.IsString() && plainMember.GetString()) {
            plainText = plainMember.GetString();
        }

        std::string currentHtml;
        RE::GFxValue htmlMember;
        if (armorValField.GetMember("htmlText", &htmlMember) && htmlMember.IsString() && htmlMember.GetString()) {
            currentHtml = htmlMember.GetString();
        } else {
            currentHtml = plainText;
        }
        if ((currentHtml.empty() && plainText.empty()) ||
            HasMitigationSuffix(plainText) ||
            HasMitigationSuffix(currentHtml)) {
            return;
        }

        bool hasDelta = false;
        double armorDelta = 0.0;
        if (a_itemUpdateObj && a_itemUpdateObj->IsObject()) {
            RE::GFxValue deltaVal;
            if (a_itemUpdateObj->GetMember("armorChange", &deltaVal) && deltaVal.IsNumber()) {
                armorDelta = std::round(deltaVal.GetNumber());
                hasDelta = true;
            }
        }

        const auto baseEval = Mitigation::EvaluateActorMitigation(player, tuning);
        const int pct = ComputeDisplayedMitigationPct(baseEval, armorDelta, hasDelta, tuning);

        std::string formatted;
        RE::GFxValue playerInfoObj, baseArmorVal;
        if (IsObjOrDisplay(a_bottomBar) &&
            a_bottomBar.GetMember("_playerInfoObj", &playerInfoObj) && playerInfoObj.IsObject() &&
            playerInfoObj.GetMember("armor", &baseArmorVal) && baseArmorVal.IsNumber() &&
            std::isfinite(baseArmorVal.GetNumber())) {
            const auto baseArInt = static_cast<long long>(std::floor(baseArmorVal.GetNumber()));
            const auto deltaInt = static_cast<long long>(armorDelta);
            if (hasDelta && deltaInt > 0) {
                formatted = std::format("{} <font color='#189515'>(+{})</font> ({}%)", baseArInt, deltaInt, pct);
            } else if (hasDelta && deltaInt < 0) {
                formatted = std::format("{} <font color='#FF0000'>({})</font> ({}%)", baseArInt, deltaInt, pct);
            } else {
                formatted = std::format("{} ({}%)", baseArInt, pct);
            }
        } else {
            const std::size_t insertPos = FindInnerHtmlEnd(currentHtml);
            formatted = std::format(
                "{} ({}%){}",
                std::string_view(currentHtml).substr(0u, insertPos),
                pct,
                std::string_view(currentHtml).substr(insertPos));
        }

        armorValField.SetMember("textAutoSize", RE::GFxValue("shrink"));
        armorValField.SetMember("html", RE::GFxValue(true));
        RE::GFxValue setTextFn;
        if (armorValField.GetMember("SetText", &setTextFn) && setTextFn.IsObject()) {
            const std::array<RE::GFxValue, 2> args = { RE::GFxValue(formatted.c_str()), RE::GFxValue(true) };
            armorValField.Invoke("SetText", nullptr, args.data(), args.size());
        } else if (armorValField.IsDisplayObject()) {
            armorValField.SetTextHTML(formatted.c_str());
        }

        ReflowSkyUIArmorLabel(a_bottomBar, a_infoCard, armorValField);
    }

    // Invokes the saved AS2 method on thisPtr via Function.call(this, args...) (Fuzzlesz/FUCK-QTY/src/QTY-MENUS.cpp:122-128).
    void InvokeOriginalAs2Method(RE::GFxFunctionHandler::Params& a_params, const char* a_savedMember)
    {
        if (!a_params.thisPtr || !IsObjOrDisplay(*a_params.thisPtr)) {
            return;
        }
        RE::GFxValue original;
        if (!a_params.thisPtr->GetMember(a_savedMember, &original) || !original.IsObject()) {
            return;
        }
        if (a_params.argsWithThisRef) {
            original.Invoke("call", a_params.retVal, a_params.argsWithThisRef, a_params.argCount + 1u);
        } else {
            a_params.thisPtr->Invoke(a_savedMember, a_params.retVal, a_params.args, a_params.args ? a_params.argCount : 0u);
        }
    }

    // Static immortal handler: GRefCountImplCore starts _refCount at 1, so CreateFunction AddRef/Release pairs stay >= 1 (Fuzzlesz/FUCK/src/System/Journal.cpp:119,212).
    class BottomBarPerItemHandler final : public RE::GFxFunctionHandler
    {
    public:
        explicit constexpr BottomBarPerItemHandler(const char* a_origMemberName) noexcept :
            _origMember(a_origMemberName)
        {}

        void Call(Params& a_params) override
        {
            if (!a_params.thisPtr || !IsObjOrDisplay(*a_params.thisPtr)) {
                return;
            }
            InvokeOriginalAs2Method(a_params, _origMember);

            RE::GFxValue infoCard;
            if (!a_params.thisPtr->GetMember("playerInfoCard", &infoCard) || !IsObjOrDisplay(infoCard)) {
                return;
            }
            const RE::GFxValue* itemArg = (a_params.argCount > 0u && a_params.args) ? &a_params.args[0] : nullptr;
            FormatArmorRatingField(*a_params.thisPtr, infoCard, itemArg);
        }

    private:
        const char* _origMember;
    };

    BottomBarPerItemHandler g_updatePerItemHandler{ kOrigUpdatePerItem };
    BottomBarPerItemHandler g_updateBarterPerItemHandler{ kOrigUpdateBarterPerItem };

    void InstallIdempotentAs2Wrapper(
        RE::GFxMovieView* a_movieView,
        RE::GFxValue& a_bottomBar,
        const char* a_methodName,
        const char* a_savedMember,
        const char* a_guardMember,
        RE::GFxFunctionHandler* a_handler)
    {
        if (!a_movieView || !IsObjOrDisplay(a_bottomBar) || a_bottomBar.HasMember(a_guardMember)) {
            return;
        }
        RE::GFxValue originalFn;
        if (!a_bottomBar.GetMember(a_methodName, &originalFn) || !originalFn.IsObject()) {
            return;
        }

        RE::GFxValue wrappedFn;
        a_movieView->CreateFunction(&wrappedFn, a_handler);
        if (!wrappedFn.IsObject()) {
            return;
        }

        a_bottomBar.SetMember(a_savedMember, originalFn);
        a_bottomBar.SetMember(a_methodName, wrappedFn);
        a_bottomBar.SetMember(a_guardMember, RE::GFxValue(true));
    }

    void PostUpdatePlayerInfo(RE::GFxMovieView* a_movieView)
    {
        if (!a_movieView || !Settings::IsActive()) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.gearMitigationEnabled || !tuning.showBottomBarMitigationPct) {
            return;
        }

        RE::GFxValue activeItemInfo;
        const RE::GFxValue* activeItemPtr =
            (a_movieView->GetVariable(&activeItemInfo, "_root.Menu_mc.itemCard.itemInfo") &&
             activeItemInfo.IsObject())
                ? &activeItemInfo
                : nullptr;

        constexpr std::array<const char*, 3> kBottomBarPaths = {
            "_root.Menu_mc.bottomBar",
            "_root.Menu_mc.bottomBar_mc",
            "_root.Menu_mc.BottomBar_mc",
        };

        for (const char* path : kBottomBarPaths) {
            RE::GFxValue bottomBar;
            if (!a_movieView->GetVariable(&bottomBar, path) || !IsObjOrDisplay(bottomBar)) {
                continue;
            }

            InstallIdempotentAs2Wrapper(
                a_movieView,
                bottomBar,
                "updatePerItemInfo",
                kOrigUpdatePerItem,
                kWrappedPerItemGuard,
                &g_updatePerItemHandler);
            InstallIdempotentAs2Wrapper(
                a_movieView,
                bottomBar,
                "updateBarterPerItemInfo",
                kOrigUpdateBarterPerItem,
                kWrappedBarterGuard,
                &g_updateBarterPerItemHandler);

            RE::GFxValue infoCard;
            if (bottomBar.GetMember("playerInfoCard", &infoCard) && IsObjOrDisplay(infoCard)) {
                FormatArmorRatingField(bottomBar, infoCard, activeItemPtr);
                return;
            }
            if (bottomBar.GetMember("PlayerInfoCard_mc", &infoCard) && IsObjOrDisplay(infoCard)) {
                FormatArmorRatingField(bottomBar, infoCard, activeItemPtr);
                return;
            }
        }

        // Vanilla non-SkyUI fallback paths when BottomBar is embedded directly as PlayerInfoCard_mc.
        constexpr std::array<const char*, 2> kVanillaCardPaths = {
            "_root.Menu_mc.BottomBarInfo.PlayerInfoCard_mc",
            "_root.Menu_mc.PlayerInfoCard_mc",
        };
        RE::GFxValue emptyBar;
        for (const char* cardPath : kVanillaCardPaths) {
            RE::GFxValue vanillaCard;
            if (a_movieView->GetVariable(&vanillaCard, cardPath) && IsObjOrDisplay(vanillaCard)) {
                FormatArmorRatingField(emptyBar, vanillaCard, activeItemPtr);
                return;
            }
        }
    }

    struct UIDisplayedDamageDiffHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_entryPoint,
            RE::Actor* a_actor,
            RE::TESObjectWEAP* a_weapon,
            RE::TESForm* a_target,
            float* a_outDamage)
        {
            func(a_entryPoint, a_actor, a_weapon, a_target, a_outDamage);
            if (!a_outDamage || !a_actor || !a_actor->IsPlayerRef() || !Settings::IsActive()) {
                return;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.syncDisplayedDamageToDifficulty || !tuning.difficultyEnabled) {
                return;
            }

            const float dealtMult = Difficulty::EffectiveDamageDealtMult(tuning);
            const bool isRangedCard = (a_weapon == nullptr || a_weapon->IsBow() || a_weapon->IsCrossbow());
            const float totalMult = isRangedCard
                                        ? (dealtMult * Difficulty::EffectiveRangedLethalityMult(tuning))
                                        : dealtMult;
            if (std::isfinite(*a_outDamage) && std::isfinite(totalMult)) {
                *a_outDamage *= totalMult;
            }
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    template <std::uint32_t Tag>
    struct BottomBarFxInvokeHook
    {
        static void thunk(
            RE::GFxMovieView* a_movieView,
            const char* a_methodName,
            RE::FxResponseArgsBase& a_args)
        {
            func(a_movieView, a_methodName, a_args);
            if (a_movieView && a_methodName && std::strcmp(a_methodName, "UpdatePlayerInfo") == 0) {
                PostUpdatePlayerInfo(a_movieView);
            }
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace BottomBarUI
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h14 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(39215, 40291) }.address() +
                         Util::ResolveOffset(0x74, 0x7C, 0x7C);
        const auto h15 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(50986, 51865) }.address() +
                         Util::ResolveOffset(0x8B, 0x8F, 0x8F);
        const auto h16 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(50214, 51143) }.address() +
                         Util::ResolveOffset(0x8B, 0x8F, 0x8F);
        const auto h17 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(50013, 50957) }.address() + 0x2F7;

        if (!Util::IsCallSite(h14) || !Util::IsCallSite(h15) ||
            !Util::IsCallSite(h16) || !Util::IsCallSite(h17)) {
            logger::error("Hooks: UI group (H14-H17) failed 0xE8 call-site validation; aborting group install.");
            return;
        }

        // patchsite 40291+0x7C/5, 1.7.104:40291+0x7C/5, 1.5.97:39215+0x74/5
        UIDisplayedDamageDiffHook::func = trampoline.write_call<5>(h14, UIDisplayedDamageDiffHook::thunk);
        // patchsite 51865+0x8F/5, 1.7.104:51865+0x8F/5, 1.5.97:50986+0x8B/5
        BottomBarFxInvokeHook<15>::func = trampoline.write_call<5>(h15, BottomBarFxInvokeHook<15>::thunk);
        // patchsite 51143+0x8F/5, 1.7.104:51143+0x8F/5, 1.5.97:50214+0x8B/5
        BottomBarFxInvokeHook<16>::func = trampoline.write_call<5>(h16, BottomBarFxInvokeHook<16>::thunk);
        // patchsite 50957+0x2F7/5, 1.7.104:50957+0x2F7/5, 1.5.97:50013+0x2F7/5
        BottomBarFxInvokeHook<17>::func = trampoline.write_call<5>(h17, BottomBarFxInvokeHook<17>::thunk);

        logger::info(
            "Hooks: installed H14-H17 UI group (H14=+{:X}, H15=+{:X}, H16=+{:X}, H17=+{:X}).",
            h14 - base,
            h15 - base,
            h16 - base,
            h17 - base);
    }
}
