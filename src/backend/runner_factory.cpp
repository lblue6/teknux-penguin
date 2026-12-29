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

/// Copies a clean-room shim library bundled in the AppImage into the game folder
/// (backing up the original once as *.orig) so the runner loads our local layer.
void install_bundled_shim_if_available(
    const std::string& shim_subdir,
    const std::filesystem::path& game_dir,
    const std::string& filename,
    bool backup_existing = true) {
    if (shim_subdir.empty() || game_dir.empty()) {
        return;
    }

    std::error_code ec;
    const char* appdir = std::getenv("APPDIR");
    std::vector<std::filesystem::path> candidates;
    if (appdir && appdir[0] != '\0') {
        candidates.push_back(
            std::filesystem::path(appdir) / "usr/share/teknux-penguin/shims" / shim_subdir / filename);
    }
    candidates.push_back(
        std::filesystem::path("shims") / shim_subdir / "build" / filename);
    candidates.push_back(
        std::filesystem::path("shims") / shim_subdir / filename);

    std::filesystem::path shim_src;
    for (const auto& c : candidates) {
        if (std::filesystem::is_regular_file(c, ec)) {
            shim_src = c;
            break;
        }
    }
    if (shim_src.empty()) {
        return;
    }

    const auto dst = game_dir / filename;
    const auto backup = game_dir / (filename + ".orig");
    if (backup_existing && std::filesystem::exists(dst, ec) && !std::filesystem::exists(backup, ec)) {
        std::filesystem::copy_file(dst, backup, ec);
    }
    if (std::filesystem::exists(dst, ec)) {
        std::filesystem::permissions(
            dst,
            std::filesystem::perms::owner_write,
            std::filesystem::perm_options::add,
            ec);
    }
    std::filesystem::copy_file(
        shim_src, dst, std::filesystem::copy_options::overwrite_existing, ec);
}

std::string build_lindbergh_lib32_path(const std::filesystem::path& game_dir) {
    std::vector<std::string> parts;
    if (!game_dir.empty()) {
        parts.push_back(game_dir.string());
    }
    // Modern Mesa AMD RADV 32-bit driver must precede older Steam runtime libs.
    parts.emplace_back("/usr/lib32");
    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        const std::filesystem::path home_dir(home);
        const std::filesystem::path steam_i386 =
            home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime/steam-runtime/usr/lib/i386-linux-gnu";
        const std::filesystem::path lutris_i386 =
            home_dir / ".var/app/net.lutris.Lutris/data/lutris/runtime/Ubuntu-18.04-i686";
        std::error_code ec;
        if (std::filesystem::is_directory(steam_i386, ec)) {
            parts.push_back(steam_i386.string());
        }
        if (std::filesystem::is_directory(lutris_i386, ec)) {
            parts.push_back(lutris_i386.string());
        }
    }

    std::string joined;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            joined += ':';
        }
        joined += parts[i];
    }
    return joined;
}

