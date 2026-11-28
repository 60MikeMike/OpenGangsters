// 0x60AD60's ring walk over fine cells (shared by the AI's tour fill and the Kill's bar
// search, 0x60B950).
#pragma once

namespace goc::core {

// 0x60AD60's ring walk over fine cells from (cx, cy): the centre, then per ring v
// the 4 axis points, the 8 * (v - 1) edge points and the 4 corners (the order of
// group_time's tour_step and 0x4D8950). Stops at the first `hit`; false once the
// rings have left the map on all four sides.
template <typename Hit>
bool ring_walk(int cx, int cy, int W, int H, Hit&& hit) {
    if (hit(cx, cy)) return true;
    for (int v = 1;; ++v) {
        if (cx - v < 0 && cx + v >= W && cy + v >= H && cy - v < 0) return false;
        if (hit(cx, cy + v) || hit(cx, cy - v) || hit(cx + v, cy) || hit(cx - v, cy)) return true;
        for (int t = 1; t < v; ++t)
            if (hit(cx + t, cy + v) || hit(cx + t, cy - v) || hit(cx - t, cy + v) ||
                hit(cx - t, cy - v) || hit(cx + v, cy + t) || hit(cx + v, cy - t) ||
                hit(cx - v, cy + t) || hit(cx - v, cy - t))
                return true;
        if (hit(cx + v, cy + v) || hit(cx + v, cy - v) || hit(cx - v, cy + v) ||
            hit(cx - v, cy - v))
            return true;
    }
}

}  // namespace goc::core
