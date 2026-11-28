// (wave 35): the street selection list (UI-STREETSEL), the Order
// Box's re-layout restore (UI-ORDERBOX-B), the Ground pages' planes
// (U8-INFER), Set Up's core leftovers (UI-SETUP-B (1) / (4)) and the user's
// play report (Recruit on the own HQ). "U16".
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <variant>
#include <vector>

#include "core/economy/lot_churn.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/frame_context.h"
#include "game/pick_mode.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/order_box.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::game::PickArmed;
using goc::game::PickIdle;
using goc::game::PickMode;
using goc::game::SetupSites;
using goc::game::ui::OrderBox;
using goc::present::Camera;
using goc::present::Framebuffer;

// Scene1, week 1, the street camera near the human HQ ('s StreetRig).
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
    const std::vector<Entity>& all() const { return book.world.entities().all(); }
    std::size_t member(int tag, std::size_t skip = 0) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == tag &&
                skip-- == 0)
                return i;
        }
        return SIZE_MAX;
    }
    bool flat_cell(int n, int& col, int& row) const {
        const CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r) continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const Cell* cell =
                        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1) continue;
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
                            static_cast<float>(fb.w), static_cast<float>(fb.h), sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy), static_cast<float>((wy - wx) / 2 - 49));
    }
    // A press on man `who`'s body (he must be drawn), with or without Ctrl.
    bool press_man(std::size_t who, bool ctrl) {
        float px = 0.0f, py = 0.0f;
        map_point(who, px, py);
        py -= 20.0f;
        goc::platform::InputFrame in;
        in.clicked = true;
        in.ctrl = ctrl;
        in.click_x = in.mouse_x = px;
        in.click_y = in.mouse_y = py;
        auto fc = frame();
        street.world_click(fc, in, chip, popup, false);
        return street.person_at(fc, px, py) == who;
    }
    bool in_list(std::size_t who) const {
        const auto l = street.street_selection_list();
        return std::find(l.begin(), l.end(), who) != l.end();
    }
    bool is_marked(std::size_t who) const {
        const auto l = street.street_marked();
        return std::find(l.begin(), l.end(), who) != l.end();
    }
};

