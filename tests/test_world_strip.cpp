// / pins: the map views' icon strips (game/ui/world_strip.h).
// Style 1 = the STREET VIEW strip (window type 2, the recode's iso view;
//): the press switch 0x709380, captions 0x70BC00 tooltip_request
// (id-61), faces 0x736FA0 / 0x737990 (fr id-91, 104 none), help topics
// 0x709220. Style 2 = the ROOFTOP VIEW strip (window type 1; kept for
//): faces 0x736FA0 L333-378, help topics 0x754800 (vtable+0x78 —
// NOT a command sink), captions 0x756DB0 tooltip_request
// (id-80), the press routing 0x754E30 L404-539.
#include "game/app_assets.h"
#include "game/frame_context.h"
#include "game/ui/area_band.h"
#include "game/ui/world_strip.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

#include <vector>

using goc::game::ui::StripAction;
using goc::game::ui::StripStyle;
using goc::game::ui::WorldStripWindow;

namespace {
constexpr StripStyle kSt = StripStyle::Street;
constexpr StripStyle kRt = StripStyle::Rooftop;
}  // namespace

GOC_TEST(world_strip_slot_pick) {
    // 24-px slots from (4,21), under the title bar: the row is
    // 21 < y <= 45 (0x735820 compares the whole mouse pixel), inside the side
    // bands (x >= 4, x <= w - 8).
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 4.0f, 22.0f), 100);
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 27.9f, 45.0f), 100);
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 28.0f, 30.0f), 101);
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 5.0f, 21.0f), 0);    // title
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 5.0f, 46.0f), 0);    // client
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, 3.0f, 30.0f), 0);    // border
    EXPECT_EQ(WorldStripWindow::slot_at(2, 1280, 8.0f, 44.0f), 100);
    EXPECT_EQ(WorldStripWindow::slot_at(2, 1280, 8.0f + 48.0f * 5, 90.0f), 105);
    EXPECT_EQ(WorldStripWindow::slot_at(2, 1280, 1264.0f, 50.0f), 126);
    EXPECT_EQ(WorldStripWindow::slot_at(2, 1280, 1280.0f, 50.0f), 0);
    EXPECT_EQ(WorldStripWindow::slot_at(1, 800, -1.0f, 30.0f), 0);
    // The strip art per style: fr 0 (288 px, 100..111) / fr 1 (480 px).
    EXPECT_EQ(WorldStripWindow::strip_frame(kSt), 0);
    EXPECT_EQ(WorldStripWindow::strip_frame(kRt), 1);
    EXPECT_EQ(WorldStripWindow::last_art_id(kSt), 111);
    EXPECT_EQ(WorldStripWindow::last_art_id(kRt), 119);
}

// The style-1 tables (0x736FA0 L331-338, 0x70BC00 L34, 0x709220).
GOC_TEST(world_strip_street_style1_tables) {
    // Faces: value id-90 for 100..109, 104 none -> fr 9..18.
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 100), 9);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 101), 10);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 103), 12);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 104), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 108), 17);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 109), 18);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 110), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 111), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kSt, 99), -1);
    // Captions: 1-based Tooltips row id-61 for 100..109 (39 "Pause" ..
    // 48 "Remove Buildings"; 43 = 104's empty row).
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 100), 39);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 104), 43);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 108), 47);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 109), 48);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 110), 0);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kSt, 99), 0);
    // Help topics 0x709220.
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 9), 502);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 100), 1);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 103), 4);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 104), 0);   // 'h' -> 0
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 105), 6);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 107), 8);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 108), 47);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 109), 48);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 110), 0);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 408), 84);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 412), 88);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 413), 50);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 418), 55);
    EXPECT_EQ(WorldStripWindow::help_topic(kSt, 419), 0);
    // Actions (0x709380 L691-735; 102/106/107 documented no-ops).
    // 103 opens the Rooftop view (0x707B80).
    EXPECT(WorldStripWindow::action_for(kSt, 103) == StripAction::Rooftop);
    EXPECT(WorldStripWindow::action_for(kSt, 100) == StripAction::Pause);
    EXPECT(WorldStripWindow::action_for(kSt, 101) == StripAction::Help);
    EXPECT(WorldStripWindow::action_for(kSt, 105) == StripAction::CentreHq);
    EXPECT(WorldStripWindow::action_for(kSt, 108) == StripAction::Flip);
    EXPECT(WorldStripWindow::action_for(kSt, 109) ==
           StripAction::RemoveBuildings);
    // 102 opens the City Plan (0x707B80 L34-59).
    EXPECT(WorldStripWindow::action_for(kSt, 102) == StripAction::CityPlan);
    // 106 the type-8 tagged list, 107 clear the watch windows.
    EXPECT(WorldStripWindow::action_for(kSt, 106) == StripAction::TaggedList);
    EXPECT(WorldStripWindow::action_for(kSt, 107) == StripAction::ClearWatch);
    for (int id : {104, 110, 111, 117})
        EXPECT(WorldStripWindow::action_for(kSt, id) == StripAction::None);
}

