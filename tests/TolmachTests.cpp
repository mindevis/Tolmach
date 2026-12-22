#include "core/Catalog.hpp"
#include "core/FileRead.hpp"
#include "core/Hash.hpp"
#include "core/ModMeta.hpp"
#include "core/Package.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

namespace {

int g_failed = 0;

void Expect(bool ok, const char* name) {
    if (!ok) {
        std::cerr << "FAIL " << name << "\n";
        ++g_failed;
    } else {
        std::cout << "OK " << name << "\n";
    }
}

std::string ReadAll(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

void AppendU32(std::string& out, std::uint32_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
    out.push_back(static_cast<char>((value >> 16) & 0xFF));
    out.push_back(static_cast<char>((value >> 24) & 0xFF));
}

void AppendU16(std::string& out, std::uint16_t value) {
    out.push_back(static_cast<char>(value & 0xFF));
    out.push_back(static_cast<char>((value >> 8) & 0xFF));
}

void AppendWide(std::string& out, const std::wstring& text) {
    AppendU32(out, static_cast<std::uint32_t>(text.size() * 2));
    for (wchar_t ch : text) {
        AppendU16(out, static_cast<std::uint16_t>(ch));
    }
}

std::filesystem::path WriteSst() {
    std::string data = "SSU9";
    data.push_back('\0');
    AppendU32(data, 3);
    AppendWide(data, L"Skyrim.esm");
    AppendWide(data, L"Dawnguard.esm");
    AppendWide(data, L"Alternate Start.esp");
    AppendU32(data, 0);
    auto add = [&](std::uint32_t form, const char* record, const char* field, const std::wstring& source, const std::wstring& dest) {
        data.push_back('\0');
        AppendU32(data, 0);
        AppendU32(data, form);
        data.append(record, 4);
        data.append(field, 4);
        AppendU16(data, 0);
        AppendU16(data, 0);
        AppendU32(data, 0);
        data.push_back('\0');
        data.push_back('\0');
        AppendWide(data, source);
        AppendWide(data, dest);
    };
    add(0x00000800, "WEAP", "FULL", L"Iron Sword", L"Zheleznyi mech");
    add(0x02000801, "INFO", "RNAM", L"Hello", L"Privet");
    const auto path = std::filesystem::temp_directory_path() / "tolmach-masters.sst";
    std::ofstream out(path, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return path;
}

}  // namespace

int main() {
    const auto root = std::filesystem::path(__FILE__).parent_path();
    Expect(tolmach::Sha256Hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 abc");
    Expect(tolmach::Sha256Equals("abc", "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"), "sha256 case");
    Expect(!tolmach::Sha256Equals("abc", "00"), "sha256 reject");

    const auto package = tolmach::ParsePackage(ReadAll(root / "package-sample.json"));
    Expect(package.ok && package.package.entries.size() == 1 && package.package.entries[0].localFormId == "000800", "package parse");

    auto damaged = tolmach::ParsePackage("{");
    Expect(!damaged.ok, "damaged package");

    auto future = ReadAll(root / "package-sample.json");
    const auto pos = future.find("0.1.0");
    if (pos != std::string::npos) {
        future.replace(pos, 5, "9.9.9");
    }
    auto incompatible = tolmach::ParsePackage(future);
    Expect(!incompatible.ok, "incompatible version");

    const auto catalog = tolmach::ParseCatalog(ReadAll(root / "catalog-sample.json"));
    if (!catalog.ok) {
        std::cerr << catalog.error << "\n";
    }
    Expect(catalog.ok && catalog.entries.size() == 1 && catalog.entries[0].id == "sample-ru", "catalog parse");
    Expect(!tolmach::ParseCatalog("{\"schema\":1}").ok, "catalog missing packages");
    Expect(!tolmach::CatalogUrlOk("http://example.invalid/a.json"), "catalog https only");
    Expect(!tolmach::CatalogIdOk("../secret"), "catalog id");

    const auto sstPath = WriteSst();
    const auto sst = tolmach::LoadXtranslatorFile(sstPath.wstring());
    Expect(sst.ok && sst.package.entries.size() == 2, "sst parse");
    if (sst.ok && sst.package.entries.size() == 2) {
        Expect(sst.package.entries[0].ownerPlugin == "Skyrim.esm", "sst master owner");
        Expect(sst.package.entries[1].ownerPlugin == "Alternate Start.esp", "sst plugin owner");
        Expect(sst.package.entries[1].field == "RNAM", "sst rnam field");
    }
    std::filesystem::remove(sstPath);

    const auto xml = tolmach::LoadXtranslatorFile((root / "xtranslator-sample.xml").wstring());
    Expect(xml.ok && !xml.package.entries.empty(), "xml parse");
    std::string nested;
    for (int i = 0; i < 40; ++i) {
        nested += "[";
    }
    for (int i = 0; i < 40; ++i) {
        nested += "]";
    }
    const auto deep = tolmach::ParsePackage(nested);
    Expect(!deep.ok && deep.error.find("вложен") != std::string::npos, "json depth");
    Expect(!tolmach::SafeFileName("../secret.json"), "unsafe package name");
    Expect(!tolmach::SafeFileName("folder/name.json"), "package name slash");
    Expect(tolmach::SafeFileName("sample-ru"), "safe package name");
    const auto oversized = std::filesystem::temp_directory_path() / "tolmach-oversize.bin";
    {
        std::ofstream out(oversized, std::ios::binary);
        out << "0123456789abcdef";
    }
    std::string limited;
    std::string limitError;
    Expect(!tolmach::ReadFileLimited(oversized.wstring(), 8, limited, limitError), "read size cap");
    std::filesystem::remove(oversized);

    Expect(tolmach::NexusIdFromFileName("272_alternate start_english_russian.sst") == 272, "nexus id from filename");
    Expect(tolmach::NexusIdFromFileName("272-translation.xml") == 272, "nexus id dash");
    Expect(tolmach::NexusIdFromFileName("translation.sst") == 0, "filename without nexus id");
    Expect(tolmach::ReadNexusId("{\"nexusId\": 3863}") == 3863, "nexus id");
    Expect(tolmach::TranslationBelongsToMod(3863, 3863), "nexus match");
    Expect(!tolmach::TranslationBelongsToMod(3863, 1), "nexus mismatch ignores folder name");

    if (g_failed) {
        std::cerr << g_failed << " failed\n";
        return 1;
    }
    std::cout << "all passed\n";
    return 0;
}
