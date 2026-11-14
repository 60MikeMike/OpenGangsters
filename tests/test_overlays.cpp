// pins: the street view's floating windows moved out of
// app.cpp's run() as Screens — the telegram reader + its two toasts
// (game/ui/msg_reader), the week-ended interstitial, the planning plaque and
// the tooltip chip (game/ui/street_overlays), the clock (game/ui/
// clock_window) and the watch windows (game/ui/watch_windows). The inline
// behaviour each module carries over is pinned here with a recording cue
// sink; the pixels are pinned by the golden harness + the lane's A/B legs.
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/app_context.h"
#include "game/frame_context.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/clock_window.h"
#include "game/ui/msg_reader.h"
#include "game/ui/street_overlays.h"
#include "game/ui/ui_cues.h"
#include "game/ui/watch_windows.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "platform/vfs/vfs.h"
#include "present/camera/camera.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::game::FrameContext;
using goc::game::Selection;
using goc::game::ui::UiCue;

namespace {

struct CueLog final : goc::game::ui::UiCues {
    std::vector<std::pair<UiCue, float>> rows;
    void play(UiCue c) override { rows.emplace_back(c, 0.0f); }
};

// One rig: a default World (no scene), the commands over it, and the
// install's asset set when present (fonts / clock banks; empty otherwise).
struct Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    bool assets_ok = false;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    goc::game::SimCommands cmd{world};
    std::unique_ptr<goc::game::AppContext> ctx;
    CueLog cues;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;

    explicit Rig(bool load_assets) {
        if (load_assets) assets_ok = assets.load(vfs);
        const fs::path ini = fs::path(
            goctest::temp_fixture_dir("goc_overlays_rig").string() + ".ini");
        std::error_code ec;
        fs::remove(ini, ec);
        settings = std::make_unique<goc::game::Settings>(ini);
        ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
            cfg, vfs, assets, *settings, world, world, cmd});
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    FrameContext frame(int S = 1) { return FrameContext{fb, cam, S, sel}; }
};

Rig& asset_rig() {
    static Rig r(true);
    return r;
}

}  // namespace

// 0x481C20: an insert flags the category unread, arms the category's 5 s
// blink deadline (re-pinned from the retired arrival toast), rings the telegram cue (unless quiet) and slams the clock to
// speed 1 outside autoplay; the 11th record of a category evicts its
// oldest.
GOC_TEST(overlays_reader_insert_toast_slam_and_eviction) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    r.cmd.set_speed({3});
    EXPECT_EQ(r.world.scheduler().speed_level(), 3);
    reader.enqueue(1, "Shots fired", "body", 4, 5);
    auto& in = reader.inbox;
    EXPECT_EQ(in.msgs.size(), std::size_t{1});
    EXPECT(in.unread[0] && !in.unread[1]);
    EXPECT(in.deadline_ms[0] == in.clock_ms + 5000.0);
    EXPECT(in.msgs[0].cell_c == 4 && in.msgs[0].cell_r == 5);
    EXPECT_EQ(r.world.scheduler().speed_level(), 0);   // the 0x74E470 slam
    EXPECT(r.cues.rows.size() == 1 &&
           r.cues.rows[0].first == UiCue::Message);
    reader.enqueue(4, "Business", "b", -1, -1, /*quiet*/ true);
    EXPECT_EQ(r.cues.rows.size(), std::size_t{1});      // quiet: no cue
    for (int i = 0; i < 10; ++i)
        reader.enqueue(2, "V" + std::to_string(i), "b", -1, -1, true);
    // 11 violence inserts: the category holds 10, the oldest ("Shots
    // fired", id 1) is gone, the business record stays.
    int violence = 0;
    for (const auto& m : in.msgs)
        if (goc::game::ui::msg_category(m.type) == 0) ++violence;
    EXPECT_EQ(violence, 10);
    EXPECT(in.msgs.front().title == "Business");
    EXPECT_EQ(goc::game::ui::msg_category(8), 2);
    EXPECT_EQ(goc::game::ui::msg_category(11), 3);
}

