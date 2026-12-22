#include "plugin/Languages.hpp"

#include <Windows.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fstream>

namespace tolmach {
namespace {

struct LanguageName {
    const char* token;
    const char* code;
};

constexpr LanguageName kLanguages[] = {
    {"english", "en"},   {"en", "en"},       {"french", "fr"},     {"fr", "fr"},     {"german", "de"},
    {"de", "de"},        {"italian", "it"},  {"it", "it"},         {"spanish", "es"}, {"es", "es"},
    {"polish", "pl"},    {"pl", "pl"},       {"czech", "cs"},      {"cs", "cs"},     {"russian", "ru"},
    {"ru", "ru"},        {"japanese", "ja"}, {"ja", "ja"},         {"chinese", "zh"}, {"zh", "zh"},
    {"korean", "ko"},    {"ko", "ko"},       {"portuguese", "pt"}, {"pt", "pt"},     {"brazilian", "pt"},
    {"ukrainian", "uk"}, {"uk", "uk"},       {"turkish", "tr"},    {"tr", "tr"},
};

std::string Lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return text;
}

void AddCode(std::vector<std::string>& codes, const std::string& code) {
    if (code.empty()) {
        return;
    }
    if (std::find(codes.begin(), codes.end(), code) == codes.end()) {
        codes.push_back(code);
    }
}

std::string CodeFromToken(const std::string& token) {
    const auto lower = Lower(token);
    for (const auto& item : kLanguages) {
        if (lower == item.token) {
            return item.code;
        }
    }
    return {};
}

std::string LanguageFromFileName(const std::string& fileName) {
    const auto lower = Lower(fileName);
    const auto dot = lower.rfind('.');
    if (dot == std::string::npos) {
        return {};
    }
    const auto ext = lower.substr(dot);
    if (ext != ".txt" && ext != ".strings" && ext != ".dlstrings" && ext != ".ilstrings") {
        return {};
    }
    const auto stem = lower.substr(0, dot);
    const auto split = stem.rfind('_');
    if (split == std::string::npos || split + 1 >= stem.size()) {
        return {};
    }
    const auto token = stem.substr(split + 1);
    const auto code = CodeFromToken(token);
    if (code.empty() || token.size() < 4) {
        return {};
    }
    if (ext == ".txt" && (stem.rfind("readme", 0) == 0 || stem.rfind("license", 0) == 0 || stem.rfind("changelog", 0) == 0)) {
        return {};
    }
    return code;
}

bool ReadBytes(const std::filesystem::path& path, std::uint64_t offset, std::size_t size, std::string& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    in.seekg(static_cast<std::streamoff>(offset));
    out.assign(size, '\0');
    in.read(out.data(), static_cast<std::streamsize>(size));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return !out.empty();
}

std::uint32_t U32(const std::string& data, std::size_t pos) {
    return static_cast<unsigned char>(data[pos]) | (static_cast<unsigned char>(data[pos + 1]) << 8) |
           (static_cast<unsigned char>(data[pos + 2]) << 16) | (static_cast<unsigned char>(data[pos + 3]) << 24);
}

void CollectBsaLanguages(const std::filesystem::path& path, std::vector<std::string>& codes) {
    std::string header;
    if (!ReadBytes(path, 0, 36, header) || header.size() < 36 || header.compare(0, 4, "BSA\0", 4) != 0) {
        return;
    }
    const auto version = U32(header, 4);
    const auto folderCount = U32(header, 16);
    const auto fileCount = U32(header, 20);
    const auto totalFileNames = U32(header, 28);
    if (folderCount > 100000 || fileCount > 500000 || totalFileNames > 16 * 1024 * 1024) {
        return;
    }
    const std::size_t folderRecord = version >= 105 ? 24 : 16;
    std::string table;
    if (!ReadBytes(path, 36, folderCount * folderRecord, table) || table.size() < folderCount * folderRecord) {
        return;
    }
    std::uint64_t cursor = 36 + folderCount * folderRecord;
    for (std::uint32_t folder = 0; folder < folderCount; ++folder) {
        const auto countPos = folder * folderRecord + 8;
        const auto fileRecords = U32(table, countPos);
        std::string nameLen;
        if (!ReadBytes(path, cursor, 1, nameLen) || nameLen.empty()) {
            return;
        }
        const auto length = static_cast<unsigned char>(nameLen[0]);
        cursor += 1 + length + static_cast<std::uint64_t>(fileRecords) * 16;
    }
    std::string names;
    if (!ReadBytes(path, cursor, totalFileNames, names)) {
        return;
    }
    std::string current;
    for (unsigned char ch : names) {
        if (ch == 0) {
            AddCode(codes, LanguageFromFileName(current));
            current.clear();
        } else {
            current.push_back(static_cast<char>(ch));
        }
    }
    AddCode(codes, LanguageFromFileName(current));
}

void CollectLooseLanguages(const std::filesystem::path& dir, std::vector<std::string>& codes) {
    if (dir.empty() || !std::filesystem::exists(dir)) {
        return;
    }
    std::error_code error;
    for (const auto& item : std::filesystem::recursive_directory_iterator(dir, error)) {
        if (error || !item.is_regular_file()) {
            continue;
        }
        const auto name = item.path().filename().string();
        AddCode(codes, LanguageFromFileName(name));
        if (Lower(item.path().extension().string()) == ".bsa" && Lower(name).find("texture") == std::string::npos) {
            CollectBsaLanguages(item.path(), codes);
        }
    }
}

bool PluginLocalized(const std::filesystem::path& path) {
    std::string header;
    if (!ReadBytes(path, 0, 12, header) || header.size() < 12) {
        return false;
    }
    return (U32(header, 8) & 0x80) != 0;
}

void CountScripts(const std::string& text, int& latin, int& cyrillic, int& kana, int& cjk, int& hangul) {
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (ch < 0x80) {
            if (std::isalpha(ch)) {
                ++latin;
            }
            ++i;
            continue;
        }
        if ((ch & 0xE0) == 0xC0 && i + 1 < text.size()) {
            const unsigned char next = static_cast<unsigned char>(text[i + 1]);
            const int cp = ((ch & 0x1F) << 6) | (next & 0x3F);
            if (cp >= 0x0400 && cp <= 0x04FF) {
                ++cyrillic;
            } else if (cp >= 0x00C0 && cp <= 0x024F) {
                ++latin;
            }
            i += 2;
            continue;
        }
        if ((ch & 0xF0) == 0xE0 && i + 2 < text.size()) {
            const unsigned char b1 = static_cast<unsigned char>(text[i + 1]);
            const unsigned char b2 = static_cast<unsigned char>(text[i + 2]);
            const int cp = ((ch & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
            if (cp >= 0x3040 && cp <= 0x30FF) {
                ++kana;
            } else if (cp >= 0x4E00 && cp <= 0x9FFF) {
                ++cjk;
            } else if (cp >= 0xAC00 && cp <= 0xD7AF) {
                ++hangul;
            }
            i += 3;
            continue;
        }
        ++i;
    }
}

std::string DecodeSample(const std::string& raw) {
    bool utf8 = true;
    for (std::size_t i = 0; i < raw.size();) {
        const unsigned char ch = static_cast<unsigned char>(raw[i]);
        if (ch < 0x80) {
            ++i;
            continue;
        }
        std::size_t need = 0;
        if ((ch & 0xE0) == 0xC0) {
            need = 1;
        } else if ((ch & 0xF0) == 0xE0) {
            need = 2;
        } else {
            utf8 = false;
            break;
        }
        if (i + need >= raw.size()) {
            utf8 = false;
            break;
        }
        for (std::size_t n = 1; n <= need; ++n) {
            if ((static_cast<unsigned char>(raw[i + n]) & 0xC0) != 0x80) {
                utf8 = false;
            }
        }
        i += need + 1;
    }
    if (utf8) {
        return raw;
    }
    const int wideSize = MultiByteToWideChar(1251, 0, raw.data(), static_cast<int>(raw.size()), nullptr, 0);
    if (wideSize <= 0) {
        return raw;
    }
    std::wstring wide(wideSize, L'\0');
    MultiByteToWideChar(1251, 0, raw.data(), static_cast<int>(raw.size()), wide.data(), wideSize);
    const int utfSize = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, nullptr, 0, nullptr, nullptr);
    std::string utf8Text(utfSize, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, utf8Text.data(), utfSize, nullptr, nullptr);
    return utf8Text;
}

int WordHits(const std::string& text, const char* const* words, std::size_t count) {
    int hits = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (text.find(words[i]) != std::string::npos) {
            ++hits;
        }
    }
    return hits;
}

