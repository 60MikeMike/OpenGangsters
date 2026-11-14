// (2026-11-12): the street view's "cell centre" was not the cell's
// centre. The recode treated cell_to_iso(c, r) + (48, 16) as the middle of a
// cell's ground diamond; retail's map-to-view transform puts that point 48 px
// left of and 65 px below the real centre. So a ground
// click picked the neighbouring cell and every "centre the camera on a cell"
// was off by the same amount.
//
// Retail (unflipped 0x7380D0; the inverse 0x7381B0 and the centring 0x737F20
// agree): x = wx + wy - scrollX, y = (wy - wx) / 2 - 48 - scrollY with
// wx = 96 * col + subX, wy = 96 * row + subY; the compose is handed
// scrollY - 1 (0x5C5400), so in the view's world frame a map point is
// (wx + wy, (wy - wx) / 2 - 49). IsoView::map_to_view is that one helper.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <sstream>
#include <variant>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "game/armed_orders.h"
#include "game/frame_context.h"
#include "game/pick_mode.h"
#include "game/qa_script.h"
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

// The helper against the probe numbers of (Scene1, 1024x768,
// zoom 1, the camera on a man stood at cell (110, 90) sub (48, 48)).
GOC_TEST(u4_map_to_view_matches_the_probe) {
    float vx = 0.0f, vy = 0.0f;
    IsoView::cell_to_view(110, 90, 48, 48, vx, vy);
    EXPECT(vx == 19296.0f && vy == -1009.0f);
    // The cell centre is the same point (sub 48, 48).
    float cx = 0.0f, cy = 0.0f;
    IsoView::cell_centre_view(110, 90, cx, cy);
    EXPECT(cx == vx && cy == vy);
    // ... and is the middle of the cell's diamond: W (96(c+r), 48(r-c) - 49),
    // N (+96, -48), E (+192, 0), S (+96, +48).
    float wx = 0.0f, wy = 0.0f, nx = 0.0f, ny = 0.0f, ex = 0.0f, ey = 0.0f,
          sx = 0.0f, sy = 0.0f;
    IsoView::cell_to_view(110, 90, 0, 0, wx, wy);    // the W corner
    IsoView::cell_to_view(110, 90, 96, 0, nx, ny);   // N
    IsoView::cell_to_view(110, 90, 96, 96, ex, ey);  // E
    IsoView::cell_to_view(110, 90, 0, 96, sx, sy);   // S
    EXPECT(wx == 96.0f * 200 && wy == 48.0f * -20 - 49.0f);
    EXPECT(nx == wx + 96.0f && ny == wy - 48.0f);
    EXPECT(ex == wx + 192.0f && ey == wy);
    EXPECT(sx == wx + 96.0f && sy == wy + 48.0f);
    EXPECT((wx + ex) * 0.5f == cx && (ny + sy) * 0.5f == cy);
    // The old convention point (cell_to_iso + (48, 16)) is 48 px left of and
    // 65 px below it.
    int ax = 0, ay = 0;
    IsoView::cell_to_iso(110, 90, ax, ay);
    EXPECT(static_cast<float>(ax + 48) == cx - 48.0f);
    EXPECT(static_cast<float>(ay + 16) == cy + 65.0f);

    // Through the camera on him: he is at the screen centre; a man at
    // (111, 90) sub (0, 0) is 48 px straight above him; (112, 90) sub
    // (95, 95) is at (+286, -96). Flipped: the same points turned half a
    // turn about him.
    const float W = 1024.0f, H = 768.0f;
    for (int flip = 0; flip < 2; ++flip) {
        Camera cam;
        cam.set_focus(vx, vy);
        cam.set_flipped(flip != 0);
        const float sgn = flip ? -1.0f : 1.0f;
        float px = 0.0f, py = 0.0f;
        cam.world_to_screen(vx, vy, W, H, px, py);
        EXPECT(px == W * 0.5f && py == H * 0.5f);
        float qx = 0.0f, qy = 0.0f;
        IsoView::cell_to_view(111, 90, 0, 0, qx, qy);
        cam.world_to_screen(qx, qy, W, H, px, py);
        EXPECT(px == W * 0.5f && py == H * 0.5f - sgn * 48.0f);
        IsoView::cell_to_view(112, 90, 95, 95, qx, qy);
        cam.world_to_screen(qx, qy, W, H, px, py);
        EXPECT(px == W * 0.5f + sgn * 286.0f && py == H * 0.5f - sgn * 96.0f);
    }

    // The inverse (0x7381B0) takes the view point back to the map point.
    float mx = 0.0f, my = 0.0f;
    IsoView::view_to_map(vx, vy, mx, my);
    EXPECT(mx == 96.0f * 110 + 48 && my == 96.0f * 90 + 48);
    IsoView::view_to_map(nx, ny, mx, my);
    EXPECT(mx == 96.0f * 111 && my == 96.0f * 90);
}