// The Message Override (this[144]) and a muted category store the record
// and flag it unread but fire no cue / slam — the blink deadline is armed
// BEFORE the mute test (0x481C20), so a muted category blinks.
GOC_TEST(overlays_reader_override_and_filters_silence_arrivals) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    r.cmd.set_speed({2});
    reader.inbox.mute_all = true;
    reader.enqueue(8, "Raid", "b");
    EXPECT(reader.inbox.unread[2] && reader.inbox.deadline_ms[2] == 5000.0);
    EXPECT(r.cues.rows.empty());
    EXPECT_EQ(r.world.scheduler().speed_level(), 2);
    reader.inbox.mute_all = false;
    reader.inbox.filter[1] = true;
    reader.enqueue(5, "Deal", "b");
    EXPECT(reader.inbox.deadline_ms[1] == 5000.0 && r.cues.rows.empty());
    // Autoplay keeps the fast-forward held (no slam), the cue still rings.
    r.cfg.autoplay = true;
    reader.enqueue(9, "Civic", "b");
    EXPECT(reader.inbox.deadline_ms[3] == 5000.0 && r.cues.rows.size() == 1);
    EXPECT_EQ(r.world.scheduler().speed_level(), 2);
}

// (0x69BF60, 0x69C0F0): the reader shows ONE category, in arrival order;
// nav walks that list; a mute (0x482B80) silences arrivals but hides nothing.
GOC_TEST(overlays_reader_nav_walks_the_shown_category) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    reader.inbox.mute_all = true;   // no toasts / cues for the setup
    for (const int t : {0, 4, 1, 5, 2})   // V B V B V
        reader.enqueue(static_cast<std::uint8_t>(t), "m", "b");
    reader.inbox.shown_cat = 0;
    reader.inbox.cur = 0;
    EXPECT(reader.shown_count() == 3 && reader.shown_pos() == 1);
    reader.nav(1);
    EXPECT_EQ(reader.inbox.cur, 2);
    reader.nav(2);
    EXPECT_EQ(reader.inbox.cur, 4);
    EXPECT_EQ(reader.shown_pos(), 3);
    reader.nav(-1);
    EXPECT_EQ(reader.inbox.cur, 2);
    reader.nav(-2);
    EXPECT_EQ(reader.inbox.cur, 0);
    reader.inbox.filter[0] = true;   // a mute does not hide: same list
    EXPECT_EQ(reader.shown_count(), 3);
    reader.inbox.filter[0] = false;
    // 0x69C370: losing the current record falls back to the list's first
    // (the inbox after the delete: B V B V).
    reader.remove_at(0);
    EXPECT_EQ(reader.inbox.cur, 1);
    // F5-F8 (0x482770) open the reader on a category's newest
    // message.
    reader.inbox.cur = -1;
    reader.open_on_category(1);   // business: newest = idx 2
    EXPECT(reader.inbox.open && reader.inbox.cur == 2 &&
           reader.inbox.shown_cat == 1);
    reader.open_on_category(0);   // violence: newest = idx 3
    EXPECT_EQ(reader.inbox.cur, 3);
    reader.open_on_category(3);   // civic: none -> "0 / 0", still open
    EXPECT(reader.inbox.open && reader.inbox.cur == -1 &&
           reader.shown_pos() == 0 && reader.shown_count() == 0);
    // Ctrl+F5-F8 (0x482960): no anchored message -> nothing to centre on.
    int cc = 0, cr = 0;
    EXPECT(!reader.latest_anchor(0, cc, cr));
    reader.inbox.msgs[1].cell_c = 7;
    reader.inbox.msgs[1].cell_r = 9;
    EXPECT(reader.latest_anchor(0, cc, cr) && cc == 7 && cr == 9);
}

// (0x69BF60 / 0x69C3F0 / 0x69C5A0): the bar's state bytes.
GOC_TEST(overlays_reader_bar_states_ui26) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    using namespace goc::game::ui;
    const auto st = [&](int i) { return reader.bar_state(kRdNavId0 + i); };
    for (int i = 0; i < 6; ++i) EXPECT_EQ(st(i), 2);   // empty: all disabled
    reader.inbox.mute_all = true;
    reader.enqueue(0, "a", "b");
    reader.enqueue(0, "c", "d", 3, 4);
    reader.enqueue(0, "e", "f");
    reader.open_on_category(0);
    EXPECT_EQ(reader.inbox.cur, 2);
    EXPECT(st(0) == 0 && st(1) == 0 && st(2) == 2 && st(3) == 2);
    EXPECT(st(4) == 2 && st(5) == 0);   // no map position: eye disabled
    reader.nav(-1);
    EXPECT(st(0) == 0 && st(1) == 0 && st(2) == 0 && st(3) == 0);
    EXPECT_EQ(st(4), 0);                // on the map: eye enabled
    reader.nav(-2);
    EXPECT(st(0) == 2 && st(1) == 2 && st(2) == 0 && st(3) == 0);
}

