#pragma once

#include "core/game_entry.hpp"

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace parrotlichii::core {

/// Parsed subset of GameDiscovery/catalog.json for a single game ID.
struct CatalogEntry {
    std::string game_id;
    std::string display_name;
    std::string source;
    std::vector<CatalogVariant> variants;
};

/// Dependency-free JSON parser for TeknoParrot Metadata/*.json and
/// GameDiscovery/catalog.json files.
class JsonMetadataParser {
public:
    /// Enriches an existing GameEntry with Metadata/<id>.json if available.
    static bool apply_metadata_file(
        const std::filesystem::path& file_path,
        GameEntry& entry);

    /// Parses GameDiscovery/catalog.json into a map keyed by gameId.
    /// When pc_only is true, filters strictly to source == "PC".
    [[nodiscard]] static std::unordered_map<std::string, CatalogEntry> parse_catalog_file(
        const std::filesystem::path& file_path,
        bool pc_only = true);
};

} // namespace parrotlichii::core
