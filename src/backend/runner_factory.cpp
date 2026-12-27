#include "backend/runner_factory.hpp"

#include "core/profile_filter.hpp"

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

class HeadlessTeknoParrotRunner final : public IBackendRunner {
public:
    explicit HeadlessTeknoParrotRunner(std::string label) : label_(std::move(label)) {}

    [[nodiscard]] std::string name() const override {
        return label_;
    }

    [[nodiscard]] LaunchCommand build_command(const LaunchRequest& request) const override {
        LaunchCommand cmd;
        cmd.runner_name = label_;

        if (request.teknoparrot_root.empty()) {
            cmd.error_message = "Click 'Set BIOS / Profiles...' and select your TeknoParrotUi folder first.";
            return cmd;
        }

        const std::filesystem::path root(request.teknoparrot_root);
        const std::filesystem::path exe = root / "TeknoParrotUi";
        std::error_code ec;
        if (!std::filesystem::exists(exe, ec)) {
            cmd.error_message = "TeknoParrotUi binary not found in: " + root.string();
            return cmd;
        }

        cmd.program = exe.string();
        cmd.working_directory = root.string();
        cmd.arguments.push_back("--profile=" + request.game.id + ".xml");
        if (request.test_menu) {
            cmd.arguments.push_back("--test");
        }
        // Start minimized so the user stays inside Teknux Penguin instead of
        // seeing TeknoParrotUi's configuration menus.
        cmd.arguments.push_back("--startMinimized");

        return wrap_with_gamescope(std::move(cmd), request);
    }

private:
    std::string label_;
};

} // namespace

std::unique_ptr<IBackendRunner> RunnerFactory::create_for_emulator(
    const std::string& emulator_type) {
    if (core::ProfileFilter::is_native_linux_backend(emulator_type)) {
        return std::make_unique<HeadlessTeknoParrotRunner>("Teknux (ElfLoader2 Headless)");
    }
    return std::make_unique<HeadlessTeknoParrotRunner>("Teknux (TeknoParrot Headless)");
}

} // namespace parrotlichii::backend