// ((b), 0x6A3380): the reader wrap strips the 0x02 ink
// escapes and draws each line in the ink current at its flush — the seen
// name on its own line in the gang ink, the tail in pal 1.
GOC_TEST(overlays_reader_ink_spans_ui5b) {
    Rig& r = asset_rig();
    if (!r.assets_ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    std::vector<int> inks;
    const auto lines = reader.wrap_to_width(
        "Message: I've just seen \n\x02\xBC\"Al\" Capone\n\x02\x01 moving "
        "round here!",
        2000, 1.0f, &inks);
    EXPECT_EQ(lines.size(), std::size_t{3});
    EXPECT_EQ(inks.size(), lines.size());
    if (lines.size() == 3 && inks.size() == 3) {
        EXPECT(lines[1] == "\"Al\" Capone");
        EXPECT(inks[0] == -1 && inks[1] == 188 && inks[2] == 1);
        EXPECT(lines[2] == "moving round here!" ||
               lines[2] == " moving round here!");
    }
}

// + (.2, 0x69AE90, 0x735820): the 10 strip slots
// 100-109 sit under the title bar at 24-px steps; 408-411 = 24-px slots of the
// fr1 nav plate from x 0, 412 eye at w - 48, 413 bin at w - 24, all on the
// 24-px band below the body.
GOC_TEST(overlays_reader_message_buttons_bar_regrade48) {
    using namespace goc::game::ui;
    for (int i = 0; i < 6; ++i) {
        const WidgetRect r = reader_control_rect(kRdNavId0 + i, 1);
        const int x = i < 4 ? 24 * i : kRdW - 48 + 24 * (i - 4);
        EXPECT(r.x == 4 + x && r.y == 21 + 24 + 91 && r.w == 24 && r.h == 24);
    }
    for (int i = 0; i < 10; ++i) {
        const WidgetRect r = reader_control_rect(kRdFilterId0 + i, 1);
        EXPECT(r.x == 4 + 24 * i && r.y == 21 && r.w == 24 && r.h == 24);
    }
    // 0x482770 asks for 240x115, 0x69AB50 takes the strip off the body.
    EXPECT_EQ(reader_client_h(kRdBodyH0), 139);
}

// The reader's window routing: the chrome title (move 11) and close box
// (arrow 8), the control list (arrow 8, the actions), the body
// swallowing the press, and nothing outside.
GOC_TEST(overlays_reader_window_hit_and_click) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    FrameContext fc = r.frame(1);
    auto& in = reader.inbox;
    in.open = true;
    in.x = 100.0f;
    in.y = 50.0f;
    reader.layout(fc);
    using namespace goc::game::ui;
    EXPECT_EQ(reader.hit(fc, 150.0f, 60.0f), 11);    // title drag
    EXPECT_EQ(reader.hit(fc, 110.0f, 60.0f), 8);     // close box
    EXPECT_EQ(reader.hit(fc, 150.0f, 150.0f), 10);   // client
    EXPECT_EQ(reader.hit(fc, 99.0f, 60.0f), -1);     // outside
    const WidgetRect f0 = reader_control_rect(kRdFilterId0, 1);
    EXPECT_EQ(reader.hit(fc, 100.0f + f0.x + 1, 50.0f + f0.y + 1), 8);
    EXPECT(reader.click(fc, 100.0f + f0.x + 1, 50.0f + f0.y + 1));
    EXPECT(in.filter[0]);
    EXPECT(r.cues.rows.back().first == UiCue::Click);
    // Empty inbox: the bar is disabled (no latch, no cue) but still swallows.
    const std::size_t cues0 = r.cues.rows.size();
    const WidgetRect n0 = reader_control_rect(kRdNavId0, 1);
    EXPECT(reader.click(fc, 100.0f + n0.x + 1, 50.0f + n0.y + 1));
    EXPECT_EQ(r.cues.rows.size(), cues0);
    EXPECT_EQ(in.latch, 0);
    // The eye centres the frame's camera on the message's cell, on the release
    // over the button (0x69B4B0).
    in.mute_all = true;
    reader.enqueue(0, "Here", "b", 10, 12);
    in.cur = 0;
    const WidgetRect go = reader_control_rect(kRdNavId0 + 4, 1);
    const float gx = 100.0f + go.x + 1, gy = 50.0f + go.y + 1;
    // RE-PINNED the camera lands on the cell's diamond centre,
    // IsoView::cell_centre_view (retail 0x7380D0); it was
    // cell_to_iso + (48, 16), 48 px left of and 65 px below it.
    float sx = 0.0f, sy = 0.0f;
    goc::present::IsoView::cell_centre_view(10, 12, sx, sy);
    const float cam0x = r.cam.x();
    EXPECT(reader.click(fc, gx, gy));
    EXPECT_EQ(in.latch, kRdNavId0 + 4);
    EXPECT_EQ(reader.bar_state(kRdNavId0 + 4), 1);
    EXPECT(r.cam.x() == cam0x);                 // not on the press
    reader.follow_drag(true, gx, gy);           // still held
    EXPECT_EQ(in.latch, kRdNavId0 + 4);
    reader.follow_drag(false, gx, gy);          // released over it
    EXPECT_EQ(in.latch, 0);
    EXPECT(r.cam.x() == sx && r.cam.y() == sy);
    // A release elsewhere drops the latch and does nothing.
    const WidgetRect del = reader_control_rect(kRdNavId0 + 5, 1);
    const float dx = 100.0f + del.x + 1, dy = 50.0f + del.y + 1;
    EXPECT(reader.click(fc, dx, dy));
    reader.follow_drag(false, 5.0f, 5.0f);
    EXPECT(in.latch == 0 && in.msgs.size() == 1);
    // The bin clears the record.
    EXPECT(reader.click(fc, dx, dy));
    reader.follow_drag(false, dx, dy);
    EXPECT(in.msgs.empty() && in.cur == -1);
    // The close box closes; the title arms the 4-px quantised drag.
    EXPECT(reader.click(fc, 150.0f, 60.0f) && in.dragging);
    reader.follow_drag(true, 203.0f, 70.0f);
    EXPECT(in.x == static_cast<float>(static_cast<int>(203.0f - 50.0f) & ~3));
    reader.follow_drag(false, 0.0f, 0.0f);
    EXPECT(!in.dragging);
    in.x = 100.0f;
    in.y = 50.0f;
    EXPECT(reader.click(fc, 110.0f, 60.0f) && !in.open);
    EXPECT(!reader.click(fc, 110.0f, 60.0f));   // closed: falls through
}

