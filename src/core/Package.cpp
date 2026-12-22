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
    bool boolean = false;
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
            return Bool(out, error);
        }
        if (ch == 'n') {
            return Null(out, error);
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
            if (ch == '\\') {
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
                continue;
            }
            if (ch < 0x20) {
                error = "управляющий символ в строке";
                return false;
            }
            out.push_back(static_cast<char>(ch));
        }
        error = "незакрытая строка";
        return false;
    }

    bool Bool(Json& out, std::string& error) {
        if (text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.kind = Json::Kind::Bool;
            out.boolean = true;
            return true;
        }
        if (text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.kind = Json::Kind::Bool;
            out.boolean = false;
            return true;
        }
        error = "ожидалось true или false";
        return false;
    }

    bool Null(Json& out, std::string& error) {
        if (text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.kind = Json::Kind::Null;
            return true;
        }
        error = "ожидался null";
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
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) {
                ++pos_;
            }
        }
        out.kind = Json::Kind::Number;
        out.number = std::stod(text_.substr(start, pos_ - start));
        return true;
    }

    std::string text_;
    std::size_t pos_ = 0;
    int depth_ = 0;
};

bool ReadString(const Json& object, const char* key, std::string& out, bool required, std::string& error) {
    const Json* value = object.Get(key);
    if (!value) {
        if (required) {
            error = std::string("нет поля ") + key;
            return false;
        }
        return true;
    }
    if (value->kind != Json::Kind::String) {
        error = std::string("поле ") + key + " должно быть строкой";
        return false;
    }
    out = value->string;
    return true;
}

}  // namespace

std::string NormalizeNewlines(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                continue;
            }
            out.push_back('\n');
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}

bool VersionLess(const std::string& left, const std::string& right) {
    auto parse = [](const std::string& text) {
        int parts[3] = {0, 0, 0};
        std::size_t index = 0;
        int current = 0;
        for (char ch : text) {
            if (ch == '.') {
                if (index < 3) {
                    parts[index++] = current;
                }
                current = 0;
            } else if (ch >= '0' && ch <= '9') {
                current = current * 10 + (ch - '0');
            } else {
                break;
            }
        }
        if (index < 3) {
            parts[index] = current;
        }
        return std::tuple<int, int, int>{parts[0], parts[1], parts[2]};
    };
    return parse(left) < parse(right);
}

LoadResult ParsePackage(const std::string& json) {
    LoadResult result;
    if (json.size() > 32 * 1024 * 1024) {
        result.error = "пакет больше 32 МБ";
        return result;
    }
    Parser parser(json);
    Json root;
    if (!parser.Parse(root, result.error)) {
        return result;
    }
    if (root.kind != Json::Kind::Object) {
        result.error = "корень пакета должен быть объектом";
        return result;
    }
    const Json* schema = root.Get("schema");
    if (!schema || schema->kind != Json::Kind::Number || static_cast<int>(schema->number) != 1) {
        result.error = "поддерживается только schema 1";
        return result;
    }
    result.package.schema = 1;
    if (!ReadString(root, "id", result.package.id, true, result.error) ||
        !ReadString(root, "name", result.package.name, true, result.error) ||
        !ReadString(root, "author", result.package.author, false, result.error) ||
        !ReadString(root, "language", result.package.language, true, result.error) ||
        !ReadString(root, "version", result.package.version, true, result.error) ||
        !ReadString(root, "minTolmach", result.package.minTolmach, true, result.error) ||
        !ReadString(root, "targetPlugin", result.package.targetPlugin, false, result.error)) {
        return result;
    }
    if (VersionLess("0.1.0", result.package.minTolmach)) {
        result.error = "пакет требует Tolmach " + result.package.minTolmach;
        return result;
    }
    if (!SafeFileName(result.package.id)) {
        result.error = "id пакета содержит недопустимое имя файла";
        return result;
    }
    const Json* entries = root.Get("entries");
    if (!entries || entries->kind != Json::Kind::Array) {
        result.error = "нет массива entries";
        return result;
    }
    if (entries->array.size() > 200000) {
        result.error = "в пакете слишком много строк";
        return result;
    }
    for (const Json& item : entries->array) {
        if (item.kind != Json::Kind::Object) {
            result.error = "строка пакета должна быть объектом";
            return result;
        }
        Entry entry;
        if (!ReadString(item, "ownerPlugin", entry.ownerPlugin, true, result.error) ||
            !ReadString(item, "localFormId", entry.localFormId, true, result.error) ||
            !ReadString(item, "targetPlugin", entry.targetPlugin, true, result.error) ||
            !ReadString(item, "recordType", entry.recordType, true, result.error) ||
            !ReadString(item, "field", entry.field, true, result.error) ||
            !ReadString(item, "source", entry.source, true, result.error) ||
            !ReadString(item, "translation", entry.translation, true, result.error)) {
            return result;
        }
        const Json* index = item.Get("index");
        if (!index || index->kind != Json::Kind::Number || index->number < 0) {
            result.error = "у строки нет корректного index";
            return result;
        }
        entry.index = static_cast<std::uint32_t>(index->number);
        if (entry.localFormId.size() != 6) {
            result.error = "localFormId должен быть локальным FormID из 6 шестнадцатеричных цифр";
            return result;
        }
        for (char ch : entry.localFormId) {
            if (!std::isxdigit(static_cast<unsigned char>(ch))) {
                result.error = "localFormId содержит не шестнадцатеричный символ";
                return result;
            }
        }
        entry.source = NormalizeNewlines(std::move(entry.source));
        entry.translation = NormalizeNewlines(std::move(entry.translation));
        result.package.entries.push_back(std::move(entry));
    }
    result.ok = true;
    return result;
}

LoadResult LoadPackageFile(const std::wstring& path) {
    LoadResult result;
    std::string json;
    if (!ReadFileLimited(path, kMaxPackageBytes, json, result.error)) {
        return result;
    }
    return ParsePackage(json);
}

}  // namespace tolmach
