// (2026-11-19): the UI leftovers of wave 36.
//
//  1. WATCH-STRIP-B: the City Plan's flash rect cycles 177 / 182 (0x4EC770 runs
//     0x7368C0 first; 0x4EE5B0 L1099-1122 reads this[55 + this[54]]); a
//     re-centre of the open Rooftop keeps its cycle (0x754180).
//  2. WATCH-STRIP-B: the book map's Set Up hover rect on the Rooftop (0x542540
//     mode 6 -> 0x756790), and the +444 == 8 inner rect (0x756FE0 L1613-1640).
//  3. WATCH-STRIP-B: a right press on a watch window raises it and is not the
//     street's (0x7357E0 / 0x62D850's this[3]).
//  4. R11-NOTES (2): begin_working_week re-points the systems of a moved World.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <utility>
#include <vector>

#include "core/entity/entity.h"
#include "core/sim/world.h"
#include "deep49_play.h"
#include "game/frame_context.h"
#include "game/ui/book/setup_picker.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/watch_windows.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace bk = goc::game::ui::book;
using goc::assets::Rgba;
using goc::game::ui::WatchWindows;
using goc::present::Camera;
using goc::present::Framebuffer;

namespace {

bool same(const Rgba& a, const Rgba& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// Pixels that differ between two frames, and how many of those go palette
// `from` in `a` to palette `to` in `b`.
struct FrameDiff {
    int n = 0;
    int from_to = 0;
};
FrameDiff diff(const Framebuffer& a, const Framebuffer& b, const Rgba& from, const Rgba& to) {
    FrameDiff d;
    for (std::size_t i = 0; i < a.px.size() && i < b.px.size(); ++i) {
        if (same(a.px[i], b.px[i])) continue;
        ++d.n;
        if (same(a.px[i], from) && same(b.px[i], to)) ++d.from_to;
    }
    return d;
}

}  // namespace

// ---- 1. WATCH-STRIP-B: the City Plan's flash colour ---------------------------

// The plan's 2-s flash rect cycles 182 / 177 every 400 ms from the first update
// of a new window (red before U18: 177 only, so frames a and c matched); a
// re-centre of the open plan (vt+0x74 0x4EBB10) keeps the cycle where it is.
GOC_TEST(u18_city_plan_flash_rect_blinks) {
    rev3::BookRig rig{"u18_plan"};
    if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.plan_tiles) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    goc::game::ui::CityPlanWindow pw{rig.assets};
    const int wx = 96 * static_cast<int>(g.fine_width()) / 2;
    const int wy = 96 * static_cast<int>(g.fine_height()) / 2;
    pw.open(g, wx, wy, 1024, 768, 1, 1);   // mode 1: the street footprint flash
    const auto shot = [&](double dt) {
        pw.tick(g, dt, -1.0f, -1.0f, false, 1024, 768, 1);
        Framebuffer f;
        f.w = 1024;
        f.h = 768;
        f.px.assign(static_cast<std::size_t>(f.w) * f.h, Rgba{0, 0, 0, 255});
        pw.draw(f, 1, g, -1);
        return f;
    };
    const auto& pal = *rig.assets.pal;
    const Framebuffer a = shot(1.0 / 60.0);   // the first update steps: 182
    const Framebuffer b = shot(0.3);          // inside 400 ms: unchanged
    const Framebuffer c = shot(0.2);          // past it: 177
    const FrameDiff ab = diff(a, b, pal[182], pal[177]);
    const FrameDiff ac = diff(a, c, pal[182], pal[177]);
    std::printf("  plan flash: a/b differ %d px, a/c differ %d px (%d 182 -> 177)\n", ab.n,
                ac.n, ac.from_to);
    EXPECT_EQ(ab.n, 0);
    EXPECT(ac.n > 0);
    EXPECT_EQ(ac.from_to, ac.n);
    // A re-centre on the same point (the plan stays open): the rect flashes
    // again, still in 177 (this[54] is the window's, not the re-centre's).
    pw.open(g, wx, wy, 1024, 768, 1, 1);
    const Framebuffer d = shot(0.01);
    const FrameDiff cd = diff(c, d, pal[177], pal[182]);
    std::printf("  plan re-centre: c/d differ %d px\n", cd.n);
    EXPECT_EQ(cd.n, 0);
}

