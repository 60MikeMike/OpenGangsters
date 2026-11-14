// (2026-11-12): the street view's draws that still used the old
// map-point convention and the scroll /
// pick / watch-window rules next to them.
//
//  1. The cut-away band is retail's integer wedge (0x5C5400 step 2, the
//     eighths 0x5C2B20, the block test 0x5C7430 L189-283): the apexes are
//     the map points under client points of the OUTER window height
//     (0x7074E0 -> 0x738490), measured from the client top (screen row 45).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "game/armed_orders.h"
#include "game/frame_context.h"
#include "game/pick_mode.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "game/ui/watch_windows.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

namespace {

std::optional<goc::core::CityGrid> u5_load_grid(const char* scene) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::ifstream f(root / "Scenarios" / (std::string(scene) + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    const goc::data::Bytes raw((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

struct U5Art {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    bool ok = false;
    U5Art() {
        const fs::path root = fs::path(GOC_GAME_ROOT);
        std::error_code ec;
        if (!fs::is_directory(root / "Graphics", ec)) return;
        pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
        if (!pal) return;
        atlas = goc::assets::TileBank::load_locations(
            (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
        tpl = goc::assets::LocationsDat::load(
            (root / "Graphics" / "Map Graphics" / "locations.dat").string());
        ok = atlas && tpl;
    }
};

std::size_t u5_diff_px(const Framebuffer& a, const Framebuffer& b) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g || a.px[i].b != b.px[i].b) ++n;
    return n;
}

// A Scene1 block with tall built cells, near the middle of the map.
bool u5_tall_block(const goc::core::CityGrid& g, int& bc, int& br) {
    const int bw = static_cast<int>(g.width()), bh = static_cast<int>(g.height());
    for (int rad = 0; rad < std::max(bw, bh); ++rad)
        for (int y = bh / 2 - rad; y <= bh / 2 + rad; ++y)
            for (int x = bw / 2 - rad; x <= bw / 2 + rad; ++x) {
                if (x < 0 || y < 0 || x >= bw || y >= bh) continue;
                int tall = 0;
                bool opt_out = false;
                for (int k = 0; k < 25; ++k) {
                    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x * 5 + k % 5),
                                                    static_cast<std::uint32_t>(y * 5 + k / 5));
                    if (!c) continue;
                    if (c->block_no_cut) opt_out = true;
                    if (c->type != 0 && c->levels.size() >= 3) ++tall;
                }
                if (!opt_out && tall >= 8) {
                    bc = x;
                    br = y;
                    return true;
                }
            }
    return false;
}

}  // namespace

// Item 1, the band through a render. Only block B may cut (every other cell
// opts out, block byte +0x78), and the camera sits on B's centre column with
// its map point d map px above (d < 0) or below B's centre: B is drawn whole
// when it is not in the band. Retail at 1024 x 768 (viewH = the OUTER
// window, 768: fNear = 345, fFar = 844; client 1016 x 719 under the 45 px
// title + strip): plain, nY = scrollY + 345 + 48 = Y - 14 (Y = the focus's
// map Y) with c 2 px right of the centre column, so B is in front of the
// band (inside V(near)) while d <= -16; flipped, nY = Y + 14 and B is in
// front while d >= 16. The old band counted 0.45 * fb.h from cam.y -
// fb.h / 2 and its edge fell at d = -39.4 / +39.4: 23.4 px further out on
// the centre column (its apex row 25.4 px off).
GOC_TEST(u5_cutaway_band_is_retails_wedge_render) {
    U5Art art;
    auto grid = u5_load_grid("Scene1");
    if (!art.ok || !grid) {
        std::puts("  [skip] no GOG install");
        return;
    }
    int bc = -1, br = -1;
    EXPECT(u5_tall_block(*grid, bc, br));
    if (bc < 0) return;
    for (goc::core::Cell& c : grid->cells_mutable())
        if (c.fine_col / 5 != bc || c.fine_row / 5 != br) c.block_no_cut = 1;
    IsoView view(*grid, *art.atlas, *art.tpl);
    const int bu = 480 * bc + 240, bv = 480 * br + 240;
    const float bx = static_cast<float>(bu + bv);
    const float by = static_cast<float>((bv - bu) / 2);   // B's centre, map Y
    const auto frame = [&](float d, bool flip, bool cut) {
        Camera cam;
        // The focus's map Y is the view y + 49: Y = by - d.
        cam.set_focus(bx, by - d - 49.0f);
        cam.set_flipped(flip);
        view.set_cutaway(cut);
        Framebuffer fb;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        view.render(fb, cam);
        return fb;
    };
    const auto cut_px = [&](float d, bool flip) {
        return u5_diff_px(frame(d, flip, true), frame(d, flip, false));
    };
    struct Probe {
        float d;
        bool flip;
        bool whole;
    };
    const Probe probes[] = {{-40.0f, false, true}, {-20.0f, false, true},
                            {-16.0f, false, true}, {-15.0f, false, false},
                            {0.0f, false, false},  {40.0f, true, true},
                            {20.0f, true, true},   {16.0f, true, true},
                            {15.0f, true, false},  {-10.0f, true, false}};
    std::printf("  block (%d,%d), centre map Y %.0f\n", bc, br, by);
    for (const Probe& p : probes) {
        const std::size_t n = cut_px(p.d, p.flip);
        std::printf("  %s d %+.0f: cut-vs-whole %zu px (want %s)\n",
                    p.flip ? "flipped" : "plain  ", p.d, n, p.whole ? "whole" : "cut");
        if (p.whole)
            EXPECT_EQ(n, std::size_t{0});
        else
            EXPECT(n > 200u);
    }
}

// Item 1, the wedge's integers against retail's arithmetic (0x5C5400 L66-L100,
// 0x5C2B20, 0x737F20), plain / flipped street and the watch window's single V.
GOC_TEST(u5_cut_wedge_integers_match_retail) {
    Camera cam;
    cam.set_focus(10000.0f, 500.0f);   // map point X = 10000, Y = 549
    Camera::ComposeWindow street;
    street.view_w = 1024;
    street.view_h = 768;
    street.client_w = 1016;
    street.client_h = 719;
    cam.set_compose_window(street);
    // scrollX 9492, scrollY 142: nY 535, fY 1034, c 5002.
    IsoView::CutWedge w = IsoView::cut_wedge(cam, 1024, 768);
    EXPECT(w.u_near == 4467 && w.v_near == 5537 && w.u_far == 3968 && w.v_far == 6036);
    EXPECT(w.u_34 == 4092 && w.v_34 == 5911 && w.u_78 == 4030 && w.v_78 == 5973);
    // An unset window is the same full-screen street window.
    Camera bare;
    bare.set_focus(10000.0f, 500.0f);
    const IsoView::CutWedge wb = IsoView::cut_wedge(bare, 1024, 768);
    EXPECT(wb.u_near == w.u_near && wb.v_far == w.v_far && wb.v_78 == w.v_78);
    // Flipped: scrollX 10508, scrollY 1052: nY 563, fY 64, c 4998.
    cam.set_flipped(true);
    w = IsoView::cut_wedge(cam, 1024, 768);
    EXPECT(w.flip);
    EXPECT(w.u_near == 4435 && w.v_near == 5561 && w.u_far == 4934 && w.v_far == 5062);
    EXPECT(w.u_34 == 4809 && w.v_34 == 5186 && w.u_78 == 4871 && w.v_78 == 5124);
    // The watch window (0x4A8D10: rebuildPick 0, viewW / viewH = its client):
    // the apex is the camera's map point itself (fNear = h / 2).
    Camera watch;
    watch.set_focus(10000.0f, 500.0f);
    Camera::ComposeWindow ww;
    ww.view_w = ww.client_w = 124;
    ww.view_h = ww.client_h = 239;
    ww.band = false;
    watch.set_compose_window(ww);
    w = IsoView::cut_wedge(watch, 124 * 2, 239 * 2);
    EXPECT(!w.band && w.u_near == 4451 && w.v_near == 5549);
    // L267-276: inside iff u_near > bu && v_near < bv, ring 0.
    EXPECT_EQ(IsoView::cut_ring(w, 40, 60), 0);    // bu 4080, bv 6000
    EXPECT_EQ(IsoView::cut_ring(w, 50, 60), -1);   // bu 5040
    EXPECT_EQ(IsoView::cut_ring(w, 40, 50), -1);   // bv 5040
}

// ---- item 2: the territory overlay -----------------------------------------

namespace {

// A plain synthetic city of bw x bh blocks (5 x 5 fine cells each).
goc::core::CityGrid u5_flat_grid(std::uint32_t bw, std::uint32_t bh) {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            goc::core::Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return goc::core::CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
}

struct U5Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < 0; }
};
U5Box u5_diff_box(const Framebuffer& a, const Framebuffer& b) {
    U5Box m;
    for (int y = 0; y < a.h; ++y)
        for (int x = 0; x < a.w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * a.w + x;
            if (a.px[i].r == b.px[i].r && a.px[i].g == b.px[i].g && a.px[i].b == b.px[i].b)
                continue;
            m.x0 = std::min(m.x0, x);
            m.y0 = std::min(m.y0, y);
            m.x1 = std::max(m.x1, x);
            m.y1 = std::max(m.y1, y);
        }
    return m;
}

}  // namespace

