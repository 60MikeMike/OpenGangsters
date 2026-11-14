// pins: game/app_dumps — the headless dump drivers moved out
// of app.cpp: the --dump-citygen block-map writer (out of the session
// builder), the --dump-portraits sheet and the --dump-menu page-token
// grammar. (The golden harness pins the dumps' exact bytes; these pin the
// drivers' contracts.)
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "assets/heads/heads.h"
#include "assets/pal/palette.h"
#include "core/map/city_gen.h"
#include "data/xtx/xtx_tables.h"
#include "game/app.h"
#include "game/app_dumps.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::MenuDumpPage;
using goc::game::MenuPage;
using goc::game::parse_menu_dump_page;

// The fatal-boot error box is for interactive launches
// only — every dump, --qa-script, --autoplay and --frames N is a tooling
// launch that must never block on a modal dialog.
GOC_TEST(app_dumps_tooling_launch_gates_the_fatal_box_ui10) {
    using goc::game::AppConfig;
    using goc::game::tooling_launch;
    EXPECT(!tooling_launch(AppConfig{}));   // a plain player launch
    AppConfig c;
    c.dump_png = "f.png";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.dump_menu_png = "m.png";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.dump_clipboard_png = "c.png";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.dump_portraits_png = "p.png";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.dump_citygen = "g.txt";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.dump_help_topic = 1;
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.qa_script = "s.qa";
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.autoplay = true;
    EXPECT(tooling_launch(c));
    c = AppConfig{};
    c.max_frames = 10;
    EXPECT(tooling_launch(c));
}

GOC_TEST(app_dumps_menu_page_tokens) {
    // anything unrecognised (and the bare default) = the main page untouched
    MenuDumpPage d = parse_menu_dump_page("");
    EXPECT(d.page == MenuPage::Main && d.sel == -1 && d.hof_page == -1 &&
           d.briefing == -1);
    EXPECT(parse_menu_dump_page("nonsense").page == MenuPage::Main);
    EXPECT(parse_menu_dump_page("scenarios").page == MenuPage::Scenarios);
    d = parse_menu_dump_page("scenarios1");
    EXPECT(d.page == MenuPage::Scenarios && d.sel == 0);
    d = parse_menu_dump_page("load");
    EXPECT(d.page == MenuPage::LoadGame && d.sel == -1);
    d = parse_menu_dump_page("load3");
    EXPECT(d.page == MenuPage::LoadGame && d.sel == 3);
    d = parse_menu_dump_page("hof2");
    EXPECT(d.page == MenuPage::HallOfFame && d.hof_page == 1);
    EXPECT(parse_menu_dump_page("hof").hof_page == -1);
    EXPECT(parse_menu_dump_page("newgame").page == MenuPage::NewGame);
    EXPECT(parse_menu_dump_page("details").page == MenuPage::ChangeDetails);
    EXPECT(parse_menu_dump_page("options").page == MenuPage::GameOptions);
    EXPECT(parse_menu_dump_page("shortgame").page == MenuPage::ShortGame);
    EXPECT(parse_menu_dump_page("advanced").page ==
           MenuPage::AdvancedOptions);
    d = parse_menu_dump_page("quitconfirm");
    EXPECT(d.page == MenuPage::Main);   // Retired token -> Main
    d = parse_menu_dump_page("tutorials1");
    EXPECT(d.page == MenuPage::Tutorials && d.sel == 0);
    d = parse_menu_dump_page("briefing");
    EXPECT(d.page == MenuPage::Briefing && d.briefing == 0);
    d = parse_menu_dump_page("briefing99");
    EXPECT(d.page == MenuPage::Briefing && d.briefing == 99);
}

GOC_TEST(app_dumps_citygen_block_map) {
    const fs::path root(GOC_GAME_ROOT);
    auto tables =
        goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) {
        std::printf("  (no install - skip)\n");
        return;
    }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor,
                                      nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    const std::string path =
        goctest::temp_fixture_dir("goc_app_dumps_citygen").string() + ".txt";
    EXPECT(goc::game::write_citygen_dump(path, p, *r));
    std::ifstream f(path);
    std::vector<std::string> lines;
    for (std::string l; std::getline(f, l);) lines.push_back(l);
    f.close();
    EXPECT(lines.size() > 4);
    if (lines.size() > 4) {
        EXPECT(lines[0] == "seed 7 w 40 h 32 layout " +
                               std::to_string(r->layout));
        EXPECT(lines[1].rfind("centre ", 0) == 0);
        EXPECT(lines[2].rfind("rail ", 0) == 0);
        EXPECT(lines[3].rfind("avenues ", 0) == 0);
    }
    // one "b" row per block, a "poi" row per POI, the vertex count line
    std::size_t blocks = 0, pois = 0, verts = 0;
    for (const std::string& l : lines) {
        if (l.rfind("b ", 0) == 0) ++blocks;
        if (l.rfind("poi ", 0) == 0) ++pois;
        if (l == "vertices " + std::to_string(r->vertex_slots.size())) ++verts;
    }
    EXPECT_EQ(blocks, static_cast<std::size_t>(40 * 32));
    EXPECT_EQ(pois, r->pois.size());
    EXPECT_EQ(verts, static_cast<std::size_t>(1));
    std::error_code ec;
    fs::remove(path, ec);
    // an unopenable path refuses (nothing written, nothing printed)
    EXPECT(!goc::game::write_citygen_dump(
        (fs::temp_directory_path() / "no_such_dir_goc" / "x.txt").string(),
        p, *r));
}

GOC_TEST(app_dumps_portrait_sheet) {
    const fs::path root(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc(
        (root / "Graphics" / "game.pal").string());
    if (!pal) {
        std::printf("  (no install - skip)\n");
        return;
    }
    auto heads = goc::assets::HeadsCatalog::load(
        (root / "Graphics" / "Menu" / "Heads.dat").string(),
        (root / "Graphics" / "Menu" / "Faces").string(), *pal, *pal,
        (root / "Graphics" / "Interface" / "640" / "Faces").string());
    EXPECT(heads.has_value());
    if (!heads) return;
    const std::string path =
        goctest::temp_fixture_dir("goc_app_dumps_portraits").string() +
        ".png";
    EXPECT_EQ(goc::game::write_portrait_sheet(*heads, path),
              static_cast<int>(heads->heads().size()));
    std::ifstream f(path, std::ios::binary);
    char sig[8] = {};
    f.read(sig, 8);
    EXPECT(f.good() && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G');
    f.close();
    std::error_code ec;
    fs::remove(path, ec);
}
