# Calibre - A Combat Overhaul

A unified SKSE combat overhaul for Skyrim SE and AE (`1.5.97`, `1.6.1170`, and `1.7.104`), built with CommonLibSSE-NG.
Ships as a single multi-runtime DLL with a light-flagged plugin (`Calibre.esp`) and live configuration through FLICK or `Data/SKSE/Plugins/Calibre.ini`.

## Features

- **Difficulty & Combat Commitments:** Native pause-menu Difficulty presets (`Standard`, `Hardened`, `Death March`, `Lethal`, and `Custom`), independent follower and summon damage scaling, NPC-vs-NPC isolation, Player Killmove Protection, physical-only Attacks of Opportunity, and movement commitments during swings, bow draws, and spell casts.
- **Critical Hits:** Post-armour landed-damage critical scaling for both player and enemies, smooth diminishing returns above 35% chance toward a 65% cap, Guard-Break and Wind-Up bonuses, armour critical resistance, Precision locational scaling, and optional fire-and-forget spell critical hits (off by default).
- **Stamina & Blocking:** Weight-scaled melee swing and combat jump costs, low-Stamina ("Short-Breath") power attacks (including accurate left-hand weapon cost during single-hand dual-wield power attacks), shield, weapon, and torch block redirection with Guard-Break and Frost-Break feedback, 3-band Composure (Fresh, Composed, Exhausted), Marksmanship Aim Sway, and two opt-in player-only Spell Stamina settings (both off by default: Spell Stamina Cost at 25% of effective Magicka cost, and Stamina Spell Scaling up to +15% magnitude and duration at full Stamina).
- **Continuous Poise & Directional Stagger:** Armour-weighted continuous poise replacing vanilla random micro-staggers, Precision directional stagger with recovery immunity, bash and power-attack wind-up interrupts during stagger immunity, dedicated TrueHUD poise bars, and an optional FOMOD pack of 24 humanoid stagger animations adapted from *Blade and Blunt*.
- **Armour Protection & Gear Progression:** Diminishing-returns physical armour protection with pre-scaling armour penetration, Heavy Plate weapon match-ups, perk-driven Glancing Blows, runtime rebalancing across 17 armour tiers and 23 weapon and ammo archetypes, proportional smithing caps, and live Inventory, Container, and Barter protection readouts.
- **Magic Defence & Timed Ward Spell-Parry:** Consistent percentage Spell Absorption (up to 75%, without self-summon absorption) feeding an Aetherial Reservoir for spell refunds, weapon discharges, and Shout cooldown trims, a 0.35 s Timed Ward Spell-Parry, and combined Magic and Elemental Resistance diminishing returns above 65% up to an 85% cap.
- **Alchemical Toxicity & FLICK HUD:** Separate decaying combat potion load and reserved Decoction capacity scaled automatically from whichever Alchemy perk tree is loaded, Active Effects Overdose status (with no screen or character visual-effect overlay), and a draggable FLICK Toxicity HUD bar with configurable backdrop, vial emblem, label, and Always Show toggles.
- **Group Combat & Stealth Alarm Delay:** Melee and ranged volley attack tickets preventing simultaneous crowd dogpiling, in-memory combat style circling normalisation, and a 1.75 s Stealth Alarm Delay that holds camp-wide alerts while sneaking and alerts nearby enemies immediately on standing up.

## Requirements

