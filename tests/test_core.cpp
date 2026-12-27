#include "backend/runner_factory.hpp"
#include "backend/wine_locator.hpp"
#include "core/deck_keymap.hpp"
#include "core/json_metadata_parser.hpp"
#include "core/library_cache.hpp"
#include "core/library_scanner.hpp"
#include "core/profile_filter.hpp"
#include "core/xml_profile_parser.hpp"
#include "steamos/steam_shortcut_writer.hpp"

#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

int main(int argc, char* argv[]) {
    using namespace parrotlichii;

    // 1. Strict TeknoParrot ecosystem filter tests
    assert(core::ProfileFilter::is_supported_emulator_type("TeknoParrot"));
    assert(core::ProfileFilter::is_supported_emulator_type("ElfLdr2"));
    assert(core::ProfileFilter::is_supported_emulator_type("Lindbergh"));
    assert(core::ProfileFilter::is_supported_emulator_type("SegaTools"));
    assert(core::ProfileFilter::is_supported_emulator_type("cxbxr"));
    assert(!core::ProfileFilter::is_supported_emulator_type("TeknoCPS"));
    assert(!core::ProfileFilter::is_supported_emulator_type("TeknoNaomi"));
    assert(!core::ProfileFilter::is_supported_emulator_type("TeknoMVS"));
    assert(!core::ProfileFilter::is_supported_emulator_type("pcsx2x6"));
    assert(core::ProfileFilter::is_native_linux_backend("ElfLdr2"));
    assert(!core::ProfileFilter::is_native_linux_backend("TeknoParrot"));

    // 2. XML parser test
    const std::string sample_xml = R"(
        <GameProfile>
            <EmulatorType>ElfLdr2</EmulatorType>
            <ExecutableName>elf/apacheM_HD.elf</ExecutableName>
            <TestMenuParameter>apachetestM.elf</TestMenuParameter>
            <TestMenuIsExecutable>true</TestMenuIsExecutable>
            <HasSeparateTestMode>true</HasSeparateTestMode>
            <GunGame>true</GunGame>
            <ConfigValues>
                <FieldInformation>
                    <CategoryName>General</CategoryName>
                    <FieldName>DisplayMode</FieldName>
                    <FieldValue>Fullscreen</FieldValue>
                    <FieldType>Dropdown</FieldType>
                    <FieldOptions>
                        <string>Windowed</string>
                        <string>Fullscreen</string>
                    </FieldOptions>
                </FieldInformation>
            </ConfigValues>
        </GameProfile>
    )";
    const auto parsed = core::XmlProfileParser::parse_string(sample_xml, "2SpicyElf2");
    assert(parsed.id == "2SpicyElf2");
    assert(parsed.emulator_type == "ElfLdr2");
    assert(parsed.gun_game);
    assert(parsed.config_values.size() == 1);
    assert(parsed.config_values[0].options.size() == 2);

    // 3. Headless TeknoParrot runner + gamescope command construction test
    auto runner = backend::RunnerFactory::create_for_emulator("ElfLdr2");
    backend::LaunchRequest req;
    req.game = parsed;
    if (argc >= 2 && std::filesystem::exists(argv[1])) {
        req.teknoparrot_root = argv[1];
    } else {
        // Create temporary fake TeknoParrotUi binary for portable unit testing
        const auto tmp_tp = std::filesystem::temp_directory_path() / "teknux_tp_stub";
        std::filesystem::create_directories(tmp_tp);
        {
            std::ofstream f(tmp_tp / "TeknoParrotUi");
            f << "#!/bin/sh\n";
        }
        req.teknoparrot_root = tmp_tp.string();
    }
    req.use_gamescope = true;
    req.use_mangohud = true;
    req.test_menu = true;
    const auto cmd = runner->build_command(req);
    assert(cmd.program == "gamescope");
    assert(cmd.error_message.empty());
    assert(cmd.arguments.size() >= 6);

    // 4. LibraryCache round-trip test
    {
        const auto tmp_dir = std::filesystem::temp_directory_path() / "teknux_penguin_test";
        std::filesystem::create_directories(tmp_dir);
        const auto fake_exe = tmp_dir / "apacheM_HD.elf";
        const auto cache_file = tmp_dir / "library_cache.tsv";
        {
            std::ofstream f(fake_exe);
            f << "stub";
        }

        std::vector<core::GameEntry> cached_games = {parsed};
        cached_games[0].is_installed = true;
        cached_games[0].detected_executable_path = fake_exe.string();
        cached_games[0].detected_root_dir = tmp_dir.string();
        assert(core::LibraryCache::save(cache_file, cached_games));

        std::vector<core::GameEntry> reloaded_games = {parsed};
        const size_t restored = core::LibraryCache::load(cache_file, reloaded_games);
        assert(restored == 1);
        assert(reloaded_games[0].is_installed);
        assert(reloaded_games[0].detected_executable_path == fake_exe.string());

        // 5. Steam shortcuts.vdf binary writer test
        const auto vdf_file = tmp_dir / "shortcuts.vdf";
        const auto res = steamos::SteamShortcutWriter::add_game_shortcut(
            vdf_file, reloaded_games[0], "/opt/TeknuxPenguin.AppImage", "/opt/teknoparrot");
        assert(res.ok);
        assert(std::filesystem::exists(vdf_file));
        assert(std::filesystem::file_size(vdf_file) > 80);

        std::filesystem::remove_all(tmp_dir);
    }

    // 6. Steam Deck default keymap & Wine/Proton prefix test (for Contra: Evolution)
    assert(core::DeckKeymap::lookup_control("P1Button1") == "BTN_X");
    assert(core::DeckKeymap::lookup_control("P1Button2") == "BTN_A");
    assert(core::DeckKeymap::lookup_control("Service1") == "BTN_SELECT (View)");
    assert(!backend::WineLocator::prefix_for_game("Contra").empty());

    // 7. Optional live test against a real TeknoParrotUi folder passed as argv[1]
    if (argc >= 2 && std::filesystem::exists(argv[1])) {
        core::LibraryScanner scanner(argv[1]);
        const auto games = scanner.load_compatible_games();
        std::cout << "[LIVE] Loaded " << games.size()
                  << " TeknoParrot-compatible games from " << argv[1] << "\n";
        assert(!games.empty());
        for (const auto& g : games) {
            assert(core::ProfileFilter::is_supported_emulator_type(g.emulator_type));
        }

        size_t ok_amd = 0;
        size_t tp_count = 0;
        size_t elf_count = 0;
        size_t lind_count = 0;
        size_t st_count = 0;
        size_t cxbxr_count = 0;
        for (const auto& g : games) {
            if (g.amd == core::GpuCompat::Ok) ++ok_amd;
            if (g.emulator_type == "TeknoParrot") ++tp_count;
            else if (g.emulator_type == "ElfLdr2") ++elf_count;
            else if (g.emulator_type == "Lindbergh") ++lind_count;
            else if (g.emulator_type == "SegaTools") ++st_count;
            else if (g.emulator_type == "cxbxr") ++cxbxr_count;
        }
        std::cout << "  TeknoParrot=" << tp_count
                  << " ElfLdr2=" << elf_count
                  << " Lindbergh=" << lind_count
                  << " SegaTools=" << st_count
                  << " cxbxr=" << cxbxr_count
                  << " | AMD OK=" << ok_amd << "\n";

        // Plug-and-play single-file matching (case-insensitive for Linux compatibility)
        auto games_copy = games;
        const auto match = scanner.match_executable_file(games_copy, "/fake/path/APACHEM_HD.ELF");
        assert(match.has_value());
        assert(games_copy[*match].is_installed);
        std::cout << "[LIVE] Direct file match: " << games_copy[*match].display_name
                  << " (" << games_copy[*match].id << ")\n";
    }

    std::cout << "All ParrotLichii core tests passed.\n";
    return 0;
}
