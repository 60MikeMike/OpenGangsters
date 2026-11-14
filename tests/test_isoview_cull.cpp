// Regression: the render cull window must keep cells whose ground anchor is
// BELOW the viewport but whose stacked floors rise into it (template art hangs
// entirely ABOVE its anchor; a 4-5 storey stack paints ~600 px up). The
// original bug culled every building anchored within ~600 px under the bottom
// edge, blanking the foreground of every street view.
//
// Method: render the same world region twice — once through a short window and
// once through a tall window whose TOP half covers exactly the short window's
// area (camera shifted down by half the height difference). The tall window
// has all relevant anchors inside it, so its top rows are ground truth; the
// short render must match them pixel-for-pixel.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

GOC_TEST(isoview_bottom_edge_keeps_tall_stacks) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto raw = read_file(root / "Scenarios" / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no Scene1\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : secs) if (s.id == 2) s2 = &s;
    EXPECT(s2 != nullptr);
    if (!s2) return;
    auto grid = goc::core::CityGrid::from_section2(s2->data);
    EXPECT(grid.has_value());
    if (!grid) return;

    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) { std::printf("  [skip] no palette\n"); return; }
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!atlas || !tpl) { std::printf("  [skip] no location banks\n"); return; }

    goc::present::IsoView view(*grid, *atlas, *tpl);

    // Focus between the tenement rows around (42, 27): 4-5 storey stacks sit
    // just south of the boulevard, exactly the geometry the old cull dropped.
    int ax, ay;
    goc::present::IsoView::cell_to_iso(42, 27, ax, ay);
    const float fx = static_cast<float>(ax + 48);
    const float fy = static_cast<float>(ay + 16);

    const goc::assets::Rgba bg{10, 12, 18, 255};
    constexpr int kW = 512, kShortH = 400, kTallH = 1000;

    goc::present::Framebuffer short_fb;
    short_fb.w = kW;
    short_fb.h = kShortH;
    short_fb.px.assign(static_cast<std::size_t>(kW) * kShortH, bg);
    goc::present::Camera cam_s;
    cam_s.set_focus(fx, fy);
    view.render(short_fb, cam_s);

    goc::present::Framebuffer tall_fb;
    tall_fb.w = kW;
    tall_fb.h = kTallH;
    tall_fb.px.assign(static_cast<std::size_t>(kW) * kTallH, bg);
    goc::present::Camera cam_t;
    // Shift down so the tall window's top kShortH rows show the same world
    // strip as the short window (world_to_screen offsets by the view centre).
    cam_t.set_focus(fx, fy + (kTallH - kShortH) * 0.5f);
    view.render(tall_fb, cam_t);

    std::size_t mismatched = 0;
    for (int y = 0; y < kShortH; ++y) {
        const goc::assets::Rgba* a = short_fb.px.data() + static_cast<std::size_t>(y) * kW;
        const goc::assets::Rgba* b = tall_fb.px.data() + static_cast<std::size_t>(y) * kW;
        if (std::memcmp(a, b, sizeof(goc::assets::Rgba) * kW) != 0) {
            for (int x = 0; x < kW; ++x)
                if (std::memcmp(&a[x], &b[x], sizeof(goc::assets::Rgba)) != 0) ++mismatched;
        }
    }
    EXPECT_EQ(mismatched, 0u);
    if (mismatched)
        std::printf("  %zu px differ (bottom-edge cull dropped in-view stacks)\n",
                    mismatched);
    else
        std::printf("  short window == tall-window top strip (cull keeps tall stacks)\n");
}
