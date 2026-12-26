#pragma once

#include <string>

namespace parrotlichii::steamos {

/// Verifies whether TeknoParrot's rootless input udev rule is installed
/// so light-guns and raw input devices work cleanly on Linux / SteamOS.
class UdevChecker {
public:
    static constexpr const char* kRulePath = "/etc/udev/rules.d/70-teknoparrot-input.rules";

    [[nodiscard]] static bool is_input_rule_installed();
    [[nodiscard]] static std::string install_instructions();
};

} // namespace parrotlichii::steamos
