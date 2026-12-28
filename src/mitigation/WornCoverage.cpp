#include "PCH.h"
#include "MitigationInternal.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>

#include "CoreForms.h"
#include "GearClassifier.h"
#include "Util.h"

namespace
{
    constexpr std::size_t MAX_INVENTORY_STEPS = 1024u;

    struct NormalizedWeights
    {
        float cuirass{ 0.45f };
        float helmet{ 0.20f };
        float gauntlets{ 0.175f };
        float boots{ 0.175f };
    };

    [[nodiscard]] NormalizedWeights NormalizeSlotWeights(const Settings::RuntimeTuning& a_tuning) noexcept
    {
        const float c = std::max(0.01f, a_tuning.slotWeightCuirass);
        const float h = std::max(0.01f, a_tuning.slotWeightHelmet);
        const float g = std::max(0.01f, a_tuning.slotWeightGauntlets);
        const float b = std::max(0.01f, a_tuning.slotWeightBoots);
        const float sum = c + h + g + b;
        if (!std::isfinite(sum) || sum <= 1e-4f) {
            return {};
        }
        return { c / sum, h / sum, g / sum, b / sum };
    }

    // Lock-free per-thread SplitMix64 generator invoked only when Calibre_GlancingChance > 0.
    [[nodiscard]] float NextGlancingRollPct() noexcept
    {
        thread_local std::uint64_t state = static_cast<std::uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count()) ^
            0x9E3779B97F4A7C15ULL;

        std::uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
        z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27u)) * 0x94D049BB133111EBULL;
        z ^= (z >> 31u);

        const float unit = static_cast<float>(z >> 40u) * (1.0f / 16777216.0f);
        return unit * 100.0f;
    }
}