GOC_TEST(world_strip_street_press_routing) {
    goc::game::AppAssets assets;
    int pauses = 0, centres = 0, flips = 0, removes = 0, layers = 0;
    bool help = false;
    WorldStripWindow w(assets, kSt,
                       {[&] { ++pauses; }, [&] { ++centres; },
                        [&](unsigned) { ++layers; }, [&] { ++flips; },
                        [&] { ++removes; }, nullptr},
                       &help);
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    // Hidden (book / menu): nothing consumed.
    EXPECT(!w.click(fc, 5.0f, 30.0f));
    EXPECT_EQ(w.hit(fc, 5.0f, 30.0f), -1);
    w.state.visible = true;
    EXPECT(w.click(fc, 5.0f, 30.0f));                // 100 Pause
    EXPECT(w.click(fc, 24.0f * 5 + 6, 30.0f));       // 105 Centre on HQ
    EXPECT(w.click(fc, 24.0f * 8 + 6, 30.0f));       // 108 Flip Screen
    EXPECT(w.click(fc, 24.0f * 9 + 6, 30.0f));       // 109 Remove Buildings
    EXPECT_EQ(pauses, 1);
    EXPECT_EQ(centres, 1);
    EXPECT_EQ(flips, 1);
    EXPECT_EQ(removes, 1);
    // The no-ops (102/103/104/106/107/110/111) and the filler still consume
    // the press; no style-2 layer arm fires on the street.
    for (int s : {2, 3, 4, 6, 7, 10, 11, 25})
        EXPECT(w.click(fc, 24.0f * static_cast<float>(s) + 6, 30.0f));
    EXPECT_EQ(pauses + centres + flips + removes, 4);
    EXPECT_EQ(layers, 0);
    // Below the band: the city.
    EXPECT(!w.click(fc, 5.0f, 50.0f));
    // 101 arms '?': hover captions stop, the next press opens the topic of
    // the widget under it (the client = 9 -> 502) and disarms; the next
    // press closes the topic window.
    EXPECT(w.click(fc, 24.0f + 6, 30.0f));
    EXPECT(help);
    w.track(5.0f, 30.0f, false, 1, 800, 1.0);
    EXPECT_EQ(w.state.hover, 0);
    EXPECT(w.click(fc, 300.0f, 300.0f));   // the city client: swallowed
    EXPECT(!help);
    EXPECT(!w.state.help_popup.empty());
    EXPECT_EQ(pauses, 1);
    EXPECT(w.click(fc, 300.0f, 300.0f));   // closes the topic window
    EXPECT(w.state.help_popup.empty());
    EXPECT(!w.click(fc, 300.0f, 300.0f));  // the city again
    // Armed, a strip slot asks for its topic instead of acting.
    help = true;
    EXPECT(w.click(fc, 5.0f, 30.0f));
    EXPECT_EQ(pauses, 1);
    EXPECT(!help);
    // The caption arm: same slot accumulates, another restarts, off = 0.
    w.state.help_popup.clear();
    w.track(5.0f, 30.0f, false, 1, 800, 0.25);
    w.track(6.0f, 30.0f, false, 1, 800, 0.25);
    EXPECT_EQ(w.state.hover, 100);
    EXPECT(w.state.hover_t > 0.2 && w.state.hover_t < 0.3);
    w.track(30.0f, 30.0f, false, 1, 800, 0.25);
    EXPECT_EQ(w.state.hover, 101);
    EXPECT(w.state.hover_t == 0.0);
    w.track(24.0f * 10 + 6, 30.0f, false, 1, 800, 0.25);   // 110: no caption
    EXPECT_EQ(w.state.hover, 0);
}

