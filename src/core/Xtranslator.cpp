#include "core/Package.hpp"

#include "core/FileRead.hpp"

#include <Windows.h>

#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace tolmach {
namespace {

std::string ReadAll(const std::wstring& path, std::string& error) {
    std::string text;
    if (!ReadFileLimited(path, kMaxPackageBytes, text, error)) {
        if (error == "не удалось открыть файл") {
            error = "не удалось открыть файл xTranslator";
        } else if (error == "файл больше допустимого размера") {
            error = "файл xTranslator больше 32 МБ";
        }
        return {};
    }
    return text;
}

std::string DecodeXml(std::string text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            continue;
        }
        const auto end = text.find(';', i + 1);
        if (end == std::string::npos) {
            out.push_back(text[i]);
            continue;
        }
        const auto entity = text.substr(i + 1, end - i - 1);
        if (entity == "amp") {
            out.push_back('&');
        } else if (entity == "lt") {
            out.push_back('<');
        } else if (entity == "gt") {
            out.push_back('>');
        } else if (entity == "quot") {
            out.push_back('"');
        } else if (entity == "apos") {
            out.push_back('\'');
        } else if (!entity.empty() && entity[0] == '#') {
            const bool hex = entity.size() > 1 && (entity[1] == 'x' || entity[1] == 'X');
            const auto code = std::strtoul(entity.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10);
            if (code < 0x80) {
                out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
                out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
        } else {
            out.append(text, i, end - i + 1);
        }
        i = end;
    }
    return out;
}

std::string TagText(const std::string& block, const char* tag) {
    const std::string open = std::string("<") + tag;
    auto pos = block.find(open);
    if (pos == std::string::npos) {
        return {};
    }
    pos = block.find('>', pos);
    if (pos == std::string::npos) {
        return {};
    }
    const std::string close = std::string("</") + tag + ">";
    const auto end = block.find(close, pos + 1);
    if (end == std::string::npos) {
        return {};
    }
    return DecodeXml(block.substr(pos + 1, end - pos - 1));
}

std::string Attr(const std::string& tag, const char* name) {
    const std::string key = std::string(name) + "=\"";
    const auto pos = tag.find(key);
    if (pos == std::string::npos) {
        return {};
    }
    const auto start = pos + key.size();
    const auto end = tag.find('"', start);
    if (end == std::string::npos) {
        return {};
    }
    return tag.substr(start, end - start);
}

std::string PluginFromName(std::string name) {
    const auto slash = name.find_last_of("\\/");
    if (slash != std::string::npos) {
        name = name.substr(slash + 1);
    }
    return name;
}

bool SplitRec(const std::string& rec, std::string& recordType, std::string& field) {
    if (rec.size() != 9 || rec[4] != ':') {
        return false;
    }
    recordType = rec.substr(0, 4);
    field = rec.substr(5, 4);
    while (!recordType.empty() && recordType.back() == ' ') {
        recordType.pop_back();
    }
    while (!field.empty() && field.back() == ' ') {
        field.pop_back();
    }
    return !recordType.empty() && !field.empty();
}

std::uint32_t ReadU32(const std::string& data, std::size_t& pos, bool& ok) {
    if (pos + 4 > data.size()) {
        ok = false;
        return 0;
    }
    const auto value = static_cast<std::uint32_t>(static_cast<unsigned char>(data[pos]) |
                                                 (static_cast<unsigned char>(data[pos + 1]) << 8) |
                                                 (static_cast<unsigned char>(data[pos + 2]) << 16) |
                                                 (static_cast<unsigned char>(data[pos + 3]) << 24));
    pos += 4;
    return value;
}

std::uint16_t ReadU16(const std::string& data, std::size_t& pos, bool& ok) {
    if (pos + 2 > data.size()) {
        ok = false;
        return 0;
    }
    const auto value = static_cast<std::uint16_t>(static_cast<unsigned char>(data[pos]) |
                                                 (static_cast<unsigned char>(data[pos + 1]) << 8));
    pos += 2;
    return value;
}

bool ReadByte(const std::string& data, std::size_t& pos, unsigned char& out) {
    if (pos >= data.size()) {
        return false;
    }
    out = static_cast<unsigned char>(data[pos++]);
    return true;
}

std::string ReadWide(const std::string& data, std::size_t& pos, bool& ok) {
    const auto bytes = ReadU32(data, pos, ok);
    if (!ok || bytes > 8 * 1024 * 1024 || pos + bytes > data.size() || (bytes % 2) != 0) {
        ok = false;
        return {};
    }
    std::wstring wide(bytes / 2, L'\0');
    for (std::size_t i = 0; i < wide.size(); ++i) {
        wide[i] = static_cast<wchar_t>(static_cast<unsigned char>(data[pos + i * 2]) |
                                       (static_cast<unsigned char>(data[pos + i * 2 + 1]) << 8));
    }
    pos += bytes;
    if (wide.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string utf8(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), size, nullptr, nullptr);
    return utf8;
}

