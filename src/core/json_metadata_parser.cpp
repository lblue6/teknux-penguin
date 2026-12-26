#include "core/json_metadata_parser.hpp"

#include <cctype>
#include <fstream>
#include <memory>
#include <sstream>
#include <variant>

namespace parrotlichii::core {

namespace {

struct JsonValue;
using JsonObject = std::unordered_map<std::string, JsonValue>;
using JsonArray = std::vector<JsonValue>;

struct JsonValue {
    // Wrap recursive containers in shared_ptr so JsonValue stays complete and
    // copyable on GCC 11 / libstdc++ (std::unordered_map requires complete types
    // inside std::variant trait evaluation).
    using Storage = std::variant<
        std::nullptr_t,
        bool,
        double,
        std::string,
        std::shared_ptr<JsonArray>,
        std::shared_ptr<JsonObject>>;
    Storage data = nullptr;

    [[nodiscard]] bool is_object() const {
        return std::holds_alternative<std::shared_ptr<JsonObject>>(data) &&
               std::get<std::shared_ptr<JsonObject>>(data) != nullptr;
    }
    [[nodiscard]] bool is_array() const {
        return std::holds_alternative<std::shared_ptr<JsonArray>>(data) &&
               std::get<std::shared_ptr<JsonArray>>(data) != nullptr;
    }
    [[nodiscard]] bool is_string() const { return std::holds_alternative<std::string>(data); }

    [[nodiscard]] const JsonObject& as_object() const { return *std::get<std::shared_ptr<JsonObject>>(data); }
    [[nodiscard]] const JsonArray& as_array() const { return *std::get<std::shared_ptr<JsonArray>>(data); }
    [[nodiscard]] const std::string& as_string() const { return std::get<std::string>(data); }

    [[nodiscard]] std::string string_or(const std::string& key, const std::string& fallback = "") const {
        if (!is_object()) {
            return fallback;
        }
        const auto& obj = as_object();
        const auto it = obj.find(key);
        if (it == obj.end() || !it->second.is_string()) {
            return fallback;
        }
        return it->second.as_string();
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(const std::string& text) : text_(text) {}

    bool parse(JsonValue& out) {
        skip_ws();
        return parse_value(out);
    }

private:
    const std::string& text_;
    size_t pos_ = 0;

    void skip_ws() {
        while (pos_ < text_.size() && std::isspace(static_cast<unsigned char>(text_[pos_]))) {
            ++pos_;
        }
    }

    bool parse_value(JsonValue& out) {
        skip_ws();
        if (pos_ >= text_.size()) {
            return false;
        }
        const char ch = text_[pos_];
        if (ch == '{') return parse_object(out);
        if (ch == '[') return parse_array(out);
        if (ch == '"') {
            std::string str;
            if (!parse_string(str)) return false;
            out.data = std::move(str);
            return true;
        }
        if (ch == 't' && text_.compare(pos_, 4, "true") == 0) {
            pos_ += 4;
            out.data = true;
            return true;
        }
        if (ch == 'f' && text_.compare(pos_, 5, "false") == 0) {
            pos_ += 5;
            out.data = false;
            return true;
        }
        if (ch == 'n' && text_.compare(pos_, 4, "null") == 0) {
            pos_ += 4;
            out.data = nullptr;
            return true;
        }
        if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
            return parse_number(out);
        }
        return false;
    }

    bool parse_string(std::string& out) {
        if (pos_ >= text_.size() || text_[pos_] != '"') {
            return false;
        }
        ++pos_;
        out.clear();
        while (pos_ < text_.size()) {
            const char ch = text_[pos_++];
            if (ch == '"') {
                return true;
            }
            if (ch == '\\' && pos_ < text_.size()) {
                const char esc = text_[pos_++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u':
                        // Preserve ASCIIBMP characters simply and skip surrogate/unicode escape bytes safely
                        if (pos_ + 4 <= text_.size()) {
                            const unsigned int code = std::stoul(text_.substr(pos_, 4), nullptr, 16);
                            pos_ += 4;
                            if (code < 0x80) {
                                out.push_back(static_cast<char>(code));
                            } else {
                                out.push_back('?');
                            }
                        }
                        break;
                    default:
                        out.push_back(esc);
                        break;
                }
            } else {
                out.push_back(ch);
            }
        }
        return false;
    }