- [SKSE64](https://skse.silverlock.org/)
- [Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)
- [Backported Extended ESL Support (BEES)](https://www.nexusmods.com/skyrimspecialedition/mods/106441) (Skyrim 1.5.97 only)
- Official Dawnguard and Dragonborn masters (`Dawnguard.esm`, `Dragonborn.esm`)

Optional integrations:

- [FLICK](https://www.nexusmods.com/skyrimspecialedition/mods/181603) for the 7-page in-game settings menu and Toxicity HUD bar
- [Actor Value Generator](https://www.nexusmods.com/skyrimspecialedition/mods/84743) and [Perk Entry Point Extender](https://www.nexusmods.com/skyrimspecialedition/mods/91192) for perk-driven critical resistance, armour penetration, glancing blows, poise, Aetherial Reservoir, toxicity, and Group Combat attack-slot values
- [Keyword Item Distributor](https://www.nexusmods.com/skyrimspecialedition/mods/55728) for third-party gear and archetype keyword distribution
- [Precision](https://www.nexusmods.com/skyrimspecialedition/mods/72347), [TrueHUD](https://www.nexusmods.com/skyrimspecialedition/mods/62775), [True Directional Movement](https://www.nexusmods.com/skyrimspecialedition/mods/51614), and [Open Animation Replacer](https://www.nexusmods.com/skyrimspecialedition/mods/92109) for locational critical hits, directional stagger, poise bars, target-lock aim-sway pause, and circling animation conditions (via an AVG-compatible OAR condition bridge or forwarding pack)

## Compatibility & Upgrading

- Disable earlier split Calibre packages (`Calibre - Core`, `Critical Overhaul`, `Stamina Overhaul`, `Gear & Lethality Overhaul` / `Armour & Weapon Overhaul`) and overlapping combat plugins (`Blade and Blunt`, `Chocolate Poise - Reforged`, `Spell Absorption Rework`, `Wait Your Turn Redux`, and `ModernStaggerLock.dll` while keeping *Modern Stagger Lock* animation and behaviour files if preferred).
- If using *Scrambled Bugs*, set `"powerAttackStamina": false` in `Data/SKSE/Plugins/ScrambledBugs.json` so low-Stamina power attacks and left-hand dual-wield Stamina costs work cleanly.
- Safe to install mid-save on saves without `Calibre - Core.esp` or earlier split Calibre plugins; start a new game when migrating off an active `Calibre - Core.esp` or split Calibre save.

## Interop API

External SKSE plugins can query Calibre's critical, stamina, poise, armour, difficulty, magic defence, toxicity, and group combat state without linking an import library by including the pure-C11/C++23 header [`include/CalibreAPI.h`](include/CalibreAPI.h) (`CALIBRE_API_VERSION = 2`) and resolving exports from `Calibre.dll` at runtime via `GetModuleHandleW` and `GetProcAddress`.

## Building

Requires Visual Studio 2022 (MSVC C++23 toolset), [CMake](https://cmake.org/) 3.21+, Ninja, [vcpkg](https://github.com/microsoft/vcpkg) with `VCPKG_ROOT` set, and [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) (`ng` branch) with `COMMONLIB_SSE_FOLDER` set.

```powershell
git clone https://github.com/Akryllic/Calibre.git
cd Calibre
cmake --preset release
cmake --build build/release
```

Run from a Visual Studio 2022 `x64 Native Tools Command Prompt`, or run `.\build.bat release configure` to initialise the MSVC environment automatically. Outputs `build/release/Calibre.dll`; plugin assets live under `data/`.

## Credits

- The SKSE team, [CharmedBaryon](https://github.com/CharmedBaryon/CommonLibSSE-NG), [alandtse](https://github.com/alandtse/CommonLibSSE-NG), and the CommonLibSSE-NG contributors
- SimonMagus, Colinswrath, and AugustGal for [Blade and Blunt](https://www.nexusmods.com/skyrimspecialedition/mods/34549) (design inspiration and optional humanoid stagger animations)
- Ershin for [Precision](https://github.com/ersh1/Precision), [TrueHUD](https://www.nexusmods.com/skyrimspecialedition/mods/62775), and [True Directional Movement](https://www.nexusmods.com/skyrimspecialedition/mods/51614)
- NoahBoddie for [Perk Entry Point Extender](https://github.com/NoahBoddie/perk-entry-point-extender) and [Actor Value Generator](https://github.com/NoahBoddie/actor-value-generator)
- powerofthree for [Keyword Item Distributor](https://www.nexusmods.com/skyrimspecialedition/mods/55728)
- Fuzzlesz for [FLICK](https://github.com/Fuzzlesz/FUCK_API)

## License

GPL-3.0. See [LICENSE](LICENSE).
