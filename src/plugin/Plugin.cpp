#include <SKSE/SKSE.h>

#include <RE/I/InputEvent.h>

#include "MagelightUI_Mod.h"
#include "PrismaUI_API.h"
#include "SKSEMenuFramework.h"
#include "core/FileRead.hpp"
#include "core/ModMeta.hpp"
#include "core/Package.hpp"
#include "plugin/Catalog.hpp"
#include "plugin/Languages.hpp"
#include "plugin/Mods.hpp"
#include "plugin/Translations.hpp"

#include <Windows.h>
#include <winhttp.h>

#include <RE/B/BGSMessage.h>
#include <RE/B/BSTHashMap.h>
#include <RE/M/MenuTopicManager.h>
#include <RE/RTTI.h>
#include <RE/S/State.h>
#include <RE/T/TESDataHandler.h>
#include <RE/T/TESDescription.h>
#include <RE/T/TESFile.h>
#include <RE/T/TESForm.h>
#include <RE/T/TESFullName.h>
#include <RE/T/TESObjectACTI.h>
#include <RE/T/TESQuest.h>
#include <RE/T/TESTopic.h>
#include <RE/T/TESTopicInfo.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {
constexpr const char* kVersion = "0.1.0";

struct AppliedString {
    RE::FormID formId = 0;
    std::string field;
    std::uint32_t index = 0;
    std::string original;
    std::string translation;
    bool byQuestIndex = false;
    std::string packageId;
};

struct HookText {
    RE::FormID formId = 0;
    std::string source;
    std::string translation;
    std::string packageId;
};

struct Runtime {
    std::recursive_mutex mutex;
    std::filesystem::path root;
    std::vector<tolmach::Package> packages;
    std::vector<tolmach::InstalledMod> mods;
    std::vector<std::string> enabled;
    std::vector<AppliedString> applied;
    std::vector<HookText> descriptions;
    std::vector<HookText> journals;
    std::vector<HookText> prompts;
    std::unordered_map<RE::FormID, std::vector<HookText>> descriptionMap;
    std::unordered_map<RE::FormID, std::vector<HookText>> journalMap;
    std::unordered_map<RE::FormID, std::vector<HookText>> promptMap;
    std::unordered_map<std::string, std::string> claimed;
    tolmach::RemoteCatalog catalog;
    std::string status = "Tolmach ещё не применял перевод.";
    std::string diagnostics;
    bool dataReady = false;
};

Runtime g_runtime;
const tolmach::Package* FindPackage(const std::string& id);
void StartLocalScan(bool applyAfter);
void QueueMenuCommand(const std::string& command);
MAGELIGHT_API::MagelightMod g_magelight;
MAGELIGHT_API::ViewId g_view = 0;
float g_magelightScale = 1.0f;
PRISMA_UI_API::IVPrismaUI1* g_prisma = nullptr;
PrismaView g_prismaView = 0;
bool g_prismaDomReady = false;
bool g_usePrisma = false;
std::atomic<bool> g_scanBusy{false};
std::atomic<bool> g_scanPending{false};
std::atomic<bool> g_applyAfterScan{false};
std::string g_applyPackageId;
std::string g_bootDiagnostics;

std::filesystem::path ModuleDir() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &module);
    wchar_t buffer[MAX_PATH]{};
    GetModuleFileNameW(module, buffer, MAX_PATH);
    return std::filesystem::path(buffer).parent_path();
}

std::string Narrow(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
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

std::string Escape(const std::string& text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char ch : text) {
        switch (ch) {
            case '\\':
                out += "\\\\";
                break;
            case '"':
                out += "\\\"";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                break;
            default:
                out.push_back(static_cast<char>(ch));
                break;
        }
    }
    return out;
}

void SaveState() {
    std::ofstream out(g_runtime.root / "state.txt", std::ios::binary);
    for (const auto& id : g_runtime.enabled) {
        out << id << "\n";
    }
}

void LoadState() {
    g_runtime.enabled.clear();
    std::ifstream in(g_runtime.root / "state.txt");
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty()) {
            g_runtime.enabled.push_back(line);
        }
    }
}

bool DsdLoaded() {
    return GetModuleHandleW(L"DynamicStringDistributor.dll") != nullptr;
}

std::filesystem::path GameDataDir() {
    return ModuleDir().parent_path().parent_path();
}

void EnsureFolderName(const std::filesystem::path& parent, const wchar_t* wanted) {
    if (parent.empty() || !std::filesystem::exists(parent)) {
        return;
    }
    std::filesystem::path found;
    for (const auto& item : std::filesystem::directory_iterator(parent)) {
        if (!item.is_directory()) {
            continue;
        }
        if (_wcsicmp(item.path().filename().c_str(), wanted) == 0) {
            found = item.path();
            break;
        }
    }
    const auto target = parent / wanted;
    if (found.empty()) {
        std::filesystem::create_directories(target);
        return;
    }
    if (found.filename() == wanted) {
        return;
    }
    const auto temporary = parent / (std::wstring(wanted) + L".case");
    std::error_code error;
    std::filesystem::rename(found, temporary, error);
    if (error) {
        return;
    }
    std::filesystem::rename(temporary, target, error);
    if (error) {
        std::filesystem::rename(temporary, found, error);
    }
}

void FillDsdPackage(tolmach::Package& package, const std::filesystem::path& path, const std::string& pluginFolder) {
    package.id = "dsd:" + pluginFolder + ":" + path.stem().string();
    package.name = path.stem().string();
    package.format = "dsd";
    package.external = true;
    package.targetPlugin = pluginFolder;
    package.version = "DSD";
    std::string sample;
    for (const auto& entry : package.entries) {
        sample += entry.translation;
        sample.push_back(' ');
        if (sample.size() > 4000) {
            break;
        }
    }
    package.language = tolmach::ClassifyTextLanguage(sample);
}

std::filesystem::path Utf8Path(const std::string& text) {
    return std::filesystem::path(Wide(text));
}

std::string SafeFolderName(std::string name) {
    for (char& ch : name) {
        const auto value = static_cast<unsigned char>(ch);
        if (value < 32 || ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '/' || ch == '\\' || ch == '|' ||
            ch == '?' || ch == '*') {
            ch = ' ';
        }
    }
    std::string cleaned;
    bool space = false;
    for (char ch : name) {
        if (ch == ' ') {
            space = !cleaned.empty();
            continue;
        }
        if (space) {
            cleaned.push_back(' ');
            space = false;
        }
        cleaned.push_back(ch);
    }
    while (!cleaned.empty() && (cleaned.back() == ' ' || cleaned.back() == '.')) {
        cleaned.pop_back();
    }
    if (cleaned.size() > 80) {
        cleaned.resize(80);
        while (!cleaned.empty() && (cleaned.back() == ' ' || cleaned.back() == '.')) {
            cleaned.pop_back();
        }
    }
    if (cleaned.empty()) {
        cleaned = "mod";
    }
    return cleaned;
}

void EnsureModFolders(const std::filesystem::path& pluginRoot, std::vector<tolmach::InstalledMod>& mods) {
    const auto root = pluginRoot / "mods";
    std::filesystem::create_directories(root);
    std::vector<std::string> used;
    for (auto& mod : mods) {
        auto folder = SafeFolderName(mod.name);
        auto candidate = folder;
        int suffix = 2;
        while (std::find(used.begin(), used.end(), candidate) != used.end()) {
            candidate = folder + " " + std::to_string(suffix);
            ++suffix;
        }
        used.push_back(candidate);
        mod.folder = candidate;
        std::filesystem::create_directories(root / Utf8Path(candidate));
    }
}

bool SamePlugin(const std::string& left, const std::string& right) {
    return !left.empty() && !right.empty() && _stricmp(left.c_str(), right.c_str()) == 0;
}

tolmach::LoadResult LoadTranslationFile(const std::filesystem::path& path, const std::string& pluginHint) {
    const auto ext = path.extension().string();
    if (_stricmp(ext.c_str(), ".xml") == 0 || _stricmp(ext.c_str(), ".sst") == 0) {
        auto loaded = tolmach::LoadXtranslatorFile(path.wstring());
        if (loaded.ok) {
            loaded.package.language = tolmach::NormalizeLanguage(loaded.package.language);
        }
        return loaded;
    }
    if (_stricmp(ext.c_str(), ".json") != 0) {
        return {};
    }
    auto loaded = tolmach::LoadPackageFile(path.wstring());
    if (loaded.ok) {
        return loaded;
    }
    std::string text;
    std::string error;
    if (!tolmach::ReadFileLimited(path.wstring(), tolmach::kMaxPackageBytes, text, error)) {
        if (!error.empty()) {
            loaded.error = error;
        }
        return loaded;
    }
    if (!tolmach::LooksLikeDsd(text)) {
        return loaded;
    }
    loaded = tolmach::LoadDsdFile(path.wstring(), pluginHint.empty() ? path.stem().string() : pluginHint);
    if (loaded.ok) {
        FillDsdPackage(loaded.package, path, loaded.package.targetPlugin);
    }
    return loaded;
}

std::string PluginForFolder(const std::vector<tolmach::InstalledMod>& mods, const std::string& folder) {
    for (const auto& mod : mods) {
        if (_stricmp(mod.folder.c_str(), folder.c_str()) == 0 && !mod.plugins.empty()) {
            return mod.plugins.front();
        }
    }
    return folder;
}