namespace {

// A plain synthetic city of bw x bh blocks (5 x 5 fine cells each).
goc::core::CityGrid flat_grid(std::uint32_t bw, std::uint32_t bh) {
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

}  // namespace

// The ground pick (0x7381B0 ported): a point anywhere on a cell's diamond -
// its centre, just inside each of its four corners, just inside each edge -
// returns that cell, plain and flipped, at every zoom the street view allows
// (0.25 .. 4, StreetScreen::camera_input). The old inverse measured from the
// convention point and returned the cell one column over for the centre.
GOC_TEST(u4_ground_pick_returns_the_cell_under_the_pointer) {
    const auto grid = flat_grid(8, 8);   // 40 x 40 fine cells
    goc::assets::TileBank empty;         // the pick reads no tiles
    goc::assets::LocationsDat notpl;     // ... nor templates
    IsoView view(grid, empty, notpl);
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    const int cells[][2] = {{20, 20}, {21, 20}, {20, 21}, {7, 30},
                            {33, 4},  {0, 0},   {39, 39}, {0, 39}};
    // Map px into the cell: the centre, the four corners (W N E S) and the
    // four edge midpoints, each 3 px inside.
    const int subs[][2] = {{48, 48}, {3, 3},  {93, 3},  {93, 93}, {3, 93},
                           {48, 3},  {93, 48}, {48, 93}, {3, 48}};
    int total = 0, hits = 0;
    for (float z : {0.25f, 0.5f, 1.0f, 2.0f, 4.0f}) {
        for (int flip = 0; flip < 2; ++flip) {
            for (const auto& c : cells) {
                Camera cam;
                float fx = 0.0f, fy = 0.0f;
                // The camera on a nearby cell, so the click is off-centre.
                IsoView::cell_centre_view(c[0] + 1, c[1] - 2, fx, fy);
                cam.set_focus(fx, fy);
                cam.set_zoom(z);
                cam.set_flipped(flip != 0);
                for (const auto& s : subs) {
                    float vx = 0.0f, vy = 0.0f;
                    IsoView::cell_to_view(c[0], c[1], s[0], s[1], vx, vy);
                    float px = 0.0f, py = 0.0f;
                    cam.world_to_screen(vx, vy, static_cast<float>(fb.w),
                                        static_cast<float>(fb.h), px, py);
                    int gc = -1, gr = -1;
                    const bool ok = view.screen_to_cell(px, py, fb, cam, gc, gr);
                    ++total;
                    if (ok && gc == c[0] && gr == c[1]) {
                        ++hits;
                    } else if (total - hits <= 8) {
                        std::printf("    miss: cell (%d,%d) sub (%d,%d) zoom %.2f "
                                    "flip %d -> %s (%d,%d)\n",
                                    c[0], c[1], s[0], s[1], z, flip,
                                    ok ? "cell" : "off-map", gc, gr);
                    }
                }
            }
        }
    }
    std::printf("  %d/%d points pick their own cell\n", hits, total);
    EXPECT_EQ(hits, total);
    // The point 3 px past an edge is the neighbour's.
    Camera cam;
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(20, 20, fx, fy);
    cam.set_focus(fx, fy);
    float vx = 0.0f, vy = 0.0f, px = 0.0f, py = 0.0f;
    IsoView::cell_to_view(20, 20, 99, 48, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    int gc = -1, gr = -1;
    EXPECT(view.screen_to_cell(px, py, fb, cam, gc, gr));
    EXPECT(gc == 21 && gr == 20);
    // Off the map's top-left edge: no cell.
    IsoView::cell_centre_view(0, 0, fx, fy);
    cam.set_focus(fx, fy);
    IsoView::cell_to_view(0, 0, 48, -3, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    EXPECT(!view.screen_to_cell(px, py, fb, cam, gc, gr));
    IsoView::cell_to_view(0, 0, -3, 48, vx, vy);
    cam.world_to_screen(vx, vy, 1024.0f, 768.0f, px, py);
    EXPECT(!view.screen_to_cell(px, py, fb, cam, gc, gr));
}

namespace {

struct Box {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
    bool empty() const { return x1 < 0; }
};
Box diff_box(const Framebuffer& a, const Framebuffer& b) {
    Box m;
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

// The flipped view turns half a turn about the camera's map point, as retail's
// flipped transform and centring do (0x7380D0 / 0x737F20 with the flag: the
// centred point stays at the client centre). IsoView renders the flipped frame
// from the mirrored focus K - focus; K is the sum of a point and its mirror
// twin. With the true map points that sum is (96 (FW + FH), 48 (FH - FW) - 98);
// the old K paired the convention points (48 d + 16 each) and put the centred
// spot 130 px above the screen centre. Pin: a car facing row 4 drawn FLIPPED
// paints the art of row 12 drawn plain (isoview_flip_facing_remap); with the
// camera on the car's map point, both land on the same screen box.
GOC_TEST(u4_flipped_view_turns_about_the_map_point) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) {
        std::printf("  [skip] no palette\n");
        return;
    }
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    EXPECT(atlas && tpl && bank);
    if (!atlas || !tpl || !bank) return;
    const auto grid = flat_grid(4, 4);
    const auto car = [](std::uint8_t facing) {
        goc::core::Entity e;
        e.kind = goc::core::EntityKind::Vehicle;
        e.raw_tag = 13;
        e.fine_col = 9;
        e.fine_row = 9;
        e.sub_x = 48;
        e.sub_y = 48;
        e.sprite_row = 9;   // furniture type 9: 16-facing car
        e.facing = facing;
        return e;
    };
    goc::core::EntityStore cars4, cars12;
    cars4.add(car(4));
    cars12.add(car(12));
    const auto render = [&](const goc::core::EntityStore* ents, bool flipped) {
        IsoView view(grid, *atlas, *tpl);
        view.set_furniture(&*bank);
        if (ents) view.set_entities(ents);
        Camera cam;
        float fx = 0.0f, fy = 0.0f;
        IsoView::cell_to_view(9, 9, 48, 48, fx, fy);
        cam.set_focus(fx, fy);
        cam.set_flipped(flipped);
        Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{10, 12, 18, 255});
        view.render(fb, cam);
        return fb;
    };
    const Box bn = diff_box(render(&cars12, false), render(nullptr, false));
    const Box bf = diff_box(render(&cars4, true), render(nullptr, true));
    std::printf("  car plain [%d,%d]..[%d,%d]  flipped [%d,%d]..[%d,%d]\n", bn.x0, bn.y0,
                bn.x1, bn.y1, bf.x0, bf.y0, bf.x1, bf.y1);
    EXPECT(!bn.empty() && !bf.empty());
    if (bn.empty() || bf.empty()) return;
    // The plain car stands on the screen centre (his map point is there).
    EXPECT(bn.x0 < 320 && bn.x1 > 320 && bn.y0 < 240);
    // Same box flipped (the authored flip bias re-seats a few px).
    EXPECT(std::abs(bn.x0 - bf.x0) <= 4 && std::abs(bn.x1 - bf.x1) <= 4);
    EXPECT(std::abs(bn.y0 - bf.y0) <= 4 && std::abs(bn.y1 - bf.y1) <= 4);
}

// ---- Scene1 probes (the session's own street view) ---------------------------

namespace {

struct SceneRig {
    rev3::BookRig book;
    bool ok = false;
    explicit SceneRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr && book.world.grid() &&
             book.assets.tiles && book.assets.templates;
    }
    IsoView& view() { return *book.session->view; }
    const std::vector<goc::core::Entity>& all() const {
        return book.world.entities().all();
    }
    // The first live human-gang person with `tag` (SIZE_MAX none).
    std::size_t member(int tag) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const goc::core::Entity& e = all()[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == h &&
                e.raw_tag == tag)
                return i;
        }
        return SIZE_MAX;
    }
    void place(std::size_t i, int c, int r, int sx, int sy) {
        goc::core::Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = static_cast<std::int8_t>(sx);
        e.sub_y = static_cast<std::int8_t>(sy);
    }
    Framebuffer render(const Camera& cam) {
        Framebuffer fb;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        view().set_anim_time(book.world.sim_ticks());
        view().render(fb, cam);
        return fb;
    }
};

}  // namespace

