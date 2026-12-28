#pragma once

#include <stdint.h>

#if defined(__cplusplus)
namespace RE
{
    class Actor;
    class TESForm;
}
typedef RE::Actor* CalibreActorPtr;
typedef RE::TESForm* CalibreFormPtr;
typedef RE::Actor* CalibreStaminaActorPtr;
typedef RE::Actor* CalibreGLActorPtr;
typedef RE::TESForm* CalibreGLFormPtr;
#    define CALIBRE_NOEXCEPT noexcept
#    define CALIBRE_STAMINA_NOEXCEPT noexcept
#    define CALIBRE_GL_NOEXCEPT noexcept
#else
#    include <stdbool.h>
typedef struct CalibreOpaqueActor* CalibreActorPtr;
typedef struct CalibreOpaqueForm* CalibreFormPtr;
typedef CalibreActorPtr CalibreStaminaActorPtr;
typedef CalibreActorPtr CalibreGLActorPtr;
typedef CalibreFormPtr CalibreGLFormPtr;
#    define CALIBRE_NOEXCEPT
#    define CALIBRE_STAMINA_NOEXCEPT
#    define CALIBRE_GL_NOEXCEPT
#endif

#if defined(CALIBRE_API_EXPORTS) || defined(CALIBRE_STAMINA_API_EXPORTS) || defined(CALIBRE_GL_API_EXPORTS)
#    if defined(__cplusplus)
#        define CALIBRE_API extern "C" __declspec(dllexport)
#    else
#        define CALIBRE_API __declspec(dllexport)
#    endif
#else
#    if defined(__cplusplus)
#        define CALIBRE_API extern "C"
#    else
#        define CALIBRE_API
#    endif
#endif

#define CALIBRE_STAMINA_API CALIBRE_API
#define CALIBRE_GL_API CALIBRE_API

// Drop-in pure-C11 and C++23 C-ABI header for Calibre.dll with zero link-time coupling.
// Consumers resolve exports at runtime via GetModuleHandleW(L"Calibre.dll") and GetProcAddress.
#if defined(__cplusplus)
inline constexpr uint32_t CALIBRE_API_VERSION = 2u;
inline constexpr uint32_t CALIBRE_API_MAX_LISTENERS = 8u;
inline constexpr uint32_t CALIBRE_STAMINA_API_VERSION = 1u;
inline constexpr uint32_t CALIBRE_STAMINA_API_MAX_LISTENERS = 8u;
inline constexpr uint32_t CALIBRE_GL_API_VERSION = 1u;
#else
#    define CALIBRE_API_VERSION 2u
#    define CALIBRE_API_MAX_LISTENERS 8u
#    define CALIBRE_STAMINA_API_VERSION 1u
#    define CALIBRE_STAMINA_API_MAX_LISTENERS 8u
#    define CALIBRE_GL_API_VERSION 1u
#endif

typedef int32_t CalibreApiResult;
typedef int32_t CalibreStaminaApiResult;
typedef int32_t CalibreGLApiResult;
enum
{
    kCalibreApi_OK = 0,
    kCalibreApi_VersionMismatch = 1,
    kCalibreApi_InvalidArg = 2,
    kCalibreApi_AlreadyRegistered = 3,
    kCalibreApi_TableFull = 4,

    kCalibreStaminaApi_OK = 0,
    kCalibreStaminaApi_VersionMismatch = 1,
    kCalibreStaminaApi_InvalidArg = 2,
    kCalibreStaminaApi_AlreadyRegistered = 3,
    kCalibreStaminaApi_TableFull = 4,

    kCalibreGLApi_OK = 0,
    kCalibreGLApi_VersionMismatch = 1,
    kCalibreGLApi_InvalidArg = 2
};

// Matches Locational::Part numeric values one-for-one.
typedef uint8_t CalibreHitPart;
enum
{
    kCalibreHitPart_Unknown = 0,
    kCalibreHitPart_Head = 1,
    kCalibreHitPart_Torso = 2,
    kCalibreHitPart_Limb = 3
};

