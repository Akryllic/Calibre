#include "PCH.h"
#include "Poise.h"
#include "PoiseInternal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <thread>

#include "Actions.h"
#include "ActorScope.h"
#include "Composure.h"
#include "CoreForms.h"
#include "GagOrder.h"
#include "GearClassifier.h"
#include "Locational.h"
#include "Mitigation.h"
#include "PoiseMath.h"
#include "RangedVolley.h"
#include "Settings.h"
#include "TicketArbiter.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr float SHOVE_MAX_Z_DELTA = 160.0f;
    constexpr float SHOVE_VELOCITY_TIME = 0.24f;
    constexpr std::size_t MAX_HIGH_ACTOR_SCAN = 512u;
    constexpr std::size_t MAX_SHOVE_TARGETS = 32u;
    constexpr float WARD_PARRY_SHOCK_RADIUS_SQ = 384.0f * 384.0f;
    constexpr float WARD_PARRY_SHOCK_POISE = 35.0f;

    struct ThreadLocalU01PoiseCtx
    {
        bool active{ false };
        RE::FormID targetID{ 0u };
        bool pendingBreak{ false };
        bool staggerDelivered{ false };
        float breakStaggerMag{ 0.0f };
        float breakStaggerDir{ 0.0f };
    };

    thread_local ThreadLocalU01PoiseCtx tl_u01Ctx{};
    thread_local RE::FormID tl_allowingCalibrePoiseBreak{ 0u };
    std::thread::id g_mainThreadId{};

    // Dispatches wind-up interruption synchronously on the main thread or via a load-guarded main-thread task.
    void InterruptTargetWindUp(RE::Actor* a_target, bool a_interruptSpell, bool a_interruptBow, bool a_interruptMelee) noexcept
    {
        if (!a_target || (!a_interruptSpell && !a_interruptBow && !a_interruptMelee)) {
            return;
        }
        if (std::this_thread::get_id() == g_mainThreadId) {
            Composure::InterruptWindUpOnMainThread(a_target, a_interruptSpell, a_interruptBow, a_interruptMelee);
            return;
        }
        const auto handle = a_target->GetHandle();
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, gen, a_interruptSpell, a_interruptBow, a_interruptMelee]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                if (const auto actorPtr = handle.get()) {
                    Composure::InterruptWindUpOnMainThread(actorPtr.get(), a_interruptSpell, a_interruptBow, a_interruptMelee);
                }
            });
        }
    }

    [[nodiscard]] PoiseMath::WeaponPoiseClass ClassifyWeaponPoiseClass(
        const RE::TESObjectWEAP* a_weapon,
        RE::TESAmmo* a_ammo) noexcept
    {
        if (a_ammo) {
            return a_ammo->IsBolt() ? PoiseMath::WeaponPoiseClass::kBolt : PoiseMath::WeaponPoiseClass::kArrow;
        }
        if (!a_weapon || ActorScope::IsUnarmedWeapon(a_weapon)) {
            return PoiseMath::WeaponPoiseClass::kUnarmed;
        }
        if (a_weapon->IsBow()) {
            return PoiseMath::WeaponPoiseClass::kArrow;
        }
        if (a_weapon->IsCrossbow()) {
            return PoiseMath::WeaponPoiseClass::kBolt;
        }
        if (ActorScope::IsWarhammerWeapon(a_weapon)) {
            return PoiseMath::WeaponPoiseClass::kWarhammer;
        }
        if (a_weapon->IsOneHandedDagger()) {
            return PoiseMath::WeaponPoiseClass::kDagger;
        }
        if (a_weapon->IsOneHandedSword()) {
            return PoiseMath::WeaponPoiseClass::kSword;
        }
        if (a_weapon->IsOneHandedAxe()) {
            return PoiseMath::WeaponPoiseClass::kWarAxe;
        }
        if (a_weapon->IsOneHandedMace()) {
            return PoiseMath::WeaponPoiseClass::kMace;
        }
        if (a_weapon->IsTwoHandedSword()) {
            return PoiseMath::WeaponPoiseClass::kGreatsword;
        }
        if (a_weapon->IsTwoHandedAxe()) {
            return PoiseMath::WeaponPoiseClass::kBattleaxe;
        }
        return PoiseMath::WeaponPoiseClass::kSword;
    }

    [[nodiscard]] bool IsStartupCounterVulnerable(const RE::Actor* a_actor) noexcept
    {
        if (!a_actor) {
            return false;
        }
        const auto* state = a_actor->AsActorState();
        if (state) {
            const auto atk = state->GetAttackState();
            if (atk == RE::ATTACK_STATE_ENUM::kDraw ||
                atk == RE::ATTACK_STATE_ENUM::kBowDraw ||
                atk == RE::ATTACK_STATE_ENUM::kBowAttached ||
                atk == RE::ATTACK_STATE_ENUM::kBowDrawn) {
                return true;
            }
        }
        return a_actor->IsCasting(nullptr) && Util::GetActorValueSafe(a_actor, RE::ActorValue::kWardPower) <= 0.0f;
    }

    [[nodiscard]] float EvaluateWardCushion(const RE::Actor* a_target, const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.wardPostureDefense || !a_target) {
            return 0.0f;
        }
        const float wardPower = Util::GetActorValueSafe(a_target, RE::ActorValue::kWardPower);
        if (wardPower <= 0.0f) {
            return 0.0f;
        }
        return std::clamp(
            a_tuning.wardStaggerReductionMin +
                (a_tuning.wardStaggerReductionMax - a_tuning.wardStaggerReductionMin) * (wardPower / 80.0f),
            a_tuning.wardStaggerReductionMin,
            a_tuning.wardStaggerReductionMax);
    }

    [[nodiscard]] float BlockChipFactorForTier(ActorScope::GuardTier a_tier) noexcept
    {
        switch (a_tier) {
        case ActorScope::GuardTier::kHeavyShield: return 0.15f;
        case ActorScope::GuardTier::kLightShield: return 0.22f;
        case ActorScope::GuardTier::kTwoHandWeapon: return 0.35f;
        case ActorScope::GuardTier::kOneHandWeapon: return 0.50f;
        case ActorScope::GuardTier::kTorch: return 0.60f;
        default: return 1.0f;
        }
    }

    // 360-degree Havok LOS raycast avoids PlayerCharacter::HasLineOfSight camera frustum culling (CommonLibSSE-NG/include/RE/B/bhkWorld.h:41,46, CommonLibSSE-NG/include/RE/B/bhkPickData.h:14-19).
    [[nodiscard]] bool HasRadialLineOfSight(RE::Actor* a_originActor, RE::Actor* a_target) noexcept
    {
        auto* cell = a_originActor ? a_originActor->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        if (!world || !a_target) {
            return true;
        }
        const auto from = a_originActor->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 52.0f };
        const auto to = a_target->GetPosition() + RE::NiPoint3{ 0.0f, 0.0f, 44.0f };
        const float worldScale = RE::bhkWorld::GetWorldScale();

        RE::bhkPickData pick{};
        pick.rayInput.from = RE::hkVector4(from * worldScale);
        pick.rayInput.to = RE::hkVector4(to * worldScale);
        pick.rayInput.enableShapeCollectionFilter = false;

        RE::CFilter filter{};
        a_originActor->GetCollisionFilterInfo(filter);
        filter.SetCollisionLayer(RE::COL_LAYER::kLOS);
        pick.rayInput.filterInfo = filter;
        pick.rayOutput.Reset();
        world->PickObject(pick);

        if (!pick.rayOutput.HasHit() || !std::isfinite(pick.rayOutput.hitFraction)) {
            return true;
        }
        auto* hitRef = pick.rayOutput.rootCollidable
                           ? RE::TESHavokUtilities::FindCollidableRef(*pick.rayOutput.rootCollidable)
                           : nullptr;
        return hitRef && hitRef->As<RE::Actor>() != nullptr;
    }

    void ExecuteCrowdShove(RE::Actor* a_player, float a_radius, float a_speedMps) noexcept
    {
        if (!a_player || a_player->IsDead() || a_player->IsDisabled() || !a_player->Is3DLoaded()) {
            return;
        }
        auto* lists = RE::ProcessLists::GetSingleton();
        if (!lists) {
            return;
        }
        const auto origin = a_player->GetPosition();
        const float radiusSq = a_radius * a_radius;
        std::array<RE::NiPointer<RE::Actor>, MAX_SHOVE_TARGETS> struck{};
        std::size_t struckCount = 0u;

        // Collect candidates into a bounded stack buffer before invoking Havok push physics (ItzIvy05/IvysAltDeathMod/src/CalmSystem.cpp:54-61).
        std::size_t scanned = 0u;
        for (auto& handle : lists->highActorHandles) {
            if (++scanned > MAX_HIGH_ACTOR_SCAN || struckCount >= MAX_SHOVE_TARGETS) {
                break;
            }
            auto actor = handle.get();
            if (!actor || actor.get() == a_player || actor->IsDead() || actor->IsDisabled() ||
                !actor->Is3DLoaded() || actor->IsInKillMove()) {
                continue;
            }
            const auto pos = actor->GetPosition();
            if (std::abs(pos.z - origin.z) > SHOVE_MAX_Z_DELTA || pos.GetSquaredDistance(origin) > radiusSq) {
                continue;
            }
            if (!actor->IsHostileToActor(a_player) || ActorScope::IsPlayerAllyOrSummon(actor.get()) ||
                ActorScope::IsPushImmune(actor.get()) || !HasRadialLineOfSight(a_player, actor.get())) {
                continue;
            }
            struck[struckCount++] = std::move(actor);
        }

        const float playerYaw = a_player->GetAngleZ();
        for (std::size_t i = 0u; i < struckCount; ++i) {
            auto* victim = struck[i].get();
            if (!victim || victim->IsDead() || victim->IsDisabled() || !victim->Is3DLoaded() || victim->IsInKillMove()) {
                continue;
            }
            if (auto* ctrl = victim->GetCharController();
                ctrl && !ctrl->flags.any(RE::CHARACTER_FLAGS::kNotPushable, RE::CHARACTER_FLAGS::kNotPushablePermanent)) {
                const auto pos = victim->GetPosition();
                float dx = pos.x - origin.x;
                float dy = pos.y - origin.y;
                const float len = std::hypot(dx, dy);
                if (len > 1.0e-3f) {
                    dx /= len;
                    dy /= len;
                } else {
                    dx = std::sin(playerYaw);
                    dy = std::cos(playerYaw);
                }
                victim->ApplyCurrent(SHOVE_VELOCITY_TIME, RE::hkVector4{ dx * a_speedMps, dy * a_speedMps, 0.0f, 0.0f });
            }
        }
    }

    class CellLoadedSpikeClampSink final : public RE::BSTEventSink<RE::TESCellFullyLoadedEvent>
    {
    public:
        static CellLoadedSpikeClampSink* GetSingleton() noexcept
        {
            static CellLoadedSpikeClampSink s_instance;
            return &s_instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            const RE::TESCellFullyLoadedEvent*,
            RE::BSTEventSource<RE::TESCellFullyLoadedEvent>*) override
        {
            Poise::ArmLoadSpikeClamp(2000u);
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    // H13: wraps BGSEntryPoint::HandleEntryPoint (EP 33 kModIncomingStagger) inside Character::PerformStagger RELOCATION_ID(36700, 37710) (CommonLibSSE-NG/src/RE/A/Actor.cpp:1351-1356, CommonLibSSE-NG/include/RE/B/BGSEntryPoint.h:48).
    struct UnifiedStaggerHook
    {
        static void thunk(
            RE::BGSEntryPoint::ENTRY_POINT a_ep,
            RE::Actor* a_target,
            RE::Actor* a_aggressor,
            float* a_staggerMag)
        {
            func(a_ep, a_target, a_aggressor, a_staggerMag);

            if (!a_target || tl_allowingCalibrePoiseBreak != a_target->GetFormID()) {
                Poise::Direction::ClearThreadLocalOverride();
            }

            if (!a_target || !a_staggerMag || *a_staggerMag <= 0.0f) {
                return;
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || CoreForms::IsActorExempt(a_target)) {
                return;
            }

            const RE::FormID targetID = a_target->GetFormID();
            if (tl_allowingCalibrePoiseBreak == targetID) {
                if (tuning.groupCombatEnabled) {
                    TicketArbiter::OnActorInterrupted(a_target);
                    RangedVolley::OnActorInterrupted(a_target);
                    GagOrder::OnSentryNeutralized(a_target);
                }
                return;
            }

            if (!tuning.staminaEnabled || !tuning.poiseEnabled) {
                if (tuning.groupCombatEnabled) {
                    TicketArbiter::OnActorInterrupted(a_target);
                    RangedVolley::OnActorInterrupted(a_target);
                    GagOrder::OnSentryNeutralized(a_target);
                }
                return;
            }

            if (tl_u01Ctx.active && tl_u01Ctx.targetID == targetID) {
                if (!tl_u01Ctx.pendingBreak) {
                    *a_staggerMag = 0.0f;
                    return;
                }
                *a_staggerMag = tl_u01Ctx.breakStaggerMag;
                Poise::Direction::ArmThreadLocalOverride(targetID, tl_u01Ctx.breakStaggerDir);
                tl_u01Ctx.staggerDelivered = true;
                return;
            }

            if (Composure::TryConsumeForcedBreak(targetID)) {
                const float dir = Poise::Direction::ResolveStaggerDirection(a_target, a_aggressor, false);
                *a_staggerMag = std::max(*a_staggerMag, 0.75f);
                Poise::Direction::ArmThreadLocalOverride(targetID, dir);
                return;
            }

            const std::uint64_t nowMs = Util::NowMs();
            const bool clampSpike = (a_aggressor == nullptr) || (nowMs < Poise::Detail::LoadClampUntilMs());
            const auto metrics = Poise::Detail::EvaluateActorMetrics(a_target, tuning);
            const float dir = Poise::Direction::ResolveStaggerDirection(a_target, a_aggressor, false);

            const bool fullRagdollShout = (a_aggressor != nullptr) && !clampSpike && (*a_staggerMag >= 1.0f);
            const float poiseDmg = PoiseMath::ComputeExternalStaggerPoiseDamage(
                *a_staggerMag,
                metrics.maxPoise,
                EvaluateWardCushion(a_target, tuning),
                clampSpike);

            const auto res = Poise::Detail::DeductPoiseInternal(
                a_target,
                a_aggressor,
                poiseDmg,
                fullRagdollShout,
                false,
                fullRagdollShout,
                false,
                dir,
                tuning);
            if (!res.broke) {
                *a_staggerMag = 0.0f;
                return;
            }

            *a_staggerMag = res.staggerMag;
            Poise::Direction::ArmThreadLocalOverride(targetID, res.staggerDir);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Poise::Detail
{
    void QueueCrowdShove(RE::Actor* a_player, float a_radius, float a_speedMps) noexcept
    {
        if (!a_player) {
            return;
        }
        const auto handle = a_player->GetHandle();
        const auto gen = Settings::LoadGeneration();
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([handle, a_radius, a_speedMps, gen]() {
                if (Settings::LoadGeneration() != gen) {
                    return;
                }
                if (const auto refr = handle.get()) {
                    if (auto* player = refr->As<RE::Actor>()) {
                        ExecuteCrowdShove(player, a_radius, a_speedMps);
                    }
                }
            });
        }
    }

    void FireDirectionalStagger(RE::Actor* a_target, RE::Actor* a_aggressor, float a_staggerMag, float a_staggerDir) noexcept
    {
        if (!a_target || a_target->IsDead() || a_staggerMag <= 0.0f) {
            return;
        }
        const RE::FormID prevAllow = tl_allowingCalibrePoiseBreak;
        tl_allowingCalibrePoiseBreak = a_target->GetFormID();
        Poise::Direction::ArmThreadLocalOverride(a_target->GetFormID(), a_staggerDir);
        a_target->Stagger(a_staggerMag, a_aggressor);
        Poise::Direction::ClearThreadLocalOverride();
        tl_allowingCalibrePoiseBreak = prevAllow;
    }
}

namespace Poise
{
    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h13 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36700, 37710) }.address() +
                         REL::Relocate(0xAE, 0xB9);
        if (Util::IsCallSite(h13)) {
            // patchsite 37710+0xB9/5, 1.7.104:37710+0xB9/5, 1.5.97:36700+0xAE/5
            UnifiedStaggerHook::func = trampoline.write_call<5>(h13, UnifiedStaggerHook::thunk);
            logger::info("Hooks: installed H13 UnifiedStaggerHook at SkyrimSE.exe+{:X}.", h13 - base);
        } else {
            logger::error("Hooks: H13 UnifiedStaggerHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h13 - base);
        }

        Direction::InstallHook();
    }

    void RegisterSinks()
    {
        g_mainThreadId = std::this_thread::get_id();
        if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
            holder->AddEventSink<RE::TESCellFullyLoadedEvent>(CellLoadedSpikeClampSink::GetSingleton());
        }
    }

    ScopedU01Hit::ScopedU01Hit(
        RE::Actor* a_target,
        RE::HitData* a_hitData,
        bool a_parriedUpstream,
        bool a_guardBroke,
        ActorScope::GuardTier a_guardTier) noexcept
    {
        if (!a_target || !a_hitData || a_target->IsDead() || a_parriedUpstream ||
            a_hitData->flags.any(RE::HitData::Flag::kPredictDamage)) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled || CoreForms::IsActorExempt(a_target)) {
            return;
        }

        target = a_target;
        aggressor = a_hitData->aggressor.get().get();
        targetID = a_target->GetFormID();
        active = true;

        const bool isBash = a_hitData->flags.any(RE::HitData::Flag::kBash);
        const bool isBlocked = a_hitData->flags.any(RE::HitData::Flag::kBlocked);
        const bool isPower = a_hitData->flags.any(RE::HitData::Flag::kPowerAttack);
        RE::TESObjectWEAP* weapon = a_hitData->weapon;
        RE::TESAmmo* ammo = nullptr;
        if (const auto srcRef = a_hitData->sourceRef.get()) {
            if (const auto* proj = srcRef->As<RE::Projectile>()) {
                const auto& rt = proj->GetProjectileRuntimeData();
                ammo = rt.ammoSource;
                if (!weapon) {
                    weapon = rt.weaponSource;
                }
            }
        }
        const bool isProjectile = !isBash && ((ammo != nullptr) || (weapon && (weapon->IsBow() || weapon->IsCrossbow())));

        const float staggerDir = Direction::ResolveStaggerDirection(a_target, aggressor, isProjectile);
        const bool committedHyperArmor = Detail::IsCommittedHyperArmor(a_target);

        PoiseMath::PhysicalPoiseDamageInput in{};
        in.weaponClass = ClassifyWeaponPoiseClass(weapon, ammo);
        in.plateProfile = static_cast<PoiseMath::PlateMatchupKind>(GearClassifier::ResolveHitDamageProfile(weapon, ammo));
        in.weaponWeight = weapon ? weapon->weight : 0.0f;
        in.ammoDamage = ammo ? ammo->GetRuntimeData().data.damage : 0.0f;
        in.unarmedSkill = aggressor ? Util::GetActorValueSafe(aggressor, RE::ActorValue::kOneHanded) : 15.0f;
        in.isBash = isBash;
        if (isBash && aggressor) {
            if (const auto* sh = ActorScope::GetEquippedShield(aggressor)) {
                in.isHeavyShieldBash = sh->IsHeavyArmor();
                in.isLightShieldBash = !in.isHeavyShieldBash;
            }
        }
        in.isPowerAttack = isPower;
        in.shortBreathPaidRatio = (aggressor && (isPower || isBash)) ? Actions::PeekShortBreathRatio(aggressor->GetFormID()) : 1.0f;
        in.attackerPoiseDamageAvg = CoreForms::GetPoiseDamageMultBonus(aggressor);
        in.attackerFresh = aggressor && Composure::IsFresh(aggressor);
        in.defenderHeavyPlateCoverage = Mitigation::EvaluateActorMitigation(a_target, tuning).heavyPlateCoverage;
        in.hitPart = static_cast<std::uint8_t>(Locational::PartFor(a_target));
        in.defenderStartupCounter = IsStartupCounterVulnerable(a_target);
        in.defenderCommittedHyperArmor = committedHyperArmor;
        in.hyperArmorMult = tuning.poiseHyperArmorMult;
        in.defenderExhausted = Composure::IsExhausted(a_target);
        in.defenderWardReduction = EvaluateWardCushion(a_target, tuning);
        if (tuning.groupCombatEnabled && aggressor && !aggressor->IsPlayerRef()) {
            const bool unticketedOrPack = !TicketArbiter::HasMeleeTicket(aggressor) || CoreForms::IsGroupPackSwarm(aggressor);
            in.crowdDampened = unticketedOrPack && TicketArbiter::ActiveMeleeHolderCount(a_target) >= 2u;
        }
        in.isBlockedClean = isBlocked && !a_guardBroke;
        in.blockChipFactor = BlockChipFactorForTier(a_guardTier);
        in.pepeGuardStability = in.isBlockedClean ? CoreForms::EvalPepeGuardStability(a_target, aggressor, weapon) : 1.0f;

        const float poiseDmg = PoiseMath::ComputePhysicalPoiseDamage(in);
        const bool heavyBossSlam = isPower && aggressor && (ActorScope::IsBossTier(aggressor) || CoreForms::IsGroupHeavyTicketCost(aggressor));
        const auto res = Detail::DeductPoiseInternal(
            a_target,
            aggressor,
            poiseDmg,
            a_guardBroke,
            a_guardBroke,
            heavyBossSlam,
            committedHyperArmor && !a_guardBroke,
            staggerDir,
            tuning);

        tl_u01Ctx = {};
        tl_u01Ctx.active = true;
        tl_u01Ctx.targetID = targetID;
        tl_u01Ctx.pendingBreak = res.broke;
        tl_u01Ctx.breakStaggerMag = res.staggerMag;
        tl_u01Ctx.breakStaggerDir = res.staggerDir;

        if (!res.broke) {
            a_hitData->stagger = 0.0f;
            // Unblocked bashes and power attacks break bow draws, spell casts, and startup wind-ups even during stagger-immunity windows without triggering full stagger-lock.
            if (!isBlocked && (isBash || isPower) && !CoreForms::HasUnbreakableGuard(a_target) &&
                !ActorScope::IsMassiveCreature(a_target)) {
                const auto windUp = Composure::DetectWindUp(a_target);
                const auto* targetState = a_target->AsActorState();
                const auto atkState = targetState ? targetState->GetAttackState() : RE::ATTACK_STATE_ENUM::kNone;
                const bool interruptSpell = (windUp == Composure::WindUpKind::kSpellCast);
                const bool interruptBow = (windUp == Composure::WindUpKind::kBowDraw);
                const bool interruptMelee =
                    (windUp == Composure::WindUpKind::kPowerAttack &&
                     (isBash || atkState == RE::ATTACK_STATE_ENUM::kDraw));
                if (interruptSpell || interruptBow || interruptMelee) {
                    if (tuning.groupCombatEnabled) {
                        TicketArbiter::OnActorInterrupted(a_target);
                        RangedVolley::OnActorInterrupted(a_target);
                        GagOrder::OnSentryNeutralized(a_target);
                    }
                    InterruptTargetWindUp(a_target, interruptSpell, interruptBow, interruptMelee);
                }
            }
        } else {
            a_hitData->stagger = std::max(a_hitData->stagger, res.staggerMag);
        }
    }

    ScopedU01Hit::~ScopedU01Hit() noexcept
    {
        if (!active) {
            return;
        }
        const bool needsStagger = tl_u01Ctx.pendingBreak && !tl_u01Ctx.staggerDelivered;
        const float mag = tl_u01Ctx.breakStaggerMag;
        const float dir = tl_u01Ctx.breakStaggerDir;
        tl_u01Ctx = {};
        Direction::ClearThreadLocalOverride();
        if (needsStagger && target && !target->IsDead()) {
            Detail::FireDirectionalStagger(target, aggressor, mag, dir);
        }
    }

    void OnHostileMagicHealthTick(
        RE::Actor* a_target,
        RE::Actor* a_caster,
        float a_healthDamage,
        bool a_isFrost,
        bool a_isConcentration) noexcept
    {
        if (!a_target || a_target->IsDead() || a_healthDamage <= 0.0f) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled || CoreForms::IsActorExempt(a_target)) {
            return;
        }
        const auto metrics = Detail::EvaluateActorMetrics(a_target, tuning);
        const float poiseDmg = PoiseMath::ComputeMagicPoiseDamage(a_healthDamage, metrics.maxPoise, a_isFrost, a_isConcentration);
        if (poiseDmg <= 0.0f) {
            return;
        }
        const float dir = Direction::ResolveStaggerDirection(a_target, a_caster, true);
        const auto res = Detail::DeductPoiseInternal(
            a_target, a_caster, poiseDmg, false, false, false, false, dir, tuning);
        if (res.broke) {
            Detail::FireDirectionalStagger(a_target, a_caster, res.staggerMag, res.staggerDir);
        }
    }

    void OnFrostBreakShatter(RE::Actor* a_target, RE::Actor* a_caster) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!a_target || !tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled) {
            return;
        }
        const float dir = Direction::ResolveStaggerDirection(a_target, a_caster, true);
        (void)Detail::DeductPoiseInternal(a_target, a_caster, 0.0f, true, true, false, false, dir, tuning);
    }

    void OnAetherialWeaponDischarge(RE::Actor* a_target, RE::Actor* a_aggressor, float a_spentReservoir) noexcept
    {
        if (!a_target || a_target->IsDead() || !std::isfinite(a_spentReservoir) || a_spentReservoir <= 0.0f) {
            return;
        }
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled) {
            return;
        }
        const float dir = Direction::ResolveStaggerDirection(a_target, a_aggressor, false);
        const auto res = Detail::DeductPoiseInternal(
            a_target, a_aggressor, a_spentReservoir * 1.5f, false, false, false, false, dir, tuning);
        if (res.broke) {
            Detail::FireDirectionalStagger(a_target, a_aggressor, res.staggerMag, res.staggerDir);
        }
    }

    void OnTimedWardParry(RE::Actor* a_defender, RE::TESObjectREFR* a_caster) noexcept
    {
        const auto tuning = Settings::Snapshot();
        if (!a_defender || !tuning.enabled || !tuning.staminaEnabled || !tuning.poiseEnabled) {
            return;
        }
        Detail::RestorePoiseFraction(a_defender, 0.25f, tuning);

        auto* casterActor = a_caster ? a_caster->As<RE::Actor>() : nullptr;
        if (casterActor && casterActor != a_defender && !casterActor->IsDead()) {
            if (casterActor->GetPosition().GetSquaredDistance(a_defender->GetPosition()) <= WARD_PARRY_SHOCK_RADIUS_SQ) {
                (void)ApplyDirectPoiseDamage(casterActor, a_defender, WARD_PARRY_SHOCK_POISE, true);
            }
        }
    }
}
