#include "backend/runner_factory.hpp"

#include "backend/wine_locator.hpp"
#include "core/profile_filter.hpp"

#include <cstdlib>
#include <filesystem>

namespace parrotlichii::backend {

namespace {

LaunchCommand wrap_with_gamescope(LaunchCommand inner, const LaunchRequest& req) {
    if (!req.use_gamescope || inner.program.empty()) {
        return inner;
    }

    LaunchCommand wrapped;
    wrapped.program = "gamescope";
    wrapped.working_directory = inner.working_directory;
    wrapped.runner_name = inner.runner_name + " + gamescope";
    wrapped.environment = std::move(inner.environment);

    wrapped.arguments.push_back("-W");
    wrapped.arguments.push_back(std::to_string(req.target_width));
    wrapped.arguments.push_back("-H");
    wrapped.arguments.push_back(std::to_string(req.target_height));

    if (req.enable_fsr) {
        wrapped.arguments.push_back("-F");
        wrapped.arguments.push_back("fsr");
    }
    if (req.fullscreen) {
        wrapped.arguments.push_back("-f");
    }
    if (req.use_mangohud) {
        wrapped.arguments.push_back("--mangoapp");
    }
    wrapped.arguments.push_back("--");
    wrapped.arguments.push_back(inner.program);
    for (const auto& arg : inner.arguments) {
        wrapped.arguments.push_back(arg);
    }
    return wrapped;
}

class StandaloneWindowsRunner final : public IBackendRunner {
public:
    [[nodiscard]] std::string name() const override {
        return "Teknux Standalone (Proton/Wine)";
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        LaunchCommand cmd;
        cmd.runner_name = name();

        if (request.game.detected_executable_path.empty()) {
            cmd.error_message = "No game executable selected yet. Use 'Open Game File / ZIP...' or 'Scan Games Folder' first.";
            return cmd;
        }

        // Guard against accidentally passing an unextracted .zip archive to Proton/Wine.
        const std::string ext = std::filesystem::path(request.game.detected_executable_path).extension().string();
        if (ext == ".zip" || ext == ".ZIP") {
            cmd.error_message = "This game is still inside a .zip archive. Extract it first and select the .exe inside its folder.";
            return cmd;
        }

        const auto runtime = WineLocator::detect_best_runtime();
        if (!runtime.found) {
            cmd.error_message = "Proton or Wine was not found on this system. Install Proton-GE or Wine on SteamOS.";
            return cmd;
        }

        cmd.program = runtime.executable_path;
        cmd.working_directory = request.game.detected_root_dir.empty()
            ? std::filesystem::path(request.game.detected_executable_path).parent_path().string()
            : request.game.detected_root_dir;
        cmd.runner_name = "Teknux Direct (" + runtime.display_name + ")";

        const std::string prefix = WineLocator::prefix_for_game(request.game.id);
        std::error_code ec;
        std::filesystem::create_directories(prefix, ec);

        if (runtime.is_proton) {
            cmd.environment.emplace_back("STEAM_COMPAT_DATA_PATH", prefix);
            const char* home = std::getenv("HOME");
            const std::string steam_dir = (home && home[0] != '\0')
                ? (std::filesystem::path(home) / ".local/share/Steam").string()
                : "";
            if (!steam_dir.empty()) {
                cmd.environment.emplace_back("STEAM_COMPAT_CLIENT_INSTALL_PATH", steam_dir);
            }
            cmd.arguments.push_back("run");
        } else {
            cmd.environment.emplace_back("WINEPREFIX", prefix);
        }

        cmd.arguments.push_back(request.game.detected_executable_path);
        if (request.test_menu && !request.game.test_menu_parameter.empty()) {
            cmd.arguments.push_back(request.game.test_menu_parameter);
        }

        return wrap_with_gamescope(std::move(cmd), request);
    }
};

class StandaloneLinuxRunner final : public IBackendRunner {
public:
    [[nodiscard]] std::string name() const override {
        return "Teknux Native Linux";
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        LaunchCommand cmd;
        cmd.runner_name = name();

        if (request.game.detected_executable_path.empty()) {
            cmd.error_message = "No game ELF executable selected yet. Use 'Open Game File / ZIP...' or 'Scan Games Folder' first.";
            return cmd;
        }

        const std::string ext = std::filesystem::path(request.game.detected_executable_path).extension().string();
        if (ext == ".zip" || ext == ".ZIP") {
            cmd.error_message = "This game is still inside a .zip archive. Extract it first and select the .elf inside its folder.";
            return cmd;
        }

        cmd.program = request.game.detected_executable_path;
        cmd.working_directory = request.game.detected_root_dir.empty()
            ? std::filesystem::path(request.game.detected_executable_path).parent_path().string()
            : request.game.detected_root_dir;

        if (request.test_menu && !request.game.test_menu_parameter.empty()) {
            cmd.arguments.push_back(request.game.test_menu_parameter);
        }

        return wrap_with_gamescope(std::move(cmd), request);
    }
};

} // namespace

std::unique_ptr<IBackendRunner> RunnerFactory::create_for_emulator(
    const std::string& emulator_type) {
    if (core::ProfileFilter::is_native_linux_backend(emulator_type)) {
        return std::make_unique<StandaloneLinuxRunner>();
    }
    return std::make_unique<StandaloneWindowsRunner>();
}

} // namespace parrotlichii::backend
