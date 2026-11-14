// (8) drag band-selection ((c)): NOT a street-view unit
// band select (7.18 is wrong) but the AREA-TARGET picker of the
// order-target map (the Rooftop / plan class 0x7534F0 as the book's mode-4
// child; holds the apply maths). This header carries the
// settled mechanics as pure functions:
//  - track 0x755DA0: the first call anchors at the mouse snapped to the
//    20-px tile grid (y bias +3, through the view scroll) and rejects an
//    anchor left of / above the client; later calls span the anchor and
//    the snapped mouse, +19 closing each tile (this[101..104], [107] = 1);
//  - draw 0x756FE0: a 1-px outline in pal 255 while shown (kBandInk);
//  - apply 0x755FF0: a TOGGLE over the eligibility mask — mode 3 toggles
//    the eligible cells in the rect, modes 4 / 7 every eligible cell of
//    each touched 5x5 block (dragging again removes an area).
// Arming (RE-E; (8)): the job-card senders
// 0x5B6DA0 / 0x5B7040 / 0x5B85F0 send op 0x409 (mode 3), 0x809 (mode 4) or
// 0x40000009 (mode 7): the page flag +12676 is set on Collect 4, Protection
// 5, Patrol 9, Explore 0xA and Ambush 0x17; page 5 picks 7, the others 4;
// every other area page picks 3 (Extort, Recruit, Intimidate, EmployPolice).
// the "pages 1 / 4 / 5 / 9 push 0x800" is op 1, the Territory FLAG, not
// a mode. The recode's map is the iso book map, not retail's 20-px child, so
// a drag spans two picked cells (its outline is a diamond); band_track stays
// the retail tile form for a future 20-px child. Not modelled: mode 3's
// building-footprint expansion (cell vt+0x70 / 0x528930).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/orders/orders.h"

namespace goc::game::ui {

// The pick mode an armed order kind sends (0x5B6DA0 family); 0 = not an area
// page (single-location or person picks: modes 1 / 5).
inline int area_pick_mode(int kind) {
    switch (kind) {
        case 0x07: case 0x0C: case 0x0E: case 0x17: return 4;
        case 0x05: return 7;
        case 0x12: case 0x0F: case 0x13: case 0x26: return 3;
        default: return 0;
    }
}

// 0x5B8DC0: the block kinds clear the bitmap and set (x/5, y/5) for every
// selected cell; the cell kind Extort (and 0xF / 0x13) copies it raw.
inline core::OrderArea area_from_selection(int kind,
                                           const std::vector<std::uint8_t>& sel,
                                           int fw, int fh) {
    core::OrderArea a;
    const bool cells = area_pick_mode(kind) == 3 && kind != 0x26;
    a.resize(static_cast<std::uint16_t>(cells ? fw : fw / 5),
             static_cast<std::uint16_t>(cells ? fh : fh / 5));
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c) {
            const std::size_t i = static_cast<std::size_t>(r) * fw +
                                  static_cast<std::size_t>(c);
            if (i < sel.size() && sel[i])
                a.set(cells ? c : c / 5, cells ? r : r / 5);
        }
    return a;
}

// The way back - a booked order's bitmap as the pick's selection,
// for the Edit Order re-open. The cell kinds copy the bitmap; the block kinds
// light every cell of a set block, so area_from_selection of the result is
// the same bitmap. An empty or mis-sized bitmap gives no selection.
inline std::vector<std::uint8_t> selection_from_area(int kind,
                                                     const core::OrderArea& a,
                                                     int fw, int fh) {
    std::vector<std::uint8_t> sel;
    if (area_pick_mode(kind) == 0 || a.empty() || fw <= 0 || fh <= 0) return sel;
    const bool cells = area_pick_mode(kind) == 3 && kind != 0x26;
    if (a.w != (cells ? fw : fw / 5) || a.h != (cells ? fh : fh / 5)) return sel;
    bool any = false;
    sel.assign(static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh), 0);
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c)
            if (a.test(cells ? c : c / 5, cells ? r : r / 5)) {
                sel[static_cast<std::size_t>(r) * fw + static_cast<std::size_t>(c)] = 1;
                any = true;
            }
    if (!any) sel.clear();
    return sel;
}

