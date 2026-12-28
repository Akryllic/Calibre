#include "PCH.h"
#include "Crit.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <random>
#include <string>

#include "ApiInternal.h"
#include "Composure.h"
#include "CoreForms.h"
#include "CritPerks.h"
#include "Locational.h"
#include "Settings.h"
#include "SpellStamina.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr std::size_t TYPE_WARHAMMER = 10u;
    constexpr RE::FormID UNARMED_WEAPON_ID = 0x000001F4;
    constexpr RE::FormID WEAP_TYPE_WARHAMMER = 0x0006D930;

    RE::TESObjectWEAP* g_unarmedWeapon{ nullptr };
    RE::BGSKeyword* g_warhammerKeyword{ nullptr };
    std::atomic<std::int32_t> g_critCount{ 0 };

    static_assert(std::is_trivially_copyable_v<Crit::PlayerPreviewSnapshot>);
    constexpr std::size_t PREVIEW_WORDS =
        (sizeof(Crit::PlayerPreviewSnapshot) + sizeof(std::uint64_t) - 1u) / sizeof(std::uint64_t);
    std::array<std::atomic<std::uint64_t>, PREVIEW_WORDS> g_previewWords{};
    std::atomic<std::uint32_t> g_previewSeq{ 0 };

    [[nodiscard]] float RandomUnit() noexcept
    {
        static thread_local std::mt19937 rng{ std::random_device{}() };
        std::uniform_real_distribution<float> dist(0.0f, 1.0f);
        return dist(rng);
    }

    [[nodiscard]] float LimitChance(float a_chance, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (a_chance <= 0.0f) {
            return 0.0f;
        }
        if (a_tuning.chanceLimit == 0) {
            return a_chance;
        }
        const float ceiling = std::max(1.0f, a_tuning.chanceCeiling);
        if (a_tuning.chanceLimit == 1) {
            return std::min(a_chance, ceiling);
        }
        const float soft = (a_tuning.chanceSoftKnee > 0.0f)
                               ? std::min(a_tuning.chanceSoftKnee, ceiling)
                               : (ceiling * 0.5f);
        if (a_chance <= soft) {
            return a_chance;
        }
        const float headroom = ceiling - soft;
        if (headroom <= 1e-4f) {
            return ceiling;
        }
        return soft + headroom * (1.0f - std::exp(-(a_chance - soft) / headroom));
    }

    void AnnounceMagicCrit(RE::Actor* a_caster, RE::Actor* a_target, const Settings::RuntimeTuning& a_tuning)
    {
        if (!a_tuning.notifyOnCrit || !a_caster || !a_caster->IsPlayerRef()) {
            return;
        }
        const RE::CriticalHit::Event event{ a_caster, nullptr, false };
        if (auto* source = RE::CriticalHit::GetEventSource()) {
            source->SendEvent(&event);
        }
        if (!a_target || a_target == a_caster) {
            return;
        }
        auto* settings = RE::GameSettingCollection::GetSingleton();
        auto* label = settings ? settings->GetSetting("sCriticalStrike") : nullptr;
        const char* prefix = label ? label->GetString() : nullptr;
        if (!prefix || !prefix[0]) {
            return;
        }
        const auto text = std::string(prefix) + " " + a_target->GetName();
        RE::SendHUDMessage::ShowHUDMessage(text.c_str(), "UISneakAttack");
    }

    [[nodiscard]] float CombineResist(
        float a_pepeResist,
        float a_apiResistMult,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (a_apiResistMult == 1.0f) {
            return a_pepeResist;
        }
        const float raw = a_pepeResist * std::max(0.0f, a_apiResistMult);
        const float floor = a_tuning.critResist ? a_tuning.critResistFloor : 0.0f;
        return std::max(floor, raw);
    }

    [[nodiscard]] std::pair<float, float> LocationalMultipliers(
        Locational::Part a_part,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.locationalCrits) {
            return { 1.0f, 1.0f };
        }
        switch (a_part) {
        case Locational::Part::Head:
            return { a_tuning.headChance, a_tuning.headDamage };
        case Locational::Part::Torso:
            return { a_tuning.torsoChance, a_tuning.torsoDamage };
        case Locational::Part::Limb:
            return { a_tuning.limbChance, a_tuning.limbDamage };
        default:
            return { 1.0f, 1.0f };
        }
    }

    [[nodiscard]] std::uint8_t ResolveType(RE::TESObjectWEAP* a_weapon) noexcept
    {
        if (!a_weapon) {
            return static_cast<std::uint8_t>(RE::WEAPON_TYPE::kHandToHandMelee);
        }
        const auto raw = static_cast<std::uint8_t>(a_weapon->GetWeaponType());
        auto index = raw < TYPE_WARHAMMER ? raw : static_cast<std::uint8_t>(RE::WEAPON_TYPE::kHandToHandMelee);
        if (index == static_cast<std::uint8_t>(RE::WEAPON_TYPE::kTwoHandAxe)) {
            if (g_warhammerKeyword && a_weapon->HasKeyword(g_warhammerKeyword)) {
                index = static_cast<std::uint8_t>(TYPE_WARHAMMER);
            }
        }
        return index;
    }

    [[nodiscard]] std::pair<float, float> WeaponTypeTuning(
        std::uint8_t a_type,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        switch (a_type) {
        case 0: return { a_tuning.unarmedChance, a_tuning.unarmedShare };
        case 1: return { a_tuning.swordChance, a_tuning.swordShare };
        case 2: return { a_tuning.daggerChance, a_tuning.daggerShare };
        case 3: return { a_tuning.warAxeChance, a_tuning.warAxeShare };
        case 4: return { a_tuning.maceChance, a_tuning.maceShare };
        case 5: return { a_tuning.greatswordChance, a_tuning.greatswordShare };
        case 6: return { a_tuning.battleaxeChance, a_tuning.battleaxeShare };
        case 7: return { a_tuning.bowChance, a_tuning.bowShare };
        case 8: return { 0.0f, 1.0f };
        case 9: return { a_tuning.crossbowChance, a_tuning.crossbowShare };
        case TYPE_WARHAMMER: return { a_tuning.warhammerChance, a_tuning.warhammerShare };
        default: return { a_tuning.unarmedChance, a_tuning.unarmedShare };
        }
    }

    [[nodiscard]] RE::TESObjectWEAP* EquippedWeaponOf(RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return nullptr;
        }
        if (auto* right = a_actor->GetEquippedObject(false)) {
            if (auto* weap = right->As<RE::TESObjectWEAP>()) {
                return weap;
            }
        }
        if (auto* left = a_actor->GetEquippedObject(true)) {
            if (auto* weap = left->As<RE::TESObjectWEAP>()) {
                return weap;
            }
        }
        return nullptr;
    }

    // Intercepts kModEnemyCriticalHitChance right before vanilla's RNG crit roll in RELOCATION_ID(42844, 44016) (CommonLibSSE-NG/include/RE/B/BGSEntryPoint.h:32).
    struct EngineCritChanceHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_entry,
            RE::Actor* a_target,
            RE::TESObjectWEAP* a_weapon,
            RE::Actor* a_aggressor,
            float& a_critChance)
        {
            func(a_entry, a_target, a_weapon, a_aggressor, a_critChance);
            if (Crit::IsEnabled()) {
                a_critChance = 0.0f;
            }
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };

    // Intercepts kModSpellMagnitude inside ActiveEffect::AdjustForPerks RELOCATION_ID(33278, 34053) (CommonLibSSE-NG/include/RE/A/ActiveEffect.h:64, CommonLibSSE-NG/include/RE/B/BGSEntryPoint.h:44).
    struct SpellMagnitudeHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_entry,
            RE::Actor* a_caster,
            RE::MagicItem* a_spell,
            RE::Actor* a_target,
            float& a_damage)
        {
            func(a_entry, a_caster, a_spell, a_target, a_damage);
            SpellStamina::ApplyOutgoingSpellScaling(a_caster, a_spell, a_damage);
            Crit::ApplyMagic(a_caster, a_spell, a_target, a_damage);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Crit
{
    void InstallHooks(bool a_u01Valid)
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto engineCritSite =
            REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42844, 44016) }.address() + REL::Relocate(0x2EF, 0x2CB);
        if (!a_u01Valid || !Util::IsCallSite(engineCritSite)) {
            logger::error(
                "Hooks: EngineCritChanceHook skipped (u01Valid={}, site=SkyrimSE.exe+{:X}).",
                a_u01Valid,
                engineCritSite - base);
        } else {
            // patchsite 44016+0x2CB/5, 1.7.104:44016+0x2CB/5, 1.5.97:42844+0x2EF/5
            EngineCritChanceHook::func = trampoline.write_call<5>(engineCritSite, EngineCritChanceHook::thunk);
            logger::info("Hooks: installed EngineCritChanceHook at SkyrimSE.exe+{:X}.", engineCritSite - base);
        }

        const auto magicSite =
            REL::Relocation<std::uintptr_t>{ RELOCATION_ID(33278, 34053) }.address() + 0x60;
        if (!Util::IsCallSite(magicSite)) {
            logger::warn("Hooks: SkyrimSE.exe+{:X} is not a call instruction, magic criticals stay off.", magicSite - base);
            return;
        }
        // patchsite 34053+0x60/5, 1.7.104:34053+0x60/5, 1.5.97:33278+0x60/5
        SpellMagnitudeHook::func = trampoline.write_call<5>(magicSite, SpellMagnitudeHook::thunk);
        logger::info("Hooks: installed SpellMagnitudeHook at SkyrimSE.exe+{:X}.", magicSite - base);
    }

    void Register()
    {
        g_unarmedWeapon = RE::TESForm::LookupByID<RE::TESObjectWEAP>(UNARMED_WEAPON_ID);
        g_warhammerKeyword = RE::TESForm::LookupByID<RE::BGSKeyword>(WEAP_TYPE_WARHAMMER);
    }

    bool IsEnabled() noexcept
    {
        const auto tuning = Settings::Snapshot();
        return tuning.enabled && tuning.criticalsEnabled;
    }

    bool IsLocationalActive() noexcept
    {
        const auto tuning = Settings::Snapshot();
        return tuning.enabled && tuning.criticalsEnabled && tuning.locationalCrits;
    }

    DeferredWeaponCrit Apply(RE::Actor* a_target, RE::HitData* a_hitData)
    {
        // Always consume any pending Precision hit token up front so skipped hits never leave a stale bone behind.
        const auto part = Locational::PartFor(a_target);
        if (!a_hitData || a_hitData->totalDamage <= 0.0f) {
            return {};
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.criticalsEnabled) {
            return {};
        }
        if (a_hitData->flags.any(
                RE::HitData::Flag::kIgnoreCritical,
                RE::HitData::Flag::kBash,
                RE::HitData::Flag::kExplosion)) {
            return {};
        }
        if (!a_hitData->weapon || a_hitData->weapon->IsStaff() || CoreForms::IsWeaponCritExcluded(a_hitData->weapon)) {
            return {};
        }
        if (CoreForms::IsTargetCritImmune(a_target) || CoreForms::IsActorExempt(a_target)) {
            return {};
        }

        auto* aggressor = a_hitData->aggressor.get().get();
        if (!aggressor) {
            return {};
        }
        const bool fromPlayer = aggressor->IsPlayerRef();
        if (!fromPlayer && !tuning.npcCrits) {
            return {};
        }

        CalibrePreCritContext ctx{};
        ctx.apiVersion = CALIBRE_API_VERSION;
        ctx.hitPart = static_cast<std::uint8_t>(part);
        ctx.isMagic = false;
        ctx.allowSpellCritOverride = false;
        ctx.forceCrit = false;
        ctx.attacker = aggressor;
        ctx.target = a_target;
        ctx.sourceForm = a_hitData->weapon;
        ctx.addFlatChancePct = 0.0f;
        ctx.mulCritDamage = 1.0f;
        ctx.addArmorBypassShare = 0.0f;
        ctx.mulIncomingCritResist = 1.0f;

        Composure::ApplyPreCritModifiers(ctx);
        if (Api::HasPreModifiers()) {
            Api::DispatchPreCrit(ctx);
        }

        const std::uint8_t type = ResolveType(a_hitData->weapon);
        const auto [baseChance, typeShare] = WeaponTypeTuning(type, tuning);
        float chance = baseChance;
        bool guaranteed = ctx.forceCrit;

        if (aggressor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitChance)) {
            RE::BGSEntryPoint::HandleEntryPoint(
                RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitChance,
                aggressor,
                a_hitData->weapon,
                a_target,
                std::addressof(chance));

            if (!guaranteed && CritPerks::HasGuaranteedCritEntry(aggressor, a_hitData->weapon, a_target)) {
                guaranteed = true;
            }
        }

        const auto [partChanceMult, partDamageMult] = LocationalMultipliers(part, tuning);
        chance = guaranteed ? 100.0f : LimitChance((chance + ctx.addFlatChancePct) * partChanceMult, tuning);
        if (!guaranteed && (chance <= 0.0f || RandomUnit() * 100.0f >= chance)) {
            return {};
        }

        const float landed = a_hitData->totalDamage;
        const float bypass = std::clamp(ctx.addArmorBypassShare, 0.0f, 1.0f);
        const float critBase = landed + bypass * std::max(0.0f, a_hitData->physicalDamage - landed);
        const float global = fromPlayer ? tuning.critDamage : tuning.npcCritDamage;
        const float ep2Mult = CritPerks::EvalMultiplicativeCritDamage(aggressor, a_hitData->weapon, a_target);
        const float resist = CombineResist(
            CoreForms::EvalIncomingCritResist(a_target, aggressor, a_hitData->weapon, tuning.critResist, tuning.critResistFloor),
            ctx.mulIncomingCritResist,
            tuning);
        const float bonus = std::max(
            0.0f,
            critBase * global * typeShare * ep2Mult * partDamageMult * std::max(0.0f, ctx.mulCritDamage) * resist);

        a_hitData->totalDamage = landed + bonus;

        auto* weapon = a_hitData->weapon;
        const bool onDeathOnly = weapon->criticalData.flags.any(RE::TESObjectWEAP::CriticalData::Flag::kOnDeath);
        if (onDeathOnly) {
            a_hitData->flags.set(RE::HitData::Flag::kCriticalOnDeath);
        } else {
            a_hitData->flags.reset(RE::HitData::Flag::kCriticalOnDeath);
        }
        a_hitData->criticalEffect = weapon->criticalData.effect;

        DeferredWeaponCrit deferred{};
        // Callee 38586 unconditionally displays the HUD toast when kCritical is set on a player hit, so hold kCritical back until HitMe returns when NotifyOnCrit == 0 (alandtse/FloatingDamageNG/src/Capture.cpp:197).
        if (fromPlayer && !tuning.notifyOnCrit) {
            a_hitData->flags.reset(RE::HitData::Flag::kCritical);
            deferred.active = true;
            deferred.targetWasDead = a_target ? a_target->IsDead() : true;
            deferred.effectOnDeathOnly = onDeathOnly;
            deferred.aggressor = aggressor;
            deferred.criticalSpell = weapon->criticalData.effect;
        } else {
            a_hitData->flags.set(RE::HitData::Flag::kCritical);
        }

        g_critCount.fetch_add(1, std::memory_order_relaxed);

        if (Api::HasPostCallbacks()) {
            CalibrePostCritEvent ev{};
            ev.apiVersion = CALIBRE_API_VERSION;
            ev.hitPart = static_cast<std::uint8_t>(part);
            ev.isMagic = false;
            ev.reserved = 0;
            ev.attacker = aggressor;
            ev.target = a_target;
            ev.sourceForm = a_hitData->weapon;
            ev.landedDamageBeforeCrit = landed;
            ev.addedCritDamage = bonus;
            Api::DispatchPostCrit(ev);
        }

        return deferred;
    }

    void CompleteDeferredWeaponCrit(RE::Actor* a_target, RE::HitData* a_hitData, const DeferredWeaponCrit& a_deferred)
    {
        if (!a_deferred.active || !a_hitData) {
            return;
        }
        a_hitData->flags.set(RE::HitData::Flag::kCritical);
        if (a_deferred.criticalSpell && a_target && !a_deferred.targetWasDead) {
            if (!a_deferred.effectOnDeathOnly || a_target->IsDead()) {
                Util::CastOn(a_deferred.criticalSpell, a_deferred.aggressor, a_target);
            }
        }
    }

    void ApplyMagic(RE::Actor* a_caster, RE::MagicItem* a_spell, RE::Actor* a_target, float& a_damage)
    {
        const auto tuning = Settings::Snapshot();
        const bool hasPre = Api::HasPreModifiers();
        if ((!tuning.magicCrits && !hasPre) || !tuning.enabled || !tuning.criticalsEnabled ||
            !a_caster || !a_spell || a_damage <= 0.0f) {
            return;
        }
        if (CoreForms::IsTargetCritImmune(a_target) || CoreForms::IsActorExempt(a_target)) {
            return;
        }

        const bool fromPlayer = a_caster->IsPlayerRef();
        if (!fromPlayer && !tuning.npcCrits) {
            return;
        }
        if (a_spell->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget) {
            return;
        }
        const auto spellType = a_spell->GetSpellType();
        if (spellType != RE::MagicSystem::SpellType::kSpell &&
            spellType != RE::MagicSystem::SpellType::kPower &&
            spellType != RE::MagicSystem::SpellType::kLesserPower) {
            return;
        }

        CalibrePreCritContext ctx{};
        ctx.apiVersion = CALIBRE_API_VERSION;
        ctx.hitPart = kCalibreHitPart_Unknown;
        ctx.isMagic = true;
        ctx.allowSpellCritOverride = false;
        ctx.forceCrit = false;
        ctx.attacker = a_caster;
        ctx.target = a_target;
        ctx.sourceForm = a_spell;
        ctx.addFlatChancePct = 0.0f;
        ctx.mulCritDamage = 1.0f;
        ctx.addArmorBypassShare = 0.0f;
        ctx.mulIncomingCritResist = 1.0f;

        Composure::ApplyPreCritModifiers(ctx);
        if (hasPre) {
            Api::DispatchPreCrit(ctx);
        }
        if (!tuning.magicCrits && !ctx.allowSpellCritOverride) {
            return;
        }

        const float chance = ctx.forceCrit
                                 ? 100.0f
                                 : LimitChance(tuning.magicCritChance + ctx.addFlatChancePct, tuning);
        if (!ctx.forceCrit && (chance <= 0.0f || RandomUnit() * 100.0f >= chance)) {
            return;
        }

        const float landed = a_damage;
        const float global = fromPlayer ? tuning.critDamage : tuning.npcCritDamage;
        const float resist = CombineResist(
            CoreForms::EvalIncomingCritResist(a_target, a_caster, a_spell, tuning.critResist, tuning.critResistFloor),
            ctx.mulIncomingCritResist,
            tuning);
        const float bonus = std::max(0.0f, landed * global * tuning.magicCritShare * std::max(0.0f, ctx.mulCritDamage) * resist);

        a_damage = landed + bonus;
        g_critCount.fetch_add(1, std::memory_order_relaxed);
        AnnounceMagicCrit(a_caster, a_target, tuning);

        if (Api::HasPostCallbacks()) {
            CalibrePostCritEvent ev{};
            ev.apiVersion = CALIBRE_API_VERSION;
            ev.hitPart = kCalibreHitPart_Unknown;
            ev.isMagic = true;
            ev.reserved = 0;
            ev.attacker = a_caster;
            ev.target = a_target;
            ev.sourceForm = a_spell;
            ev.landedDamageBeforeCrit = landed;
            ev.addedCritDamage = bonus;
            Api::DispatchPostCrit(ev);
        }
    }

    void QueryActorStats(RE::Actor* a_actor, CalibreActorCritStats& a_outStats) noexcept
    {
        const auto tuning = Settings::Snapshot();
        const bool enabled = tuning.enabled && tuning.criticalsEnabled;
        a_outStats.critSystemEnabled = enabled;
        a_outStats.spellCritsEnabled = enabled && tuning.magicCrits;

        if (!a_actor) {
            a_outStats.incomingCritResistMult = 1.0f;
            return;
        }

        const bool fromPlayer = a_actor->IsPlayerRef();
        const bool actorCanCrit = enabled && (fromPlayer || tuning.npcCrits);
        const float global = fromPlayer ? tuning.critDamage : tuning.npcCritDamage;

        a_outStats.incomingCritResistMult =
            CoreForms::IsTargetCritImmune(a_actor)
                ? 0.0f
                : CoreForms::EvalIncomingCritResist(a_actor, nullptr, nullptr, tuning.critResist, tuning.critResistFloor);
        a_outStats.effectiveSpellCritChancePct =
            (actorCanCrit && tuning.magicCrits) ? LimitChance(tuning.magicCritChance, tuning) : 0.0f;
        a_outStats.effectiveSpellCritDamageShare = actorCanCrit ? (global * tuning.magicCritShare) : 0.0f;

        if (!actorCanCrit) {
            return;
        }

        RE::TESObjectWEAP* equipped = EquippedWeaponOf(a_actor);
        if (equipped && (equipped->IsStaff() || CoreForms::IsWeaponCritExcluded(equipped))) {
            return;
        }

        RE::TESObjectWEAP* perkWeapon = equipped ? equipped : g_unarmedWeapon;
        const std::uint8_t type = ResolveType(equipped);
        const auto [baseChance, typeShare] = WeaponTypeTuning(type, tuning);
        float chance = baseChance;

        if (perkWeapon) {
            RE::BGSEntryPoint::HandleEntryPoint(
                RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitChance,
                a_actor,
                perkWeapon,
                nullptr,
                std::addressof(chance));
        }

        a_outStats.effectiveCritChancePct =
            (perkWeapon && CritPerks::HasGuaranteedCritEntry(a_actor, perkWeapon, nullptr))
                ? 100.0f
                : LimitChance(chance, tuning);

        const float ep2Mult = CritPerks::EvalMultiplicativeCritDamage(a_actor, perkWeapon, nullptr);
        a_outStats.effectiveCritDamageShare = global * typeShare * ep2Mult;
    }

    void RefreshPlayerPreviewOnMainThread()
    {
        PlayerPreviewSnapshot snap{};
        auto* ui = RE::UI::GetSingleton();
        const bool onMainMenu = ui && ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
        if (Settings::IsInGameSession() && !onMainMenu) {
            if (auto* player = RE::PlayerCharacter::GetSingleton()) {
                snap.valid = true;
                snap.stats.apiVersion = CALIBRE_API_VERSION;
                QueryActorStats(player, snap.stats);
            }
        }

        std::array<std::uint64_t, PREVIEW_WORDS> raw{};
        std::memcpy(raw.data(), std::addressof(snap), sizeof(snap));
        const std::uint32_t seq = g_previewSeq.load(std::memory_order_relaxed);
        g_previewSeq.store(seq + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
            g_previewWords[i].store(raw[i], std::memory_order_relaxed);
        }
        g_previewSeq.store(seq + 2u, std::memory_order_release);
    }

    PlayerPreviewSnapshot ReadPlayerPreview() noexcept
    {
        for (;;) {
            const std::uint32_t seq1 = g_previewSeq.load(std::memory_order_acquire);
            if ((seq1 & 1u) != 0u) {
                continue;
            }
            std::array<std::uint64_t, PREVIEW_WORDS> raw{};
            for (std::size_t i = 0; i < PREVIEW_WORDS; ++i) {
                raw[i] = g_previewWords[i].load(std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_acquire);
            if (g_previewSeq.load(std::memory_order_relaxed) == seq1) {
                PlayerPreviewSnapshot copy{};
                std::memcpy(std::addressof(copy), raw.data(), sizeof(copy));
                return copy;
            }
        }
    }

    std::int32_t CritCount() noexcept
    {
        return g_critCount.load(std::memory_order_relaxed);
    }

    void ResetSessionStats() noexcept
    {
        g_critCount.store(0, std::memory_order_relaxed);
    }
}
