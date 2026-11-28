// (2026-11-16): the watch window's 101 Change View and its mini map
// (UI-WATCHSTRIP-101).
//
//  1. 101 'e' toggles +332 (0x4A97F0 L131-133); set, the client draws the
//     0x4A9F60 mini map in place of the street and face 101 (fr 31, slot 1)
//     is not drawn (0x4A8D10 L37-41, L59-60). A second press restores the
//     street.
//  2. The mini map is centred on the follow target by 0x4A9380's +332 arm
//     (20 * cell + sub / 5 - view / 2) and marks the watched man with an 8x8
//     2-px rect at the cell's left + sub / 5 - 4 (0x4A9F60 L606-613): for a
//     man on foot that is the view's (w / 2 - 4, h / 2 - 4).
//  3. The rect's colour is the base window's 400 ms cycle (0x7368C0):
//     177 / 182.
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "game/frame_context.h"
#include "game/ui/watch_windows.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

using goc::assets::Rgba;
using goc::present::Camera;
using goc::present::Framebuffer;

namespace {

bool same(const Rgba& a, const Rgba& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// A living person on a street cell off the el-rail with no other entity
// within 2 cells, so no other sprite can touch the marker (SIZE_MAX none).
std::size_t u14_lone_man(rev3::BookRig& r) {
    const goc::core::CityGrid& g = *r.world.grid();
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        const goc::core::Cell* c = g.at(e.fine_col, e.fine_row);
        if (c == nullptr || c->type != 0) continue;
        // Off the el-rail deck (drawn after the mobile pass).
        bool rail = false;
        for (int dc = -1; dc <= 1; ++dc)
            for (int dr = -1; dr <= 1; ++dr) {
                const goc::core::Cell* n = g.at(static_cast<std::uint32_t>(e.fine_col + dc),
                                                static_cast<std::uint32_t>(e.fine_row + dr));
                if (n != nullptr && n->ground_overlay != 0xFF) rail = true;
            }
        if (rail) continue;
        bool alone = true;
        for (std::size_t k = 0; k < all.size() && alone; ++k) {
            if (k == i) continue;
            const int dc = std::abs(static_cast<int>(all[k].fine_col) - e.fine_col);
            const int dr = std::abs(static_cast<int>(all[k].fine_row) - e.fine_row);
            if (dc <= 2 && dr <= 2) alone = false;
        }
        if (alone) return i;
    }
    return SIZE_MAX;
}

struct U14Win {
    rev3::BookRig rig{"u14_watch"};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    std::unique_ptr<goc::game::ui::WatchWindows> ww;
    std::size_t man = SIZE_MAX;
    bool ok = false;
    U14Win() {
        if (!rig.load() || !rig.session->view || !rig.world.grid()) return;
        man = u14_lone_man(rig);
        if (man == SIZE_MAX) return;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        ww = std::make_unique<goc::game::ui::WatchWindows>(rig.world, rig.assets, *rig.wq,
                                                           rig.session->view);
        ok = ww->open(static_cast<std::uint32_t>(man) + 1, 1024, 768, 1);
    }
    const goc::game::ui::WatchWin& w() const { return ww->wins[0]; }
    int cx0() const { return static_cast<int>(w().x) + 4; }
    int cy0() const { return static_cast<int>(w().y) + 21; }
    void draw() {
        fb.px.assign(fb.px.size(), Rgba{0, 0, 0, 255});
        ww->draw(fc);
    }
    // The client (strip + view) as a pixel copy.
    std::vector<Rgba> client() const {
        std::vector<Rgba> out;
        for (int y = 0; y < w().ch; ++y)
            for (int x = 0; x < w().cw; ++x)
                out.push_back(fb.px[static_cast<std::size_t>(cy0() + y) * fb.w + cx0() + x]);
        return out;
    }
    // Press strip slot `id` (100..104) at its centre.
    void press(int id) {
        ww->click(fc, static_cast<float>(cx0() + 24 * (id - 100) + 12),
                  static_cast<float>(cy0() + 12));
    }
    // Count the marker ring pixels of colour `col` (the 2-px border of the
    // 8x8 rect at view (x, y)).
    int ring(int x, int y, const Rgba& col) const {
        // U15 (main's approval): the order band sits between the strip and the view for a
        // local-gang 27..31 man (0x4A91C0 L51-78, 0x4AB250, 0x4A8D10 L31-35.1).
        const int band = goc::game::ui::WatchWindows::has_band(rig.world, man) && rig.assets.tip_font
                             ? rig.assets.tip_font->line_height()
                             : 0;
        const int vx = cx0() + x, vy = cy0() + goc::game::ui::WatchWindows::kStripH + band + y;
        int n = 0;
        for (int yy = 0; yy < 8; ++yy)
            for (int xx = 0; xx < 8; ++xx) {
                if (xx >= 2 && xx < 6 && yy >= 2 && yy < 6) continue;
                if (same(fb.px[static_cast<std::size_t>(vy + yy) * fb.w + vx + xx], col)) ++n;
            }
        return n;
    }
};

}  // namespace

