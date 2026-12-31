#include "core/library_cache.hpp"

#include <fstream>
#include <sstream>
#include <unordered_map>

namespace parrotlichii::core {

bool LibraryCache::save(
    const std::filesystem::path& cache_file,
    const std::vector<GameEntry>& games) {
    std::error_code ec;
    if (cache_file.has_parent_path()) {
        std::filesystem::create_directories(cache_file.parent_path(), ec);
    }

    const auto tmp_file = cache_file.string() + ".tmp";
    std::ofstream out(tmp_file, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    // Header version tag ensures stale v1 caches (which could contain false-positive
    // generic executable matches) are cleanly re-scanned on upgrade.
    out << "#teknux-cache-v2\n";

    // Format: id \t detected_executable_path \t detected_root_dir \n
    for (const auto& game : games) {
        if (!game.is_installed || game.detected_executable_path.empty()) {
            continue;
        }
        out << game.id << '\t'
            << game.detected_executable_path << '\t'
            << game.detected_root_dir << '\n';
    }
    out.close();

    if (!out) {
        return false;
    }

    std::filesystem::rename(tmp_file, cache_file, ec);
    if (ec) {
        std::filesystem::remove(tmp_file, ec);
        return false;
    }
    return true;
}

size_t LibraryCache::load(
    const std::filesystem::path& cache_file,
    std::vector<GameEntry>& games) {
    std::ifstream in(cache_file);
    if (!in.is_open()) {
        return 0;
    }

    std::string header;
    if (!std::getline(in, header) || header != "#teknux-cache-v2") {
        // Legacy cache format without v2 header: ignore so a clean rescan runs.
        return 0;
    }

    std::unordered_map<std::string, size_t> index_by_id;
    index_by_id.reserve(games.size());
    for (size_t i = 0; i < games.size(); ++i) {
        index_by_id.emplace(games[i].id, i);
    }

    size_t restored = 0;
    std::string line;
    std::error_code ec;
    while (std::getline(in, line)) {
        if (line.empty()) {
            continue;
        }
        std::istringstream iss(line);
        std::string id;
        std::string exe_path;
        std::string root_dir;
        if (!std::getline(iss, id, '\t') ||
            !std::getline(iss, exe_path, '\t')) {
            continue;
        }
        std::getline(iss, root_dir);

        const auto it = index_by_id.find(id);
        if (it == index_by_id.end()) {
            continue;
        }

        if (!std::filesystem::exists(exe_path, ec)) {
            continue;
        }

        auto& game = games[it->second];
        game.is_installed = true;
        game.detected_executable_path = exe_path;
        game.detected_root_dir = root_dir.empty()
            ? std::filesystem::path(exe_path).parent_path().string()
            : root_dir;
        ++restored;
    }

    return restored;
}

} // namespace parrotlichii::core