// A re-centre of the open Rooftop (vt+0x74 0x754180, e.g. 105 or the watch
// strip's 100) keeps the window's 177 / 182 cycle (red before U18: open()
// restarted it at 182 on every call).
GOC_TEST(u18_rooftop_recentre_keeps_the_blink) {
    rev3::BookRig rig{"u18_roof"};
    if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.roof_tiles ||
        !rig.assets.templates) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    goc::game::ui::RooftopWindow rw{rig.assets};
    const int wx = 96 * static_cast<int>(g.fine_width()) / 2;
    const int wy = 96 * static_cast<int>(g.fine_height()) / 2;
    rw.open(g, wx, wy, 1024, 768, 1, true);
    const auto shot = [&](double dt) {
        rw.tick(g, dt, -1.0f, -1.0f, false, 1024, 768, 1);
        Framebuffer f;
        f.w = 1024;
        f.h = 768;
        f.px.assign(static_cast<std::size_t>(f.w) * f.h, Rgba{0, 0, 0, 255});
        rw.draw(f, 1, g, nullptr, -1);
        return f;
    };
    const auto& pal = *rig.assets.pal;
    (void)shot(1.0 / 60.0);                    // 182
    const Framebuffer c = shot(0.5);           // 177
    rw.open(g, wx, wy, 1024, 768, 1, true);    // re-centre, same point
    const Framebuffer d = shot(0.01);          // still 177
    const FrameDiff cd = diff(c, d, pal[177], pal[182]);
    std::printf("  roof re-centre: c/d differ %d px (%d 177 -> 182)\n", cd.n, cd.from_to);
    EXPECT_EQ(cd.n, 0);
    // Closing and opening again is a new window: the first update steps to 182.
    rw.close();
    rw.open(g, wx, wy, 1024, 768, 1, true);
    const Framebuffer e = shot(0.01);
    const FrameDiff ce = diff(c, e, pal[177], pal[182]);
    EXPECT(ce.n > 0);
    EXPECT_EQ(ce.from_to, ce.n);
}

// ---- 2. the book map's Set Up hover rect --------------------------------------

namespace {

// A staged picker over Scene1's grid whose mask of `size` holds `cells` (mode 3:
// setup_site_ok reads the mask alone).
bk::SetupPicker staged(const goc::core::CityGrid& g, int size,
                       const std::vector<std::pair<int, int>>& cells) {
    bk::SetupPicker p;
    p.kind = 0;
    p.mode = 3;
    p.size = size;
    for (goc::game::SiteMask* r : {&p.sites.s1, &p.sites.s3, &p.sites.s8, &p.sites.s9})
        r->reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
    goc::game::SiteMask* m = size == 1   ? &p.sites.s1
                             : size == 3 ? &p.sites.s3
                             : size == 8 ? &p.sites.s8
                                         : &p.sites.s9;
    for (const auto& c : cells) m->set(c.first, c.second);
    return p;
}

}  // namespace

