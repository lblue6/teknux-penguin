#pragma once

#include <string>
#include <vector>

namespace parrotlichii::core {

/// GPU compatibility rating parsed from TeknoParrot Metadata/*.json files.
enum class GpuCompat {
    Unknown,
    Ok,
    HasIssues,
    No
};

/// Dynamic per-game configuration option defined inside GameProfiles/*.xml.
struct ConfigField {
    std::string category;
    std::string name;
    std::string value;
    std::string type;
    std::vector<std::string> options;
};

/// Game discovery rule parsed from GameDiscovery/catalog.json.
struct CatalogVariant {
    std::string executable;
    std::string test_executable;
    std::vector<std::string> directory_hints;
    std::vector<std::string> required_files;
};

/// Unified domain model combining XML Profile, JSON Metadata, Catalog discovery,
/// and the user's detected installation state on disk.
struct GameEntry {
    std::string id;                   ///< Profile stem (e.g. "2SpicyElf2", "InitialD8")
    std::string display_name;         ///< Human-readable title from Metadata or Catalog
    std::string genre;
    std::string platform;
    std::string release_year;
    std::string icon_name;

    std::string emulator_type;        ///< Raw XML EmulatorType ("TeknoParrot", "ElfLdr2", etc.)
    std::string executable_name;      ///< Raw XML ExecutableName (may be semicolon-separated)
    std::string test_menu_parameter;
    bool test_menu_is_executable = false;
    bool has_separate_test_mode = false;
    bool gun_game = false;
    bool is_deprecated = false;

    GpuCompat nvidia = GpuCompat::Unknown;
    GpuCompat amd = GpuCompat::Unknown;
    GpuCompat intel = GpuCompat::Unknown;
    std::string nvidia_issues;
    std::string amd_issues;
    std::string intel_issues;
    std::string general_issues;

    std::vector<ConfigField> config_values;
    std::vector<CatalogVariant> catalog_variants;

    // Runtime discovery state (populated by LibraryScanner)
    bool is_installed = false;
    bool is_favorite = false;
    std::string detected_executable_path;
    std::string detected_root_dir;
};

/// Converts a GpuCompat enum value to a compact display string.
[[nodiscard]] inline std::string gpu_compat_to_string(GpuCompat compat) {
    switch (compat) {
        case GpuCompat::Ok:
            return "OK";
        case GpuCompat::HasIssues:
            return "HAS_ISSUES";
        case GpuCompat::No:
            return "NO";
        case GpuCompat::Unknown:
        default:
            return "UNKNOWN";
    }
}

/// Parses a Metadata/*.json compatibility token into GpuCompat.
[[nodiscard]] inline GpuCompat parse_gpu_compat(const std::string& token) {
    if (token == "OK") {
        return GpuCompat::Ok;
    }
    if (token == "HAS_ISSUES") {
        return GpuCompat::HasIssues;
    }
    if (token == "NO") {
        return GpuCompat::No;
    }
    return GpuCompat::Unknown;
}

} // namespace parrotlichii::core
