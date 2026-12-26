#include "core/app_settings.hpp"

#include <fstream>
#include <string>

namespace parrotlichii::core {

namespace {

bool dir_has_chihiro_bios(const std::filesystem::path& base) {
    std::error_code ec;
    if (base.empty() || !std::filesystem::exists(base, ec)) {
        return false;
    }
    // Check direct path and nested TeknoParrot/EmuMediaBoard layouts.
    const std::filesystem::path candidates[] = {
        base / "fpr21042_m29w160et.bin",
        base / "EmuMediaBoard" / "fpr21042_m29w160et.bin",
        base / "TeknoParrot" / "EmuMediaBoard" / "fpr21042_m29w160et.bin",
        base / "Chihiro",
        base / "EmuMediaBoard" / "Chihiro",
        base / "TeknoParrot" / "EmuMediaBoard" / "Chihiro"
    };
    for (const auto& path : candidates) {
        if (std::filesystem::exists(path, ec)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool AppSettings::save(const std::filesystem::path& file_path) const {
    std::error_code ec;
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }

    const auto tmp_file = file_path.string() + ".tmp";
    std::ofstream out(tmp_file, std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }

    out << "teknoparrot_root=" << teknoparrot_root << '\n'
        << "bios_dir=" << bios_dir << '\n'
        << "last_games_dir=" << last_games_dir << '\n';
    out.close();

    if (!out) {
        return false;
    }

    std::filesystem::rename(tmp_file, file_path, ec);
    if (ec) {
        std::filesystem::remove(tmp_file, ec);
        return false;
    }
    return true;
}

AppSettings AppSettings::load(const std::filesystem::path& file_path) {
    AppSettings settings;
    std::ifstream in(file_path);
    if (!in.is_open()) {
        return settings;
    }

    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        if (key == "teknoparrot_root") {
            settings.teknoparrot_root = val;
        } else if (key == "bios_dir") {
            settings.bios_dir = val;
        } else if (key == "last_games_dir") {
            settings.last_games_dir = val;
        }
    }
    return settings;
}

bool AppSettings::has_chihiro_bios() const {
    return dir_has_chihiro_bios(bios_dir) ||
           dir_has_chihiro_bios(teknoparrot_root) ||
           dir_has_chihiro_bios(last_games_dir);
}

} // namespace parrotlichii::core
