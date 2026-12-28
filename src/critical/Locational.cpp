#include "PCH.h"
#include "Locational.h"

#include <array>
#include <atomic>
#include <cmath>
#include <string_view>

#pragma warning(push)
#pragma warning(disable : 4189)
#include "Precision-API.h"
#pragma warning(pop)

#include "Settings.h"
#include "Util.h"
#include "logger.h"

namespace
{
    using Part = Locational::Part;
    using ImpactPacket = Locational::ImpactPacket;

    constexpr std::uint64_t IMPACT_TTL_MS = 64u;

    // Resolves the NiAVObject owning an hkpCollidable via signed ownerOffset (ersh1/Precision/src/Offsets.h:150, ersh1/Precision/src/Havok/ContactListener.cpp:398).
    REL::Relocation<RE::NiAVObject* (*)(const RE::hkpCollidable*)>
        GetNiObjectFromCollidable{ RELOCATION_ID(76160, 77988) };

    PRECISION_API::IVPrecision1* g_precision{ nullptr };

    struct ExactBone
    {
        std::string_view name;
        Part part;
    };

    constexpr std::array<ExactBone, 19> HUMANOID_BONES{ {
        { "NPC Head [Head]", Part::Head },
        { "NPC Neck [Neck]", Part::Head },
        { "NPC Spine [Spn0]", Part::Torso },
        { "NPC Spine1 [Spn1]", Part::Torso },
        { "NPC Spine2 [Spn2]", Part::Torso },
        { "NPC COM [COM ]", Part::Torso },
        { "NPC Pelvis [Pelv]", Part::Torso },
        { "NPC L UpperArm [LUar]", Part::Limb },
        { "NPC L Forearm [LLar]", Part::Limb },
        { "NPC L Hand [LHnd]", Part::Limb },
        { "NPC R UpperArm [RUar]", Part::Limb },
        { "NPC R Forearm [RLar]", Part::Limb },
        { "NPC R Hand [RHnd]", Part::Limb },
        { "NPC L Thigh [LThg]", Part::Limb },
        { "NPC L Calf [LClf]", Part::Limb },
        { "NPC L Foot [Lft ]", Part::Limb },
        { "NPC R Thigh [RThg]", Part::Limb },
        { "NPC R Calf [RClf]", Part::Limb },
        { "NPC R Foot [Rft ]", Part::Limb },
    } };

    // Fixed-capacity lock-free FNV-1a cache packing a non-zero 56-bit hash tag in high bits and (Part + 1) in low 8 bits.
    constexpr std::size_t MEMO_SLOTS = 512;
    std::array<std::atomic<std::uint64_t>, MEMO_SLOTS> g_nodeMemo{};

    // Thread-local packets prevent BSJobs::JobThread NPC hits from clobbering main-thread Precision PendingHit::Run packets (ersh1/Precision/src/PendingHit.cpp:51,232).
    thread_local ImpactPacket tl_pendingImpact{};
    thread_local ImpactPacket tl_scopedImpact{};

    [[nodiscard]] constexpr char AsciiLower(char a_ch) noexcept
    {
        return (a_ch >= 'A' && a_ch <= 'Z') ? static_cast<char>(a_ch + ('a' - 'A')) : a_ch;
    }

