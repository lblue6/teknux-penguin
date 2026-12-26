#pragma once

#include "backend/i_backend_runner.hpp"

#include <memory>
#include <string>

namespace parrotlichii::backend {

/// Selects the right backend runner adapter for a given GameEntry::emulator_type.
class RunnerFactory {
public:
    [[nodiscard]] static std::unique_ptr<IBackendRunner> create_for_emulator(
        const std::string& emulator_type);
};

} // namespace parrotlichii::backend