// The street-tier borders (a recode stand-in: retail draws no territory in
// the street view) and the medium-tier wash lie on the claimed block's
// diamond as retail's transform places it (0x7380D0): block
// (3, 3) spans map (1440..1920)^2, its diamond W corner at view
// (2880, -49), N (3360, -289), E (3840, -49), S (3360, 191), centre
// (3360, -49). The old projection left out the - 49 (borders and wash 49 px
// below the blocks).
GOC_TEST(u5_territory_overlay_on_the_block_diamond) {
    auto grid = u5_flat_grid(8, 8);
    (*grid.block_claims_mutable(3, 3))[0] = 200;   // gang 0 alone
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    IsoView view(grid, empty, notpl);
    const goc::assets::Rgba bg{10, 12, 18, 255};
    for (float z : {1.0f, 0.5f}) {   // border tier, wash tier
        for (int flip = 0; flip < 2; ++flip) {
            Camera cam;
            cam.set_focus(3360.0f, -49.0f);   // the block's centre
            cam.set_zoom(z);
            cam.set_flipped(flip != 0);
            const auto frame = [&](bool on) {
                view.set_territory_overlay(on);
                Framebuffer fb;
                fb.w = 1024;
                fb.h = 768;
                fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, bg);
                view.render(fb, cam);
                return fb;
            };
            const U5Box b = u5_diff_box(frame(true), frame(false));
            std::printf("  zoom %.1f %s: overlay box [%d,%d]..[%d,%d], mid (%d,%d)\n", z,
                        flip ? "flipped" : "plain  ", b.x0, b.y0, b.x1, b.y1,
                        (b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2);
            EXPECT(!b.empty());
            if (b.empty()) continue;
            // Centred on the block's centre, which the camera puts on the
            // screen centre (512, 384) in both modes; the diamond is
            // 960 x 480 map-view px (times the zoom).
            EXPECT(std::abs((b.x0 + b.x1) / 2 - 512) <= 3);
            EXPECT(std::abs((b.y0 + b.y1) / 2 - 384) <= 3);
            EXPECT(std::abs((b.y1 - b.y0) - static_cast<int>(480.0f * z)) <= 6);
        }
    }
}

