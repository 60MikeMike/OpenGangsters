// The street view's scroll clamp: IsoView::clamp_focus_to_grid.
// The viewport-box stage, Camera::clamp_focus,
// lost its last production caller when found retail clamps only the
// map point under the client centre (0x7079B0 / 0x7078E0 / 0x7090C0); it was
// removed with the five tests that exercised it alone.
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::present::IsoView;

// Stage 2 (IsoView::clamp_focus_to_grid): the focus's map point clamps onto
// the map rectangle. Item 4 re-pinned two outputs (coordinator-
// approved): retail clamps the map point under the client centre to
// {0, 0, 96 * fine_w, 96 * fine_h} inclusive (0x7079B0 / 0x7078E0, bounds
// from the ctor 0x706E30) in the frame where a map point is at
// (wx + wy, (wy - wx) / 2 - 49); the old pins were the
// cell-anchor lattice (cell_to_iso, 49 px off) clamped to [0, fine - 1].
GOC_TEST(camera_clamp_grid_diamond) {
    // (0, 0) is cell (0, 0)'s old anchor; its map point is (-49, 49), off
    // the map: it clamps to (0, 49) = view (49, -25).
    float wx = 0.0f, wy = 0.0f;
    IsoView::clamp_focus_to_grid(wx, wy, 200, 160);
    EXPECT_EQ(wx, 49.0f);
    EXPECT_EQ(wy, -25.0f);
    // Interior point (map point (9551, 7729)): untouched.
    wx = 96.0f * (100 + 80);
    wy = 48.0f * (80 - 100);
    IsoView::clamp_focus_to_grid(wx, wy, 200, 160);
    EXPECT_EQ(wx, 96.0f * 180.0f);
    EXPECT_EQ(wy, 48.0f * -20.0f);
    // Off-grid beyond the south-east edge: map point (9551, 48049), wy
    // clamps to 96 * 160 = 15360 (the bound itself): view (24911, 2855).
    wx = 96.0f * (100 + 500);
    wy = 48.0f * (500 - 100);
    IsoView::clamp_focus_to_grid(wx, wy, 200, 160);
    EXPECT_EQ(wx, 24911.0f);
    EXPECT_EQ(wy, 2855.0f);
}