// The probe of, plain and flipped, run on the recode: the
// camera on a man stood at (110, 90) sub (48, 48). Measured on the drawn man
// (the diff of two renders): plain, his body is on the centre column with
// his feet 11 px below the centre; the man at (111, 90) sub (0, 0) stands
// 48 px straight above him, the man at (112, 90) sub (95, 95) at (+286,
// -96) (head rows; the walker's feet can be hidden by a kerb or a front
// building, and the +3 kerb drop of 0x5C8F80 moves a man off the pavement
// quadrant). Flipped, half a turn about the focus: the same man on the same
// column, 3 px lower (the authored flip plot bias +56 against +53), the
// second man 48 px straight BELOW him, the third at (-286, +96).
GOC_TEST(u4_scene1_probe_plain_and_flipped) {
    SceneRig r("u4_probe");
    if (!r.ok) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t man = r.member(29);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    // Everyone else out of the way, so the diff of two renders is one man.
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (i != man && r.all()[i].kind == goc::core::EntityKind::Person)
            r.place(i, 2, 2, 48, 48);
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_to_view(110, 90, 48, 48, fx, fy);
    struct Spot {
        int c, r, sx, sy;
    };
    const Spot spots[] = {{110, 90, 48, 48}, {111, 90, 0, 0}, {112, 90, 95, 95}};
    Box first[2];
    for (int flip = 0; flip < 2; ++flip) {
        Camera cam;
        cam.set_focus(fx, fy);
        cam.set_flipped(flip != 0);
        r.place(man, 2, 2, 48, 48);
        const Framebuffer empty = r.render(cam);
        Box b[3];
        for (int k = 0; k < 3; ++k) {
            r.place(man, spots[k].c, spots[k].r, spots[k].sx, spots[k].sy);
            b[k] = diff_box(r.render(cam), empty);
            EXPECT(!b[k].empty());
            std::printf("  %s man at (%d,%d) sub (%d,%d): box [%d,%d]..[%d,%d] = "
                        "centre %+d,%+d..%+d,%+d\n",
                        flip ? "flipped" : "plain  ", spots[k].c, spots[k].r,
                        spots[k].sx, spots[k].sy, b[k].x0, b[k].y0, b[k].x1, b[k].y1,
                        b[k].x0 - 512, b[k].y0 - 384, b[k].x1 - 512, b[k].y1 - 384);
        }
        first[flip] = b[0];
        const int sgn = flip ? -1 : 1;
        const auto mid = [](const Box& q) { return (q.x0 + q.x1) / 2; };
        // He is on the centre column, his feet just under the centre.
        EXPECT(std::abs(mid(b[0]) - 512) <= 3);
        EXPECT(b[0].y1 - 384 >= 6 && b[0].y1 - 384 <= 18);
        // The neighbours at the probe's offsets (mirrored when flipped).
        EXPECT(std::abs(mid(b[1]) - mid(b[0])) <= 3);
        EXPECT(std::abs((b[1].y0 - b[0].y0) + sgn * 48) <= 4);
        EXPECT(std::abs((mid(b[2]) - mid(b[0])) - sgn * 286) <= 3);
        EXPECT(std::abs((b[2].y0 - b[0].y0) + sgn * 96) <= 4);
    }
    // Flipped he is the same box, 3 px lower.
    EXPECT(first[1].x0 == first[0].x0 && first[1].x1 == first[0].x1);
    EXPECT(std::abs(first[1].y0 - first[0].y0 - 3) <= 1);
}

