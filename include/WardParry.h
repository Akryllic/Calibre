#pragma once

#include "Settings.h"

namespace WardParry
{
    // Installs V11 (AccumulatingValueModifierEffect::Start slot 0x14) plus B1, B2, and AE-only B3 CheckWardHit hooks.
    void InstallHooks();

    void ResetTransientState() noexcept;

    [[nodiscard]] bool IsParryWindowActive(const RE::Actor* a_actor, const Settings::RuntimeTuning& a_tuning) noexcept;
}
