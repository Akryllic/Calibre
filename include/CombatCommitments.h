#pragma once

namespace CombatCommitments
{
    // Installs A1/A2 player killmove protection and V04/V05 movement commitments at kPostPostLoad.
    void InstallHooks();

    // Caches Skyrim.esm KillMoveFrontSideRoot00 (0x00100E8B) and KillMoveBackSideRoot00 (0x00100F16) at kDataLoaded.
    void LoadForms();
}