// The HQ building, plain and flipped, with the camera on the HQ master cell's
// diamond centre (where the session parks it). Scene1's human HQ (112, 92) is
// the middle of a 3x3 built block (111..113, 91..93); the building's lowest
// drawn row is its footprint's southmost corner: plain, the S corner of
// (111, 93), 144 px below the centre (U1's probe); flipped,
// the mirror of the N corner of (113, 91), 144 px below the centre too.
GOC_TEST(u4_scene1_hq_footprint_corner_plain_and_flipped) {
    SceneRig r("u4_hq");
    if (!r.ok) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const goc::core::CityGrid& g = *r.book.world.grid();
    int hc = -1, hr = -1;
    for (const goc::core::GangDef& gd : r.book.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            hc = gd.hq_col;
            hr = gd.hq_row;
        }
    EXPECT(hc >= 0);
    if (hc < 0) return;
    // The footprint: the built cells of the 3x3 about the HQ cell.
    const auto built = [&](int c, int rr) {
        const goc::core::Cell* cell =
            g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
        return cell != nullptr && cell->type != 0;
    };
    float s_max = -1e9f, n_min = 1e9f;
    int nfoot = 0;
    for (int c = hc - 1; c <= hc + 1; ++c)
        for (int rr = hr - 1; rr <= hr + 1; ++rr) {
            if (!built(c, rr)) continue;
            ++nfoot;
            float vx = 0.0f, vy = 0.0f;
            IsoView::cell_to_view(c, rr, 0, 96, vx, vy);   // S corner
            s_max = std::max(s_max, vy);
            IsoView::cell_to_view(c, rr, 96, 0, vx, vy);   // N corner
            n_min = std::min(n_min, vy);
        }
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(hc, hr, fx, fy);
    // The building alone: the frame against the frame with its cells drawing
    // nothing at all (no levels, no props).
    goc::core::CityGrid flat = g;
    for (int c = hc - 1; c <= hc + 1; ++c)
        for (int rr = hr - 1; rr <= hr + 1; ++rr) {
            if (!built(c, rr)) continue;
            goc::core::Cell* cell =
                flat.at_mutable(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
            cell->levels.clear();
            cell->level_lifts.clear();
            cell->props.clear();
        }
    const auto frame = [&](const goc::core::CityGrid& grid, bool flipped) {
        IsoView v(grid, *r.book.assets.tiles, *r.book.assets.templates);
        Camera cam;
        cam.set_focus(fx, fy);
        cam.set_flipped(flipped);
        Framebuffer fb;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
        v.render(fb, cam);
        return fb;
    };
    std::printf("  HQ (%d,%d), %d built cells about it; footprint's lowest corner: "
                "plain centre %+.0f, flipped centre %+.0f\n",
                hc, hr, nfoot, s_max - fy, fy - n_min);
    for (int flip = 0; flip < 2; ++flip) {
        const Box b = diff_box(frame(g, flip != 0), frame(flat, flip != 0));
        EXPECT(!b.empty());
        if (b.empty()) continue;
        const float want = flip ? fy - n_min : s_max - fy;
        std::printf("  %s HQ art box [%d,%d]..[%d,%d]: lowest row centre %+d, "
                    "box mid-x centre %+d (footprint corner %+.0f)\n",
                    flip ? "flipped" : "plain  ", b.x0, b.y0, b.x1, b.y1, b.y1 - 384,
                    (b.x0 + b.x1) / 2 - 512, want);
        // On the centre column, plain or flipped.
        EXPECT(std::abs((b.x0 + b.x1) / 2 - 512) <= 2);
        // Plain: the corner to the pixel. Flipped: the ground of the cells in
        // front paints the last 12 px of the tip (both frames carry the same
        // pixels there, so the diff stops at +132); never past the corner.
        const float dy = static_cast<float>(b.y1 - 384) - want;
        if (flip)
            EXPECT(dy >= -16.0f && dy <= 2.0f);
        else
            EXPECT(std::abs(dy) <= 2.0f);
    }
}

// ---- the users of the point --------------------------------------------------

// IsoView::render_entities' fallback marker (a person with no people bank
// wired) sits on the centre of his cell's diamond.
GOC_TEST(u4_fallback_marker_on_the_diamond_centre) {
    const auto grid = flat_grid(8, 8);
    goc::assets::TileBank empty;
    goc::assets::LocationsDat notpl;
    IsoView view(grid, empty, notpl);
    goc::core::EntityStore store;
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.fine_col = 20;
    e.fine_row = 21;
    e.gang = 1;
    store.add(e);
    Camera cam;
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(20, 20, fx, fy);   // the cell above-right of his
    cam.set_focus(fx, fy);
    Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    const goc::assets::Rgba bg{1, 2, 3, 255};
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, bg);
    view.render_entities(fb, cam, store);
    Framebuffer blank = fb;
    blank.px.assign(blank.px.size(), bg);
    const Box b = diff_box(fb, blank);
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    IsoView::cell_centre_view(20, 21, cx, cy);
    cam.world_to_screen(cx, cy, 640.0f, 480.0f, sx, sy);
    std::printf("  marker [%d,%d]..[%d,%d], diamond centre (%.0f,%.0f)\n", b.x0, b.y0,
                b.x1, b.y1, sx, sy);
    EXPECT(!b.empty());
    EXPECT((b.x0 + b.x1) / 2 == static_cast<int>(sx) &&
           (b.y0 + b.y1) / 2 == static_cast<int>(sy));
}