std::string ClassifyPlugin(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::string sample;
    std::string phrase;
    int phrases = 0;
    char ch = 0;
    while (in.get(ch) && sample.size() < 24000 && phrases < 80) {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte >= 32 && byte != 127) {
            phrase.push_back(ch);
            continue;
        }
        if (phrase.size() >= 16 && phrase.find(' ') != std::string::npos) {
            sample += DecodeSample(phrase);
            sample.push_back(' ');
            ++phrases;
        }
        phrase.clear();
    }
    if (phrases < 2) {
        return {};
    }
    return ClassifyTextLanguage(sample);
}

std::string ClassifySampleBody(const std::string& sample) {
    int latin = 0;
    int cyrillic = 0;
    int kana = 0;
    int cjk = 0;
    int hangul = 0;
    CountScripts(sample, latin, cyrillic, kana, cjk, hangul);
    if (hangul > 20 && hangul >= latin && hangul >= cyrillic) {
        return "ko";
    }
    if (kana > 10) {
        return "ja";
    }
    if (cjk > 20 && cjk > latin) {
        return "zh";
    }
    if (cyrillic > 30 && cyrillic > latin) {
        if (sample.find("\xD1\x96") != std::string::npos || sample.find("\xD1\x97") != std::string::npos ||
            sample.find("\xD1\x94") != std::string::npos) {
            return "uk";
        }
        return "ru";
    }
    if (latin < 40) {
        return {};
    }
    const auto lower = Lower(sample);
    static const char* kEnglish[] = {" the ", " and ", " of ", " to ", " for "};
    static const char* kFrench[] = {" le ", " la ", " les ", " des ", " une "};
    static const char* kGerman[] = {" der ", " die ", " das ", " und ", " nicht "};
    static const char* kSpanish[] = {" el ", " los ", " las ", " del ", " para "};
    static const char* kItalian[] = {" il ", " della ", " gli ", " che ", " per "};
    static const char* kPolish[] = {" nie ", " jest ", " oraz ", " się ", " przez "};
    struct Score {
        const char* code;
        int hits;
    } scores[] = {
        {"en", WordHits(lower, kEnglish, 5)}, {"fr", WordHits(lower, kFrench, 5)}, {"de", WordHits(lower, kGerman, 5)},
        {"es", WordHits(lower, kSpanish, 5)}, {"it", WordHits(lower, kItalian, 5)}, {"pl", WordHits(lower, kPolish, 5)},
    };
    const Score* best = &scores[0];
    for (const auto& score : scores) {
        if (score.hits > best->hits) {
            best = &score;
        }
    }
    return best->hits >= 2 ? best->code : std::string{};
}

