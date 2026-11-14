// 102 pins: the City Plan (retail window type 0; present/views/
// city_plan_view.h, game/ui/city_plan_window.h). Geometry from the ctor
// 0x4EAD90, the clamp 0x4EB1A0, the centre 0x4EBB10, the footprint size
// 0x4EBCD0 / tool 0x4EB620 / press 0x4EB730, the label 0x4EC3D0 and the
// draw 0x4EE5B0; the style-3 strip tables 0x4EE380 / 0x4EBDA0 / 0x736FA0.
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/world_strip.h"
#include "platform/vfs/vfs.h"
#include "present/views/city_plan_view.h"
#include "test_framework.h"

using goc::game::ui::CityPlanWindow;
using goc::game::ui::StripAction;
using goc::game::ui::StripStyle;
using goc::game::ui::WorldStripWindow;
using goc::present::CityPlanView;

namespace {

std::optional<goc::core::CityGrid> load_scene1() {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec))
        return std::nullopt;
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    auto dat = vfs.read("Scenarios/Scene1.dat");
    if (!dat) return std::nullopt;
    const auto dec = goc::data::decompress(*dat);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

}  // namespace

GOC_TEST(city_plan_geometry_ctor_clamp_centre) {
    // ctor 0x4EAD90 tail at the 632x455 client: (19>>1)+1 = 10 blocks,
    // (14>>1)+1 = 8 blocks (no rounding to 5, unlike type 1).
    EXPECT_EQ(CityPlanView::margin_blocks(632), 10);
    EXPECT_EQ(CityPlanView::margin_blocks(455), 8);
    // 0x4EB1A0 on the stock 40x32-block city, strip 24.
    int cx = -100000, cy = -100000;
    CityPlanView::clamp_camera(40, 32, 632, 455, 24, cx, cy);
    EXPECT_EQ(cx, -320);
    EXPECT_EQ(cy, -256);
    cx = 100000;
    cy = 100000;
    CityPlanView::clamp_camera(40, 32, 632, 455, 24, cx, cy);
    EXPECT_EQ(cx, 32 * 50 - 632);
    EXPECT_EQ(cy, 32 * 40 + 24 - 455);
    // 0x4EBB10: point = 32*world/480, cam = point - map/2.
    CityPlanView::centre_camera(96 * 100 + 48, 96 * 80 + 48, 632, 431, cx, cy);
    EXPECT_EQ(cx, 32 * (96 * 100 + 48) / 480 - 316);
    EXPECT_EQ(cy, 32 * (96 * 80 + 48) / 480 - 215);
}

GOC_TEST(city_plan_footprint_sizes_0x4EBCD0) {
    // Modes 1/2 (a Street view): ((w<<12)/192 * 32 / 5) >> 12.
    EXPECT_EQ(CityPlanView::footprint_w(640, true), 21);
    EXPECT_EQ(CityPlanView::footprint_h(480, true), 32);
    // Mode 3 (a Rooftop): ((w<<12)/100 * 32) >> 12.
    EXPECT_EQ(CityPlanView::footprint_w(640, false), 204);
    EXPECT_EQ(CityPlanView::footprint_h(480, false), 153);
}

