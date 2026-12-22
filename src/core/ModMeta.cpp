#include "core/ModMeta.hpp"

#include <cctype>

namespace tolmach {
namespace {

std::uint32_t ReadUintAfter(const std::string& json, const char* key) {
    const auto needle = std::string("\"") + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) {
        return 0;
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return 0;
    }
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        ++pos;
    }
    if (pos < json.size() && json[pos] == '"') {
        ++pos;
    }
    if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::stoul(json.substr(pos)));
}

}  // namespace

std::uint32_t ReadNexusId(const std::string& json) {
    const auto id = ReadUintAfter(json, "nexusId");
    return id != 0 ? id : ReadUintAfter(json, "nexus_id");
}

bool TranslationBelongsToMod(std::uint32_t translationNexusId, std::uint32_t modNexusId) {
    return translationNexusId != 0 && modNexusId != 0 && translationNexusId == modNexusId;
}

}  // namespace tolmach