// (0x69CB20): the bin shows the next record of the list, else the
// previous; (0x69C5A0) the body grows to the wrapped text and a body above the
// first layout's height follows it down.
GOC_TEST(overlays_reader_clear_next_else_prev_ui26) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    FrameContext fc = r.frame(1);
    using namespace goc::game::ui;
    auto& in = reader.inbox;
    in.mute_all = true;
    for (const int t : {0, 4, 1, 5, 2})   // V B V B V
        reader.enqueue(static_cast<std::uint8_t>(t), "m", "b");
    reader.open_on_category(0);
    in.x = 100.0f;
    in.y = 50.0f;
    reader.layout(fc);
    const WidgetRect del = reader_control_rect(kRdNavId0 + 5, 1);
    const float dx = 100.0f + del.x + 1, dy = 50.0f + del.y + 1;
    const auto press_bin = [&] {
        reader.click(fc, dx, dy);
        reader.follow_drag(false, dx, dy);
    };
    in.cur = 2;      // the middle V
    press_bin();     // V B B V: next V is idx 3
    EXPECT_EQ(in.cur, 3);
    press_bin();     // V B B: no next: prev V
    EXPECT_EQ(in.cur, 0);
    press_bin();     // B B: none in this list
    EXPECT_EQ(in.cur, -1);
    EXPECT_EQ(in.msgs.size(), std::size_t{2});
}

// (0x482800): the message strip faces — a category
// blinks lit (fr 49+i) on the 1 s phase while its 5 s deadline runs (even
// when muted, which otherwise shows the red cross 57+i); slot 4 = the
// telegram fr53 / Override cross fr61. The strip's slots 408-412 sit at
// fb_w - 132.
GOC_TEST(overlays_message_strip_blink_ui5a) {
    Rig r(false);
    goc::game::ui::MsgReader reader(*r.ctx, r.cues);
    auto& in = reader.inbox;
    in.mute_all = true;   // no cue / slam for the setup
    EXPECT_EQ(reader.strip_face(0), -1);
    EXPECT_EQ(reader.strip_face(4), 61);
    in.mute_all = false;
    EXPECT_EQ(reader.strip_face(4), 53);
    in.filter[1] = true;
    EXPECT_EQ(reader.strip_face(1), 58);
    reader.enqueue(4, "Deal", "b");   // category 1, muted: still arms
    int lit = 0, unlit = 0;
    for (int ms = 0; ms < 5000; ms += 100) {
        reader.tick(0.1);
        const int f = reader.strip_face(1);
        if (f == 50) ++lit;
        else if (f == 58) ++unlit;
    }
    EXPECT(lit >= 15 && unlit >= 15);   // alternates at 1 Hz over 5 s
    for (int k = 0; k < 30; ++k) reader.tick(0.1);   // deadline passed
    EXPECT_EQ(reader.strip_face(1), 58);
    using goc::game::ui::WorldStripWindow;
    // Client right - 132 (0x7073D0), on the strip's row.
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 664.0f, 30.0f), 408);
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 664.0f + 24 * 4, 30.0f), 412);
    EXPECT_EQ(WorldStripWindow::slot_at(2, 1280, 1280.0f - 272, 60.0f), 408);
}

