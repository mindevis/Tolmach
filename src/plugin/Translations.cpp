#include "plugin/Translations.hpp"

#include "core/ModMeta.hpp"
#include "plugin/Catalog.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <cctype>
#include <fstream>
#include <sstream>
#include <vector>

namespace tolmach {
namespace {

struct RemoteFile {
    std::string name;
    std::string type;
    std::string downloadUrl;
};

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

bool WriteFile(const std::filesystem::path& path, const std::string& data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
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

std::string UrlEncode(const std::string& text) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char ch : text) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(hex[ch >> 4]);
            out.push_back(hex[ch & 0x0F]);
        }
    }
    return out;
}

bool SafeName(const std::string& name) {
    return !name.empty() && name != "." && name != ".." && name.find('/') == std::string::npos && name.find('\\') == std::string::npos &&
           name.find("..") == std::string::npos;
}

bool TranslationFile(const std::string& name) {
    const auto dot = name.find_last_of('.');
    if (dot == std::string::npos) {
        return false;
    }
    auto ext = name.substr(dot);
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext == ".json" || ext == ".xml" || ext == ".sst";
}

std::string JsonField(const std::string& object, const char* key) {
    const auto needle = std::string("\"") + key + "\"";
    auto pos = object.find(needle);
    if (pos == std::string::npos) {
        return {};
    }
    pos = object.find(':', pos + needle.size());
    if (pos == std::string::npos) {
        return {};
    }
    pos = object.find('"', pos + 1);
    if (pos == std::string::npos) {
        return {};
    }
    std::string out;
    for (std::size_t i = pos + 1; i < object.size(); ++i) {
        if (object[i] == '\\' && i + 1 < object.size()) {
            out.push_back(object[i + 1]);
            ++i;
            continue;
        }
        if (object[i] == '"') {
            break;
        }
        out.push_back(object[i]);
    }
    return out;
}

std::vector<RemoteFile> ParseListing(const std::string& json) {
    std::vector<RemoteFile> files;
    std::size_t pos = 0;
    while (files.size() < 2000) {
        const auto start = json.find('{', pos);
        if (start == std::string::npos) {
            break;
        }
        const auto end = json.find('}', start);
        if (end == std::string::npos) {
            break;
        }
        const auto object = json.substr(start, end - start + 1);
        pos = end + 1;
        RemoteFile file;
        file.name = JsonField(object, "name");
        file.type = JsonField(object, "type");
        file.downloadUrl = JsonField(object, "download_url");
        if (!file.name.empty() && !file.type.empty()) {
            files.push_back(std::move(file));
        }
    }
    return files;
}

bool HttpsGet(const std::string& url, int timeoutMs, std::string& out, std::string& error) {
    out.clear();
    if (!url.starts_with("https://")) {
        error = "адрес должен быть https";
        return false;
    }
    const auto rest = url.substr(8);
    const auto slash = rest.find('/');
    if (slash == std::string::npos) {
        error = "в адресе нет пути";
        return false;
    }
    const auto host = Wide(rest.substr(0, slash));
    const auto path = Wide(rest.substr(slash));
    HINTERNET session = WinHttpOpen(L"Tolmach/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        error = "не удалось открыть WinHTTP";
        return false;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET connect = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     WINHTTP_FLAG_SECURE)
                                : nullptr;
    bool ok = false;
    if (request) {
        const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(request, headers, static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0;
            DWORD statusSize = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                &statusSize, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) {
                DWORD available = 0;
                while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                    if (out.size() + available > 32u * 1024 * 1024) {
                        error = "ответ больше 32 МБ";
                        out.clear();
                        break;
                    }
                    std::string chunk(available, '\0');
                    DWORD read = 0;
                    if (!WinHttpReadData(request, chunk.data(), available, &read)) {
                        break;
                    }
                    chunk.resize(read);
                    out += chunk;
                }
                ok = !out.empty();
            } else {
                error = "GitHub ответил кодом " + std::to_string(status);
            }
        } else {
            error = "нет ответа от GitHub";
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

std::string Setting(const std::filesystem::path& root, const char* key, const char* fallback) {
    std::ifstream in(root / "settings.txt");
    std::string line;
    const std::string prefix = std::string(key) + "=";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.starts_with(prefix)) {
            auto value = line.substr(prefix.size());
            return value.empty() ? fallback : value;
        }
    }
    return fallback;
}

}  // namespace

bool PullTranslations(const std::filesystem::path& root, std::string& status) {
    const auto settings = LoadCatalogSettings(root);
    const auto repo = Setting(root, "translationsRepo", "mindevis/Tolmach");
    const auto branch = Setting(root, "translationsBranch", "main");
    if (repo.find("..") != std::string::npos || repo.find('/') == std::string::npos) {
        status = "translationsRepo должен быть вида owner/repo.";
        return false;
    }
    const auto listUrl = "https://api.github.com/repos/" + repo + "/contents/Translations?ref=" + UrlEncode(branch);
    std::string listing;
    std::string error;
    if (!HttpsGet(listUrl, settings.timeoutMs, listing, error)) {
        status = "Папка Translations на GitHub недоступна: " + error;
        return false;
    }
    int folders = 0;
    int files = 0;
    for (const auto& item : ParseListing(listing)) {
        if (item.type != "dir" || !SafeName(item.name)) {
            continue;
        }
        const auto folderUrl =
            "https://api.github.com/repos/" + repo + "/contents/Translations/" + UrlEncode(item.name) + "?ref=" + UrlEncode(branch);
        std::string folderJson;
        if (!HttpsGet(folderUrl, settings.timeoutMs, folderJson, error)) {
            continue;
        }
        const auto local = root / "cache" / "Translations" / std::filesystem::path(Wide(item.name));
        std::uint32_t nexusId = 0;
        for (const auto& file : ParseListing(folderJson)) {
            if (file.type != "file" || !SafeName(file.name) || file.downloadUrl.empty()) {
                continue;
            }
            if (file.name != "mod.json" && !TranslationFile(file.name)) {
                continue;
            }
            std::string body;
            if (!HttpsGet(file.downloadUrl, settings.timeoutMs, body, error)) {
                continue;
            }
            if (!WriteFile(local / std::filesystem::path(Wide(file.name)), body)) {
                continue;
            }
            if (file.name == "mod.json") {
                nexusId = ReadNexusId(body);
            } else {
                ++files;
            }
        }
        if (nexusId == 0) {
            status += item.name + ": в mod.json нет nexusId. ";
            continue;
        }
        ++folders;
    }
    status = "С GitHub загружены переводы: папок " + std::to_string(folders) + ", файлов " + std::to_string(files) + ".";
    return folders > 0 || files > 0;
}

}  // namespace tolmach