typedef uint8_t CalibreComposureBand;
enum
{
    kCalibreComposure_Exhausted = 0,
    kCalibreComposure_Composed = 1,
    kCalibreComposure_Fresh = 2
};

typedef uint8_t CalibrePostureEventKind;
enum
{
    kCalibrePostureEvent_GuardBreak = 0,
    kCalibrePostureEvent_FrostBreak = 1,
    kCalibrePostureEvent_WindUpInterrupt = 2,
    kCalibrePostureEvent_PoiseImmunityStart = 3,
    kCalibrePostureEvent_PoiseBreak = 4
};

typedef uint8_t CalibreGLDamageProfile;
enum
{
    kCalibreGLProfile_Hybrid = 0,
    kCalibreGLProfile_Slash = 1,
    kCalibreGLProfile_BowPierce = 2,
    kCalibreGLProfile_Blunt = 3,
    kCalibreGLProfile_Unarmed = 4,
    kCalibreGLProfile_CrossbowBolt = 5
};

typedef uint8_t CalibreGLDifficultyPreset;
enum
{
    kCalibreGLPreset_Custom = 0,
    kCalibreGLPreset_Standard = 1,
    kCalibreGLPreset_Hardened = 2,
    kCalibreGLPreset_DeathMarch = 3,
    kCalibreGLPreset_Lethal = 4
};

// Mutable pre-roll modifier block passed on the active combat or spell-evaluation thread before Calibre rolls.
// Pointers borrow engine forms for the synchronous duration of the callback only and must never be retained.
// Multiple listeners compose in registration order: additive fields sum, multipliers chain, and booleans OR together.
typedef struct CalibrePreCritContext
{
    uint32_t apiVersion;
    uint8_t hitPart;
    bool isMagic;
    bool allowSpellCritOverride;
    bool forceCrit;
    CalibreActorPtr attacker;
    CalibreActorPtr target;
    CalibreFormPtr sourceForm;
    float addFlatChancePct;
    float mulCritDamage;
    float addArmorBypassShare;
    float mulIncomingCritResist;
} CalibrePreCritContext;

// Read-only notification block passed on the active hit thread immediately after a Calibre critical lands.
// Pointers borrow engine forms for the synchronous duration of the callback only and must never be retained.
typedef struct CalibrePostCritEvent
{
    uint32_t apiVersion;
    uint8_t hitPart;
    bool isMagic;
    uint16_t reserved;
    CalibreActorPtr attacker;
    CalibreActorPtr target;
    CalibreFormPtr sourceForm;
    float landedDamageBeforeCrit;
    float addedCritDamage;
} CalibrePostCritEvent;

// Read-only snapshot of an actor's live critical figures for UI cards; caller owns destination storage.
typedef struct CalibreActorCritStats
{
    uint32_t apiVersion;
    bool critSystemEnabled;
    bool spellCritsEnabled;
    uint16_t reserved;
    float effectiveCritChancePct;
    float effectiveCritDamageShare;
    float incomingCritResistMult;
    float effectiveSpellCritChancePct;
    float effectiveSpellCritDamageShare;
    uint32_t reservedTail;
} CalibreActorCritStats;

// Read-only snapshot of an actor's live stamina, composure, punish-window, and poise-recovery state.
typedef struct CalibreActorStaminaState
{
    uint32_t apiVersion;
    bool systemActive;
    uint8_t composureBand;
    bool regenPausedByAction;
    bool poiseImmune;
    bool punishWindowActive;
    uint8_t currentStaggerChain;
    uint8_t maxStaggerChain;
    uint8_t reserved;
    float poiseRemainingSec;
    float punishRemainingSec;
    float effectiveCombatRegenMult;
    float currentPoise;
    float maxPoise;
} CalibreActorStaminaState;

// Read-only event block dispatched synchronously on the combat or magic thread when a posture transition occurs.
// Pointers borrow engine actors for the synchronous duration of the callback only and must never be retained.
typedef struct CalibrePostureEvent
{
    uint32_t apiVersion;
    uint8_t kind;
    uint8_t reserved8;
    uint16_t reserved16;
    CalibreStaminaActorPtr target;
    CalibreStaminaActorPtr aggressor;
    float windowDurationSec;
    float magnitude;
} CalibrePostureEvent;