bool skip(const StreetRig& r) {
    if (r.ok && r.book.assets.winicons_bank && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

// Two of the human's men standing outdoors side by side, centred.
bool two_men(StreetRig& r, std::size_t& a, std::size_t& b) {
    a = r.member(29);
    b = r.member(29, 1);
    if (a == SIZE_MAX || b == SIZE_MAX) return false;
    r.stand_outdoors(a, 0);
    r.stand_outdoors(b, 1);
    r.look_at(a);
    return true;
}

}  // namespace

// ---- UI-STREETSEL -------------------------------------------------------------

// 0x708470 L353-L388: a plain press empties the list and selects the man; with
// Ctrl (byte_8FCC2D / byte_8FCCAD) the list is kept and 0x70C0D0(p, 0)
// toggles him in or out.
GOC_TEST(u16_ctrl_press_adds_and_toggles_men_in_the_street_list) {
    StreetRig r("u16_ctrl");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    EXPECT(r.in_list(a) && r.is_marked(a));
    EXPECT(r.press_man(b, true));   // Ctrl: added
    EXPECT(r.in_list(a) && r.in_list(b));
    EXPECT_EQ(r.street.street_selection_list().size(), std::size_t{2});
    EXPECT(r.press_man(a, true));   // Ctrl on a marked man: out
    EXPECT(!r.in_list(a) && r.in_list(b));
    EXPECT(r.press_man(a, false));  // plain: the list is just him
    EXPECT(r.in_list(a) && !r.in_list(b));
    EXPECT(r.street.order_box().open());
}

// 0x70DC10 L283-L297: the drag box's release toggles each of your men inside
// into the list and opens the Order Box at the mouse; without Ctrl the old
// selection goes first (L84-L156).
GOC_TEST(u16_drag_box_selects_every_man_inside_and_opens_the_box) {
    StreetRig r("u16_drag");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    const std::size_t c = r.member(28);
    if (c != SIZE_MAX) {   // a stale selection the drag must drop
        r.stand_outdoors(c, 6);
        if (r.press_man(c, false)) EXPECT(r.in_list(c));
    }
    auto fc = r.frame();
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0, bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
    EXPECT(r.street.person_box(fc, a, ax0, ay0, ax1, ay1));
    EXPECT(r.street.person_box(fc, b, bx0, by0, bx1, by1));
    const float x0 = static_cast<float>(std::min(ax0, bx0) - 6);
    const float y0 = static_cast<float>(std::min(ay0, by0) - 6);
    const float x1 = static_cast<float>(std::max(ax1, bx1) + 6);
    const float y1 = static_cast<float>(std::max(ay1, by1) + 6);
    // The press at the box's corner (no person there): world_click anchors it.
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = x0;
    in.click_y = in.mouse_y = y0;
    in.lmb_down = true;
    EXPECT(r.street.person_at(fc, x0, y0) == SIZE_MAX);
    r.street.world_click(fc, in, r.chip, r.popup, false);
    in.clicked = false;
    in.mouse_x = x1;
    in.mouse_y = y1;
    r.street.box_track(fc, in, false);
    EXPECT(r.street.box_live());
    in.lmb_down = false;
    r.street.box_track(fc, in, false);
    EXPECT(r.in_list(a) && r.is_marked(a));
    EXPECT(r.in_list(b) && r.is_marked(b));
    // The stale man is dropped unless he stands wholly inside the box.
    int cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    const bool c_inside = c != SIZE_MAX && r.street.person_box(fc, c, cx0, cy0, cx1, cy1) &&
                          static_cast<float>(cx0) >= x0 && static_cast<float>(cx1) < x1 &&
                          static_cast<float>(cy0) > y0 && static_cast<float>(cy1) < y1;
    if (c != SIZE_MAX && !c_inside) EXPECT(!r.in_list(c));
    EXPECT(r.street.order_box().open());
}

// The issue walks (0x70C780 / 0x70D2F0 / 0x70D680): the order goes to every
// man in the list, then each mark is cleared and the list kept. 417 Flee =
// the stop (0x70D680) on both men.
GOC_TEST(u16_box_flee_stops_every_selected_man_and_keeps_the_list) {
    StreetRig r("u16_flee");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    EXPECT(r.press_man(b, true));
    for (const std::size_t m : {a, b}) {
        Order go;
        go.kind = OrderKind::GoTo;
        go.dest_col = r.all()[m].fine_col;
        go.dest_row = static_cast<std::uint16_t>(r.all()[m].fine_row + 3);
        r.book.world.orders().assign(m, go);
    }
    PickMode pick;
    const OrderBox& box = r.street.order_box();
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = static_cast<float>(box.x() + 15);
    in.click_y = in.mouse_y = static_cast<float>(box.y() + 4 + 22 * 4 + 11);   // 417
    auto fc = r.frame();
    EXPECT(r.street.box_press(fc, in, pick, a, r.book.cmd, r.book.cues));
    for (const std::size_t m : {a, b}) {
        const goc::core::OrderQueue* q = r.book.world.orders().queue(m);
        EXPECT(q == nullptr || !q->has_current());
    }
    EXPECT(r.street.street_marked().empty());
    EXPECT_EQ(r.street.street_selection_list().size(), std::size_t{2});
    EXPECT(!box.open());
}

// The armed Go to (mode 3) issues to both listed men (0x70D2F0 -> 0x6DA370).
GOC_TEST(u16_armed_go_to_reaches_every_man_in_the_list) {
    StreetRig r("u16_goto");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    EXPECT(r.press_man(b, true));
    for (const std::size_t m : {a, b}) r.book.world.orders().clear(m);
    PickMode pick = PickArmed{3};
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = in.mouse_x = 6.0f;
    in.click_y = in.mouse_y = 400.0f;
    auto fc = r.frame();
    r.street.armed_click(fc, in, pick, a, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(std::holds_alternative<PickIdle>(pick));
    for (const std::size_t m : {a, b}) {
        const bool booked =
            r.book.world.planning()
                ? r.book.world.week_plan(static_cast<std::size_t>(r.book.human()))
                          .count_for(static_cast<std::uint32_t>(m) + 1) > 0
                                    : (r.book.world.orders().queue(m) &&
                                       r.book.world.orders().queue(m)->has_current());
        EXPECT(booked);
    }
    EXPECT(r.street.street_marked().empty());
}

// ---- UI-ORDERBOX-B: the 0x707460 / 0x7073D0 pair -------------------------------

// The Rooftop replaces the street window (0x707B80: this[13] = 1); the new one
// restores the box and the armed mode while the list is not empty.
GOC_TEST(u16_view_swap_restores_the_box_and_the_armed_mode) {
    StreetRig r("u16_swap");
    if (skip(r)) return;
    std::size_t a = 0, b = 0;
    if (!two_men(r, a, b)) return;
    EXPECT(r.press_man(a, false));
    const OrderBox& box = r.street.order_box();
    EXPECT(box.open());
    const int bx = box.x(), by = box.y();
    PickMode pick = PickArmed{2};
    goc::platform::InputFrame in;
    in.mouse_x = 300.0f;
    in.mouse_y = 300.0f;
    auto fc = r.frame();
    r.street.view_swap(fc, in, pick);   // still the street: nothing
    EXPECT_EQ(goc::game::armed_mode_of(pick), 2);
    r.rooftop.open(*r.book.world.grid(), 96 * r.hq_col, 96 * r.hq_row, r.fb.w, r.fb.h, 1, false);
    r.street.view_swap(fc, in, pick);   // 0x707460 + the window's death
    EXPECT(!box.open());
    EXPECT(std::holds_alternative<PickIdle>(pick));
    EXPECT(r.street.labels().empty());
    r.rooftop.close();
    r.street.view_swap(fc, in, pick);   // 0x7073D0
    EXPECT(box.open());
    EXPECT_EQ(box.x(), bx);
    EXPECT_EQ(box.y(), by);
    EXPECT_EQ(goc::game::armed_mode_of(pick), 2);
    // An empty list: the new window keeps its ctor state (closed, -1).
    r.street.esc_block();
    pick = PickArmed{1};
    r.rooftop.open(*r.book.world.grid(), 96 * r.hq_col, 96 * r.hq_row, r.fb.w, r.fb.h, 1, false);
    r.street.view_swap(fc, in, pick);
    r.rooftop.close();
    r.street.view_swap(fc, in, pick);
    EXPECT(!box.open());
    EXPECT(std::holds_alternative<PickIdle>(pick));
}

// ---- U8-INFER: the Ground pages' planes (0x5AB500) -------------------------------

namespace {

const Cell* master_of(const CityGrid& g, int x, int y) {
    const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = g.at(c->master_col, c->master_row);
    return c;
}

bool inner(const Cell& m) {
    const int cx = m.fine_col % 5, cy = m.fine_row % 5;
    return cx >= 1 && cx <= 3 && cy >= 1 && cy <= 3;
}

SetupSites planes(rev3::BookRig& b) {
    return goc::game::build_setup_sites(*b.world.grid(), b.world.entities().all(), b.human(),
                                        &b.world.movement().walk_quad_rows());
}

}  // namespace

// Go To +0x18C: walkable ground only (0x609060), never a building; Ambush
// +0x15C: every type 1..10 building of a block's inner 3x3 and no ground.
GOC_TEST(u16_go_to_lights_walkable_ground_and_ambush_every_building) {
    rev3::BookRig b("u16_goto_plane");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const CityGrid& g = *b.world.grid();
    const SetupSites s = planes(b);
    const auto& quads = b.world.movement().walk_quad_rows();
    int go = 0, amb = 0, bad_go = 0, bad_amb = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
            const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            const Cell* m = master_of(g, x, y);
            const bool walk = c && c->type == 0 && (c->attr & 1u) && c->shape != 54 &&
                              c->shape < quads.size() && quads[c->shape] != 0;
            const bool bld = m && m->type >= 1 && m->type <= 10 && inner(*m);
            go += s.go_to.test(x, y) ? 1 : 0;
            amb += s.ambush.test(x, y) ? 1 : 0;
            bad_go += s.go_to.test(x, y) != walk ? 1 : 0;
            bad_amb += s.ambush.test(x, y) != bld ? 1 : 0;
        }
    std::printf("  go to %d cells, ambush %d cells\n", go, amb);
    EXPECT(go > 0);
    EXPECT(amb > 0);
    EXPECT_EQ(bad_go, 0);
    EXPECT_EQ(bad_amb, 0);
    // Through the book's armed pick: a building cell is off Go To's plane.
    EXPECT(goc::game::ground_page_plane(s, 0x00) == &s.go_to);
    EXPECT(goc::game::ground_page_plane(s, 0x0F) == nullptr);   // Recruit: U11.1
}

// Adjust Protection +0x34C: protected by the human (racket), not held, order
// flag 8 clear. Patrol +0x16C: every building of a block holding a held or
// protected one. Explore +0x9C: types 1..9 the human does not know.
GOC_TEST(u16_adjust_patrol_explore_planes_follow_0x5AB500) {
    rev3::BookRig b("u16_adj_plane");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    const int h = b.human();
    // A plain business master in an inner 3x3 that nobody holds, far from the
    // human: protect it for the human.
    Cell* biz = nullptr;
    for (int y = 0; y < static_cast<int>(g.fine_height()) && !biz; ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()) && !biz; ++x) {
            Cell* c = g.at_mutable(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (c && c->type == 3 && c->master_col == 0xFFFF && inner(*c) && c->runner_gang < 0 &&
                c->runner_entity == 0 && !c->premises && c->racket_gang < 0)
                biz = c;
        }
    EXPECT(biz != nullptr);
    if (!biz) return;
    SetupSites s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));
    const bool patrol_before = s.patrol.test(biz->fine_col, biz->fine_row);
    biz->racket_gang = static_cast<std::int8_t>(h);
    s = planes(b);
    EXPECT(s.adjust.test(biz->fine_col, biz->fine_row));
    EXPECT(s.patrol.test(biz->fine_col, biz->fine_row));   // its block now passes
    std::printf("  patrol before the racket: %d\n", patrol_before ? 1 : 0);
    biz->order_flags = static_cast<std::uint8_t>(biz->order_flags | 8u);
    s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));   // vt+0x88 & 8
    biz->order_flags = static_cast<std::uint8_t>(biz->order_flags & ~8u);
    biz->runner_gang = static_cast<std::int8_t>(h);   // held: vt+0x5C
    s = planes(b);
    EXPECT(!s.adjust.test(biz->fine_col, biz->fine_row));
    // Explore: unknown types 1..9 light, known ones and type 10 do not.
    int bad = 0, lit = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
            const Cell* m = master_of(g, x, y);
            const bool want = m && inner(*m) && m->type >= 1 && m->type <= 9 && !m->known_to(h);
            lit += s.explore.test(x, y) ? 1 : 0;
            bad += s.explore.test(x, y) != want ? 1 : 0;
        }
    EXPECT(lit > 0);
    EXPECT_EQ(bad, 0);
    // The HQ (held, known) is on neither the Explore nor the Adjust plane.
    for (const goc::core::GangDef& gd : b.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            EXPECT(!s.explore.test(gd.hq_col, gd.hq_row));
            EXPECT(!s.adjust.test(gd.hq_col, gd.hq_row));
            EXPECT(s.patrol.test(gd.hq_col, gd.hq_row) ||
                   master_of(g, gd.hq_col, gd.hq_row)->type > 10);
        }
}