// The type-18 interstitial: inactive -> transparent; the OK widget (408)
// arms the advance; the not-movable title denies (9); the body swallows.
GOC_TEST(overlays_week_end_window_routing) {
    Rig r(false);
    goc::game::ui::WeekEndWindow we(r.assets);
    FrameContext fc = r.frame(1);
    we.layout(fc);
    const goc::game::ui::WidgetRect ok =
        goc::game::ui::WeekEndWindow::ok_rect(r.fb, 1);
    const float okx = static_cast<float>(ok.x + 2);
    const float oky = static_cast<float>(ok.y + 2);
    EXPECT_EQ(we.hit(fc, okx, oky), -1);
    EXPECT(!we.click(fc, okx, oky));
    we.state.active = true;
    int ox, oy;
    goc::game::ui::WeekEndWindow::origin(r.fb, 1, ox, oy);
    EXPECT(ox == (1024 - 248) / 2 && oy == (768 - 103) / 2 - 60);
    EXPECT_EQ(we.hit(fc, okx, oky), 8);
    EXPECT_EQ(we.hit(fc, ox + 60.0f, oy + 5.0f), 9);    // title: deny
    EXPECT_EQ(we.hit(fc, ox + 10.0f, oy + 5.0f), 8);    // close box
    EXPECT_EQ(we.hit(fc, ox + 20.0f, oy + 40.0f), 10);  // client
    EXPECT(we.click(fc, ox + 20.0f, oy + 40.0f) && !we.state.ok);
    EXPECT(we.click(fc, okx, oky) && we.state.ok);
    EXPECT(!we.click(fc, ox - 1.0f, oy + 40.0f));
}

// (0x43DE20): the interstitial advances into the book
// on OK 408 / RETURN / the attract auto-advance and on nothing else; ESC is
// not one of its exits (the old Esc skip-to-street is gone).
GOC_TEST(regrade1_week_end_exits_only_into_the_book) {
    using goc::game::ui::WeekEndInput;
    using goc::game::ui::week_end_advances;
    WeekEndInput in;
    EXPECT(!week_end_advances(in));
    in.escape = true;
    EXPECT(!week_end_advances(in));
    WeekEndInput ok;
    ok.ok = true;
    EXPECT(week_end_advances(ok));
    WeekEndInput ret;
    ret.return_key = true;
    EXPECT(week_end_advances(ret));
    WeekEndInput att;
    att.attract_due = true;
    EXPECT(week_end_advances(att));
}

// The planning plaque hides (and routes nothing) outside the planning halt;
// its hotspot geometry is the retired planning_btn_rect arithmetic.
GOC_TEST(overlays_planning_plaque_gate_and_hotspot) {
    Rig& r = asset_rig();
    if (!r.assets_ok) { std::printf("  (no install - skip)\n"); return; }
    bool book_open = false;
    goc::game::ui::WeekEnd we;
    int begun = 0;
    goc::game::ui::PlanningPlaque p(r.world, r.assets, book_open, we,
                                    [&] { ++begun; });
    FrameContext fc = r.frame(1);
    p.layout(fc);
    const goc::game::SprFont* f = &*r.assets.ui_font;
    const int wpre = f->text_width(goc::game::ui::PlanningPlaque::kPre);
    const int wbtn = f->text_width(goc::game::ui::PlanningPlaque::kBtn);
    const int lh = f->line_height() + 2;
    const goc::game::ui::WidgetRect b = p.button_rect(r.fb);
    EXPECT_EQ(b.x, (1024 - (wpre + wbtn)) / 2 + wpre - 6);
    EXPECT(b.y == goc::game::ui::PlanningPlaque::kTop + lh + 12 - 4 && b.w == wbtn + 12 &&
           b.h == lh + 8);
    EXPECT(!r.world.planning());
    EXPECT_EQ(p.hit(fc, b.x + 2.0f, b.y + 2.0f), -1);
    EXPECT(!p.click(fc, b.x + 2.0f, b.y + 2.0f));
    EXPECT_EQ(begun, 0);
}

