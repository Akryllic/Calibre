#include "PCH.h"
#include "FlickMenuInternal.h"

#include <atomic>
#include <cmath>
#include <cstdint>

#include <FUCK_API.h>

#include "Mitigation.h"
#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    constexpr ImVec4 COL_GOOD{ 0.212f, 0.561f, 0.447f, 1.0f };
    constexpr ImVec4 COL_STEEL{ 0.459f, 0.620f, 0.784f, 1.0f };
    // Throttles main-thread AddTask preview snapshots so render-thread Draw never dereferences live Actor pointers directly.
    constexpr std::uint64_t PREVIEW_REFRESH_INTERVAL_MS = 500u;

    std::atomic<std::uint64_t> g_lastPreviewMs{ 0 };

    void DrawPlayerPreviewBanner()
    {
        const auto preview = Mitigation::ReadPlayerPreview();
        if (!preview.valid) {
            FUCK::TextColored(COL_STEEL, "%s", "Current Armour: Load a character to inspect live protection");
            return;
        }
        FUCK::TextColored(
            COL_GOOD,
            "Current Armour: %.0f AR -> %.1f%% Protection (Ceiling %.1f%% | Heavy Plate %.0f%%)",
            preview.rawArmourRating,
            preview.effectiveMitigation * 100.0f,
            preview.slotCeiling * 100.0f,
            preview.heavyPlateCoverage * 100.0f);
    }

    class GearPage final : public FUCK::ITool
    {
    public:
        const char* Name() const override { return "Gear & Mitigation"; }
        const char* Group() const override { return "Calibre"; }

        void OnOpen() override
        {
            FlickMenu::Detail::g_settingsDirty.store(true, std::memory_order_release);
            FlickMenu::Detail::QueuePlayerPreviewRefresh();
        }

        void OnClose() override
        {
            FlickMenu::Detail::FlushPendingSlider();
        }

        void Draw() override
        {
            using namespace FlickMenu::Detail;
            if (g_settingsDirty.exchange(false, std::memory_order_acquire)) {
                SyncFromSettings();
            }

            const std::uint64_t nowMs = Util::NowMs();
            if (nowMs - g_lastPreviewMs.load(std::memory_order_acquire) >= PREVIEW_REFRESH_INTERVAL_MS) {
                g_lastPreviewMs.store(nowMs, std::memory_order_release);
                QueuePlayerPreviewRefresh();
            }

            DrawPlayerPreviewBanner();

            FUCK::BeginDisabled(!g_ui.enabled);
            ToggleWidget(
                "Enable Gear Progression & Physical Protection",
                &g_ui.gearMitigationEnabled,
                "GearMitigation",
                "Enabled",
                "Enables diminishing-returns armor protection, Heavy Plate weapon matchups, tier-balanced gear progression, smithing balance, and inventory protection readouts.",
                true);

            FUCK::BeginDisabled(!g_ui.gearMitigationEnabled);

            if (FUCK::CollapsingHeader("Protection Ceilings")) {
                SliderPctWidget("Heavy Armour Ceiling", &g_ui.heavyArmourCeiling, "GearMitigation", "HeavyArmourCeiling",
                    10, 90, 1, "Maximum physical protection approached by a full 4-piece Heavy Armor set.", false);
                SliderPctWidget("Light Armour Ceiling", &g_ui.lightArmourCeiling, "GearMitigation", "LightArmourCeiling",
                    10, static_cast<int>(std::lround(g_ui.heavyArmourCeiling * 100.0f)), 1,
                    "Maximum physical protection approached by a full 4-piece Light Armor set.", false);
                SliderPctWidget("Cloth & Flesh Ceiling", &g_ui.clothFleshCeiling, "GearMitigation", "ClothFleshCeiling",
                    5, static_cast<int>(std::lround(g_ui.lightArmourCeiling * 100.0f)), 1,
                    "Maximum physical protection approached by robes and Flesh spells.", false);
                SliderPctWidget("Creature Carapace Ceiling", &g_ui.creatureCarapaceCeiling, "GearMitigation", "CreatureCarapaceCeiling",
                    10, 90, 1, "Maximum physical protection for naturally armored creatures wearing no humanoid armor.", false);
                SliderPctWidget("Heavy Shield Ceiling Bonus", &g_ui.heavyShieldCeilingBonus, "GearMitigation", "HeavyShieldCeilingBonus",
                    0, 25, 1, "Extra protection ceiling granted by a Heavy Shield for light, cloth, or mixed outfits (up to the Heavy Armor ceiling).", false);
                SliderPctWidget("Light Shield Ceiling Bonus", &g_ui.lightShieldCeilingBonus, "GearMitigation", "LightShieldCeilingBonus",
                    0, 25, 1, "Extra protection ceiling granted by a Light Shield for light, cloth, or mixed outfits (up to the Heavy Armor ceiling).", false);
            }

            if (FUCK::CollapsingHeader("Heavy Plate Matchups")) {
                ToggleWidget("Physical Matchups vs Heavy Plate", &g_ui.physicalMatchups, "GearMitigation", "PhysicalMatchups",
                    "Scales incoming physical weapon and projectile damage against worn Heavy Plate coverage.", true);
                SliderPctWidget("Slash vs Heavy Plate", &g_ui.slashVsHeavyPlateMult, "GearMitigation", "SlashVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for swords, daggers, greatswords, katanas, and rapiers.", false);
                SliderPctWidget("Bow Arrows vs Heavy Plate", &g_ui.bowPierceVsHeavyPlateMult, "GearMitigation", "BowPierceVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for bow arrows.", false);
                SliderPctWidget("Axes & Polearms vs Heavy Plate", &g_ui.hybridVsHeavyPlateMult, "GearMitigation", "HybridVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for war axes, battleaxes, spears, pikes, and halberds.", false);
                SliderPctWidget("Blunt & War Picks vs Heavy Plate", &g_ui.bluntVsHeavyPlateMult, "GearMitigation", "BluntVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for maces, warhammers, quarterstaves, and war picks.", false);
                SliderPctWidget("Unarmed vs Heavy Plate", &g_ui.unarmedVsHeavyPlateMult, "GearMitigation", "UnarmedVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for unarmed strikes and cestus weapons.", false);
                SliderPctWidget("Crossbow Bolts vs Heavy Plate", &g_ui.crossbowBoltVsHeavyPlateMult, "GearMitigation", "CrossbowBoltVsHeavyPlateMult",
                    25, 200, 5, "Full Heavy Plate multiplier for crossbow bolts.", false);
            }

            if (FUCK::CollapsingHeader("Gear Progression & Smithing")) {
                bool tierProgressionOn =
                    g_ui.armourRepricing || g_ui.weaponRepricing || g_ui.ammoRepricing ||
                    g_ui.repriceWeights || g_ui.repriceGoldValues;
                if (FUCK::Checkbox("Balanced Gear Tier Progression", &tierProgressionOn)) {
                    const auto guard = Settings::Lock();
                    FlushPendingSlider(false);
                    const float val = tierProgressionOn ? 1.0f : 0.0f;
                    Settings::SaveSetting("GearMitigation", "ArmourRepricing", val);
                    Settings::SaveSetting("GearMitigation", "WeaponRepricing", val);
                    Settings::SaveSetting("GearMitigation", "AmmoRepricing", val);
                    Settings::SaveSetting("GearMitigation", "RepriceWeights", val);
                    Settings::SaveSetting("GearMitigation", "RepriceGoldValues", val);
                    SyncFromSettings();
                    Settings::QueueMainThreadApply();
                    logger::info("FlickMenu: Balanced Gear Tier Progression = {}", tierProgressionOn ? 1 : 0);
                }
                FUCK::SetTooltip(
                    "Rebalances playable armor, weapons, arrows, bolts, weights, and gold values onto consistent material tiers (toggling updates all five repricing settings in Calibre.ini together).");
                ToggleWidget("Armour Temper Compression", &g_ui.armourTemperCompression, "GearMitigation", "ArmourTemperCompression",
                    "Compresses Workbench armor smithing into proportional percentage gains up to a maximum cap.");
                ToggleWidget("Weapon Temper Compression", &g_ui.weaponTemperCompression, "GearMitigation", "WeaponTemperCompression",
                    "Compresses Grindstone weapon smithing into proportional percentage gains up to a maximum cap.");
                SliderPctWidget("Armour Maximum Smithing Cap", &g_ui.armourOverTemperAsymptote, "GearMitigation", "ArmourOverTemperAsymptote",
                    0, 150, 2, "Maximum total smithing bonus reachable at extreme crafting skill above Legendary.", false);
                SliderPctWidget("Weapon Maximum Smithing Cap", &g_ui.weaponOverTemperAsymptote, "GearMitigation", "WeaponOverTemperAsymptote",
                    0, 150, 2, "Maximum total smithing bonus reachable at extreme crafting skill above Legendary.", false);
            }

            FUCK::EndDisabled();
            FUCK::EndDisabled();
        }
    };

    GearPage g_gearPage;
}

namespace FlickMenu::Detail
{
    FUCK::ITool* GetGearPage() noexcept
    {
        return &g_gearPage;
    }
}