namespace Mitigation::Detail
{
    // Walks BipedAnim fixed slots first with zero heap allocations, skipping non-playable race skins (CommonLibSSE-NG/include/RE/B/BipedAnim.h:47).
    WornCoverage InspectWornCoverage(
        RE::Actor* a_actor,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        WornCoverage out{};
        const auto weights = NormalizeSlotWeights(a_tuning);
        out.slotCeiling = a_tuning.clothFleshCeiling;
        if (!a_actor) {
            return out;
        }

        // 0 = none/cloth, 1 = light, 2 = heavy across {cuirass, helmet, gauntlets, boots}.
        std::array<std::uint8_t, 4> bodyClass{ 0, 0, 0, 0 };
        std::uint8_t shieldClass = 0;
        std::uint32_t bipedPieces = 0;
        std::array<const RE::TESObjectARMO*, RE::BIPED_OBJECTS::kTotal> seenPieces{};
        std::size_t seenCount = 0u;
        bool suppressExposure = CoreForms::SuppressesExposure(a_actor);
        const RE::TESObjectARMO* actorSkin = a_actor->GetSkin();

        auto recordPiece = [&](const RE::TESObjectARMO* a_armo) noexcept {
            if (!a_armo || a_armo == actorSkin || !a_armo->GetPlayable()) {
                return;
            }
            if ((a_armo->formFlags & (RE::TESObjectARMO::RecordFlags::kDeleted |
                                      RE::TESObjectARMO::RecordFlags::kIgnored |
                                      RE::TESObjectARMO::RecordFlags::kNonPlayable)) != 0u) {
                return;
            }
            if (CoreForms::SuppressesExposure(a_armo)) {
                suppressExposure = true;
            }
            const std::uint32_t mask = static_cast<std::uint32_t>(a_armo->GetSlotMask().underlying());
            if (mask == 0u) {
                return;
            }

            bool seenBefore = false;
            for (std::size_t i = 0u; i < seenCount; ++i) {
                if (seenPieces[i] == a_armo) {
                    seenBefore = true;
                    break;
                }
            }
            if (!seenBefore) {
                if (seenCount < seenPieces.size()) {
                    seenPieces[seenCount++] = a_armo;
                }
                if ((mask & (1u << 9)) == 0u && std::isfinite(a_armo->weight) && a_armo->weight > 0.0f) {
                    out.wornArmorWeight += a_armo->weight;
                }
            }

            ++bipedPieces;
            std::uint8_t cls = a_armo->IsHeavyArmor() ? 2u : (a_armo->IsLightArmor() ? 1u : 0u);
            if (CoreForms::CountsAsHeavyPlate(a_armo)) {
                cls = 2u;
            }
            if ((mask & (1u << 9)) != 0u) {
                shieldClass = std::max(shieldClass, cls);
            }
            if ((mask & (1u << 2)) != 0u) {
                bodyClass[0] = std::max(bodyClass[0], cls);
            }
            if ((mask & ((1u << 0) | (1u << 1) | (1u << 12))) != 0u) {
                bodyClass[1] = std::max(bodyClass[1], cls);
            }
            if ((mask & ((1u << 3) | (1u << 4))) != 0u) {
                bodyClass[2] = std::max(bodyClass[2], cls);
            }
            if ((mask & ((1u << 7) | (1u << 8))) != 0u) {
                bodyClass[3] = std::max(bodyClass[3], cls);
            }
        };

        if (const auto& biped = a_actor->GetActorRuntimeData().biped) {
            for (std::size_t slot = 0; slot < RE::BIPED_OBJECTS::kTotal; ++slot) {
                if (const auto* item = biped->objects[slot].item) {
                    recordPiece(item->As<RE::TESObjectARMO>());
                }
            }
        } else if (auto* changes = a_actor->GetInventoryChanges(true); changes && changes->entryList) {
            std::size_t steps = 0;
            for (const auto* entry : *changes->entryList) {
                if (++steps > MAX_INVENTORY_STEPS) {
                    break;
                }
                if (!entry || !entry->object || !entry->IsWorn()) {
                    continue;
                }
                recordPiece(entry->object->As<RE::TESObjectARMO>());
            }
        }

        out.wornArmourPieces = bipedPieces;
        out.suppressExposure = suppressExposure;
        const bool humanoid = GearClassifier::IsHumanoidNpcOrPlayer(a_actor);
        const bool isPlateConstruct =
            CoreForms::IsConstructPlate(a_actor) ||
            CoreForms::CountsAsHeavyPlate(a_actor) ||
            (a_tuning.automatonHeavyPlate && GearClassifier::IsDwarvenAutomaton(a_actor));

        // Non-humanoid creatures with natural base AR or Core carapace keyword use the Creature Carapace ceiling.
        if (CoreForms::CountsAsCarapace(a_actor) ||
            (!humanoid && bipedPieces == 0u &&
             Util::GetBaseActorValueSafe(a_actor, RE::ActorValue::kDamageResist) > 0.0f)) {
            out.slotCeiling = a_tuning.creatureCarapaceCeiling;
            out.heavyPlateCoverage = isPlateConstruct ? 1.0f : 0.0f;
            out.lightCoverage = 0.0f;
            out.missingArmourWeight = 0.0f;
            out.allFourCloth = false;
            return out;
        }

        const std::array<float, 4> slotW = { weights.cuirass, weights.helmet, weights.gauntlets, weights.boots };
        float weightedCeiling = 0.0f;
        float heavyCoverage = 0.0f;
        float lightCoverage = 0.0f;
        float missingWeight = 0.0f;
        bool allCloth = true;

        for (std::size_t i = 0; i < 4u; ++i) {
            if (bodyClass[i] == 2u) {
                weightedCeiling += slotW[i] * a_tuning.heavyArmourCeiling;
                heavyCoverage += slotW[i];
                allCloth = false;
            } else if (bodyClass[i] == 1u) {
                weightedCeiling += slotW[i] * a_tuning.lightArmourCeiling;
                lightCoverage += slotW[i];
                allCloth = false;
            } else {
                weightedCeiling += slotW[i] * a_tuning.clothFleshCeiling;
                missingWeight += slotW[i];
            }
        }

        float shieldBonus = 0.0f;
        if (shieldClass == 2u) {
            shieldBonus = a_tuning.heavyShieldCeilingBonus;
        } else if (shieldClass == 1u) {
            shieldBonus = a_tuning.lightShieldCeilingBonus;
        }

        if (isPlateConstruct) {
            heavyCoverage = 1.0f;
        }

        out.slotCeiling = std::min(a_tuning.heavyArmourCeiling, weightedCeiling + shieldBonus);
        out.heavyPlateCoverage = std::clamp(heavyCoverage, 0.0f, 1.0f);
        out.lightCoverage = std::clamp(lightCoverage, 0.0f, 1.0f);
        out.missingArmourWeight = std::clamp(missingWeight, 0.0f, 1.0f);
        out.allFourCloth = allCloth;
        return out;
    }

