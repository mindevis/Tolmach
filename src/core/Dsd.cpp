#include "core/Package.hpp"

#include "core/FileRead.hpp"
#include "core/JsonNest.hpp"

#include <cctype>
#include <fstream>
#include <sstream>

namespace tolmach {
namespace {

struct Json {
    enum class Kind { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
    double number = 0;
    std::string string;
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;

    const Json* Get(const char* key) const {
        if (kind != Kind::Object) {
            return nullptr;
        }
        for (const auto& [name, value] : object) {
            if (name == key) {
                return &value;
            }
        }
        return nullptr;
    }
};

class Parser {
public:
    explicit Parser(std::string text) : text_(std::move(text)) {}

    bool Parse(Json& out, std::string& error) {
        if (text_.size() >= 3 && static_cast<unsigned char>(text_[0]) == 0xEF && static_cast<unsigned char>(text_[1]) == 0xBB &&
            static_cast<unsigned char>(text_[2]) == 0xBF) {
            pos_ = 3;
        }
        Skip();
        if (!Value(out, error)) {
            return false;
        }
        Skip();
        if (pos_ != text_.size()) {
            error = "лишние данные после JSON";
            return false;
        }
        return true;
    }

private:
    void Skip() {
        while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) {
            ++pos_;
        }
    }

    bool Value(Json& out, std::string& error) {
        Skip();
        if (pos_ >= text_.size()) {
            error = "неожиданный конец JSON";
            return false;
        }
        const char ch = text_[pos_];
        if (ch == '{') {
            return Object(out, error);
        }
        if (ch == '[') {
            return Array(out, error);
        }
        if (ch == '"') {
            out.kind = Json::Kind::String;
            return String(out.string, error);
        }
        if (ch == 't' || ch == 'f') {
            out.kind = Json::Kind::Bool;
            if (text_.compare(pos_, 4, "true") == 0) {
                pos_ += 4;
                return true;
            }
            if (text_.compare(pos_, 5, "false") == 0) {
                pos_ += 5;
                return true;
            }
            error = "плохое логическое значение";
            return false;
        }
        if (ch == 'n' && text_.compare(pos_, 4, "null") == 0) {
            out.kind = Json::Kind::Null;
            pos_ += 4;
            return true;
        }
        return Number(out, error);
    }

    bool Object(Json& out, std::string& error) {
        JsonNest nest(depth_, error);
        if (!nest.ok) {
            return false;
        }
        out.kind = Json::Kind::Object;
        ++pos_;
        Skip();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < text_.size()) {
            Skip();
            std::string key;
            if (!String(key, error)) {
                return false;
            }
            Skip();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                error = "ожидалось ':'";
                return false;
            }
            ++pos_;
            Json value;
            if (!Value(value, error)) {
                return false;
            }
            out.object.emplace_back(std::move(key), std::move(value));
            Skip();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            error = "ожидалась '}'";
            return false;
        }
        error = "незакрытый объект";
        return false;
    }

    bool Array(Json& out, std::string& error) {
        JsonNest nest(depth_, error);
        if (!nest.ok) {
            return false;
        }
        out.kind = Json::Kind::Array;
        ++pos_;
        Skip();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < text_.size()) {
            Json value;
            if (!Value(value, error)) {
                return false;
            }
            out.array.push_back(std::move(value));
            Skip();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            error = "ожидалась ']'";
            return false;
        }
        error = "незакрытый массив";
        return false;
    }

    bool String(std::string& out, std::string& error) {
        if (pos_ >= text_.size() || text_[pos_] != '"') {
            error = "ожидалась строка";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            const unsigned char ch = static_cast<unsigned char>(text_[pos_++]);
            if (ch == '"') {
                return true;
            }
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (pos_ >= text_.size()) {
                error = "оборванная escape-последовательность";
                return false;
            }
            const char esc = text_[pos_++];
            switch (esc) {
                case '"':
                case '\\':
                case '/':
                    out.push_back(esc);
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    unsigned code = 0;
                    for (int i = 0; i < 4; ++i) {
                        if (pos_ >= text_.size() || !std::isxdigit(static_cast<unsigned char>(text_[pos_]))) {
                            error = "плохой \\u";
                            return false;
                        }
                        const char h = text_[pos_++];
                        code <<= 4;
                        if (h >= '0' && h <= '9') {
                            code |= static_cast<unsigned>(h - '0');
                        } else if (h >= 'a' && h <= 'f') {
                            code |= static_cast<unsigned>(h - 'a' + 10);
                        } else {
                            code |= static_cast<unsigned>(h - 'A' + 10);
                        }
                    }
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
                    break;
                }
                default:
                    error = "неизвестная escape-последовательность";
                    return false;
            }
        }
        error = "незакрытая строка";
        return false;
    }

    bool Number(Json& out, std::string& error) {
        const auto start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            error = "ожидалось число";
            return false;
        }
        while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            ++pos_;
        }
        out.kind = Json::Kind::Number;
        out.number = std::stod(text_.substr(start, pos_ - start));
        return true;
    }

    std::string text_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

