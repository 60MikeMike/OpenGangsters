// Graphs-page layout pins — W-C (wave 23): the AUTHORED full-spread page
// (GraphScreen1 fr0 plate + the retail 11-icon control row, widget table
// 0x7A9DA8; records with both berth columns in
//).
//
// History: P2- (visual audit) killed the text-chip/toggle collisions
// of the old half-page reflow; W-C replaces that reflow with the retail
// spread — these pins hold the authored geometry: the one 11-icon row at
// (129+35i, 385), frames 3t/3t+1/3t+2, the plate berth, the measured
// parchment plot rect and the legend plaque centres.
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "game/ui/graphs_layout.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc;
namespace ui = goc::game::ui;

namespace {

struct R {
    int x0, y0, x1, y1;   // half-open
};

R icon_rect(int t) {
    // The draw/click box: base 32x32 frame at its authored (0,-2) hotspot.
    const int x = ui::graph_icon_x(t), y = ui::kGraphIconY - 2;
    return {x, y, x + ui::kGraphIconW, y + ui::kGraphIconH};
}

bool disjoint(const R& a, const R& b) {
    return a.x1 <= b.x0 || b.x1 <= a.x0 || a.y1 <= b.y0 || b.y1 <= a.y0;
}

}  // namespace

// ---- the authored control row: berths + pairwise disjoint ---------------
GOC_TEST(graphs_layout_icon_row) {
    // Record xs: 129+35i (series t0..6), 378/413/448/483 (view t7..10) —
    // one arithmetic row in the retail table.
    EXPECT_EQ(ui::graph_icon_x(0), 129);
    EXPECT_EQ(ui::graph_icon_x(6), 339);
    // The view-toggle group steps +4 px right of the pure 35-pitch
    // continuation — the authored table xs.
    EXPECT_EQ(ui::graph_icon_x(7), 378);
    EXPECT_EQ(ui::graph_icon_x(8), 413);
    EXPECT_EQ(ui::graph_icon_x(9), 448);
    EXPECT_EQ(ui::graph_icon_x(10), 483);
    EXPECT_EQ(ui::kGraphIconY, 385);
    R rects[11];
    for (int t = 0; t < 11; ++t) rects[t] = icon_rect(t);
    for (int i = 0; i < 11; ++i)
        for (int j = i + 1; j < 11; ++j) EXPECT(disjoint(rects[i], rects[j]));
    // Frames ride authored triples {3t, 3t+1, 3t+2}.
    EXPECT_EQ(ui::graph_icon_fr(0), 0u);
    EXPECT_EQ(ui::graph_icon_fr(7), 21u);
    EXPECT_EQ(ui::graph_icon_fr(10), 30u);
}

// ---- the spread plate + plot canvas + plaques ----------------------------
GOC_TEST(graphs_layout_spread_geometry) {
    // Plate berth = the retail record (0x7A9DC8: 47,39).
    EXPECT_EQ(ui::kGraphPlateX, 47);
    EXPECT_EQ(ui::kGraphPlateY, 39);
    // The measured parchment rect sits inside the 555x422 plate.
    EXPECT(ui::kGraphPlotX >= ui::kGraphPlateX);
    EXPECT(ui::kGraphPlotY >= ui::kGraphPlateY);
    EXPECT(ui::kGraphPlotX + ui::kGraphPlotW <= ui::kGraphPlateX + 555);
    EXPECT(ui::kGraphPlotY + ui::kGraphPlotH <= ui::kGraphPlateY + 422);
    // The icon row sits BELOW the plot canvas and above the plate bottom.
    EXPECT(ui::kGraphIconY >= ui::kGraphPlotY + ui::kGraphPlotH);
    EXPECT(ui::kGraphIconY + ui::kGraphIconH <= ui::kGraphPlateY + 422);
    // Four plaque centres, ascending, inside the plate.
    for (int i = 0; i < 4; ++i) {
        EXPECT(ui::kGraphPlaqueCX[i] > ui::kGraphPlateX);
        EXPECT(ui::kGraphPlaqueCX[i] < ui::kGraphPlateX + 555);
        if (i) EXPECT(ui::kGraphPlaqueCX[i] > ui::kGraphPlaqueCX[i - 1]);
    }
}

// ---- shipped-asset join (install-gated; skip-green when absent) ----------
GOC_TEST(graphs_layout_icon_frames) {
    std::error_code ec;
    const fs::path pal_p = fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal";
    const fs::path spr_p = fs::path(GOC_GAME_ROOT) / "Graphics" /
                           "Interface" / "640" / "GraphScreen.spr";
    const fs::path gs1_p = fs::path(GOC_GAME_ROOT) / "Graphics" /
                           "Interface" / "640" / "GraphScreen1.spr";
    if (!fs::exists(pal_p, ec) || !fs::exists(spr_p, ec)) {
        std::printf("  (no install - skip)\n");
        return;
    }
    auto pal = assets::Palette::load_jasc(pal_p.string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto bank = assets::SpriteBank::load(spr_p.string(), *pal);
    EXPECT(bank.has_value());
    if (!bank) return;
    // 11 authored triples (t0..t10).
    EXPECT_EQ(bank->size(), static_cast<std::size_t>(33));
    for (int t = 0; t < 11; ++t) {
        const std::size_t fr = ui::graph_icon_fr(t);
        EXPECT(fr + 2 < bank->size());
        const assets::Sprite& normal = (*bank)[fr];
        const assets::Sprite& lit = (*bank)[fr + 1];
        // Base face 32x32 at hot (0,-2); lit ring 36x36 at (-2,-4) so it
        // centres over the base box.
        EXPECT_EQ(normal.w, 32);
        EXPECT_EQ(normal.h, 32);
        EXPECT_EQ(normal.hotspot_x, 0);
        EXPECT_EQ(normal.hotspot_y, -2);
        EXPECT_EQ(lit.w, 36);
        EXPECT_EQ(lit.h, 36);
        EXPECT_EQ(lit.hotspot_x, -2);
        EXPECT_EQ(lit.hotspot_y, -4);
    }
    // The spread plate ships in the 640 set too (555x421 as loaded; the
    // MSS "555x422" carried the container's padded row).
    if (fs::exists(gs1_p, ec)) {
        auto plate = assets::SpriteBank::load(gs1_p.string(), *pal);
        EXPECT(plate.has_value());
        if (plate) {
            EXPECT(plate->size() >= 1u);
            EXPECT_EQ((*plate)[0].w, 555);
            EXPECT_EQ((*plate)[0].h, 421);
        }
    }
}
