#include "core/profile_filter.hpp"

#include <array>
#include <string_view>

namespace parrotlichii::core {

bool ProfileFilter::is_supported_emulator_type(const std::string& emulator_type) {
    // Strictly allow all TeknoParrot-native arcade PC/Linux runners plus
    // SEGA Chihiro (cxbxr, 15 AMD-OK titles) while keeping MAME/CPS/NAOMI/MVS out.
    constexpr std::array<std::string_view, 5> kSupportedTypes = {
        "TeknoParrot",
        "ElfLdr2",
        "Lindbergh",
        "SegaTools",
        "cxbxr"
    };

    for (const auto supported : kSupportedTypes) {
        if (emulator_type == supported) {
            return true;
        }
    }
    return false;
}

bool ProfileFilter::is_native_linux_backend(const std::string& emulator_type) {
    return emulator_type == "ElfLdr2" || emulator_type == "Lindbergh";
}

} // namespace parrotlichii::core
