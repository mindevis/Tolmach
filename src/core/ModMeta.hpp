#pragma once

#include <cstdint>
#include <string>

namespace tolmach {

std::uint32_t ReadNexusId(const std::string& json);
std::uint32_t NexusIdFromFileName(const std::string& filename);
bool TranslationBelongsToMod(std::uint32_t translationNexusId, std::uint32_t modNexusId);

}  // namespace tolmach