// 0x756790's geometry per size class (new API: before U18 the book map drew no
// hover rect). Map px; col = x / 20, row = (y + 3) / 20.
GOC_TEST(u18_setup_hover_rect_per_size_class) {
    rev3::BookRig rig{"u18_hover"};
    if (!rig.load() || !rig.world.grid()) {
        std::printf("  SKIP: no scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    const int h = rig.human();
    // Block (2, 3): cells 10..14 x 15..19.
    const int bx = 2, by = 3, c0 = 5 * bx, r0 = 5 * by;
    const auto px = [](int c) { return 20 * c + 5; };   // inside the cell
    const auto py = [](int r) { return 20 * r + 5; };
    // Size 1: the cell itself.
    {
        const bk::SetupPicker p = staged(g, 1, {{c0 + 1, r0 + 1}});
        const bk::SetupHover hv = bk::setup_hover(rig.world, p, h, px(c0 + 1), py(r0 + 1));
        EXPECT(hv.on);
        EXPECT_EQ(hv.x0, 20 * (c0 + 1));
        EXPECT_EQ(hv.y0, 20 * (r0 + 1));
        EXPECT_EQ(hv.x1, 20 * (c0 + 2));
        EXPECT_EQ(hv.y1, 20 * (r0 + 2));
        EXPECT(!hv.inner);
        // A cell off the mask: no rect.
        EXPECT(!bk::setup_hover(rig.world, p, h, px(c0 + 2), py(r0 + 1)).on);
        // The row's +3: 17 px down the cell (y + 3 = 20) is the next row; 3 px
        // above it is this one.
        EXPECT(!bk::setup_hover(rig.world, p, h, px(c0 + 1), 20 * (r0 + 1) + 17).on);
        EXPECT(bk::setup_hover(rig.world, p, h, px(c0 + 1), 20 * (r0 + 1) - 3).on);
    }
    // Size 3: (2, 1) / (2, 3) across, (1, 2) / (3, 2) down; a corner none.
    {
        const bk::SetupPicker p =
            staged(g, 3, {{c0 + 2, r0 + 1}, {c0 + 2, r0 + 3}, {c0 + 1, r0 + 2},
                          {c0 + 3, r0 + 2}, {c0 + 1, r0 + 1}});
        bk::SetupHover hv = bk::setup_hover(rig.world, p, h, px(c0 + 2), py(r0 + 1));
        EXPECT(hv.on);
        EXPECT_EQ(hv.x0, 20 * (c0 + 1));
        EXPECT_EQ(hv.x1, 20 * (c0 + 4));
        EXPECT_EQ(hv.y0, 20 * (r0 + 1));
        EXPECT_EQ(hv.y1, 20 * (r0 + 2));
        hv = bk::setup_hover(rig.world, p, h, px(c0 + 3), py(r0 + 2));
        EXPECT(hv.on);
        EXPECT_EQ(hv.x0, 20 * (c0 + 3));
        EXPECT_EQ(hv.x1, 20 * (c0 + 4));
        EXPECT_EQ(hv.y0, 20 * (r0 + 1));
        EXPECT_EQ(hv.y1, 20 * (r0 + 4));
        EXPECT(bk::setup_hover(rig.world, p, h, px(c0 + 2), py(r0 + 3)).on);
        EXPECT(bk::setup_hover(rig.world, p, h, px(c0 + 1), py(r0 + 2)).on);
        EXPECT(!bk::setup_hover(rig.world, p, h, px(c0 + 1), py(r0 + 1)).on);
    }
    // Size 8 / 9: the block's inner 3x3 from a cell in the mask; the ring (8)
    // carries the inner rect.
    for (const int sz : {8, 9}) {
        const bk::SetupPicker p = staged(g, sz, {{c0 + 3, r0 + 1}});
        const bk::SetupHover hv = bk::setup_hover(rig.world, p, h, px(c0 + 3), py(r0 + 1));
        EXPECT(hv.on);
        EXPECT_EQ(hv.x0, 100 * bx + 20);
        EXPECT_EQ(hv.y0, 100 * by + 20);
        EXPECT_EQ(hv.x1, 100 * bx + 80);
        EXPECT_EQ(hv.y1, 100 * by + 80);
        EXPECT_EQ(hv.inner, sz == 8);
    }
    // No type staged: none.
    {
        bk::SetupPicker p = staged(g, 1, {{c0 + 1, r0 + 1}});
        p.kind = -1;
        EXPECT(!bk::setup_hover(rig.world, p, h, px(c0 + 1), py(r0 + 1)).on);
    }
}

// The draw: the flash rect in the given colour and, with `flash_inner`, a second
// rect 20 px in (L1613-1640; new API).
GOC_TEST(u18_rooftop_view_draws_the_inner_flash_rect) {
    rev3::BookRig rig{"u18_inner"};
    if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.roof_tiles ||
        !rig.assets.templates) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    goc::present::RooftopArt art;
    art.roofs = &*rig.assets.roof_tiles;
    art.templates = &*rig.assets.templates;
    art.pal = &*rig.assets.pal;
    const auto& pal = *rig.assets.pal;
    goc::present::RooftopFrame f;
    f.cam_x = 200;
    f.cam_y = 300;
    f.flash = true;
    f.fl_x0 = 220;
    f.fl_y0 = 320;
    f.fl_x1 = 280;
    f.fl_y1 = 380;
    f.flash_colour = 182;
    const auto render = [&](bool inner) {
        f.flash_inner = inner;
        Framebuffer fb;
        fb.w = 200;
        fb.h = 200;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        goc::present::RooftopView(g, art).render(fb, 0, 0, fb.w, fb.h, f, nullptr);
        return fb;
    };
    const Framebuffer a = render(false), b = render(true);
    const auto at = [](const Framebuffer& fb, int x, int y) {
        return fb.px[static_cast<std::size_t>(y) * fb.w + x];
    };
    // The outer rect: screen (20, 20)-(80, 80), 2 px, in both.
    EXPECT(same(at(a, 20, 50), pal[182]));
    EXPECT(same(at(a, 79, 50), pal[182]));
    EXPECT(same(at(b, 20, 50), pal[182]));
    // The inner rect (40, 40)-(60, 60): only with the flag.
    EXPECT(same(at(b, 40, 50), pal[182]));
    EXPECT(same(at(b, 59, 50), pal[182]));
    EXPECT(same(at(b, 50, 41), pal[182]));
    int a_inner = 0;
    for (int y = 40; y < 60; ++y)
        if (same(at(a, 40, y), pal[182]) && same(at(a, 41, y), pal[182])) ++a_inner;
    EXPECT(a_inner < 20);
}

// ---- 3. the watch window's right press ----------------------------------------

namespace {

struct U18Win {
    rev3::BookRig rig{"u18_watch"};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    std::unique_ptr<WatchWindows> ww;
    bool ok = false;
    U18Win() {
        if (!rig.load() || !rig.session->view || !rig.world.grid()) return;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        ww = std::make_unique<WatchWindows>(rig.world, rig.assets, *rig.wq,
                                            rig.session->view);
        ok = true;
    }
    // The first `n` living on-map persons.
    std::vector<std::size_t> people(std::size_t n) {
        std::vector<std::size_t> out;
        const auto& all = rig.world.entities().all();
        for (std::size_t i = 0; i < all.size() && out.size() < n; ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].on_map())
                out.push_back(i);
        return out;
    }
};

}  // namespace