class StandaloneWindowsRunner final : public IBackendRunner {
public:
    [[nodiscard]] std::string name() const override {
        return "Teknux Engine (Proton/Wine)";
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        LaunchCommand cmd;
        cmd.runner_name = name();

        if (request.game.detected_executable_path.empty()) {
            cmd.error_message = "No game executable selected yet. Use 'Open Game File / ZIP...' or 'Scan Games Folder' first.";
            return cmd;
        }

        const std::filesystem::path exe_path(request.game.detected_executable_path);
        const std::string ext = exe_path.extension().string();
        if (ext == ".zip" || ext == ".ZIP") {
            cmd.error_message = "This game is still inside a .zip archive. Extract the folder first and select the game folder or executable inside it.";
            return cmd;
        }

        // Pin GE-Proton10-34 for Contra: Evolution (verified sharp DXVK video, audio, and XInput).
        const std::string preferred = (request.game.id == "Contra") ? "GE-Proton10-34" : "";
        const auto runtime = WineLocator::detect_best_runtime(preferred);
        if (!runtime.found) {
            cmd.error_message = "Proton or Wine was not found on this system. Install Proton-GE or Wine on SteamOS.";
            return cmd;
        }

        const std::filesystem::path game_dir = request.game.detected_root_dir.empty()
            ? exe_path.parent_path()
            : std::filesystem::path(request.game.detected_root_dir);

        // Install Teknux Penguin's own clean-room libacio.dll shim for Contra: Evolution.
        if (request.game.id == "Contra") {
            install_bundled_shim_if_available("contra", game_dir, "libacio.dll");
        }

        cmd.program = runtime.executable_path;
        cmd.working_directory = game_dir.string();
        cmd.runner_name = "Teknux Engine (" + runtime.display_name + ")";

        const std::string prefix_id = (request.game.id == "Contra" && runtime.display_name == "GE-Proton10-34")
            ? "test_GE-Proton10-34"
            : request.game.id;
        const std::string prefix = WineLocator::prefix_for_game(prefix_id);
        std::error_code ec;
        std::filesystem::create_directories(prefix, ec);

        if (runtime.is_proton) {
            cmd.environment.emplace_back("STEAM_COMPAT_DATA_PATH", prefix);
            const char* home = std::getenv("HOME");
            if (home && home[0] != '\0') {
                cmd.environment.emplace_back(
                    "STEAM_COMPAT_CLIENT_INSTALL_PATH",
                    (std::filesystem::path(home) / ".local/share/Steam").string());
            }
            cmd.arguments.push_back("run");
        } else {
            cmd.environment.emplace_back("WINEPREFIX", prefix);
        }

        // Load our local libacio.dll shim directly inside Wine/Proton and pass
        // launcher-managed Free Play + universal host exit dialog flags.
        cmd.environment.emplace_back("WINEDLLOVERRIDES", "libacio=n,b");
        cmd.environment.emplace_back("TEKNUX_FREEPLAY", request.free_play ? "1" : "0");
        cmd.environment.emplace_back("TEKNUX_HOST_EXIT_DIALOG", "1");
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
            cmd.error_message = "This game is still inside a .zip archive. Extract the folder first and select the game folder or Linux ELF executable (e.g. abc) inside it.";
            return cmd;
        }

        const std::filesystem::path exe_path(request.game.detected_executable_path);
        const std::filesystem::path game_dir = request.game.detected_root_dir.empty()
            ? exe_path.parent_path()
            : std::filesystem::path(request.game.detected_root_dir);

        const bool is_lindbergh_abc =
            request.game.id == "abcELF2" ||
            request.game.emulator_type == "Lindbergh" ||
            exe_path.filename() == "abc";

        cmd.working_directory = game_dir.string();

        if (is_lindbergh_abc) {
            // Ensure our clean-room 32-bit Lindbergh libraries exist in the game folder.
            install_bundled_shim_if_available("lindbergh", game_dir, "libsegaapi.so", false);
            install_bundled_shim_if_available("lindbergh", game_dir, "liblindbergh_hook.so", false);

            const std::string lib32 = build_lindbergh_lib32_path(game_dir);
            cmd.runner_name = "Teknux Lindbergh (Native 32-bit)";

            // Pass 32-bit LD_LIBRARY_PATH / LD_PRELOAD strictly to the child `abc`
            // process via `env` so `gamescope` itself never inherits 32-bit libraries.
            if (request.use_gamescope) {
                cmd.program = "gamescope";
                cmd.runner_name += " + gamescope";
                cmd.arguments.push_back("-W");
                cmd.arguments.push_back(std::to_string(request.target_width));
                cmd.arguments.push_back("-H");
                cmd.arguments.push_back(std::to_string(request.target_height));
                cmd.arguments.push_back("-S");
                cmd.arguments.push_back("fit");
                if (request.fullscreen) {
                    cmd.arguments.push_back("-f");
                }
                cmd.arguments.push_back("--");
                cmd.arguments.push_back("env");
            } else {
                cmd.program = "env";
            }

            cmd.arguments.push_back("LIBGL_DRIVERS_PATH=/usr/lib32/dri");
            cmd.arguments.push_back("LD_LIBRARY_PATH=" + lib32);
            // Bare filename avoids ld.so splitting on spaces inside game folder names.
            cmd.arguments.push_back("LD_PRELOAD=liblindbergh_hook.so");
            cmd.arguments.push_back(request.free_play ? "TEKNUX_FREEPLAY=1" : "TEKNUX_FREEPLAY=0");
            cmd.arguments.push_back("TEKNUX_HOST_EXIT_DIALOG=1");
            cmd.arguments.push_back(request.game.detected_executable_path);
            if (request.free_play) {
                cmd.arguments.push_back("-freeplay");
            }
            if (request.test_menu && !request.game.test_menu_parameter.empty()) {
                cmd.arguments.push_back(request.game.test_menu_parameter);
            }
            return cmd;
        }

        cmd.program = request.game.detected_executable_path;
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
