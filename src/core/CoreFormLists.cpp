#include "PCH.h"
#include "CoreForms.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <string_view>

#include "Settings.h"
#include "logger.h"

namespace
{
    constexpr std::string_view CORE_PLUGIN = "Calibre.esp";
    constexpr std::string_view LEGACY_CORE_PLUGIN = "Calibre - Core.esp";
    constexpr std::size_t MAX_FORMLIST_SCAN = 256u;
    constexpr float SOUND_AUDIBLE_RADIUS_SQ = 1024.0f * 1024.0f;
    constexpr float BURST_VFX_DURATION_SEC = 1.25f;

    struct ExtendedForms
    {
        RE::BGSKeyword* toxOverdosedKw{ nullptr };
        RE::BGSListForm* toxIncludePotions{ nullptr };
        RE::BGSListForm* toxIncludeDecoctions{ nullptr };
        RE::BGSListForm* toxExcludePotions{ nullptr };
        RE::EffectSetting* toxOverdoseEffect{ nullptr };
        RE::SpellItem* toxOverdoseSpell{ nullptr };

        RE::BGSListForm* actorExemptList{ nullptr };
        RE::BGSListForm* stamNonLivingList{ nullptr };
        RE::BGSListForm* stamMassiveList{ nullptr };
        RE::BGSListForm* stamPushImmuneList{ nullptr };
        RE::BGSListForm* diffKillmoveRoots{ nullptr };
        RE::BGSListForm* gcPackSwarmList{ nullptr };
        RE::BGSListForm* gcHeavyBruteList{ nullptr };
        RE::BGSListForm* gcTicketExemptList{ nullptr };

        RE::BGSArtObject* wardParryArt{ nullptr };
        RE::BGSSoundDescriptorForm* wardParrySound{ nullptr };
        RE::BGSArtObject* reservoirDischargeArt{ nullptr };
        RE::BGSSoundDescriptorForm* reservoirDischargeSound{ nullptr };
        RE::BGSSoundDescriptorForm* guardBreakSound{ nullptr };

        RE::BGSListForm* excludeGearList{ nullptr };
        std::array<RE::BGSListForm*, 11> ammoTierLists{};
    };

    ExtendedForms g_ext{};
    std::atomic_bool g_overdoseSpellApplied{ false };

    template <class T>
    [[nodiscard]] T* ResolveForm(
        RE::TESDataHandler* a_data,
        std::string_view a_edid,
        RE::FormID a_localID,
        std::size_t& a_resolvedCount)
    {
        T* found = nullptr;
        if (a_data) {
            found = a_data->LookupForm<T>(a_localID, CORE_PLUGIN);
        }
        if (!found) {
            found = RE::TESForm::LookupByEditorID<T>(a_edid);
        }
        if (!found && a_data) {
            found = a_data->LookupForm<T>(a_localID, LEGACY_CORE_PLUGIN);
        }
        if (found) {
            ++a_resolvedCount;
        }
        return found;
    }

