#pragma once

#include "core/game_entry.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <vector>

namespace parrotlichii::core {

/// Progress notification emitted by LibraryScanner during Lichii-style
/// asynchronous background indexing.
struct ScanProgress {
    size_t processed = 0;
    size_t total = 0;
    std::string current_item;
};

using ScanProgressCallback = std::function<void(const ScanProgress&)>;

/// Loads compatible TeknoParrot profiles, enriches them with Metadata & Catalog
/// discovery rules, and scans user directories without blocking the UI thread.
class LibraryScanner {
public:
    /// Constructs a scanner pointing at a TeknoParrotUi installation folder
    /// (containing GameProfiles/, Metadata/, and GameDiscovery/catalog.json).
    explicit LibraryScanner(std::filesystem::path teknoparrot_root);

    /// Loads all compatible profiles (TeknoParrot, ElfLdr2, Lindbergh, SegaTools),
    /// sorted alphabetically by display_name.
    [[nodiscard]] std::vector<GameEntry> load_compatible_games(
        const ScanProgressCallback& on_progress = nullptr,
        const std::atomic<bool>* cancel_flag = nullptr) const;

    /// Matches folders inside `search_roots` against catalog.json directoryHints,
    /// executable paths, and requiredFiles to mark installed games automatically.
    size_t scan_game_directories(
        std::vector<GameEntry>& games,
        const std::vector<std::filesystem::path>& search_roots,
        const ScanProgressCallback& on_progress = nullptr,
        const std::atomic<bool>* cancel_flag = nullptr) const;

    /// Matches a single user-selected game executable (.exe / .elf) directly
    /// against catalog variants and XML ExecutableName entries (case-insensitive
    /// filename matching for Linux compatibility). Returns the index in `games`.
    [[nodiscard]] std::optional<size_t> match_executable_file(
        std::vector<GameEntry>& games,
        const std::filesystem::path& executable_path) const;

    /// Matches a game folder or .zip archive against catalog hints, required
    /// executables, and XML ExecutableName entries. Reads only the .zip central
    /// directory (zero extraction needed) for instant matching.
    [[nodiscard]] std::optional<size_t> match_game_source(
        std::vector<GameEntry>& games,
        const std::filesystem::path& source_path) const;

private:
    std::filesystem::path root_;
};

} // namespace parrotlichii::core