void ScanTranslationDir(const std::filesystem::path& dir, bool external, const std::string& folder, bool stableId,
                        const std::string& pluginHint, std::vector<tolmach::Package>& packages, std::string& diagnostics,
                        std::uint32_t nexusId = 0, bool requireNexusId = false) {
    if (!std::filesystem::exists(dir)) {
        return;
    }
    for (const auto& item : std::filesystem::directory_iterator(dir)) {
        if (!item.is_regular_file()) {
            continue;
        }
        const auto ext = item.path().extension().string();
        if (_stricmp(ext.c_str(), ".json") != 0 && _stricmp(ext.c_str(), ".xml") != 0 && _stricmp(ext.c_str(), ".sst") != 0) {
            continue;
        }
        const auto filename = Narrow(item.path().filename());
        if (_stricmp(filename.c_str(), "mod.json") == 0) {
            continue;
        }
        auto loaded = LoadTranslationFile(item.path(), pluginHint);
        if (!loaded.ok) {
            if (!loaded.error.empty()) {
                diagnostics += (folder.empty() ? filename : folder + "/" + filename) + ": " + loaded.error + "\n";
            }
            continue;
        }
        if (stableId) {
            loaded.package.id = "file:" + folder + "/" + filename;
        } else if (loaded.package.format == "xtranslator") {
            loaded.package.id = "xt:" + filename;
        }
        loaded.package.folder = folder;
        const auto fileNexusId = tolmach::NexusIdFromFileName(filename);
        loaded.package.nexusId = fileNexusId != 0 ? fileNexusId : nexusId;
        if (requireNexusId && loaded.package.nexusId == 0) {
            diagnostics += folder + "/" + filename + ": в начале имени нет Nexus ID, например 272_перевод.sst.\n";
            continue;
        }
        loaded.package.external = external;
        packages.push_back(std::move(loaded.package));
    }
}

void ScanPackages(const std::filesystem::path& root, const std::vector<tolmach::InstalledMod>& mods,
                  std::vector<tolmach::Package>& packages, std::string& diagnostics) {
    packages.clear();
    diagnostics.clear();
    const auto dir = root / "packages";
    std::filesystem::create_directories(dir);
    ScanTranslationDir(dir, false, {}, false, {}, packages, diagnostics);
    ScanTranslationDir(root / "xtranslator", true, {}, false, {}, packages, diagnostics);
    const auto modsDir = root / "mods";
    if (std::filesystem::exists(modsDir)) {
        for (const auto& folder : std::filesystem::directory_iterator(modsDir)) {
            if (!folder.is_directory()) {
                continue;
            }
            const auto folderName = Narrow(folder.path().filename());
            ScanTranslationDir(folder.path(), true, folderName, true, PluginForFolder(mods, folderName), packages, diagnostics);
        }
    }
    const auto scanNexusRoot = [&](const std::filesystem::path& nexusRoot) {
        if (!std::filesystem::exists(nexusRoot)) {
            return;
        }
        for (const auto& folder : std::filesystem::directory_iterator(nexusRoot)) {
            if (!folder.is_directory()) {
                continue;
            }
            const auto folderName = Narrow(folder.path().filename());
            std::uint32_t nexusId = 0;
            std::string json;
            std::string error;
            if (tolmach::ReadFileLimited((folder.path() / "mod.json").wstring(), tolmach::kMaxMetaBytes, json, error)) {
                nexusId = tolmach::ReadNexusId(json);
            }
            ScanTranslationDir(folder.path(), true, folderName, true, {}, packages, diagnostics, nexusId, true);
        }
    };
    scanNexusRoot(root / "Translations");
    scanNexusRoot(root / "cache" / "Translations");
    const auto dsdRoot = GameDataDir() / "SKSE" / "Plugins" / "DynamicStringDistributor";
    if (!std::filesystem::exists(dsdRoot)) {
        return;
    }
    for (const auto& folder : std::filesystem::directory_iterator(dsdRoot)) {
        if (!folder.is_directory()) {
            continue;
        }
        const auto pluginFolder = folder.path().filename().string();
        for (const auto& item : std::filesystem::directory_iterator(folder.path())) {
            if (!item.is_regular_file()) {
                continue;
            }
            const auto ext = item.path().extension().string();
            if (_stricmp(ext.c_str(), ".json") != 0) {
                continue;
            }
            auto loaded = tolmach::LoadDsdFile(item.path().wstring(), pluginFolder);
            if (!loaded.ok) {
                diagnostics += pluginFolder + "/" + item.path().filename().string() + ": " + loaded.error + "\n";
                continue;
            }
            FillDsdPackage(loaded.package, item.path(), pluginFolder);
            packages.push_back(std::move(loaded.package));
        }
    }
}


bool SameText(const std::string& left, const std::string& right) {
    return tolmach::NormalizeNewlines(left) == tolmach::NormalizeNewlines(right);
}

std::uint32_t ParseLocalId(const std::string& text) {
    return static_cast<std::uint32_t>(std::stoul(text, nullptr, 16));
}

RE::TESForm* FindForm(const tolmach::Entry& entry) {
    auto* handler = RE::TESDataHandler::GetSingleton();
    if (!handler) {
        return nullptr;
    }
    if (!entry.targetPlugin.empty() && _stricmp(entry.targetPlugin.c_str(), "overwrite") != 0 &&
        !handler->LookupModByName(entry.targetPlugin)) {
        return nullptr;
    }
    if (entry.dsdForm) {
        std::string owner = entry.ownerPlugin;
        if (const auto* target = handler->LookupModByName(entry.targetPlugin)) {
            const auto index = entry.rawFormId >> 24;
            if (index < target->masterCount && target->masterPtrs && target->masterPtrs[index]) {
                owner = std::string(target->masterPtrs[index]->GetFilename());
            } else if (index == target->masterCount || entry.ownerPlugin.empty()) {
                owner = entry.targetPlugin;
            }
        }
        const auto* mod = handler->LookupModByName(owner);
        if (!mod && !entry.targetPlugin.empty()) {
            owner = entry.targetPlugin;
            mod = handler->LookupModByName(owner);
        }
        if (!mod) {
            return nullptr;
        }
        const auto local = mod->IsLight() ? (entry.rawFormId & 0xFFFu) : (entry.rawFormId & 0xFFFFFFu);
        return handler->LookupForm(local, owner);
    }
    if (!entry.editorId.empty()) {
        auto* form = RE::TESForm::LookupByEditorID(entry.editorId);
        if (!form) {
            return nullptr;
        }
        if (auto* file = form->GetFile(0)) {
            const auto filename = std::string(file->GetFilename());
            if (!entry.targetPlugin.empty() && _stricmp(filename.c_str(), entry.targetPlugin.c_str()) != 0) {
                return nullptr;
            }
        }
        return form;
    }
    if (entry.localFormId.empty()) {
        return nullptr;
    }
    return handler->LookupForm(ParseLocalId(entry.localFormId), entry.ownerPlugin);
}

std::string ReadFixed(const RE::BSFixedString& value) {
    const char* text = value.c_str();
    return text ? std::string(text) : std::string();
}

RE::BSFixedString* FullNameOf(RE::TESForm* form) {
    if (auto* named = skyrim_cast<RE::TESFullName*>(form)) {
        return &named->fullName;
    }
    return nullptr;
}

RE::TESTopicInfo::TESResponse* ResponseAt(RE::TESTopicInfo* info, std::uint32_t index) {
    RE::TESTopicInfo::TESResponseList storage{};
    auto* list = info->GetResponseList(&storage);
    if (!list) {
        list = &storage;
    }
    auto* node = list->head;
    std::uint32_t current = 0;
    while (node) {
        if (current == index) {
            return node;
        }
        node = node->next;
        ++current;
    }
    return nullptr;
}

RE::BGSQuestObjective* ObjectiveAt(RE::TESQuest* quest, std::uint32_t index, bool byQuestIndex) {
    if (byQuestIndex) {
        for (auto* objective : quest->objectives) {
            if (objective && objective->index == index) {
                return objective;
            }
        }
        return nullptr;
    }
    std::uint32_t current = 0;
    for (auto* objective : quest->objectives) {
        if (!objective) {
            continue;
        }
        if (current == index) {
            return objective;
        }
        ++current;
    }
    return nullptr;
}

RE::BSFixedString* ButtonAt(RE::BGSMessage* message, std::uint32_t index) {
    std::uint32_t current = 0;
    for (auto* button : message->menuButtons) {
        if (!button) {
            continue;
        }
        if (current == index) {
            return &button->text;
        }
        ++current;
    }
    return nullptr;
}

void Remember(RE::FormID formId, const std::string& field, std::uint32_t index, const std::string& original,
              const std::string& translation, bool byQuestIndex = false) {
    g_runtime.applied.push_back(AppliedString{formId, field, index, original, translation, byQuestIndex, g_applyPackageId});
}

void RebuildHookMaps() {
    g_runtime.descriptionMap.clear();
    g_runtime.journalMap.clear();
    g_runtime.promptMap.clear();
    for (const auto& item : g_runtime.descriptions) {
        g_runtime.descriptionMap[item.formId].push_back(item);
    }
    for (const auto& item : g_runtime.journals) {
        g_runtime.journalMap[item.formId].push_back(item);
    }
    for (const auto& item : g_runtime.prompts) {
        g_runtime.promptMap[item.formId].push_back(item);
    }
}

