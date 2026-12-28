#include "PCH.h"
#include "Poise.h"

#include <cmath>
#include <cstdint>
#include <cstring>

#include "Locational.h"
#include "PoiseMath.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    struct ThreadLocalDirOverride
    {
        bool active{ false };
        RE::FormID targetID{ 0u };
        float direction{ 0.0f };
    };

    thread_local ThreadLocalDirOverride tl_dirOverride{};

    // H13b: wraps IAnimationGraphManagerHolder::SetGraphVariableFloat (32193/32927) inside Character::PerformStagger (36700/37710) (CommonLibSSE-NG/include/RE/I/IAnimationGraphManagerHolder.h:47).
    struct StaggerDirectionGraphHook
    {
        static bool thunk(
            RE::IAnimationGraphManagerHolder* a_holder,
            const RE::BSFixedString& a_variableName,
            float a_value)
        {
            if (tl_dirOverride.active && a_variableName.c_str() &&
                _stricmp(a_variableName.c_str(), "staggerDirection") == 0) {
                const float overrideDir = tl_dirOverride.direction;
                tl_dirOverride.active = false;
                if (std::isfinite(overrideDir) && overrideDir >= 0.0f && overrideDir < 1.0f) {
                    a_value = overrideDir;
                }
            }
            return func(a_holder, a_variableName, a_value);
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Poise::Direction
{
    void InstallHook()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h13b = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(36700, 37710) }.address() +
                          REL::Relocate(0x163, 0x17E);
        if (Util::IsCallSite(h13b)) {
            // patchsite 37710+0x17E/5, 1.7.104:37710+0x17E/5, 1.5.97:36700+0x163/5
            StaggerDirectionGraphHook::func = trampoline.write_call<5>(h13b, StaggerDirectionGraphHook::thunk);
            logger::info("Hooks: installed H13b StaggerDirectionGraphHook at SkyrimSE.exe+{:X}.", h13b - base);
        } else {
            logger::error("Hooks: H13b StaggerDirectionGraphHook failed 0xE8 check at SkyrimSE.exe+{:X}; skipping.", h13b - base);
        }
    }

    float ResolveStaggerDirection(
        const RE::Actor* a_target,
        const RE::Actor* a_aggressor,
        bool a_isProjectile) noexcept
    {
        if (!a_target) {
            return 0.0f;
        }

        const auto tPos = a_target->GetPosition();
        const PoiseMath::Vec2 targetPos{ tPos.x, tPos.y };
        const float targetYaw = a_target->GetAngleZ();

        bool hasOriginPos = false;
        PoiseMath::Vec2 originPos{};
        bool hasVelocity = false;
        PoiseMath::Vec2 impactVel{};

        if (const auto* pkt = Locational::CurrentImpact(a_target)) {
            if (pkt->hasHitPos) {
                originPos = { pkt->hitPos.x, pkt->hitPos.y };
                hasOriginPos = true;
            }
            if (pkt->hasVelocity) {
                impactVel = { pkt->hitVelocity.x, pkt->hitVelocity.y };
                hasVelocity = true;
            }
        }

        if (!hasOriginPos && a_aggressor) {
            const auto aPos = a_aggressor->GetPosition();
            originPos = { aPos.x, aPos.y };
            hasOriginPos = true;
        }

        return PoiseMath::ComputeStaggerDirection(
            targetPos,
            targetYaw,
            hasOriginPos,
            originPos,
            hasVelocity,
            impactVel,
            a_isProjectile);
    }

    void ArmThreadLocalOverride(RE::FormID a_targetID, float a_direction) noexcept
    {
        tl_dirOverride.active = true;
        tl_dirOverride.targetID = a_targetID;
        tl_dirOverride.direction = std::isfinite(a_direction) ? a_direction : 0.0f;
    }

    void ClearThreadLocalOverride() noexcept
    {
        tl_dirOverride = {};
    }
}