GOC_TEST(city_plan_border_frames_and_zone_labels) {
    // lowborders fr 0 L / 1 R / 2 T / 3 B / 4 TL / 5 TR / 6 BL / 7 BR on the
    // -1 / W / -1 / H block ring (0x4EE5B0 L377-430).
    EXPECT_EQ(CityPlanView::border_frame(-1, 3, 40, 32), 0);
    EXPECT_EQ(CityPlanView::border_frame(40, 3, 40, 32), 1);
    EXPECT_EQ(CityPlanView::border_frame(3, -1, 40, 32), 2);
    EXPECT_EQ(CityPlanView::border_frame(3, 32, 40, 32), 3);
    EXPECT_EQ(CityPlanView::border_frame(-1, -1, 40, 32), 4);
    EXPECT_EQ(CityPlanView::border_frame(40, 32, 40, 32), 7);
    EXPECT_EQ(CityPlanView::border_frame(-2, 3, 40, 32), -1);
    // 0x4EC3D0's zone switch (block+0x64).
    EXPECT(std::string(CityPlanView::zone_label(0)) == "Residential");
    EXPECT(std::string(CityPlanView::zone_label(0x27)) == "Residential");
    EXPECT(std::string(CityPlanView::zone_label(0x13)) == "River");
    EXPECT(std::string(CityPlanView::zone_label(0x29)) == "Tram crossing");
    EXPECT(std::string(CityPlanView::zone_label(0x28)) == "Railroad bridge");
    EXPECT(std::string(CityPlanView::zone_label(0x36)) == "FBI Headquarters");
    EXPECT(std::string(CityPlanView::zone_label(0x46)) == "Church");
    EXPECT(std::string(CityPlanView::zone_label(0x3A)).empty());
}

GOC_TEST(city_plan_strip_style3_tables) {
    constexpr StripStyle kCp = StripStyle::CityPlan;
    EXPECT_EQ(WorldStripWindow::strip_frame(kCp), 2);
    EXPECT_EQ(WorldStripWindow::last_art_id(kCp), 119);
    // 0x4EE380: tooltip_request(id - 99) -> rows 1..18.
    EXPECT_EQ(WorldStripWindow::tooltip_row(kCp, 100), 1);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kCp, 117), 18);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kCp, 118), 0);
    // 0x4EBDA0: 102 -> 0, 103 -> 4, 9 -> 500.
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 9), 500);
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 100), 1);
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 102), 0);
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 103), 4);
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 117), 18);
    EXPECT_EQ(WorldStripWindow::help_topic(kCp, 410), 86);
    // 0x736FA0 case 3: 102 has no face, 103 does (fr 12), 108 -> fr 20.
    EXPECT_EQ(WorldStripWindow::pressed_frame(kCp, 102), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kCp, 103), 12);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kCp, 108), 20);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kCp, 117), 29);
    // 0x4EC770 + 0x4EB620.
    EXPECT(WorldStripWindow::action_for(kCp, 100) == StripAction::Pause);
    EXPECT(WorldStripWindow::action_for(kCp, 101) == StripAction::Help);
    EXPECT(WorldStripWindow::action_for(kCp, 102) == StripAction::None);
    EXPECT(WorldStripWindow::action_for(kCp, 103) ==
           StripAction::FootprintRooftop);
    EXPECT(WorldStripWindow::action_for(kCp, 104) == StripAction::Footprint);
    EXPECT(WorldStripWindow::action_for(kCp, 105) == StripAction::CentreHq);
    for (int id = 108; id <= 117; ++id)
        EXPECT(WorldStripWindow::action_for(kCp, id) == StripAction::Layer);
}