bool ParseFormId(const std::string& text, std::uint32_t& raw, std::string& plugin, std::string& error) {
    const auto split = text.find('|');
    if (split == std::string::npos || split == 0 || split + 1 >= text.size()) {
        error = "form_id должен быть вида FormID|Plugin.esp";
        return false;
    }
    auto id = text.substr(0, split);
    plugin = text.substr(split + 1);
    if (id.size() >= 2 && id[0] == '0' && (id[1] == 'x' || id[1] == 'X')) {
        id = id.substr(2);
    }
    if (id.empty() || id.size() > 8) {
        error = "form_id содержит неверный FormID";
        return false;
    }
    for (char ch : id) {
        if (!std::isxdigit(static_cast<unsigned char>(ch))) {
            error = "form_id содержит не шестнадцатеричный FormID";
            return false;
        }
    }
    raw = static_cast<std::uint32_t>(std::stoul(id, nullptr, 16));
    return true;
}

bool SplitType(const std::string& type, std::string& recordType, std::string& field) {
    const auto split = type.find(' ');
    if (split == std::string::npos || split == 0 || split + 1 >= type.size()) {
        return false;
    }
    recordType = type.substr(0, split);
    field = type.substr(split + 1);
    return true;
}

std::string ReadFile(const std::wstring& path, std::string& error) {
    std::string text;
    if (!ReadFileLimited(path, kMaxPackageBytes, text, error)) {
        if (error == "не удалось открыть файл") {
            error = "не удалось открыть файл DSD";
        } else if (error == "файл больше допустимого размера") {
            error = "файл DSD больше 32 МБ";
        }
        return {};
    }
    return text;
}

}  // namespace

bool LooksLikeDsd(const std::string& json) {
    for (unsigned char ch : json) {
        if (std::isspace(ch) || ch == 0xEF || ch == 0xBB || ch == 0xBF) {
            continue;
        }
        return ch == '[';
    }
    return false;
}

LoadResult LoadDsdFile(const std::wstring& path, const std::string& pluginFolder) {
    LoadResult result;
    std::string error;
    const auto json = ReadFile(path, error);
    if (!error.empty()) {
        result.error = error;
        return result;
    }
    if (json.size() > 32 * 1024 * 1024) {
        result.error = "файл DSD больше 32 МБ";
        return result;
    }
    Parser parser(json);
    Json root;
    if (!parser.Parse(root, result.error)) {
        return result;
    }
    if (root.kind != Json::Kind::Array) {
        result.error = "файл DSD должен быть массивом";
        return result;
    }
    if (root.array.size() > 200000) {
        result.error = "в файле DSD слишком много строк";
        return result;
    }
    result.package.schema = 1;
    result.package.format = "dsd";
    result.package.external = true;
    result.package.targetPlugin = pluginFolder;
    result.package.version = "DSD";
    result.package.minTolmach = "0.1.0";
    for (const Json& item : root.array) {
        if (item.kind != Json::Kind::Object) {
            result.error = "запись DSD должна быть объектом";
            return result;
        }
        const Json* formId = item.Get("form_id");
        const Json* type = item.Get("type");
        const Json* text = item.Get("string");
        if (!formId || formId->kind != Json::Kind::String || !type || type->kind != Json::Kind::String || !text ||
            text->kind != Json::Kind::String) {
            result.error = "у записи DSD нет form_id, type или string";
            return result;
        }
        Entry entry;
        if (!ParseFormId(formId->string, entry.rawFormId, entry.ownerPlugin, result.error) ||
            !SplitType(type->string, entry.recordType, entry.field)) {
            if (result.error.empty()) {
                result.error = "у записи DSD неверный type";
            }
            return result;
        }
        entry.dsdForm = true;
        entry.targetPlugin = pluginFolder;
        entry.translation = NormalizeNewlines(text->string);
        if (const Json* original = item.Get("original"); original && original->kind == Json::Kind::String) {
            entry.source = NormalizeNewlines(original->string);
            entry.hasSource = true;
        } else {
            entry.hasSource = false;
        }
        if (const Json* index = item.Get("index"); index && index->kind == Json::Kind::Number && index->number >= 0) {
            entry.index = static_cast<std::uint32_t>(index->number);
        }
        if (const Json* conditions = item.Get("conditions"); conditions && conditions->kind == Json::Kind::Array && !conditions->array.empty()) {
            entry.hasConditions = true;
        }
        result.package.entries.push_back(std::move(entry));
    }
    result.ok = true;
    return result;
}

}  // namespace tolmach
