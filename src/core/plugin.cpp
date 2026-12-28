#include "PCH.h"

#include <atomic>
#include <string_view>

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <Windows.h>

#include "Actions.h"
#include "ActorScope.h"
#include "AetherialReservoir.h"
#include "AimSway.h"
#include "AlchemyPerkGraph.h"
#include "Bridges.h"
#include "CombatCommitments.h"
#include "CombatStyles.h"
#include "CompanionDamage.h"
#include "Composure.h"
#include "CoreForms.h"
#include "Crit.h"
#include "Difficulty.h"
#include "FlickMenu.h"
#include "GagOrder.h"
#include "GearRepricer.h"
#include "Hooks.h"
#include "Locational.h"
#include "Mitigation.h"
#include "Papyrus.h"
#include "PauseDifficultyUI.h"
#include "Poise.h"
#include "RangedVolley.h"
#include "Regen.h"
#include "Serialization.h"
#include "Settings.h"
#include "SpellAbsorption.h"
#include "SpellStamina.h"
#include "TicketArbiter.h"
#include "Toxicity.h"
#include "ToxicityHud.h"
#include "WardParry.h"
#include "logger.h"

namespace
{
    std::atomic_bool g_classifiedLatch{ false };

    void RunClassificationOnce(const char* a_trigger)
    {
        if (g_classifiedLatch.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        logger::info("Startup: running Two-Axis gear classification and repricing (trigger={}).", a_trigger);
        GearRepricer::ClassifyAndPriceFromBaselines();
        Settings::ApplyAllOnMainThread();
    }

    // One-shot listener waiting for Keyword Item Distributor to finish tagging forms inside kDataLoaded (powerof3/Keyword-Item-Distributor/src/main.cpp:54-75).
    class KidDoneSink final : public RE::BSTEventSink<SKSE::ModCallbackEvent>
    {
    public:
        static KidDoneSink* GetSingleton() noexcept
        {
            static KidDoneSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const SKSE::ModCallbackEvent* a_event,
            RE::BSTEventSource<SKSE::ModCallbackEvent>* a_eventSource) override
        {
            if (a_event && a_event->eventName == "KID_KeywordDistributionDone"sv) {
                RunClassificationOnce("KID_KeywordDistributionDone");
                if (a_eventSource) {
                    a_eventSource->RemoveEventSink(this);
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    void ResetAllTransientState() noexcept
    {
        Actions::ResetTransientState();
        Regen::ResetTransientState();
        SpellStamina::ResetTransientState();
        AimSway::ResetTransientState();
        Composure::ResetTransientState();
        Poise::ResetTransientState();
        Locational::Reset();
        SpellAbsorption::ResetTransientState();
        AetherialReservoir::ResetTransientState();
        WardParry::ResetTransientState();
        Toxicity::ResetTransientState();
        CoreForms::TeardownToxicityOverdoseSpellOnMainThread();
        ToxicityHud::Clear();
        TicketArbiter::ResetTransientState();
        RangedVolley::ResetTransientState();
        GagOrder::ResetTransientState();
        CombatStyles::ResetTransientState();
    }

    void OnMessage(SKSE::MessagingInterface::Message* a_message)
    {
        if (!a_message) {
            return;
        }

        switch (a_message->type) {
        case SKSE::MessagingInterface::kPostPostLoad:
            Hooks::Install();
            break;

        case SKSE::MessagingInterface::kDataLoaded:
            Settings::OnDataLoaded();
            CoreForms::Resolve();
            ActorScope::LoadForms();
            Actions::CacheGameSettings();
            SpellStamina::CacheGameSettings();
            Crit::Register();
            Locational::Register();
            Poise::RegisterSinks();
            CombatCommitments::LoadForms();
            AlchemyPerkGraph::BuildFromAlchemyTree();
            AlchemyPerkGraph::RegisterSink();
            Toxicity::LoadForms();
            Toxicity::RegisterSinks();
            TicketArbiter::LoadForms();
            GagOrder::RegisterSinks();
            Bridges::Register();

            // Capture raw form stats and GMST baselines before later-alphabet kDataLoaded plugins mutate forms (ianpatt/skse64/skse64/PluginManager.cpp:368,862-890).
            Mitigation::CaptureBaselineGmsts();
            Difficulty::CaptureBaselineGmsts();
            CombatStyles::CaptureBaselines();
            GearRepricer::CaptureRawBaselines();
            CompanionDamage::QueuePostDataLoadedInstall();
            PauseDifficultyUI::RegisterSink();

            if (::GetModuleHandleW(L"po3_KeywordItemDistributor.dll") != nullptr) {
                if (auto* source = SKSE::GetModCallbackEventSource()) {
                    source->AddEventSink(KidDoneSink::GetSingleton());
                    logger::info("Startup: po3_KeywordItemDistributor.dll detected; waiting for KID_KeywordDistributionDone.");
                } else {
                    RunClassificationOnce("kDataLoaded-no-modcallback-source");
                }
            } else {
                RunClassificationOnce("kDataLoaded-standalone");
            }

            FlickMenu::Register();
            logger::info("Calibre v2.0.0.0 startup complete (active={}).", Settings::IsActive() ? 1 : 0);
            break;

        case SKSE::MessagingInterface::kPreLoadGame:
            CompanionDamage::EnsureInstalled();
            Settings::SetInGameSession(false);
            Settings::BumpLoadGeneration();
            ResetAllTransientState();
            RunClassificationOnce("kPreLoadGame-fallback");
            Poise::RefreshPlayerPreviewOnMainThread();
            Mitigation::RefreshPlayerPreviewOnMainThread();
            Crit::RefreshPlayerPreviewOnMainThread();
            SpellAbsorption::RefreshPlayerPreviewOnMainThread();
            Toxicity::RefreshPlayerPreviewOnMainThread();
            CombatStyles::RefreshPlayerPreviewOnMainThread();
            break;

        case SKSE::MessagingInterface::kNewGame:
            CompanionDamage::EnsureInstalled();
            Settings::BumpLoadGeneration();
            Settings::SetInGameSession(true);
            ResetAllTransientState();
            AlchemyPerkGraph::RefreshPlayerState();
            RunClassificationOnce("kNewGame-fallback");
            Settings::ApplyAllOnMainThread();
            FlickMenu::MarkSettingsDirty();
            break;

        case SKSE::MessagingInterface::kPostLoadGame:
            if (a_message->data != nullptr) {
                Poise::ArmLoadSpikeClamp(2000u);
                TicketArbiter::ResetTransientState();
                RangedVolley::ResetTransientState();
                GagOrder::ResetTransientState();
                CombatStyles::ResetTransientState();
                Settings::SetInGameSession(true);
                AlchemyPerkGraph::RefreshPlayerState();
                Toxicity::ReconcileActiveDecoctionsOnLoad();
                Settings::ApplyAllOnMainThread();
                FlickMenu::MarkSettingsDirty();
            }
            break;

        default:
            break;
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    SetupLog();
    logger::info("Calibre v2.0.0.0 loaded (CommonLibSSE-NG 22.1.0).");

    // Reserve 768 bytes across unified 7-pillar call-site hooks while keeping SetupLog's logger sink (CommonLibSSE-NG/include/SKSE/API.h:28, CommonLibSSE-NG/src/SKSE/API.cpp:96,120).
    SKSE::Init(a_skse, { .log = false, .trampoline = true, .trampolineSize = 768 });

    // Load Calibre.ini before any other plugin's kPostLoad or kDataLoaded listener can call C-ABI setters.
    Settings::Load();
    Serialization::Register();
    Papyrus::Register();

    const auto* messaging = SKSE::GetMessagingInterface();
    if (!messaging || !messaging->RegisterListener(OnMessage)) {
        logger::critical("Failed to register SKSE messaging listener.");
        return false;
    }

    return true;
}
