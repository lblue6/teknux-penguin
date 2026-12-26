#include "backend/runner_factory.hpp"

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
