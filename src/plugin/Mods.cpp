#include "plugin/Mods.hpp"
#include "plugin/Languages.hpp"

#include <SKSE/SKSE.h>

#include <Windows.h>
#include <ShlObj.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <fstream>

namespace tolmach {
namespace {

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

std::string JsonString(const std::string& json, const std::string& key) {
    const auto needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) {
        return {};
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return {};
    }
    pos = json.find('"', pos + 1);
    if (pos == std::string::npos) {
        return {};
    }
    std::string out;
    for (std::size_t i = pos + 1; i < json.size(); ++i) {
        if (json[i] == '\\' && i + 1 < json.size()) {
            out.push_back(json[i + 1]);
            ++i;
            continue;
        }
        if (json[i] == '"') {
            break;
        }
        out.push_back(json[i]);
    }
    return out;
}

std::uint32_t JsonUint(const std::string& json, const std::string& key) {
    const auto needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) {
        return 0;
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return 0;
    }
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t')) {
        ++pos;
    }
    if (pos >= json.size() || !std::isdigit(static_cast<unsigned char>(json[pos]))) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::stoul(json.substr(pos)));
}

bool JsonTrue(const std::string& json, const std::string& key) {
    const auto needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) {
        return true;
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return true;
    }
    const auto tail = json.substr(pos + 1, 12);
    return tail.find("false") == std::string::npos;
}

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return text;
}

bool IsPlugin(const std::filesystem::path& path) {
    const auto ext = Lower(path.extension().string());
    return ext == ".esp" || ext == ".esm" || ext == ".esl";
}

std::filesystem::path LocalAppData() {
    wchar_t* raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) || !raw) {
        return {};
    }
    std::filesystem::path path(raw);
    CoTaskMemFree(raw);
    return path;
}

std::filesystem::path ChimeraModsDir() {
    const auto builds = LocalAppData() / "Chimera" / "games" / "skyrim-se" / "builds";
    if (!std::filesystem::exists(builds)) {
        return {};
    }
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    for (const auto& build : std::filesystem::directory_iterator(builds)) {
        const auto mods = build.path() / "mods";
        if (!build.is_directory() || !std::filesystem::exists(mods)) {
            continue;
        }
        const auto time = std::filesystem::last_write_time(mods);
        if (best.empty() || time > bestTime) {
            best = mods;
            bestTime = time;
        }
    }
    return best;
}

std::string ExistingIcon(const std::filesystem::path& iconDir, std::uint32_t nexusId) {
    if (nexusId == 0) {
        return {};
    }
    for (const auto* ext : {".png", ".jpg", ".jpeg", ".webp"}) {
        const auto file = iconDir / (std::to_string(nexusId) + ext);
        if (std::filesystem::exists(file) && std::filesystem::file_size(file) > 0) {
            return std::string("../icons/") + std::to_string(nexusId) + ext;
        }
    }
    return {};
}

void CollectPlugins(const std::filesystem::path& dir, std::vector<std::string>& plugins) {
    if (!std::filesystem::exists(dir)) {
        return;
    }
    for (const auto& item : std::filesystem::recursive_directory_iterator(dir)) {
        if (item.is_regular_file() && IsPlugin(item.path())) {
            plugins.push_back(item.path().filename().string());
        }
    }
}

void AddPluginFallback(std::vector<InstalledMod>& mods) {
    const auto plugins = LocalAppData() / "Skyrim Special Edition" / "Plugins.txt";
    std::ifstream in(plugins);
    if (!in) {
        return;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (line[0] == '*') {
            line.erase(line.begin());
        }
        const auto lower = Lower(line);
        if (lower == "skyrim.esm" || lower == "update.esm" || lower == "dawnguard.esm" || lower == "hearthfires.esm" ||
            lower == "dragonborn.esm" || lower.starts_with("cc") || lower == "_resourcepack.esl") {
            continue;
        }
        const bool known = std::any_of(mods.begin(), mods.end(), [&](const InstalledMod& mod) {
            return std::any_of(mod.plugins.begin(), mod.plugins.end(), [&](const std::string& plugin) {
                return Lower(plugin) == lower;
            });
        });
        if (known) {
            continue;
        }
        InstalledMod mod;
        mod.id = line;
        mod.name = line;
        mod.plugins.push_back(line);
        mod.languages = DetectModLanguages({}, mod.plugins);
        mods.push_back(std::move(mod));
    }
}

bool HttpRequest(const wchar_t* host, const wchar_t* path, const wchar_t* method, const std::string& body,
                 const wchar_t* contentType, std::string& out, std::size_t maxBytes) {
    out.clear();
    HINTERNET session = WinHttpOpen(L"Tolmach/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        return false;
    }
    HINTERNET connect = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, method, path, nullptr, WINHTTP_NO_REFERER,
                                                     WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                : nullptr;
    bool ok = false;
    if (request) {
        std::wstring headers;
        if (contentType) {
            headers = std::wstring(L"Content-Type: ") + contentType;
        }
        const BOOL sent = WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                             headers.empty() ? 0 : static_cast<DWORD>(-1),
                                             body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
                                             static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0);
        if (sent && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0;
            DWORD statusSize = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                DWORD contentLength = 0;
                DWORD contentLengthSize = sizeof(contentLength);
                if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                        WINHTTP_HEADER_NAME_BY_INDEX, &contentLength, &contentLengthSize,
                                        WINHTTP_NO_HEADER_INDEX) &&
                    contentLength > maxBytes) {
                    ok = false;
                } else {
                    DWORD available = 0;
                    bool overflow = false;
                    while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                        if (out.size() + available > maxBytes) {
                            overflow = true;
                            break;
                        }
                        std::string chunk(available, '\0');
                        DWORD read = 0;
                        if (!WinHttpReadData(request, chunk.data(), available, &read)) {
                            break;
                        }
                        chunk.resize(read);
                        if (out.size() + chunk.size() > maxBytes) {
                            overflow = true;
                            break;
                        }
                        out += chunk;
                    }
                    ok = !overflow && !out.empty();
                    if (overflow) {
                        out.clear();
                    }
                }
            }
        }
    }
    if (request) {
        WinHttpCloseHandle(request);
    }
    if (connect) {
        WinHttpCloseHandle(connect);
    }
    WinHttpCloseHandle(session);
    return ok;
}

