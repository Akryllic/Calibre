#pragma once

namespace PauseDifficultyUI
{
    // Installs V03 on VTABLE_Journal_SystemTab[0] slot 0x01 at kPostPostLoad.
    void InstallHooks();

    // Registers a JournalMenu close listener on kDataLoaded to flush dirty pause-menu difficulty edits.
    void RegisterSink();

    // Flushes pending pause-menu difficulty changes to Calibre.ini under Settings::Lock().
    void FlushIfDirty();
}