// 1. 101 toggles the client (red before U14: the press did nothing).
GOC_TEST(u14_strip_101_toggles_the_client) {
    U14Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene / lone man\n");
        return;
    }
    t.draw();
    const std::vector<Rgba> street = t.client();
    t.press(101);
    t.draw();
    const std::vector<Rgba> map = t.client();
    const int cw = t.w().cw;
    int strip_diff_slot1 = 0, strip_diff_other = 0, view_diff = 0;
    for (std::size_t i = 0; i < street.size(); ++i) {
        if (same(street[i], map[i])) continue;
        const int x = static_cast<int>(i) % cw, y = static_cast<int>(i) / cw;
        if (y < goc::game::ui::WatchWindows::kStripH)
            ++(x >= 24 && x < 48 ? strip_diff_slot1 : strip_diff_other);
        else
            ++view_diff;
    }
    std::printf("  101 press: view px changed %d, strip slot 1 %d, other strip %d\n",
                view_diff, strip_diff_slot1, strip_diff_other);
    EXPECT(view_diff > 0);            // the mini map replaced the street
    EXPECT(strip_diff_slot1 > 0);     // face 101 is not drawn in the map mode
    EXPECT_EQ(strip_diff_other, 0);   // the other faces are mode-independent
    t.press(101);
    t.draw();
    const std::vector<Rgba> back = t.client();
    int back_diff = 0;
    for (std::size_t i = 0; i < street.size(); ++i)
        if (!same(street[i], back[i])) ++back_diff;
    EXPECT_EQ(back_diff, 0);          // the second press restores the street
}

// 2. The marker sits at retail's position, the view centre less 4, in the
// cycle's first colour (177) before any update ran (red before U14).
GOC_TEST(u14_mini_map_marks_the_watched_man_at_the_centre) {
    U14Win t;
    if (!t.ok || !t.rig.assets.pal) {
        std::printf("  SKIP: no assets / scene / lone man\n");
        return;
    }
    t.press(101);
    t.draw();
    const auto& pal = *t.rig.assets.pal;
    const int vw = t.w().cw, vh = t.w().ch - goc::game::ui::WatchWindows::kStripH;
    const int mx = vw / 2 - 4, my = vh / 2 - 4;
    const int hit = t.ring(mx, my, pal[177]);
    std::printf("  man %zu at (%d,%d)+(%d,%d): view %dx%d, ring at (%d,%d) %d / 48 px\n", t.man,
                t.rig.ent(t.man).fine_col, t.rig.ent(t.man).fine_row, t.rig.ent(t.man).sub_x,
                t.rig.ent(t.man).sub_y, vw, vh, mx, my, hit);
    EXPECT_EQ(hit, 48);
    // One pixel off in either axis is not the ring.
    EXPECT(t.ring(mx + 1, my, pal[177]) < 48);
    EXPECT(t.ring(mx, my + 1, pal[177]) < 48);
}

// 3. The camera rule and the colour cycle (new API).
GOC_TEST(u14_mini_map_camera_and_marker_cycle) {
    goc::core::Entity e;
    e.fine_col = 30;
    e.fine_row = 17;
    e.sub_x = 47;
    e.sub_y = -7;   // C division truncates: -7 / 5 = -1
    int cx = 0, cy = 0;
    goc::game::ui::WatchWindows::mini_map_camera(e, 124, 239, cx, cy);
    EXPECT_EQ(cx, 20 * 30 + 9 - 62);
    EXPECT_EQ(cy, 20 * 17 - 1 - 119);

    U14Win t;
    if (!t.ok || !t.rig.assets.pal) {
        std::printf("  SKIP: no assets / scene / lone man\n");
        return;
    }
    const auto& pal = *t.rig.assets.pal;
    t.press(101);
    const int vw = t.w().cw, vh = t.w().ch - goc::game::ui::WatchWindows::kStripH;
    const int mx = vw / 2 - 4, my = vh / 2 - 4;
    t.ww->tick(1.0 / 60.0);   // the first update cycles: 182
    t.draw();
    EXPECT_EQ(t.ring(mx, my, pal[182]), 48);
    t.ww->tick(0.3);          // inside the 400 ms: unchanged
    t.draw();
    EXPECT_EQ(t.ring(mx, my, pal[182]), 48);
    t.ww->tick(0.2);          // past it: back to 177
    t.draw();
    EXPECT_EQ(t.ring(mx, my, pal[177]), 48);
    // A rider is off the cell chain (0x460AE0 case 1 -> 0x712810): no marker.
    t.rig.ent(t.man).aboard = true;
    t.draw();
    EXPECT(t.ring(mx, my, pal[177]) < 48);
    t.rig.ent(t.man).aboard = false;
    // The per-frame cost: the whole map is redrawn every frame (as retail).
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) t.ww->draw(t.fc);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
            .count() / 50.0;
    t.press(101);   // back to the street, for comparison
    const auto t1 = std::chrono::steady_clock::now();
    for (int i = 0; i < 50; ++i) t.ww->draw(t.fc);
    const double ms_street =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1)
            .count() / 50.0;
    std::printf("  window draw per frame (%dx%d client): mini map %.3f ms, street %.3f ms\n",
                t.w().cw, t.w().ch, ms, ms_street);
}
