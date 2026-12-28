#pragma once

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "IniText.h"

namespace GearClassifier::Detail
{
    struct KeywordSet
    {
        std::vector<std::string> items;

        [[nodiscard]] bool HasAny(std::initializer_list<std::string_view> a_targets) const noexcept
        {
            for (const auto& kw : items) {
                for (const auto target : a_targets) {
                    if (kw == target) {
                        return true;
                    }
                }
            }
            return false;
        }

        [[nodiscard]] bool HasPrefix(std::string_view a_prefix) const noexcept
        {
            for (const auto& kw : items) {
                if (std::string_view(kw).starts_with(a_prefix)) {
                    return true;
                }
            }
            return false;
        }
    };

    [[nodiscard]] inline std::string LowerAscii(const char* a_str)
    {
        return a_str ? IniText::ToLower(std::string(a_str)) : std::string{};
    }

    [[nodiscard]] inline bool ContainsCI(std::string_view a_haystackLower, std::string_view a_needleLower) noexcept
    {
        return !a_needleLower.empty() && a_haystackLower.find(a_needleLower) != std::string_view::npos;
    }

    [[nodiscard]] inline bool HasAnySubstr(
        std::string_view a_edid,
        std::string_view a_name,
        std::initializer_list<std::string_view> a_needles) noexcept
    {
        for (const auto n : a_needles) {
            if (ContainsCI(a_edid, n) || ContainsCI(a_name, n)) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] inline KeywordSet ExtractKeywords(const RE::BGSKeywordForm* a_kwForm)
    {
        KeywordSet out{};
        if (!a_kwForm) {
            return out;
        }
        const auto span = a_kwForm->GetKeywords();
        out.items.reserve(span.size());
        for (const auto* kw : span) {
            if (!kw) {
                continue;
            }
            auto edid = LowerAscii(kw->GetFormEditorID());
            if (!edid.empty()) {
                out.items.push_back(std::move(edid));
            }
        }
        return out;
    }

    [[nodiscard]] inline bool IsArtifactKeywords(const KeywordSet& a_kws) noexcept
    {
        return a_kws.HasAny({ "daedricartifact", "magicdisallowenchanting", "ocf_artifact" }) ||
               a_kws.HasPrefix("ocf_artifact");
    }
}
