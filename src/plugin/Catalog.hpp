#pragma once

#include "core/Catalog.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace tolmach {

struct CatalogSettings {
    std::string catalogUrl;
    int timeoutMs = 20000;
};

struct RemoteCatalog {
    std::string status = "Каталог ещё не загружался.";
    std::vector<CatalogEntry> entries;
    bool busy = false;
};

CatalogSettings LoadCatalogSettings(const std::filesystem::path& root);
void SaveCatalogSettings(const std::filesystem::path& root, const CatalogSettings& settings);
bool RefreshCatalog(const std::filesystem::path& root, RemoteCatalog& catalog);
bool DownloadCatalogEntry(const std::filesystem::path& root, const CatalogEntry& entry, int timeoutMs, std::string& error);
const CatalogEntry* FindCatalogEntry(const RemoteCatalog& catalog, const std::string& id);

}  // namespace tolmach