// ---- UI-SETUP-B ------------------------------------------------------------------

// (4) 0x5AB25E-0x5AB271: the Business strip's Buy item is covered exactly when
// the +0xFC mask is empty (its list count is that arm's own).
GOC_TEST(u16_buy_item_cover_follows_the_buy_mask) {
    SetupSites s;
    s.buy.reset(10, 10);
    // S37: 0x5AB220 @0x5AB34F covers Guard when +0x1AC is empty; give it content so
    // this checks only the Buy mask.
    s.guard.reset(10, 10);
    s.guard.set(1, 1);
    goc::game::StripCover c = goc::game::strip_cover_of(s);
    EXPECT(c.buy_covered);
    EXPECT(goc::game::strip_item_covered(c, 0, goc::game::kStripItemBuy));
    s.buy.set(3, 4);
    c = goc::game::strip_cover_of(s);
    EXPECT(!c.buy_covered);
    EXPECT(!goc::game::strip_item_covered(c, 0, goc::game::kStripItemBuy));
    EXPECT(!goc::game::strip_item_covered(c, 1, goc::game::kStripItemBuy));   // other strips
}

// (1) 0x557AF0's raze keeps the owner, whose install (0x525710 case 0x1E ->
// 0x5256E0) sets the known bit: the held Lots are known to their holder.
GOC_TEST(u16_shut_down_lots_are_known_to_their_holder) {
    rev3::BookRig b("u16_raze");
    if (!b.load() || !b.world.econ_state()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    const int h = b.human();
    std::size_t ci = SIZE_MAX;
    for (std::size_t i = 0; i < g.cells().size() && ci == SIZE_MAX; ++i) {
        const Cell& c = g.cells()[i];
        if (c.type == 3 && c.master_col == 0xFFFF && !c.premises) ci = i;
    }
    EXPECT(ci != SIZE_MAX);
    if (ci == SIZE_MAX) return;
    const std::uint16_t col = g.cells()[ci].fine_col, row = g.cells()[ci].fine_row;
    g.cells_mutable()[ci].runner_gang = static_cast<std::int8_t>(h);
    EXPECT(goc::core::demolish_for_shutdown(
        g, const_cast<goc::data::EconState&>(*b.world.econ_state()), ci, h));
    const Cell* lot = g.at(col, row);
    EXPECT(lot && lot->type == 1);
    EXPECT(lot && lot->runner_gang == h);
    EXPECT(lot && lot->known_to(h));
}

// ---- The play report: Recruit on the own HQ ---------------------------------------

// Retail's Recruit planes (0x5AB500 @0x5AE4D2 / 0x5AE6C7 / 0x5AE8B9) are built
// from building kinds (type 3 of kind 57 / 91 / 124 or the Exchange for hoods;
// 0 / 67; 70 or the Courthouse) with no ownership test. The human HQ's cells
// (the front converted to Builders / Trade Union / Tattoo / Perfume and the
// type-2 Office) carry none of them, so no class lights or takes the HQ.
GOC_TEST(u16_recruit_never_lights_or_takes_the_own_hq) {
    rev3::BookRig b("u16_hq_recruit");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const CityGrid& g = *b.world.grid();
    const int h = b.human();
    int hbx = -1, hby = -1;
    for (const goc::core::GangDef& gd : b.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            hbx = gd.hq_col / 5;
            hby = gd.hq_row / 5;
        }
    EXPECT(hbx >= 0);
    int hq_cells = 0;
    for (int y = 5 * hby; hby >= 0 && y < 5 * hby + 5; ++y)
        for (int x = 5 * hbx; x < 5 * hbx + 5; ++x) {
            const Cell* m = master_of(g, x, y);
            if (!m) continue;
            const bool hq = m->runner_gang == h ||
                            (m->premises && m->premises->owner_gang == h &&
                             m->premises->ill_type == 10);
            if (!hq) continue;
            ++hq_cells;
            for (const int cls : {29, 26, 27})
                EXPECT(!goc::game::pick_cell_ok(g, x, y, h, OrderKind::Recruit, cls));
        }
    std::printf("  human HQ cells tested: %d\n", hq_cells);
    EXPECT(hq_cells > 0);
}