std::filesystem::path FindPlugin(const std::filesystem::path& modDir, const std::filesystem::path& gameData,
                                 const std::string& plugin) {
    if (!modDir.empty()) {
        std::error_code error;
        for (const auto& item : std::filesystem::recursive_directory_iterator(modDir, error)) {
            if (!error && item.is_regular_file() && Lower(item.path().filename().string()) == Lower(plugin)) {
                return item.path();
            }
        }
    }
    const auto deployed = gameData / plugin;
    if (std::filesystem::exists(deployed)) {
        return deployed;
    }
    return {};
}

std::filesystem::path GameDataDir() {
    wchar_t buffer[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, buffer, MAX_PATH)) {
        return {};
    }
    return std::filesystem::path(buffer).parent_path() / "Data";
}

}  // namespace

std::string NormalizeLanguage(std::string language) {
    auto code = CodeFromToken(language);
    if (!code.empty()) {
        return code;
    }
    language = Lower(std::move(language));
    if (language.size() >= 2 && language.size() <= 8) {
        return language;
    }
    return language;
}

std::string ClassifyTextLanguage(const std::string& text) {
    if (text.size() < 24) {
        return {};
    }
    return ClassifySampleBody(text);
}

std::vector<std::string> DetectModLanguages(const std::filesystem::path& modDir, const std::vector<std::string>& plugins) {
    std::vector<std::string> codes;
    CollectLooseLanguages(modDir, codes);
    const auto gameData = GameDataDir();
    for (const auto& plugin : plugins) {
        const auto path = FindPlugin(modDir, gameData, plugin);
        if (path.empty()) {
            continue;
        }
        const auto stem = path.stem().string();
        for (const auto& item : kLanguages) {
            if (std::strlen(item.token) < 4) {
                continue;
            }
            for (const auto* ext : {".strings", ".dlstrings", ".ilstrings"}) {
                const auto file = stem + "_" + item.token + ext;
                if (std::filesystem::exists(path.parent_path() / "Strings" / file) ||
                    std::filesystem::exists(gameData / "Strings" / file)) {
                    AddCode(codes, item.code);
                }
            }
        }
        if (!codes.empty()) {
            continue;
        }
        if (PluginLocalized(path)) {
            continue;
        }
        AddCode(codes, ClassifyPlugin(path));
    }
    std::sort(codes.begin(), codes.end());
    return codes;
}

}  // namespace tolmach