// The Remove Buildings keep rule (0x5C7430 L396-397): core
// sub-cells keep 0 levels (ground + cap = 1 drawn), edges keep 1 (2 drawn),
// clamped to count-2; without it the ring + feather rule is unchanged.
GOC_TEST(world_strip_remove_buildings_cut_keep) {
    using goc::present::IsoView;
    // Core (1,1) and the feathered diagonal (1,3): all cut to the ground.
    EXPECT_EQ(IsoView::cut_keep(1, 1, false, 0, true, 5), 1);
    EXPECT_EQ(IsoView::cut_keep(1, 3, false, 0, true, 5), 1);
    EXPECT_EQ(IsoView::cut_keep(3, 1, true, 0, true, 5), 1);
    // Block edges keep 1 level; a 2-level cell clamps to count-2 = 0.
    EXPECT_EQ(IsoView::cut_keep(0, 2, false, 0, true, 5), 2);
    EXPECT_EQ(IsoView::cut_keep(4, 4, true, 0, true, 5), 2);
    EXPECT_EQ(IsoView::cut_keep(0, 2, false, 0, true, 2), 1);
    // The wedge rule (map+0x984 != 0): ring + feather.
    EXPECT_EQ(IsoView::cut_keep(1, 3, false, 0, false, 6), 3);
    EXPECT_EQ(IsoView::cut_keep(1, 1, false, 2, false, 6), 3);
    EXPECT_EQ(IsoView::cut_keep(1, 3, false, 2, false, 6), 5);
    EXPECT_EQ(IsoView::cut_keep(1, 3, false, 2, false, 4), 3);
}

GOC_TEST(world_strip_pressed_faces_style2) {
    // value = id-90 (100..107), 103 none, 108..117 -> 21..30; frame value-1.
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 100), 9);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 101), 10);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 102), 11);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 103), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 104), 13);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 107), 16);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 108), 20);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 117), 29);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 118), -1);
    EXPECT_EQ(WorldStripWindow::pressed_frame(kRt, 99), -1);
}

GOC_TEST(world_strip_help_topic_map_0x754800) {
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 9), 501);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 100), 1);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 101), 2);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 102), 3);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 103), 0);   // 'g' dead
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 104), 5);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 117), 18);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 118), 0);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 408), 84);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 412), 88);
    EXPECT_EQ(WorldStripWindow::help_topic(kRt, 413), 0);
}

GOC_TEST(world_strip_caption_rows) {
    EXPECT_EQ(WorldStripWindow::tooltip_row(kRt, 100), 20);   // "Pause"
    EXPECT_EQ(WorldStripWindow::tooltip_row(kRt, 105), 25);   // "Center on HQ"
    EXPECT_EQ(WorldStripWindow::tooltip_row(kRt, 117), 37);   // "Clear"
    EXPECT_EQ(WorldStripWindow::tooltip_row(kRt, 118), 0);
    EXPECT_EQ(WorldStripWindow::tooltip_row(kRt, 9), 0);
    // The recode actions: pause, help, centre-on-HQ, the 104
    // street footprint (0x753DD0) and every 108-117 filter slot through
    // 0x754960 (re-pinned from the 108/111/117-only set: the Rooftop
    // view carries the whole word).
    EXPECT(WorldStripWindow::action_for(kRt, 100) == StripAction::Pause);
    EXPECT(WorldStripWindow::action_for(kRt, 101) == StripAction::Help);
    EXPECT(WorldStripWindow::action_for(kRt, 104) == StripAction::Footprint);
    EXPECT(WorldStripWindow::action_for(kRt, 105) == StripAction::CentreHq);
    for (int id = 108; id <= 117; ++id)
        EXPECT(WorldStripWindow::action_for(kRt, id) == StripAction::Layer);
    // The Rooftop's 102 opens the City Plan (0x753DD0 L52-76).
    EXPECT(WorldStripWindow::action_for(kRt, 102) == StripAction::CityPlan);
    EXPECT(WorldStripWindow::action_for(kRt, 106) == StripAction::TaggedList);
    EXPECT(WorldStripWindow::action_for(kRt, 107) == StripAction::ClearWatch);
    for (int id : {103, 118, 119})
        EXPECT(WorldStripWindow::action_for(kRt, id) == StripAction::None);
}

