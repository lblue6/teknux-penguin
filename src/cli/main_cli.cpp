#include "backend/runner_factory.hpp"
#include "core/library_scanner.hpp"
#include "steamos/udev_checker.hpp"
#include "steamos/xdg_paths.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace {

void print_usage() {
    std::cout << "Teknux Penguin CLI — TeknoParrot Linux / SteamOS Launcher\n\n"
              << "Usage:\n"
              << "  parrotlichii-cli --tp-root <dir> --list\n"
              << "  parrotlichii-cli --tp-root <dir> --game <id> [--test] [--gamescope] [--mangohud]\n"
              << "  parrotlichii-cli --tp-root <dir> --scan <games_dir>\n"
              << "  parrotlichii-cli --tp-root <dir> --open-file <exe_or_elf>\n"
              << "  parrotlichii-cli --env-info\n";
}

} // namespace

int main(int argc, char* argv[]) {
    std::string tp_root;
    std::string game_id;
    std::string scan_dir;
    std::string open_file;
    bool list_mode = false;
    bool env_info = false;
    bool test_menu = false;
    bool use_gamescope = false;
    bool use_mangohud = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--tp-root" && i + 1 < argc) {
            tp_root = argv[++i];
        } else if (arg == "--game" && i + 1 < argc) {
            game_id = argv[++i];
        } else if (arg == "--scan" && i + 1 < argc) {
            scan_dir = argv[++i];
        } else if (arg == "--open-file" && i + 1 < argc) {
            open_file = argv[++i];
        } else if (arg == "--list") {
            list_mode = true;
        } else if (arg == "--env-info") {
            env_info = true;
        } else if (arg == "--test") {
            test_menu = true;
        } else if (arg == "--gamescope") {
            use_gamescope = true;
        } else if (arg == "--mangohud") {
            use_mangohud = true;
        } else if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
    }

    if (env_info) {
        std::cout << "SteamDeck Mode : "
                  << (parrotlichii::steamos::XdgPaths::is_steam_deck_mode() ? "YES" : "NO") << "\n"
                  << "Data Dir       : " << parrotlichii::steamos::XdgPaths::data_dir().string() << "\n"
                  << "Config Dir     : " << parrotlichii::steamos::XdgPaths::config_dir().string() << "\n"
                  << "Cache Dir      : " << parrotlichii::steamos::XdgPaths::cache_dir().string() << "\n"
                  << "udev Input Rule: "
                  << (parrotlichii::steamos::UdevChecker::is_input_rule_installed() ? "INSTALLED" : "MISSING")
                  << "\n";
        return 0;
    }

    if (tp_root.empty()) {
        print_usage();
        return 1;
    }

    parrotlichii::core::LibraryScanner scanner(tp_root);
    auto games = scanner.load_compatible_games();

    if (list_mode) {
        std::cout << "Loaded " << games.size() << " TeknoParrot-compatible games:\n";
        for (const auto& g : games) {
            std::cout << "  [" << g.emulator_type << "] " << g.id << " — " << g.display_name
                      << " (AMD: " << parrotlichii::core::gpu_compat_to_string(g.amd) << ")\n";
        }
        return 0;
    }

    if (!scan_dir.empty()) {
        const size_t found = scanner.scan_game_directories(games, {scan_dir});
        std::cout << "Matched " << found << " installed game(s) inside " << scan_dir << "\n";
        for (const auto& g : games) {
            if (g.is_installed) {
                std::cout << "  FOUND: " << g.display_name << " -> " << g.detected_executable_path << "\n";
            }
        }
        return 0;
    }

    if (!open_file.empty()) {
        const auto match = scanner.match_executable_file(games, open_file);
        if (!match.has_value()) {
            std::cerr << "No matching TeknoParrot profile found for: " << open_file << "\n";
            return 3;
        }
        const auto& g = games[*match];
        std::cout << "AUTO-MATCHED: " << g.display_name
                  << " (id=" << g.id << ", runner=" << g.emulator_type
                  << ", AMD=" << parrotlichii::core::gpu_compat_to_string(g.amd) << ")\n";
        return 0;
    }

    if (!game_id.empty()) {
        for (const auto& g : games) {
            if (g.id == game_id) {
                auto runner = parrotlichii::backend::RunnerFactory::create_for_emulator(g.emulator_type);
                parrotlichii::backend::LaunchRequest req;
                req.game = g;
                req.teknoparrot_root = tp_root;
                req.test_menu = test_menu;
                req.use_gamescope = use_gamescope;
                req.use_mangohud = use_mangohud;

                const auto cmd = runner->build_command(req);
                std::cout << "Runner : " << cmd.runner_name << "\n"
                          << "WorkDir: " << cmd.working_directory << "\n"
                          << "Command: " << cmd.program;
                for (const auto& a : cmd.arguments) {
                    std::cout << " " << a;
                }
                std::cout << "\n";
                return 0;
            }
        }
        std::cerr << "Error: game ID '" << game_id << "' not found in compatible profiles.\n";
        return 2;
    }

    print_usage();
    return 1;
}