    // Walks static BGSListForm::forms and scriptAddedTempForms with a 256-entry bound and zero heap allocations (CommonLibSSE-NG/include/RE/B/BGSListForm.h:52-53).
    [[nodiscard]] bool ActorMatchesList(const RE::Actor* a_actor, const RE::BGSListForm* a_list) noexcept
    {
        if (!a_actor || !a_list) {
            return false;
        }
        const auto* race = a_actor->GetRace();
        const auto* base = a_actor->GetActorBase();
        const RE::FormID actorId = a_actor->GetFormID();
        const RE::FormID raceId = race ? race->GetFormID() : 0u;
        const RE::FormID baseId = base ? base->GetFormID() : 0u;

        std::size_t scanned = 0u;
        for (const auto* entry : a_list->forms) {
            if (++scanned > MAX_FORMLIST_SCAN) {
                break;
            }
            if (!entry) {
                continue;
            }
            const auto type = entry->GetFormType();
            if (type == RE::FormType::Keyword) {
                if (a_actor->HasKeyword(static_cast<const RE::BGSKeyword*>(entry))) {
                    return true;
                }
            } else if (type == RE::FormType::Race) {
                if (race && entry == race) {
                    return true;
                }
            } else if (type == RE::FormType::NPC) {
                if (base && entry == base) {
                    return true;
                }
            } else if (entry == a_actor || entry->GetFormID() == actorId) {
                return true;
            }
        }

        if (a_list->scriptAddedTempForms) {
            std::size_t tempScanned = 0u;
            for (const RE::FormID fid : *a_list->scriptAddedTempForms) {
                if (++tempScanned > MAX_FORMLIST_SCAN) {
                    break;
                }
                if (fid == 0u) {
                    continue;
                }
                if (fid == actorId || (raceId != 0u && fid == raceId) || (baseId != 0u && fid == baseId)) {
                    return true;
                }
                if (const auto* kw = RE::TESForm::LookupByID<RE::BGSKeyword>(fid)) {
                    if (a_actor->HasKeyword(kw)) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    [[nodiscard]] bool FormMatchesListExact(const RE::TESForm* a_form, const RE::BGSListForm* a_list) noexcept
    {
        if (!a_form || !a_list) {
            return false;
        }
        const RE::FormID targetId = a_form->GetFormID();
        std::size_t scanned = 0u;
        for (const auto* entry : a_list->forms) {
            if (++scanned > MAX_FORMLIST_SCAN) {
                break;
            }
            if (entry && (entry == a_form || entry->GetFormID() == targetId)) {
                return true;
            }
        }
        if (a_list->scriptAddedTempForms) {
            std::size_t tempScanned = 0u;
            for (const RE::FormID fid : *a_list->scriptAddedTempForms) {
                if (++tempScanned > MAX_FORMLIST_SCAN) {
                    break;
                }
                if (fid == targetId) {
                    return true;
                }
            }
        }
        return false;
    }

    [[nodiscard]] bool KeywordMatchesList(const RE::BGSKeywordForm* a_kwForm, const RE::BGSListForm* a_list) noexcept
    {
        if (!a_kwForm || !a_list) {
            return false;
        }
        std::size_t scanned = 0u;
        for (const auto* entry : a_list->forms) {
            if (++scanned > MAX_FORMLIST_SCAN) {
                break;
            }
            if (entry && entry->GetFormType() == RE::FormType::Keyword) {
                if (a_kwForm->HasKeyword(static_cast<const RE::BGSKeyword*>(entry))) {
                    return true;
                }
            }
        }
        if (a_list->scriptAddedTempForms) {
            std::size_t tempScanned = 0u;
            for (const RE::FormID fid : *a_list->scriptAddedTempForms) {
                if (++tempScanned > MAX_FORMLIST_SCAN) {
                    break;
                }
                if (const auto* kw = RE::TESForm::LookupByID<RE::BGSKeyword>(fid)) {
                    if (a_kwForm->HasKeyword(kw)) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    [[nodiscard]] bool FormOrKeywordMatchesList(
        const RE::TESForm* a_form,
        const RE::BGSKeywordForm* a_kwForm,
        const RE::BGSListForm* a_list) noexcept
    {
        return FormMatchesListExact(a_form, a_list) || KeywordMatchesList(a_kwForm, a_list);
    }

    // Dispatches burst ArtObject and SoundDescriptor feedback onto the main thread stamped with LoadGeneration so worker hits never touch 3D or audio directly (CommonLibSSE-NG/include/RE/T/TESObjectREFR.h:368, CommonLibSSE-NG/include/RE/B/BSAudioManager.h:49).
    void QueueActorBurstFeedback(
        RE::Actor* a_actor,
        RE::BGSArtObject* a_art,
        RE::BGSSoundDescriptorForm* a_sound) noexcept
    {
        if (!a_actor || (!a_art && !a_sound)) {
            return;
        }
        const auto handle = a_actor->GetHandle();
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, gen, a_art, a_sound]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                const auto actorPtr = handle.get();
                auto* actor = actorPtr.get();
                if (!actor || actor->IsDead() || !actor->Is3DLoaded()) {
                    return;
                }
                if (a_art) {
                    (void)actor->ApplyArtObject(a_art, BURST_VFX_DURATION_SEC, nullptr, false, false, nullptr, false);
                }
                if (a_sound) {
                    bool audible = actor->IsPlayerRef();
                    if (!audible) {
                        if (const auto* player = RE::PlayerCharacter::GetSingleton()) {
                            audible = actor->GetPosition().GetSquaredDistance(player->GetPosition()) <= SOUND_AUDIBLE_RADIUS_SQ;
                        }
                    }
                    if (audible) {
                        if (auto* audio = RE::BSAudioManager::GetSingleton()) {
                            (void)audio->Play(a_sound->GetFormID());
                        }
                    }
                }
            });
        }
    }
}

namespace CoreForms::Detail
{
    void ResolveExtendedForms(RE::TESDataHandler* a_data)
    {
        g_ext = {};
        std::size_t resolved = 0u;

        g_ext.toxOverdosedKw = ResolveForm<RE::BGSKeyword>(a_data, "CalibreTox_Overdosed", 0x000B80, resolved);
        g_ext.toxIncludePotions = ResolveForm<RE::BGSListForm>(a_data, "CalibreTox_IncludePotions", 0x000B81, resolved);
        g_ext.toxIncludeDecoctions = ResolveForm<RE::BGSListForm>(a_data, "CalibreTox_IncludeDecoctions", 0x000B82, resolved);
        g_ext.toxExcludePotions = ResolveForm<RE::BGSListForm>(a_data, "CalibreTox_ExcludePotions", 0x000B83, resolved);
        g_ext.toxOverdoseEffect = ResolveForm<RE::EffectSetting>(a_data, "CalibreTox_OverdoseEffect", 0x000B84, resolved);
        g_ext.toxOverdoseSpell = ResolveForm<RE::SpellItem>(a_data, "CalibreTox_OverdoseSpell", 0x000B85, resolved);

        g_ext.actorExemptList = ResolveForm<RE::BGSListForm>(a_data, "Calibre_ActorExemptList", 0x000B90, resolved);
        g_ext.stamNonLivingList = ResolveForm<RE::BGSListForm>(a_data, "CalibreStam_NonLivingExemptList", 0x000B91, resolved);
        g_ext.stamMassiveList = ResolveForm<RE::BGSListForm>(a_data, "CalibreStam_MassiveCreatureList", 0x000B92, resolved);
        g_ext.stamPushImmuneList = ResolveForm<RE::BGSListForm>(a_data, "CalibreStam_PushImmuneList", 0x000B93, resolved);
        g_ext.diffKillmoveRoots = ResolveForm<RE::BGSListForm>(a_data, "CalibreDiff_KillmoveRootIdles", 0x000B94, resolved);
        g_ext.gcPackSwarmList = ResolveForm<RE::BGSListForm>(a_data, "CalibreGC_PackSwarmList", 0x000B95, resolved);
        g_ext.gcHeavyBruteList = ResolveForm<RE::BGSListForm>(a_data, "CalibreGC_HeavyBruteList", 0x000B96, resolved);
        g_ext.gcTicketExemptList = ResolveForm<RE::BGSListForm>(a_data, "CalibreGC_TicketExemptList", 0x000B97, resolved);

        g_ext.wardParryArt = ResolveForm<RE::BGSArtObject>(a_data, "CalibreMagic_WardParryArt", 0x000B98, resolved);
        g_ext.wardParrySound = ResolveForm<RE::BGSSoundDescriptorForm>(a_data, "CalibreMagic_WardParrySound", 0x000B99, resolved);
        g_ext.reservoirDischargeArt = ResolveForm<RE::BGSArtObject>(a_data, "CalibreMagic_ReservoirDischargeArt", 0x000B9A, resolved);
        g_ext.reservoirDischargeSound = ResolveForm<RE::BGSSoundDescriptorForm>(a_data, "CalibreMagic_ReservoirDischargeSound", 0x000B9B, resolved);
        g_ext.guardBreakSound = ResolveForm<RE::BGSSoundDescriptorForm>(a_data, "CalibreStam_GuardBreakSound", 0x000B9C, resolved);

        g_ext.excludeGearList = ResolveForm<RE::BGSListForm>(a_data, "CalibreGL_ExcludeGearList", 0x000BA0, resolved);
        constexpr std::array<const char*, 11> kAmmoTierEdids = {
            "CalibreGL_AmmoTier0List",
            "CalibreGL_AmmoTier1List",
            "CalibreGL_AmmoTier2List",
            "CalibreGL_AmmoTier3List",
            "CalibreGL_AmmoTier4List",
            "CalibreGL_AmmoTier5List",
            "CalibreGL_AmmoTier6List",
            "CalibreGL_AmmoTier7List",
            "CalibreGL_AmmoTier8List",
            "CalibreGL_AmmoTier9List",
            "CalibreGL_AmmoTier10List",
        };
        for (std::size_t tier = 0u; tier < g_ext.ammoTierLists.size(); ++tier) {
            g_ext.ammoTierLists[tier] = ResolveForm<RE::BGSListForm>(
                a_data,
                kAmmoTierEdids[tier],
                static_cast<RE::FormID>(0x000BA1u + tier),
                resolved);
        }

        logger::info(
            "CoreForms: resolved extended Calibre.esp records ({}/31; OverdoseSpell={}, WardParryArt={}, ReservoirArt={}, GearLists={}).",
            resolved,
            g_ext.toxOverdoseSpell != nullptr ? 1 : 0,
            g_ext.wardParryArt != nullptr ? 1 : 0,
            g_ext.reservoirDischargeArt != nullptr ? 1 : 0,
            g_ext.excludeGearList != nullptr ? 1 : 0);
    }
    bool IsActorExemptListMatch(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.actorExemptList);
    }

    bool IsGroupTicketExemptListMatch(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.gcTicketExemptList);
    }

    bool IsGroupHeavyListMatch(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.gcHeavyBruteList);
    }

    bool IsGroupPackSwarmListMatch(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.gcPackSwarmList);
    }
}

