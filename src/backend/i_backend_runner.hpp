#pragma once

#include "core/game_entry.hpp"

#include <string>
#include <utility>
#include <vector>

namespace parrotlichii::backend {

/// Describes how a game should be launched on Linux / SteamOS.
struct LaunchRequest {
    core::GameEntry game;
    std::string teknoparrot_root;
    bool test_menu = false;
    bool free_play = false;
    bool fullscreen = true;
    bool prefer_direct_wine = false;
    bool use_gamescope = false;
    bool use_mangohud = false;
    bool enable_fsr = true;
    int target_width = 1280;
    int target_height = 800;
};

/// Result of constructing or executing a backend command.
struct LaunchCommand {
    std::string program;
    std::vector<std::string> arguments;
    std::string working_directory;
    std::string runner_name;
    std::vector<std::pair<std::string, std::string>> environment;
    std::string error_message; ///< Non-empty when standalone launch prerequisites are missing
};

/// Strategy interface decoupling the Qt6 UI from the underlying launcher
/// (TeknoParrotUi, ElfLoader2, or future open-source OpenParrot backends).
class IBackendRunner {
public:
    virtual ~IBackendRunner() = default;

    [[nodiscard]] virtual std::string name() const = 0;

    /// Builds an argument vector safely (never concatenating into a shell string).
    [[nodiscard]] virtual LaunchCommand build_command(const LaunchRequest& request) const = 0;
};

} // namespace parrotlichii::backend