// A right press on the back window raises it (0x7357E0: the watch ctor sets
// this[14]; red before U18: the order stayed).
GOC_TEST(u18_watch_right_press_raises_the_window) {
    U18Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto men = t.people(2);
    if (men.size() < 2 || !t.ww->open(static_cast<std::uint32_t>(men[0]) + 1, 1024, 768, 1) ||
        !t.ww->open(static_cast<std::uint32_t>(men[1]) + 1, 1024, 768, 1)) {
        std::printf("  SKIP: two watch windows\n");
        return;
    }
    const std::uint32_t back = t.ww->wins[0].ent_index1;
    const float x = t.ww->wins[0].x + 10.0f, y = t.ww->wins[0].y + 5.0f;   // its title
    EXPECT(t.ww->right_press(t.fc, x, y));
    EXPECT_EQ(t.ww->wins.back().ent_index1, back);
    EXPECT(t.ww->wins.front().ent_index1 != back);
}

// The frame's right button (new API route_right): a press on a window is taken
// from the street (right_clicked); the hold is not the street's while the
// pointer stays on the windows (rmb_down, the drag pan), and is again off them.
GOC_TEST(u18_watch_right_press_is_not_the_streets) {
    U18Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto men = t.people(1);
    if (men.empty() || !t.ww->open(static_cast<std::uint32_t>(men[0]) + 1, 1024, 768, 1)) {
        std::printf("  SKIP: a watch window\n");
        return;
    }
    const auto& w = t.ww->wins[0];
    const float inx = w.x + 20.0f, iny = w.y + 60.0f;
    goc::platform::InputFrame in;
    in.right_clicked = true;
    in.rmb_down = true;
    in.mouse_x = inx;
    in.mouse_y = iny;
    in.pan_x = 7.0f;
    EXPECT(t.ww->route_right(t.fc, in));
    EXPECT(!in.right_clicked);
    EXPECT(!in.rmb_down);
    EXPECT(in.pan_x == 0.0f);
    // Held, still on the window: not the street's.
    goc::platform::InputFrame h1;
    h1.rmb_down = true;
    h1.mouse_x = inx + 5.0f;
    h1.mouse_y = iny;
    h1.pan_x = -5.0f;
    EXPECT(!t.ww->route_right(t.fc, h1));
    EXPECT(!h1.rmb_down);
    EXPECT(h1.pan_x == 0.0f);
    // Held, off the windows: the street's (its own right press starts there).
    goc::platform::InputFrame h2;
    h2.rmb_down = true;
    h2.mouse_x = 1000.0f;
    h2.mouse_y = 700.0f;
    h2.pan_x = 3.0f;
    EXPECT(!t.ww->route_right(t.fc, h2));
    EXPECT(h2.rmb_down);
    EXPECT(h2.pan_x == 3.0f);
    // Back over the window with the same hold: still the street's.
    goc::platform::InputFrame h3;
    h3.rmb_down = true;
    h3.mouse_x = inx;
    h3.mouse_y = iny;
    EXPECT(!t.ww->route_right(t.fc, h3));
    EXPECT(h3.rmb_down);
    // A press off the windows is the street's.
    goc::platform::InputFrame p2;
    p2.right_clicked = true;
    p2.rmb_down = true;
    p2.mouse_x = 1000.0f;
    p2.mouse_y = 700.0f;
    EXPECT(!t.ww->route_right(t.fc, p2));
    EXPECT(p2.right_clicked);
    EXPECT(p2.rmb_down);
}

