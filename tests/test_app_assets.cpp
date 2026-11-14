// pins: game/app_assets — the app's scene-independent asset
// set, moved out of app.cpp's run() prologue. The fatal art set gates the
// load; every bank the shell draws from loads from the stock install.
#include <filesystem>
#include <string>

#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;

GOC_TEST(app_assets_missing_root_refuses) {
    // No game.pal / locations.tyl / locations.dat: the fatal set refuses
    // (the app's `return 1`), nothing else is attempted.
    const fs::path empty =
        goctest::temp_fixture_dir("goc_app_assets_empty_root");
    std::error_code ec;
    fs::create_directories(empty, ec);
    goc::platform::Vfs vfs(empty.string());
    goc::game::AppAssets a;
    EXPECT(!a.load(vfs));
    EXPECT(!a.tiles.has_value());
    EXPECT(!a.ui_font.has_value());
    EXPECT(!a.mgmt_ok);
    fs::remove_all(empty, ec);
}

GOC_TEST(app_assets_stock_install_loads_every_bank) {
    if (!fs::exists(fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal")) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    goc::game::AppAssets a;
    EXPECT(a.load(vfs));
    // the world view's art
    EXPECT(a.pal.has_value());
    EXPECT(a.tiles.has_value());
    EXPECT(a.templates.has_value());
    EXPECT(a.furniture.has_value());
    EXPECT(a.people.has_value());
    EXPECT(a.damage.has_value());
    // the people bank's shape feeds the movement core one row per anim
    if (a.people)
        EXPECT_EQ(a.anim_shapes.size(), a.people->anim_count());
    // the tables the World is injected with
    EXPECT(a.combat.has_value());
    EXPECT(a.crime_table.has_value());
    EXPECT(a.game_constants.has_value());
    EXPECT(a.suspicion_table.has_value());
    EXPECT(a.cart_table.has_value());
    EXPECT(a.chargen_table.has_value());
    EXPECT(a.hoods_table.has_value());
    EXPECT(a.names_dat.has_value());
    EXPECT(a.actions.has_value());
    EXPECT(a.econ.has_value());
    // fonts + help text
    EXPECT(a.ui_font.has_value());
    EXPECT(a.menu_font.has_value());
    EXPECT(a.tip_font.has_value());
    EXPECT(a.sp_headline.has_value());
    EXPECT(a.sp_title.has_value());
    EXPECT(a.sp_leader.has_value());
    EXPECT(!a.tooltips.empty());
    EXPECT(!a.help_topics.empty());
    // the menu + book art: both presentation rungs are complete
    EXPECT(a.menu_bmp.has_value());
    EXPECT(a.menu_buttons.has_value());
    EXPECT(a.heads_cat.has_value());
    EXPECT(a.ui_chrome.has_value());
    EXPECT(a.clock_bank.has_value());
    EXPECT(a.mgmt_ok);
    EXPECT(a.hi_ok);
    EXPECT(a.desk1024_bmp.has_value());
    EXPECT(a.news_bmp.has_value());
    EXPECT(a.news8_bmp.has_value());
    // sounds
    EXPECT(a.snd_click.valid());
    EXPECT(a.snd_invalid.valid());
    EXPECT(a.snd_message.valid());
    EXPECT(a.sound_dat.has_value());
}