// The clock (install banks): the berth anchors on the first draw; the lugs
// step the speed through SimCommands with the press latch + cue; the face
// silhouette starts the drag; a miss falls through.
GOC_TEST(overlays_clock_lugs_and_drag) {
    Rig& r = asset_rig();
    if (!r.assets_ok || !r.assets.clock_btns || r.assets.clock_btns->size() < 10) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::ui::ClockWindow clock(r.world, r.assets, r.cmd, r.cues);
    FrameContext fc = r.frame(1);
    EXPECT(!clock.click(fc, 500.0f, 500.0f));   // unplaced
    clock.draw(fc);
    EXPECT(clock.state.x >= 0.0f && clock.state.anchored_w == 1024);
    // A point inside a ClockButtons frame's mask, in window px.
    const auto opaque = [&](std::size_t fr, float& mx, float& my) {
        const goc::assets::Sprite& s = (*r.assets.clock_btns)[fr];
        for (int gy = 0; gy < s.h; ++gy)
            for (int gx = 0; gx < s.w; ++gx)
                if (s.pixels[static_cast<std::size_t>(gy) * s.w + gx].a != 0) {
                    mx = clock.state.x + (s.hotspot_x + gx) * 1.0f + 0.5f;
                    my = clock.state.y + (s.hotspot_y + gy) * 1.0f + 0.5f;
                    return true;
                }
        return false;
    };
    float mx = 0.0f, my = 0.0f;
    r.cmd.set_speed({2});
    const std::size_t cues0 = r.cues.rows.size();
    if (opaque(3, mx, my) && !clock.mask_hit(0, mx, my)) {
        EXPECT(clock.click(fc, mx, my));
        EXPECT(r.world.scheduler().speed_level() == 3 &&
               clock.state.pressed_lug == 2);
        EXPECT(r.cues.rows.size() == cues0 + 1);
    }
    if (opaque(0, mx, my)) {
        EXPECT(clock.click(fc, mx, my));
        EXPECT(r.world.scheduler().speed_level() == 2 &&
               clock.state.pressed_lug == 1);
    }
    if (opaque(9, mx, my) && !clock.mask_hit(0, mx, my) &&
        !clock.mask_hit(3, mx, my)) {
        EXPECT(clock.click(fc, mx, my) && clock.state.dragging);
        EXPECT(clock.state.drag_dx == mx - clock.state.x);
    }
    EXPECT(!clock.click(fc, 2.0f, 2.0f));
}

// S8 (0x74DF90): the face follows the speed byte. Below 10 retail draws
// fr 48 and the hand; at 10 (recode level 4) it draws fr 49 and no hand. fr 49 is
// the art with the grey wedge, so a clock with the wedge is a fast-forward clock.
GOC_TEST(overlays_clock_fast_forward_face_s8) {
    Rig& r = asset_rig();
    if (!r.assets_ok || !r.assets.clock_bank || r.assets.clock_bank->size() < 50) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::ui::ClockWindow clock(r.world, r.assets, r.cmd, r.cues);
    const auto draw_at = [&](int level) {
        r.cmd.set_speed({level});
        std::fill(r.fb.px.begin(), r.fb.px.end(), goc::assets::Rgba{0, 0, 0, 255});
        FrameContext fc = r.frame(1);
        clock.draw(fc);
    };
    const goc::assets::Sprite& slow = (*r.assets.clock_bank)[48];
    const goc::assets::Sprite& fast = (*r.assets.clock_bank)[49];
    EXPECT(slow.w == fast.w && slow.h == fast.h);
    // Share of the pixels where the two faces differ that show the given face.
    const auto shows = [&](const goc::assets::Sprite& face) {
        int differ = 0, hit = 0;
        const int ox = static_cast<int>(clock.state.x) + face.hotspot_x;
        const int oy = static_cast<int>(clock.state.y) + face.hotspot_y;
        for (int y = 0; y < face.h; ++y)
            for (int x = 0; x < face.w; ++x) {
                const auto& a = slow.pixels[static_cast<std::size_t>(y) * face.w + x];
                const auto& b = fast.pixels[static_cast<std::size_t>(y) * face.w + x];
                if (a.r == b.r && a.g == b.g && a.b == b.b) continue;
                const auto& want = face.pixels[static_cast<std::size_t>(y) * face.w + x];
                const auto& got = r.fb.px[static_cast<std::size_t>(oy + y) * r.fb.w + ox + x];
                ++differ;
                if (got.r == want.r && got.g == want.g && got.b == want.b) ++hit;
            }
        return differ ? 100 * hit / differ : 0;
    };
    draw_at(3);
    EXPECT(shows(slow) > 80);
    EXPECT(shows(fast) < 20);
    draw_at(4);
    EXPECT(shows(fast) > 80);
    EXPECT(shows(slow) < 20);
    r.cmd.set_speed({2});
}