GOC_TEST(city_plan_footprint_press_and_label) {
    const auto grid = load_scene1();
    if (!grid) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::game::AppAssets assets;
    CityPlanWindow w(assets);
    w.open(*grid, 96 * 100 + 48, 96 * 80 + 48, 640, 480, 1, 1);
    EXPECT(w.active());
    EXPECT(!w.footprint_armed());
    // 0x4EBB10 mode 1 sized the flash from the street footprint.
    EXPECT_EQ(w.fp_w(), CityPlanView::footprint_w(632, true));   // The client
    // Not armed: a client press selects the block and labels its zone.
    int wx = 0, wy = 0;
    const float px = 300.0f, py = 200.0f;
    EXPECT(w.click(*grid, px, py, 1, wx, wy) == CityPlanWindow::Press::Label);
    // The map starts at (4,45), under the title bar and the strip.
    const int bc = (w.cam_x() + 300 - CityPlanWindow::kOriginX) >> 5;
    const int br =
        (w.cam_y() + 200 - CityPlanWindow::kOriginY - CityPlanWindow::kStripH) >> 5;
    const std::size_t blk = static_cast<std::size_t>(br) * grid->width() +
                            static_cast<std::size_t>(bc);
    EXPECT(w.label() == CityPlanView::zone_label(grid->block_zone(blk)));
    // The label lives 4 s (this[126]).
    w.tick(*grid, 3.9, px, py, false, 640, 480, 1);
    EXPECT(!w.label().empty() || CityPlanView::zone_label(grid->block_zone(blk))[0] == 0);
    w.tick(*grid, 0.2, px, py, false, 640, 480, 1);
    EXPECT(w.label().empty());
    // 103: the rooftop footprint; the press opens a Rooftop on its centre.
    w.toggle_footprint(true);
    EXPECT(w.footprint_armed() && w.footprint_rooftop());
    EXPECT_EQ(w.fp_w(), CityPlanView::footprint_w(632, false));
    w.tick(*grid, 0.016, px, py, false, 640, 480, 1);
    EXPECT(w.click(*grid, px, py, 1, wx, wy) ==
           CityPlanWindow::Press::OpenRooftop);
    EXPECT_EQ(wx, 480 * (300 - CityPlanWindow::kOriginX + w.fp_w() / 2 + w.cam_x()) / 32);
    EXPECT_EQ(wy, 480 * (200 - CityPlanWindow::kOriginY - CityPlanWindow::kStripH +
                         w.fp_h() / 2 + w.cam_y()) / 32);
    // 104 over a rooftop footprint switches to the street one; 104 again
    // disarms (0x4EB620 L27-45); 103 over 103 disarms.
    w.toggle_footprint(false);
    EXPECT(w.footprint_armed() && !w.footprint_rooftop());
    EXPECT(w.click(*grid, px, py, 1, wx, wy) ==
           CityPlanWindow::Press::OpenStreet);
    w.toggle_footprint(false);
    EXPECT(!w.footprint_armed());
    w.toggle_footprint(true);
    w.toggle_footprint(true);
    EXPECT(!w.footprint_armed());
    // The strip rows never reach the client.
    EXPECT(w.click(*grid, px, 10.0f, 1, wx, wy) == CityPlanWindow::Press::None);
}

GOC_TEST(city_plan_draws_the_block_zone_tile) {
    const auto grid = load_scene1();
    if (!grid) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::platform::Vfs vfs(GOC_GAME_ROOT);
    auto pp = vfs.resolve("Graphics/game.pal");
    auto tp = vfs.resolve("Graphics/Map Graphics/maptiles.tyl");
    if (!pp || !tp) {
        std::printf("  [skip] no art\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc(pp->string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto tiles = goc::assets::TileBank::load_fixed(tp->string(), 32, 32, *pal);
    EXPECT(tiles.has_value() && tiles->size() == 80);
    if (!tiles) return;
    goc::present::CityPlanArt art;
    art.tiles = &*tiles;
    art.pal = &*pal;
    goc::present::Framebuffer fb;
    fb.w = 320;
    fb.h = 240;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, {0, 0, 0, 255});
    goc::present::CityPlanFrame f;
    f.cam_x = 32 * 10 + 5;   // a sub-block remainder of 5 px
    f.cam_y = 32 * 8;
    const CityPlanView view(*grid, art);
    view.render(fb, 0, 0, fb.w, fb.h, f);
    // Block (11, 8) lands at x = 32 - 5; its zone's maptiles page draws
    // opaque (BltFast 16) at 1:1.
    const std::uint32_t z = grid->block_zone(8 * grid->width() + 11);
    const auto& t = (*tiles)[z];
    int match = 0;
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const auto a = fb.px[static_cast<std::size_t>(y) * fb.w + 27 + x];
            const auto b = t.pixels[static_cast<std::size_t>(y) * 32 + x];
            if (a.r == b.r && a.g == b.g && a.b == b.b) ++match;
        }
    EXPECT_EQ(match, 1024);
    // Off-map left of the city: black without the lowborders bank.
    f.cam_x = -32 * 3;
    view.render(fb, 0, 0, fb.w, fb.h, f);
    EXPECT(fb.px[5].r == (*pal)[0].r && fb.px[5].g == (*pal)[0].g);
}