void RestoreString(const AppliedString& item) {
    auto* form = RE::TESForm::LookupByID(item.formId);
    if (!form) {
        return;
    }
    RE::BSFixedString* slot = nullptr;
    if (item.field == "FULL") {
        slot = FullNameOf(form);
    } else if (item.field == "NAM1") {
        if (auto* info = skyrim_cast<RE::TESTopicInfo*>(form)) {
            if (auto* response = ResponseAt(info, item.index)) {
                slot = &response->responseText;
            }
        }
    } else if (item.field == "NNAM") {
        if (auto* quest = skyrim_cast<RE::TESQuest*>(form)) {
            if (auto* objective = ObjectiveAt(quest, item.index, item.byQuestIndex)) {
                slot = &objective->displayText;
            }
        }
    } else if (item.field == "ITXT") {
        if (auto* message = skyrim_cast<RE::BGSMessage*>(form)) {
            slot = ButtonAt(message, item.index);
        }
    }
    if (item.field == "RNAM" && item.original.empty()) {
        REL::Relocation<RE::BSTHashMap<RE::FormID, RE::BSFixedString>*> map{REL::RelocationID(501445, 360165), -0x18};
        if (map.get()) {
            auto& overrides = *map;
            const auto found = overrides.find(item.formId);
            if (found != overrides.end() && SameText(ReadFixed(found->second), item.translation)) {
                overrides.erase(item.formId);
            }
        }
        return;
    }
    if (item.field == "RNAM") {
        REL::Relocation<RE::BSTHashMap<RE::FormID, RE::BSFixedString>*> map{REL::RelocationID(501445, 360165), -0x18};
        if (map.get()) {
            auto& overrides = *map;
            const auto found = overrides.find(item.formId);
            if (found != overrides.end() && SameText(ReadFixed(found->second), item.translation)) {
                found->second = item.original.c_str();
            }
        }
        return;
    }
    if (!slot) {
        return;
    }
    if (SameText(ReadFixed(*slot), item.translation)) {
        *slot = item.original.c_str();
    }
}

void DropPackageHooks(const std::string& id) {
    auto drop = [&](std::vector<HookText>& hooks) {
        hooks.erase(std::remove_if(hooks.begin(), hooks.end(), [&](const HookText& item) { return item.packageId == id; }),
                    hooks.end());
    };
    drop(g_runtime.descriptions);
    drop(g_runtime.journals);
    drop(g_runtime.prompts);
    for (auto it = g_runtime.claimed.begin(); it != g_runtime.claimed.end();) {
        if (it->second == id) {
            it = g_runtime.claimed.erase(it);
        } else {
            ++it;
        }
    }
    RebuildHookMaps();
}

void RestorePackage(const std::string& id) {
    std::vector<AppliedString> keep;
    std::vector<AppliedString> drop;
    for (auto& item : g_runtime.applied) {
        if (item.packageId == id) {
            drop.push_back(item);
        } else {
            keep.push_back(item);
        }
    }
    for (auto it = drop.rbegin(); it != drop.rend(); ++it) {
        RestoreString(*it);
    }
    g_runtime.applied = std::move(keep);
    DropPackageHooks(id);
}

bool WriteFixed(RE::BSFixedString& slot, RE::FormID formId, const tolmach::Entry& entry, int& applied, int& skipped,
                std::string& detail) {
    const auto current = ReadFixed(slot);
    if (SameText(current, entry.translation)) {
        ++applied;
        Remember(formId, entry.field, entry.index, entry.source, entry.translation, entry.dsdForm);
        return true;
    }
    if (entry.hasSource && !SameText(current, entry.source)) {
        ++skipped;
        if (detail.size() < 400) {
            detail += entry.ownerPlugin + ":" + entry.localFormId + " " + entry.field + " не совпадает с исходной строкой. ";
        }
        return false;
    }
    slot = entry.translation.c_str();
    Remember(formId, entry.field, entry.index, current, entry.translation, entry.dsdForm);
    ++applied;
    return true;
}

void RestoreApplied() {
    for (auto it = g_runtime.applied.rbegin(); it != g_runtime.applied.rend(); ++it) {
        RestoreString(*it);
    }
    g_runtime.applied.clear();
    g_runtime.descriptions.clear();
    g_runtime.journals.clear();
    g_runtime.prompts.clear();
    g_runtime.claimed.clear();
    RebuildHookMaps();
}

void ApplyPackage(const tolmach::Package& package, int& applied, int& skipped, int& unsupported, std::string& detail) {
    g_applyPackageId = package.id;
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<RE::TESForm*>>> fullIndex;
    std::unordered_map<std::string, std::unordered_map<std::string, std::vector<RE::TESTopicInfo*>>> namIndex;
    std::unordered_set<std::string> indexed;
    const auto ensureIndex = [&](const std::string& plugin) {
        if (plugin.empty() || indexed.contains(plugin)) {
            return;
        }
        indexed.insert(plugin);
        auto* handler = RE::TESDataHandler::GetSingleton();
        if (!handler) {
            return;
        }
        for (std::uint32_t type = 0; type < static_cast<std::uint32_t>(RE::FormType::Max); ++type) {
            for (auto* candidate : handler->GetFormArray(static_cast<RE::FormType>(type))) {
                if (!candidate) {
                    continue;
                }
                auto* file = candidate->GetFile(0);
                if (!file || _stricmp(std::string(file->GetFilename()).c_str(), plugin.c_str()) != 0) {
                    continue;
                }
                if (auto* slot = FullNameOf(candidate)) {
                    fullIndex[plugin][tolmach::NormalizeNewlines(ReadFixed(*slot))].push_back(candidate);
                }
                if (auto* info = skyrim_cast<RE::TESTopicInfo*>(candidate)) {
                    for (std::uint32_t index = 0; index < 64; ++index) {
                        auto* response = ResponseAt(info, index);
                        if (!response) {
                            break;
                        }
                        namIndex[plugin][std::to_string(index) + "\n" + tolmach::NormalizeNewlines(ReadFixed(response->responseText))]
                            .push_back(info);
                    }
                }
            }
        }
    };
        for (const auto& entry : package.entries) {
            if (entry.hasConditions) {
                ++unsupported;
                continue;
            }
            const auto key = entry.ownerPlugin + "|" + std::to_string(entry.rawFormId) + "|" + entry.localFormId + "|" + entry.field +
                             "|" + std::to_string(entry.index);
            if (const auto found = g_runtime.claimed.find(key); found != g_runtime.claimed.end() && found->second != package.id) {
                ++skipped;
                continue;
            }
            if (entry.dictionary) {
                ensureIndex(entry.targetPlugin);
                bool any = false;
                std::unordered_set<RE::FormID> seen;
                if (entry.field == "FULL" || entry.field.empty()) {
                    const auto applyText = [&](const std::string& text) {
                        const auto found = fullIndex[entry.targetPlugin].find(tolmach::NormalizeNewlines(text));
                        if (found == fullIndex[entry.targetPlugin].end()) {
                            return;
                        }
                        for (auto* candidate : found->second) {
                            if (!candidate || !seen.insert(candidate->GetFormID()).second) {
                                continue;
                            }
                            if (auto* slot = FullNameOf(candidate)) {
                                WriteFixed(*slot, candidate->GetFormID(), entry, applied, skipped, detail);
                                any = true;
                            }
                        }
                    };
                    applyText(entry.source);
                    if (!SameText(entry.source, entry.translation)) {
                        applyText(entry.translation);
                    }
                } else if (entry.field == "NAM1") {
                    const auto applyText = [&](const std::string& text) {
                        const auto keyText = std::to_string(entry.index) + "\n" + tolmach::NormalizeNewlines(text);
                        const auto found = namIndex[entry.targetPlugin].find(keyText);
                        if (found == namIndex[entry.targetPlugin].end()) {
                            return;
                        }
                        for (auto* info : found->second) {
                            if (!info || !seen.insert(info->GetFormID()).second) {
                                continue;
                            }
                            if (auto* response = ResponseAt(info, entry.index)) {
                                WriteFixed(response->responseText, info->GetFormID(), entry, applied, skipped, detail);
                                any = true;
                            }
                        }
                    };
                    applyText(entry.source);
                    if (!SameText(entry.source, entry.translation)) {
                        applyText(entry.translation);
                    }
                }
                if (!any) {
                    ++skipped;
                } else {
                    g_runtime.claimed[key] = package.id;
                }
                continue;
            }
            auto* form = FindForm(entry);
            if (!form) {
                ++skipped;
                continue;
            }
            if (auto* winner = form->GetFile(-1)) {
                const auto winnerName = std::string(winner->GetFilename());
                if (!entry.targetPlugin.empty() && _stricmp(winnerName.c_str(), entry.targetPlugin.c_str()) != 0 &&
                    _stricmp(winnerName.c_str(), entry.ownerPlugin.c_str()) != 0) {
                    ++skipped;
                    continue;
                }
            }
            bool handled = false;
            if (entry.field == "FULL" && entry.index == 0) {
                if (auto* slot = FullNameOf(form)) {
                    WriteFixed(*slot, form->GetFormID(), entry, applied, skipped, detail);
                    handled = true;
                }
            } else if (entry.field == "NAM1") {
                if (auto* info = skyrim_cast<RE::TESTopicInfo*>(form)) {
                    if (auto* response = ResponseAt(info, entry.index)) {
                        WriteFixed(response->responseText, form->GetFormID(), entry, applied, skipped, detail);
                        handled = true;
                    }
                }
            } else if (entry.field == "NNAM") {
                if (auto* quest = skyrim_cast<RE::TESQuest*>(form)) {
                    if (auto* objective = ObjectiveAt(quest, entry.index, entry.dsdForm)) {
                        WriteFixed(objective->displayText, form->GetFormID(), entry, applied, skipped, detail);
                        handled = true;
                    }
                }
            } else if (entry.field == "ITXT") {
                if (auto* message = skyrim_cast<RE::BGSMessage*>(form)) {
                    if (auto* slot = ButtonAt(message, entry.index)) {
                        WriteFixed(*slot, form->GetFormID(), entry, applied, skipped, detail);
                        handled = true;
                    }
                }
            } else if (entry.field == "DESC" && entry.index == 0) {
                g_runtime.descriptions.push_back(
                    HookText{form->GetFormID(), entry.hasSource ? entry.source : std::string{}, entry.translation, package.id});
                ++applied;
                handled = true;
            } else if (entry.field == "CNAM" && entry.hasSource) {
                g_runtime.journals.push_back(HookText{form->GetFormID(), entry.source, entry.translation, package.id});
                ++applied;
                handled = true;
            } else if (entry.field == "RNAM" && entry.recordType == "INFO") {
                g_runtime.prompts.push_back(
                    HookText{form->GetFormID(), entry.hasSource ? entry.source : std::string{}, entry.translation, package.id});
                ++applied;
                handled = true;
            } else if (entry.field == "RNAM" && (entry.recordType == "ACTI" || entry.recordType == "FLOR")) {
                REL::Relocation<RE::BSTHashMap<RE::FormID, RE::BSFixedString>*> map{REL::RelocationID(501445, 360165), -0x18};
                if (!map.get()) {
                    ++skipped;
                    handled = true;
                } else {
                    auto& overrides = *map;
                    const auto found = overrides.find(form->GetFormID());
                    const auto current = found != overrides.end() ? ReadFixed(found->second) : std::string{};
                    if (SameText(current, entry.translation)) {
                        ++applied;
                        Remember(form->GetFormID(), entry.field, entry.index, entry.source, entry.translation);
                        handled = true;
                    } else if (entry.hasSource && !current.empty() && !SameText(current, entry.source)) {
                        ++skipped;
                        handled = true;
                    } else {
                        RE::BSFixedString next{entry.translation.c_str()};
                        if (found != overrides.end()) {
                            found->second = next;
                        } else {
                            overrides.insert({form->GetFormID(), next});
                        }
                        Remember(form->GetFormID(), entry.field, entry.index, current, entry.translation);
                        ++applied;
                        handled = true;
                    }
                }
            }
            if (!handled) {
                ++unsupported;
                continue;
            }
            g_runtime.claimed[key] = package.id;
        }
        RebuildHookMaps();
}