// ---- item 3: the watch window's own flip --------------------------------------

// 0x4A9380 L80-L111 (every frame of a street-mode watch window, from its draw
// 0x4A8D10): a built cell (vt+0x20 != 0) at col - 1 or row + 1 next to the
// man sets the window's flip (this[79] = +0x13C), one at col + 1 or row - 1
// clears it, in that order (the last wins); with none of the four, the same
// test at distance 2; with none at all, the flag stays.
GOC_TEST(u5_watch_window_flips_from_the_built_cells_around_him) {
    rev3::BookRig rig("u5_watch_flip");
    if (!rig.load() || !rig.session->view || !rig.world.grid()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const goc::core::CityGrid& g = *rig.world.grid();
    const auto built = [&](int c, int r) {
        const goc::core::Cell* cell =
            g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return cell != nullptr && cell->type != 0;
    };
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    // Ground cells with exactly one built neighbour among the four: W (col - 1)
    // and E (col + 1); and one with no built cell within 2.
    int wc = -1, wr = -1, ec = -1, er = -1, nc = -1, nr = -1;
    for (int r = 3; r < fh - 3; ++r)
        for (int c = 3; c < fw - 3; ++c) {
            if (built(c, r)) continue;
            const bool w = built(c - 1, r), e = built(c + 1, r), s = built(c, r + 1),
                       n = built(c, r - 1);
            if (w && !e && !s && !n && wc < 0) {
                wc = c;
                wr = r;
            }
            if (e && !w && !s && !n && ec < 0) {
                ec = c;
                er = r;
            }
            if (!w && !e && !s && !n && !built(c - 2, r) && !built(c + 2, r) &&
                !built(c, r + 2) && !built(c, r - 2) && nc < 0) {
                nc = c;
                nr = r;
            }
        }
    EXPECT(wc >= 0 && ec >= 0 && nc >= 0);
    if (wc < 0 || ec < 0 || nc < 0) return;
    std::size_t man = SIZE_MAX;
    const auto& all = rig.world.entities().all();
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].on_map())
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    goc::game::ui::WatchWindows ww(rig.world, rig.assets, *rig.wq, rig.session->view);
    EXPECT(ww.open(static_cast<std::uint32_t>(man) + 1, 1024, 768, 1));
    if (ww.wins.empty()) return;
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const auto stand = [&](int c, int r) {
        goc::core::Entity& e = rig.ent(man);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    };
    stand(wc, wr);   // a building at col - 1: flip
    ww.draw(fc);
    std::printf("  built W of (%d,%d): flipped %d\n", wc, wr, ww.wins[0].flipped ? 1 : 0);
    EXPECT(ww.wins[0].flipped);
    stand(nc, nr);   // nothing within 2: the flag stays
    ww.draw(fc);
    EXPECT(ww.wins[0].flipped);
    stand(ec, er);   // a building at col + 1: unflip
    ww.draw(fc);
    std::printf("  built E of (%d,%d): flipped %d\n", ec, er, ww.wins[0].flipped ? 1 : 0);
    EXPECT(!ww.wins[0].flipped);
}