std::wstring Wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

bool SplitUrl(const std::string& url, std::wstring& host, std::wstring& path) {
    const std::string prefix = "https://";
    if (!url.starts_with(prefix)) {
        return false;
    }
    const auto rest = url.substr(prefix.size());
    const auto slash = rest.find('/');
    if (slash == std::string::npos) {
        return false;
    }
    host = Wide(rest.substr(0, slash));
    path = Wide(rest.substr(slash));
    return !host.empty() && !path.empty();
}

std::string ThumbnailUrl(std::uint32_t nexusId) {
    const auto body = std::string("{\"query\":\"query { mods(filter: {gameId: {value: \\\"1704\\\"}, modId: {value: \\\"") +
                      std::to_string(nexusId) + "\\\"}}) { nodes { thumbnailUrl pictureUrl } } }\"}";
    std::string response;
    if (!HttpRequest(L"api.nexusmods.com", L"/v2/graphql", L"POST", body, L"application/json", response, 512 * 1024)) {
        return {};
    }
    auto url = JsonString(response, "thumbnailUrl");
    if (url.empty()) {
        url = JsonString(response, "pictureUrl");
    }
    return url;
}

std::string ImageExt(const std::string& bytes) {
    if (bytes.size() >= 8 && static_cast<unsigned char>(bytes[0]) == 0x89 && bytes[1] == 'P') {
        return ".png";
    }
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xD8) {
        return ".jpg";
    }
    if (bytes.size() >= 12 && bytes.compare(0, 4, "RIFF") == 0 && bytes.compare(8, 4, "WEBP") == 0) {
        return ".webp";
    }
    return {};
}

}  // namespace

std::vector<InstalledMod> ScanInstalledMods(const std::filesystem::path& iconDir) {
    std::vector<InstalledMod> mods;
    const auto root = ChimeraModsDir();
    if (!root.empty()) {
        for (const auto& item : std::filesystem::directory_iterator(root)) {
            if (!item.is_directory()) {
                continue;
            }
            const auto metaPath = item.path() / "chimera.json";
            const auto json = ReadFile(metaPath);
            if (json.empty() || !JsonTrue(json, "enabled")) {
                continue;
            }
            InstalledMod mod;
            mod.id = JsonString(json, "id");
            mod.name = JsonString(json, "name");
            mod.version = JsonString(json, "version");
            mod.nexusId = JsonUint(json, "nexusId");
            if (mod.id.empty()) {
                mod.id = item.path().filename().string();
            }
            if (mod.name.empty()) {
                mod.name = mod.id;
            }
            CollectPlugins(item.path(), mod.plugins);
            if (mod.plugins.empty()) {
                continue;
            }
            mod.languages = DetectModLanguages(item.path(), mod.plugins);
            mod.icon = ExistingIcon(iconDir, mod.nexusId);
            mods.push_back(std::move(mod));
        }
    }
    AddPluginFallback(mods);
    std::sort(mods.begin(), mods.end(), [](const InstalledMod& left, const InstalledMod& right) {
        return Lower(left.name) < Lower(right.name);
    });
    SKSE::log::info("Модов с плагинами ESP/ESM/ESL для окна Tolmach: {}", mods.size());
    return mods;
}

bool FetchMissingIcons(std::vector<InstalledMod>& mods, const std::filesystem::path& iconDir) {
    std::filesystem::create_directories(iconDir);
    bool changed = false;
    for (auto& mod : mods) {
        if (mod.nexusId == 0 || !mod.icon.empty()) {
            continue;
        }
        const auto url = ThumbnailUrl(mod.nexusId);
        std::wstring host;
        std::wstring path;
        std::string bytes;
        if (url.empty() || !SplitUrl(url, host, path) ||
            !HttpRequest(host.c_str(), path.c_str(), L"GET", {}, nullptr, bytes, 2 * 1024 * 1024)) {
            SKSE::log::warn("Иконка Nexus для мода {} не скачалась.", mod.name);
            continue;
        }
        const auto ext = ImageExt(bytes);
        if (ext.empty()) {
            SKSE::log::warn("Иконка Nexus для мода {} пришла не картинкой.", mod.name);
            continue;
        }
        const auto file = iconDir / (std::to_string(mod.nexusId) + ext);
        std::ofstream out(file, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) {
            continue;
        }
        mod.icon = std::string("../icons/") + std::to_string(mod.nexusId) + ext;
        changed = true;
    }
    return changed;
}

}  // namespace tolmach
