// pins: the media + window services moved out of app.cpp's
// run() — game/display_modes (the Screen Resolution cycler's labels and the
// boot size restore), game/reel_player (reel naming + prep), game/soundtrack
// (the disabled start). No test opens a window (the SDL tree's suite stays
// windowless): the window-bound paths are pinned by the golden harness.
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <utility>

#include "game/display_modes.h"
#include "game/reel_player.h"
#include "game/settings.h"
#include "game/soundtrack.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

fs::path media_temp_ini(const char* tag) {
    // PID-suffixed (concurrent suite runs never share the fixture).
    return fs::path(goctest::temp_fixture_dir(std::string("goc_media_") + tag)
                        .string() +
                    ".ini");
}

}  // namespace

GOC_TEST(display_modes_label_tags) {
    goc::game::DisplayModes d;
    // the whitelist seeds the list until a real display rebuilds it
    EXPECT_EQ(d.modes.size(), std::size(goc::game::DisplayModes::kWhitelist));
    EXPECT(d.modes.front() == std::make_pair(640, 480));
    EXPECT(d.modes.back() == std::make_pair(3840, 2160));
    // list modes print plain; anything else (a dragged window) is Custom
    EXPECT(d.label(1024, 768) == "1024x768");
    EXPECT(d.label(1000, 700) == "1000x700 (Custom)");
    // the display's native size is tagged before the list match
    d.desktop_w = 1920;
    d.desktop_h = 1080;
    EXPECT(d.label(1920, 1080) == "1920x1080 (Desktop)");
    // borderless fullscreen tags every size (the cycler is greyed there)
    d.fullscreen = true;
    EXPECT(d.label(1024, 768) == "1024x768 (Fullscreen)");
    EXPECT(d.label(1920, 1080) == "1920x1080 (Fullscreen)");
}

GOC_TEST(display_modes_restore_size_keys) {
    const fs::path ini = media_temp_ini("restore");
    std::error_code ec;
    fs::remove(ini, ec);
    goc::game::Settings s(ini);
    int w = 1024, h = 768;
    // nothing stored: the CLI/default size stands
    goc::game::DisplayModes::restore_size(s, false, w, h);
    EXPECT(w == 1024 && h == 768);
    // an imported retail DEFAULT_SCREENRES width maps to its tier pair
    s.set_int("DEFAULT_SCREENRES", 800);
    goc::game::DisplayModes::restore_size(s, false, w, h);
    EXPECT(w == 800 && h == 600);
    // the recode height key completes a modern size
    s.set_int("DEFAULT_SCREENRES", 1920);
    s.set_int("DEFAULT_SCREENRESH", 1200);
    goc::game::DisplayModes::restore_size(s, false, w, h);
    EXPECT(w == 1920 && h == 1200);
    // an explicit --width/--height wins (QA determinism)
    w = 640;
    h = 480;
    goc::game::DisplayModes::restore_size(s, true, w, h);
    EXPECT(w == 640 && h == 480);
    // below the 640x480 floor: ignored
    s.set_int("DEFAULT_SCREENRES", 600);
    s.set_int("DEFAULT_SCREENRESH", 400);
    goc::game::DisplayModes::restore_size(s, false, w, h);
    EXPECT(w == 640 && h == 480);
    fs::remove(ini, ec);
}

GOC_TEST(reel_player_reel_name) {
    using goc::game::ReelPlayer;
    EXPECT(ReelPlayer::reel_name("Video/CUT/INTRO.SMK") == "intro");
    EXPECT(ReelPlayer::reel_name("Video\\CUT\\become mayor.smk") ==
           "become mayor");
    EXPECT(ReelPlayer::reel_name("CREDITS") == "credits");
}

GOC_TEST(reel_player_prepare_missing_and_stock) {
    using goc::game::ReelPlayer;
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    // a missing reel: the quiet skip (not ok, named for the logs)
    auto miss = ReelPlayer::prepare(vfs, "Video/CUT/NO_SUCH_REEL.SMK");
    EXPECT(miss != nullptr);
    if (miss) {
        EXPECT(!miss->ok);
        EXPECT(miss->name == "no_such_reel");
    }
    if (!fs::exists(fs::path(GOC_GAME_ROOT) / "Video" / "CUT" / "EIDOS.SMK")) {
        std::printf("  (no install - skip)\n");
        return;
    }
    // the stock boot sting: opened, its whole soundtrack predecoded
    auto r = ReelPlayer::prepare(vfs, "Video/CUT/EIDOS.SMK");
    EXPECT(r != nullptr && r->ok);
    if (r && r->ok) {
        EXPECT(r->name == "eidos");
        EXPECT(r->track.valid());
        EXPECT(r->v.us_per_frame() > 0);
    }
}

GOC_TEST(soundtrack_disabled_start_is_inert) {
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    goc::game::Soundtrack st;
    st.start(vfs, false);   // no window / no device: nothing decodes
    EXPECT(!st.enabled());
    st.stop();
    st.stop();   // idempotent (the destructor runs it again)
}

// The window title (user decision 2026-11-06) is the product name alone: it
// takes no session input, so no scene, save or generated city can reach it.
GOC_TEST(display_modes_window_title_is_the_product_name) {
    EXPECT_EQ(goc::game::DisplayModes::window_title(), std::string("OpenGangsters"));
    EXPECT(goc::game::DisplayModes::window_title().find("Scene") == std::string::npos);
}
