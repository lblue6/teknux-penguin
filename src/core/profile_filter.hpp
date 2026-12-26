#pragma once

#include <string>

namespace parrotlichii::core {

/// Defines strict inclusion rules so the frontend exposes only native
/// TeknoParrot-ecosystem arcade titles (excluding MAME, CPS, NAOMI, MVS, etc.).
class ProfileFilter {
public:
    /// Returns true if the given XML EmulatorType belongs to the supported
    /// TeknoParrot ecosystem (TeknoParrot, ElfLdr2, Lindbergh, SegaTools).
    [[nodiscard]] static bool is_supported_emulator_type(const std::string& emulator_type);

    /// Returns true if the title runs natively on Linux without Wine/Proton.
    [[nodiscard]] static bool is_native_linux_backend(const std::string& emulator_type);
};

} // namespace parrotlichii::core
