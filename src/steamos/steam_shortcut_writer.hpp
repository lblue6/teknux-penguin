#pragma once

#include "core/game_entry.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace parrotlichii::steamos {

/// Result of registering a Non-Steam shortcut in Steam's binary shortcuts.vdf.
struct ShortcutWriteResult {
    bool ok = false;
    std::string message;
    std::filesystem::path vdf_path;
};

/// Writes Non-Steam Game entries into SteamOS's binary shortcuts.vdf format
/// so Teknux Penguin arcade titles appear directly inside Gaming Mode.
class SteamShortcutWriter {
public:
    /// Searches standard SteamOS / Linux Steam userdata folders for shortcuts.vdf
    /// (creating the path for the first discovered user account if needed).
    [[nodiscard]] static std::vector<std::filesystem::path> find_shortcuts_vdf_paths();

    /// Encodes a single shortcut entry into Steam binary VDF bytes.
    [[nodiscard]] static std::vector<uint8_t> encode_shortcut_entry(
        const std::string& index_key,
        uint32_t app_id,
        const std::string& app_name,
        const std::string& exe_path,
        const std::string& start_dir,
        const std::string& launch_options,
        const std::string& icon_path);

    /// Appends a game shortcut into the specified shortcuts.vdf file (creating
    /// a valid root VDF object if the file does not yet exist).
    static ShortcutWriteResult add_game_shortcut(
        const std::filesystem::path& vdf_path,
        const core::GameEntry& game,
        const std::string& launcher_exe,
        const std::string& tp_root,
        const std::string& icon_path = "");

    /// Extracts Steam Non-Steam appids from shortcuts.vdf whose AppName or Exe
    /// matches Teknux Penguin / ParrotLichii (case-insensitive).
    [[nodiscard]] static std::vector<uint32_t> find_launcher_shortcut_app_ids(
        const std::filesystem::path& vdf_path);

    /// Installs bundled Steam Deck artwork (Capsule, Wide Capsule, Hero, Logo, Icon)
    /// into Steam's userdata/*/config/grid/ folder for any Teknux Penguin Non-Steam
    /// shortcut found in shortcuts.vdf. Returns the number of grid files installed.
    static size_t install_launcher_artwork(const std::filesystem::path& art_dir_override = {});
};

} // namespace parrotlichii::steamos
