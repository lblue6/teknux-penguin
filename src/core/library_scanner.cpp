#include "core/library_scanner.hpp"

#include "core/json_metadata_parser.hpp"
#include "core/profile_filter.hpp"
#include "core/xml_profile_parser.hpp"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace parrotlichii::core {

namespace {

std::string to_lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool variant_matches_directory(
    const std::filesystem::path& game_dir,
    const CatalogVariant& variant,
    std::filesystem::path& out_executable) {
    if (variant.executable.empty()) {
        return false;
    }

    const std::filesystem::path candidate = game_dir / variant.executable;
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec)) {
        return false;
    }

    for (const auto& req : variant.required_files) {
        if (!std::filesystem::exists(game_dir / req, ec)) {
            return false;
        }
    }

    out_executable = candidate;
    return true;
}

std::vector<std::string> split_semicolon(const std::string& input) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start < input.size()) {
        const size_t sep = input.find(';', start);
        const std::string token = (sep == std::string::npos)
            ? input.substr(start)
            : input.substr(start, sep - start);
        if (!token.empty()) {
            parts.push_back(token);
        }
        if (sep == std::string::npos) {
            break;
        }
        start = sep + 1;
    }
    return parts;
}

} // namespace

LibraryScanner::LibraryScanner(std::filesystem::path teknoparrot_root)
    : root_(std::move(teknoparrot_root)) {}

std::vector<GameEntry> LibraryScanner::load_compatible_games(
    const ScanProgressCallback& on_progress,
    const std::atomic<bool>* cancel_flag) const {
    const auto profiles_dir = root_ / "GameProfiles";
    const auto metadata_dir = root_ / "Metadata";
    const auto catalog_path = root_ / "GameDiscovery" / "catalog.json";

    std::error_code ec;
    if (!std::filesystem::exists(profiles_dir, ec)) {
        return {};
    }

    // Load PC-only discovery catalog once for O(1) lookup by gameId.
    const auto catalog_map = JsonMetadataParser::parse_catalog_file(catalog_path, true);

    std::vector<std::filesystem::path> xml_files;
    for (const auto& entry : std::filesystem::directory_iterator(profiles_dir, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".xml") {
            xml_files.push_back(entry.path());
        }
    }

    std::vector<GameEntry> games;
    games.reserve(512);

    size_t processed = 0;
    const size_t total = xml_files.size();

    for (const auto& xml_path : xml_files) {
        if (cancel_flag && cancel_flag->load()) {
            break;
        }

        ++processed;
        if (auto parsed = XmlProfileParser::parse_file(xml_path)) {
            if (ProfileFilter::is_supported_emulator_type(parsed->emulator_type)) {
                // Enrich from Metadata/<id>.json when available.
                const auto meta_path = metadata_dir / (parsed->id + ".json");
                JsonMetadataParser::apply_metadata_file(meta_path, *parsed);

                // Enrich with GameDiscovery/catalog.json variants & display name fallback.
                if (const auto it = catalog_map.find(parsed->id); it != catalog_map.end()) {
                    if (parsed->display_name == parsed->id && !it->second.display_name.empty()) {
                        parsed->display_name = it->second.display_name;
                    }
                    parsed->catalog_variants = it->second.variants;
                }

                games.push_back(std::move(*parsed));
            }
        }

        if (on_progress && (processed % 50 == 0 || processed == total)) {
            on_progress(ScanProgress{processed, total, xml_path.filename().string()});
        }
    }

    std::sort(games.begin(), games.end(), [](const GameEntry& a, const GameEntry& b) {
        return to_lower(a.display_name) < to_lower(b.display_name);
    });

    return games;
}

size_t LibraryScanner::scan_game_directories(
    std::vector<GameEntry>& games,
    const std::vector<std::filesystem::path>& search_roots,
    const ScanProgressCallback& on_progress,
    const std::atomic<bool>* cancel_flag) const {
    // Collect candidate game folders (one level deep inside each search root).
    std::vector<std::filesystem::path> candidate_dirs;
    std::error_code ec;
    for (const auto& root : search_roots) {
        if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
            continue;
        }
        candidate_dirs.push_back(root);
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (entry.is_directory(ec)) {
                candidate_dirs.push_back(entry.path());
            }
        }
    }

    size_t matched_count = 0;
    const size_t total = games.size();

    for (size_t i = 0; i < total; ++i) {
        if (cancel_flag && cancel_flag->load()) {
            break;
        }

        auto& game = games[i];
        game.is_installed = false;
        game.detected_executable_path.clear();
        game.detected_root_dir.clear();

        for (const auto& dir : candidate_dirs) {
            bool matched = false;
            std::filesystem::path exe_path;

            for (const auto& variant : game.catalog_variants) {
                if (variant_matches_directory(dir, variant, exe_path)) {
                    matched = true;
                    break;
                }
            }

            if (matched) {
                game.is_installed = true;
                game.detected_root_dir = dir.string();
                game.detected_executable_path = exe_path.string();
                ++matched_count;
                break;
            }
        }

        if (on_progress && ((i + 1) % 25 == 0 || i + 1 == total)) {
            on_progress(ScanProgress{i + 1, total, game.display_name});
        }
    }

    return matched_count;
}

std::optional<size_t> LibraryScanner::match_executable_file(
    std::vector<GameEntry>& games,
    const std::filesystem::path& executable_path) const {
    const std::string target_name = to_lower(executable_path.filename().string());
    if (target_name.empty()) {
        return std::nullopt;
    }

    // Pass 1: exact catalog filename match (higher confidence).
    for (size_t i = 0; i < games.size(); ++i) {
        auto& game = games[i];
        for (const auto& variant : game.catalog_variants) {
            const std::string var_name = to_lower(
                std::filesystem::path(variant.executable).filename().string());
            if (!var_name.empty() && var_name == target_name) {
                game.is_installed = true;
                game.detected_executable_path = executable_path.string();
                game.detected_root_dir = executable_path.parent_path().string();
                return i;
            }
        }
    }

    // Pass 2: fallback to XML <ExecutableName> (supports semicolon-separated names).
    for (size_t i = 0; i < games.size(); ++i) {
        auto& game = games[i];
        for (const auto& candidate : split_semicolon(game.executable_name)) {
            const std::string xml_name = to_lower(
                std::filesystem::path(candidate).filename().string());
            if (!xml_name.empty() && xml_name == target_name) {
                game.is_installed = true;
                game.detected_executable_path = executable_path.string();
                game.detected_root_dir = executable_path.parent_path().string();
                return i;
            }
        }
    }

    return std::nullopt;
}

} // namespace parrotlichii::core