    bool parse_number(JsonValue& out) {
        const size_t start = pos_;
        if (text_[pos_] == '-') ++pos_;
        while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) ++pos_;
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) ++pos_;
        }
        if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
            while (pos_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[pos_]))) ++pos_;
        }
        out.data = std::stod(text_.substr(start, pos_ - start));
        return true;
    }

    bool parse_array(JsonValue& out) {
        ++pos_; // skip '['
        auto arr = std::make_shared<JsonArray>();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == ']') {
            ++pos_;
            out.data = std::move(arr);
            return true;
        }
        while (pos_ < text_.size()) {
            JsonValue elem;
            if (!parse_value(elem)) return false;
            arr->push_back(std::move(elem));
            skip_ws();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == ']') {
                ++pos_;
                out.data = std::move(arr);
                return true;
            }
            return false;
        }
        return false;
    }

    bool parse_object(JsonValue& out) {
        ++pos_; // skip '{'
        auto obj = std::make_shared<JsonObject>();
        skip_ws();
        if (pos_ < text_.size() && text_[pos_] == '}') {
            ++pos_;
            out.data = std::move(obj);
            return true;
        }
        while (pos_ < text_.size()) {
            skip_ws();
            std::string key;
            if (!parse_string(key)) return false;
            skip_ws();
            if (pos_ >= text_.size() || text_[pos_] != ':') return false;
            ++pos_;
            JsonValue val;
            if (!parse_value(val)) return false;
            obj->emplace(std::move(key), std::move(val));
            skip_ws();
            if (pos_ < text_.size() && text_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < text_.size() && text_[pos_] == '}') {
                ++pos_;
                out.data = std::move(obj);
                return true;
            }
            return false;
        }
        return false;
    }
};

std::string read_file_text(const std::filesystem::path& file_path) {
    std::ifstream stream(file_path);
    if (!stream.is_open()) {
        return {};
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

std::vector<std::string> extract_string_array(const JsonObject& obj, const std::string& key) {
    std::vector<std::string> result;
    const auto it = obj.find(key);
    if (it == obj.end() || !it->second.is_array()) {
        return result;
    }
    for (const auto& item : it->second.as_array()) {
        if (item.is_string()) {
            result.push_back(item.as_string());
        }
    }
    return result;
}

} // namespace

bool JsonMetadataParser::apply_metadata_file(
    const std::filesystem::path& file_path,
    GameEntry& entry) {
    const std::string text = read_file_text(file_path);
    if (text.empty()) {
        return false;
    }

    JsonValue root;
    MiniJsonParser parser(text);
    if (!parser.parse(root) || !root.is_object()) {
        return false;
    }

    const std::string name = root.string_or("game_name");
    if (!name.empty()) {
        entry.display_name = name;
    }
    entry.genre = root.string_or("game_genre", entry.genre);
    entry.icon_name = root.string_or("icon_name", entry.icon_name);
    entry.platform = root.string_or("platform", entry.platform);
    entry.release_year = root.string_or("release_year", entry.release_year);

    entry.nvidia = parse_gpu_compat(root.string_or("nvidia"));
    entry.amd = parse_gpu_compat(root.string_or("amd"));
    entry.intel = parse_gpu_compat(root.string_or("intel"));

    entry.nvidia_issues = root.string_or("nvidia_issues");
    entry.amd_issues = root.string_or("amd_issues");
    entry.intel_issues = root.string_or("intel_issues");
    entry.general_issues = root.string_or("general_issues");
    return true;
}

std::unordered_map<std::string, CatalogEntry> JsonMetadataParser::parse_catalog_file(
    const std::filesystem::path& file_path,
    bool pc_only) {
    std::unordered_map<std::string, CatalogEntry> map;
    const std::string text = read_file_text(file_path);
    if (text.empty()) {
        return map;
    }

    JsonValue root;
    MiniJsonParser parser(text);
    if (!parser.parse(root) || !root.is_object()) {
        return map;
    }

    const auto& root_obj = root.as_object();
    const auto entries_it = root_obj.find("entries");
    if (entries_it == root_obj.end() || !entries_it->second.is_array()) {
        return map;
    }

    for (const auto& item : entries_it->second.as_array()) {
        if (!item.is_object()) {
            continue;
        }
        const std::string source = item.string_or("source");
        if (pc_only && source != "PC") {
            continue;
        }

        CatalogEntry cat;
        cat.game_id = item.string_or("gameId");
        cat.display_name = item.string_or("displayName");
        cat.source = source;

        const auto& obj = item.as_object();
        const auto variants_it = obj.find("variants");
        if (variants_it != obj.end() && variants_it->second.is_array()) {
            for (const auto& v : variants_it->second.as_array()) {
                if (!v.is_object()) {
                    continue;
                }
                CatalogVariant variant;
                variant.executable = v.string_or("executable");
                variant.test_executable = v.string_or("testExecutable");
                variant.directory_hints = extract_string_array(v.as_object(), "directoryHints");
                variant.required_files = extract_string_array(v.as_object(), "requiredFiles");
                cat.variants.push_back(std::move(variant));
            }
        }

        if (!cat.game_id.empty()) {
            map.emplace(cat.game_id, std::move(cat));
        }
    }

    return map;
}

} // namespace parrotlichii::core