// Read-only snapshot of an actor's live physical mitigation, slot-weighted ceiling, and Heavy Plate coverage.
typedef struct CalibreActorArmourStats
{
    uint32_t apiVersion;
    bool systemActive;
    bool hyperbolicActive;
    uint16_t reserved16;
    float rawArmourRating;
    float slotCeiling;
    float effectiveMitigation;
    float heavyPlateCoverage;
    float exposedSlotMultiplier;
    uint32_t reservedTail;
} CalibreActorArmourStats;

// Read-only snapshot of the active Difficulty preset and combat lethality multipliers.
typedef struct CalibreDifficultyState
{
    uint32_t apiVersion;
    bool difficultyActive;
    uint8_t activePreset;
    uint16_t reserved16;
    float damageDealtMult;
    float damageTakenMult;
    float weaponDamageMult;
    float ammoDamageMult;
    float companionDamageMult;
    float rangedLethalityMult;
} CalibreDifficultyState;

// Read-only snapshot of an actor's live spell absorption, Aetherial Reservoir, and Ward Spell-Parry state.
typedef struct CalibreMagicDefenseState
{
    uint32_t apiVersion;
    bool magicDefenseActive;
    bool wardParryWindowActive;
    bool elementalSoftCapActive;
    uint8_t reserved8;
    float reservoirCurrent;
    float reservoirCap;
    float effectiveAbsorbFrac;
    uint32_t reservedTail[3];
} CalibreMagicDefenseState;

// Read-only snapshot of the player's live Alchemical Toxicity, Decoction reservation, and Alchemy perk scaling state.
typedef struct CalibreToxicityState
{
    uint32_t apiVersion;
    bool toxicityActive;
    bool overdoseActive;
    uint16_t reserved16;
    float decayingToxicity;
    float reservedToxicity;
    float effectiveSafeThreshold;
    float effectiveMaxToxicity;
    float alchemyPerkRatio;
    uint32_t reservedTail;
} CalibreToxicityState;

// Read-only snapshot of an actor's live Group Combat ticket state, combat ring, and Stealth Alarm Delay timer.
typedef struct CalibreGroupCombatState
{
    uint32_t apiVersion;
    bool groupCombatActive;
    uint8_t ringState;
    bool hasMeleeTicket;
    bool hasAimTicket;
    bool hasRangeTicket;
    uint8_t reservedPad[3];
    float gagOrderPendingSec;
    int32_t activeMeleePoolUsed;
    uint32_t reservedTail[3];
} CalibreGroupCombatState;

// Read-only snapshot of an actor's live continuous poise pool, hyperarmor state, and last directional stagger.
typedef struct CalibrePoiseState
{
    uint32_t apiVersion;
    bool poiseActive;
    bool poiseBroken;
    bool hyperArmorActive;
    uint8_t lastStaggerTier;
    float currentPoise;
    float maxPoise;
    float regenDelayRemainingSec;
    float breakImmunityRemainingSec;
    float lastStaggerDirection;
    uint32_t reservedTail;
} CalibrePoiseState;

