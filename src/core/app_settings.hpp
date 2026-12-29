#pragma once

#include <string>

namespace parrotlichii::core {

/// Stores user-selected directories under XDG data/config storage so Steam Deck
/// users never need to type Launch Options or terminal commands.
/// Uses std::string in the public header to stay compatible with Qt 6.2 moc.
struct AppSettings {
    std::string teknoparrot_root;
    std::string bios_dir;
    std::string last_games_dir;
    bool prefer_direct_wine = false;
    bool free_play = false;

    /// Saves settings atomically to a key=value file.
    bool save(const std::string& file_path) const;

    /// Loads settings if the file exists (missing keys keep default empty strings).
    static AppSettings load(const std::string& file_path);

    /// Returns true if a valid SEGA Chihiro EmuMediaBoard BIOS file is found
    /// inside either `bios_dir` or `teknoparrot_root/EmuMediaBoard`.
    [[nodiscard]] bool has_chihiro_bios() const;
};

} // namespace parrotlichii::core
