// game/install_paths: the setup install's marker file, the Gangsters folder
// test and the candidate order.
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "game/install_paths.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::first_gangsters_dir;
using goc::game::looks_like_gangsters;
using goc::game::parse_installed_ini;
using goc::game::read_installed_marker;

namespace {
void touch(const fs::path& p) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << "x";
}

// A folder with the three files the asset loader treats as fatal.
fs::path make_fake_install(const std::string& stem, bool complete) {
    const fs::path root = goctest::temp_fixture_dir(stem);
    std::error_code ec;
    fs::remove_all(root, ec);
    touch(root / "Graphics" / "game.pal");
    touch(root / "Graphics" / "Map Graphics" / "locations.tyl");
    if (complete) touch(root / "Graphics" / "Map Graphics" / "LOCATIONS.DAT");
    return root;
}
}  // namespace

GOC_TEST(install_paths_ini_reads_game_root) {
    auto p = parse_installed_ini("GameRoot=C:\\Games\\Gangsters\n");
    EXPECT(p.has_value());
    EXPECT(p && *p == fs::path("C:\\Games\\Gangsters"));

    // BOM, CRLF, comments, a section header, spaces, case and a trailing slash.
    p = parse_installed_ini(
        "\xEF\xBB\xBF; written by setup\r\n[OpenGangsters]\r\n  gameroot =  D:\\GOG\\Gangsters\\ \r\n");
    EXPECT(p && *p == fs::path("D:\\GOG\\Gangsters"));

    // Quoted value; a drive root keeps its separator.
    p = parse_installed_ini("GameRoot=\"E:\\\"\n");
    EXPECT(p && *p == fs::path("E:\\"));
}

GOC_TEST(install_paths_ini_without_a_root_is_empty) {
    EXPECT(!parse_installed_ini("").has_value());
    EXPECT(!parse_installed_ini("GameRoot=\n").has_value());
    EXPECT(!parse_installed_ini("Other=1\n# GameRoot=C:\\x\n").has_value());
}

GOC_TEST(install_paths_ini_keeps_utf8_folders) {
    const auto p = parse_installed_ini("GameRoot=C:\\Jeux\\Gangsters \xC3\xA9t\xC3\xA9\n");
    EXPECT(p.has_value());
    EXPECT(p && p->u8string() == u8"C:\\Jeux\\Gangsters \u00e9t\u00e9");
}

GOC_TEST(install_paths_gangsters_folder_needs_the_fatal_art) {
    const fs::path good = make_fake_install("goc_install_good", true);
    const fs::path bad = make_fake_install("goc_install_bad", false);
    EXPECT(looks_like_gangsters(good));          // LOCATIONS.DAT matched without case
    EXPECT(!looks_like_gangsters(bad));          // locations.dat missing
    EXPECT(!looks_like_gangsters(good / "nope"));
    EXPECT(!looks_like_gangsters(fs::path{}));

    const auto first = first_gangsters_dir({fs::path{}, bad, good, bad});
    EXPECT(first && *first == good);
    EXPECT(!first_gangsters_dir({bad}).has_value());

    std::error_code ec;
    fs::remove_all(good, ec);
    fs::remove_all(bad, ec);
}

GOC_TEST(install_paths_marker_file_beside_the_exe) {
    const fs::path dir = goctest::temp_fixture_dir("goc_install_marker");
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    EXPECT(!read_installed_marker(dir).has_value());   // no file: not installed
    EXPECT(!read_installed_marker(fs::path{}).has_value());

    std::ofstream(dir / goc::game::kInstalledIniName, std::ios::binary)
        << "GameRoot=C:\\Games\\Gangsters\r\n";
    auto m = read_installed_marker(dir);
    EXPECT(m && *m == fs::path("C:\\Games\\Gangsters"));

    std::ofstream(dir / goc::game::kInstalledIniName, std::ios::binary | std::ios::trunc)
        << "# no root yet\n";
    m = read_installed_marker(dir);
    EXPECT(m.has_value() && m->empty());               // installed, folder unknown
    fs::remove_all(dir, ec);
}
