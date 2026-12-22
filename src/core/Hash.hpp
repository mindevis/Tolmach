#pragma once

#include <string>

namespace tolmach {

std::string Sha256Hex(const std::string& data);
bool Sha256Equals(const std::string& data, const std::string& expectedHex);

}  // namespace tolmach
