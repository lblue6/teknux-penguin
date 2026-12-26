#include "steamos/udev_checker.hpp"

#include <filesystem>

namespace parrotlichii::steamos {

bool UdevChecker::is_input_rule_installed() {
    std::error_code ec;
    return std::filesystem::exists(kRulePath, ec);
}

std::string UdevChecker::install_instructions() {
    return "sudo install -m 0644 packaging/70-teknoparrot-input.rules "
           "/etc/udev/rules.d/ && sudo udevadm control --reload && "
           "sudo udevadm trigger --subsystem-match=input";
}

} // namespace parrotlichii::steamos
