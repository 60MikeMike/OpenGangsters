// (feature UI-WATCHSTRIP): the street view's Order Box
// and the watch windows' strip 101-104. "U10".
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <variant>
#include <vector>

#include "core/orders/orders.h"
#include "game/armed_orders.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/order_box.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "game/ui/watch_windows.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::PickArmed;
using goc::game::PickIdle;
using goc::game::PickMode;
using goc::game::ui::OrderBox;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

// Scene1, week 1, the street camera on the human HQ (test_street_labels'
// LabelRig, trimmed).
struct StreetRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets,
                                       rooftop, city_plan};
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup{
        *book.ctx, *book.wq, book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; },
        book.st.roster, book.st.roster_sel};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit StreetRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        if (!ok) return;
        street.view = book.session->view.get();
        for (const goc::core::GangDef& g : book.world.gangs())
            if (g.human && g.hq_col >= 0) {
                hq_col = g.hq_col;
                hq_row = g.hq_row;
            }
    }
    goc::game::FrameContext frame() { return {fb, cam, 1, sel}; }
    const std::vector<Entity>& all() const {
        return book.world.entities().all();
    }
    std::size_t member(int tag, std::size_t skip = 0) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == h &&
                e.raw_tag == tag && skip-- == 0)
                return i;
        }
        return SIZE_MAX;
    }
    bool flat_cell(int n, int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r)
                        continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1)
                        continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    void stand_outdoors(std::size_t i, int n) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    void map_point(std::size_t i, float& sx, float& sy) const {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h),
                            sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy),
                      static_cast<float>((wy - wx) / 2 - 49));
    }
    // A plain city press at (x, y) through the street's world click.
    void press(float x, float y) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = x;
        in.click_y = in.mouse_y = y;
        auto fc = frame();
        street.world_click(fc, in, chip, popup, false);
    }
    // Select man `who` on the street: stand him outdoors, centre him and
    // press his body. Returns the press point.
    bool select(std::size_t who, int n, float& px, float& py) {
        stand_outdoors(who, n);
        look_at(who);
        map_point(who, px, py);
        py -= 20.0f;   // his body
        press(px, py);
        return street.street_selection() == who;
    }
    int box_press(float x, float y, PickMode& pick, std::size_t actor) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = x;
        in.click_y = in.mouse_y = y;
        auto fc = frame();
        return street.box_press(fc, in, pick, actor, book.cmd, book.cues) ? 1 : 0;
    }
    // The centre of box button `id` (413..418) in framebuffer px.
    void button_point(int id, float& x, float& y) const {
        const OrderBox& b = street.order_box();
        x = static_cast<float>(b.x() + 15);
        y = static_cast<float>(b.y() + 4 + 22 * (id - 413) + 11);
    }
};