void SkipWideList(const std::string& data, std::size_t& pos, bool& ok, bool withId) {
    const auto count = ReadU32(data, pos, ok);
    for (std::uint32_t i = 0; ok && i < count; ++i) {
        if (withId) {
            ReadU32(data, pos, ok);
        }
        ReadWide(data, pos, ok);
    }
}

std::vector<std::string> ReadWideList(const std::string& data, std::size_t& pos, bool& ok) {
    std::vector<std::string> items;
    const auto count = ReadU32(data, pos, ok);
    if (!ok || count > 512) {
        ok = false;
        return items;
    }
    for (std::uint32_t i = 0; ok && i < count; ++i) {
        items.push_back(PluginFromName(ReadWide(data, pos, ok)));
    }
    return items;
}

std::string OwnerFromMasters(const std::vector<std::string>& masters, std::uint32_t rawFormId, const std::string& targetPlugin) {
    if (masters.empty()) {
        return targetPlugin;
    }
    const auto index = rawFormId >> 24;
    if (index < masters.size() && !masters[index].empty()) {
        return masters[index];
    }
    return targetPlugin;
}

std::string StemPlugin(const std::wstring& path) {
    std::filesystem::path file(path);
    auto stem = file.stem().string();
    const auto lower = [&] {
        std::string text = stem;
        for (char& ch : text) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return text;
    }();
    for (const char* language : {"_english_", "_russian_", "_french_", "_german_", "_italian_", "_spanish_", "_polish_",
                                 "_czech_", "_japanese_", "_chinese_"}) {
        const auto pos = lower.find(language);
        if (pos != std::string::npos) {
            stem = stem.substr(0, pos);
            break;
        }
    }
    if (stem.find('.') == std::string::npos) {
        stem += ".esp";
    }
    return stem;
}

std::string LanguageFromStem(const std::wstring& path) {
    auto stem = std::filesystem::path(path).stem().string();
    for (char& ch : stem) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    const auto split = stem.rfind('_');
    if (split == std::string::npos) {
        return {};
    }
    return stem.substr(split + 1);
}

LoadResult ParseXml(const std::string& xml) {
    LoadResult result;
    if (xml.find("SSTXMLRessources") == std::string::npos) {
        result.error = "это не XML xTranslator";
        return result;
    }
    result.package.schema = 1;
    result.package.format = "xtranslator";
    result.package.version = "xTranslator";
    result.package.minTolmach = "0.1.0";
    result.package.targetPlugin = PluginFromName(TagText(xml, "Addon"));
    result.package.language = TagText(xml, "Dest");
    result.package.name = result.package.targetPlugin.empty() ? "xTranslator" : result.package.targetPlugin;
    std::size_t pos = 0;
    while (result.package.entries.size() < 200000) {
        const auto start = xml.find("<String", pos);
        if (start == std::string::npos) {
            break;
        }
        const auto tagEnd = xml.find('>', start);
        const auto close = xml.find("</String>", tagEnd == std::string::npos ? start : tagEnd);
        if (tagEnd == std::string::npos || close == std::string::npos) {
            result.error = "оборванная запись String в XML xTranslator";
            return result;
        }
        const auto tag = xml.substr(start, tagEnd - start + 1);
        const auto block = xml.substr(tagEnd + 1, close - tagEnd - 1);
        pos = close + 9;
        const auto source = NormalizeNewlines(TagText(block, "Source"));
        const auto dest = NormalizeNewlines(TagText(block, "Dest"));
        if (dest.empty() || dest == source) {
            continue;
        }
        std::string recordType;
        std::string field;
        if (!SplitRec(TagText(block, "REC"), recordType, field)) {
            continue;
        }
        Entry entry;
        entry.recordType = recordType;
        entry.field = field;
        entry.source = source;
        entry.translation = dest;
        entry.hasSource = !source.empty();
        entry.editorId = TagText(block, "EDID");
        entry.ownerPlugin = result.package.targetPlugin;
        entry.targetPlugin = result.package.targetPlugin;
        const auto recStart = block.find("<REC");
        if (recStart != std::string::npos) {
            const auto recEnd = block.find('>', recStart);
            if (recEnd != std::string::npos) {
                const auto id = Attr(block.substr(recStart, recEnd - recStart + 1), "id");
                if (!id.empty()) {
                    entry.index = static_cast<std::uint32_t>(std::strtoul(id.c_str(), nullptr, 10));
                }
            }
        }
        if (entry.editorId.size() == 10 && entry.editorId.front() == '[' && entry.editorId.back() == ']') {
            entry.rawFormId = static_cast<std::uint32_t>(std::strtoul(entry.editorId.substr(1, 8).c_str(), nullptr, 16));
            entry.dsdForm = entry.rawFormId != 0;
        }
        if (entry.editorId.empty() && !entry.dsdForm) {
            entry.dictionary = true;
        }
        result.package.entries.push_back(std::move(entry));
    }
    if (result.package.entries.empty()) {
        result.error = "в XML xTranslator нет строк перевода";
        return result;
    }
    result.ok = true;
    return result;
}

