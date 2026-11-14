// pins: game/session — the session lifecycle moved out of
// app.cpp's run(): the boot session, the scenario / generated-city builds,
// the menu start's pick dispatch and the in-session GOCS reload (the boot
// construction + snapshot, QA4).
#include <cstdio>
#include <filesystem>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

// One install-backed rig (the asset load is the expensive part: shared).
struct SessionRig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
};

SessionRig& rig() {
    static SessionRig r;
    static bool built = false;
    if (!built) {
        built = true;
        if (r.assets.load(r.vfs)) {
            r.cfg.game_root = GOC_GAME_ROOT;
            r.cfg.scene = "Scene1";
            const fs::path ini =
                fs::path(goctest::temp_fixture_dir("goc_session_rig").string() +
                         ".ini");
            std::error_code ec;
            fs::remove(ini, ec);
            r.settings = std::make_unique<goc::game::Settings>(ini);
            r.cmd = std::make_unique<goc::game::SimCommands>(r.world);
            r.ctx = std::make_unique<goc::game::AppContext>(
                goc::game::AppContext{r.cfg, r.vfs, r.assets, *r.settings,
                                      r.world, r.world, *r.cmd});
            r.session = std::make_unique<goc::game::Session>(*r.ctx);
            r.ok = true;
        }
    }
    return r;
}

}  // namespace

GOC_TEST(session_boot_and_scene_builds) {
    SessionRig& r = rig();
    if (!r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::Session& s = *r.session;
    // the --scene boot: Scene1 + the settings defaults (Normal AI)
    EXPECT(s.boot());
    EXPECT(s.scene_name == "Scene1");
    EXPECT(s.view != nullptr);
    // The session's street view starts with the cut-away master ON
    // (0x650EE0 map+0x2534 = 1); a scene (re)load resets a toggled-off view.
    EXPECT(s.view && s.view->cutaway());
    if (s.view) s.view->set_cutaway(false);
    EXPECT(s.maxx > s.minx && s.maxy > s.miny);
    EXPECT(r.world.grid() != nullptr);
    EXPECT_EQ(r.world.opponents_ai(), 0);   // A scenario keeps the byte at 0
    // an unreadable scene refuses without touching the live session
    EXPECT(!s.load_scene("NoSuchScene_goc"));
    EXPECT(s.scene_name == "Scene1");
    // the procedural New Game: the seed names the scene
    EXPECT(s.generate_scene(7, 1, 2, "L. Test"));
    EXPECT(s.scene_name == "New City #7");
    EXPECT(s.view && s.view->cutaway());   // Reset ON by the rebuild
    EXPECT(r.world.grid() != nullptr && r.world.grid()->width() == 40 &&
           r.world.grid()->height() == 32);
    EXPECT_EQ(r.world.opponents_ai(), 2);   // the band roll's own byte
}

GOC_TEST(session_start_pick_dispatch) {
    SessionRig& r = rig();
    if (!r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::Session& s = *r.session;
    // a seeded generated city replays itself ("play this city again")
    goc::game::Session::StartResult a = s.start_pick("new:11", 1, 1, "L. T");
    EXPECT(a.started && !a.gsv_loaded);
    EXPECT(a.restart_pick == "new:11");
    EXPECT(s.scene_name == "New City #11");
    // a scenario pick
    a = s.start_pick("Scene1", 1, 1, "L. T");
    EXPECT(a.started && !a.gsv_loaded && a.restart_pick == "Scene1");
    // a native GOCS save: the scene rebuilds, the snapshot + view apply,
    // the restart target is the UNDERLYING scene
    std::error_code ec;
    fs::create_directories("saves", ec);
    // (PID-suffixed: concurrent suite runs never share it)
    const std::string stem =
        goctest::temp_fixture_dir("goc_session_pick").filename().string() +
        ".gocsave";
    const std::string file = "saves/" + stem;
    goc::core::SaveView sv{123.0f, 456.0f, 1.5f, true};
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, file, &sv));
    a = s.start_pick("gocsave:" + stem, 1, 1, "L. T");
    EXPECT(a.started && a.gsv_loaded);
    EXPECT(a.gsv.present && a.gsv.x == 123.0f && a.gsv.y == 456.0f);
    EXPECT(a.restart_pick == "Scene1");
    fs::remove(file, ec);
    // a missing save file refuses (the LOAD FAILED path)
    a = s.start_pick("gocsave:" + stem, 1, 1, "L. T");
    EXPECT(!a.started && !a.gsv_loaded);
}