void FinishApplyStatus(const std::string& detail) {
    if (g_runtime.enabled.empty()) {
        g_runtime.status = "Включённых переводов нет. Исходные строки восстановлены, если их никто другой не менял.";
    }
    if (DsdLoaded()) {
        int dsdFiles = 0;
        for (const auto& package : g_runtime.packages) {
            if (package.format == "dsd") {
                ++dsdFiles;
            }
        }
        if (dsdFiles > 0) {
            g_runtime.status += " DSD загружен и применяет файлы перевода: " + std::to_string(dsdFiles) + ".";
        }
    }
    if (!detail.empty()) {
        g_runtime.status += " " + detail;
    }
    SKSE::log::info("{}", g_runtime.status);
}

void ApplyEnabled() {
    if (!g_runtime.dataReady) {
        g_runtime.status = "Данные игры ещё не загружены. Перевод будет применён после загрузки.";
        return;
    }
    RestoreApplied();
    int applied = 0;
    int skipped = 0;
    int unsupported = 0;
    std::string detail;
    for (const auto& id : g_runtime.enabled) {
        const auto* package = FindPackage(id);
        if (!package) {
            detail += id + ": пакет не найден на диске. ";
            continue;
        }
        if (package->format == "dsd" && DsdLoaded()) {
            detail += package->name + ": этот перевод применяет DSD. ";
            continue;
        }
        ApplyPackage(*package, applied, skipped, unsupported, detail);
        g_runtime.status = package->name + ": применено " + std::to_string(applied) + " строк, пропущено " +
                           std::to_string(skipped) + ", без поддержки поля " + std::to_string(unsupported) +
                           ". Перезапуск игры не нужен. Если меню уже открыто, закройте и откройте его снова.";
    }
    FinishApplyStatus(detail);
}

bool PackageApplied(const std::string& id) {
    for (const auto& item : g_runtime.applied) {
        if (item.packageId == id) {
            return true;
        }
    }
    for (const auto& item : g_runtime.descriptions) {
        if (item.packageId == id) {
            return true;
        }
    }
    for (const auto& item : g_runtime.journals) {
        if (item.packageId == id) {
            return true;
        }
    }
    for (const auto& item : g_runtime.prompts) {
        if (item.packageId == id) {
            return true;
        }
    }
    return false;
}

void SyncEnabled() {
    if (!g_runtime.dataReady) {
        return;
    }
    std::vector<std::string> appliedIds;
    const auto note = [&](const std::string& id) {
        if (!id.empty() && std::find(appliedIds.begin(), appliedIds.end(), id) == appliedIds.end()) {
            appliedIds.push_back(id);
        }
    };
    for (const auto& item : g_runtime.applied) {
        note(item.packageId);
    }
    for (const auto& item : g_runtime.descriptions) {
        note(item.packageId);
    }
    for (const auto& item : g_runtime.journals) {
        note(item.packageId);
    }
    for (const auto& item : g_runtime.prompts) {
        note(item.packageId);
    }
    for (const auto& id : appliedIds) {
        if (std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), id) == g_runtime.enabled.end()) {
            RestorePackage(id);
        }
    }
    int applied = 0;
    int skipped = 0;
    int unsupported = 0;
    std::string detail;
    for (const auto& id : g_runtime.enabled) {
        if (PackageApplied(id)) {
            continue;
        }
        const auto* package = FindPackage(id);
        if (!package) {
            detail += id + ": пакет не найден на диске. ";
            continue;
        }
        if (package->format == "dsd" && DsdLoaded()) {
            detail += package->name + ": этот перевод применяет DSD. ";
            continue;
        }
        ApplyPackage(*package, applied, skipped, unsupported, detail);
    }
    if (!detail.empty()) {
        g_runtime.status += " " + detail;
    }
}

std::string Snapshot();
void PushSnapshot();
const tolmach::Package* FindPackage(const std::string& id);
void StartLocalScan(bool applyAfter);
void QueueMenuCommand(const std::string& command);

std::string Snapshot() {
    std::lock_guard lock(g_runtime.mutex);
    std::string json = "{\"status\":\"" + Escape(g_runtime.status) + "\",\"packages\":[";
    for (std::size_t i = 0; i < g_runtime.packages.size(); ++i) {
        const auto& package = g_runtime.packages[i];
        const bool enabled = (package.format == "dsd" && DsdLoaded()) ||
                             std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), package.id) != g_runtime.enabled.end();
        if (i) {
            json += ",";
        }
        json += "{\"id\":\"" + Escape(package.id) + "\",\"name\":\"" + Escape(package.name) + "\",\"language\":\"" +
                Escape(tolmach::NormalizeLanguage(package.language)) + "\",\"version\":\"" + Escape(package.version) + "\",\"format\":\"" +
                Escape(package.format) + "\",\"target\":\"" + Escape(package.targetPlugin) + "\",\"folder\":\"" + Escape(package.folder) +
                "\",\"external\":" + (package.external ? "true" : "false") + ",\"nexusId\":" + std::to_string(package.nexusId) +
                ",\"entries\":" + std::to_string(package.entries.size()) + ",\"enabled\":" + (enabled ? "true" : "false") + "}";
    }
    json += "],\"mods\":[";
    for (std::size_t i = 0; i < g_runtime.mods.size(); ++i) {
        const auto& mod = g_runtime.mods[i];
        std::string packageId;
        std::string packageIds = "[";
        bool firstPackage = true;
        for (const auto& package : g_runtime.packages) {
            bool belongs = false;
            if (package.nexusId != 0) {
                belongs = tolmach::TranslationBelongsToMod(package.nexusId, mod.nexusId);
            } else {
                belongs = !mod.folder.empty() && _stricmp(package.folder.c_str(), mod.folder.c_str()) == 0;
                for (const auto& plugin : mod.plugins) {
                    if (SamePlugin(plugin, package.targetPlugin)) {
                        belongs = true;
                    }
                }
            }
            if (!belongs) {
                continue;
            }
            packageId = package.id;
            if (!firstPackage) {
                packageIds += ",";
            }
            firstPackage = false;
            packageIds += "\"" + Escape(package.id) + "\"";
            const bool enabled = (package.format == "dsd" && DsdLoaded()) ||
                                 std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), package.id) != g_runtime.enabled.end();
            if (enabled) {
                packageId = package.id;
            }
        }
        packageIds += "]";
        if (i) {
            json += ",";
        }
        json += "{\"id\":\"" + Escape(mod.id) + "\",\"name\":\"" + Escape(mod.name) + "\",\"version\":\"" +
                Escape(mod.version) + "\",\"nexusId\":" + std::to_string(mod.nexusId) + ",\"icon\":\"" + Escape(mod.icon) +
                "\",\"folder\":\"" + Escape(mod.folder) + "\",\"packageId\":\"" + Escape(packageId) + "\",\"packageIds\":" + packageIds +
                ",\"languages\":[";
        for (std::size_t languageIndex = 0; languageIndex < mod.languages.size(); ++languageIndex) {
            if (languageIndex) {
                json += ",";
            }
            json += "\"" + Escape(mod.languages[languageIndex]) + "\"";
        }
        json += "]}";
    }
    json += "],\"catalogStatus\":\"" + Escape(g_runtime.catalog.status) + "\",\"catalog\":[";
    for (std::size_t i = 0; i < g_runtime.catalog.entries.size(); ++i) {
        const auto& entry = g_runtime.catalog.entries[i];
        if (i) {
            json += ",";
        }
        json += "{\"id\":\"" + Escape(entry.id) + "\",\"name\":\"" + Escape(entry.name) + "\",\"language\":\"" +
                Escape(tolmach::NormalizeLanguage(entry.language)) + "\",\"version\":\"" + Escape(entry.version) + "\",\"target\":\"" +
                Escape(entry.targetPlugin) + "\",\"size\":" + std::to_string(entry.size) + "}";
    }
    json += "],\"dsd\":" + std::string(DsdLoaded() ? "true" : "false") + "}";
    return json;
}

