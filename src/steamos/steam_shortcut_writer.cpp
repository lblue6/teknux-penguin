#include "steamos/steam_shortcut_writer.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace parrotlichii::steamos {

namespace {

constexpr uint8_t kVdfMapStart = 0x00;
constexpr uint8_t kVdfString   = 0x01;
constexpr uint8_t kVdfInt32    = 0x02;
constexpr uint8_t kVdfEnd      = 0x08;

void append_cstring(std::vector<uint8_t>& buf, const std::string& value) {
    buf.insert(buf.end(), value.begin(), value.end());
    buf.push_back(0x00);
}

void append_string_field(
    std::vector<uint8_t>& buf,
    const std::string& key,
    const std::string& value) {
    buf.push_back(kVdfString);
    append_cstring(buf, key);
    append_cstring(buf, value);
}

void append_int32_field(
    std::vector<uint8_t>& buf,
    const std::string& key,
    uint32_t value) {
    buf.push_back(kVdfInt32);
    append_cstring(buf, key);
    buf.push_back(static_cast<uint8_t>(value & 0xFF));
    buf.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
}

/// Generates a deterministic Non-Steam shortcut appid (high bit set per Steam spec).
uint32_t compute_shortcut_app_id(const std::string& key) {
    uint32_t hash = 2166136261u;
    for (unsigned char ch : key) {
        hash ^= ch;
        hash *= 16777619u;
    }
    return hash | 0x80000000u;
}

/// Counts existing top-level shortcut indices inside an existing binary VDF buffer.
size_t count_existing_entries(const std::vector<uint8_t>& data) {
    // Simple heuristic: count occurrences of "AppName\0" (case-sensitive Steam key).
    const std::string needle = "AppName";
    size_t count = 0;
    for (size_t i = 0; i + needle.size() + 1 < data.size(); ++i) {
        if (data[i] == kVdfString &&
            std::equal(needle.begin(), needle.end(), data.begin() + static_cast<long>(i + 1)) &&
            data[i + 1 + needle.size()] == 0x00) {
            ++count;
        }
    }
    return count;
}

} // namespace

std::vector<std::filesystem::path> SteamShortcutWriter::find_shortcuts_vdf_paths() {
    std::vector<std::filesystem::path> results;
    const char* home = std::getenv("HOME");
    if (home == nullptr || home[0] == '\0') {
        return results;
    }

    const std::vector<std::filesystem::path> steam_roots = {
        std::filesystem::path(home) / ".local/share/Steam/userdata",
        std::filesystem::path(home) / ".steam/steam/userdata"
    };

    std::error_code ec;
    for (const auto& userdata : steam_roots) {
        if (!std::filesystem::exists(userdata, ec) || !std::filesystem::is_directory(userdata, ec)) {
            continue;
        }
        for (const auto& user_dir : std::filesystem::directory_iterator(userdata, ec)) {
            if (!user_dir.is_directory(ec)) {
                continue;
            }
            const auto name = user_dir.path().filename().string();
            if (name == "0" || name == "anonymous") {
                continue;
            }
            const auto vdf = user_dir.path() / "config/shortcuts.vdf";
            results.push_back(vdf);
        }
        if (!results.empty()) {
            break;
        }
    }
    return results;
}