// The rotate pivot: the glide's target is the focus that puts
// the pivot block's centre (cell c - c%5 + 2) on the client centre.
GOC_TEST(u4_rotate_glide_targets_the_block_centre) {
    SceneRig r("u4_rotate");
    if (!r.ok) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::game::ui::RooftopWindow rooftop{r.book.assets};
    goc::game::ui::CityPlanWindow city_plan{r.book.assets};
    goc::game::ui::StreetScreen street{r.book.world, *r.book.wq, r.book.assets, rooftop,
                                       city_plan};
    street.view = r.book.session->view.get();
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    Camera cam;
    float fx = 0.0f, fy = 0.0f;
    IsoView::cell_centre_view(112, 92, fx, fy);
    cam.set_focus(fx, fy);
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    // Press on the screen centre; the facade-aware pick names the cell.
    int pc = -1, pr = -1;
    EXPECT(street.view->pick_cell(512.0f, 384.0f, fb, cam, pc, pr));
    goc::game::PickMode pick = goc::game::PickRotate{};
    goc::platform::InputFrame in;
    in.clicked = true;
    in.click_x = 512.0f;
    in.click_y = 384.0f;
    street.armed_click(fc, in, pick, SIZE_MAX, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(std::holds_alternative<goc::game::PickGlide>(pick));
    if (!std::holds_alternative<goc::game::PickGlide>(pick)) return;
    const auto& g = std::get<goc::game::PickGlide>(pick);
    int bc = 0, br = 0;
    goc::game::rotate_pivot_cell(pc, pr, bc, br);
    float tx = 0.0f, ty = 0.0f;
    IsoView::cell_centre_view(bc, br, tx, ty);
    std::printf("  picked (%d,%d) -> block centre (%d,%d): glide target (%d,%d), "
                "centre (%.0f,%.0f)\n",
                pc, pr, bc, br, g.tx, g.ty, tx, ty);
    EXPECT_EQ(g.tx, static_cast<int>(tx) & ~3);
    EXPECT_EQ(g.ty, static_cast<int>(ty));
}

// The watch window's follow view (0x4A9380 L113-L135): his map point sits
// 48 view px below the client centre, plain and flipped.
GOC_TEST(u4_watch_follow_puts_his_map_point_48px_below_centre) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.fine_col = 110;
    e.fine_row = 90;
    e.sub_x = 30;
    e.sub_y = 61;
    float mx = 0.0f, my = 0.0f;
    IsoView::cell_to_view(110, 90, 30, 61, mx, my);
    for (int flip = 0; flip < 2; ++flip)
        for (float z : {1.0f, 2.0f}) {
            float fx = 0.0f, fy = 0.0f;
            goc::game::ui::WatchWindows::follow_focus(e, flip != 0, fx, fy);
            Camera cam;
            cam.set_focus(fx, fy);
            cam.set_zoom(z);   // the chrome scale S
            cam.set_flipped(flip != 0);
            float sx = 0.0f, sy = 0.0f;
            cam.world_to_screen(mx, my, 124.0f * z, 239.0f * z, sx, sy);
            EXPECT(sx == 62.0f * z);
            EXPECT(sy == (119.5f + 48.0f) * z);
        }
}

