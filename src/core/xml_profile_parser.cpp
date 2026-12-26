#include "core/xml_profile_parser.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace parrotlichii::core {

namespace {

std::string trim(const std::string& input) {
    const auto start = std::find_if_not(input.begin(), input.end(),
        [](unsigned char ch) { return std::isspace(ch); });
    const auto end = std::find_if_not(input.rbegin(), input.rend(),
        [](unsigned char ch) { return std::isspace(ch); }).base();
    if (start >= end) {
        return {};
    }
    return std::string(start, end);
}

std::string decode_xml_entities(std::string text) {
    const auto replace_all = [&](const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = text.find(from, pos)) != std::string::npos) {
            text.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replace_all("&amp;", "&");
    replace_all("&lt;", "<");
    replace_all("&gt;", ">");
    replace_all("&quot;", "\"");
    replace_all("&apos;", "'");
    return text;
}

/// Extracts the inner text of the first matching <tag>...</tag> element.
std::optional<std::string> extract_tag_value(
    const std::string& xml,
    const std::string& tag,
    size_t search_from = 0) {
    const std::string open_tag = "<" + tag + ">";
    const std::string close_tag = "</" + tag + ">";

    const size_t open_pos = xml.find(open_tag, search_from);
    if (open_pos == std::string::npos) {
        return std::nullopt;
    }
    const size_t value_start = open_pos + open_tag.size();
    const size_t close_pos = xml.find(close_tag, value_start);
    if (close_pos == std::string::npos) {
        return std::nullopt;
    }
    return trim(decode_xml_entities(xml.substr(value_start, close_pos - value_start)));
}

bool parse_bool(const std::optional<std::string>& value) {
    if (!value.has_value()) {
        return false;
    }
    std::string lower = *value;
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return lower == "true" || lower == "1";
}

std::vector<std::string> extract_all_tag_values(
    const std::string& xml,
    const std::string& tag) {
    std::vector<std::string> values;
    const std::string open_tag = "<" + tag + ">";
    const std::string close_tag = "</" + tag + ">";

    size_t pos = 0;
    while ((pos = xml.find(open_tag, pos)) != std::string::npos) {
        const size_t value_start = pos + open_tag.size();
        const size_t close_pos = xml.find(close_tag, value_start);
        if (close_pos == std::string::npos) {
            break;
        }
        values.push_back(trim(decode_xml_entities(xml.substr(value_start, close_pos - value_start))));
        pos = close_pos + close_tag.size();
    }
    return values;
}

std::vector<ConfigField> parse_config_values(const std::string& xml) {
    std::vector<ConfigField> fields;
    const std::string open_block = "<FieldInformation>";
    const std::string close_block = "</FieldInformation>";

    size_t pos = 0;
    while ((pos = xml.find(open_block, pos)) != std::string::npos) {
        const size_t block_start = pos + open_block.size();
        const size_t block_end = xml.find(close_block, block_start);
        if (block_end == std::string::npos) {
            break;
        }
        const std::string block = xml.substr(block_start, block_end - block_start);

        ConfigField field;
        field.category = extract_tag_value(block, "CategoryName").value_or("General");
        field.name = extract_tag_value(block, "FieldName").value_or("");
        field.value = extract_tag_value(block, "FieldValue").value_or("");
        field.type = extract_tag_value(block, "FieldType").value_or("Text");

        if (const auto opts_block = extract_tag_value(block, "FieldOptions")) {
            field.options = extract_all_tag_values(*opts_block, "string");
        }

        if (!field.name.empty()) {
            fields.push_back(std::move(field));
        }
        pos = block_end + close_block.size();
    }
    return fields;
}

} // namespace

std::optional<GameEntry> XmlProfileParser::parse_file(const std::filesystem::path& file_path) {
    std::ifstream stream(file_path);
    if (!stream.is_open()) {
        return std::nullopt;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return parse_string(buffer.str(), file_path.stem().string());
}

GameEntry XmlProfileParser::parse_string(
    const std::string& xml_content,
    const std::string& profile_id) {
    GameEntry entry;
    entry.id = profile_id;
    entry.display_name = profile_id;
    entry.emulator_type = extract_tag_value(xml_content, "EmulatorType").value_or("");
    entry.executable_name = extract_tag_value(xml_content, "ExecutableName").value_or("");
    entry.test_menu_parameter = extract_tag_value(xml_content, "TestMenuParameter").value_or("");
    entry.test_menu_is_executable = parse_bool(extract_tag_value(xml_content, "TestMenuIsExecutable"));
    entry.has_separate_test_mode = parse_bool(extract_tag_value(xml_content, "HasSeparateTestMode"));
    entry.gun_game = parse_bool(extract_tag_value(xml_content, "GunGame"));
    entry.is_deprecated = parse_bool(extract_tag_value(xml_content, "IsDeprecated"));
    entry.config_values = parse_config_values(xml_content);
    return entry;
}

} // namespace parrotlichii::core
