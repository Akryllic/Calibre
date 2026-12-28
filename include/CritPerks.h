#pragma once

namespace CritPerks
{
    [[nodiscard]] bool HasGuaranteedCritEntry(
        RE::Actor* a_aggressor,
        RE::TESObjectWEAP* a_weapon,
        RE::Actor* a_target);

    [[nodiscard]] float EvalMultiplicativeCritDamage(
        RE::Actor* a_aggressor,
        RE::TESObjectWEAP* a_weapon,
        RE::Actor* a_target);
}
