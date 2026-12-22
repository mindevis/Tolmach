#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace tolmach {

std::string NormalizeLanguage(std::string language);
std::string ClassifyTextLanguage(const std::string& text);
std::vector<std::string> DetectModLanguages(const std::filesystem::path& modDir, const std::vector<std::string>& plugins);

}  // namespace tolmach
