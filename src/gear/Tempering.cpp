#include "PCH.h"
#include "Tempering.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    RE::Setting* g_gmstHealthData1{ nullptr };
    RE::Setting* g_gmstHealthData6{ nullptr };
    RE::Setting* g_gmstDamageWeaponMult{ nullptr };
    RE::Setting* g_gmstSmithingWeaponMax{ nullptr };

    void EnsureSmithingGmstsCached() noexcept
    {
        if (g_gmstHealthData1 && g_gmstHealthData6 && g_gmstDamageWeaponMult && g_gmstSmithingWeaponMax) {
            return;
        }
        auto* gmsts = RE::GameSettingCollection::GetSingleton();
        if (!gmsts) {
            return;
        }
        if (!g_gmstHealthData1) g_gmstHealthData1 = gmsts->GetSetting("fHealthDataValue1");
        if (!g_gmstHealthData6) g_gmstHealthData6 = gmsts->GetSetting("fHealthDataValue6");
        if (!g_gmstDamageWeaponMult) g_gmstDamageWeaponMult = gmsts->GetSetting("fDamageWeaponMult");
        if (!g_gmstSmithingWeaponMax) g_gmstSmithingWeaponMax = gmsts->GetSetting("fSmithingWeaponMax");
    }

    [[nodiscard]] float ReadGmstOrDefault(const RE::Setting* a_setting, float a_default) noexcept
    {
        if (!a_setting) {
            return a_default;
        }
        const float val = a_setting->GetFloat();
        return std::isfinite(val) ? val : a_default;
    }

    using CalcWeaponDamageCoreFn = float (*)(
        RE::ActorValueOwner*,
        RE::TESObjectWEAP*,
        RE::TESAmmo*,
        float,
        float,
        bool);

    [[nodiscard]] float EvaluateWeaponDamageCoreWithTemper(
        RE::ActorValueOwner* a_avo,
        RE::TESObjectWEAP* a_weapon,
        RE::TESAmmo* a_ammo,
        float a_temper,
        float a_mult,
        bool a_useEquippedAmmo,
        CalcWeaponDamageCoreFn a_orig)
    {
        if (!Settings::IsActive() || a_weapon == nullptr || a_temper <= 1.0001f) {
            return a_orig(a_avo, a_weapon, a_ammo, a_temper, a_mult, a_useEquippedAmmo);
        }

        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled || !tuning.gearMitigationEnabled || !tuning.weaponTemperCompression) {
            return a_orig(a_avo, a_weapon, a_ammo, a_temper, a_mult, a_useEquippedAmmo);
        }

        if (tuning.weaponLegendaryBonusShare <= 0.0f && tuning.weaponOverTemperAsymptote <= 0.0f) {
            return a_orig(a_avo, a_weapon, a_ammo, 1.0f, a_mult, a_useEquippedAmmo);
        }

        EnsureSmithingGmstsCached();
        const float h1 = ReadGmstOrDefault(g_gmstHealthData1, 1.1f);
        const float h6 = ReadGmstOrDefault(g_gmstHealthData6, 1.6f);
        const float spanH = h6 - h1;
        if (!std::isfinite(spanH) || spanH <= 1e-4f) {
            return a_orig(a_avo, a_weapon, a_ammo, a_temper, a_mult, a_useEquippedAmmo);
        }

        const float normalizedTier = ((a_temper - h1) / spanH) * 5.0f + 1.0f;
        const float tau = Tempering::ComputeTemperShare(
            normalizedTier,
            tuning.weaponLegendaryBonusShare,
            tuning.weaponOverTemperAsymptote);
        if (tau <= 0.0f) {
            return a_orig(a_avo, a_weapon, a_ammo, 1.0f, a_mult, a_useEquippedAmmo);
        }

        const float baseDmg = static_cast<float>(a_weapon->GetAttackDamage());
        if (baseDmg <= 0.0f) {
            return a_orig(a_avo, a_weapon, a_ammo, 1.0f, a_mult, a_useEquippedAmmo);
        }

        const float dmgWeaponMult = std::max(0.01f, ReadGmstOrDefault(g_gmstDamageWeaponMult, 1.0f));
        const float smithingMax = ReadGmstOrDefault(g_gmstSmithingWeaponMax, 10.0f);
        const float slopeDenom = std::max(0.01f, smithingMax - 1.0f);

        const float targetDelta = std::max(1.0f, baseDmg * dmgWeaponMult * tau);
        const float hEff = h1 + ((targetDelta - 1.0f) / slopeDenom) * spanH;
        return a_orig(a_avo, a_weapon, a_ammo, hEff, a_mult, a_useEquippedAmmo);
    }

    struct ArmorTemperBonusHook
    {
        static float thunk(float a_health, RE::TESObjectARMO* a_armor)
        {
            if (!Settings::IsActive()) {
                return func(a_health, a_armor);
            }
            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.gearMitigationEnabled || !tuning.armourTemperCompression) {
                return func(a_health, a_armor);
            }
            if (!a_armor || a_health <= 1.0001f || a_armor->IsClothing()) {
                return 0.0f;
            }
            if (tuning.armourLegendaryBonusShare <= 0.0f && tuning.armourOverTemperAsymptote <= 0.0f) {
                return 0.0f;
            }

            EnsureSmithingGmstsCached();
            const float h1 = ReadGmstOrDefault(g_gmstHealthData1, 1.1f);
            const float h6 = ReadGmstOrDefault(g_gmstHealthData6, 1.6f);
            const float spanH = h6 - h1;
            if (!std::isfinite(spanH) || spanH <= 1e-4f) {
                return func(a_health, a_armor);
            }

            const float normalizedTier = ((a_health - h1) / spanH) * 5.0f + 1.0f;
            const float tau = Tempering::ComputeTemperShare(
                normalizedTier,
                tuning.armourLegendaryBonusShare,
                tuning.armourOverTemperAsymptote);
            if (tau <= 0.0f) {
                return 0.0f;
            }

            const float baseAR = a_armor->GetArmorRating();
            if (baseAR <= 0.0f) {
                return 0.0f;
            }
            return std::max(1.0f, baseAR * tau);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    template <std::uint32_t Tag>
    struct WeaponTemperCallerHook
    {
        static float thunk(
            RE::ActorValueOwner* a_avo,
            RE::TESObjectWEAP* a_weapon,
            RE::TESAmmo* a_ammo,
            float a_temper,
            float a_mult,
            bool a_useEquippedAmmo)
        {
            return EvaluateWeaponDamageCoreWithTemper(
                a_avo,
                a_weapon,
                a_ammo,
                a_temper,
                a_mult,
                a_useEquippedAmmo,
                func.get());
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace Tempering
{
    // OverTemperAsymptote is the total asymptotic bonus share above base; headroom above Legendary is max(0, asymptote minus legendaryShare).
    float ComputeTemperShare(
        float a_normalizedTier,
        float a_legendaryShare,
        float a_overTemperAsymptote) noexcept
    {
        if (!std::isfinite(a_normalizedTier) || !std::isfinite(a_legendaryShare) || a_legendaryShare < 0.0f) {
            return 0.0f;
        }
        const float clampedTier = std::max(0.25f, a_normalizedTier);
        if (clampedTier <= 6.0f) {
            return a_legendaryShare * (clampedTier / 6.0f);
        }
        const float over = clampedTier - 6.0f;
        const float asym = std::isfinite(a_overTemperAsymptote) ? std::max(0.0f, a_overTemperAsymptote) : a_legendaryShare;
        const float headroom = std::max(0.0f, asym - a_legendaryShare);
        return a_legendaryShare + headroom * (over / (over + 6.0f));
    }

    void InstallHooks()
    {
        auto& trampoline = SKSE::GetTrampoline();
        const auto base = REL::Module::get().base();

        const auto h09 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(15779, 16017) }.address() + 0x2F;
        const auto h10 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(25846, 26409) }.address() + 0x19;
        const auto h11 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(25848, 26411) }.address() + 0x2A;
        const auto h12 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(39215, 40291) }.address() +
                         Util::ResolveOffset(0x2F, 0x37, 0x37);
        const auto h13 = REL::Relocation<std::uintptr_t>{ RELOCATION_ID(42920, 44100) }.address() +
                         Util::ResolveOffset(0x2F4, 0x2F8, 0x311);

        if (!Util::IsCallSite(h09) || !Util::IsCallSite(h10) || !Util::IsCallSite(h11) ||
            !Util::IsCallSite(h12) || !Util::IsCallSite(h13)) {
            logger::error("Hooks: Tempering group (H09-H13) failed 0xE8 call-site validation; aborting group install.");
            return;
        }

        // patchsite 16017+0x2F/5, 1.7.104:16017+0x2F/5, 1.5.97:15779+0x2F/5
        ArmorTemperBonusHook::func = trampoline.write_call<5>(h09, ArmorTemperBonusHook::thunk);
        // patchsite 26409+0x19/5, 1.7.104:26409+0x19/5, 1.5.97:25846+0x19/5
        WeaponTemperCallerHook<10>::func = trampoline.write_call<5>(h10, WeaponTemperCallerHook<10>::thunk);
        // patchsite 26411+0x2A/5, 1.7.104:26411+0x2A/5, 1.5.97:25848+0x2A/5
        WeaponTemperCallerHook<11>::func = trampoline.write_call<5>(h11, WeaponTemperCallerHook<11>::thunk);
        // patchsite 40291+0x37/5, 1.7.104:40291+0x37/5, 1.5.97:39215+0x2F/5
        WeaponTemperCallerHook<12>::func = trampoline.write_call<5>(h12, WeaponTemperCallerHook<12>::thunk);
        // patchsite 44100+0x2F8/5, 1.7.104:44100+0x311/5, 1.5.97:42920+0x2F4/5
        WeaponTemperCallerHook<13>::func = trampoline.write_call<5>(h13, WeaponTemperCallerHook<13>::thunk);

        logger::info(
            "Hooks: installed H09-H13 tempering group (H09=+{:X}, H10=+{:X}, H11=+{:X}, H12=+{:X}, H13=+{:X}).",
            h09 - base,
            h10 - base,
            h11 - base,
            h12 - base,
            h13 - base);
    }
}
