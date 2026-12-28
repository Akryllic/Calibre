#pragma once

namespace CompanionDamage
{
    // Queues one-shot H18 installation on the main thread after kDataLoaded so FortifyAttributeFixNG.dll scans 6/6 pristine .text sites first.
    void QueuePostDataLoadedInstall();

    // Idempotent latch installing H18 immediately when the deferred kDataLoaded task has not yet fired.
    void EnsureInstalled();

    [[nodiscard]] bool IsInstalled() noexcept;

    [[nodiscard]] bool IsPlayerAllyOrSummon(const RE::Actor* a_actor) noexcept;

    // Pure H18 scaling helper separating Player-on-NPC, Companion/Summon-on-NPC, and NPC-on-NPC damage cleanly.
    [[nodiscard]] float ComputeDoDamageScale(
        bool a_systemEnabled,
        bool a_difficultyEnabled,
        bool a_isPlayerVictim,
        bool a_hasSource,
        bool a_isPlayerSource,
        bool a_isSourceActorExempt,
        bool a_isCompanion,
        bool a_isCompanionScaleExempt,
        float a_appliedDealt,
        float a_companionDamageMult,
        bool a_isolateNpcVsNpc) noexcept;
}
