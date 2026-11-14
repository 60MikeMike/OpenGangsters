// / pins: the Rooftop view (retail window type 1; present/
// views/rooftop_view.h, game/ui/rooftop_window.h). Geometry from the ctor
// 0x7534F0, the clamp 0x753910, the centre 0x754180, the footprint
// 0x753DD0 / 0x753FD0 and the draw 0x756FE0; window rects
// (client 632x455 at 640x480).
#include <filesystem>
#include <optional>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "game/ui/rooftop_window.h"
#include "platform/vfs/vfs.h"
#include "present/views/rooftop_view.h"
#include "test_framework.h"

using goc::game::ui::RooftopWindow;
using goc::present::RooftopView;

GOC_TEST(rooftop_geometry_ctor_clamp_centre) {
    // ctor L96-104 at the 632x455 client: (31>>1)+1 = 16 -> 20 cells,
    // (22>>1)+1 = 12 -> 15 cells.
    EXPECT_EQ(RooftopView::margin_cells(632), 20);
    EXPECT_EQ(RooftopView::margin_cells(455), 15);
    EXPECT_EQ(RooftopView::margin_cells(100), 5);
    // 0x753910 on the stock 40x32 city (200x160 cells), strip 24.
    int cx = -1000, cy = -1000;
    RooftopView::clamp_camera(200, 160, 632, 455, 24, cx, cy);
    EXPECT_EQ(cx, -400);
    EXPECT_EQ(cy, -300);
    cx = 100000;
    cy = 100000;
    RooftopView::clamp_camera(200, 160, 632, 455, 24, cx, cy);
    EXPECT_EQ(cx, 20 * 220 - 632);
    EXPECT_EQ(cy, 20 * 175 + 24 - 455);
    // 0x754180: point = 20*world/96, cam = point - map/2.
    RooftopView::centre_camera(96 * 100 + 48, 96 * 80 + 48, 632, 431, cx, cy);
    EXPECT_EQ(cx, 2010 - 316);
    EXPECT_EQ(cy, 1610 - 215);
    // 0x753DD0: the street footprint = client*20/192 x client*20/96.
    EXPECT_EQ(RooftopView::footprint_w(632), 65);
    EXPECT_EQ(RooftopView::footprint_h(455), 94);
}

GOC_TEST(rooftop_border_frames_0x756FE0) {
    // medborders fr 0 L / 1 R / 2 T / 3 B / 4 TL / 5 TR / 6 BL / 7 BR on the
    // -1 / 5W / -1 / 5H ring; black beyond (L377-447).
    EXPECT_EQ(RooftopView::border_frame(-1, 10, 200, 160), 0);
    EXPECT_EQ(RooftopView::border_frame(200, 10, 200, 160), 1);
    EXPECT_EQ(RooftopView::border_frame(10, -1, 200, 160), 2);
    EXPECT_EQ(RooftopView::border_frame(10, 160, 200, 160), 3);
    EXPECT_EQ(RooftopView::border_frame(-1, -1, 200, 160), 4);
    EXPECT_EQ(RooftopView::border_frame(200, -1, 200, 160), 5);
    EXPECT_EQ(RooftopView::border_frame(-1, 160, 200, 160), 6);
    EXPECT_EQ(RooftopView::border_frame(200, 160, 200, 160), 7);
    EXPECT_EQ(RooftopView::border_frame(-2, 10, 200, 160), -1);
    EXPECT_EQ(RooftopView::border_frame(10, 161, 200, 160), -1);
    EXPECT_EQ(RooftopView::border_frame(-1, -2, 200, 160), -1);
    // The tint ramp and the gang LUT (@00756FF0-@00757041).
    EXPECT_EQ(RooftopView::kRamp[0], 0x7C);
    EXPECT_EQ(RooftopView::kRamp[5], 0xF7);
    EXPECT_EQ(RooftopView::kGangLut[0], 0xBC);
    EXPECT_EQ(RooftopView::kGangLut[3], 0xD1);
}

GOC_TEST(rooftop_street_focus_world_round_trip) {
    // The street camera focus of a cell centre maps to the cell's world
    // centre (96*cell + 48) and back. RE-PINNED the focus was
    // cell_to_iso + (48, 16) = (96*180 + 48, 48*(80-100) + 16), 48 px left of
    // and 65 px below the cell's centre; retail's 0x7380D0 puts the map point
    // (96*100 + 48, 96*80 + 48) at (wx + wy, (wy - wx)/2 - 49) =
    // IsoView::cell_centre_view(100, 80).
    int wx = 0, wy = 0;
    const float fx = 96.0f * (100 + 80) + 96.0f;
    const float fy = 48.0f * (80 - 100) - 49.0f;
    RooftopWindow::focus_to_world(fx, fy, wx, wy);
    EXPECT_EQ(wx, 96 * 100 + 48);
    EXPECT_EQ(wy, 96 * 80 + 48);
    float bx = 0.0f, by = 0.0f;
    RooftopWindow::world_to_focus(wx, wy, bx, by);
    EXPECT(bx == fx && by == fy);
}

GOC_TEST(rooftop_footprint_click_opens_street_0x753FD0) {
    // A 640x480 framebuffer at S=1 on a stock-size grid: the footprint
    // click's world point is (x + fpw/2 + camX)*96/20 (map-local y).
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    auto dat = vfs.read("Scenarios/Scene1.dat");
    EXPECT(dat.has_value());
    if (!dat) return;
    const auto dec = goc::data::decompress(*dat);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    std::optional<goc::core::CityGrid> grid;
    for (const auto& s : secs)
        if (s.id == 2) grid = goc::core::CityGrid::from_section2(s.data);
    EXPECT(grid.has_value());
    if (!grid) return;
    goc::game::AppAssets assets;
    RooftopWindow w(assets);
    w.open(*grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, true);
    EXPECT(w.active());
    int wx = 0, wy = 0;
    EXPECT(!w.click(300.0f, 200.0f, 1, wx, wy));   // not armed: no-op
    w.toggle_footprint();
    w.tick(*grid, 0.016, 300.0f, 200.0f, false, 640, 480, 1);
    EXPECT(w.click(300.0f, 200.0f, 1, wx, wy));
    // The footprint measures the client of a 640x480 window, 632x455
    // with the strip in, and the map starts at (4,45).
    const int fpw = RooftopView::footprint_w(632);
    const int fph = RooftopView::footprint_h(455);
    EXPECT_EQ(wx, (300 - RooftopWindow::kOriginX + fpw / 2 + w.cam_x()) * 96 / 20);
    EXPECT_EQ(wy, (200 - RooftopWindow::kOriginY - RooftopWindow::kStripH + fph / 2 +
                   w.cam_y()) * 96 / 20);
    // A press on the strip rows never fires the footprint.
    EXPECT(!w.click(300.0f, 10.0f, 1, wx, wy));
    EXPECT(!w.click(300.0f, 44.0f, 1, wx, wy));
}
