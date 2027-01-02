#include "steamos/xdg_paths.hpp"

#include <cstdlib>
#include <string>

namespace parrotlichii::steamos {

namespace {

std::filesystem::path env_or_home(const char* env_name, const char* home_relative) {
    if (const char* val = std::getenv(env_name); val != nullptr && val[0] != '\0') {
        return std::filesystem::path(val) / "parrotlichii";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::filesystem::path(home) / home_relative / "parrotlichii";
    }
    return std::filesystem::temp_directory_path() / "parrotlichii";
}

} // namespace

std::filesystem::path XdgPaths::data_dir() {
    return env_or_home("XDG_DATA_HOME", ".local/share");
}

std::filesystem::path XdgPaths::config_dir() {
    return env_or_home("XDG_CONFIG_HOME", ".config");
}

std::filesystem::path XdgPaths::cache_dir() {
    return env_or_home("XDG_CACHE_HOME", ".cache");
}

bool XdgPaths::is_inside_gamescope() {
    if (const char* gamescope = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
        gamescope != nullptr && gamescope[0] != '\0') {
        return true;
    }
    if (const char* desktop = std::getenv("XDG_CURRENT_DESKTOP");
        desktop != nullptr && std::string(desktop) == "gamescope") {
        return true;
    }
    if (const char* gamepad_ui = std::getenv("SteamGamepadUI");
        gamepad_ui != nullptr && std::string(gamepad_ui) == "1") {
        return true;
    }
    return false;
}

bool XdgPaths::is_steam_deck_mode() {
    const char* deck = std::getenv("SteamDeck");
    if (deck != nullptr && std::string(deck) == "1") {
        return true;
    }
    return is_inside_gamescope();
}

} // namespace parrotlichii::steamos