    float ComputeExposedSlotMultiplier(
        RE::Actor* a_actor,
        float a_rawAR,
        const WornCoverage& a_cov,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.enabled || !a_tuning.exposedSlotPenalty || a_cov.suppressExposure ||
            a_tuning.exposedSlotMaxPenalty <= 0.0f || a_cov.missingArmourWeight <= 0.0f) {
            return 1.0f;
        }
        if (!GearClassifier::IsHumanoidNpcOrPlayer(a_actor)) {
            return 1.0f;
        }
        if (a_tuning.fleshCoversExposedSlots && a_cov.allFourCloth && a_rawAR >= a_tuning.fleshSpellArmourThreshold) {
            return 1.0f;
        }
        const float avgMult = CoreForms::EvalExposurePenaltyMult(a_actor);
        return 1.0f + std::max(0.0f, a_tuning.exposedSlotMaxPenalty * a_cov.missingArmourWeight * avgMult);
    }

    float PlateMultiplierForProfile(
        CalibreGLDamageProfile a_profile,
        float a_heavyCoverage,
        const Settings::RuntimeTuning& a_tuning) noexcept
    {
        if (!a_tuning.physicalMatchups || a_heavyCoverage <= 0.0f) {
            return 1.0f;
        }
        float fullPlateMult = a_tuning.hybridVsHeavyPlateMult;
        switch (a_profile) {
        case kCalibreGLProfile_Slash: fullPlateMult = a_tuning.slashVsHeavyPlateMult; break;
        case kCalibreGLProfile_BowPierce: fullPlateMult = a_tuning.bowPierceVsHeavyPlateMult; break;
        case kCalibreGLProfile_Blunt: fullPlateMult = a_tuning.bluntVsHeavyPlateMult; break;
        case kCalibreGLProfile_Unarmed: fullPlateMult = a_tuning.unarmedVsHeavyPlateMult; break;
        case kCalibreGLProfile_CrossbowBolt: fullPlateMult = a_tuning.crossbowBoltVsHeavyPlateMult; break;
        default: break;
        }
        const float intensity = std::isfinite(a_tuning.matchupIntensity)
                                    ? std::clamp(a_tuning.matchupIntensity, 0.0f, 2.0f)
                                    : 1.0f;
        const float scaledFullPlate = (fullPlateMult - 1.0f) * intensity + 1.0f;
        return std::max(0.05f, 1.0f + a_heavyCoverage * (scaledFullPlate - 1.0f));
    }

    float ComputeGlancingDamageMult(float a_strengthPct) noexcept
    {
        const float bonus = std::isfinite(a_strengthPct) ? a_strengthPct : 0.0f;
        const float reductionPct = std::clamp(50.0f + bonus, 0.0f, 75.0f);
        return 1.0f - reductionPct * 0.01f;
    }

    float EvaluateGlancingMultiplier(const RE::Actor* a_target) noexcept
    {
        const float chancePct = CoreForms::GetGlancingChancePct(a_target);
        if (chancePct <= 0.0f) {
            return 1.0f;
        }
        if (chancePct < 100.0f && NextGlancingRollPct() >= chancePct) {
            return 1.0f;
        }
        return ComputeGlancingDamageMult(CoreForms::GetGlancingStrengthPct(a_target));
    }
}