    [[nodiscard]] constexpr bool ContainsIgnoreCase(std::string_view a_haystack, std::string_view a_needle) noexcept
    {
        if (a_needle.empty() || a_haystack.size() < a_needle.size()) {
            return false;
        }
        const std::size_t limit = a_haystack.size() - a_needle.size();
        for (std::size_t i = 0; i <= limit; ++i) {
            std::size_t j = 0;
            while (j < a_needle.size() && AsciiLower(a_haystack[i + j]) == a_needle[j]) {
                ++j;
            }
            if (j == a_needle.size()) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] constexpr std::uint64_t HashNodeName(std::string_view a_node) noexcept
    {
        std::uint64_t hash = 14695981039346656037ULL;
        for (const unsigned char ch : a_node) {
            hash ^= ch;
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    // Classifies creature and modded ragdoll bones; tai clears kProcessMe so Precision falls back to skeleton.nif as Unknown (ersh1/Precision/src/Hooks.cpp:454, ersh1/Precision/src/Hooks.cpp:857-859).
    [[nodiscard]] Part ClassifyUncached(std::string_view a_node) noexcept
    {
        for (const auto& entry : HUMANOID_BONES) {
            if (entry.name == a_node) {
                return entry.part;
            }
        }
        for (const std::string_view head : { "head"sv, "neck"sv, "skull"sv, "scull"sv, "jaw"sv }) {
            if (ContainsIgnoreCase(a_node, head)) {
                return Part::Head;
            }
        }
        if (a_node.find("COM"sv) != std::string_view::npos) {
            return Part::Torso;
        }
        for (const std::string_view torso : { "spine"sv, "pelv"sv, "torso"sv, "ribcage"sv, "trunk"sv, "chest"sv }) {
            if (ContainsIgnoreCase(a_node, torso)) {
                return Part::Torso;
            }
        }
        for (const std::string_view limb : {
                 "arm"sv, "forarm"sv, "hand"sv, "palm"sv, "thigh"sv, "calf"sv, "caf"sv, "foot"sv,
                 "leg"sv, "ankle"sv, "hoof"sv, "toe"sv, "humerus"sv, "radius"sv, "metacarpus"sv,
                 "femur"sv, "tibia"sv, "cannon"sv, "phalan"sv, "finger"sv, "wing"sv, "claw"sv }) {
            if (ContainsIgnoreCase(a_node, limb)) {
                return Part::Limb;
            }
        }
        return Part::Unknown;
    }

    [[nodiscard]] Part PartOf(std::string_view a_node) noexcept
    {
        const std::uint64_t hash = HashNodeName(a_node);
        const std::uint64_t tag = (hash >> 8) | 1ULL;
        auto& slot = g_nodeMemo[hash & (MEMO_SLOTS - 1)];

        const std::uint64_t cached = slot.load(std::memory_order_relaxed);
        if ((cached >> 8) == tag) {
            return static_cast<Part>((cached & 0xFFu) - 1u);
        }

        const Part part = ClassifyUncached(a_node);
        slot.store((tag << 8) | (static_cast<std::uint64_t>(part) + 1ULL), std::memory_order_relaxed);
        return part;
    }

    void RecordHit(const PRECISION_API::PrecisionHitData& a_hit)
    {
        const auto tuning = Settings::Snapshot();
        if (!tuning.enabled) {
            return;
        }
        const bool needCrit = tuning.criticalsEnabled && tuning.locationalCrits;
        const bool needPoise = tuning.staminaEnabled && tuning.poiseEnabled;
        if (!needCrit && !needPoise) {
            return;
        }

        auto* target = a_hit.target ? a_hit.target->As<RE::Actor>() : nullptr;
        if (!target) {
            return;
        }

        Part part = Part::Unknown;
        if (a_hit.hitRigidBody) {
            if (const auto* collidable = a_hit.hitRigidBody->GetCollidable()) {
                if (const auto* node = GetNiObjectFromCollidable(collidable)) {
                    const std::string_view name(node->name.c_str(), node->name.size());
                    if (!name.empty()) {
                        part = PartOf(name);
                    }
                }
            }
        }

        ImpactPacket pkt{};
        pkt.attackerID = a_hit.attacker ? a_hit.attacker->GetFormID() : 0u;
        pkt.targetID = target->GetFormID();
        pkt.stampMs = Util::NowMs();
        pkt.part = part;
        pkt.hitPos = a_hit.hitPos;
        pkt.hitVelocity = a_hit.hitPointVelocity;
        pkt.hasHitPos = std::isfinite(a_hit.hitPos.x) && std::isfinite(a_hit.hitPos.y);
        const float velSq = a_hit.hitPointVelocity.x * a_hit.hitPointVelocity.x +
                            a_hit.hitPointVelocity.y * a_hit.hitPointVelocity.y;
        pkt.hasVelocity = std::isfinite(velSq) && velSq > 1.0e-4f;
        pkt.valid = true;
        tl_pendingImpact = pkt;
    }
}

namespace Locational
{
    void Register()
    {
        auto* api = static_cast<PRECISION_API::IVPrecision1*>(
            PRECISION_API::RequestPluginAPI(PRECISION_API::InterfaceVersion::V1));
        if (!api) {
            logger::info("Locational: Precision absent, hit locations stay unknown.");
            return;
        }

        const auto result = api->AddPreHitCallback(
            SKSE::GetPluginHandle(),
            [](const PRECISION_API::PrecisionHitData& a_hit) {
                RecordHit(a_hit);
                return PRECISION_API::PreHitCallbackReturn{};
            });

        if (result != PRECISION_API::APIResult::OK) {
            logger::warn("Locational: Precision refused the pre-hit callback, hit locations stay unknown.");
            return;
        }

        g_precision = api;
        logger::info("Locational: Precision hooked, hit locations and directional vectors available.");
    }

    ScopedHitScope::ScopedHitScope(const RE::Actor* a_target, const RE::Actor* a_aggressor) noexcept :
        previous(tl_scopedImpact)
    {
        const ImpactPacket pkt = tl_pendingImpact;
        tl_pendingImpact = {};
        tl_scopedImpact = {};

        if (!g_precision || !pkt.valid || !a_target || pkt.targetID != a_target->GetFormID()) {
            return;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (nowMs < pkt.stampMs || (nowMs - pkt.stampMs) > IMPACT_TTL_MS) {
            return;
        }
        if (pkt.attackerID != 0u && a_aggressor && pkt.attackerID != a_aggressor->GetFormID()) {
            return;
        }
        tl_scopedImpact = pkt;
    }

    ScopedHitScope::~ScopedHitScope() noexcept
    {
        tl_scopedImpact = previous;
    }

    Part PartFor(const RE::Actor* a_target) noexcept
    {
        if (!g_precision || !a_target) {
            return Part::Unknown;
        }
        const RE::FormID id = a_target->GetFormID();
        if (tl_scopedImpact.valid && tl_scopedImpact.targetID == id) {
            return tl_scopedImpact.part;
        }
        const ImpactPacket pkt = tl_pendingImpact;
        tl_pendingImpact = {};
        if (!pkt.valid || pkt.targetID != id) {
            return Part::Unknown;
        }
        const std::uint64_t nowMs = Util::NowMs();
        if (nowMs < pkt.stampMs || (nowMs - pkt.stampMs) > IMPACT_TTL_MS) {
            return Part::Unknown;
        }
        return pkt.part;
    }

    const ImpactPacket* CurrentImpact(const RE::Actor* a_target) noexcept
    {
        if (!g_precision || !a_target || !tl_scopedImpact.valid || tl_scopedImpact.targetID != a_target->GetFormID()) {
            return nullptr;
        }
        return &tl_scopedImpact;
    }

    void Reset() noexcept
    {
        tl_pendingImpact = {};
        tl_scopedImpact = {};
    }

    bool Available() noexcept
    {
        return g_precision != nullptr;
    }
}
