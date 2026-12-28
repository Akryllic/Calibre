#include "PCH.h"
#include "Hooks.h"

#include "Actions.h"
#include "AetherialReservoir.h"
#include "Blocking.h"
#include "BottomBarUI.h"
#include "CombatCommitments.h"
#include "Crit.h"
#include "ElementalSoftCap.h"
#include "Locational.h"
#include "Mitigation.h"
#include "PauseDifficultyUI.h"
#include "Poise.h"
#include "Regen.h"
#include "SpellAbsorption.h"
#include "SpellStamina.h"
#include "Tempering.h"
#include "TicketArbiter.h"
#include "Toxicity.h"
#include "Util.h"
#include "WardParry.h"
#include "GagOrder.h"
#include "RangedVolley.h"
#include "logger.h"

namespace
{
    // U01: unified HitMe call site inside Actor::HitActor RELOCATION_ID(37673, 38627) (ersh1/Precision/src/Hooks.h:51, CommonLibSSE-NG/include/RE/H/HitData.h:83).
    // Executes Crit::Apply first so post-crit totalDamage redirects into block Stamina before HitMe runs, then completes deferred weapon crit effects.
    struct UnifiedCombatHitHook
    {
        static void thunk(RE::Actor* a_target, RE::HitData* a_hitData)
        {
            const auto aggressorPtr = a_hitData ? a_hitData->aggressor.get() : RE::NiPointer<RE::Actor>{};
            Locational::ScopedHitScope impactScope(a_target, aggressorPtr.get());
            const auto deferred = Crit::Apply(a_target, a_hitData);
            Blocking::ExecuteHitMe(a_target, a_hitData, func.get());
            TicketArbiter::OnCombatHit(a_target, a_hitData);
            if (deferred.active) {
                Crit::CompleteDeferredWeaponCrit(a_target, a_hitData, deferred);
            }
            AetherialReservoir::OnWeaponHitDischarge(a_target, a_hitData);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // U02: unified HitData::ApplyDamageReduction call site inside HitData::Populate RELOCATION_ID(42832, 44001) (CommonLibSSE-NG/include/RE/H/HitData.h:48,66).
    // Scopes the active hit context for H07/H08 while applying Short-Breath PA/Bash, Exhausted, Fresh, and Wind-Up pre-reduction scalars.
    struct UnifiedApplyDamageReductionHook
    {
        static void thunk(RE::HitData* a_hitData, bool a_disableBlocking)
        {
            Mitigation::ScopedHitContext hitScope(a_hitData);
            Blocking::PreApplyDamageReduction(a_hitData, a_disableBlocking);
            func(a_hitData, a_disableBlocking);
            Blocking::PostApplyDamageReduction(a_hitData);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Hooks
{
    void Install()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto u01 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(37673, 38627) }.address() +
                         REL::Relocate(0x3C0, 0x4A8);
        const bool u01Valid = Util::IsCallSite(u01);
        if (u01Valid) {
            // patchsite 38627+0x4A8/5, 1.7.104:38627+0x4A8/5, 1.5.97:37673+0x3C0/5
            UnifiedCombatHitHook::func = trampoline.write_call<5>(u01, UnifiedCombatHitHook::thunk);
            logger::info("Hooks: installed U01 UnifiedCombatHitHook at SkyrimSE.exe+{:X}.", u01 - base);
        } else {
            logger::error("Hooks: U01 UnifiedCombatHitHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", u01 - base);
        }

        const auto u02 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42832, 44001) }.address() +
                         REL::Relocate(0x37C, 0x358);
        if (Util::IsCallSite(u02)) {
            // patchsite 44001+0x358/5, 1.7.104:44001+0x358/5, 1.5.97:42832+0x37C/5
            UnifiedApplyDamageReductionHook::func = trampoline.write_call<5>(u02, UnifiedApplyDamageReductionHook::thunk);
            logger::info("Hooks: installed U02 UnifiedApplyDamageReductionHook at SkyrimSE.exe+{:X}.", u02 - base);
        } else {
            logger::error("Hooks: U02 UnifiedApplyDamageReductionHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", u02 - base);
        }

        Crit::InstallHooks(u01Valid);
        Actions::InstallHooks();
        Regen::InstallHooks();
        SpellStamina::InstallHooks();
        Blocking::InstallHooks();
        Poise::InstallHooks();
        Mitigation::InstallHooks();
        Tempering::InstallHooks();
        BottomBarUI::InstallHooks();
        PauseDifficultyUI::InstallHooks();
        CombatCommitments::InstallHooks();
        SpellAbsorption::InstallHooks();
        AetherialReservoir::InstallHooks();
        WardParry::InstallHooks();
        ElementalSoftCap::InstallHooks();
        Toxicity::InstallHooks();
        TicketArbiter::InstallHooks();
        RangedVolley::InstallHooks();
        GagOrder::InstallHooks();
    }
}