#if defined(__cplusplus)
static_assert(sizeof(CalibrePreCritContext) == 0x30);
static_assert(sizeof(CalibrePostCritEvent) == 0x28);
static_assert(sizeof(CalibreActorCritStats) == 0x20);
static_assert(sizeof(CalibreActorStaminaState) == 0x20);
static_assert(sizeof(CalibrePostureEvent) == 0x20);
static_assert(sizeof(CalibreActorArmourStats) == 0x20);
static_assert(sizeof(CalibreDifficultyState) == 0x20);
static_assert(sizeof(CalibreMagicDefenseState) == 0x20);
static_assert(sizeof(CalibreToxicityState) == 0x20);
static_assert(sizeof(CalibreGroupCombatState) == 0x20);
static_assert(sizeof(CalibrePoiseState) == 0x20);
#else
_Static_assert(sizeof(CalibrePreCritContext) == 0x30, "CalibrePreCritContext must be 0x30 bytes");
_Static_assert(sizeof(CalibrePostCritEvent) == 0x28, "CalibrePostCritEvent must be 0x28 bytes");
_Static_assert(sizeof(CalibreActorCritStats) == 0x20, "CalibreActorCritStats must be 0x20 bytes");
_Static_assert(sizeof(CalibreActorStaminaState) == 0x20, "CalibreActorStaminaState must be 0x20 bytes");
_Static_assert(sizeof(CalibrePostureEvent) == 0x20, "CalibrePostureEvent must be 0x20 bytes");
_Static_assert(sizeof(CalibreActorArmourStats) == 0x20, "CalibreActorArmourStats must be 0x20 bytes");
_Static_assert(sizeof(CalibreDifficultyState) == 0x20, "CalibreDifficultyState must be 0x20 bytes");
_Static_assert(sizeof(CalibreMagicDefenseState) == 0x20, "CalibreMagicDefenseState must be 0x20 bytes");
_Static_assert(sizeof(CalibreToxicityState) == 0x20, "CalibreToxicityState must be 0x20 bytes");
_Static_assert(sizeof(CalibreGroupCombatState) == 0x20, "CalibreGroupCombatState must be 0x20 bytes");
_Static_assert(sizeof(CalibrePoiseState) == 0x20, "CalibrePoiseState must be 0x20 bytes");
#endif

typedef void(__cdecl* CalibrePreCritCallback)(CalibrePreCritContext* a_context);
typedef void(__cdecl* CalibrePostCritCallback)(const CalibrePostCritEvent* a_event);
typedef void(__cdecl* CalibrePostureEventCallback)(const CalibrePostureEvent* a_event);

// Registers a lock-free pre-crit modifier callback (capacity CALIBRE_API_MAX_LISTENERS, never unregistered).
// Call during SKSE kPostLoad or kDataLoaded; accepts apiVersion 1u or 2u; null callback returns kCalibreApi_InvalidArg.
CALIBRE_API CalibreApiResult __cdecl Calibre_RegisterPreCritModifier(
    uint32_t a_apiVersion,
    CalibrePreCritCallback a_callback) CALIBRE_NOEXCEPT;

// Registers a lock-free post-crit listener invoked synchronously on the hit thread right after a Calibre critical lands.
// Call during SKSE kPostLoad or kDataLoaded; accepts apiVersion 1u or 2u; null callback returns kCalibreApi_InvalidArg.
CALIBRE_API CalibreApiResult __cdecl Calibre_RegisterPostCritCallback(
    uint32_t a_apiVersion,
    CalibrePostCritCallback a_callback) CALIBRE_NOEXCEPT;

// Snapshots an actor's live equipped weapon/unarmed critical chance, critical damage share, incoming resistance, and spell-crit settings.
// Evaluates Skyrim perk entry points and must be invoked on the main game thread; accepts apiVersion 1u or 2u.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryActorCritStats(
    uint32_t a_apiVersion,
    CalibreActorPtr a_actor,
    CalibreActorCritStats* a_outStats) CALIBRE_NOEXCEPT;

// Queries an actor's live composure band, regen pause state, active punish window, and poise-chain status.
// Lock-free and safe on the main game thread; accepts apiVersion 1u or 2u; null arguments return kCalibreStaminaApi_InvalidArg.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_QueryActorState(
    uint32_t a_apiVersion,
    CalibreStaminaActorPtr a_actor,
    CalibreActorStaminaState* a_outState) CALIBRE_STAMINA_NOEXCEPT;

// Registers a lock-free posture event listener (capacity CALIBRE_STAMINA_API_MAX_LISTENERS, never unregistered).
// Call during SKSE kPostLoad or kDataLoaded; accepts apiVersion 1u or 2u; null callback returns kCalibreStaminaApi_InvalidArg.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_RegisterPostureCallback(
    uint32_t a_apiVersion,
    CalibrePostureEventCallback a_callback) CALIBRE_STAMINA_NOEXCEPT;