LoadResult ParseSst(const std::string& data, const std::wstring& path) {
    LoadResult result;
    if (data.size() < 4) {
        result.error = "файл SST слишком короткий";
        return result;
    }
    bool ok = true;
    std::size_t pos = 0;
    const auto header = ReadU32(data, pos, ok);
    int version = 0;
    if (header >= 0x32555353 && header <= 0x39555353) {
        version = static_cast<int>(header - 0x31555353);
    }
    if (version < 1) {
        result.error = "неизвестный заголовок SST";
        return result;
    }
    if (version > 3) {
        unsigned char flag = 0;
        if (!ReadByte(data, pos, flag)) {
            result.error = "оборван заголовок SST";
            return result;
        }
    }
    std::vector<std::string> masters;
    if (version > 7) {
        masters = ReadWideList(data, pos, ok);
    }
    if (version > 6) {
        SkipWideList(data, pos, ok, true);
    }
    if (!ok) {
        result.error = "оборван список SST";
        return result;
    }
    result.package.schema = 1;
    result.package.format = "xtranslator";
    result.package.version = "SST";
    result.package.minTolmach = "0.1.0";
    result.package.targetPlugin = StemPlugin(path);
    result.package.language = LanguageFromStem(path);
    result.package.name = std::filesystem::path(path).filename().string();
    while (pos < data.size() && result.package.entries.size() < 200000) {
        unsigned char listIndex = 0;
        if (!ReadByte(data, pos, listIndex)) {
            break;
        }
        std::uint32_t formId = 0;
        std::string recordType;
        std::string field;
        std::uint16_t index = 0;
        if (version > 1) {
            ReadU32(data, pos, ok);
            formId = ReadU32(data, pos, ok);
            if (version > 4) {
                if (pos + 4 > data.size()) {
                    ok = false;
                    break;
                }
                recordType.assign(data, pos, 4);
                pos += 4;
            }
            if (pos + 4 > data.size()) {
                ok = false;
                break;
            }
            field.assign(data, pos, 4);
            pos += 4;
            if (version > 2) {
                index = ReadU16(data, pos, ok);
            }
            if (version > 3) {
                ReadU16(data, pos, ok);
                ReadU32(data, pos, ok);
            }
            if (version > 5) {
                unsigned char colab = 0;
                if (!ReadByte(data, pos, colab)) {
                    ok = false;
                    break;
                }
            }
        }
        unsigned char params = 0;
        if (!ReadByte(data, pos, params)) {
            ok = false;
            break;
        }
        const auto source = NormalizeNewlines(ReadWide(data, pos, ok));
        const auto dest = NormalizeNewlines(ReadWide(data, pos, ok));
        if (!ok) {
            result.error = "оборванная строка SST";
            return result;
        }
        if (dest.empty() || dest == source || (params & 0x80) != 0) {
            continue;
        }
        while (!recordType.empty() && (recordType.back() == ' ' || recordType.back() == '\0')) {
            recordType.pop_back();
        }
        while (!field.empty() && (field.back() == ' ' || field.back() == '\0')) {
            field.pop_back();
        }
        Entry entry;
        entry.recordType = recordType;
        entry.field = field;
        entry.index = index;
        entry.source = source;
        entry.translation = dest;
        entry.hasSource = !source.empty();
        entry.ownerPlugin = OwnerFromMasters(masters, formId, result.package.targetPlugin);
        entry.targetPlugin = result.package.targetPlugin;
        entry.rawFormId = formId;
        entry.dsdForm = formId != 0;
        entry.dictionary = formId == 0;
        if (entry.field.empty()) {
            entry.dictionary = true;
        }
        result.package.entries.push_back(std::move(entry));
    }
    if (result.package.entries.empty()) {
        result.error = "в SST нет строк перевода";
        return result;
    }
    result.ok = true;
    return result;
}

}  // namespace

bool LooksLikeXtranslatorXml(const std::string& text) {
    return text.find("SSTXMLRessources") != std::string::npos;
}

LoadResult LoadXtranslatorFile(const std::wstring& path) {
    LoadResult result;
    std::string error;
    const auto data = ReadAll(path, error);
    if (!error.empty()) {
        result.error = error;
        return result;
    }
    if (data.size() > 32 * 1024 * 1024) {
        result.error = "файл xTranslator больше 32 МБ";
        return result;
    }
    const auto ext = std::filesystem::path(path).extension().string();
    if (_stricmp(ext.c_str(), ".sst") == 0) {
        return ParseSst(data, path);
    }
    return ParseXml(data);
}

}  // namespace tolmach
