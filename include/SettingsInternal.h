#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace Settings::Detail
{
    inline constexpr const char* INI_PATH = "Data/SKSE/Plugins/Calibre.ini";

    [[nodiscard]] std::string MakeKey(std::string_view a_section, std::string_view a_key);
    [[nodiscard]] std::string FormatIniValue(float a_value);

    // Caller must hold Settings::Lock() when invoking all INI file helpers below.
    [[nodiscard]] bool ParseIniFileLocked(std::unordered_map<std::string, float>& a_outMap);
    void WriteKeyLocked(std::string_view a_section, std::string_view a_key, const std::string& a_formatted);
    void WriteBatchLocked(const std::vector<std::tuple<std::string_view, std::string_view, float>>& a_entries);
    std::size_t ApplyDefaultsLocked(std::unordered_map<std::string, float>& a_outMap);
}
