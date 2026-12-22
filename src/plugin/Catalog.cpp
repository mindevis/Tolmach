#include "plugin/Catalog.hpp"

#include "core/Hash.hpp"
#include "core/Package.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace tolmach {
namespace {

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

bool SplitHttps(const std::string& url, std::wstring& host, std::wstring& path) {
    if (!CatalogUrlOk(url)) {
        return false;
    }
    const auto rest = url.substr(8);
    const auto slash = rest.find('/');
    if (slash == std::string::npos || slash == 0) {
        return false;
    }
    host = Wide(rest.substr(0, slash));
    path = Wide(rest.substr(slash));
    return !host.empty() && !path.empty();
}

struct HttpResult {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string etag;
    std::string error;
};

HttpResult HttpsGet(const std::string& url, const std::string& etag, int timeoutMs, std::uint64_t maxBytes) {
    HttpResult result;
    std::wstring host;
    std::wstring path;
    if (!SplitHttps(url, host, path)) {
        result.error = "адрес должен быть https и содержать путь";
        return result;
    }
    HINTERNET session = WinHttpOpen(L"Tolmach/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        result.error = "не удалось открыть WinHTTP";
        return result;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);
    HINTERNET connect = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET request = connect ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                                     WINHTTP_FLAG_SECURE)
                                : nullptr;
    if (request) {
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect, sizeof(redirect));
        std::wstring headers;
        if (!etag.empty()) {
            headers = L"If-None-Match: " + Wide(etag);
        }
        const BOOL sent = WinHttpSendRequest(request, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                                             headers.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
        if (sent && WinHttpReceiveResponse(request, nullptr)) {
            DWORD status = 0;
            DWORD statusSize = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                                &statusSize, WINHTTP_NO_HEADER_INDEX);
            result.status = static_cast<int>(status);
            wchar_t etagBuffer[256]{};
            DWORD etagSize = sizeof(etagBuffer);
            if (WinHttpQueryHeaders(request, WINHTTP_QUERY_ETAG, WINHTTP_HEADER_NAME_BY_INDEX, etagBuffer, &etagSize, WINHTTP_NO_HEADER_INDEX)) {
                const int bytes = WideCharToMultiByte(CP_UTF8, 0, etagBuffer, -1, nullptr, 0, nullptr, nullptr);
                if (bytes > 1) {
                    result.etag.resize(bytes - 1);
                    WideCharToMultiByte(CP_UTF8, 0, etagBuffer, -1, result.etag.data(), bytes, nullptr, nullptr);
                }
            }
            if (status == 304) {
                result.ok = true;
            } else if (status == 200) {
                DWORD available = 0;
                bool tooBig = false;
                while (WinHttpQueryDataAvailable(request, &available) && available > 0) {
                    if (result.body.size() + available > maxBytes) {
                        tooBig = true;
                        break;
                    }
                    std::string chunk(available, '\0');
                    DWORD read = 0;
                    if (!WinHttpReadData(request, chunk.data(), available, &read)) {
                        break;
                    }
                    chunk.resize(read);
                    result.body += chunk;
                }
                if (tooBig) {
                    result.error = "ответ больше допустимого размера";
                    result.body.clear();
                } else {
                    result.ok = !result.body.empty();
                    if (!result.ok) {
                        result.error = "пустой ответ";
                    }
                }
            } else {
                result.error = "сервер ответил кодом " + std::to_string(status);
            }
        } else {
            result.error = "нет ответа от сервера каталога";
        }
    } else {
        result.error = "не удалось открыть запрос каталога";
    }
    if (request) {
        WinHttpCloseHandle(request);
    }
    if (connect) {
        WinHttpCloseHandle(connect);
    }
    WinHttpCloseHandle(session);
    return result;
}

std::string Trim(std::string text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

}  // namespace

CatalogSettings LoadCatalogSettings(const std::filesystem::path& root) {
    CatalogSettings settings;
    std::ifstream in(root / "settings.txt");
    std::string line;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.starts_with("catalogUrl=")) {
            settings.catalogUrl = Trim(line.substr(11));
        } else if (line.starts_with("timeoutMs=")) {
            settings.timeoutMs = std::atoi(line.substr(10).c_str());
        }
    }
    if (settings.timeoutMs < 3000) {
        settings.timeoutMs = 3000;
    }
    if (settings.timeoutMs > 120000) {
        settings.timeoutMs = 120000;
    }
    return settings;
}

void SaveCatalogSettings(const std::filesystem::path& root, const CatalogSettings& settings) {
    std::filesystem::create_directories(root);
    std::ofstream out(root / "settings.txt", std::ios::binary | std::ios::trunc);
    out << "catalogUrl=" << settings.catalogUrl << "\n";
    out << "timeoutMs=" << settings.timeoutMs << "\n";
}