// ---- 4. R11-NOTES (2): begin_working_week on a moved World -----------------------

// A Scene1 World moved into the optional (the tests' returns), parked in planning
// and committed before its first pump: begin_working_week re-points the systems
// itself (red before U18: the muster ran the order system through the moved-from
// World's context and segfaulted.2).
GOC_TEST(u18_begin_working_week_on_a_moved_world) {
    auto w = deep49::deep49_world();
    if (!w || !w->grid()) {
        std::printf("  SKIP: no install\n");
        return;
    }
    w->set_planning_enabled(true);
    w->enter_planning();
    EXPECT(w->planning());
    const std::vector<std::size_t> lts = goc::game::gang_roster(*w);
    const std::vector<std::size_t> pool = bk::pool_hoods(*w);
    if (lts.empty() || pool.empty()) {
        std::printf("  SKIP: no lieutenant / pool hood\n");
        return;
    }
    EXPECT_EQ(w->assign_to_team(pool[0], lts[0]), 0);
    // The hood extorts the nearest free shop to the HQ (deep49's plan, one order).
    const int hq_c = w->gangs()[0].hq_col, hq_r = w->gangs()[0].hq_row;
    const goc::core::Cell* shop = nullptr;
    for (const auto& c : w->grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.premises) continue;
        if (!shop || std::abs(c.fine_col - hq_c) + std::abs(c.fine_row - hq_r) <
                         std::abs(shop->fine_col - hq_c) + std::abs(shop->fine_row - hq_r))
            shop = &c;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    o.area.resize(static_cast<std::uint16_t>(w->grid()->fine_width()),
                  static_cast<std::uint16_t>(w->grid()->fine_height()));
    o.area.set(o.dest_col, o.dest_row);
    EXPECT_EQ(w->plan_assign(0, pool[0], o), goc::core::kRefusalNone);
    EXPECT_EQ(w->week_plan(0).entries.size(), std::size_t{1});
    w->begin_working_week();
    EXPECT(!w->planning());
    EXPECT(w->week_plan(0).entries.empty());
    // The week runs on.
    for (int i = 0; i < 40; ++i) w->advance(0.25);
    std::printf("  moved world: committed, week %u\n", w->week());
}
