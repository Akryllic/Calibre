#include "PCH.h"
#include "CritPerks.h"

#include <algorithm>
#include <array>

namespace
{
    // Detects guaranteed-crit perk entries (SetValue or AddValue >= 100 on EP 1) such as Critical Charge and Great Critical Charge.
    class GuaranteedCritVisitor final : public RE::PerkEntryVisitor
    {
    public:
        GuaranteedCritVisitor(RE::Actor* a_owner, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target) noexcept :
            condArgs{ a_owner, a_weapon, a_target }
        {}

        RE::BSContainer::ForEachResult Visit(RE::BGSPerkEntry* a_perkEntry) override
        {
            if (!a_perkEntry || a_perkEntry->GetType() != RE::PERK_ENTRY_TYPE::kEntryPoint) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            auto* entry = static_cast<RE::BGSEntryPointPerkEntry*>(a_perkEntry);
            const auto fn = entry->entryData.function.get();
            if (fn != RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION::kSetValue &&
                fn != RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION::kAddValue) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto* data = static_cast<const RE::BGSEntryPointFunctionDataOneValue*>(entry->GetFunctionData());
            if (!data || data->data < 100.0f) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (!entry->CheckConditionFilters(3, condArgs.data())) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            guaranteed = true;
            return RE::BSContainer::ForEachResult::kStop;
        }

        std::array<void*, 3> condArgs;
        bool guaranteed{ false };
    };

    // Evaluates only multiplicative functions on kCalculateMyCriticalHitDamage (EP 2) over a 1.0f base (CommonLibSSE-NG/include/RE/B/BGSEntryPointFunction.h:16,26-27,75).
    // Skipping flat SetValue and AddValue entries keeps vanilla and Adamant flat bonuses from multiplying landed damage.
    class MultiplicativeCritDamageVisitor final : public RE::PerkEntryVisitor
    {
    public:
        MultiplicativeCritDamageVisitor(RE::Actor* a_owner, RE::TESObjectWEAP* a_weapon, RE::Actor* a_target) noexcept :
            owner(a_owner),
            condArgs{ a_owner, a_weapon, a_target }
        {}

        RE::BSContainer::ForEachResult Visit(RE::BGSPerkEntry* a_perkEntry) override
        {
            if (!a_perkEntry || a_perkEntry->GetType() != RE::PERK_ENTRY_TYPE::kEntryPoint) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            auto* entry = static_cast<RE::BGSEntryPointPerkEntry*>(a_perkEntry);
            const auto fn = entry->entryData.function.get();
            if (fn != RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION::kMultiplyValue &&
                fn != RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION::kMultiplyActorValueMult &&
                fn != RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION::kMultiplyOnePlusActorValueMult) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (!entry->CheckConditionFilters(3, condArgs.data())) {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            if (const auto* epFn = RE::BGSEntryPointFunction::GetEntryPointFunction(fn); epFn && epFn->function) {
                float* outPtr = std::addressof(multiplier);
                void* outArgs[1]{ outPtr };
                epFn->function(
                    owner,
                    RE::BGSEntryPointFunction::ENTRY_POINT_FUNCTION_TYPE::kValue,
                    1,
                    outArgs,
                    entry->GetFunctionData());
            }
            return RE::BSContainer::ForEachResult::kContinue;
        }

        RE::Actor* owner;
        std::array<void*, 3> condArgs;
        float multiplier{ 1.0f };
    };
}

namespace CritPerks
{
    bool HasGuaranteedCritEntry(
        RE::Actor* a_aggressor,
        RE::TESObjectWEAP* a_weapon,
        RE::Actor* a_target)
    {
        if (!a_aggressor || !a_weapon) {
            return false;
        }
        if (!a_aggressor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitChance)) {
            return false;
        }
        GuaranteedCritVisitor visitor(a_aggressor, a_weapon, a_target);
        a_aggressor->ForEachPerkEntry(RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitChance, visitor);
        return visitor.guaranteed;
    }

    float EvalMultiplicativeCritDamage(
        RE::Actor* a_aggressor,
        RE::TESObjectWEAP* a_weapon,
        RE::Actor* a_target)
    {
        if (!a_aggressor || !a_weapon) {
            return 1.0f;
        }
        if (!a_aggressor->HasPerkEntries(RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitDamage)) {
            return 1.0f;
        }
        MultiplicativeCritDamageVisitor visitor(a_aggressor, a_weapon, a_target);
        a_aggressor->ForEachPerkEntry(RE::BGSEntryPoint::ENTRY_POINT::kCalculateMyCriticalHitDamage, visitor);
        return std::max(0.0f, visitor.multiplier);
    }
}
