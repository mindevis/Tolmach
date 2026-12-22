#pragma once

#include <filesystem>
#include <string>

namespace tolmach {

bool PullTranslations(const std::filesystem::path& root, std::string& status);

}  // namespace tolmach