std::filesystem::path IconDir() {
    const auto data = ModuleDir().parent_path().parent_path();
    if (g_usePrisma) {
        return data / "PrismaUI" / "views" / "Tolmach" / "icons";
    }
    return data / "Magelight" / "Tolmach" / "views" / "icons";
}

void StartIconFetch() {
    std::thread([] {
        std::vector<tolmach::InstalledMod> mods;
        {
            std::lock_guard lock(g_runtime.mutex);
            mods = g_runtime.mods;
        }
        if (!tolmach::FetchMissingIcons(mods, IconDir())) {
            return;
        }
        {
            std::lock_guard lock(g_runtime.mutex);
            g_runtime.mods = std::move(mods);
        }
        if (auto* tasks = SKSE::GetTaskInterface()) {
            tasks->AddTask([] { PushSnapshot(); });
        }
    }).detach();
}

void PushSnapshot() {
    const auto json = Snapshot();
    const std::string script = "window.tolmachShow && window.tolmachShow(" + json + ")";
    if (g_usePrisma && g_prisma && g_prismaView && g_prismaDomReady) {
        g_prisma->Invoke(g_prismaView, script.c_str());
        return;
    }
    if (!g_view || !g_magelight.v4()) {
        return;
    }
    g_magelight.v4()->InvokeJS(g_view, script.c_str());
}

const tolmach::Package* FindPackage(const std::string& id) {
    for (const auto& package : g_runtime.packages) {
        if (package.id == id) {
            return &package;
        }
    }
    return nullptr;
}

void KeepOneConnected() {
    std::vector<std::string> kept;
    for (const auto& id : g_runtime.enabled) {
        const auto* package = FindPackage(id);
        if (!package) {
            kept.push_back(id);
            continue;
        }
        if (!package->targetPlugin.empty()) {
            kept.erase(std::remove_if(kept.begin(), kept.end(), [&](const std::string& otherId) {
                           const auto* other = FindPackage(otherId);
                           return other && SamePlugin(other->targetPlugin, package->targetPlugin);
                       }),
                       kept.end());
        }
        kept.push_back(id);
    }
    g_runtime.enabled = std::move(kept);
}

void StartLocalScan(bool applyAfter) {
    if (applyAfter) {
        g_applyAfterScan = true;
    }
    if (g_scanBusy.exchange(true)) {
        g_scanPending = true;
        return;
    }
    std::filesystem::path root;
    std::filesystem::path icons;
    {
        std::lock_guard lock(g_runtime.mutex);
        root = g_runtime.root;
        icons = IconDir();
        g_runtime.status = "Список переводов обновляется.";
    }
    std::thread([root, icons] {
        auto mods = tolmach::ScanInstalledMods(icons);
        EnsureModFolders(root, mods);
        std::vector<tolmach::Package> packages;
        std::string diagnostics;
        ScanPackages(root, mods, packages, diagnostics);
        auto* tasks = SKSE::GetTaskInterface();
        if (!tasks) {
            g_scanBusy = false;
            return;
        }
        tasks->AddTask([mods = std::move(mods), packages = std::move(packages), diagnostics = std::move(diagnostics)]() mutable {
            std::lock_guard lock(g_runtime.mutex);
            g_runtime.mods = std::move(mods);
            g_runtime.packages = std::move(packages);
            if (!g_bootDiagnostics.empty()) {
                g_runtime.diagnostics = g_bootDiagnostics;
                if (!diagnostics.empty()) {
                    g_runtime.diagnostics += diagnostics;
                }
            } else {
                g_runtime.diagnostics = std::move(diagnostics);
            }
            LoadState();
            KeepOneConnected();
            if (g_applyAfterScan.exchange(false)) {
                ApplyEnabled();
            } else {
                SyncEnabled();
            }
            PushSnapshot();
            StartIconFetch();
            g_scanBusy = false;
            if (g_scanPending.exchange(false)) {
                StartLocalScan(false);
            }
        });
    }).detach();
}

void SetEnabled(const std::string& id, bool enabled) {
    const auto previous = g_runtime.enabled;
    if (enabled) {
        const auto* chosen = FindPackage(id);
        if (chosen && !chosen->targetPlugin.empty()) {
            g_runtime.enabled.erase(std::remove_if(g_runtime.enabled.begin(), g_runtime.enabled.end(), [&](const std::string& otherId) {
                                        const auto* other = FindPackage(otherId);
                                        return other && otherId != id && SamePlugin(other->targetPlugin, chosen->targetPlugin);
                                    }),
                                    g_runtime.enabled.end());
        }
    }
    auto it = std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), id);
    if (enabled && it == g_runtime.enabled.end()) {
        g_runtime.enabled.push_back(id);
    }
    if (!enabled && it != g_runtime.enabled.end()) {
        g_runtime.enabled.erase(it);
    }
    SaveState();
    if (!g_runtime.dataReady) {
        g_runtime.status = "Данные игры ещё не загружены. Перевод будет применён после загрузки.";
        return;
    }
    for (const auto& oldId : previous) {
        if (std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), oldId) == g_runtime.enabled.end()) {
            RestorePackage(oldId);
        }
    }
    if (!enabled) {
        RestorePackage(id);
        g_runtime.status = "Включённых переводов нет. Исходные строки восстановлены, если их никто другой не менял.";
        if (!g_runtime.enabled.empty()) {
            g_runtime.status = id + ": перевод отключён. Остальные подключённые переводы оставлены.";
        }
        return;
    }
    RestorePackage(id);
    const auto* package = FindPackage(id);
    if (!package) {
        g_runtime.status = id + ": пакет не найден на диске.";
        return;
    }
    if (package->format == "dsd" && DsdLoaded()) {
        g_runtime.status = package->name + ": этот перевод применяет DSD.";
        return;
    }
    int applied = 0;
    int skipped = 0;
    int unsupported = 0;
    std::string detail;
    ApplyPackage(*package, applied, skipped, unsupported, detail);
    g_runtime.status = package->name + ": применено " + std::to_string(applied) + " строк, пропущено " +
                       std::to_string(skipped) + ", без поддержки поля " + std::to_string(unsupported) +
                       ". Перезапуск игры не нужен. Если меню уже открыто, закройте и откройте его снова.";
    if (!detail.empty()) {
        g_runtime.status += " " + detail;
    }
}