bool skip(const StreetRig& r) {
    if (r.ok && r.book.assets.winicons_bank && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

int differing(const Framebuffer& a, const Framebuffer& b) {
    int n = 0;
    for (std::size_t i = 0; i < a.px.size() && i < b.px.size(); ++i) {
        const Rgba& p = a.px[i];
        const Rgba& q = b.px[i];
        if (p.r != q.r || p.g != q.g || p.b != q.b) ++n;
    }
    return n;
}

}  // namespace

// ---- item 1: the Order Box --------------------------------------------------

// 0x70DA90(1): the box at the mouse, held inside the client rect, and clear
// of the clock rect (beside it on the side away from the screen's middle).
GOC_TEST(u10_order_box_open_position_rules) {
    OrderBox b;
    b.set_size(30, 140);
    const OrderBox::Rect client{4, 45, 1020, 764};
    const OrderBox::ClockRect far_clock{0, 0, 0, 0};
    // Mid-screen: exactly the mouse.
    b.open_at(500, 300, client, OrderBox::ClockRect{924, 668, 67, 88}, 1024);
    EXPECT(b.open());
    EXPECT_EQ(b.x(), 500);
    EXPECT_EQ(b.y(), 300);
    // Past the right / bottom edges: right - w, bottom - h.
    b.open_at(1015, 760, client, far_clock, 1024);
    // The zero clock rect at (0, 0) does not touch a box at the far corner.
    EXPECT_EQ(b.x(), 1020 - 30);
    EXPECT_EQ(b.y(), 764 - 140);
    // Above / left of the client: its left / top.
    b.open_at(0, 10, client, OrderBox::ClockRect{924, 668, 67, 88}, 1024);
    EXPECT_EQ(b.x(), 4);
    EXPECT_EQ(b.y(), 45);
    // Over the default clock berth (right half): to its left, clock.x - w - 1.
    b.open_at(930, 650, client, OrderBox::ClockRect{924, 668, 67, 88}, 1024);
    EXPECT_EQ(b.x(), 924 - 30 - 1);
    EXPECT_EQ(b.y(), 764 - 140);
    // A clock dragged to the left half: to its right, clock.x + w + 1.
    b.open_at(40, 100, client, OrderBox::ClockRect{20, 90, 67, 88}, 1024);
    EXPECT_EQ(b.x(), 20 + 67 + 1);
    EXPECT_EQ(b.y(), 100);
    b.close();
    EXPECT(!b.open());
}

// 0x70BC00 L44-103: x in [x+4, x+26], six 22-px bands from y+4 (413 Kill ..
// 418 Cancel), the Tooltips captions 50..55; 0x709380 L757-778's modes.
GOC_TEST(u10_order_box_hit_bands_and_captions) {
    OrderBox b;
    EXPECT_EQ(b.hit(10.0f, 10.0f, 1), 0);   // closed: nothing
    b.set_size(30, 140);
    b.open_at(100, 200, OrderBox::Rect{0, 0, 1024, 768},
              OrderBox::ClockRect{900, 600, 67, 88}, 1024);
    EXPECT_EQ(b.hit(104.0f, 204.0f, 1), 413);
    EXPECT_EQ(b.hit(126.0f, 225.0f, 1), 413);   // x + 26 is still in
    EXPECT_EQ(b.hit(127.0f, 210.0f, 1), 0);
    EXPECT_EQ(b.hit(103.0f, 210.0f, 1), 0);
    EXPECT_EQ(b.hit(110.0f, 203.0f, 1), 0);
    EXPECT_EQ(b.hit(110.0f, 226.0f, 1), 414);
    EXPECT_EQ(b.hit(110.0f, 248.0f, 1), 415);
    EXPECT_EQ(b.hit(110.0f, 270.0f, 1), 416);
    EXPECT_EQ(b.hit(110.0f, 292.0f, 1), 417);
    EXPECT_EQ(b.hit(110.0f, 335.0f, 1), 418);
    EXPECT_EQ(b.hit(110.0f, 336.0f, 1), 0);
    // At chrome scale 2 every art term doubles.
    EXPECT_EQ(b.hit(108.0f, 208.0f, 2), 413);
    EXPECT_EQ(b.hit(107.0f, 208.0f, 2), 0);
    EXPECT_EQ(b.hit(110.0f, 252.0f, 2), 414);
    for (int id = 413; id <= 418; ++id)
        EXPECT_EQ(OrderBox::caption_row(id), id - 363);
    EXPECT_EQ(OrderBox::press_mode(413), 0);
    EXPECT_EQ(OrderBox::press_mode(417), 4);
    EXPECT_EQ(OrderBox::press_mode(418), -1);
}

// The shipped captions (Help\Tooltips rows 50..55, 1-based) and the art the
// ctor 0x706E30 sizes the box by (WindowIcons fr 4).
GOC_TEST(u10_order_box_assets) {
    StreetRig r("u10_assets");
    if (skip(r)) return;
    const auto& tips = r.book.assets.tooltips;
    const char* want[6] = {"Kill", "Assault", "Tail", "Go to", "Flee", "Cancel"};
    EXPECT(tips.size() >= 55);
    for (int i = 0; i < 6 && tips.size() >= 55; ++i)
        EXPECT_EQ(tips[static_cast<std::size_t>(49 + i)], std::string(want[i]));
    OrderBox b;
    b.size_from(r.book.assets, 1);
    std::printf("  WindowIcons fr 4: %dx%d\n", b.w(), b.h());
    EXPECT(b.h() >= 4 + 6 * 22);   // the six bands sit on the art
    EXPECT(b.w() >= 4 + 22);
}

// 0x708470 L353-388: a press on one of your men selects him (0x70C0D0) and
// opens the box at the press (0x70DA90(1)); he is the armed verbs' actor.
GOC_TEST(u10_select_man_opens_box_at_the_press) {
    StreetRig r("u10_open");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    EXPECT(!r.street.order_box().open());
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(hood, 0, px, py));
    const OrderBox& b = r.street.order_box();
    EXPECT(b.open());
    EXPECT_EQ(b.x(), static_cast<int>(px));
    EXPECT_EQ(b.y(), static_cast<int>(py));
    EXPECT_EQ(r.street.selected_unit(r.book.st.roster, r.book.st.roster_sel), hood);
    // His label is still made (LABEL_111).
    bool labelled = false;
    for (const auto& l : r.street.labels()) labelled = labelled || l.ent == hood;
    EXPECT(labelled);
    // A press on empty road neither selects nor opens anything new.
    r.street.order_box_close();
    r.press(5.0f, 400.0f);
    EXPECT(!r.street.order_box().open());
}