std::vector<uint8_t> SteamShortcutWriter::encode_shortcut_entry(
    const std::string& index_key,
    uint32_t app_id,
    const std::string& app_name,
    const std::string& exe_path,
    const std::string& start_dir,
    const std::string& launch_options,
    const std::string& icon_path) {
    std::vector<uint8_t> buf;
    buf.reserve(256);

    buf.push_back(kVdfMapStart);
    append_cstring(buf, index_key);

    append_int32_field(buf, "appid", app_id);
    append_string_field(buf, "AppName", app_name);
    append_string_field(buf, "Exe", "\"" + exe_path + "\"");
    append_string_field(buf, "StartDir", "\"" + start_dir + "\"");
    append_string_field(buf, "icon", icon_path);
    append_string_field(buf, "ShortcutPath", "");
    append_string_field(buf, "LaunchOptions", launch_options);
    append_int32_field(buf, "IsHidden", 0);
    append_int32_field(buf, "AllowDesktopConfig", 1);
    append_int32_field(buf, "AllowOverlay", 1);
    append_int32_field(buf, "OpenVR", 0);
    append_int32_field(buf, "Devkit", 0);
    append_string_field(buf, "DevkitGameID", "");
    append_int32_field(buf, "DevkitOverrideAppID", 0);
    append_int32_field(buf, "LastPlayTime", 0);
    append_string_field(buf, "FlatpakAppID", "");

    // Empty "tags" sub-map
    buf.push_back(kVdfMapStart);
    append_cstring(buf, "tags");
    buf.push_back(kVdfEnd);

    // End shortcut entry map
    buf.push_back(kVdfEnd);
    return buf;
}

ShortcutWriteResult SteamShortcutWriter::add_game_shortcut(
    const std::filesystem::path& vdf_path,
    const core::GameEntry& game,
    const std::string& launcher_exe,
    const std::string& tp_root,
    const std::string& icon_path) {
    ShortcutWriteResult result;
    result.vdf_path = vdf_path;

    std::error_code ec;
    if (vdf_path.has_parent_path()) {
        std::filesystem::create_directories(vdf_path.parent_path(), ec);
    }

    std::vector<uint8_t> existing;
    if (std::filesystem::exists(vdf_path, ec)) {
        std::ifstream in(vdf_path, std::ios::binary);
        if (!in.is_open()) {
            result.message = "Could not open existing shortcuts.vdf for reading.";
            return result;
        }
        existing.assign(
            std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>());
    }

    // Initialize empty binary VDF root if file is missing or too short.
    if (existing.size() < 2) {
        existing.clear();
        existing.push_back(kVdfMapStart);
        append_cstring(existing, "shortcuts");
        existing.push_back(kVdfEnd);
        existing.push_back(kVdfEnd);
    }

    // Remove the two trailing map-end bytes so we can splice in the new entry.
    if (existing.back() == kVdfEnd) existing.pop_back();
    if (!existing.empty() && existing.back() == kVdfEnd) existing.pop_back();

    const size_t next_index = count_existing_entries(existing);
    // SteamOS Gaming Mode already wraps Non-Steam shortcuts in gamescope;
    // omit --gamescope to avoid nested gamescope Vulkan WSI swapchain errors.
    const std::string launch_opts = "--tp-root \"" + tp_root + "\" --game " + game.id;
    const uint32_t app_id = compute_shortcut_app_id(launcher_exe + game.id);

    const auto entry_bytes = encode_shortcut_entry(
        std::to_string(next_index),
        app_id,
        game.display_name,
        launcher_exe,
        tp_root,
        launch_opts,
        icon_path);

    existing.insert(existing.end(), entry_bytes.begin(), entry_bytes.end());
    existing.push_back(kVdfEnd);
    existing.push_back(kVdfEnd);

    const auto tmp_path = vdf_path.string() + ".tmp";
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        result.message = "Could not write shortcuts.vdf temporary file.";
        return result;
    }
    out.write(reinterpret_cast<const char*>(existing.data()),
              static_cast<std::streamsize>(existing.size()));
    out.close();

    if (!out) {
        result.message = "Failed while flushing shortcuts.vdf.";
        return result;
    }

    std::filesystem::rename(tmp_path, vdf_path, ec);
    if (ec) {
        std::filesystem::remove(tmp_path, ec);
        result.message = "Failed to replace shortcuts.vdf atomically.";
        return result;
    }

    result.ok = true;
    result.message = "Added '" + game.display_name + "' to Steam shortcuts. Restart Steam to see it in Gaming Mode.";
    return result;
}

} // namespace parrotlichii::steamos