// Grants or refreshes a temporary stagger-immunity poise window on a_actor for cross-mod abilities.
// Passing a_durationSec <= 0.0f or null a_actor returns kCalibreStaminaApi_InvalidArg; accepts apiVersion 1u or 2u.
CALIBRE_STAMINA_API CalibreStaminaApiResult __cdecl CalibreStamina_GrantPoiseImmunity(
    uint32_t a_apiVersion,
    CalibreStaminaActorPtr a_actor,
    float a_durationSec) CALIBRE_STAMINA_NOEXCEPT;

// Queries an actor's live raw Armor Rating, slot-weighted ceiling, effective hyperbolic mitigation, and Heavy Plate coverage.
// Must be called on the main game thread; accepts apiVersion 1u or 2u; null arguments return kCalibreGLApi_InvalidArg.
CALIBRE_GL_API CalibreGLApiResult __cdecl CalibreGL_QueryActorArmourStats(
    uint32_t a_apiVersion,
    CalibreGLActorPtr a_actor,
    CalibreActorArmourStats* a_outStats) CALIBRE_GL_NOEXCEPT;

// Queries the active Difficulty preset and lethality multipliers; lock-free and safe from any thread; accepts apiVersion 1u or 2u.
CALIBRE_GL_API CalibreGLApiResult __cdecl CalibreGL_QueryDifficultyState(
    uint32_t a_apiVersion,
    CalibreDifficultyState* a_outState) CALIBRE_GL_NOEXCEPT;

// Classifies a TESObjectWEAP or TESAmmo form into its physical matchup profile against Heavy Plate.
// Must be called after SKSE kDataLoaded on a non-null TESObjectWEAP or TESAmmo pointer; accepts apiVersion 1u or 2u.
CALIBRE_GL_API CalibreGLApiResult __cdecl CalibreGL_ClassifyDamageProfile(
    uint32_t a_apiVersion,
    CalibreGLFormPtr a_form,
    uint8_t* a_outProfile) CALIBRE_GL_NOEXCEPT;

// Queries an actor's live spell absorption, Aetherial Reservoir, and Ward Spell-Parry state; must be called on the main game thread.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryMagicDefenseState(
    uint32_t a_apiVersion, CalibreActorPtr a_actor, CalibreMagicDefenseState* a_outState) CALIBRE_NOEXCEPT;

// Queries the player's live Alchemical Toxicity and Decoction reservation state; lock-free and safe from any thread.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryPlayerToxicityState(
    uint32_t a_apiVersion, CalibreToxicityState* a_outState) CALIBRE_NOEXCEPT;

// Queries an actor's live Group Combat ticket state, combat ring, and Stealth Alarm Delay timer; lock-free on the main game thread.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryGroupCombatState(
    uint32_t a_apiVersion, CalibreActorPtr a_actor, CalibreGroupCombatState* a_outState) CALIBRE_NOEXCEPT;

// Queries an actor's live continuous poise pool, hyperarmor state, and last directional stagger; lock-free and safe from any thread.
CALIBRE_API CalibreApiResult __cdecl Calibre_QueryActorPoiseState(
    uint32_t a_apiVersion, CalibreActorPtr a_actor, CalibrePoiseState* a_outState) CALIBRE_NOEXCEPT;

// Applies cross-mod continuous poise damage on the main or combat thread; returns kCalibreApi_InvalidArg on null target or non-positive damage.
CALIBRE_API CalibreApiResult __cdecl Calibre_DamageActorPoise(
    uint32_t a_apiVersion, CalibreActorPtr a_target, CalibreActorPtr a_aggressor, float a_poiseDamage, bool a_allowStagger) CALIBRE_NOEXCEPT;

// Applies a named Difficulty preset (Standard..Lethal, 1..4), saves Calibre.ini, and queues game-state sync after SKSE kDataLoaded.
// Thread-safe; requires apiVersion 2u; returns kCalibreApi_InvalidArg for unknown preset IDs including Custom (0).
CALIBRE_API CalibreApiResult __cdecl Calibre_ApplyDifficultyPreset(
    uint32_t a_apiVersion, uint8_t a_presetId) CALIBRE_NOEXCEPT;