// The same rule on a synthetic grid, every arm: the order of the four tests
// (the last hit wins), distance 2 only without a distance-1 hit, the map's
// edge (no cell: no hit).
GOC_TEST(u5_watch_follow_flip_rule) {
    using goc::game::ui::WatchWindows;
    const auto make = [](std::initializer_list<std::pair<int, int>> built) {
        auto g = u5_flat_grid(8, 8);   // 40 x 40 fine cells, all ground
        for (const auto& b : built)
            g.at_mutable(static_cast<std::uint32_t>(b.first),
                         static_cast<std::uint32_t>(b.second))
                ->type = 1;
        return g;
    };
    EXPECT(WatchWindows::follow_flip(make({{19, 20}}), 20, 20, false));    // col - 1
    EXPECT(!WatchWindows::follow_flip(make({{21, 20}}), 20, 20, true));    // col + 1
    EXPECT(WatchWindows::follow_flip(make({{20, 21}}), 20, 20, false));    // row + 1
    EXPECT(!WatchWindows::follow_flip(make({{20, 19}}), 20, 20, true));    // row - 1
    // Order: col - 1 then col + 1 -> 0; col + 1 then row + 1 -> 1.
    EXPECT(!WatchWindows::follow_flip(make({{19, 20}, {21, 20}}), 20, 20, true));
    EXPECT(WatchWindows::follow_flip(make({{21, 20}, {20, 21}}), 20, 20, false));
    EXPECT(!WatchWindows::follow_flip(make({{20, 21}, {20, 19}}), 20, 20, true));
    // Distance 2 only when distance 1 has nothing.
    EXPECT(WatchWindows::follow_flip(make({{18, 20}}), 20, 20, false));
    EXPECT(!WatchWindows::follow_flip(make({{22, 20}}), 20, 20, true));
    EXPECT(WatchWindows::follow_flip(make({{19, 20}, {22, 20}}), 20, 20, false));
    // Nothing within 2: unchanged.
    EXPECT(WatchWindows::follow_flip(make({{23, 20}}), 20, 20, true));
    EXPECT(!WatchWindows::follow_flip(make({{23, 20}}), 20, 20, false));
    // At the map's edge: no cell at col - 1, the row + 1 builder decides.
    EXPECT(WatchWindows::follow_flip(make({{0, 1}}), 0, 0, false));
    EXPECT(!WatchWindows::follow_flip(make({}), 0, 0, false));
}

// ---- item 4: the street scroll clamp ------------------------------------------