// The 0x754E30 layer arm's 0x754960 arguments and the flag op.
GOC_TEST(world_strip_overlay_layers_0x754960) {
    EXPECT_EQ(WorldStripWindow::layer_mask(108), 0x800);   // Territory
    EXPECT_EQ(WorldStripWindow::layer_mask(109), 8);       // Lieutenant
    EXPECT_EQ(WorldStripWindow::layer_mask(111), 0x10);    // Land Value
    EXPECT_EQ(WorldStripWindow::layer_mask(113), 0x200);   // Hostility
    EXPECT_EQ(WorldStripWindow::layer_mask(116), 0x40);    // Recent Events
    EXPECT_EQ(WorldStripWindow::layer_mask(117), 0);       // Clear
    EXPECT_EQ(WorldStripWindow::layer_mask(107), -1);
    EXPECT_EQ(WorldStripWindow::layer_mask(118), -1);
    // Set bit -> clear, clear bit -> set; other bits untouched.
    EXPECT_EQ(WorldStripWindow::toggle_layers(0u, 0x10u), 0x10u);
    EXPECT_EQ(WorldStripWindow::toggle_layers(0x810u, 0x10u), 0x800u);
    EXPECT_EQ(WorldStripWindow::toggle_layers(0x10u, 0x800u), 0x810u);
    // Clear = {0x800000, 4088}: bits 8..0x800 go, the low view bits stay.
    EXPECT_EQ(WorldStripWindow::toggle_layers(0xFFFu, 0u), 7u);
    // The draw's 8-step tint table (0x756FF9-0x757041), index LV >> 5.
    using goc::present::IsoView;
    EXPECT_EQ(IsoView::kLandValueTint[0], 0x7C);
    EXPECT_EQ(IsoView::kLandValueTint[2], 0x08);
    EXPECT_EQ(IsoView::kLandValueTint[5], 0xF7);
    EXPECT_EQ(IsoView::kLandValueTint[7], 0x03);
    EXPECT_EQ(IsoView::kLayerLandValue, 0x10u);
    // The press routes the mask through Actions::layer (style 2).
    goc::game::AppAssets assets;
    std::vector<unsigned> got;
    WorldStripWindow w(assets, kRt,
                       {nullptr, nullptr,
                        [&](unsigned m) { got.push_back(m); }, nullptr,
                        nullptr, nullptr});
    goc::present::Framebuffer fb;
    fb.w = 800;
    fb.h = 600;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    w.state.visible = true;
    EXPECT(w.click(fc, 24.0f * 8 + 6, 30.0f));    // 108
    EXPECT(w.click(fc, 24.0f * 11 + 6, 30.0f));   // 111
    // Re-pin: 113 (Hostility, 0x200) now routes too — the Rooftop
    // carries every filter bit (had it as a no-op).
    EXPECT(w.click(fc, 24.0f * 13 + 6, 30.0f));   // 113
    EXPECT(w.click(fc, 24.0f * 17 + 6, 30.0f));   // 117
    EXPECT_EQ(got.size(), std::size_t{4});
    if (got.size() == 4) {
        EXPECT_EQ(got[0], 0x800u);
        EXPECT_EQ(got[1], 0x10u);
        EXPECT_EQ(got[2], 0x200u);
        EXPECT_EQ(got[3], 0u);
    }
}

// (8) / (c): the area band's settled mechanics — 0x755DA0
// anchors on the 20-px tile grid (y bias +3, through the scroll), rejects
// an anchor off the client's top-left, spans anchor..mouse with +19 per
// tile; 0x755FF0 toggles (mode 3 cells, modes 4/7 whole 5x5 blocks).
GOC_TEST(area_band_track_and_toggle_apply) {
    using namespace goc::game::ui;
    AreaBand b;
    band_track(b, 45, 16, 0, 0, 100, 50);   // x 40, y (16+3)/20*20 = 0
    EXPECT(b.ax == 140 && b.ay == 50 && b.l == 140 && b.r == 159 &&
           b.t == 50 && b.b == 69 && b.shown);
    band_track(b, 85, 58, 0, 0, 100, 50);   // x 80, y (61)/20*20 = 60
    EXPECT(b.l == 140 && b.r == 199 && b.t == 50 && b.b == 129);
    band_track(b, 5, 0, 0, 0, 100, 50);     // left of the anchor: swaps
    EXPECT(b.l == 100 && b.r == 159);
    band_release(b);
    EXPECT(!b.shown && b.ax < 0);
    AreaBand off;
    band_track(off, -30, 5, 0, 0, 100, 50);   // left of the client: rejected
    EXPECT(off.ax < 0 && !off.shown);
    // Apply: 10x10 cells, eligible = even columns.
    std::vector<std::uint8_t> ok(100, 0), sel(100, 0);
    for (int r = 0; r < 10; ++r)
        for (int c = 0; c < 10; c += 2) ok[static_cast<std::size_t>(r * 10 + c)] = 1;
    band_apply(3, ok, sel, 10, 10, 0, 0, 2, 0);
    EXPECT(sel[0] == 1 && sel[1] == 0 && sel[2] == 1 && sel[4] == 0);
    band_apply(3, ok, sel, 10, 10, 0, 0, 2, 0);   // again: removed (toggle)
    EXPECT(sel[0] == 0 && sel[2] == 0);
    band_apply(4, ok, sel, 10, 10, 6, 1, 6, 1);   // touches block (1,0)
    int n = 0;
    for (std::uint8_t v : sel) n += v;
    EXPECT_EQ(n, 10);   // block cols 5..9 rows 0..4: eligible 6, 8 -> 2x5
    EXPECT(sel[6] == 1 && sel[5] == 0 && sel[56] == 0);
}