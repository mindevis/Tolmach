#include "core/Catalog.hpp"

#include "core/JsonNest.hpp"
#include "core/Package.hpp"

#include <cctype>
#include <cstdlib>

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
        Skip();
        if (!Value(out, error)) {
            return false;
        }
        Skip();
        if (pos_ != text_.size()) {
            error = "лишние данные после JSON каталога";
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
            error = "неожиданный конец JSON каталога";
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
            error = "некорректное логическое значение в каталоге";
            return false;
        }
        if (ch == 'n' && text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.kind = Json::Kind::Null;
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
            std::string key;
            if (!String(key, error)) {
                return false;
            }
            Skip();
            if (pos_ >= text_.size() || text_[pos_] != ':') {
                error = "в каталоге ожидалось двоеточие";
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
                Skip();
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                return true;
            }
            error = "оборван объект каталога";
            return false;
        }
        error = "оборван объект каталога";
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
                Skip();
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                return true;
            }
            error = "оборван массив каталога";
            return false;
        }
        error = "оборван массив каталога";
        return false;
    }

    bool String(std::string& out, std::string& error) {
        if (pos_ >= text_.size() || text_[pos_] != '"') {
            error = "в каталоге ожидалась строка";
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            const char ch = text_[pos_++];
            if (ch == '"') {
                return true;
            }
            if (ch == '\\') {
                if (pos_ >= text_.size()) {
                    break;
                }
                const char escaped = text_[pos_++];
                if (escaped == '"' || escaped == '\\' || escaped == '/') {
                    out.push_back(escaped);
                } else if (escaped == 'n') {
                    out.push_back('\n');
                } else if (escaped == 't') {
                    out.push_back('\t');
                } else {
                    error = "неподдерживаемая escape-последовательность в каталоге";
                    return false;
                }
                continue;
            }
            out.push_back(ch);
        }
        error = "оборванная строка каталога";
        return false;
    }

    bool Number(Json& out, std::string& error) {
        const auto start = pos_;
        if (pos_ < text_.size() && text_[pos_] == '-') {
            ++pos_;
        }
        if (pos_ >= text_.size() || !std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
            error = "некорректное число в каталоге";
            return false;
        }
        while (pos_ < text_.size() && (std::isdigit(static_cast<unsigned char>(text_[pos_])) || text_[pos_] == '.')) {
            ++pos_;
        }
        out.kind = Json::Kind::Number;
        out.number = std::strtod(text_.c_str() + start, nullptr);
        return true;
    }

    std::string text_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

bool ReadText(const Json& object, const char* key, std::string& out, bool required, std::string& error) {
    const Json* value = object.Get(key);
    if (!value) {
        if (required) {
            error = std::string("в записи каталога нет поля ") + key;
            return false;
        }
        return true;
    }
    if (value->kind != Json::Kind::String) {
        error = std::string("поле каталога ") + key + " должно быть строкой";
        return false;
    }
    out = value->string;
    return true;
}

std::string FirstTarget(const Json& object) {
    if (const Json* one = object.Get("targetPlugin"); one && one->kind == Json::Kind::String) {
        return one->string;
    }
    const Json* many = object.Get("targetPlugins");
    if (many && many->kind == Json::Kind::Array && !many->array.empty() && many->array.front().kind == Json::Kind::String) {
        return many->array.front().string;
    }
    return {};
}

}  // namespace

bool CatalogIdOk(const std::string& id) {
    if (id.empty() || id.size() > 80) {
        return false;
    }
    for (unsigned char ch : id) {
        if (!(std::isalnum(ch) || ch == '.' || ch == '_' || ch == '-')) {
            return false;
        }
    }
    return true;
}

bool CatalogUrlOk(const std::string& url) {
    return url.starts_with("https://") && url.find("..") == std::string::npos && url.size() < 2000;
}

CatalogResult ParseCatalog(const std::string& json) {
    CatalogResult result;
    if (json.size() > 4 * 1024 * 1024) {
        result.error = "каталог больше 4 МБ";
        return result;
    }
    Parser parser(json);
    Json root;
    if (!parser.Parse(root, result.error)) {
        return result;
    }
    if (root.kind != Json::Kind::Object) {
        result.error = "корень каталога должен быть объектом";
        return result;
    }
    const Json* schema = root.Get("schema");
    if (!schema || schema->kind != Json::Kind::Number || static_cast<int>(schema->number) != 1) {
        result.error = "поддерживается только schema 1 каталога";
        return result;
    }
    const Json* packages = root.Get("packages");
    if (!packages || packages->kind != Json::Kind::Array) {
        result.error = "в каталоге нет массива packages";
        return result;
    }
    if (packages->array.size() > 5000) {
        result.error = "в каталоге слишком много записей";
        return result;
    }
    for (const Json& item : packages->array) {
        if (item.kind != Json::Kind::Object) {
            result.error = "запись каталога должна быть объектом";
            return result;
        }
        CatalogEntry entry;
        if (!ReadText(item, "id", entry.id, true, result.error) || !ReadText(item, "name", entry.name, true, result.error) ||
            !ReadText(item, "language", entry.language, true, result.error) ||
            !ReadText(item, "version", entry.version, true, result.error) ||
            !ReadText(item, "downloadUrl", entry.downloadUrl, true, result.error) ||
            !ReadText(item, "sha256", entry.sha256, true, result.error) ||
            !ReadText(item, "minTolmach", entry.minTolmach, true, result.error) ||
            !ReadText(item, "author", entry.author, false, result.error)) {
            return result;
        }
        entry.targetPlugin = FirstTarget(item);
        if (!CatalogIdOk(entry.id)) {
            result.error = "недопустимый id в каталоге: " + entry.id;
            return result;
        }
        if (!CatalogUrlOk(entry.downloadUrl)) {
            result.error = entry.id + ": адрес загрузки должен быть https";
            return result;
        }
        if (entry.sha256.size() != 64) {
            result.error = entry.id + ": SHA-256 должен содержать 64 шестнадцатеричных знака";
            return result;
        }
        for (char ch : entry.sha256) {
            if (!std::isxdigit(static_cast<unsigned char>(ch))) {
                result.error = entry.id + ": SHA-256 содержит недопустимый знак";
                return result;
            }
        }
        if (VersionLess("0.1.0", entry.minTolmach)) {
            result.error = entry.id + ": пакет требует Tolmach " + entry.minTolmach;
            return result;
        }
        if (const Json* size = item.Get("size"); size && size->kind == Json::Kind::Number && size->number >= 0) {
            entry.size = static_cast<std::uint64_t>(size->number);
            if (entry.size > 32ull * 1024 * 1024) {
                result.error = entry.id + ": пакет больше 32 МБ";
                return result;
            }
        }
        result.entries.push_back(std::move(entry));
    }
    result.ok = true;
    return result;
}

}  // namespace tolmach
