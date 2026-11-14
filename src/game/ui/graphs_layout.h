// Graphs-page geometry — W-C (wave 23): the AUTHORED full-spread page.
//
// THE RETAIL SURFACE (640-set widget table 0x7A9DA8, records dumped with
// both berth columns;
// HudRefresh_View12 0x477E70; retail setMode(12,12) — the graphs own the
// whole spread): GraphScreen1 fr0 (555x422) at (47,39) = the framed
// parchment plot canvas + scroll header + FOUR gang-coloured legend
// plaques; ONE row of ELEVEN 32x32 icon buttons at y=385, x=129+35i —
// seven series pickers (Overall Power / Assets / Territory / Manpower /
// Gang Loyalty / Crimes / Suspicion) + Line Graph / Bar Graph /
// Your Data / All Data — GraphScreen.spr piece3 TRIPLES {normal, lit
// red-ring, parchment cover} (frames 3t/3t+1/3t+2, t = 0..10), widget
// ids 100..110, tooltip rows 442..451. 800-set berths: plate (54,47),
// icons (159+44i, 481).
//
// The old recode reflow (graphs squeezed onto the right half-page with
// text chips + 1-px axes) is gone — this header now carries the
// authored-spread geometry. Pin tests in tests/test_graphs_layout.cpp.
#pragma once

#include <cstddef>
#include <iterator>

namespace goc::game::ui {

// The spread plate (GraphScreen1 fr0, rec 0x7A9DC8).
inline constexpr int kGraphPlateX = 47, kGraphPlateY = 39;

// The 11-icon authored control row (recs 0x7A9DEA..0x7A9E76): index
// 0..6 = the seven series at 129+35i; 7..10 = Line / Bar / Your Data /
// All Data at 378/413/448/483 (the table steps the view group +4 px
// right of the pure 35-pitch continuation).
inline constexpr int kGraphIconY = 385;
inline constexpr int kGraphIconW = 32, kGraphIconH = 32;
inline constexpr int graph_icon_x(int t) {
    return t < 7 ? 129 + 35 * t : 378 + 35 * (t - 7);
}
inline constexpr std::size_t graph_icon_fr(int t) {
    return static_cast<std::size_t>(3 * t);   // +1 lit, +2 cover
}

// The parchment plot canvas, measured from the decoded plate
// (parchment x 37..517,
// y 42..308 in plate space; the centre fold at 272..283 is paintable).
inline constexpr int kGraphPlotX = kGraphPlateX + 37;   // 84
inline constexpr int kGraphPlotY = kGraphPlateY + 42;   // 81
inline constexpr int kGraphPlotW = 480;
inline constexpr int kGraphPlotH = 266;

// The four gang legend plaques (bottom band of the plate, gang colours
// red/green/blue/gold in slot order): centres in page space.
inline constexpr int kGraphPlaqueCX[4] = {128, 256, 389, 524};
// The plate's legend capacity (the authored plaque count) — the
// legend loop bounds on this, not on a fixed gang count.
inline constexpr std::size_t kGraphPlaques = std::size(kGraphPlaqueCX);
inline constexpr int kGraphPlaqueTextY = 434;
inline constexpr int kGraphPlaqueW = 120;

// Scroll-header caption band (the plate's top scroll).
inline constexpr int kGraphHdrY = 49;

}  // namespace goc::game::ui
