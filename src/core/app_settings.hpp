#pragma once

#include <filesystem>
#include <string>

namespace parrotlichii::core {

/// Stores user-selected directories under XDG data/config storage so Steam Deck
/// users never need to type Launch Options or terminal commands.
struct AppSettings {
    std::string teknoparrot_root;
    std::string bios_dir;
    std::string last_games_dir;

    /// Saves settings atomically to a key=value file.
    bool save(const std::filesystem::path& file_path) const;

    /// Loads settings if the file exists (missing keys keep default empty strings).
    static AppSettings load(const std::filesystem::path& file_path);

    /// Returns true if a valid SEGA Chihiro EmuMediaBoard BIOS file is found
    /// inside either `bios_dir` or `teknoparrot_root/EmuMediaBoard`.
    [[nodiscard]] bool has_chihiro_bios() const;
};

} // namespace parrotlichii::core
