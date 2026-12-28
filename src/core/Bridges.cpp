#include "PCH.h"
#include "Bridges.h"

#include <atomic>

#ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#    define NOMINMAX
#endif
#include <Windows.h>

#include "Poise.h"
#include "Settings.h"
#include "TrueDirectionalMovement-API.h"
#include "TrueHUD-API.h"
#include "logger.h"

namespace
{
    std::atomic<TRUEHUD_API::IVTrueHUD1*> g_trueHud{ nullptr };
    std::atomic<Bridges::TrueHudBarState> g_barState{ Bridges::TrueHudBarState::kAbsent };
    std::atomic<TDM_API::IVTDM1*> g_tdm{ nullptr };

    float GetCurrentSpecialResource(RE::Actor* a_actor)
    {
        return Poise::Hud::GetCurrentSpecialResource(a_actor);
    }

    float GetMaxSpecialResource(RE::Actor* a_actor)
    {
        return Poise::Hud::GetMaxSpecialResource(a_actor);
    }

    void ApplyTrueHudBarPolicy(TRUEHUD_API::IVTrueHUD1* a_api, bool a_logInitial)
    {
        if (!a_api) {
            g_barState.store(Bridges::TrueHudBarState::kAbsent, std::memory_order_release);
            return;
        }

        const auto tuning = Settings::Snapshot();
        const auto handle = SKSE::GetPluginHandle();
        const bool wantPoise = tuning.enabled && tuning.staminaEnabled && tuning.poiseEnabled && tuning.trueHudPoiseBar != 0;
        const bool currentlyOwned = (g_barState.load(std::memory_order_acquire) == Bridges::TrueHudBarState::kOwned);

        if (!wantPoise) {
            if (currentlyOwned) {
                a_api->ReleaseSpecialResourceBarControl(handle);
            }
            g_barState.store(Bridges::TrueHudBarState::kDisabled, std::memory_order_release);
            if (a_logInitial) {
                logger::info("Bridges: TrueHUD connected (Special Bar disabled by INI; break flashes={}).",
                    tuning.trueHudFlashOnBreak ? 1 : 0);
            }
            return;
        }

        if (tuning.trueHudPoiseBar == 1 && ::GetModuleHandleW(L"ChocolatePoiseReforged.dll") != nullptr) {
            if (currentlyOwned) {
                a_api->ReleaseSpecialResourceBarControl(handle);
            }
            g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
            if (a_logInitial) {
                logger::info("TrueHUD: special bar owned by external poise plugin; yielding special bar and keeping Stamina break flashes active.");
            }
            return;
        }

        if (currentlyOwned) {
            return;
        }

        const auto claim = a_api->RequestSpecialResourceBarsControl(handle);
        if (claim == TRUEHUD_API::APIResult::OK || claim == TRUEHUD_API::APIResult::AlreadyGiven) {
            const auto reg = a_api->RegisterSpecialResourceFunctions(
                handle,
                &GetCurrentSpecialResource,
                &GetMaxSpecialResource,
                true,
                true);
            if (reg == TRUEHUD_API::APIResult::OK) {
                g_barState.store(Bridges::TrueHudBarState::kOwned, std::memory_order_release);
                if (a_logInitial) {
                    logger::info("Bridges: TrueHUD Special Resource Bar claimed for Calibre Poise meters.");
                }
            } else {
                a_api->ReleaseSpecialResourceBarControl(handle);
                g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
                logger::warn("Bridges: TrueHUD RegisterSpecialResourceFunctions returned {}; releasing Special Bar.",
                    static_cast<int>(reg));
            }
        } else {
            g_barState.store(Bridges::TrueHudBarState::kYielded, std::memory_order_release);
            if (a_logInitial) {
                logger::info("TrueHUD: special bar owned by external poise plugin; yielding special bar and keeping Stamina break flashes active.");
            }
        }
    }

    void RegisterTrueHud()
    {
        // Request V1 for Poise-only Special Resource Bar ownership and Stamina break flashes (ersh1/TrueHUD/src/TrueHUDAPI.h:157-353).
        auto* api = static_cast<TRUEHUD_API::IVTrueHUD1*>(
            TRUEHUD_API::RequestPluginAPI(TRUEHUD_API::InterfaceVersion::V1));
        if (!api) {
            g_trueHud.store(nullptr, std::memory_order_release);
            g_barState.store(Bridges::TrueHudBarState::kAbsent, std::memory_order_release);
            logger::info("Bridges: TrueHUD.dll not detected.");
            return;
        }

        g_trueHud.store(api, std::memory_order_release);
        ApplyTrueHudBarPolicy(api, true);
    }

    void RegisterTdm()
    {
        // Request V1 (lowest version carrying GetTargetLockState) so older TDM builds still connect cleanly (ersh1/TrueDirectionalMovement/src/TrueDirectionalMovementAPI.h:16-23,88).
        auto* api = static_cast<TDM_API::IVTDM1*>(
            TDM_API::RequestPluginAPI(TDM_API::InterfaceVersion::V1));
        g_tdm.store(api, std::memory_order_release);
        if (api) {
            logger::info("Bridges: connected TrueDirectionalMovement API V1 for target-lock aim sway pause.");
        } else {
            logger::info("Bridges: TrueDirectionalMovement.dll not detected.");
        }
    }
}

namespace Bridges
{
    void Register()
    {
        RegisterTrueHud();
        RegisterTdm();
    }

    void SyncTrueHudBarOnMainThread()
    {
        if (auto* api = g_trueHud.load(std::memory_order_acquire)) {
            ApplyTrueHudBarPolicy(api, false);
        }
    }

    void FlashStaminaOnBreak(RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.trueHudFlashOnBreak) {
            return;
        }
        if (auto* api = g_trueHud.load(std::memory_order_acquire)) {
            api->FlashActorValue(a_actor->GetHandle(), RE::ActorValue::kStamina, true);
        }
    }

    void FlashPoiseSpecialBar(RE::Actor* a_actor, bool a_bLong) noexcept
    {
        if (!a_actor || g_barState.load(std::memory_order_acquire) != TrueHudBarState::kOwned) {
            return;
        }
        if (auto* api = g_trueHud.load(std::memory_order_acquire)) {
            api->FlashActorSpecialBar(SKSE::GetPluginHandle(), a_actor->GetHandle(), a_bLong);
        }
    }

    bool CalibreApiConnected() noexcept { return true; }
    bool TrueHudAvailable() noexcept { return g_trueHud.load(std::memory_order_acquire) != nullptr; }
    TrueHudBarState GetTrueHudBarState() noexcept { return g_barState.load(std::memory_order_acquire); }

    const char* TrueHudBarStateLabel() noexcept
    {
        switch (g_barState.load(std::memory_order_acquire)) {
        case TrueHudBarState::kOwned:
            return "Owned";
        case TrueHudBarState::kYielded:
            return "Yielded";
        case TrueHudBarState::kDisabled:
            return "Disabled";
        default:
            return "Absent";
        }
    }

    bool TdmAvailable() noexcept { return g_tdm.load(std::memory_order_acquire) != nullptr; }

    bool IsTdmTargetLocked() noexcept
    {
        // GetTargetLockState reads TDM's game-thread lock state without atomics, so callers invoke this on the main game thread (ersh1/TrueDirectionalMovement/src/ModAPI.cpp:25-32).
        if (auto* api = g_tdm.load(std::memory_order_acquire)) {
            return api->GetTargetLockState();
        }
        return false;
    }
}
