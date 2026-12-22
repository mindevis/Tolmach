#include <Windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {
std::wstring IniPath() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&IniPath), &self);
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(self, path, MAX_PATH);
    std::wstring ini(path);
    const auto slash = ini.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return {};
    }
    ini.resize(slash + 1);
    ini += L"SKSEMenuFramework.ini";
    return ini;
}

std::string Trim(std::string text) {
    while (!text.empty() && (text.back() == '\r' || text.back() == ' ' || text.back() == '\t')) {
        text.pop_back();
    }
    std::size_t first = 0;
    while (first < text.size() && (text[first] == ' ' || text[first] == '\t')) {
        ++first;
    }
    return text.substr(first);
}

void PatchIni() {
    const auto ini = IniPath();
    if (ini.empty()) {
        return;
    }
    const HANDLE file = CreateFileW(ini.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    const DWORD size = GetFileSize(file, nullptr);
    std::string text(size, '\0');
    DWORD read = 0;
    const BOOL ok = ReadFile(file, text.data(), size, &read, nullptr);
    CloseHandle(file);
    if (!ok) {
        return;
    }
    text.resize(read);

    std::vector<std::string> lines;
    std::string line;
    bool changed = false;
    for (char ch : text) {
        if (ch == '\n') {
            lines.push_back(line);
            line.clear();
        } else {
            line.push_back(ch);
        }
    }
    if (!line.empty() || (!text.empty() && text.back() == '\n')) {
        lines.push_back(line);
    }

    for (auto& saved : lines) {
        const auto trimmed = Trim(saved);
        const auto eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const auto key = Trim(trimmed.substr(0, eq));
        const auto value = Trim(trimmed.substr(eq + 1));
        if (key == "PrimaryFont" && value == "Futura Condensed (EN)") {
            saved = "PrimaryFont = Futura Condensed (RU)";
            changed = true;
        } else if (key == "EnableCyrillic" && value == "false") {
            saved = "EnableCyrillic = true";
            changed = true;
        }
    }
    if (!changed) {
        return;
    }

    std::string out;
    for (const auto& saved : lines) {
        out += saved;
        out += "\r\n";
    }
    const HANDLE written = CreateFileW(ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (written == INVALID_HANDLE_VALUE) {
        return;
    }
    DWORD wrote = 0;
    WriteFile(written, out.data(), static_cast<DWORD>(out.size()), &wrote, nullptr);
    CloseHandle(written);
}
}  // namespace

BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        PatchIni();
    }
    return TRUE;
}

struct PluginInfo {
    std::uint32_t infoVersion;
    const char* name;
    std::uint32_t version;
};

struct PluginVersionData {
    std::uint32_t dataVersion;
    std::uint32_t pluginVersion;
    char pluginName[256];
    char author[256];
    char supportEmail[252];
    std::uint32_t versionIndependenceEx;
    std::uint32_t versionIndependence;
    std::uint32_t compatibleVersions[16];
    std::uint32_t xseMinimum;
};

extern "C" __declspec(dllexport) PluginVersionData SKSEPlugin_Version{
    1,
    1,
    "ATolmach",
    "Tolmach",
    "",
    (1u << 0) | (1u << 1),
    1u << 0,
    {0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000,
     0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000, 0x01000000},
    0,
};

extern "C" __declspec(dllexport) bool SKSEPlugin_Query(void*, PluginInfo* info) {
    if (!info) {
        return false;
    }
    info->infoVersion = 1;
    info->name = "ATolmach";
    info->version = 1;
    return true;
}

extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const void*) {
    PatchIni();
    return true;
}
