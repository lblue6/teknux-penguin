#pragma once

#include "core/game_entry.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace parrotlichii::core {

/// Dependency-free parser for TeknoParrot GameProfiles/*.xml files.
class XmlProfileParser {
public:
    /// Parses a single GameProfile XML file into a GameEntry.
    /// Returns std::nullopt if the file cannot be read.
    [[nodiscard]] static std::optional<GameEntry> parse_file(
        const std::filesystem::path& file_path);

    /// Parses XML content from memory, attaching the given profile ID.
    [[nodiscard]] static GameEntry parse_string(
        const std::string& xml_content,
        const std::string& profile_id);
};

} // namespace parrotlichii::core
