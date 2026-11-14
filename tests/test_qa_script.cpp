// pins: game/qa_script — the --qa-script parser and the
// one-step-per-frame executor moved out of app.cpp's run(), driven here with
// fake QaHooks; the three sim-writing evidence ops (simorder, its bomb
// stock, simworks) go through SimCommands' QA verbs on the stock Scene1
// world (no raw subsystem handle).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/qa_script.h"
#include "game/sim_commands.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::QaHooks;
using goc::game::QaScript;
using goc::game::QaStep;

namespace {

std::optional<goc::core::World> qa_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// One frame of the app's loop: a fresh input, the step (when due), the
// latches.
struct QaRig {
    QaScript qa;
    QaHooks hooks;
    goc::present::Camera cam;
    bool running = true;
    goc::platform::InputFrame frame(const goc::core::World& w) {
        goc::platform::InputFrame in;
        if (qa.pending()) {
            QaScript::Frame f{in, cam, 640, 480, w, running};
            qa.step(f, hooks);
        }
        qa.apply_latches(in);
        return in;
    }
};

}  // namespace

GOC_TEST(qa_script_parse_grammar) {
    std::istringstream in(
        "# comment\n"
        "\n"
        "wait 3\n"
        "click 10 20\n"
        "shot a.png\n"
        "move 1 2\n"
        "down 3 4\n"
        "up\n"
        "quit\n"
        "waitweek 5\n"
        "type hello_world\n"
        "key f5\n"
        "holdplaque\n"
        "rclick\n"
        "rclick 7 8\n"
        "wheel -2\n"
        "pan 5 -6\n"
        "dumpblock 3 4\n"
        "camunit\n"
        "clickent rival\n"
        "stall 50\n"
        "simorder goto 11 12\n"
        "clickcell -1 -1\n"
        "clickbiz centre\n"
        "simworks 13 14\n"
        "clickmap 15 16\n"
        "bogus 1 2\n");
    const std::vector<QaStep> s = goc::game::parse_qa_script(in);
    EXPECT_EQ(s.size(), static_cast<std::size_t>(24));
    if (s.size() != 24) return;
    EXPECT(s[0].kind == QaStep::Wait && s[0].a == 3);
    EXPECT(s[1].kind == QaStep::Click && s[1].a == 10 && s[1].b == 20);
    EXPECT(s[2].kind == QaStep::Shot && s[2].path == "a.png");
    EXPECT(s[3].kind == QaStep::Move && s[3].a == 1 && s[3].b == 2);
    EXPECT(s[4].kind == QaStep::Down && s[4].a == 3 && s[4].b == 4);
    EXPECT(s[5].kind == QaStep::Up);
    EXPECT(s[6].kind == QaStep::Quit);
    EXPECT(s[7].kind == QaStep::WaitWeek && s[7].a == 5);
    EXPECT(s[8].kind == QaStep::Type && s[8].path == "hello_world");
    EXPECT(s[9].kind == QaStep::Key && s[9].path == "f5");
    EXPECT(s[10].kind == QaStep::HoldPlaque);
    // the bare rclick keeps a = b = 0 (the coordinate-less disarm)
    EXPECT(s[11].kind == QaStep::RClick && s[11].a == 0 && s[11].b == 0);
    EXPECT(s[12].kind == QaStep::RClick && s[12].a == 7 && s[12].b == 8);
    EXPECT(s[13].kind == QaStep::Wheel && s[13].a == -2);
    EXPECT(s[14].kind == QaStep::Pan && s[14].a == 5 && s[14].b == -6);
    EXPECT(s[15].kind == QaStep::DumpBlock && s[15].a == 3 && s[15].b == 4);
    EXPECT(s[16].kind == QaStep::CamUnit);
    EXPECT(s[17].kind == QaStep::ClickEnt && s[17].path == "rival");
    EXPECT(s[18].kind == QaStep::Stall && s[18].a == 50);
    EXPECT(s[19].kind == QaStep::SimOrder && s[19].path == "goto" &&
           s[19].a == 11 && s[19].b == 12);
    EXPECT(s[20].kind == QaStep::ClickCell && s[20].a == -1 &&
           s[20].b == -1);
    EXPECT(s[21].kind == QaStep::ClickBiz && s[21].path == "centre");
    EXPECT(s[22].kind == QaStep::SimWorks && s[22].a == 13 && s[22].b == 14);
    EXPECT(s[23].kind == QaStep::ClickMap && s[23].a == 15 && s[23].b == 16);
    // the unknown op was skipped; the last parsed step is clickmap
}

