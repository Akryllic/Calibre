#include "PCH.h"
#include "ElementalSoftCap.h"

#include <cmath>
#include <cstdint>

#include "CoreForms.h"
#include "MagicMath.h"
#include "Settings.h"
#include "SpellAbsorption.h"
#include "logger.h"

namespace
{
    // V08/V09: hooks VTABLE_Character[4] and VTABLE_PlayerCharacter[4] slot 0x0A CheckResistance (CommonLibSSE-NG/include/RE/Offsets_VTABLE.h:2215,2231, CommonLibSSE-NG/include/RE/M/MagicTarget.h:131).
    template <std::uint32_t Tag>
    struct CheckResistanceHook
    {
        static float thunk(
            RE::MagicTarget* a_this,
            RE::MagicItem* a_magicItem,
            RE::Effect* a_effect,
            RE::TESBoundObject* a_object)
        {
            const float vanillaMult = func(a_this, a_magicItem, a_effect, a_object);
            auto* target = a_this ? a_this->GetTargetAsActor() : nullptr;

            const float absorbResidual = SpellAbsorption::ConsumePendingResidual(target, a_magicItem, a_effect);
            if (!target || !Settings::IsActive() || !std::isfinite(vanillaMult)) {
                return vanillaMult;
            }

            const auto tuning = Settings::Snapshot();
            if (!tuning.enabled || !tuning.magicDefenseEnabled || CoreForms::IsActorExempt(target)) {
                return vanillaMult;
            }

            // Leave beneficial/healing spells, Armor enchantments, soft-cap-exempt items, and net weakness untouched by the Elemental Soft-Cap while still applying any consumed CheckAbsorb residual.
            if (!a_magicItem || a_magicItem->hostileCount < 1) {
                return vanillaMult * absorbResidual;
            }
            if ((a_object && a_object->GetFormType() == RE::FormType::Armor) ||
                a_magicItem->GetFormType() == RE::FormType::Armor) {
                return vanillaMult * absorbResidual;
            }
            if (a_effect && !a_effect->IsHostile() &&
                (!a_effect->baseEffect || !a_effect->baseEffect->IsHostile())) {
                return vanillaMult * absorbResidual;
            }

            float finalMult = vanillaMult;
            if (tuning.elementalSoftCap &&
                vanillaMult < 1.0f &&
                !CoreForms::IsMagicSoftCapExempt(a_magicItem) &&
                !CoreForms::IsMagicSoftCapExempt(target)) {
                finalMult = MagicMath::ComputeElementalSoftCapMult(
                    vanillaMult,
                    tuning.elementalSoftKnee,
                    tuning.elementalHardCap,
                    true);
            }

            return finalMult * absorbResidual;
        }

        static inline REL::Relocation<decltype(thunk)> func;
    };
}

namespace ElementalSoftCap
{
    void InstallHooks()
    {
        REL::Relocation<std::uintptr_t> charMagicVtbl{ RE::VTABLE_Character[4] };
        CheckResistanceHook<8>::func = charMagicVtbl.write_vfunc(0x0A, &CheckResistanceHook<8>::thunk);
        logger::info("Hooks: installed V08 Character::CheckResistance elemental soft-cap hook.");

        REL::Relocation<std::uintptr_t> pcMagicVtbl{ RE::VTABLE_PlayerCharacter[4] };
        CheckResistanceHook<9>::func = pcMagicVtbl.write_vfunc(0x0A, &CheckResistanceHook<9>::thunk);
        logger::info("Hooks: installed V09 PlayerCharacter::CheckResistance elemental soft-cap hook.");
    }
}