namespace CoreForms
{

    bool IsKillmoveRootIdle(const RE::TESIdleForm* a_idle) noexcept
    {
        return FormMatchesListExact(a_idle, g_ext.diffKillmoveRoots);
    }

    bool IsStaminaNonLivingExempt(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.stamNonLivingList);
    }

    bool IsStaminaMassiveCreature(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.stamMassiveList);
    }

    bool IsStaminaPushImmune(const RE::Actor* a_actor) noexcept
    {
        return ActorMatchesList(a_actor, g_ext.stamPushImmuneList);
    }

    void PlayGuardBreakFeedback(RE::Actor* a_actor) noexcept
    {
        QueueActorBurstFeedback(a_actor, nullptr, g_ext.guardBreakSound);
    }

    bool IsExcludedGearForm(const RE::TESForm* a_form) noexcept
    {
        return FormMatchesListExact(a_form, g_ext.excludeGearList);
    }

    std::int8_t LookupAmmoTierFromLists(const RE::TESForm* a_ammo) noexcept
    {
        if (!a_ammo) {
            return -1;
        }
        for (std::size_t tier = 0u; tier < g_ext.ammoTierLists.size(); ++tier) {
            if (FormMatchesListExact(a_ammo, g_ext.ammoTierLists[tier])) {
                return static_cast<std::int8_t>(tier);
            }
        }
        return -1;
    }

    void PlayWardParryFeedback(RE::Actor* a_defender) noexcept
    {
        QueueActorBurstFeedback(a_defender, g_ext.wardParryArt, g_ext.wardParrySound);
    }

    void PlayReservoirDischargeFeedback(RE::Actor* a_actor) noexcept
    {
        QueueActorBurstFeedback(a_actor, g_ext.reservoirDischargeArt, g_ext.reservoirDischargeSound);
    }

    bool IsToxicityExactExcluded(const RE::AlchemyItem* a_potion) noexcept
    {
        return FormMatchesListExact(a_potion, g_ext.toxExcludePotions);
    }

    bool IsToxicityKeywordExcluded(const RE::AlchemyItem* a_potion) noexcept
    {
        return a_potion && KeywordMatchesList(a_potion, g_ext.toxExcludePotions);
    }

    bool IsToxicityIncludedDecoction(const RE::AlchemyItem* a_potion) noexcept
    {
        return a_potion && FormOrKeywordMatchesList(a_potion, a_potion, g_ext.toxIncludeDecoctions);
    }

    bool IsToxicityIncludedPotion(const RE::AlchemyItem* a_potion) noexcept
    {
        return a_potion && FormOrKeywordMatchesList(a_potion, a_potion, g_ext.toxIncludePotions);
    }

    RE::SpellItem* GetToxicityOverdoseSpell() noexcept { return g_ext.toxOverdoseSpell; }

    bool IsToxicityOverdoseSpellApplied() noexcept
    {
        return g_overdoseSpellApplied.load(std::memory_order_acquire);
    }

    // Adds or removes the art-free Alchemical Overdose Active Effect Ability ($B85) on the main game thread (CommonLibSSE-NG/include/RE/A/Actor.h:607,708,766).
    void SyncToxicityOverdoseSpellOnMainThread(RE::Actor* a_player, bool a_overdosed) noexcept
    {
        auto* spell = g_ext.toxOverdoseSpell;
        if (!a_player || !spell) {
            return;
        }
        const bool wantActive = a_overdosed && !a_player->IsDead();
        const bool hasSpell = a_player->HasSpell(spell);
        if (wantActive && !hasSpell) {
            (void)a_player->AddSpell(spell);
            g_overdoseSpellApplied.store(true, std::memory_order_release);
        } else if (!wantActive && hasSpell) {
            (void)a_player->RemoveSpell(spell);
            g_overdoseSpellApplied.store(false, std::memory_order_release);
        } else {
            g_overdoseSpellApplied.store(wantActive, std::memory_order_release);
        }
    }

    void TeardownToxicityOverdoseSpellOnMainThread() noexcept
    {
        if (auto* player = RE::PlayerCharacter::GetSingleton()) {
            SyncToxicityOverdoseSpellOnMainThread(player, false);
        } else {
            g_overdoseSpellApplied.store(false, std::memory_order_release);
        }
    }

    void QueueToxicityOverdoseSpellTeardown() noexcept
    {
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([gen]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                TeardownToxicityOverdoseSpellOnMainThread();
            });
        }
    }

    void ResetToxicityOverdoseSpellState() noexcept
    {
        g_overdoseSpellApplied.store(false, std::memory_order_release);
    }
}
