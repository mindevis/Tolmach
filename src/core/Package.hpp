#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tolmach {

struct Entry {
    std::string ownerPlugin;
    std::string localFormId;
    std::string targetPlugin;
    std::string recordType;
    std::string field;
    std::uint32_t index = 0;
    std::uint32_t rawFormId = 0;
    std::string source;
    std::string translation;
    std::string editorId;
    bool hasSource = true;
    bool dsdForm = false;
    bool hasConditions = false;
    bool dictionary = false;
};

struct Package {
    int schema = 0;
    std::string id;
    std::string name;
    std::string author;
    std::string language;
    std::string version;
    std::string minTolmach;
    std::string targetPlugin;
    std::string format = "tolmach";
    std::string folder;
    std::uint32_t nexusId = 0;
    bool external = false;
    std::vector<Entry> entries;
};

struct LoadResult {
    bool ok = false;
    std::string error;
    Package package;
};

LoadResult LoadPackageFile(const std::wstring& path);
LoadResult ParsePackage(const std::string& json);
LoadResult LoadDsdFile(const std::wstring& path, const std::string& pluginFolder);
bool LooksLikeDsd(const std::string& json);
LoadResult LoadXtranslatorFile(const std::wstring& path);
bool LooksLikeXtranslatorXml(const std::string& text);
bool VersionLess(const std::string& left, const std::string& right);
std::string NormalizeNewlines(std::string text);

}  // namespace tolmach
