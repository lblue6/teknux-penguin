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

            // Build an isolated 32-bit compatibility runtime folder for Dead Heat:
            // - Uses SteamLinuxRuntime's 4-byte-stack-safe libstdc++.so.6, libasound.so.2,
            //   libSDL-1.2.so.0, and PulseAudio plugins (preventing SIGSEGV on `movaps`
            //   inside modern Arch /usr/lib32/libstdc++.so.6 and libasound.so.2),
            // - While keeping /usr/lib32 BEFORE full SteamLinuxRuntime so modern Mesa RADV
            //   libGL.so.1 / libGLX.so.0 creates hardware GLX visuals cleanly.
            // Normalize Namco ES1 NVIDIA GLSL shaders for strict Mesa RADV compatibility:
            // add GL_ARB_shader_texture_lod for fragment texture2DLod() and explicit
            // gl_TexCoord[8] array bounds when indexed by loop variables.
            for (const char* shader_sub : {"data/shader/resource", "data/draw"}) {
                const auto shader_dir = game_dir / shader_sub;
                if (!std::filesystem::is_directory(shader_dir, cfg_ec)) {
                    continue;
                }
                for (const auto& entry : std::filesystem::directory_iterator(shader_dir, cfg_ec)) {
                    if (!entry.is_regular_file(cfg_ec)) {
                        continue;
                    }
                    const auto ext_s = entry.path().extension().string();
                    if (ext_s != ".frag" && ext_s != ".vert") {
                        continue;
                    }
                    std::ifstream sin(entry.path());
                    if (!sin.is_open()) {
                        continue;
                    }
                    std::ostringstream sbuf;
                    sbuf << sin.rdbuf();
                    std::string stxt = sbuf.str();
                    sin.close();

                    std::string prefix;
                    if (stxt.find("texture2DLod") != std::string::npos &&
                        stxt.find("GL_ARB_shader_texture_lod") == std::string::npos) {
                        prefix += "#extension GL_ARB_shader_texture_lod : enable\n";
                    }
                    if ((stxt.find("gl_TexCoord[i") != std::string::npos ||
                         stxt.find("gl_TexCoord[loop") != std::string::npos) &&
                        stxt.find("varying vec4 gl_TexCoord[8];") == std::string::npos) {
                        prefix += "varying vec4 gl_TexCoord[8];\n";
                    }
                    // Strip trailing 'f' on float literals (e.g. 0.0f -> 0.0) for strict GLSL 1.10/1.20.
                    bool stripped_f = false;
                    for (size_t k = 2; k < stxt.size(); ++k) {
                        if (stxt[k] == 'f' &&
                            (stxt[k - 1] >= '0' && stxt[k - 1] <= '9') &&
                            (stxt[k - 2] == '.' || (stxt[k - 2] >= '0' && stxt[k - 2] <= '9')) &&
                            (k + 1 == stxt.size() ||
                             !(std::isalnum(static_cast<unsigned char>(stxt[k + 1])) || stxt[k + 1] == '_'))) {
                            // Verify a decimal point precedes this digit run.
                            size_t d = k - 1;
                            while (d > 0 && stxt[d] >= '0' && stxt[d] <= '9') --d;
                            if (stxt[d] == '.') {
                                stxt.erase(k, 1);
                                stripped_f = true;
                            }
                        }
                    }
                    if (!prefix.empty() || stripped_f) {
                        std::ofstream sout(entry.path(), std::ios::trunc);
                        if (sout.is_open()) {
                            sout << prefix << stxt;
                        }
                    }
                }
            }

            const auto rt32_dir = steamos::XdgPaths::data_dir() / "runtime32" / "deadheat";
            const auto rt32_bin_dir = rt32_dir / "bin";
            std::filesystem::create_directories(rt32_bin_dir, cfg_ec);
            std::filesystem::create_directories(game_dir / "save0" / "tmp", cfg_ec);
            std::filesystem::create_directories(game_dir / "save1" / "tmp", cfg_ec);

            // Provide non-blocking no-op su/sudo shims in rt32_dir/bin so Namco ES1's
            // arcade cabinet network probe (`su -c 'sh ./data/arping.sh ...'`) never
            // hangs waiting for a root password prompt on Steam Deck.
            for (const char* priv_cmd : {"su", "sudo"}) {
                const auto wrapper_path = rt32_bin_dir / priv_cmd;
                std::ofstream wout(wrapper_path, std::ios::trunc);
                if (wout.is_open()) {
                    wout << "#!/bin/sh\nexit 0\n";
                    wout.close();
                    std::filesystem::permissions(
                        wrapper_path,
                        std::filesystem::perms::owner_read |
                            std::filesystem::perms::owner_write |
                            std::filesystem::perms::owner_exec |
                            std::filesystem::perms::group_read |
                            std::filesystem::perms::group_exec |
                            std::filesystem::perms::others_read |
                            std::filesystem::perms::others_exec,
                        cfg_ec);
                }
            }

            std::string alsa_cfg_file;
            std::string alsa_plugin_dir;
            std::string pulse_fallback_dirs;

            if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
                const std::filesystem::path home_dir(home);
                const std::filesystem::path slr_i386 =
                    home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime/steam-runtime/usr/lib/i386-linux-gnu";
                const std::filesystem::path srt4_root =
                    home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime_4";
                const std::filesystem::path soldier_var =
                    home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime_soldier/var";

                auto link_if_exists = [&](const std::filesystem::path& src, const std::string& dst_name) {
                    std::error_code lec;
                    if (std::filesystem::exists(src, lec)) {
                        const auto dst = rt32_dir / dst_name;
                        std::filesystem::remove(dst, lec);
                        std::filesystem::create_symlink(src, dst, lec);
                        return true;
                    }
                    return false;
                };

                // Prefer Valve's SteamLinuxRuntime_4 32-bit libstdc++.so.6.0.33+ and libgcc_s.so.1:
                // they satisfy Mesa 26+'s GLIBCXX_3.4.29 requirement while remaining 4-byte-stack-safe
                // for 2010 Namco ES1 binaries (preventing SIGSEGV on `movaps` in /usr/lib32/libstdc++
                // and inside `_Unwind_ForcedUnwind` during `clFiber::Yield` -> `pthread_exit`).
                bool linked_stdc = false;
                bool linked_gcc_s = false;
                if (std::filesystem::is_directory(srt4_root, cfg_ec)) {
                    for (const auto& entry : std::filesystem::recursive_directory_iterator(
                             srt4_root, std::filesystem::directory_options::skip_permission_denied, cfg_ec)) {
                        const auto fname = entry.path().filename().string();
                        const auto fpath = entry.path().string();
                        if (fpath.find("i386-linux-gnu") == std::string::npos) {
                            continue;
                        }
                        if (!linked_stdc && fname.rfind("libstdc++.so.6.0.", 0) == 0) {
                            linked_stdc = link_if_exists(entry.path(), "libstdc++.so.6");
                        }
                        if (!linked_gcc_s && fname == "libgcc_s.so.1") {
                            linked_gcc_s = link_if_exists(entry.path(), "libgcc_s.so.1");
                        }
                        if (linked_stdc && linked_gcc_s) {
                            break;
                        }
                    }
                }
                if (!linked_stdc) {
                    link_if_exists(slr_i386 / "libstdc++.so.6", "libstdc++.so.6");
                }
                if (!linked_gcc_s) {
                    const std::filesystem::path slr_root_i386 =
                        home_dir / ".local/share/Steam/steamapps/common/SteamLinuxRuntime/steam-runtime/lib/i386-linux-gnu";
                    if (!link_if_exists(slr_root_i386 / "libgcc_s.so.1", "libgcc_s.so.1")) {
                        link_if_exists(slr_i386 / "libgcc_s.so.1", "libgcc_s.so.1");
                    }
                }

                link_if_exists(slr_i386 / "libasound.so.2", "libasound.so.2");
                link_if_exists(slr_i386 / "libSDL-1.2.so.0", "libSDL-1.2.so.0");
                link_if_exists(slr_i386 / "libSDL2-2.0.so.0", "libSDL2-2.0.so.0");
                link_if_exists(slr_i386 / "libpulse.so.0", "libpulse.so.0");
                link_if_exists(slr_i386 / "libpulse-simple.so.0", "libpulse-simple.so.0");
                link_if_exists(slr_i386 / "pulseaudio/libpulsecommon-1.1.so", "libpulsecommon-1.1.so");
                link_if_exists(slr_i386 / "libjson.so.0", "libjson.so.0");
                link_if_exists(slr_i386 / "libwrap.so.0", "libwrap.so.0");
                link_if_exists(slr_i386 / "libsndfile.so.1", "libsndfile.so.1");
                link_if_exists(slr_i386 / "libasyncns.so.0", "libasyncns.so.0");
                link_if_exists(slr_i386 / "libFLAC.so.8", "libFLAC.so.8");
                link_if_exists(slr_i386 / "libvorbisenc.so.2", "libvorbisenc.so.2");
                link_if_exists(slr_i386 / "libvorbis.so.0", "libvorbis.so.0");
                link_if_exists(slr_i386 / "libogg.so.0", "libogg.so.0");
                link_if_exists(slr_i386 / "libdbus-1.so.3", "libdbus-1.so.3");

                // Pin modern SteamOS /usr/lib32 Mesa GLX/EGL/X11 libraries inside rt32_dir so
                // sdl12-compat -> SDL2 dlopen("libGL.so.1") never picks SteamLinuxRuntime's 2012 GL.
                for (const char* gl_lib : {
                         "libGL.so.1", "libGLX.so.0", "libGLX_mesa.so.0", "libGLdispatch.so.0",
                         "libEGL.so.1", "libEGL_mesa.so.0", "libgbm.so.1", "libdrm.so.2",
                         "libX11.so.6", "libXext.so.6", "libxcb.so.1"}) {
                    link_if_exists(std::filesystem::path("/usr/lib32") / gl_lib, gl_lib);
                }

                if (std::filesystem::is_directory(soldier_var, cfg_ec)) {
                    for (const auto& entry : std::filesystem::directory_iterator(soldier_var, cfg_ec)) {
                        const auto glu = entry.path() / "usr/lib/i386-linux-gnu/libGLU.so.1";
                        if (std::filesystem::exists(glu, cfg_ec)) {
                            link_if_exists(glu, "libGLU.so.1");
                            break;
                        }
                    }
                }

                if (std::filesystem::is_directory(slr_i386, cfg_ec)) {
                    pulse_fallback_dirs = ":" + slr_i386.string() + ":" + (slr_i386 / "pulseaudio").string();
                }

                const auto pulse_pcm_mod = slr_i386 / "alsa-lib/libasound_module_pcm_pulse.so";
                const auto pulse_ctl_mod = slr_i386 / "alsa-lib/libasound_module_ctl_pulse.so";
                if (std::filesystem::is_regular_file(pulse_pcm_mod, cfg_ec) &&
                    std::filesystem::is_regular_file(pulse_ctl_mod, cfg_ec)) {
                    alsa_plugin_dir = (slr_i386 / "alsa-lib").string();
                    const auto conf_path = rt32_dir / "alsa_deadheat.conf";
                    std::ofstream aout(conf_path, std::ios::trunc);
                    if (aout.is_open()) {
                        aout << "pcm_type.pulse { lib \"" << pulse_pcm_mod.string() << "\" }\n"
                             << "ctl_type.pulse { lib \"" << pulse_ctl_mod.string() << "\" }\n"
                             << "pcm.pulse_out { type pulse }\n"
                             << "ctl.!default { type pulse }\n"
                             << "ctl.sysdefault { type pulse }\n"
                             << "pcm.stereo_plug { type plug slave.pcm \"pulse_out\" }\n"
                             << "pcm.downmix51 {\n"
                             << "    type route\n"
                             << "    slave.pcm \"stereo_plug\"\n"
                             << "    slave.channels 2\n"
                             << "    ttable.0.0 1\n"
                             << "    ttable.1.1 1\n"
                             << "    ttable.2.0 1\n"
                             << "    ttable.3.1 1\n"
                             << "    ttable.4.0 0.5\n"
                             << "    ttable.4.1 0.5\n"
                             << "    ttable.5.0 0.5\n"
                             << "    ttable.5.1 0.5\n"
                             << "}\n"
                             << "pcm.!default \"downmix51\"\n"
                             << "pcm.surround51 \"downmix51\"\n"
                             << "pcm.sysdefault \"downmix51\"\n";
                        alsa_cfg_file = conf_path.string();
                    }
                }
            }

            const std::string lib32 =
                rt32_dir.string() + ":" + build_lindbergh_lib32_path(game_dir) + pulse_fallback_dirs;
            cmd.runner_name = "Teknux Namco ES1 (Native 32-bit)";
            cmd.program = "env";

            disable_gamescope_wsi_layer(cmd);
            if (const char* cur_path = std::getenv("PATH"); cur_path && cur_path[0] != '\0') {
                cmd.arguments.push_back("PATH=" + rt32_bin_dir.string() + ":" + std::string(cur_path));
            } else {
                cmd.arguments.push_back("PATH=" + rt32_bin_dir.string() + ":/usr/bin:/bin");
            }
            cmd.arguments.push_back("ENABLE_GAMESCOPE_WSI=0");
            cmd.arguments.push_back("DISABLE_GAMESCOPE_WSI=1");
            cmd.arguments.push_back("SDL12COMPAT_OPENGL_SCALING=0");
            // Namco ES1 GLSL shaders use `0.0f` float suffixes without `#version 120`.
            cmd.arguments.push_back("force_glsl_version=120");
            cmd.arguments.push_back("allow_glsl_extension_directive_midshader=true");
            cmd.arguments.push_back("allow_glsl_builtin_variable_redeclaration=true");
            cmd.arguments.push_back("DH_SOUND_FIX=1");
            cmd.arguments.push_back("DH_CAMERAFIX=1");
            if (!alsa_cfg_file.empty()) {
                cmd.arguments.push_back("ALSA_CONFIG_PATH=" + alsa_cfg_file);
            }
            if (!alsa_plugin_dir.empty()) {
                cmd.arguments.push_back("ALSA_PLUGIN_DIR=" + alsa_plugin_dir);
            }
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
            cmd.arguments.push_back("SDL12COMPAT_OPENGL_SCALING=0");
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