void HandleCommand(const char* argument) {
    const std::string command = argument ? argument : "";
    std::lock_guard lock(g_runtime.mutex);
    if (command == "snapshot") {
        PushSnapshot();
        return;
    }
    if (command == "refresh") {
        g_runtime.status = "Каталог обновляется.";
        PushSnapshot();
        const auto root = g_runtime.root;
        std::thread([root] {
            tolmach::RemoteCatalog catalog;
            tolmach::RefreshCatalog(root, catalog);
            std::string translationStatus;
            tolmach::PullTranslations(root, translationStatus);
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([catalog, translationStatus] {
                    {
                        std::lock_guard lock(g_runtime.mutex);
                        g_runtime.catalog = catalog;
                        g_runtime.status = catalog.status + " " + translationStatus;
                    }
                    StartLocalScan(false);
                });
            }
        }).detach();
        return;
    }
    if (command == "close") {
        if (g_usePrisma && g_prisma && g_prismaView) {
            g_prisma->Unfocus(g_prismaView);
            g_prisma->Hide(g_prismaView);
        } else if (g_magelight && g_view && g_magelight.v4()) {
            g_magelight.v4()->ReleaseUIMode(g_magelight.id());
            g_magelight.v4()->ShowView(g_view, false);
        }
        return;
    }
    const auto split = command.find(':');
    if (split == std::string::npos) {
        return;
    }
    const auto action = command.substr(0, split);
    const auto id = command.substr(split + 1);
    if (action == "apply") {
        const tolmach::Package* package = nullptr;
        for (const auto& item : g_runtime.packages) {
            if (item.id == id) {
                package = &item;
                break;
            }
        }
        if (package && package->format == "dsd" && DsdLoaded()) {
            g_runtime.status = package->name + ": перевод DSD уже применяет загруженный Dynamic String Distributor.";
        } else {
            SetEnabled(id, true);
        }
    } else if (action == "disable") {
        const tolmach::Package* package = nullptr;
        for (const auto& item : g_runtime.packages) {
            if (item.id == id) {
                package = &item;
                break;
            }
        }
        if (package && package->format == "dsd" && DsdLoaded()) {
            g_runtime.status = package->name + ": пока DSD загружен, этот перевод отключает сам DSD, а не Tolmach.";
            PushSnapshot();
            return;
        }
        SetEnabled(id, false);
    } else if (action == "download") {
        const auto* entry = tolmach::FindCatalogEntry(g_runtime.catalog, id);
        if (!entry) {
            g_runtime.status = id + ": этой записи нет в загруженном каталоге.";
            PushSnapshot();
            return;
        }
        const auto copy = *entry;
        const auto root = g_runtime.root;
        const auto timeout = tolmach::LoadCatalogSettings(root).timeoutMs;
        g_runtime.status = copy.name + ": загрузка началась. Перевод останется выключенным, пока его не подключат.";
        PushSnapshot();
        std::thread([root, copy, timeout] {
            std::string error;
            const bool ok = tolmach::DownloadCatalogEntry(root, copy, timeout, error);
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([ok, error, name = copy.name] {
                    {
                        std::lock_guard lock(g_runtime.mutex);
                        g_runtime.status = ok ? name + ": пакет сохранён и проверен по SHA-256. Нажмите «Подключить», чтобы применить перевод."
                                              : name + ": " + error;
                    }
                    StartLocalScan(false);
                });
            }
        }).detach();
        return;
    } else if (action == "rollback") {
        if (!tolmach::SafeFileName(id)) {
            g_runtime.status = id + ": имя пакета нельзя использовать как путь.";
        } else {
            const auto previous = g_runtime.root / "cache" / (id + ".prev.json");
            const auto target = g_runtime.root / "packages" / (id + ".json");
            if (!tolmach::PathInside(g_runtime.root / "cache", previous) || !tolmach::PathInside(g_runtime.root / "packages", target)) {
                g_runtime.status = id + ": путь пакета выходит за папку Tolmach.";
            } else if (!std::filesystem::exists(previous)) {
                g_runtime.status = id + ": предыдущей версии пакета нет.";
            } else {
                std::error_code error;
                std::filesystem::copy_file(previous, target, std::filesystem::copy_options::overwrite_existing, error);
                StartLocalScan(false);
                g_runtime.status = error ? id + ": не удалось вернуть предыдущую версию." : id + ": возвращена предыдущая сохранённая версия. Перевод сам не включается.";
            }
        }
    } else if (action == "delete") {
        SetEnabled(id, false);
        for (auto it = g_runtime.packages.begin(); it != g_runtime.packages.end(); ++it) {
            if (it->id == id) {
                if (it->external || it->format == "dsd") {
                    g_runtime.status = id + ": внешний файл перевода остаётся на диске. Tolmach его не удаляет.";
                    break;
                }
                std::string name;
                if (it->format == "xtranslator" && id.starts_with("xt:")) {
                    name = id.substr(3);
                } else if (tolmach::SafeFileName(id)) {
                    name = id + ".json";
                }
                const auto target = g_runtime.root / "packages" / name;
                if (name.empty() || !tolmach::SafeFileName(name) || !tolmach::PathInside(g_runtime.root / "packages", target)) {
                    g_runtime.status = id + ": имя пакета нельзя использовать как путь. Файл не удалён.";
                    break;
                }
                std::filesystem::remove(target);
                g_runtime.packages.erase(it);
                g_runtime.status = id + ": локальный пакет удалён. Файлы исходного мода не менялись.";
                break;
            }
        }
    }
    PushSnapshot();
}

void OnJs(MAGELIGHT_API::ViewId, const char* argument, void*) {
    QueueMenuCommand(argument ? argument : "");
}

std::atomic<bool> g_opening{false};
int g_openWait = 0;
std::string g_arrowCursor;
std::string g_handCursor;
std::string g_textCursor;

void SetCursorImage(std::uint32_t state, const std::string& path, float hotX, float hotY) {
    if (path.empty() || !std::filesystem::exists(path)) {
        SKSE::log::warn("Файл указателя не найден: {}", path);
        return;
    }
    MAGELIGHT_API::CursorDesc desc{};
    desc.size = sizeof(desc);
    desc.state = state;
    desc.imagePath = path.c_str();
    desc.hotspotX = hotX;
    desc.hotspotY = hotY;
    desc.height = 32.0f;
    desc.pressShrink = false;
    const auto result = g_magelight.v4()->SetViewCursor(g_view, &desc);
    if (result != MAGELIGHT_API::Result::Ok) {
        SKSE::log::warn("Magelight не принял указатель {}: {}", path, g_magelight.v4()->GetLastErrorMessage(g_magelight.id()));
    }
}

void SetNormalCursor() {
    auto* api = g_magelight.v4();
    if (!api || api->hostVersionNumber < 3100 || api->QueryCapability("cursor") != 1) {
        return;
    }
    const auto dir = ModuleDir().parent_path().parent_path() / "Magelight" / "Tolmach" / "views" / "cursor";
    g_arrowCursor = Narrow(dir / "arrow.png");
    g_handCursor = Narrow(dir / "hand.png");
    g_textCursor = Narrow(dir / "ibeam.png");
    SetCursorImage(MAGELIGHT_API::kCursorArrow, g_arrowCursor, 0.0f, 0.0f);
    SetCursorImage(MAGELIGHT_API::kCursorPointer, g_handCursor, 5.0f, 0.0f);
    SetCursorImage(MAGELIGHT_API::kCursorText, g_textCursor, 8.0f, 9.0f);
}

void OnPrismaJs(const char* argument) {
    QueueMenuCommand(argument ? argument : "");
}

void OnPrismaDomReady(PrismaView) {
    g_prismaDomReady = true;
    if (g_prisma && g_prismaView) {
        g_prisma->Hide(g_prismaView);
    }
    PushSnapshot();
}

bool PrismaReady() {
    return g_usePrisma && g_prisma && g_prismaView && g_prisma->IsValid(g_prismaView);
}

float GameUiScale() {
    std::int32_t width = 0;
    std::int32_t height = 0;
    if (g_magelight.v4() && g_magelight.v4()->GetDisplaySize) {
        g_magelight.v4()->GetDisplaySize(&width, &height);
    }
    if (height <= 0) {
        if (auto* state = RE::BSGraphics::State::GetSingleton()) {
            height = static_cast<std::int32_t>(state->screenHeight);
        }
    }
    if (height <= 0) {
        height = 1080;
    }
    float scale = static_cast<float>(height) / 1080.0f;
    if (scale < 1.0f) {
        scale = 1.0f;
    }
    if (scale > 3.0f) {
        scale = 3.0f;
    }
    return scale;
}

void ApplyMagelightScale() {
    if (!g_magelight || !g_view || !g_magelight.v4()) {
        return;
    }
    const float scale = GameUiScale();
    if (std::fabs(scale - g_magelightScale) < 0.01f) {
        return;
    }
    auto* api = g_magelight.v4();
    MAGELIGHT_API::Result result = MAGELIGHT_API::Result::Ok;
    if (api->hostVersionNumber >= 3107 && api->RebuildViewAtScale && api->QueryCapability &&
        api->QueryCapability("rebuildscale") == 1) {
        result = api->RebuildViewAtScale(g_view, scale);
    } else if (api->SetViewScale) {
        result = api->SetViewScale(g_view, scale);
    }
    if (result == MAGELIGHT_API::Result::Ok) {
        g_magelightScale = scale;
        SKSE::log::info("Magelight: масштаб окна Tolmach {:.2f} по высоте игры.", scale);
    } else {
        SKSE::log::warn("Magelight не сменил масштаб окна Tolmach: {}", api->GetLastErrorMessage(g_magelight.id()));
    }
}

void OnMagelightDomReady(MAGELIGHT_API::ViewId) {
    PushSnapshot();
}

void BeginUiMode() {
    g_opening = false;
    if (PrismaReady()) {
        g_prisma->Show(g_prismaView);
        if (!g_prisma->Focus(g_prismaView, true)) {
            SKSE::log::warn("Prisma UI не отдал фокус окну Tolmach.");
        }
        PushSnapshot();
        return;
    }
    if (!g_magelight || !g_view) {
        return;
    }
    ApplyMagelightScale();
    g_magelight.v4()->ShowView(g_view, true);
    const auto result = g_magelight.v4()->RequestUIMode(g_view, MAGELIGHT_API::kUIModeFlagPause);
    if (result != MAGELIGHT_API::Result::Ok) {
        SKSE::log::warn("Magelight не отдал мышь окну Tolmach: {}", g_magelight.v4()->GetLastErrorMessage(g_magelight.id()));
    }
    PushSnapshot();
}

void WaitForFrameworkClose() {
    if (auto* window = SKSEMenuFramework::GetMainWindow()) {
        if (window->IsOpen.load() && g_openWait < 20) {
            ++g_openWait;
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([] { WaitForFrameworkClose(); });
                return;
            }
        }
    }
    BeginUiMode();
    StartLocalScan(false);
}

void OpenWindow() {
    if (!PrismaReady() && (!g_magelight || !g_view)) {
        g_runtime.status = "Окно перевода открывается в разделах Tolmach меню SKSE Menu Framework.";
        return;
    }
    if (g_opening.exchange(true)) {
        return;
    }
    // Close the framework window first so Magelight receives mouse moves.
    if (auto* window = SKSEMenuFramework::GetMainWindow()) {
        window->IsOpen.store(false);
    }
    g_openWait = 0;
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([] { WaitForFrameworkClose(); });
    } else {
        BeginUiMode();
    }
}

