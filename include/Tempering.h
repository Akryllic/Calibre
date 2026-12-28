#pragma once

namespace Tempering
{
    // Evaluates proportional temper bonus share tau(t) for normalized tier t.
    [[nodiscard]] float ComputeTemperShare(
        float a_normalizedTier,
        float a_legendaryShare,
        float a_overTemperAsymptote) noexcept;

    // Installs H09 (armor temper bonus) and H10-H13 (all 4 CalcWeaponDamageCore callers).
    void InstallHooks();
}
