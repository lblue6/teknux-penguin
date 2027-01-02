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

namespace {

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - ('A' - 'a'));
        }
    }
    return s;
}

bool read_cstring(const std::vector<uint8_t>& buf, size_t& pos, std::string& out) {
    out.clear();
    while (pos < buf.size()) {
        const uint8_t b = buf[pos++];
        if (b == 0x00) {
            return true;
        }
        out.push_back(static_cast<char>(b));
    }
    return false;
}

void skip_vdf_map(const std::vector<uint8_t>& buf, size_t& pos) {
    while (pos < buf.size()) {
        const uint8_t type = buf[pos++];
        if (type == kVdfEnd) {
            return;
        }
        std::string key;
        if (!read_cstring(buf, pos, key)) {
            return;
        }
        if (type == kVdfMapStart) {
            skip_vdf_map(buf, pos);
        } else if (type == kVdfString) {
            std::string val;
            if (!read_cstring(buf, pos, val)) {
                return;
            }
        } else if (type == kVdfInt32) {
            if (pos + 4 > buf.size()) {
                pos = buf.size();
                return;
            }
            pos += 4;
        } else {
            pos = buf.size();
            return;
        }
    }
}

std::filesystem::path locate_bundled_steam_art_dir(const std::filesystem::path& override_dir) {
    std::error_code ec;
    if (!override_dir.empty() && std::filesystem::is_directory(override_dir, ec)) {
        return override_dir;
    }
    std::vector<std::filesystem::path> candidates;
    if (const char* appdir = std::getenv("APPDIR"); appdir && appdir[0] != '\0') {
        candidates.push_back(std::filesystem::path(appdir) / "usr/share/teknux-penguin/steam_art");
    }
    candidates.emplace_back("assets/steam_art");
    for (const auto& c : candidates) {
        if (std::filesystem::is_directory(c, ec)) {
            return c;
        }
    }
    return {};
}

} // namespace

std::vector<uint32_t> SteamShortcutWriter::find_launcher_shortcut_app_ids(
    const std::filesystem::path& vdf_path) {
    std::vector<uint32_t> matches;
    std::ifstream in(vdf_path, std::ios::binary);
    if (!in.is_open()) {
        return matches;
    }
    const std::vector<uint8_t> buf(
        (std::istreambuf_iterator<char>(in)),
        std::istreambuf_iterator<char>());

    size_t pos = 0;
    if (pos >= buf.size() || buf[pos++] != kVdfMapStart) {
        return matches;
    }
    std::string root_key;
    if (!read_cstring(buf, pos, root_key)) {
        return matches;
    }

    while (pos < buf.size()) {
        const uint8_t entry_type = buf[pos++];
        if (entry_type == kVdfEnd) {
            break;
        }
        std::string entry_key;
        if (!read_cstring(buf, pos, entry_key)) {
            break;
        }
        if (entry_type != kVdfMapStart) {
            break;
        }

        bool has_appid = false;
        uint32_t app_id = 0;
        std::string app_name;
        std::string exe_path;

        while (pos < buf.size()) {
            const uint8_t ftype = buf[pos++];
            if (ftype == kVdfEnd) {
                break;
            }
            std::string fkey;
            if (!read_cstring(buf, pos, fkey)) {
                pos = buf.size();
                break;
            }
            const std::string lkey = to_lower_ascii(fkey);
            if (ftype == kVdfMapStart) {
                skip_vdf_map(buf, pos);
            } else if (ftype == kVdfString) {
                std::string fval;
                if (!read_cstring(buf, pos, fval)) {
                    pos = buf.size();
                    break;
                }
                if (lkey == "appname") {
                    app_name = fval;
                } else if (lkey == "exe") {
                    exe_path = fval;
                }
            } else if (ftype == kVdfInt32) {
                if (pos + 4 > buf.size()) {
                    pos = buf.size();
                    break;
                }
                const uint32_t val =
                    static_cast<uint32_t>(buf[pos]) |
                    (static_cast<uint32_t>(buf[pos + 1]) << 8) |
                    (static_cast<uint32_t>(buf[pos + 2]) << 16) |
                    (static_cast<uint32_t>(buf[pos + 3]) << 24);
                pos += 4;
                if (lkey == "appid") {
                    app_id = val;
                    has_appid = true;
                }
            } else {
                pos = buf.size();
                break;
            }
        }

        const std::string hay = to_lower_ascii(app_name + " " + exe_path);
        const bool is_teknux =
            (hay.find("teknux") != std::string::npos) ||
            (hay.find("parrotlichii") != std::string::npos);
        if (is_teknux) {
            if (!has_appid) {
                app_id = compute_shortcut_app_id(exe_path + app_name);
            }
            matches.push_back(app_id);
        }
    }
    return matches;
}

size_t SteamShortcutWriter::install_launcher_artwork(const std::filesystem::path& art_dir_override) {
    const auto art_dir = locate_bundled_steam_art_dir(art_dir_override);
    if (art_dir.empty()) {
        return 0;
    }

    const std::vector<std::pair<std::string, std::string>> art_mappings = {
        {"capsule.png",      "p.png"},
        {"wide_capsule.png", ".png"},
        {"hero.png",         "_hero.png"},
        {"logo.png",         "_logo.png"},
        {"icon.png",         "_icon.png"},
    };

    size_t installed = 0;
    std::error_code ec;
    for (const auto& vdf_path : find_shortcuts_vdf_paths()) {
        if (!std::filesystem::is_regular_file(vdf_path, ec)) {
            continue;
        }
        const auto app_ids = find_launcher_shortcut_app_ids(vdf_path);
        if (app_ids.empty()) {
            continue;
        }
        const auto grid_dir = vdf_path.parent_path() / "grid";
        std::filesystem::create_directories(grid_dir, ec);
        for (const uint32_t app_id : app_ids) {
            const std::string id_str = std::to_string(app_id);
            for (const auto& [src_name, dst_suffix] : art_mappings) {
                const auto src = art_dir / src_name;
                if (!std::filesystem::is_regular_file(src, ec)) {
                    continue;
                }
                const auto dst = grid_dir / (id_str + dst_suffix);
                if (std::filesystem::copy_file(
                        src, dst, std::filesystem::copy_options::overwrite_existing, ec)) {
                    ++installed;
                }
            }
        }
    }
    return installed;
}

} // namespace parrotlichii::steamos