GOC_TEST(qa_script_executor_input_ops) {
    const goc::core::World w;   // no scene: the input ops need none
    QaRig rig;
    std::istringstream in(
        "move 10 20\nclick 30 40\nwait 2\nkey f5\ntype a_b\nholdplaque\n"
        "down 5 6\nup\nrclick 7 8\nwheel 2\npan 3 4\nshot x.png\nquit\n");
    rig.qa.set_steps(goc::game::parse_qa_script(in));
    // move: the cursor latches and holds on later frames
    goc::platform::InputFrame f = rig.frame(w);
    EXPECT(f.mouse_x == 10.0f && f.mouse_y == 20.0f && !f.clicked);
    // click: a press at the point, the latch follows it
    f = rig.frame(w);
    EXPECT(f.clicked && f.click_x == 30.0f && f.click_y == 40.0f);
    EXPECT(f.mouse_x == 30.0f && f.mouse_y == 40.0f);
    // wait 2 = two frames of nothing (the cursor still held)
    f = rig.frame(w);
    EXPECT(!f.clicked && f.mouse_x == 30.0f);
    f = rig.frame(w);
    EXPECT(!f.clicked);
    f = rig.frame(w);
    EXPECT(!f.keys.empty() && f.keys.back() == goc::platform::Key::F5);   // key f5
    f = rig.frame(w);
    EXPECT(f.text == "a b");   // '_' = space
    EXPECT(!rig.qa.hold_plaque());
    rig.frame(w);
    EXPECT(rig.qa.hold_plaque());
    // down holds LMB across frames until up
    f = rig.frame(w);
    EXPECT(f.clicked && f.lmb_down && f.click_x == 5.0f);
    f = rig.frame(w);   // up: the release edge
    EXPECT(!f.lmb_down);
    f = rig.frame(w);
    EXPECT(f.right_clicked && f.click_x == 7.0f && f.click_y == 8.0f);
    f = rig.frame(w);
    EXPECT(std::fabs(f.zoom_mul - 1.21f) < 1e-4f);   // 1.1^2
    f = rig.frame(w);
    EXPECT(f.pan_x == 3.0f && f.pan_y == 4.0f);
    // shot: held until the present tail takes it
    rig.frame(w);
    EXPECT(rig.qa.shot_path() == "x.png");
    EXPECT(!rig.qa.pending());
    rig.frame(w);
    EXPECT(rig.qa.shot_path() == "x.png" && rig.running);
    rig.qa.take_shot();
    EXPECT(rig.qa.pending());
    rig.frame(w);   // quit
    EXPECT(!rig.running);
    EXPECT(rig.qa.finished());
}

GOC_TEST(qa_script_clickmap_needs_the_book_map) {
    const goc::core::World w;
    QaRig rig;
    bool map_up = false;
    rig.hooks.book_map_point = [&](int fc, int fr, float& x, float& y) {
        if (!map_up) return false;
        x = static_cast<float>(fc) * 2.0f;
        y = static_cast<float>(fr) * 3.0f;
        return true;
    };
    std::istringstream in("clickmap 10 20\nclickmap 10 20\nclickmap -1 -1\n");
    rig.qa.set_steps(goc::game::parse_qa_script(in));
    goc::platform::InputFrame f = rig.frame(w);
    EXPECT(!f.clicked);   // "book map not up": no click
    map_up = true;
    f = rig.frame(w);
    EXPECT(f.clicked && f.click_x == 20.0f && f.click_y == 60.0f);
    // "-1 -1" = the last target (clickmap latched 10,20)
    f = rig.frame(w);
    EXPECT(f.clicked && f.click_x == 20.0f && f.click_y == 60.0f);
}

GOC_TEST(qa_script_sim_verbs_route_through_simcommands) {
    auto w = qa_scene1();
    if (!w) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::SimCommands cmd(*w);
    std::vector<goc::game::CmdId> fired;
    cmd.set_post_hook([&](goc::game::CmdId id, const goc::game::CmdResult&) {
        fired.push_back(id);
    });
    // the popup unit: the first live human-gang person
    const int hg = goc::game::human_gang_idx(*w);
    EXPECT(hg >= 0);
    std::size_t unit = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == hg) {
            unit = i;
            break;
        }
    EXPECT(unit != SIZE_MAX);
    // a business master for simworks
    int bc = -1, br = -1;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.works_state == 0) {
            bc = c.fine_col;
            br = c.fine_row;
            break;
        }
    EXPECT(bc >= 0);
    QaRig rig;
    rig.hooks.popup_unit = [&]() { return unit; };
    rig.hooks.cmd = &cmd;
    std::ostringstream script;
    script << "simorder goto 60 61\nsimworks " << bc << " " << br
           << "\nsimworks -1 -1\n";
    std::istringstream in(script.str());
    rig.qa.set_steps(goc::game::parse_qa_script(in));
    // simorder: the scripted LIVE issue (no planning routing)
    rig.frame(*w);
    const goc::core::OrderQueue* q = w->orders().queue(unit);
    EXPECT(q != nullptr && q->current() != nullptr);
    if (q && q->current()) {
        EXPECT(q->current()->kind == goc::core::OrderKind::GoTo);
        EXPECT(q->current()->dest_col == 60 && q->current()->dest_row == 61);
    }
    // simworks: state-4 new construction for 3 weeks on the master
    rig.frame(*w);
    const goc::core::Cell* wc = w->grid()->at(static_cast<std::uint32_t>(bc),
                                              static_cast<std::uint32_t>(br));
    EXPECT(wc != nullptr && wc->works_state == 4 && wc->works_weeks == 3);
    // "-1 -1" with no clickcell/clickbiz target yet: no cell, no command
    rig.frame(*w);
    EXPECT_EQ(fired.size(), static_cast<std::size_t>(2));
    if (fired.size() == 2) {
        EXPECT(fired[0] == goc::game::CmdId::QaIssueOrderNow);
        EXPECT(fired[1] == goc::game::CmdId::QaPlantWorks);
        // the app's post-command hook skips them (no roster/map refresh)
        EXPECT(goc::game::is_qa_command(fired[0]));
        EXPECT(goc::game::is_qa_command(fired[1]));
    }
    EXPECT(!goc::game::is_qa_command(goc::game::CmdId::IssueOrder));
}
