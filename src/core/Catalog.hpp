#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tolmach {

struct CatalogEntry {
    std::string id;
    std::string name;
    std::string author;
    std::string language;
    std::string targetPlugin;
    std::string version;
    std::string downloadUrl;
    std::string sha256;
    std::string minTolmach;
    std::uint64_t size = 0;
};

struct CatalogResult {
    bool ok = false;
    std::string error;
    std::vector<CatalogEntry> entries;
};

CatalogResult ParseCatalog(const std::string& json);
bool CatalogIdOk(const std::string& id);
bool CatalogUrlOk(const std::string& url);

}  // namespace tolmach