// Updates a numeric or boolean key in one of Calibre's INI sections, saves Calibre.ini, and queues game-state sync after SKSE kDataLoaded.
// Thread-safe; requires apiVersion 2u; null, unknown section, non-identifier key, or non-finite values return kCalibreApi_InvalidArg.
CALIBRE_API CalibreApiResult __cdecl Calibre_SetSetting(
    uint32_t a_apiVersion, const char* a_section, const char* a_key, float a_value) CALIBRE_NOEXCEPT;

#if defined(__cplusplus)
inline constexpr uint32_t CALIBRE_AW_API_VERSION = CALIBRE_GL_API_VERSION;
using CalibreAWActorPtr = CalibreGLActorPtr;
using CalibreAWFormPtr = CalibreGLFormPtr;
using CalibreAWApiResult = CalibreGLApiResult;
using CalibreAWDamageProfile = CalibreGLDamageProfile;
inline constexpr CalibreAWApiResult kCalibreAWApi_OK = kCalibreGLApi_OK;
inline constexpr CalibreAWApiResult kCalibreAWApi_VersionMismatch = kCalibreGLApi_VersionMismatch;
inline constexpr CalibreAWApiResult kCalibreAWApi_InvalidArg = kCalibreGLApi_InvalidArg;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_Hybrid = kCalibreGLProfile_Hybrid;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_Slash = kCalibreGLProfile_Slash;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_BowPierce = kCalibreGLProfile_BowPierce;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_Blunt = kCalibreGLProfile_Blunt;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_Unarmed = kCalibreGLProfile_Unarmed;
inline constexpr CalibreAWDamageProfile kCalibreAWProfile_CrossbowBolt = kCalibreGLProfile_CrossbowBolt;

inline CalibreAWApiResult CalibreAW_QueryActorArmourStats(uint32_t a_apiVersion, CalibreAWActorPtr a_actor, CalibreActorArmourStats* a_outStats) noexcept
{ return CalibreGL_QueryActorArmourStats(a_apiVersion, a_actor, a_outStats); }

inline CalibreAWApiResult CalibreAW_QueryDifficultyState(uint32_t a_apiVersion, CalibreDifficultyState* a_outState) noexcept
{ return CalibreGL_QueryDifficultyState(a_apiVersion, a_outState); }

inline CalibreAWApiResult CalibreAW_ClassifyDamageProfile(uint32_t a_apiVersion, CalibreAWFormPtr a_form, uint8_t* a_outProfile) noexcept
{ return CalibreGL_ClassifyDamageProfile(a_apiVersion, a_form, a_outProfile); }
#endif

#if defined(__cplusplus) && defined(_WIN32)
#    if !defined(_WINDOWS_)
#        ifndef WIN32_LEAN_AND_MEAN
#            define WIN32_LEAN_AND_MEAN
#        endif
#        ifndef NOMINMAX
#            define NOMINMAX
#        endif
#        include <Windows.h>
#    endif

namespace CalibreAPI
{
    inline constexpr const wchar_t* DLL_NAME = L"Calibre.dll";
    inline constexpr const wchar_t* LEGACY_DLL_NAME = L"CalibreCriticalOverhaul.dll";
    inline constexpr const char* PRESET_APPLIED_EVENT = "Calibre_DifficultyPresetApplied";

    using RegisterPreCritModifierFn = decltype(&Calibre_RegisterPreCritModifier);
    using RegisterPostCritCallbackFn = decltype(&Calibre_RegisterPostCritCallback);
    using QueryActorCritStatsFn = decltype(&Calibre_QueryActorCritStats);
    using QueryMagicDefenseStateFn = decltype(&Calibre_QueryMagicDefenseState);
    using QueryPlayerToxicityStateFn = decltype(&Calibre_QueryPlayerToxicityState);
    using QueryGroupCombatStateFn = decltype(&Calibre_QueryGroupCombatState);
    using QueryActorPoiseStateFn = decltype(&Calibre_QueryActorPoiseState);
    using DamageActorPoiseFn = decltype(&Calibre_DamageActorPoise);
    using ApplyDifficultyPresetFn = decltype(&Calibre_ApplyDifficultyPreset);
    using SetSettingFn = decltype(&Calibre_SetSetting);

