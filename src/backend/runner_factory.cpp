#include "backend/runner_factory.hpp"

#include "backend/wine_locator.hpp"
#include "core/profile_filter.hpp"
#include "steamos/xdg_paths.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace parrotlichii::backend {

namespace {

/// Disables SteamOS's Gamescope Vulkan WSI implicit layer so child Proton/DXVK
/// and native Linux OpenGL/Vulkan processes never hit the
/// "CreateSwapchainKHR: Creating swapchain for non-Gamescope swapchain" error
/// when launched from Teknux Penguin inside Steam Deck Gaming Mode.
void disable_gamescope_wsi_layer(LaunchCommand& cmd) {
    cmd.environment.emplace_back("ENABLE_GAMESCOPE_WSI", "0");
    cmd.environment.emplace_back("DISABLE_GAMESCOPE_WSI", "1");
}

LaunchCommand wrap_with_gamescope(LaunchCommand inner, const LaunchRequest& req) {
    // Never spawn a nested gamescope when already running inside SteamOS Gaming
    // Mode's top-level gamescope session; nesting breaks Vulkan WSI hooking.
    if (!req.use_gamescope || inner.program.empty() || steamos::XdgPaths::is_inside_gamescope()) {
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
        const std::filesystem::path legacy_i386 =
            home_dir / ".local/share/Steam/steamapps/common/LegacySteamRuntime/steam-runtime/usr/lib/i386-linux-gnu";
        const std::filesystem::path soldier_var =
            home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime_soldier/var";
        const std::filesystem::path lutris_i386 =
            home_dir / ".var/app/net.lutris.Lutris/data/lutris/runtime/Ubuntu-18.04-i686";
        std::error_code ec;
        if (std::filesystem::is_directory(steam_i386, ec)) {
            parts.push_back(steam_i386.string());
        }
        if (std::filesystem::is_directory(legacy_i386, ec)) {
            parts.push_back(legacy_i386.string());
        }
        if (std::filesystem::is_directory(soldier_var, ec)) {
            for (const auto& entry : std::filesystem::directory_iterator(soldier_var, ec)) {
                const auto glu_dir = entry.path() / "usr/lib/i386-linux-gnu";
                if (std::filesystem::is_regular_file(glu_dir / "libGLU.so.1", ec)) {
                    parts.push_back(glu_dir.string());
                    break;
                }
            }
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

        const bool is_aliens =
            request.game.id == "AliensExtermination" ||
            exe_path.filename() == "aliens dehasped.exe";

        // Pin verified Proton runtimes per title:
        // - Contra: Evolution -> GE-Proton10-34 (sharp DXVK video, audio, and XInput).
        // - Aliens: Extermination -> Proton - Experimental (avoids GE-Proton10-34 xvidmode crash).
        std::string preferred;
        if (request.game.id == "Contra") {
            preferred = "GE-Proton10-34";
        } else if (is_aliens) {
            preferred = "Proton - Experimental";
        }

        const auto runtime = WineLocator::detect_best_runtime(preferred);
        if (!runtime.found) {
            cmd.error_message = "Proton or Wine was not found on this system. Install Proton-GE or Wine on SteamOS.";
            return cmd;
        }

        const std::filesystem::path game_dir = request.game.detected_root_dir.empty()
            ? exe_path.parent_path()
            : std::filesystem::path(request.game.detected_root_dir);

        // Aliens: Extermination must run with cwd = DATA/ so OpenAL32.dll, glut32.dll,
        // and our clean-room hid.dll shim load alongside `aliens dehasped.exe`.
        const std::filesystem::path work_dir = is_aliens ? exe_path.parent_path() : game_dir;

        // Install Teknux Penguin's bundled clean-room shims & arcade bezels into the game folder.
        if (request.game.id == "Contra") {
            install_bundled_shim_if_available("contra", game_dir, "libacio.dll");
            install_bundled_shim_if_available("contra", game_dir, "bezel.bmp", false);
        } else if (is_aliens) {
            install_bundled_shim_if_available("aliens", work_dir, "hid.dll", false);
            install_bundled_shim_if_available("aliens", work_dir, "bezel.bmp", false);
        }

        cmd.program = runtime.executable_path;
        cmd.working_directory = work_dir.string();
        cmd.runner_name = "Teknux Engine (" + runtime.display_name + ")";

        const std::string prefix_id = (request.game.id == "Contra" && runtime.display_name == "GE-Proton10-34")
            ? "test_GE-Proton10-34"
            : request.game.id;
        const std::string prefix = WineLocator::prefix_for_game(prefix_id);
        std::error_code ec;
        std::filesystem::create_directories(prefix, ec);

        // Aliens: Extermination hardcodes C:\PC\ALIENS\{DATA,AUDIO,shaders}.
        // Link drive_c/PC/ALIENS inside the prefix to the actual game root directory.
        if (is_aliens) {
            std::filesystem::path aliens_root = work_dir;
            if (aliens_root.filename() == "DATA" || aliens_root.filename() == "data") {
                aliens_root = aliens_root.parent_path();
            }
            const std::filesystem::path pc_dir = runtime.is_proton
                ? (std::filesystem::path(prefix) / "pfx" / "drive_c" / "PC")
                : (std::filesystem::path(prefix) / "drive_c" / "PC");
            std::filesystem::create_directories(pc_dir, ec);
            const std::filesystem::path link_path = pc_dir / "ALIENS";
            std::filesystem::remove(link_path, ec);
            std::filesystem::create_directory_symlink(aliens_root, link_path, ec);
        }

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

        // Load our clean-room DLL shim directly inside Wine/Proton and pass
        // launcher-managed Free Play + universal host exit dialog flags.
        if (is_aliens) {
            cmd.environment.emplace_back("WINEDLLOVERRIDES", "hid=n,b");
            // Prevent 1000 ms XWayland/Mesa Present VBlank stalls in OpenGL SwapBuffers.
            cmd.environment.emplace_back("vblank_mode", "0");
        } else {
            cmd.environment.emplace_back("WINEDLLOVERRIDES", "libacio=n,b");
        }
        disable_gamescope_wsi_layer(cmd);
        cmd.environment.emplace_back("TEKNUX_FREEPLAY", request.free_play ? "1" : "0");
        // Use each shim's in-framebuffer Pause/Exit overlay (renders directly inside
        // the game's swapchain so it is always visible in SteamOS Gaming Mode).
        const bool has_in_game_overlay = is_aliens || (request.game.id == "Contra");
        cmd.environment.emplace_back("TEKNUX_HOST_EXIT_DIALOG", has_in_game_overlay ? "0" : "1");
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

        const bool is_dead_heat =
            request.game.id == "DeadHeat" ||
            request.game.id == "DeadHeatRiders" ||
            request.game.display_name.find("Dead Heat") != std::string::npos;

        cmd.working_directory = game_dir.string();

        if (is_dead_heat) {
            install_bundled_shim_if_available("deadheat", game_dir, "libdeadheat_hook.so", false);
            install_bundled_shim_if_available("deadheat", game_dir, "bezel.bmp", false);

            // Disable arcade camera in data/csv/config.csv on Steam Deck (no /dev/video0).
            const auto cfg_path = game_dir / "data" / "csv" / "config.csv";
            std::error_code cfg_ec;
            if (std::filesystem::is_regular_file(cfg_path, cfg_ec)) {
                std::ifstream in(cfg_path);
                if (in.is_open()) {
                    std::ostringstream ss;
                    ss << in.rdbuf();
                    std::string content = ss.str();
                    in.close();
                    const std::string needle = "USE_CAMERA_DEVICE,TRUE";
                    const size_t pos = content.find(needle);
                    if (pos != std::string::npos) {
                        content.replace(pos, needle.size(), "USE_CAMERA_DEVICE,FALSE");
                        std::ofstream out(cfg_path, std::ios::trunc);
                        if (out.is_open()) {
                            out << content;
                        }
                    }
                }
            }

            const std::string lib32 = build_lindbergh_lib32_path(game_dir);
            cmd.runner_name = "Teknux Namco ES1 (Native 32-bit)";
            cmd.program = "env";

            disable_gamescope_wsi_layer(cmd);
            cmd.arguments.push_back("ENABLE_GAMESCOPE_WSI=0");
            cmd.arguments.push_back("DISABLE_GAMESCOPE_WSI=1");
            cmd.arguments.push_back("DH_SOUND_FIX=1");
            cmd.arguments.push_back("DH_CAMERAFIX=1");
            cmd.arguments.push_back("LIBGL_DRIVERS_PATH=/usr/lib32/dri");
            cmd.arguments.push_back("LD_LIBRARY_PATH=" + lib32);
            cmd.arguments.push_back("LD_PRELOAD=libdeadheat_hook.so");
            cmd.arguments.push_back("TEKNUX_FREEPLAY=" + std::string(request.free_play ? "1" : "0"));
            cmd.arguments.push_back("TEKNUX_HOST_EXIT_DIALOG=0");
            cmd.arguments.push_back(request.game.detected_executable_path);
            if (request.test_menu && !request.game.test_menu_parameter.empty()) {
                cmd.arguments.push_back(request.game.test_menu_parameter);
            }
            return cmd;
        }

        if (is_lindbergh_abc) {
            // Ensure our clean-room 32-bit Lindbergh libraries & 4:3 arcade bezel exist in the game folder.
            install_bundled_shim_if_available("lindbergh", game_dir, "libsegaapi.so", false);
            install_bundled_shim_if_available("lindbergh", game_dir, "liblindbergh_hook.so", false);
            install_bundled_shim_if_available("lindbergh", game_dir, "bezel.bmp", false);

            const std::string lib32 = build_lindbergh_lib32_path(game_dir);
            cmd.runner_name = "Teknux Lindbergh (Native 32-bit)";

            // Pass 32-bit LD_LIBRARY_PATH / LD_PRELOAD strictly to the child `abc`
            // process via `env` so `gamescope` itself never inherits 32-bit libraries.
            // Never nest gamescope when already inside SteamOS Gaming Mode.
            const bool should_wrap_gamescope =
                request.use_gamescope && !steamos::XdgPaths::is_inside_gamescope();
            if (should_wrap_gamescope) {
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

            disable_gamescope_wsi_layer(cmd);
            cmd.arguments.push_back("ENABLE_GAMESCOPE_WSI=0");
            cmd.arguments.push_back("DISABLE_GAMESCOPE_WSI=1");
            cmd.arguments.push_back("LIBGL_DRIVERS_PATH=/usr/lib32/dri");
            cmd.arguments.push_back("LD_LIBRARY_PATH=" + lib32);
            // Bare filename avoids ld.so splitting on spaces inside game folder names.
            cmd.arguments.push_back("LD_PRELOAD=liblindbergh_hook.so");
            cmd.arguments.push_back("TEKNUX_FREEPLAY=1");
            // After Burner Climax renders its Pause/Exit overlay directly in OpenGL
            // so it always appears on top inside SteamOS Gaming Mode (Gamescope).
            cmd.arguments.push_back("TEKNUX_HOST_EXIT_DIALOG=0");
            cmd.arguments.push_back(request.game.detected_executable_path);
            cmd.arguments.push_back("-freeplay");
            if (request.test_menu && !request.game.test_menu_parameter.empty()) {
                cmd.arguments.push_back(request.game.test_menu_parameter);
            }
            return cmd;
        }

        disable_gamescope_wsi_layer(cmd);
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