bool RefreshCatalog(const std::filesystem::path& root, RemoteCatalog& catalog) {
    const auto settings = LoadCatalogSettings(root);
    const auto cache = root / "cache" / "catalog.json";
    const auto etagPath = root / "cache" / "catalog.etag";
    std::string json;
    if (settings.catalogUrl.empty()) {
        json = ReadFile(root / "catalog.json");
        if (json.empty()) {
            json = ReadFile(cache);
        }
        if (json.empty()) {
            catalog.entries.clear();
            catalog.status = "Адрес каталога не задан. Укажите catalogUrl=https://... в SKSE/Plugins/Tolmach/settings.txt или положите catalog.json.";
            return false;
        }
    } else if (!CatalogUrlOk(settings.catalogUrl)) {
        catalog.status = "catalogUrl должен начинаться с https://";
        return false;
    } else {
        const auto etag = ReadFile(etagPath);
        const auto response = HttpsGet(settings.catalogUrl, etag, settings.timeoutMs, 4ull * 1024 * 1024);
        if (response.ok && response.status == 304) {
            json = ReadFile(cache);
            catalog.status = "Каталог не изменился, используется сохранённая копия.";
        } else if (response.ok) {
            json = response.body;
            WriteFile(cache, json);
            if (!response.etag.empty()) {
                WriteFile(etagPath, response.etag);
            }
        } else {
            json = ReadFile(cache);
            if (json.empty()) {
                catalog.status = "Каталог недоступен: " + response.error;
                return false;
            }
            catalog.status = "Каталог недоступен, показана последняя удачная копия. " + response.error;
        }
    }
    const auto parsed = ParseCatalog(json);
    if (!parsed.ok) {
        catalog.status = "Каталог повреждён: " + parsed.error;
        return false;
    }
    catalog.entries = parsed.entries;
    if (catalog.status.find("недоступен") == std::string::npos && catalog.status.find("не изменился") == std::string::npos) {
        catalog.status = "Каталог загружен. Записей: " + std::to_string(catalog.entries.size()) + ".";
    }
    return true;
}

bool DownloadCatalogEntry(const std::filesystem::path& root, const CatalogEntry& entry, int timeoutMs, std::string& error) {
    if (!CatalogIdOk(entry.id) || !CatalogUrlOk(entry.downloadUrl)) {
        error = "запись каталога нельзя скачать";
        return false;
    }
    const auto limit = entry.size > 0 ? entry.size : 32ull * 1024 * 1024;
    if (limit > 32ull * 1024 * 1024) {
        error = "пакет больше 32 МБ";
        return false;
    }
    const auto response = HttpsGet(entry.downloadUrl, {}, timeoutMs, 32ull * 1024 * 1024);
    if (!response.ok) {
        error = response.error.empty() ? "загрузка не удалась" : response.error;
        return false;
    }
    if (entry.size > 0 && response.body.size() != entry.size) {
        error = "размер файла не совпал с каталогом";
        return false;
    }
    if (!Sha256Equals(response.body, entry.sha256)) {
        error = "SHA-256 файла не совпал с каталогом. Файл не сохранён.";
        return false;
    }
    const auto loaded = ParsePackage(response.body);
    if (!loaded.ok) {
        error = "скачанный файл не является пакетом Tolmach: " + loaded.error;
        return false;
    }
    const auto packages = root / "packages";
    std::filesystem::create_directories(packages);
    const auto target = packages / (entry.id + ".json");
    const auto partial = packages / (entry.id + ".json.part");
    if (std::filesystem::exists(target)) {
        std::filesystem::create_directories(root / "cache");
        std::error_code copyError;
        std::filesystem::copy_file(target, root / "cache" / (entry.id + ".prev.json"), std::filesystem::copy_options::overwrite_existing,
                                   copyError);
    }
    if (!WriteFile(partial, response.body)) {
        error = "не удалось записать временный файл";
        std::filesystem::remove(partial);
        return false;
    }
    std::error_code renameError;
    std::filesystem::rename(partial, target, renameError);
    if (renameError) {
        std::filesystem::remove(target);
        std::filesystem::rename(partial, target, renameError);
    }
    if (renameError) {
        std::filesystem::remove(partial);
        error = "не удалось сохранить пакет";
        return false;
    }
    return true;
}

const CatalogEntry* FindCatalogEntry(const RemoteCatalog& catalog, const std::string& id) {
    for (const auto& entry : catalog.entries) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

}  // namespace tolmach