    // Optional runtime loader table resolving against Calibre.dll first and falling back to legacy DLLs if absent.
    struct Endpoints
    {
        RegisterPreCritModifierFn registerPreCritModifier{ nullptr };
        RegisterPostCritCallbackFn registerPostCritCallback{ nullptr };
        QueryActorCritStatsFn queryActorCritStats{ nullptr };
        QueryMagicDefenseStateFn queryMagicDefenseState{ nullptr };
        QueryPlayerToxicityStateFn queryPlayerToxicityState{ nullptr };
        QueryGroupCombatStateFn queryGroupCombatState{ nullptr };
        QueryActorPoiseStateFn queryActorPoiseState{ nullptr };
        DamageActorPoiseFn damageActorPoise{ nullptr };
        ApplyDifficultyPresetFn applyDifficultyPreset{ nullptr };
        SetSettingFn setSetting{ nullptr };

        [[nodiscard]] bool Available() const noexcept
        {
            return registerPreCritModifier != nullptr &&
                   registerPostCritCallback != nullptr &&
                   queryActorCritStats != nullptr;
        }

        [[nodiscard]] bool AvailableV2() const noexcept
        {
            return Available() &&
                   queryMagicDefenseState != nullptr &&
                   queryPlayerToxicityState != nullptr &&
                   queryGroupCombatState != nullptr &&
                   queryActorPoiseState != nullptr &&
                   damageActorPoise != nullptr &&
                   applyDifficultyPreset != nullptr &&
                   setSetting != nullptr;
        }

        [[nodiscard]] static Endpoints Resolve() noexcept
        {
            Endpoints out{};
            HMODULE mod = ::GetModuleHandleW(DLL_NAME);
            if (!mod) {
                mod = ::GetModuleHandleW(LEGACY_DLL_NAME);
            }
            if (!mod) {
                return out;
            }
            out.registerPreCritModifier = reinterpret_cast<RegisterPreCritModifierFn>(
                ::GetProcAddress(mod, "Calibre_RegisterPreCritModifier"));
            out.registerPostCritCallback = reinterpret_cast<RegisterPostCritCallbackFn>(
                ::GetProcAddress(mod, "Calibre_RegisterPostCritCallback"));
            out.queryActorCritStats = reinterpret_cast<QueryActorCritStatsFn>(
                ::GetProcAddress(mod, "Calibre_QueryActorCritStats"));
            out.queryMagicDefenseState = reinterpret_cast<QueryMagicDefenseStateFn>(
                ::GetProcAddress(mod, "Calibre_QueryMagicDefenseState"));
            out.queryPlayerToxicityState = reinterpret_cast<QueryPlayerToxicityStateFn>(
                ::GetProcAddress(mod, "Calibre_QueryPlayerToxicityState"));
            out.queryGroupCombatState = reinterpret_cast<QueryGroupCombatStateFn>(
                ::GetProcAddress(mod, "Calibre_QueryGroupCombatState"));
            out.queryActorPoiseState = reinterpret_cast<QueryActorPoiseStateFn>(
                ::GetProcAddress(mod, "Calibre_QueryActorPoiseState"));
            out.damageActorPoise = reinterpret_cast<DamageActorPoiseFn>(
                ::GetProcAddress(mod, "Calibre_DamageActorPoise"));
            out.applyDifficultyPreset = reinterpret_cast<ApplyDifficultyPresetFn>(
                ::GetProcAddress(mod, "Calibre_ApplyDifficultyPreset"));
            out.setSetting = reinterpret_cast<SetSettingFn>(
                ::GetProcAddress(mod, "Calibre_SetSetting"));
            return out;
        }
    };
}

