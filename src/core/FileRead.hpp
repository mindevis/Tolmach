#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace tolmach {

inline constexpr std::size_t kMaxPackageBytes = 32 * 1024 * 1024;
inline constexpr std::size_t kMaxMetaBytes = 64 * 1024;

bool ReadFileLimited(const std::wstring& path, std::size_t maxBytes, std::string& out, std::string& error);
bool SafeFileName(const std::string& name);
bool PathInside(const std::filesystem::path& root, const std::filesystem::path& candidate);

}  // namespace tolmach
