#pragma once

namespace Blocking
{
    using HitMeFn = void (*)(RE::Actor*, RE::HitData*);

    // Installs H11, H12, V01, and V02; U01 and U02 invoke the helpers below directly from Hooks.cpp.
    void InstallHooks();

    // Runs inside U02 before and after HitData::ApplyDamageReduction.
    void PreApplyDamageReduction(RE::HitData* a_hitData, bool a_disableBlocking);
    void PostApplyDamageReduction(RE::HitData* a_hitData);

    // Runs inside U01 around HitMe after Crit::Apply settles post-crit totalDamage.
    void ExecuteHitMe(RE::Actor* a_target, RE::HitData* a_hitData, HitMeFn a_origHitMe);
}