// A civilian (or a rival) under the press: no selection, no box (the L353
// gate: tag 0x1A..0x1F, alive, the local gang).
GOC_TEST(u10_press_on_a_stranger_opens_no_box) {
    StreetRig r("u10_stranger");
    if (skip(r)) return;
    const int h = r.book.human();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size() && civ == SIZE_MAX; ++i) {
        const Entity& e = r.all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang != h &&
            e.raw_tag >= 0x1A && e.raw_tag <= 0x1F)
            civ = i;
    }
    if (civ == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    r.select(civ, 0, px, py);
    EXPECT(!r.street.order_box().open());
    EXPECT_EQ(r.street.street_selection(), SIZE_MAX);
}

// Each mode button arms exactly what its hotkey arms (0x709380 L757-776 vs
// the raw keys L417-447: both write this[120] = 0..3).
GOC_TEST(u10_box_buttons_arm_the_hotkey_modes) {
    StreetRig r("u10_arm");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(hood, 0, px, py));
    const goc::platform::Key keys[4] = {
        goc::platform::Key::F1, goc::platform::Key::F2, goc::platform::Key::F3,
        goc::platform::Key::F4};
    for (int m = 0; m < 4; ++m) {
        PickMode by_box;
        float bx = 0.0f, by = 0.0f;
        r.button_point(413 + m, bx, by);
        EXPECT_EQ(r.box_press(bx, by, by_box, hood), 1);
        PickMode by_key;
        goc::platform::InputFrame in;
        in.keys.push_back(keys[m]);
        const goc::game::ActionFrame act = goc::game::ActionFrame::route(in);
        r.street.arm_keys(act, by_key, hood, r.book.cmd, r.book.cues);
        EXPECT_EQ(goc::game::armed_mode_of(by_box), m);
        EXPECT_EQ(goc::game::armed_mode_of(by_key), m);
        // A mode press leaves the box up (only 0x70DA90(0) closes it).
        EXPECT(r.street.order_box().open());
    }
    // A press beside the column (x + 27) is not the box's.
    PickMode p;
    EXPECT_EQ(r.box_press(static_cast<float>(r.street.order_box().x() + 27),
                          static_cast<float>(r.street.order_box().y() + 10), p,
                          hood),
              0);
}

// 417 Flee = mode 4 = the End key: 0x709380 L640-643 issues the stop on the
// selection and closes the box (0x4092B9 + 0x70DA90(0)).
GOC_TEST(u10_box_flee_is_the_end_key_stop) {
    StreetRig r("u10_flee");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(hood, 0, px, py));
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = r.all()[hood].fine_col;
    go.dest_row = static_cast<std::uint16_t>(r.all()[hood].fine_row + 3);
    r.book.world.orders().assign(hood, go);
    EXPECT(r.book.world.orders().queue(hood) &&
           r.book.world.orders().queue(hood)->has_current());
    PickMode pick = PickArmed{1};
    float bx = 0.0f, by = 0.0f;
    r.button_point(417, bx, by);
    EXPECT_EQ(r.box_press(bx, by, pick, hood), 1);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(!r.street.order_box().open());
    const goc::core::OrderQueue* q = r.book.world.orders().queue(hood);
    EXPECT(q == nullptr || !q->has_current());
}