void SetupUi() {
    if (g_usePrisma) {
        g_prisma = PRISMA_UI_API::RequestPluginAPI<PRISMA_UI_API::IVPrismaUI1>();
        if (!g_prisma) {
            g_runtime.diagnostics += "Prisma UI найден, но его API недоступен.\n";
            g_usePrisma = false;
        } else {
            g_prismaView = g_prisma->CreateView("Tolmach/panel/index.html", OnPrismaDomReady);
            if (!g_prismaView || !g_prisma->IsValid(g_prismaView)) {
                g_runtime.diagnostics += "Prisma UI не создал окно Tolmach.\n";
                g_prismaView = 0;
                g_usePrisma = false;
            } else {
                g_prisma->RegisterJSListener(g_prismaView, "tolmach", OnPrismaJs);
                g_prisma->Hide(g_prismaView);
                if (GetModuleHandleW(L"Magelight.dll")) {
                    g_runtime.diagnostics += "Prisma UI и Magelight UI установлены вместе. Tolmach открывает окно в Prisma UI.\n";
                }
                return;
            }
        }
    }
    if (!g_magelight.acquire("Tolmach", "Tolmach", 0, 16, 0)) {
        g_runtime.diagnostics += "Magelight UI 0.16.0+ не найден.\n";
        return;
    }
    const auto page = ModuleDir().parent_path().parent_path() / "Magelight" / "Tolmach" / "views" / "panel" / "index.html";
    const auto pageUtf8 = Narrow(page);
    MAGELIGHT_API::MagelightMod::ViewOpts opts;
    opts.fullscreen = true;
    opts.uiScale = GameUiScale();
    opts.onDomReady = OnMagelightDomReady;
    g_magelightScale = opts.uiScale;
    g_view = g_magelight.createView("panel", pageUtf8.c_str(), MAGELIGHT_API::Layer::Panel, opts);
    if (!g_view) {
        g_runtime.diagnostics += std::string("Magelight не создал окно: ") + g_magelight.v4()->GetLastErrorMessage(g_magelight.id()) + "\n";
        return;
    }
    g_magelight.v4()->RegisterJSListenerEx(g_view, "tolmach", OnJs, nullptr);
    SKSE::log::info("Magelight: окно Tolmach создано с масштабом {:.2f}.", g_magelightScale);
    SetNormalCursor();
}

bool MagelightReady() {
    return g_magelight && g_view;
}

bool WebUiReady() {
    return PrismaReady() || MagelightReady();
}

bool PackageConnected(const tolmach::Package& package) {
    return (package.format == "dsd" && DsdLoaded()) ||
           std::find(g_runtime.enabled.begin(), g_runtime.enabled.end(), package.id) != g_runtime.enabled.end();
}

bool PackageBelongsToMod(const tolmach::InstalledMod& mod, const tolmach::Package& package) {
    if (package.nexusId != 0) {
        return tolmach::TranslationBelongsToMod(package.nexusId, mod.nexusId);
    }
    if (!mod.folder.empty() && _stricmp(package.folder.c_str(), mod.folder.c_str()) == 0) {
        return true;
    }
    for (const auto& plugin : mod.plugins) {
        if (SamePlugin(plugin, package.targetPlugin)) {
            return true;
        }
    }
    return false;
}

std::string LanguageTitle(const std::string& language) {
    const auto code = tolmach::NormalizeLanguage(language);
    if (code == "ru") return "русский";
    if (code == "en") return "английский";
    if (code == "de") return "немецкий";
    if (code == "fr") return "французский";
    if (code == "es") return "испанский";
    if (code == "it") return "итальянский";
    if (code == "pl") return "польский";
    if (code == "cs") return "чешский";
    if (code == "ja") return "японский";
    if (code == "zh") return "китайский";
    if (code == "ko") return "корейский";
    if (code == "pt") return "португальский";
    if (code == "uk") return "украинский";
    if (code == "tr") return "турецкий";
    return code.empty() ? "не определён" : code;
}

void QueueMenuCommand(const std::string& command) {
    if (auto* tasks = SKSE::GetTaskInterface()) {
        tasks->AddTask([command] { HandleCommand(command.c_str()); });
        return;
    }
    HandleCommand(command.c_str());
}

void EnsureMenuData() {
    if (!g_runtime.dataReady) {
        return;
    }
    StartLocalScan(false);
}

void RenderPackageMenu(const tolmach::Package& package) {
    const bool connected = PackageConnected(package);
    ImGuiMCP::Text("%s", package.name.c_str());
    ImGuiMCP::Text("Язык: %s. Формат: %s. Строк: %d. %s", LanguageTitle(package.language).c_str(),
                   package.format.empty() ? "tolmach" : package.format.c_str(), static_cast<int>(package.entries.size()),
                   package.format == "dsd" && DsdLoaded() ? "Применяет DSD" : (connected ? "Подключён" : "Выключен"));
    const auto connectLabel = std::string(connected ? "Подключить снова##" : "Подключить##") + package.id;
    if (ImGuiMCP::Button(connectLabel.c_str())) {
        QueueMenuCommand("apply:" + package.id);
    }
    if (connected && !(package.format == "dsd" && DsdLoaded())) {
        ImGuiMCP::SameLine();
        const auto disableLabel = std::string("Отключить##") + package.id;
        if (ImGuiMCP::Button(disableLabel.c_str())) {
            QueueMenuCommand("disable:" + package.id);
        }
    }
    if (package.format != "dsd" && !package.external) {
        ImGuiMCP::SameLine();
        const auto deleteLabel = std::string("Удалить##") + package.id;
        if (ImGuiMCP::Button(deleteLabel.c_str())) {
            QueueMenuCommand("delete:" + package.id);
        }
    }
    ImGuiMCP::Separator();
}

void __stdcall RenderSettings() {
    ImGuiMCP::Text("Tolmach %s", kVersion);
    ImGuiMCP::Text("Переводы хранятся в SKSE/Plugins/Tolmach и применяются без перезапуска игры.");
    if (WebUiReady()) {
        if (ImGuiMCP::Button("Открыть окно Tolmach")) {
            SKSE::GetTaskInterface()->AddTask([] { OpenWindow(); });
        }
        return;
    }
    ImGuiMCP::Text("Prisma UI и Magelight UI не найдены. Моды, переводы и подключение открываются в разделах Tolmach этого меню.");
}

void __stdcall RenderMods() {
    std::lock_guard lock(g_runtime.mutex);
    if (!g_runtime.dataReady) {
        ImGuiMCP::Text("Данные игры ещё не загружены.");
        return;
    }
    ImGuiMCP::Text("%s", g_runtime.status.c_str());
    if (ImGuiMCP::Button("Обновить список")) {
        EnsureMenuData();
    }
    ImGuiMCP::Separator();
    if (g_runtime.mods.empty()) {
        ImGuiMCP::Text("Моды с плагинами ESP, ESM или ESL не найдены.");
        return;
    }
    for (const auto& mod : g_runtime.mods) {
        ImGuiMCP::Text("%s", mod.name.c_str());
        std::string languages;
        for (const auto& language : mod.languages) {
            if (!languages.empty()) {
                languages += ", ";
            }
            languages += LanguageTitle(language);
        }
        ImGuiMCP::Text("Версия: %s. Папка: SKSE/Plugins/Tolmach/mods/%s. Язык мода: %s.", mod.version.empty() ? "нет" : mod.version.c_str(),
                       mod.folder.c_str(), languages.empty() ? "не определён" : languages.c_str());
        bool any = false;
        for (const auto& package : g_runtime.packages) {
            if (!PackageBelongsToMod(mod, package)) {
                continue;
            }
            any = true;
            RenderPackageMenu(package);
        }
        if (!any) {
            ImGuiMCP::Text("Перевода нет.");
            ImGuiMCP::Separator();
        }
    }
}

void __stdcall RenderInstalled() {
    std::lock_guard lock(g_runtime.mutex);
    ImGuiMCP::Text("%s", g_runtime.status.c_str());
    bool any = false;
    for (const auto& package : g_runtime.packages) {
        if (!PackageConnected(package)) {
            continue;
        }
        any = true;
        RenderPackageMenu(package);
    }
    if (!any) {
        ImGuiMCP::Text("Подключённых переводов нет.");
    }
}

void __stdcall RenderCatalog() {
    std::lock_guard lock(g_runtime.mutex);
    ImGuiMCP::Text("%s", g_runtime.catalog.status.c_str());
    if (ImGuiMCP::Button("Обновить каталог")) {
        QueueMenuCommand("refresh");
    }
    ImGuiMCP::Separator();
    if (g_runtime.catalog.entries.empty()) {
        ImGuiMCP::Text("В сетевом каталоге пока нет записей.");
    }
    for (const auto& entry : g_runtime.catalog.entries) {
        ImGuiMCP::Text("%s", entry.name.c_str());
        ImGuiMCP::Text("Язык: %s. Версия: %s. Плагин: %s.", entry.language.c_str(), entry.version.c_str(),
                       entry.targetPlugin.empty() ? "не указан" : entry.targetPlugin.c_str());
        const auto downloadLabel = std::string("Скачать##") + entry.id;
        if (ImGuiMCP::Button(downloadLabel.c_str())) {
            QueueMenuCommand("download:" + entry.id);
        }
        ImGuiMCP::Separator();
    }
    ImGuiMCP::Text("Локальные переводы:");
    if (g_runtime.packages.empty()) {
        ImGuiMCP::Text("На диске пока нет переводов.");
        return;
    }
    for (const auto& package : g_runtime.packages) {
        RenderPackageMenu(package);
    }
}