// (0x74DF90 -> the plain blit 0x6A0820; 0x72BA90 berth): the clock draws
// 1:1 at the retail clients. The face covers 67x88 from the (W-100, H-100)
// berth, the mask hit is on that same art, and the drag clamp keeps 67x88 on
// the client; chrome tier 2 (a larger recode client) doubles all of it.
GOC_TEST(overlays_clock_retail_size_ui25) {
    Rig& r = asset_rig();
    if (!r.assets_ok || !r.assets.clock_btns || r.assets.clock_btns->size() < 10) {
        std::printf("  (no install - skip)\n");
        return;
    }
    goc::game::ui::ClockWindow clock(r.world, r.assets, r.cmd, r.cues);
    FrameContext fc = r.frame(1);
    clock.draw(fc);
    EXPECT_EQ(static_cast<int>(clock.state.x), 1024 - 100);
    EXPECT_EQ(static_cast<int>(clock.state.y), 768 - 100);
    const goc::assets::Sprite& face = (*r.assets.clock_bank)[48];
    EXPECT(face.w == 67 && face.h == 88);
    // The silhouette ends with the 1:1 art: no hit past it (it hit at 2x).
    const float past_x = clock.state.x + 67.0f + 12.0f;
    const float past_y = clock.state.y + 60.0f;
    EXPECT(!clock.mask_hit(9, past_x, past_y));
    EXPECT(!clock.click(fc, past_x, past_y));
    const float mid_x = clock.state.x + (*r.assets.clock_btns)[9].hotspot_x +
                        (*r.assets.clock_btns)[9].w / 2 + 0.5f;
    const float mid_y = clock.state.y + (*r.assets.clock_btns)[9].hotspot_y +
                        (*r.assets.clock_btns)[9].h / 2 + 0.5f;
    EXPECT(clock.mask_hit(9, mid_x, mid_y));
    // The drag clamp at the corner of the client.
    EXPECT(clock.click(fc, mid_x, mid_y) && clock.state.dragging);
    goc::platform::InputFrame in;
    in.lmb_down = true;
    in.mouse_x = 5000.0f;
    in.mouse_y = 5000.0f;
    clock.follow_drag(in, r.fb);
    EXPECT_EQ(static_cast<int>(clock.state.x), 1024 - 67);
    EXPECT_EQ(static_cast<int>(clock.state.y), 768 - 88);
    in.lmb_down = false;
    clock.follow_drag(in, r.fb);
    EXPECT(!clock.state.dragging);
    // Chrome tier 2 scales with the window chrome.
    goc::game::ui::ClockWindow big(r.world, r.assets, r.cmd, r.cues);
    FrameContext fc2 = r.frame(2);
    big.draw(fc2);
    EXPECT_EQ(static_cast<int>(big.state.x), 1024 - 200);
    EXPECT(big.mask_hit(9, big.state.x + 2.0f * ((*r.assets.clock_btns)[9].hotspot_x +
                                                 (*r.assets.clock_btns)[9].w / 2) + 0.5f,
                        big.state.y + 2.0f * ((*r.assets.clock_btns)[9].hotspot_y +
                                              (*r.assets.clock_btns)[9].h / 2) + 0.5f));
}