// 418 Cancel: 0x70DA90(0) (disarm + close) and the selection emptied.
GOC_TEST(u10_box_cancel_closes_disarms_and_deselects) {
    StreetRig r("u10_cancel");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(hood, 0, px, py));
    PickMode pick = PickArmed{2};
    float bx = 0.0f, by = 0.0f;
    r.button_point(418, bx, by);
    EXPECT_EQ(r.box_press(bx, by, pick, hood), 1);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(!r.street.order_box().open());
    EXPECT_EQ(r.street.street_selection(), SIZE_MAX);
    // The Esc block (0x709380 L449: the same 0x70DA90(0) + the selection).
    EXPECT(r.select(hood, 0, px, py));
    EXPECT(r.street.order_box().open());
    r.street.esc_block();
    EXPECT(!r.street.order_box().open());
    EXPECT_EQ(r.street.street_selection(), SIZE_MAX);
}

// 0x70C6D0 ends in 0x70DA90(0): a valid armed issue disarms and closes the
// box; the civilian deny beep (0x408C01) returns first and stays armed.
GOC_TEST(u10_armed_issue_disarms_and_closes_box_deny_stays) {
    StreetRig r("u10_issue");
    if (skip(r)) return;
    const std::size_t actor = r.member(29), target = r.member(29, 1);
    if (actor == SIZE_MAX || target == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(actor, 0, px, py));
    PickMode pick;
    float bx = 0.0f, by = 0.0f;
    r.button_point(413, bx, by);   // Kill
    EXPECT_EQ(r.box_press(bx, by, pick, actor), 1);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    // A deny: nothing under the press -> Invalid, still armed, box up.
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = 6.0f;
    in.click_y = 700.0f;
    auto fc = r.frame();
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, actor, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(!r.book.cues.rows.empty() &&
           r.book.cues.rows[0] == rev3::UiCue::Invalid);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 0);
    EXPECT(r.street.order_box().open());
    // A valid issue on his mate: Click, then disarmed and closed.
    r.stand_outdoors(target, 2);
    float tx = 0.0f, ty = 0.0f;
    r.map_point(target, tx, ty);
    in.click_x = tx;
    in.click_y = ty - 20.0f;
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, actor, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(!r.book.cues.rows.empty() &&
           r.book.cues.rows[0] == rev3::UiCue::Click);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(!r.street.order_box().open());
    // An Idle pick is a no-op (the guard).
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, actor, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(r.book.cues.rows.empty());
}

// 0x7074E0 L107-127: fr 4 at the box, and the armed mode's face (fr 38+m)
// at (x + 4, y + 4 + 22 m); nothing outside the box rect moves.
GOC_TEST(u10_box_draw_base_and_lit_face) {
    StreetRig r("u10_draw");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    float px = 0.0f, py = 0.0f;
    EXPECT(r.select(hood, 0, px, py));
    r.street.clear_labels();
    auto fc = r.frame();
    const OrderBox& b = r.street.order_box();
    // Closed: the reference frame.
    const int bx = b.x(), by = b.y();
    r.street.order_box_close();
    r.street.draw(fc);
    const Framebuffer closed = r.fb;
    // Open, nothing armed.
    float qx = 0.0f, qy = 0.0f;
    EXPECT(r.select(hood, 0, qx, qy));
    r.street.clear_labels();
    goc::platform::InputFrame idle_in;
    r.street.box_frame(idle_in, PickMode{}, 0.0);
    r.street.draw(fc);
    const Framebuffer open0 = r.fb;
    EXPECT(differing(open0, closed) > 0);
    int outside = 0;
    for (int y = 0; y < r.fb.h; ++y)
        for (int x = 0; x < r.fb.w; ++x) {
            if (x >= bx && x < bx + b.w() && y >= by && y < by + b.h()) continue;
            const Rgba& p = open0.px[static_cast<std::size_t>(y) * r.fb.w + x];
            const Rgba& q = closed.px[static_cast<std::size_t>(y) * r.fb.w + x];
            if (p.r != q.r || p.g != q.g || p.b != q.b) ++outside;
        }
    EXPECT_EQ(outside, 0);
    // Tail armed (mode 2): the lit face lands in band 2 only.
    r.street.box_frame(idle_in, PickMode{PickArmed{2}}, 0.0);
    r.street.draw(fc);
    int band2 = 0, other = 0;
    for (int y = by; y < by + b.h(); ++y)
        for (int x = bx; x < bx + b.w(); ++x) {
            const Rgba& p = r.fb.px[static_cast<std::size_t>(y) * r.fb.w + x];
            const Rgba& q = open0.px[static_cast<std::size_t>(y) * r.fb.w + x];
            if (p.r == q.r && p.g == q.g && p.b == q.b) continue;
            if (y >= by + 4 + 44 && y < by + 4 + 66) ++band2; else ++other;
        }
    EXPECT(band2 > 0);
    EXPECT_EQ(other, 0);
}