GOC_TEST(session_reload_from_save_rebuilds_then_applies) {
    SessionRig& r = rig();
    if (!r.ok) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::Session& s = *r.session;
    EXPECT(s.load_scene("Scene1"));
    const std::string file = goctest::temp_fixture("goc_session_reload");
    goc::core::SaveView sv0{1.0f, 2.0f, 1.0f, true};
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, file, &sv0));
    const std::uint32_t week0 = r.world.week();
    const std::uint64_t ticks0 = r.world.sim_ticks();
    // drift the live session on the scheduler clock
    r.world.scheduler().set_paused(false);
    for (int i = 0; i < 20 && r.world.sim_ticks() == ticks0; ++i)
        r.world.advance(0.25);
    EXPECT(r.world.sim_ticks() != ticks0);
    goc::core::SaveView sv;
    EXPECT(s.reload_from_save(file, sv));
    EXPECT(sv.present && sv.x == 1.0f && sv.y == 2.0f);
    EXPECT_EQ(r.world.week(), week0);
    // QA4- the reload REBUILDS the scene before the apply, so live
    // state outside the image cannot survive it — two reloads of the same
    // file from differently drifted sessions write identical save sections.
    // (Except the header span's absolute scheduler tick counter: the loader
    // remaps the mid-week progress onto the live monotonic clock by design,
    // so that one counter keeps counting across loads.)
    const auto sections_after_reload = [&](int drift_steps) {
        r.world.scheduler().set_paused(false);
        for (int i = 0; i < drift_steps; ++i) r.world.advance(0.25);
        goc::core::SaveView v;
        EXPECT(s.reload_from_save(file, v));
        return goc::core::debug_save_section_hashes(r.world);
    };
    const auto ha = sections_after_reload(4);
    std::vector<std::int64_t> cash_a;
    for (const auto& g : r.world.gangs()) cash_a.push_back(g.cash);
    const auto hb = sections_after_reload(40);
    std::vector<std::int64_t> cash_b;
    for (const auto& g : r.world.gangs()) cash_b.push_back(g.cash);
    EXPECT(!ha.empty() && ha.size() == hb.size());
    for (std::size_t k = 0; k < ha.size() && k < hb.size(); ++k) {
        if (ha[k].first == "hdr_meta") continue;
        if (ha[k].second != hb[k].second)
            std::printf("  section %s differs after reload\n",
                        ha[k].first.c_str());
        EXPECT(ha[k].second == hb[k].second);
    }
    EXPECT(cash_a == cash_b);
    // `rebuilt` reports the teardown (the app resets its session
    // UI exactly then): a good file rebuilds...
    bool rebuilt = false;
    goc::core::SaveView sv1;
    EXPECT(s.reload_from_save(file, sv1, &rebuilt));
    EXPECT(rebuilt);
    // ...a save of a different scene refuses before any teardown
    EXPECT(s.generate_scene(7, 1, 1, "L. Test"));
    goc::core::SaveView sv2;
    rebuilt = true;
    EXPECT(!s.reload_from_save(file, sv2, &rebuilt));
    EXPECT(!rebuilt);
    EXPECT(s.scene_name == "New City #7");
    // ...and so does a missing file
    rebuilt = true;
    EXPECT(!s.reload_from_save(file + ".missing", sv2, &rebuilt));
    EXPECT(!rebuilt);
    std::error_code ec;
    fs::remove(file, ec);
}