// The qa script's camera ops aim at the true point: clickent puts the
// camera on the target's map point (on his drawn body; the armed pick takes
// the man drawn under the press) and clicks the centre; camunit centres on
// the unit's map point.
GOC_TEST(u4_qa_clickent_and_camunit_aim_at_the_map_point) {
    SceneRig r("u4_qa");
    if (!r.ok) {
        std::puts("  [skip] no GOG install");
        return;
    }
    std::istringstream src("clickent rival\ncamunit\n");
    goc::game::QaScript qa;
    qa.set_steps(goc::game::parse_qa_script(src));
    const std::size_t unit = r.member(29);
    goc::game::QaHooks hooks;
    hooks.popup_unit = [unit] { return unit; };
    Camera cam;
    bool running = true;
    goc::platform::InputFrame in;
    goc::game::QaScript::Frame f{in, cam, 640, 480, r.book.world, running};
    qa.step(f, hooks);   // clickent rival
    EXPECT(in.clicked && in.click_x == 320.0f && in.click_y == 240.0f);
    bool on_a_rival = false;
    for (const goc::core::Entity& e : r.all()) {
        if (e.kind != goc::core::EntityKind::Person || !e.on_map() || e.gang < 0 ||
            e.gang == r.book.human())
            continue;
        float vx = 0.0f, vy = 0.0f;
        IsoView::cell_to_view(e.fine_col, e.fine_row, e.sub_x, e.sub_y, vx, vy);
        if (vx == cam.x() && vy == cam.y()) on_a_rival = true;
    }
    EXPECT(on_a_rival);
    goc::platform::InputFrame in2;
    goc::game::QaScript::Frame f2{in2, cam, 640, 480, r.book.world, running};
    qa.step(f2, hooks);  // camunit
    EXPECT(unit != SIZE_MAX);
    if (unit == SIZE_MAX) return;
    const goc::core::Entity& u = r.all()[unit];
    float vx = 0.0f, vy = 0.0f;
    IsoView::cell_to_view(u.fine_col, u.fine_row, u.sub_x, u.sub_y, vx, vy);
    EXPECT(cam.x() == vx && cam.y() == vy);
}