// ---- item 2: the watch strip 102-104 ----------------------------------------

namespace {

// Scene1 through the session, with its SimCommands.
struct SimRig {
    rev3::BookRig book;
    bool ok = false;
    // One tick binds the order system's world context (its telegram sink,
    // World::reanchor_systems) as every live frame has it.
    explicit SimRig(const char* tag) : book(tag) {
        ok = book.load();
        if (ok) book.world.debug_run_ticks(1);
    }
    goc::core::World& w() { return book.world; }
    std::size_t member(int tag) const {
        const int h = book.human();
        const auto& all = book.world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && !e.custody &&
                e.gang == h && e.raw_tag == tag)
                return i;
        }
        return SIZE_MAX;
    }
    goc::game::StopUnitCmd unit(std::size_t i) const {
        return {static_cast<std::uint32_t>(book.human()),
                static_cast<std::uint32_t>(i)};
    }
    // A GoTo `d` cells along his row (never instant: a real walk).
    Order go(std::size_t i, int d) const {
        Order o;
        o.kind = OrderKind::GoTo;
        const Entity& e = book.world.entities().all()[i];
        o.dest_col = static_cast<std::uint16_t>(e.fine_col + d);
        o.dest_row = e.fine_row;
        return o;
    }
    const Order* current(std::size_t i) const {
        const goc::core::OrderQueue* q = book.world.orders().queue(i);
        return q ? q->current() : nullptr;
    }
    int waiting_raw(std::size_t i, std::uint8_t* kind = nullptr) {
        int n = 0;
        for (const auto& ev : book.world.telegram_feed().raw())
            if (ev.kind == goc::core::TelegramKind::OrderWaiting &&
                ev.reporter_index1 == i + 1) {
                ++n;
                if (kind) *kind = ev.order_kind;
            }
        return n;
    }
};

bool skip(const SimRig& r) {
    if (r.ok) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

}  // namespace

// 102 Cancel Order = sub-command 14 = 0x4DBF10: the current order goes and
// the next one is current, inside the press; ReturnToBase (0x10) refuses.
GOC_TEST(u10_watch_cancel_pops_next_refuses_return_to_base) {
    SimRig r("u10_cancel102");
    if (skip(r)) return;
    const std::size_t m = r.member(28);
    if (m == SIZE_MAX) return;
    r.w().orders().clear(m);
    const Order a = r.go(m, 6), b = r.go(m, -6);
    r.w().orders().assign(m, a);
    r.w().orders().assign(m, b);
    EXPECT(r.book.cmd.watch_cancel_order(r.unit(m)).ok);
    const Order* cur = r.current(m);
    EXPECT(cur && cur->kind == OrderKind::GoTo && cur->dest_col == b.dest_col);
    // Nothing left after the last one.
    EXPECT(r.book.cmd.watch_cancel_order(r.unit(m)).ok);
    EXPECT(r.current(m) == nullptr);
    EXPECT(!r.book.cmd.watch_cancel_order(r.unit(m)).ok);
    // ReturnToBase is never cancelled.
    Order home;
    home.kind = OrderKind::ReturnToBase;
    r.w().orders().assign(m, home);
    EXPECT(!r.book.cmd.watch_cancel_order(r.unit(m)).ok);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::ReturnToBase);
}