// (re-pinned from the cascade + destroy-save model): the
// type-6 watch windows place by 0x752820 - the first client rect is
// (4,47)-(128,310) = 124x263 (outer 132x288), later windows
// slide right past each overlap (L = right+1, R = right+121), a second
// open of the same person is refused (no raise), at 10 the oldest window
// is retargeted; the click walk is front-to-back with click-raise, the
// title arms the drag, the close box closes, an edge band arms the resize;
// the drag follow quantises x & ~3; 107 closes every window.
GOC_TEST(overlays_watch_windows_registry_and_routing) {
    Rig r(false);
    const goc::game::WorldQueries wq{r.world, nullptr, nullptr};
    const std::unique_ptr<goc::present::IsoView> no_view;
    goc::game::ui::WatchWindows ww(r.world, r.assets, wq, no_view);
    FrameContext fc = r.frame(1);
    EXPECT(ww.open(5, 640, 480, 1));
    EXPECT(ww.wins.size() == 1 && ww.wins[0].x == 4.0f &&
           ww.wins[0].y == 47.0f && ww.wins[0].cw == 124 &&
           ww.wins[0].ch == 263);
    EXPECT(ww.open(9, 640, 480, 1));
    // The outer right of window 1 is 4+132 = 136: L 137, R 257 (w 120).
    EXPECT(ww.wins.size() == 2 && ww.wins[1].x == 137.0f &&
           ww.wins[1].y == 47.0f && ww.wins[1].cw == 120);
    // Each window carries its own +0x13C flag, unflipped at open
    // (0x706E30) even when another window is flipped.
    ww.wins[0].flipped = true;
    EXPECT(!ww.wins[1].flipped);
    ww.wins[0].flipped = false;
    EXPECT(!ww.open(5, 640, 480, 1));   // refused: already watched
    EXPECT(ww.wins.size() == 2 && ww.wins.back().ent_index1 == 9);
    // Front window (9): its title arms the drag.
    EXPECT(ww.click(fc, 137.0f + 90.0f, 47.0f + 10.0f));
    EXPECT(ww.wins.back().ent_index1 == 9 && ww.wins.back().dragging);
    goc::platform::InputFrame in;
    in.lmb_down = true;
    in.mouse_x = 300.0f;
    in.mouse_y = 140.0f;
    ww.track(in, fc);
    EXPECT(ww.wins.back().x ==
           static_cast<float>(static_cast<int>(300.0f - 90.0f) & ~3));
    in.lmb_down = false;
    ww.track(in, fc);
    EXPECT(!ww.wins.back().dragging);
    // The bottom-right corner band arms the resize (code 4).
    const auto& w9 = ww.wins.back();
    const float bx = w9.x + static_cast<float>(w9.cw + 8) - 1.0f;
    const float by = w9.y + static_cast<float>(w9.ch + 25) - 1.0f;
    EXPECT(ww.click(fc, bx, by) && ww.wins.back().resize_code == 4);
    EXPECT(!ww.click(fc, 1000.0f, 700.0f));
    // Close box of the front window.
    const float fx = ww.wins.back().x, fy = ww.wins.back().y;
    EXPECT(ww.click(fc, fx + 10.0f, fy + 10.0f));
    EXPECT(ww.wins.size() == 1);
    // 107: close them all.
    ww.close_all();
    EXPECT(ww.wins.empty());
    // At 10 windows the oldest is retargeted and moved to the end.
    for (std::uint32_t id = 1; id <= 10; ++id) ww.open(id, 2000, 2000, 1);
    EXPECT(ww.wins.size() == 10);
    const float ox = ww.wins.front().x;
    EXPECT(!ww.open(42, 2000, 2000, 1));
    EXPECT(ww.wins.size() == 10 && ww.wins.back().ent_index1 == 42 &&
           ww.wins.back().x == ox && ww.wins.front().ent_index1 == 2);
}

// 0x752820's slot search: past the screen width the candidate drops 10 px
// back at x 4; past the screen height the open fails.
GOC_TEST(overlays_watch_windows_slot_search_0x752820) {
    using W = goc::game::ui::WatchWindows;
    W::Rect out{};
    std::vector<W::Rect> outers;
    EXPECT(W::find_slot(outers, 640, 480, out));
    EXPECT(out.l == 4 && out.t == 47 && out.r == 128 && out.b == 310);
    outers.push_back({4, 47, 136, 335});
    EXPECT(W::find_slot(outers, 640, 480, out));
    EXPECT(out.l == 137 && out.r == 257 && out.t == 47);
    // A screen 200 wide: 257 > 200 -> drop to (4, 57)-(128, 320), which
    // still overlaps window 1 -> right again -> past the width -> drop ...
    // until the candidate falls past the screen height (fail).
    EXPECT(!W::find_slot(outers, 200, 480, out));
    EXPECT(out.b > 480);
}

// (R59 A-06): every UI raw (Click / NotValid / IncommingMessage) plays
// at ONE buffer volume � the load tail 0x6A57B0 SetVolume()s each static
// buffer to `word [mgr+0x100C]` = Data\Log.dat entry 2000 (mgr+0x6C holds the
// 10,000-byte curve) = -1432 cB on the shipped curve.
GOC_TEST(aud2_ui_raw_volume_is_log_dat_entry_2000) {
    const goc::game::PanCurve syn = goc::game::PanCurve::synthetic();
    EXPECT_EQ(goc::game::ui::kUiRawVolumeIndex, 2000);
    EXPECT_EQ(static_cast<int>(syn.at(2000)), -1432);
    const float g = goc::game::ui::ui_raw_gain(syn);
    EXPECT(g > 0.1923f && g < 0.1925f);   // 10^(-1432/2000)
}