void __stdcall RenderDiagnostics() {
    std::lock_guard lock(g_runtime.mutex);
    ImGuiMCP::Text("%s", g_runtime.status.c_str());
    ImGuiMCP::Text("%s", g_runtime.diagnostics.empty() ? "Ошибок зависимостей нет." : g_runtime.diagnostics.c_str());
    ImGuiMCP::Text("Локальных пакетов: %d. Подключено: %d.", static_cast<int>(g_runtime.packages.size()),
                   static_cast<int>(g_runtime.enabled.size()));
    ImGuiMCP::Text("Prisma UI: %s", PrismaReady() ? "есть" : "нет");
    ImGuiMCP::Text("Magelight: %s", MagelightReady() ? "есть" : "нет");
    ImGuiMCP::Text("SKSE Menu Framework: %s", SKSEMenuFramework::IsInstalled() ? "есть" : "нет");
    ImGuiMCP::Text("DSD: %s", DsdLoaded() ? "загружен, переводы DSD применяет он" : "не загружен, файлы DSD применяет Tolmach");
}

std::string TrimCopy(std::string text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

// The framework's default face is Futura Condensed (EN) with Cyrillic glyphs off.
// Missing glyphs are drawn as '?', so the Russian menu labels become question marks.
void EnsureMenuCyrillic() {
    const auto ini = ModuleDir() / "SKSEMenuFramework.ini";
    std::ifstream in(ini);
    if (!in) {
        return;
    }
    std::vector<std::string> lines;
    std::string line;
    bool changed = false;
    while (std::getline(in, line)) {
        const auto trimmed = TrimCopy(line);
        if (trimmed.starts_with("PrimaryFont")) {
            const auto eq = trimmed.find('=');
            if (eq != std::string::npos && TrimCopy(trimmed.substr(eq + 1)) == "Futura Condensed (EN)") {
                line = "PrimaryFont = Futura Condensed (RU)";
                changed = true;
            }
        } else if (trimmed.starts_with("EnableCyrillic")) {
            const auto eq = trimmed.find('=');
            if (eq != std::string::npos && TrimCopy(trimmed.substr(eq + 1)) == "false") {
                line = "EnableCyrillic = true";
                changed = true;
            }
        }
        lines.push_back(line);
    }
    in.close();
    if (!changed) {
        return;
    }
    std::ofstream out(ini, std::ios::trunc);
    if (!out) {
        SKSE::log::warn("Не удалось записать SKSEMenuFramework.ini: кириллица в меню останется выключенной.");
        return;
    }
    for (const auto& saved : lines) {
        out << saved << '\n';
    }
    SKSE::log::info("SKSE Menu Framework: включена кириллица и шрифт Futura Condensed (RU).");
}

void RegisterMenu() {
    if (!SKSEMenuFramework::IsInstalled()) {
        g_runtime.diagnostics += "SKSE Menu Framework не найден.\n";
        return;
    }
    EnsureMenuCyrillic();
    SKSEMenuFramework::SetSection("Tolmach");
    SKSEMenuFramework::AddSectionItem("Настройки", RenderSettings);
    SKSEMenuFramework::AddSectionItem("Диагностика", RenderDiagnostics);
}

void RegisterTranslationMenu() {
    if (!SKSEMenuFramework::IsInstalled() || WebUiReady()) {
        return;
    }
    SKSEMenuFramework::SetSection("Tolmach");
    SKSEMenuFramework::AddSectionItem("Моды", RenderMods);
    SKSEMenuFramework::AddSectionItem("Установленные переводы", RenderInstalled);
    SKSEMenuFramework::AddSectionItem("Каталог локализаций", RenderCatalog);
}

struct DescriptionHook {
    static void thunk(RE::TESDescription* self, RE::BSString& out, RE::TESForm* parent, std::uint32_t field) {
        func(self, out, parent, field);
        if (!parent) {
            return;
        }
        const char* current = out.c_str();
        if (!current) {
            return;
        }
        std::lock_guard lock(g_runtime.mutex);
        const auto found = g_runtime.descriptionMap.find(parent->GetFormID());
        if (found == g_runtime.descriptionMap.end()) {
            return;
        }
        for (const auto& item : found->second) {
            if (item.source.empty() || SameText(current, item.source)) {
                out = item.translation.c_str();
                return;
            }
        }
    }
    static inline REL::Relocation<decltype(thunk)> func;
};

struct JournalHook {
    static void thunk(RE::TESQuest* self, RE::BSString& out, std::uint32_t instanceId) {
        func(self, out, instanceId);
        if (!self) {
            return;
        }
        const char* current = out.c_str();
        if (!current) {
            return;
        }
        std::lock_guard lock(g_runtime.mutex);
        const auto found = g_runtime.journalMap.find(self->GetFormID());
        if (found == g_runtime.journalMap.end()) {
            return;
        }
        for (const auto& item : found->second) {
            if (SameText(current, item.source)) {
                out = item.translation.c_str();
                return;
            }
        }
    }
    static inline REL::Relocation<decltype(thunk)> func;
};

struct PromptHook {
    static void thunk(RE::MenuTopicManager::Dialogue& out, const char* source, std::uint64_t maxLen) {
        const char* chosen = source;
        std::string held;
        if (out.parentTopicInfo && source) {
            std::lock_guard lock(g_runtime.mutex);
            const auto found = g_runtime.promptMap.find(out.parentTopicInfo->GetFormID());
            if (found != g_runtime.promptMap.end()) {
                for (const auto& item : found->second) {
                    if (item.source.empty() || SameText(source, item.source) || SameText(source, item.translation)) {
                        held = item.translation;
                        chosen = held.c_str();
                        break;
                    }
                }
            }
        }
        func(out, chosen, maxLen);
    }
    static inline REL::Relocation<decltype(thunk)> func;
};

void InstallHooks() {
    SKSE::AllocTrampoline(128);
    REL::Relocation<std::uintptr_t> description{RELOCATION_ID(14399, 14552)};
    DescriptionHook::func = description.write_branch<5>(DescriptionHook::thunk);
    REL::Relocation<std::uintptr_t> journal{RELOCATION_ID(24549, 25078)};
    JournalHook::func = journal.write_branch<5>(JournalHook::thunk);
    REL::Relocation<std::uintptr_t> prompt{REL::RelocationID(34434, 35254), 0x226};
    PromptHook::func = prompt.write_call<5>(PromptHook::thunk);
}

void OnMessage(SKSE::MessagingInterface::Message* message) {
    if (message->type == SKSE::MessagingInterface::kPostPostLoad) {
        RegisterMenu();
    }
    if (message->type == SKSE::MessagingInterface::kDataLoaded) {
        std::lock_guard lock(g_runtime.mutex);
        g_runtime.dataReady = true;
        g_usePrisma = GetModuleHandleW(L"PrismaUI.dll") != nullptr;
        SetupUi();
        RegisterTranslationMenu();
        g_bootDiagnostics = g_runtime.diagnostics;
        StartLocalScan(true);
        const auto root = g_runtime.root;
        std::thread([root] {
            tolmach::RemoteCatalog catalog;
            tolmach::RefreshCatalog(root, catalog);
            std::string translationStatus;
            tolmach::PullTranslations(root, translationStatus);
            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([catalog, translationStatus] {
                    {
                        std::lock_guard lock(g_runtime.mutex);
                        g_runtime.catalog = catalog;
                        if (!translationStatus.empty()) {
                            g_bootDiagnostics += translationStatus + "\n";
                            g_runtime.diagnostics += translationStatus + "\n";
                        }
                    }
                    StartLocalScan(false);
                });
            }
        }).detach();
    }
    if (message->type == SKSE::MessagingInterface::kPostLoadGame || message->type == SKSE::MessagingInterface::kNewGame) {
        std::lock_guard lock(g_runtime.mutex);
        if (g_scanBusy.load()) {
            g_applyAfterScan = true;
        } else {
            ApplyEnabled();
        }
    }
}
}  // namespace

SKSEPluginLoad(const SKSE::LoadInterface* skse) {
    SKSE::Init(skse);
    EnsureMenuCyrillic();
    EnsureFolderName(ModuleDir(), L"Tolmach");
    g_runtime.root = ModuleDir() / "Tolmach";
    std::filesystem::create_directories(g_runtime.root / "packages");
    std::filesystem::create_directories(g_runtime.root / "mods");
    std::filesystem::create_directories(g_runtime.root / "cache");
    if (!std::filesystem::exists(g_runtime.root / "settings.txt")) {
        tolmach::SaveCatalogSettings(g_runtime.root, tolmach::LoadCatalogSettings(g_runtime.root));
        std::ofstream settings(g_runtime.root / "settings.txt", std::ios::app);
        settings << "translationsRepo=mindevis/Tolmach\n";
        settings << "translationsBranch=main\n";
    }
    std::filesystem::create_directories(g_runtime.root / "Translations");
    InstallHooks();
    SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
    SKSE::log::info("Tolmach {}", kVersion);
    return true;
}
