// Settings store (game/settings): §A.8-keyed ini persistence — write-through
// set, read-miss defaults (the original's per-screen re-seed semantics), and
// round-trip through a reload.
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "game/settings.h"
#include "test_framework.h"

namespace {
// PID-suffixed (goctest::temp_fixture_dir — the residuals-ledger item-10
// convention): the fixed %TEMP% names raced when two suites ran at once
// (the headless + SDL trees, or two lanes), failing round-trip checks with
// the other process's half-written file.
std::filesystem::path temp_ini(const char* name) {
    std::error_code ec;
    auto p = goctest::temp_fixture_dir(name);
    std::filesystem::remove(p, ec);
    return p;
}
}  // namespace

GOC_TEST(settings_read_miss_returns_default) {
    const auto path = temp_ini("goc_settings_t1.ini");
    goc::game::Settings s(path);
    EXPECT(!s.loaded_from_disk());
    // §A.8 defaults arrive from the caller — the store is empty.
    EXPECT_EQ(s.get_int("DEFAULT_ECONOMY", 1), 1);
    EXPECT_EQ(s.get_int("DEFAULT_MONEY", 6000), 6000);
    EXPECT_EQ(s.get_str("DEFAULT_FIRSTNAME", "Louie"), "Louie");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_write_through_roundtrip) {
    const auto path = temp_ini("goc_settings_t2.ini");
    {
        goc::game::Settings s(path);
        s.set_int("DEFAULT_ECONOMY", 2);
        s.set_int("DEFAULT_OPPONENTS", 3);
        s.set_int("DEFAULT_MONEY", 8500);
        s.set_str("DEFAULT_FIRSTNAME", "Louie");
        s.set_str("DEFAULT_NICKNAME", "Hothouse");
        s.set_int("SP_SOUND", 0);
    }
    {
        goc::game::Settings s(path);
        EXPECT(s.loaded_from_disk());
        EXPECT_EQ(s.get_int("DEFAULT_ECONOMY", 1), 2);
        EXPECT_EQ(s.get_int("DEFAULT_OPPONENTS", 1), 3);
        EXPECT_EQ(s.get_int("DEFAULT_MONEY", 6000), 8500);
        EXPECT_EQ(s.get_str("DEFAULT_FIRSTNAME", "?"), "Louie");
        EXPECT_EQ(s.get_str("DEFAULT_NICKNAME", "?"), "Hothouse");
        EXPECT_EQ(s.get_int("SP_SOUND", 1), 0);
        // Unset keys still fall back per-key (read-miss re-seed semantics).
        EXPECT_EQ(s.get_int("DEFAULT_SGPOWER", 20), 20);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_mixer_and_gender_keys_roundtrip) {
    // A-03/R6: the mixer volumes, the jukebox options and the leader gender
    // persist under the ORIGINAL registry value names and survive a reload.
    const auto path = temp_ini("goc_settings_t4.ini");
    {
        goc::game::Settings s(path);
        // §A.8 defaults on read-miss (0x5949C0 seeds).
        EXPECT_EQ(s.get_int("MIXER_SFX_VOLUME", 200), 200);
        EXPECT_EQ(s.get_int("MIXER_CD_VOLUME", 100), 100);
        EXPECT_EQ(s.get_int("DEFAULT_GENDER", 0), 0);
        s.set_int("MIXER_SFX_VOLUME", 128);
        s.set_int("MIXER_CD_VOLUME", 30);
        s.set_int("DEFAULT_GENDER", 1);
        s.set_int("RandomPlay", 1);
        s.set_int("ContPlay", 0);
        s.set_int("RepeatPlay", 1);
        s.set_int("CurrentTrack", 6);
    }
    {
        goc::game::Settings s(path);
        EXPECT_EQ(s.get_int("MIXER_SFX_VOLUME", 200), 128);
        EXPECT_EQ(s.get_int("MIXER_CD_VOLUME", 100), 30);
        EXPECT_EQ(s.get_int("DEFAULT_GENDER", 0), 1);
        EXPECT_EQ(s.get_int("RandomPlay", 0), 1);
        EXPECT_EQ(s.get_int("ContPlay", 1), 0);
        EXPECT_EQ(s.get_int("RepeatPlay", 0), 1);
        EXPECT_EQ(s.get_int("CurrentTrack", 2), 6);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_screenres_roundtrip) {
    // Options-page resolution keys: DEFAULT_SCREENRES reuses the retail
    // registry name (client width; retail stored 640/800/1024 literally),
    // DEFAULT_SCREENRESH is recode-new (client height). A retail import
    // arrives height-less and maps through the tier table.
    const auto path = temp_ini("goc_settings_t5.ini");
    {
        goc::game::Settings s(path);
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRES", 0), 0);
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRESH", 0), 0);
        s.set_int("DEFAULT_SCREENRES", 1920);
        s.set_int("DEFAULT_SCREENRESH", 1080);
    }
    {
        goc::game::Settings s(path);
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRES", 0), 1920);
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRESH", 0), 1080);
    }
    // The retail width tiers map to their fixed pairs (render_2 §A.3);
    // anything else reports "no retail height" and the app
    // falls back to its default window size.
    EXPECT_EQ(goc::game::Settings::retail_screenres_height(640), 480);
    EXPECT_EQ(goc::game::Settings::retail_screenres_height(800), 600);
    EXPECT_EQ(goc::game::Settings::retail_screenres_height(1024), 768);
    EXPECT_EQ(goc::game::Settings::retail_screenres_height(1280), 0);
    EXPECT_EQ(goc::game::Settings::retail_screenres_height(0), 0);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_windowmode_roundtrip) {
    // Window-mode key (the fullscreen system): DEFAULT_WINDOWMODE is
    // recode-new (retail's only mode was exclusive 640x480) — 0 windowed,
    // 1 borderless fullscreen. Read-miss defaults WINDOWED (a fresh or
    // imported-retail install boots windowed), and the flag never replaces
    // the windowed-size pair — both persist side by side so leaving
    // fullscreen restores the stored size.
    const auto path = temp_ini("goc_settings_t6.ini");
    {
        goc::game::Settings s(path);
        EXPECT_EQ(s.get_int("DEFAULT_WINDOWMODE", 0), 0);
        s.set_int("DEFAULT_SCREENRES", 1280);
        s.set_int("DEFAULT_SCREENRESH", 720);
        s.set_int("DEFAULT_WINDOWMODE", 1);
    }
    {
        goc::game::Settings s(path);
        EXPECT_EQ(s.get_int("DEFAULT_WINDOWMODE", 0), 1);
        // The windowed-size pair rides untouched beside the mode flag.
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRES", 0), 1280);
        EXPECT_EQ(s.get_int("DEFAULT_SCREENRESH", 0), 720);
        s.set_int("DEFAULT_WINDOWMODE", 0);
        EXPECT_EQ(s.get_int("DEFAULT_WINDOWMODE", 1), 0);
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_parses_hand_edited_file) {
    const auto path = temp_ini("goc_settings_t3.ini");
    {
        std::ofstream f(path);
        f << "# comment line\n";
        f << "DEFAULT_HEAD = 7\n";           // spaces around '='
        f << "DEFAULT_SECONDNAME=Drake\n";
        f << "BROKEN LINE WITHOUT EQUALS\n";
        f << "DEFAULT_COLOUR=oops\n";        // non-numeric int -> default
    }
    goc::game::Settings s(path);
    EXPECT_EQ(s.get_int("DEFAULT_HEAD", 0), 7);
    EXPECT_EQ(s.get_str("DEFAULT_SECONDNAME", "?"), "Drake");
    EXPECT_EQ(s.get_int("DEFAULT_COLOUR", 0), 0);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_registry_names_bind_literally_ui12) {
    // Every exe path binds DEFAULT_SECONDNAME -> the surname (+2603)
    // and DEFAULT_NICKNAME -> the nickname (+2617) (0x636C60 L95-96,
    // 0x63C090 L972-982, 0x647710 L31-32; caption "%s \"%s\" %s" = first,
    // +2617, +2603). This install's registry pair SECONDNAME=Hothouse /
    // NICKNAME=Drake therefore imports as stored and reads back as
    // Louie "Drake" Hothouse, the way retail shows it (the old import swap
    // gave Louie "Hothouse" Drake).
    const auto path = temp_ini("goc_settings_t7.ini");
    goc::game::Settings s(path);
    EXPECT(s.import_value("DEFAULT_FIRSTNAME", "Louie"));
    EXPECT(s.import_value("DEFAULT_SECONDNAME", "Hothouse"));
    EXPECT(s.import_value("DEFAULT_NICKNAME", "Drake"));
    EXPECT_EQ(s.get_str("DEFAULT_FIRSTNAME", "?"), "Louie");
    EXPECT_EQ(s.get_str("DEFAULT_SECONDNAME", "?"), "Hothouse");
    EXPECT_EQ(s.get_str("DEFAULT_NICKNAME", "?"), "Drake");
    // A value already in the store wins over the registry.
    EXPECT(!s.import_value("DEFAULT_NICKNAME", "Scarface"));
    EXPECT_EQ(s.get_str("DEFAULT_NICKNAME", "?"), "Drake");
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

GOC_TEST(settings_registry_import_skips_multiplayer_keys_ui11) {
    // 0x5949C0 seeds ten DEFAULT_MULTIPLAYER_* values (lobby
    // defaults); the recode has no multiplayer reader, so the import leaves
    // them out of settings.ini. Their single-player twins still import.
    const auto path = temp_ini("goc_settings_t8.ini");
    goc::game::Settings s(path);
    for (const char* k :
         {"DEFAULT_MULTIPLAYER_GAMETYPE", "DEFAULT_MULTIPLAYER_SGPOWER",
          "DEFAULT_MULTIPLAYER_SGWEALTH", "DEFAULT_MULTIPLAYER_SGTERRITORY",
          "DEFAULT_MULTIPLAYER_SCREENRES", "DEFAULT_MULTIPLAYER_ECONOMY",
          "DEFAULT_MULTIPLAYER_OPPONENTS", "DEFAULT_MULTIPLAYER_MONEY",
          "DEFAULT_MULTIPLAYER_HOODS", "DEFAULT_MULTIPLAYER_TERRITORY"}) {
        EXPECT(!s.import_value(k, "1"));
        EXPECT_EQ(s.get_int(k, -1), -1);
    }
    EXPECT(s.import_value("DEFAULT_MONEY", "6000"));
    EXPECT_EQ(s.get_int("DEFAULT_MONEY", 0), 6000);
    EXPECT(s.import_value("DEFAULT_SCREENRES", "1024"));
    EXPECT_EQ(s.get_int("DEFAULT_SCREENRES", 0), 1024);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}
