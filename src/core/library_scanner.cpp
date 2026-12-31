#include "core/library_scanner.hpp"

#include "core/json_metadata_parser.hpp"
#include "core/profile_filter.hpp"
#include "core/xml_profile_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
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

/// Normalizes a title/folder/zip name by keeping only lowercase alphanumeric chars.
std::string normalize_key(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        if (std::isalnum(ch)) {
            out.push_back(static_cast<char>(std::tolower(ch)));
        }
    }
    return out;
}

/// Returns true if the given regular file begins with the 4-byte Linux ELF magic.
bool is_elf_binary(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    unsigned char magic[4] = {0, 0, 0, 0};
    if (!file.read(reinterpret_cast<char*>(magic), sizeof(magic))) {
        return false;
    }
    return magic[0] == 0x7F && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F';
}

/// Reads entry filenames from a .zip archive's central directory without
/// extracting any data (instant even for multi-GB arcade dumps).
std::vector<std::string> list_zip_entry_names(const std::filesystem::path& zip_path) {
    std::vector<std::string> names;
    std::ifstream file(zip_path, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return names;
    }

    const std::streamoff file_size = file.tellg();
    if (file_size < 22) {
        return names;
    }

    const std::streamoff search_len = std::min<std::streamoff>(file_size, 65557);
    std::vector<uint8_t> tail(static_cast<size_t>(search_len));
    file.seekg(file_size - search_len);
    file.read(reinterpret_cast<char*>(tail.data()), search_len);

    // Find End of Central Directory signature (0x06054b50)
    int64_t eocd_pos = -1;
    for (int64_t i = static_cast<int64_t>(tail.size()) - 22; i >= 0; --i) {
        if (tail[static_cast<size_t>(i)] == 0x50 &&
            tail[static_cast<size_t>(i + 1)] == 0x4b &&
            tail[static_cast<size_t>(i + 2)] == 0x05 &&
            tail[static_cast<size_t>(i + 3)] == 0x06) {
            eocd_pos = i;
            break;
        }
    }
    if (eocd_pos < 0) {
        return names;
    }

    auto read_u16 = [](const uint8_t* p) -> uint16_t {
        return static_cast<uint16_t>(p[0] | (p[1] << 8));
    };
    auto read_u32 = [](const uint8_t* p) -> uint32_t {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    };

    const uint8_t* eocd = tail.data() + eocd_pos;
    const uint16_t entry_count = read_u16(eocd + 10);
    const uint32_t cd_offset = read_u32(eocd + 16);
    if (static_cast<std::streamoff>(cd_offset) >= file_size) {
        return names;
    }

    file.seekg(static_cast<std::streamoff>(cd_offset));
    names.reserve(entry_count);
    for (uint16_t i = 0; i < entry_count; ++i) {
        uint8_t header[46];
        if (!file.read(reinterpret_cast<char*>(header), sizeof(header))) {
            break;
        }
        if (header[0] != 0x50 || header[1] != 0x4b ||
            header[2] != 0x01 || header[3] != 0x02) {
            break;
        }
        const uint16_t name_len = read_u16(header + 28);
        const uint16_t extra_len = read_u16(header + 30);
        const uint16_t comment_len = read_u16(header + 32);

        std::string entry_name(name_len, '\0');
        if (name_len > 0) {
            file.read(entry_name.data(), name_len);
            names.push_back(std::move(entry_name));
        }
        file.seekg(static_cast<std::streamoff>(extra_len + comment_len), std::ios::cur);
    }

    return names;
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

/// Returns true when a folder name belongs to tooling/assets rather than a game dump.
bool is_ignored_folder_name(const std::string& folder_name) {
    const std::string lower = to_lower(folder_name);
    if (lower.empty() || lower[0] == '.') {
        return true;
    }
    if (lower.rfind("teknoparrot", 0) == 0 ||
        lower == "emumediaboard" ||
        lower == "screenshot" ||
        lower == "screenshots" ||
        lower == "bios" ||
        lower == "saves" ||
        lower == "logs") {
        return true;
    }
    return false;
}

/// Returns true for ambiguous executable names shared by many unrelated arcade profiles.
bool is_generic_executable_name(const std::string& lower_filename) {
    static const char* const kGenericNames[] = {
        "game", "game.exe", "a.elf", "main", "main.exe", "start", "start.exe",
        "app", "app.exe", "client.exe", "loader.exe", "launcher.exe",
        "sdaemon", "run", "elf", "bin"
    };
    for (const char* name : kGenericNames) {
        if (lower_filename == name) {
            return true;
        }
    }
    return false;
}

/// Checks whether a candidate directory name matches a game's ID, title, or catalog hints.
bool directory_name_matches_game(const std::string& dir_key, const GameEntry& game) {
    if (dir_key.size() < 3) {
        return false;
    }
    const std::string id_key = normalize_key(game.id);
    if (id_key.size() >= 4 &&
        (dir_key.find(id_key) != std::string::npos || id_key.find(dir_key) != std::string::npos)) {
        return true;
    }
    // Strip parenthetical tags like "(Elfloader2)" from display name before matching.
    std::string clean_title = game.display_name;
    if (const size_t paren = clean_title.find('('); paren != std::string::npos) {
        clean_title = clean_title.substr(0, paren);
    }
    const std::string name_key = normalize_key(clean_title);
    if (name_key.size() >= 4 &&
        (dir_key.find(name_key) != std::string::npos || name_key.find(dir_key) != std::string::npos)) {
        return true;
    }
    for (const auto& variant : game.catalog_variants) {
        for (const auto& hint : variant.directory_hints) {
            const std::string hint_key = normalize_key(hint);
            if (hint_key.size() >= 4 && dir_key.find(hint_key) != std::string::npos) {
                return true;
            }
        }
    }
    return false;
}

/// Finds a matching executable inside `game_dir` or one subdirectory level below it
/// (e.g. `DATA/aliens dehasped.exe`). Case-insensitive filename comparison on Linux.
std::optional<std::filesystem::path> find_executable_in_dir(
    const std::filesystem::path& game_dir,
    const std::string& candidate_rel) {
    if (candidate_rel.empty()) {
        return std::nullopt;
    }
    std::error_code ec;
    const std::filesystem::path direct = game_dir / candidate_rel;
    if (std::filesystem::is_regular_file(direct, ec)) {
        return direct;
    }

    const std::string wanted = to_lower(std::filesystem::path(candidate_rel).filename().string());
    if (wanted.empty()) {
        return std::nullopt;
    }

    // Check files directly inside game_dir (case-insensitive) and one subdirectory deep.
    for (const auto& entry : std::filesystem::directory_iterator(game_dir, ec)) {
        if (entry.is_regular_file(ec)) {
            if (to_lower(entry.path().filename().string()) == wanted) {
                return entry.path();
            }
        } else if (entry.is_directory(ec)) {
            const std::string sub_name = entry.path().filename().string();
            if (!sub_name.empty() && sub_name[0] == '.') {
                continue;
            }
            std::error_code sub_ec;
            const std::filesystem::path sub_direct = entry.path() / candidate_rel;
            if (std::filesystem::is_regular_file(sub_direct, sub_ec)) {
                return sub_direct;
            }
            for (const auto& sub_entry : std::filesystem::directory_iterator(entry.path(), sub_ec)) {
                if (sub_entry.is_regular_file(sub_ec) &&
                    to_lower(sub_entry.path().filename().string()) == wanted) {
                    return sub_entry.path();
                }
            }
        }
    }
    return std::nullopt;
}

size_t LibraryScanner::scan_game_directories(
    std::vector<GameEntry>& games,
    const std::vector<std::filesystem::path>& search_roots,
    const ScanProgressCallback& on_progress,
    const std::atomic<bool>* cancel_flag) const {
    // Collect candidate game folders (one level deep inside each search root,
    // skipping TeknoParrot tooling / BIOS / screenshot directories).
    std::vector<std::filesystem::path> candidate_dirs;
    std::error_code ec;
    for (const auto& root : search_roots) {
        if (!std::filesystem::exists(root, ec) || !std::filesystem::is_directory(root, ec)) {
            continue;
        }
        bool has_child_game_dirs = false;
        for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
            if (entry.is_directory(ec) &&
                !is_ignored_folder_name(entry.path().filename().string())) {
                candidate_dirs.push_back(entry.path());
                has_child_game_dirs = true;
            }
        }
        // Only treat `root` itself as a single game folder when it does not act
        // as a multi-game library container.
        if (!has_child_game_dirs && !is_ignored_folder_name(root.filename().string())) {
            candidate_dirs.push_back(root);
        }
    }

    for (auto& game : games) {
        game.is_installed = false;
        game.detected_executable_path.clear();
        game.detected_root_dir.clear();
    }

    // Assign each candidate directory to at most ONE best-matching game profile.
    // This eliminates false positives where generic names like "game" or "a.elf"
    // would otherwise mark dozens of uninstalled ElfLdr2 titles as installed.
    size_t matched_count = 0;
    const size_t total_dirs = candidate_dirs.size();

    for (size_t d = 0; d < total_dirs; ++d) {
        if (cancel_flag && cancel_flag->load()) {
            break;
        }

        const auto& dir = candidate_dirs[d];
        const std::string dir_key = normalize_key(dir.filename().string());

        int best_score = 0;
        size_t best_game_idx = games.size();
        std::filesystem::path best_exe;

        for (size_t i = 0; i < games.size(); ++i) {
            const auto& game = games[i];
            if (game.is_installed) {
                continue;
            }

            const bool name_matches = directory_name_matches_game(dir_key, game);
            std::filesystem::path found_exe;
            int score = 0;

            // 1. Check structured catalog variants first.
            for (const auto& variant : game.catalog_variants) {
                std::filesystem::path var_exe;
                if (variant_matches_directory(dir, variant, var_exe)) {
                    const std::string exe_lower = to_lower(var_exe.filename().string());
                    const bool generic = is_generic_executable_name(exe_lower);
                    const bool has_reqs = !variant.required_files.empty();
                    if (generic && !has_reqs && !name_matches) {
                        continue;
                    }
                    int s = 50;
                    if (has_reqs) s += 60;
                    if (name_matches) s += 80;
                    if (!generic) s += 30;
                    if (s > score) {
                        score = s;
                        found_exe = var_exe;
                    }
                }
            }

            // 2. Check XML <ExecutableName> (including 1-level subdirectories like DATA/).
            if (score == 0) {
                for (const auto& candidate : split_semicolon(game.executable_name)) {
                    const std::string exe_lower = to_lower(
                        std::filesystem::path(candidate).filename().string());
                    const bool generic = is_generic_executable_name(exe_lower);
                    // Generic names like "game" or "a.elf" REQUIRE folder-name confirmation.
                    if (generic && !name_matches) {
                        continue;
                    }
                    if (auto found = find_executable_in_dir(dir, candidate)) {
                        int s = generic ? 30 : 50;
                        if (name_matches) {
                            s += 80;
                        }
                        if (s > score) {
                            score = s;
                            found_exe = *found;
                        }
                    }
                }
            }

            if (score > best_score) {
                best_score = score;
                best_game_idx = i;
                best_exe = found_exe;
            }
        }

        if (best_score >= 50 && best_game_idx < games.size()) {
            auto& winner = games[best_game_idx];
            winner.is_installed = true;
            winner.detected_root_dir = dir.string();
            winner.detected_executable_path = best_exe.string();
            ++matched_count;
        }

        if (on_progress) {
            on_progress(ScanProgress{d + 1, total_dirs, dir.filename().string()});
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

std::optional<size_t> LibraryScanner::match_game_source(
    std::vector<GameEntry>& games,
    const std::filesystem::path& source_path) const {
    std::error_code ec;
    const std::string ext = to_lower(source_path.extension().string());

    // Case 1: User picked a .zip archive directly
    if (ext == ".zip" && std::filesystem::is_regular_file(source_path, ec)) {
        // Ignore macOS AppleDouble metadata files (._*).
        if (source_path.filename().string().rfind("._", 0) == 0) {
            return std::nullopt;
        }
        const auto entries = list_zip_entry_names(source_path);
        for (const auto& entry_name : entries) {
            const std::string base = to_lower(
                std::filesystem::path(entry_name).filename().string());
            if (base.empty()) {
                continue;
            }
            if (auto idx = match_executable_file(games, std::filesystem::path(base))) {
                games[*idx].detected_executable_path = source_path.string();
                games[*idx].detected_root_dir = source_path.parent_path().string();
                return idx;
            }
        }
        // Fallback: match zip stem against catalog directoryHints / display_name
        const std::string norm_stem = normalize_key(source_path.stem().string());
        for (size_t i = 0; i < games.size(); ++i) {
            for (const auto& variant : games[i].catalog_variants) {
                for (const auto& hint : variant.directory_hints) {
                    if (!hint.empty() && normalize_key(hint) == norm_stem) {
                        games[i].is_installed = true;
                        games[i].detected_executable_path = source_path.string();
                        games[i].detected_root_dir = source_path.parent_path().string();
                        return i;
                    }
                }
            }
        }
        return std::nullopt;
    }

    // Case 2: User picked a game folder directly (e.g., "Contra - Evolution (2011-01-18)[Konami PC][TP]")
    if (std::filesystem::is_directory(source_path, ec)) {
        // First try strict catalog variant matching (executable + requiredFiles)
        for (size_t i = 0; i < games.size(); ++i) {
            std::filesystem::path exe_path;
            for (const auto& variant : games[i].catalog_variants) {
                if (variant_matches_directory(source_path, variant, exe_path)) {
                    games[i].is_installed = true;
                    games[i].detected_root_dir = source_path.string();
                    games[i].detected_executable_path = exe_path.string();
                    return i;
                }
            }
        }
        // Second try any .exe / .elf or extensionless Linux ELF binary inside the folder
        for (const auto& entry : std::filesystem::recursive_directory_iterator(
                 source_path, std::filesystem::directory_options::skip_permission_denied, ec)) {
            if (!entry.is_regular_file(ec)) {
                continue;
            }
            const std::string entry_ext = to_lower(entry.path().extension().string());
            if (entry_ext == ".exe" || entry_ext == ".elf" ||
                (entry_ext.empty() && is_elf_binary(entry.path()))) {
                if (auto idx = match_executable_file(games, entry.path())) {
                    games[*idx].detected_root_dir = source_path.string();
                    return idx;
                }
            }
        }
        // Fallback: normalized folder name vs directoryHints
        const std::string norm_dir = normalize_key(source_path.filename().string());
        for (size_t i = 0; i < games.size(); ++i) {
            for (const auto& variant : games[i].catalog_variants) {
                for (const auto& hint : variant.directory_hints) {
                    if (!hint.empty() && normalize_key(hint) == norm_dir) {
                        games[i].is_installed = true;
                        games[i].detected_root_dir = source_path.string();
                        games[i].detected_executable_path = source_path.string();
                        return i;
                    }
                }
            }
        }
        return std::nullopt;
    }

    // Case 3: Direct executable (.exe / .elf)
    return match_executable_file(games, source_path);
}

} // namespace parrotlichii::core
