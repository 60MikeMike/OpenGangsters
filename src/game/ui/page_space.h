// Page-space transform + the shared hit tests.
//
// The management book draws, hovers and clicks in 640-design page space
// mapped onto the window by PageSpace (the W-D presentation ladder). The
// same page-space rect test lived FIVE times in app.cpp (the click chain's
// `hit`, the hover pass's `over`, the drag machine's `dover`/`pover`, the
// draw-side `hover_curl`) and the rung-native grid probe twice (`over_grid`
// / `grid_hit`); PageProbe is the one definition. point_in_rect is the
// window-space twin for the floating-window chrome. Arithmetic is
// byte-identical to the replaced lambdas (pinned by
// tests/test_page_space.cpp).
#pragma once

#include <algorithm>

#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"

namespace goc::game::ui {

// Window-space transform for the book page. W-D (wave 23): the
// PRESENTATION LADDER — two art rungs like retail ([MSS] §1.1/§1.4):
//  - 640 rung: the Interface/640 set on a 640x480 design canvas
//    (call sites stay in 640-space; hi=false maps 1:1).
//  - 800 rung (hi): the Interface/800 set on an 800x600 canvas. Call
//    sites STAY in 640-space; X/Y/W map through the 1.25 design
//    ratio, and the authored-berth overrides (book_layout.h B pairs,
//    from the dual-column record dumps) replace the default map where
//    the 800 layout was re-authored rather than scaled.
//    Retail 1024x768 = the 800 canvas at 1:1 centred at (112,84) with
//    the authored desk surround — the ladder prefers INTEGER scales
//    (s in [k, 1.30k) snaps to k) so 1024x768 renders the authored
//    pixels 1:1 exactly like retail.
struct PageSpace {
    int ox = 0, oy = 0;
    float s = 1.0f;     // canvas -> window scale
    bool hi = false;    // 800-set rung active
    float ts = 1.0f;    // text scale (640-design -> window: s*1.25 hi)
    int X(int x) const {
        return ox + static_cast<int>((hi ? x * 1.25f : float(x)) * s);
    }
    int Y(int y) const {
        return oy + static_cast<int>((hi ? y * 1.25f : float(y)) * s);
    }
    int W(int w) const {
        return static_cast<int>((hi ? w * 1.25f : float(w)) * s);
    }
    // Authored dual-berth resolve (B pairs).
    int BX(const B& b) const {
        return ox + static_cast<int>((hi ? b.x8 : b.x6) * s);
    }
    int BY(const B& b) const {
        return oy + static_cast<int>((hi ? b.y8 : b.y6) * s);
    }
};

namespace detail {
inline PageSpace rung_space(int fbw, int fbh, float hi_scale) {
    PageSpace ps;
    // 800 rung when the window fits the 800x600 canvas (>= ~0.97 so
    // 1024x768ish laptop-chrome sizes still qualify at a hair under
    // 1.0); else the 640 rung with the wave-14 fit-MIN scale.
    if (hi_rung_active(fbw, fbh)) {
        ps.hi = true;
        ps.s = hi_scale;
        ps.ox = (fbw - static_cast<int>(800 * ps.s)) / 2;
        ps.oy = (fbh - static_cast<int>(600 * ps.s)) / 2;
        ps.ts = ps.s * 1.25f;
    } else {
        ps.s = std::min(static_cast<float>(fbw) / 640.0f,
                        static_cast<float>(fbh) / 480.0f);
        ps.ox = (fbw - static_cast<int>(640 * ps.s)) / 2;
        ps.oy = (fbh - static_cast<int>(480 * ps.s)) / 2;
        ps.ts = ps.s;
    }
    return ps;
}
}  // namespace detail

// The book and the newspaper: the canvas inside the 1024x768 desk frame
// (ui::book_frame_scale).
inline PageSpace page_space(int fbw, int fbh) {
    return detail::rung_space(fbw, fbh, book_frame_scale(fbw, fbh));
}
// The front-end menu: no desk surround, its backdrop IS the canvas, so it
// keeps the canvas fit (the 1.30k integer snap).
inline PageSpace canvas_space(int fbw, int fbh) {
    const float s8 = std::min(static_cast<float>(fbw) / 800.0f,
                              static_cast<float>(fbh) / 600.0f);
    return detail::rung_space(fbw, fbh, page_scale_snap(s8));
}

// The page-space rect test: window point (px,py) inside the 640-design
// rect (x,y,w,h) mapped through `ps` (half-open).
inline bool page_hit(const PageSpace& ps, float px, float py, int x, int y,
                     int w, int h) {
    return px >= ps.X(x) && px < ps.X(x) + ps.W(w) && py >= ps.Y(y) &&
           py < ps.Y(y) + ps.W(h);
}
// The rung-NATIVE grid probe: (gx,gy) are canvas coords taken straight off
// the active rung's authored berths (no design map — for 800 berths that
// moved off the 1.25 line); (w6,h6) stay 640-design sizes.
inline bool page_grid_hit(const PageSpace& ps, float px, float py, int gx,
                          int gy, int w6, int h6) {
    const int wx = ps.ox + static_cast<int>(gx * ps.s);
    const int wy = ps.oy + static_cast<int>(gy * ps.s);
    return px >= wx && px < wx + ps.W(w6) && py >= wy && py < wy + ps.W(h6);
}

// One pointer bound to one page space: probe(x,y,w,h) / probe(rect) /
// probe.grid(gx,gy,w6,h6). The point is held by reference — a probe reads
// the coordinates live, like the [&] lambdas it replaces.
struct PageProbe {
    const PageSpace& ps;
    const float& px;
    const float& py;
    bool operator()(int x, int y, int w, int h) const {
        return page_hit(ps, px, py, x, y, w, h);
    }
    bool operator()(const PageRect& r) const {
        return page_hit(ps, px, py, r.x, r.y, r.w, r.h);
    }
    bool grid(int gx, int gy, int w6, int h6) const {
        return page_grid_hit(ps, px, py, gx, gy, w6, h6);
    }
};

// Window-space point-in-rect (half-open) for the floating-window chrome.
// Generic so every caller keeps its own operand types (and so the exact
// arithmetic of the inline tests it replaces: `x + w` in the callers'
// types, then the mixed comparison).
inline constexpr bool point_in_rect(auto px, auto py, auto x, auto y, auto w,
                                    auto h) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

}  // namespace goc::game::ui