// No viewport-box stage: a focus over the map near its W corner (cell (2, 2)'s
// diamond centre, 432 px from the corner on screen) stays where it is. The
// old first stage (Camera::clamp_focus over the projected extent box) pushed
// the screen centre at least half a screen (512 px) in from the box's left
// edge; retail clamps the map point only.
GOC_TEST(u5_street_scroll_has_no_viewport_box_stage) {
    rev3::BookRig rig("u5_nobox");
    if (!rig.load() || !rig.session->view || !rig.world.grid()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::game::ui::RooftopWindow rooftop{rig.assets};
    goc::game::ui::CityPlanWindow city_plan{rig.assets};
    goc::game::ui::StreetScreen street{rig.world, *rig.wq, rig.assets, rooftop, city_plan};
    street.view = rig.session->view.get();
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const int cells[][2] = {{2, 2}, {2, 157}, {197, 2}, {197, 157}, {100, 1}};
    for (const auto& c : cells) {
        float vx = 0.0f, vy = 0.0f;
        IsoView::cell_centre_view(c[0], c[1], vx, vy);
        cam.set_focus(vx, vy);
        street.clamp_camera(fc);
        std::printf("  cell (%d,%d) centre (%.0f,%.0f) -> (%.3f,%.3f)\n", c[0], c[1], vx, vy,
                    cam.x(), cam.y());
        EXPECT(std::abs(cam.x() - vx) < 0.01f && std::abs(cam.y() - vy) < 0.01f);
    }
}

// ---- item 4b: stage 2 on retail's rectangle ---------------------------------------

// Retail clamps only the map point under the client centre, to the street
// view's rectangle this[75..78] = {0, 0, 480 * blocksW, 480 * blocksH} (the
// ctor 0x706E30; 0x7079B0 drag pan, 0x7078E0, 0x7090C0 centre-on; the high
// bound is inclusive: cmp / jle at 0x707A9D, 0x70793E, 0x7090EE), re-centring
// through 0x737F20 only when it clamped. So the screen centre reaches the
// map's corner and stops there; no viewport-box stage keeps the void off the
// screen.
GOC_TEST(u5_street_scroll_reaches_the_corner_and_stops) {
    rev3::BookRig rig("u5_clamp");
    if (!rig.load() || !rig.session->view || !rig.world.grid()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::game::ui::RooftopWindow rooftop{rig.assets};
    goc::game::ui::CityPlanWindow city_plan{rig.assets};
    goc::game::ui::StreetScreen street{rig.world, *rig.wq, rig.assets, rooftop, city_plan};
    street.view = rig.session->view.get();
    const int fw = static_cast<int>(rig.world.grid()->fine_width());
    const int fh = static_cast<int>(rig.world.grid()->fine_height());
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    struct Case {
        int wx, wy;       // the focus's map point
        int cwx, cwy;     // where retail leaves it
    };
    const int W = 96 * fw, H = 96 * fh;
    const Case cases[] = {
        {0, 0, 0, 0},                 // the W corner: stays
        {W, H, W, H},                 // the E corner (inclusive bound): stays
        {0, H, 0, H},                 // S
        {W, 0, W, 0},                 // N
        {-500, -700, 0, 0},           // past the W corner: back onto it
        {W + 300, H / 2, W, H / 2},   // past the NE edge: onto it
        {W / 2, -96, W / 2, 0},       // past the NW edge
    };
    for (const Case& k : cases) {
        float vx = 0.0f, vy = 0.0f;
        IsoView::map_to_view(k.wx, k.wy, vx, vy);
        cam.set_focus(vx, vy);
        street.clamp_camera(fc);
        float ex = 0.0f, ey = 0.0f;
        IsoView::map_to_view(k.cwx, k.cwy, ex, ey);
        std::printf("  map (%d,%d) -> focus (%.1f,%.1f), want (%.1f,%.1f)\n", k.wx, k.wy,
                    cam.x(), cam.y(), ex, ey);
        // The re-centre keeps scrollX & ~3 (0x707ADF): within 3 px in x.
        EXPECT(std::abs(cam.x() - ex) <= 3.0f && cam.y() == ey);
    }
}

// A focus already on the map is left alone, bit for bit: retail re-centres
// only when the centre clamped (0x7079B0 L50-L74). The old clamp round-tripped
// every focus through floats (-944 came back -944.00024).
GOC_TEST(u5_street_scroll_clamp_leaves_an_onmap_focus_alone) {
    const float pts[][2] = {{19296.0f, -1009.0f}, {19297.0f, -944.0f}, {15360.0f, -944.0f},
                            {12345.0f, 678.0f},   {9600.0f, -2049.5f}, {20000.25f, 100.75f}};
    int moved = 0;
    for (const auto& p : pts) {
        float x = p[0], y = p[1];
        IsoView::clamp_focus_to_grid(x, y, 200, 160);
        if (x != p[0] || y != p[1]) {
            ++moved;
            std::printf("  (%.2f, %.2f) -> (%.5f, %.5f)\n", p[0], p[1], x, y);
        }
    }
    EXPECT_EQ(moved, 0);
}

// ---- item 5: the ground pick at the map's top / left edges -----------------------

// Retail's pointer-cell is (map px) / 96 with C's truncating divide (0x708470
// L82-83 after 0x7381B0; the title 0x7074E0 L72-74), so a pointer up to one
// cell off the top or left edge (map px -95..-1) names the edge cell: the
// title shows it, a move-to order (mode 3, 0x708470: bounds test on the
// truncated cell, then the target) goes to it, and the rotate pivot (0x709380
// L874-877, no bounds test at all) glides to its block.
GOC_TEST(u5_pointer_just_off_the_top_left_edge_is_the_edge_cell) {
    rev3::BookRig rig("u5_edge_pick");
    if (!rig.load() || !rig.session->view || !rig.world.grid()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    IsoView& view = *rig.session->view;
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    Camera cam;
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(30, 0, fx, fy);
    cam.set_focus(fx, fy);
    // Map point (96 * 30 + 48, -40): 40 px off the row-0 edge, cell (30, 0).
    float vx = 0.0f, vy = 0.0f, px = 0.0f, py = 0.0f;
    IsoView::map_to_view(96 * 30 + 48, -40, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    int tc = -9, tr = -9;
    view.screen_to_fine(px, py, fb, cam, tc, tr);
    std::printf("  pointer at map (2928, -40): title cell (%d,%d)\n", tc, tr);
    EXPECT(tc == 30 && tr == 0);
    // ... and off the col-0 edge.
    float gx = 0.0f, gy = 0.0f;
    IsoView::cell_centre_view(0, 30, gx, gy);
    Camera cam2;
    cam2.set_focus(gx, gy);
    IsoView::map_to_view(-1, 96 * 30 + 10, vx, vy);
    cam2.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    view.screen_to_fine(px, py, fb, cam2, tc, tr);
    EXPECT(tc == 0 && tr == 30);
    // A full cell off stays off (-96 / 96 = -1).
    IsoView::map_to_view(96 * 30 + 48, -96, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    view.screen_to_fine(px, py, fb, cam, tc, tr);
    EXPECT(tr == -1);

    // Mode 3 (move to cell) on the strip: issued to the edge cell.
    goc::game::ui::RooftopWindow rooftop{rig.assets};
    goc::game::ui::CityPlanWindow city_plan{rig.assets};
    goc::game::ui::StreetScreen street{rig.world, *rig.wq, rig.assets, rooftop, city_plan};
    street.view = &view;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    std::size_t actor = SIZE_MAX;
    const auto& all = rig.world.entities().all();
    for (std::size_t i = 0; i < all.size() && actor == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == rig.human())
            actor = i;
    EXPECT(actor != SIZE_MAX);
    if (actor == SIZE_MAX) return;
    IsoView::map_to_view(96 * 30 + 48, -40, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = px;
    in.click_y = py;
    goc::game::PickMode pick = goc::game::PickArmed{3};
    rig.cues.rows.clear();
    street.armed_click(fc, in, pick, actor, 1.0f, rig.cmd, rig.cues);
    const bool clicked = !rig.cues.rows.empty() &&
                         rig.cues.rows.back() == goc::game::ui::UiCue::Click;
    std::printf("  mode 3 on the strip: %s\n", clicked ? "issued" : "denied");
    EXPECT(clicked);
    // The rotate pivot on the strip glides (block of cell (30, 0): centre
    // cell (32, 2)).
    goc::game::PickMode rot = goc::game::PickRotate{};
    street.armed_click(fc, in, rot, SIZE_MAX, 1.0f, rig.cmd, rig.cues);
    EXPECT(std::holds_alternative<goc::game::PickGlide>(rot));
    if (const auto* gl = std::get_if<goc::game::PickGlide>(&rot)) {
        float bx = 0.0f, by = 0.0f;
        IsoView::cell_centre_view(32, 2, bx, by);
        EXPECT_EQ(gl->tx, static_cast<int>(bx) & ~3);
        EXPECT_EQ(gl->ty, static_cast<int>(by));
    }
}
