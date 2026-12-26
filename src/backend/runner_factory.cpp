#include "backend/runner_factory.hpp"

#include "backend/wine_locator.hpp"
#include "core/profile_filter.hpp"

#include <filesystem>

namespace parrotlichii::backend {

namespace {

LaunchCommand wrap_with_gamescope(LaunchCommand inner, const LaunchRequest& req) {
    if (!req.use_gamescope) {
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

class TeknoParrotCliRunner final : public IBackendRunner {
public:
    [[nodiscard]] std::string name() const override {
        return "TeknoParrotUi Runner";
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        // When direct Wine/Proton mode is requested and an executable is known,
        // launch the arcade PC binary directly without opening TeknoParrotUi.
        if (request.prefer_direct_wine && !request.game.detected_executable_path.empty()) {
            const auto runtime = WineLocator::detect_best_runtime();
            if (runtime.found) {
                LaunchCommand cmd;
                cmd.program = runtime.executable_path;
                cmd.working_directory = request.game.detected_root_dir.empty()
                    ? std::filesystem::path(request.game.detected_executable_path).parent_path().string()
                    : request.game.detected_root_dir;
                cmd.runner_name = "Teknux Direct (" + runtime.display_name + ")";

                const std::string prefix = WineLocator::prefix_for_game(request.game.id);
                if (runtime.is_proton) {
                    cmd.environment.emplace_back("STEAM_COMPAT_DATA_PATH", prefix);
                    cmd.arguments.push_back("run");
                } else {
                    cmd.environment.emplace_back("WINEPREFIX", prefix);
                }
                cmd.arguments.push_back(request.game.detected_executable_path);
                return wrap_with_gamescope(std::move(cmd), request);
            }
        }

        LaunchCommand cmd;
        const std::filesystem::path root(request.teknoparrot_root);
        cmd.program = (root / "TeknoParrotUi").string();
        cmd.working_directory = root.string();
        cmd.runner_name = name();

        cmd.arguments.push_back("--profile=" + request.game.id + ".xml");
        if (request.test_menu) {
            cmd.arguments.push_back("--test");
        }
        if (request.fullscreen) {
            cmd.arguments.push_back("--startMinimized");
        }

        return wrap_with_gamescope(std::move(cmd), request);
    }
};

class ElfLoader2Runner final : public IBackendRunner {
public:
    [[nodiscard]] std::string name() const override {
        return "ElfLoader2 (Linux Native)";
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        // When direct Wine/Proton mode is requested and an executable is known,
        // launch the arcade PC binary directly without opening TeknoParrotUi.
        if (request.prefer_direct_wine && !request.game.detected_executable_path.empty()) {
            const auto runtime = WineLocator::detect_best_runtime();
            if (runtime.found) {
                LaunchCommand cmd;
                cmd.program = runtime.executable_path;
                cmd.working_directory = request.game.detected_root_dir.empty()
                    ? std::filesystem::path(request.game.detected_executable_path).parent_path().string()
                    : request.game.detected_root_dir;
                cmd.runner_name = "Teknux Direct (" + runtime.display_name + ")";

                const std::string prefix = WineLocator::prefix_for_game(request.game.id);
                if (runtime.is_proton) {
                    cmd.environment.emplace_back("STEAM_COMPAT_DATA_PATH", prefix);
                    cmd.arguments.push_back("run");
                } else {
                    cmd.environment.emplace_back("WINEPREFIX", prefix);
                }
                cmd.arguments.push_back(request.game.detected_executable_path);
                return wrap_with_gamescope(std::move(cmd), request);
            }
        }

        LaunchCommand cmd;
        const std::filesystem::path root(request.teknoparrot_root);
        cmd.program = (root / "TeknoParrotUi").string();
        cmd.working_directory = root.string();
        cmd.runner_name = name();

        cmd.arguments.push_back("--profile=" + request.game.id + ".xml");
        if (request.test_menu) {
            cmd.arguments.push_back("--test");
        }
        return wrap_with_gamescope(std::move(cmd), request);
    }
};

} // namespace

std::unique_ptr<IBackendRunner> RunnerFactory::create_for_emulator(
    const std::string& emulator_type) {
    if (core::ProfileFilter::is_native_linux_backend(emulator_type)) {
        return std::make_unique<ElfLoader2Runner>();
    }
    return std::make_unique<TeknoParrotCliRunner>();
}

} // namespace parrotlichii::backend
