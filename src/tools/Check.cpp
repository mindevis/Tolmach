#include "core/Package.hpp"

#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) {
        std::wcerr << L"tolmach-check <package.json|file.xml|file.sst>\n";
        return 2;
    }
    const std::wstring path = argv[1];
    auto loaded = tolmach::LoadPackageFile(path);
    if (!loaded.ok) {
        std::ifstream in(path, std::ios::binary);
        std::ostringstream buffer;
        buffer << in.rdbuf();
        const auto text = buffer.str();
        if (tolmach::LooksLikeDsd(text)) {
            loaded = tolmach::LoadDsdFile(path, "SkyUI_SE.esp");
        } else if (tolmach::LooksLikeXtranslatorXml(text) || path.ends_with(L".sst") || path.ends_with(L".xml")) {
            loaded = tolmach::LoadXtranslatorFile(path);
        }
    }
    if (!loaded.ok) {
        std::cerr << loaded.error << "\n";
        return 1;
    }
    std::cout << loaded.package.format << " " << loaded.package.language << " entries " << loaded.package.entries.size()
              << " target " << loaded.package.targetPlugin << "\n";
    std::map<std::string, int> owners;
    for (const auto& entry : loaded.package.entries) {
        owners[entry.ownerPlugin]++;
    }
    for (const auto& [owner, count] : owners) {
        std::cout << "owner " << owner << " " << count << "\n";
    }
    return 0;
}