// 103 on a man not holding = 0x4DC130: a GuardPosition hold at his cell
// over the current order, plus the waiting telegram naming the old order.
GOC_TEST(u10_watch_wait_pushes_hold_and_telegram) {
    SimRig r("u10_wait103");
    if (skip(r)) return;
    const std::size_t m = r.member(28);
    if (m == SIZE_MAX) return;
    r.w().orders().clear(m);
    const Order a = r.go(m, 8);
    r.w().orders().assign(m, a);   // idle -> current, no Waiting
    r.w().telegram_feed().raw().clear();
    r.w().telegram_feed().composed().clear();
    EXPECT(r.book.cmd.watch_wait_continue(r.unit(m)).ok);
    const Order* cur = r.current(m);
    const Entity& e = r.w().entities().all()[m];
    EXPECT(cur && cur->kind == OrderKind::GuardPosition);
    EXPECT(cur && cur->dest_col == e.fine_col && cur->dest_row == e.fine_row);
    EXPECT(cur && (cur->flags & goc::core::kOrderAutoIssued) != 0);
    const goc::core::OrderQueue* q = r.w().orders().queue(m);
    EXPECT(q && q->pending_count() >= 1 &&
           q->pending().front().kind == OrderKind::GoTo &&
           q->pending().front().dest_col == a.dest_col);
    std::uint8_t k = 0xFF;
    EXPECT_EQ(r.waiting_raw(m, &k), 1);
    EXPECT_EQ(static_cast<int>(k), static_cast<int>(OrderKind::GoTo));
    // The builder's text (0x481480).
    r.w().debug_run_ticks(1);
    const std::string want = std::string("I") + "'m waiting to do the " +
                             std::string(goc::core::order_name(OrderKind::GoTo)) +
                             " order.";
    int n = 0;
    for (const auto& t : r.w().telegram_feed().composed())
        if (t.message == want) ++n;
    EXPECT_EQ(n, 1);
    // A second 103 now releases (case 15 -> 0x4DC2E0): no second hold.
    r.w().telegram_feed().raw().clear();
    EXPECT(r.book.cmd.watch_wait_continue(r.unit(m)).ok);
    EXPECT_EQ(r.waiting_raw(m), 0);
}

// 0x4DC130's gates: an arrested or dead man is refused; a man with no order
// still gets the hold, and the telegram names kind 0.
GOC_TEST(u10_watch_wait_refuses_arrested_and_dead) {
    SimRig r("u10_waitgate");
    if (skip(r)) return;
    const std::size_t m = r.member(28);
    if (m == SIZE_MAX) return;
    r.w().orders().clear(m);
    r.book.ent(m).arrested = true;
    EXPECT(!r.w().orders().wait_hold(m));
    EXPECT(!r.book.cmd.watch_wait_continue(r.unit(m)).ok);
    r.book.ent(m).arrested = false;
    r.book.ent(m).alive = false;
    EXPECT(!r.w().orders().wait_hold(m));
    EXPECT(!r.w().orders().cancel_current(m));
    r.book.ent(m).alive = true;
    r.w().telegram_feed().raw().clear();
    EXPECT(r.w().orders().wait_hold(m));
    std::uint8_t k = 0xFF;
    EXPECT_EQ(r.waiting_raw(m, &k), 1);
    EXPECT_EQ(static_cast<int>(k), 0);
    // Already holding: nothing more.
    EXPECT(!r.w().orders().wait_hold(m));
}

// L55-56: a policeman (gang 15; the recode's tags 17-20) holds without the
// telegram.
GOC_TEST(u10_watch_wait_no_telegram_for_police) {
    SimRig r("u10_waitcop");
    if (skip(r)) return;
    const auto& all = r.w().entities().all();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            !all[i].custody && !all[i].arrested && all[i].raw_tag >= 17 &&
            all[i].raw_tag <= 20 && r.w().orders().queue(i) != nullptr)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    r.w().telegram_feed().raw().clear();
    EXPECT(r.w().orders().wait_hold(cop));
    EXPECT(r.current(cop) && r.current(cop)->kind == OrderKind::GuardPosition);
    EXPECT_EQ(r.waiting_raw(cop), 0);
}