namespace CalibreStaminaAPI
{
    inline constexpr const wchar_t* DLL_NAME = L"Calibre.dll";
    inline constexpr const wchar_t* LEGACY_DLL_NAME = L"CalibreStaminaOverhaul.dll";

    using QueryActorStateFn = decltype(&CalibreStamina_QueryActorState);
    using RegisterPostureCallbackFn = decltype(&CalibreStamina_RegisterPostureCallback);
    using GrantPoiseImmunityFn = decltype(&CalibreStamina_GrantPoiseImmunity);

    struct Endpoints
    {
        QueryActorStateFn queryActorState{ nullptr };
        RegisterPostureCallbackFn registerPostureCallback{ nullptr };
        GrantPoiseImmunityFn grantPoiseImmunity{ nullptr };

        [[nodiscard]] bool Available() const noexcept
        {
            return queryActorState != nullptr &&
                   registerPostureCallback != nullptr &&
                   grantPoiseImmunity != nullptr;
        }

        [[nodiscard]] static Endpoints Resolve() noexcept
        {
            Endpoints out{};
            HMODULE mod = ::GetModuleHandleW(DLL_NAME);
            if (!mod) {
                mod = ::GetModuleHandleW(LEGACY_DLL_NAME);
            }
            if (!mod) {
                return out;
            }
            out.queryActorState = reinterpret_cast<QueryActorStateFn>(
                ::GetProcAddress(mod, "CalibreStamina_QueryActorState"));
            out.registerPostureCallback = reinterpret_cast<RegisterPostureCallbackFn>(
                ::GetProcAddress(mod, "CalibreStamina_RegisterPostureCallback"));
            out.grantPoiseImmunity = reinterpret_cast<GrantPoiseImmunityFn>(
                ::GetProcAddress(mod, "CalibreStamina_GrantPoiseImmunity"));
            return out;
        }
    };
}

namespace CalibreGearLethalityAPI
{
    inline constexpr const wchar_t* DLL_NAME = L"Calibre.dll";
    inline constexpr const wchar_t* LEGACY_DLL_NAME = L"CalibreGearLethality.dll";
    inline constexpr const char* PRESET_APPLIED_EVENT = "CalibreGL_DifficultyPresetApplied";

    using QueryActorArmourStatsFn = decltype(&CalibreGL_QueryActorArmourStats);
    using QueryDifficultyStateFn = decltype(&CalibreGL_QueryDifficultyState);
    using ClassifyDamageProfileFn = decltype(&CalibreGL_ClassifyDamageProfile);

    struct Endpoints
    {
        QueryActorArmourStatsFn queryActorArmourStats{ nullptr };
        QueryDifficultyStateFn queryDifficultyState{ nullptr };
        ClassifyDamageProfileFn classifyDamageProfile{ nullptr };

        [[nodiscard]] bool Available() const noexcept
        {
            return queryActorArmourStats != nullptr &&
                   queryDifficultyState != nullptr &&
                   classifyDamageProfile != nullptr;
        }

        [[nodiscard]] static Endpoints Resolve() noexcept
        {
            Endpoints out{};
            HMODULE mod = ::GetModuleHandleW(DLL_NAME);
            if (!mod) {
                mod = ::GetModuleHandleW(LEGACY_DLL_NAME);
            }
            if (!mod) {
                return out;
            }
            out.queryActorArmourStats = reinterpret_cast<QueryActorArmourStatsFn>(
                ::GetProcAddress(mod, "CalibreGL_QueryActorArmourStats"));
            out.queryDifficultyState = reinterpret_cast<QueryDifficultyStateFn>(
                ::GetProcAddress(mod, "CalibreGL_QueryDifficultyState"));
            out.classifyDamageProfile = reinterpret_cast<ClassifyDamageProfileFn>(
                ::GetProcAddress(mod, "CalibreGL_ClassifyDamageProfile"));
            return out;
        }
    };
}

namespace CalibreArmourWeaponsAPI = CalibreGearLethalityAPI;
#endif
