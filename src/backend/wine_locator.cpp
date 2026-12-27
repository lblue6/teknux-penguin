#include "backend/wine_locator.hpp"

#include "steamos/xdg_paths.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <vector>

namespace parrotlichii::backend {

namespace {

std::string find_in_path(const std::string& binary_name) {
    const char* path_env = std::getenv("PATH");
    if (path_env == nullptr) {
        return {};
    }

    const std::string path_str(path_env);
    size_t start = 0;
    std::error_code ec;
    while (start <= path_str.size()) {
        const size_t sep = path_str.find(':', start);
        const std::string dir = (sep == std::string::npos)
            ? path_str.substr(start)
            : path_str.substr(start, sep - start);
        if (!dir.empty()) {
            const std::filesystem::path candidate = std::filesystem::path(dir) / binary_name;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return candidate.string();
            }
        }
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    return {};
}

RuntimeInfo scan_proton_root(
    const std::filesystem::path& root,
    const std::string& preferred_name) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return {};
    }
    std::vector<std::filesystem::path> candidates;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (!entry.is_directory(ec)) {
            continue;
        }
        const auto proton_bin = entry.path() / "proton";
        if (std::filesystem::is_regular_file(proton_bin, ec)) {
            if (!preferred_name.empty() && entry.path().filename().string() == preferred_name) {
                RuntimeInfo info;
                info.found = true;
                info.is_proton = true;
                info.executable_path = proton_bin.string();
                info.display_name = preferred_name;
                return info;
            }
            candidates.push_back(entry.path());
        }
    }
    if (!preferred_name.empty() || candidates.empty()) {
        return {};
    }
    // Prefer "Proton-GE Latest" first, otherwise sort descending by name so newer
    // GE-Proton versions (e.g. GE-Proton11-5) win over older ones.
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        const std::string na = a.filename().string();
        const std::string nb = b.filename().string();
        if (na == "Proton-GE Latest") return true;
        if (nb == "Proton-GE Latest") return false;
        return na > nb;
    });

    RuntimeInfo info;
    info.found = true;
    info.is_proton = true;
    info.executable_path = (candidates.front() / "proton").string();
    info.display_name = candidates.front().filename().string();
    return info;
}

} // namespace

RuntimeInfo WineLocator::detect_best_runtime(const std::string& preferred_name) {
    const char* home = std::getenv("HOME");
    if (home != nullptr && home[0] != '\0') {
        const std::filesystem::path h(home);
        const std::vector<std::filesystem::path> proton_dirs = {
            h / ".local/share/Steam/compatibilitytools.d",
            h / ".steam/steam/compatibilitytools.d",
            h / ".local/share/Steam/steamapps/common",
            h / ".steam/steam/steamapps/common"
        };
        if (!preferred_name.empty()) {
            for (const auto& dir : proton_dirs) {
                if (auto found = scan_proton_root(dir, preferred_name); found.found) {
                    return found;
                }
            }
        }
        for (const auto& dir : proton_dirs) {
            if (auto found = scan_proton_root(dir, ""); found.found) {
                return found;
            }
        }
    }

    if (const auto wine = find_in_path("wine"); !wine.empty()) {
        RuntimeInfo info;
        info.found = true;
        info.is_proton = false;
        info.executable_path = wine;
        info.display_name = "wine";
        return info;
    }

    return {};
}

std::string WineLocator::prefix_for_game(const std::string& game_id) {
    const auto prefix = steamos::XdgPaths::data_dir() / "prefixes" / game_id;
    return prefix.string();
}

} // namespace parrotlichii::backend