// 103 on a hold = 0x4DC2E0: the done bit, not the end - the hold ends at
// its executor's next step and the preempted Ambush is current again (the
// Ambush's own Wait hold, execute_ambush phase 1, has this shape).
GOC_TEST(u10_watch_continue_releases_hold_ambush_resumes) {
    SimRig r("u10_release");
    if (skip(r)) return;
    const std::size_t m = r.member(28);
    if (m == SIZE_MAX) return;
    r.w().orders().clear(m);
    Order amb;
    amb.kind = OrderKind::Ambush;
    const Entity& e = r.w().entities().all()[m];
    amb.dest_col = e.fine_col;
    amb.dest_row = e.fine_row;
    r.w().orders().assign(m, amb);
    Order hold;   // execute_ambush's hold, verbatim
    hold.kind = OrderKind::GuardPosition;
    hold.flags = goc::core::kOrderAutoIssued;
    hold.dest_col = e.fine_col;
    hold.dest_row = e.fine_row;
    r.w().orders().push_goal_host(m, hold);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GuardPosition);
    // Held: ticks pass, the hold stays.
    r.w().debug_run_ticks(5);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GuardPosition);
    // Continue: the bit is set inside the press, the hold still current.
    EXPECT(r.book.cmd.watch_wait_continue(r.unit(m)).ok);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GuardPosition &&
           (r.current(m)->flags & goc::core::kOrderDone) != 0);
    // Its next step ends it; the Ambush is current again.
    r.w().debug_run_ticks(3);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::Ambush);
    // The same through wait_hold (Wait then Continue) over a GoTo.
    r.w().orders().clear(m);
    const Order a = r.go(m, 7);
    r.w().orders().assign(m, a);
    EXPECT(r.w().orders().wait_hold(m));
    EXPECT(r.w().orders().release_hold(m));
    r.w().debug_run_ticks(3);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GoTo);
    // release_hold refuses anything but a current GuardPosition.
    EXPECT(!r.w().orders().release_hold(m));
}

// 104 = sub-command 16 = 0x4DC320: only while he rides a car (the hold
// that takes him out); on foot it is refused.
GOC_TEST(u10_watch_leave_vehicle_only_while_riding) {
    SimRig r("u10_leave104");
    if (skip(r)) return;
    const std::size_t m = r.member(28);
    if (m == SIZE_MAX) return;
    r.w().orders().clear(m);
    r.w().orders().assign(m, r.go(m, 9));
    EXPECT(!r.book.cmd.watch_leave_vehicle(r.unit(m)).ok);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GoTo);
    const auto& all = r.w().entities().all();
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (all[i].kind != EntityKind::Person) car = i;
    if (car == SIZE_MAX) return;
    r.book.ent(m).aboard = true;
    r.book.ent(m).vehicle_index1 = static_cast<std::uint32_t>(car) + 1;
    EXPECT(r.book.cmd.watch_leave_vehicle(r.unit(m)).ok);
    EXPECT(r.current(m) && r.current(m)->kind == OrderKind::GuardPosition);
    r.book.ent(m).aboard = false;
    r.book.ent(m).vehicle_index1 = 0;
}

// 0x4A9DA0: the strip states and the man they command.
GOC_TEST(u10_watch_strip_states) {
    SimRig r("u10_states");
    if (skip(r)) return;
    using goc::game::ui::WatchWindows;
    const std::size_t lt = r.member(28);
    if (lt == SIZE_MAX) return;
    r.w().orders().clear(lt);
    WatchWindows::StripStates s = WatchWindows::strip_states(r.w(), lt);
    EXPECT_EQ(s.man, lt);
    EXPECT(s.s102 == 2 && s.s103 == 2 && s.s104 == 2);   // no order
    r.w().orders().assign(lt, r.go(lt, 5));
    s = WatchWindows::strip_states(r.w(), lt);
    EXPECT(s.s102 == 0 && s.s103 == 0 && s.s104 == 2);
    r.w().orders().clear(lt);
    Order stand;
    stand.kind = OrderKind::Stand;
    r.w().orders().assign(lt, stand);
    s = WatchWindows::strip_states(r.w(), lt);
    EXPECT_EQ(static_cast<int>(s.s103), 1);   // lit on kind 4 (verbatim)
    r.w().orders().clear(lt);
    Order home;
    home.kind = OrderKind::ReturnToBase;
    r.w().orders().assign(lt, home);
    s = WatchWindows::strip_states(r.w(), lt);
    EXPECT(s.s102 == 2 && s.s103 == 0);
    // Arrested: everything dead.
    r.book.ent(lt).arrested = true;
    s = WatchWindows::strip_states(r.w(), lt);
    EXPECT(s.s102 == 2 && s.s103 == 2 && s.s104 == 2);
    r.book.ent(lt).arrested = false;
    // A hood commands through his +0xBC (squad_leader1).
    const std::size_t hood = r.member(29);
    if (hood != SIZE_MAX) {
        s = WatchWindows::strip_states(r.w(), hood);
        const std::uint32_t lead1 = r.w().entities().all()[hood].squad_leader1;
        EXPECT_EQ(s.man,
                  lead1 == 0 ? SIZE_MAX : static_cast<std::size_t>(lead1 - 1));
    }
}
