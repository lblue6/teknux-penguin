#pragma once

#include <filesystem>

namespace parrotlichii::steamos {

/// Resolves writable XDG directories so ParrotLichii behaves cleanly on
/// SteamOS's read-only root filesystem (never writing next to the AppImage).
class XdgPaths {
public:
    [[nodiscard]] static std::filesystem::path data_dir();
    [[nodiscard]] static std::filesystem::path config_dir();
    [[nodiscard]] static std::filesystem::path cache_dir();

    /// Returns true when running inside an active Gamescope / SteamOS Gaming Mode compositor.
    [[nodiscard]] static bool is_inside_gamescope();

    /// Returns true when running inside Steam Deck Gaming Mode or gamescope.
    [[nodiscard]] static bool is_steam_deck_mode();
};

} // namespace parrotlichii::steamos
