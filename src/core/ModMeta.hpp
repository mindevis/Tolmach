#pragma once

#include <cstdint>
#include <string>

namespace tolmach {

std::uint32_t ReadNexusId(const std::string& json);
bool TranslationBelongsToMod(std::uint32_t translationNexusId, std::uint32_t modNexusId);

}  // namespace tolmach
