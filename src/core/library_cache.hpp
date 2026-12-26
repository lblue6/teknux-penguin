#pragma once

#include "core/game_entry.hpp"

#include <filesystem>
#include <vector>

namespace parrotlichii::core {

/// Persists matched game installation paths under XDG data/cache storage so
/// Teknux Penguin launches instantaneously without re-scanning every startup.
class LibraryCache {
public:
    /// Saves all installed GameEntry paths to a tab-separated cache file.
    static bool save(
        const std::filesystem::path& cache_file,
        const std::vector<GameEntry>& games);

    /// Restores installed game paths from cache onto matching GameEntry items.
    /// Entries whose executable no longer exists on disk are skipped.
    /// Returns the number of games restored.
    static size_t load(
        const std::filesystem::path& cache_file,
        std::vector<GameEntry>& games);
};

} // namespace parrotlichii::core