inline constexpr int kBandTile = 20;     // the plan's px per fine tile
inline constexpr int kBandInk = 255;     // pal 255 (251,244,224)

struct AreaBand {
    int ax = -1, ay = 0;              // anchor this[105] / [106]; -1 = none
    int l = 0, t = 0, r = 0, b = 0;   // this[101..104] (screen px, inclusive)
    bool shown = false;               // this[107]
};

// 0x755DA0. (mx,my) = the client-relative mouse (0x407EEB), (sx,sy) = the
// view scroll this[70] / [71], (cx,cy) = the client origin this[46] / [47].
inline void band_track(AreaBand& bd, int mx, int my, int sx, int sy, int cx,
                       int cy) {
    const int x = cx + kBandTile * ((mx + sx) / kBandTile) - sx;
    const int y = cy + kBandTile * ((my + sy + 3) / kBandTile) - sy;
    if (bd.ax < 0) {
        if (x < cx || y < cy) {
            bd.ax = -1;
            return;
        }
        bd.ax = x;
        bd.ay = y;
        bd.l = x;
        bd.t = y;
        bd.r = x + 19;
        bd.b = y + 19;
        bd.shown = true;
        return;
    }
    int x2 = x, y2 = y;
    if (x2 >= bd.ax) x2 += 19;
    if (bd.ay <= y2) y2 += 19;
    if (x2 >= bd.ax) {
        bd.l = bd.ax;
        bd.r = x2;
    } else {
        bd.l = x2;
        bd.r = bd.ax + 19;
    }
    if (bd.ay <= y2) {
        bd.t = bd.ay;
        bd.b = y2;
    } else {
        bd.t = y2;
        bd.b = bd.ay + 19;
    }
    bd.shown = true;
}

// The release (0x754E30 L586-597): reset [107] = 0, [105] = -1.
inline void band_release(AreaBand& bd) {
    bd.shown = false;
    bd.ax = -1;
}

// 0x755FF0 over a fine-cell rect [c0..c1] x [r0..r1] (inclusive): mode 3
// toggles the eligible cells, modes 4 / 7 every eligible cell of each
// touched 5x5 block. `eligible` / `sel` are fw*fh row-major masks.
inline void band_apply(int mode, const std::vector<std::uint8_t>& eligible,
                       std::vector<std::uint8_t>& sel, int fw, int fh, int c0,
                       int r0, int c1, int r1) {
    if (fw <= 0 || fh <= 0) return;
    const auto clampi = [](int v, int lo, int hi) {
        return v < lo ? lo : v > hi ? hi : v;
    };
    c0 = clampi(c0, 0, fw - 1);
    c1 = clampi(c1, 0, fw - 1);
    r0 = clampi(r0, 0, fh - 1);
    r1 = clampi(r1, 0, fh - 1);
    const auto toggle = [&](int c, int r) {
        const auto i = static_cast<std::size_t>(r) * static_cast<std::size_t>(fw) +
                       static_cast<std::size_t>(c);
        if (i < eligible.size() && i < sel.size() && eligible[i])
            sel[i] = sel[i] ? 0 : 1;
    };
    if (mode == 3) {
        for (int r = r0; r <= r1; ++r)
            for (int c = c0; c <= c1; ++c) toggle(c, r);
        return;
    }
    if (mode != 4 && mode != 7) return;
    for (int by = r0 / 5; by <= r1 / 5; ++by)
        for (int bx = c0 / 5; bx <= c1 / 5; ++bx)
            for (int r = 5 * by; r < 5 * by + 5 && r < fh; ++r)
                for (int c = 5 * bx; c < 5 * bx + 5 && c < fw; ++c)
                    toggle(c, r);
}

}  // namespace goc::game::ui
