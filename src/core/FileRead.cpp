#include "core/FileRead.hpp"

#include <Windows.h>

#include <fstream>
#include <system_error>

namespace tolmach {

bool ReadFileLimited(const std::wstring& path, std::size_t maxBytes, std::string& out, std::string& error) {
    out.clear();
    std::error_code code;
    const auto size = std::filesystem::file_size(path, code);
    if (code) {
        error = "не удалось открыть файл";
        return false;
    }
    if (size > maxBytes) {
        error = "файл больше допустимого размера";
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "не удалось открыть файл";
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    if (size > 0 && !in.read(out.data(), static_cast<std::streamsize>(size))) {
        out.clear();
        error = "не удалось прочитать файл";
        return false;
    }
    char extra = 0;
    if (in.get(extra)) {
        out.clear();
        error = "файл больше допустимого размера";
        return false;
    }
    return true;
}

bool SafeFileName(const std::string& name) {
    if (name.empty() || name.size() > 180 || name == "." || name == "..") {
        return false;
    }
    if (name.find("..") != std::string::npos) {
        return false;
    }
    for (unsigned char ch : name) {
        if (ch < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' || ch == '?' || ch == '"' || ch == '<' ||
            ch == '>' || ch == '|') {
            return false;
        }
    }
    return true;
}

bool PathInside(const std::filesystem::path& root, const std::filesystem::path& candidate) {
    std::error_code code;
    const auto base = std::filesystem::weakly_canonical(root, code);
    if (code) {
        return false;
    }
    const auto file = std::filesystem::weakly_canonical(candidate, code);
    if (code) {
        return false;
    }
    const auto baseText = base.wstring();
    const auto fileText = file.wstring();
    if (baseText.empty() || fileText.size() <= baseText.size()) {
        return false;
    }
    if (_wcsnicmp(baseText.c_str(), fileText.c_str(), baseText.size()) != 0) {
        return false;
    }
    const auto next = fileText[baseText.size()];
    return next == L'\\' || next == L'/';
}

}  // namespace tolmach
