#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace tolmach {

struct InstalledMod {
    std::string id;
    std::string name;
    std::string version;
    std::uint32_t nexusId = 0;
    std::string icon;
    std::vector<std::string> plugins;
    std::vector<std::string> languages;
    std::string folder;
};

std::vector<InstalledMod> ScanInstalledMods(const std::filesystem::path& iconDir);
bool FetchMissingIcons(std::vector<InstalledMod>& mods, const std::filesystem::path& iconDir);

}  // namespace tolmach
