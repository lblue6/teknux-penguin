#pragma once

#include <string>

namespace parrotlichii::backend {

/// Discovers installed Wine or Proton runtimes on Linux / SteamOS so Windows
/// arcade PC executables (e.g. AMContra.exe) can be launched cleanly without
/// requiring users to configure compatibility tools manually.
struct RuntimeInfo {
    bool found = false;
    bool is_proton = false;
    std::string executable_path;   ///< Full path to wine or proton binary
    std::string display_name;      ///< e.g. "Proton-GE", "Proton Experimental", "wine"
};

class WineLocator {
public:
    /// Searches Proton-GE (compatibilitytools.d), official Steam Proton, and
    /// finally system wine on PATH. When `preferred_name` is non-empty, returns
    /// that exact Proton directory if installed.
    [[nodiscard]] static RuntimeInfo detect_best_runtime(
        const std::string& preferred_name = "");

    /// Returns a writable, per-game Wine/Proton prefix path under XDG data storage.
    [[nodiscard]] static std::string prefix_for_game(const std::string& game_id);
};

} // namespace parrotlichii::backend
