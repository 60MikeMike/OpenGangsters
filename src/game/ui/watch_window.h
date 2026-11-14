// Person watch windows — the pure window-mechanics half
// (the [WSS] §5.1 base-window hit model + §6.2 resize clamps), extracted
// so the state machine unit-tests headless (tests/test_planning_book.cpp).
//
// Geometry (the recode's draw_chrome_window):
// outer = client (cw x ch, design px x chrome scale S) + 4S borders and
// the 21S title bar => (cw*S + 8S) x (ch*S + 25S). Hit codes: 1 TL, 2 BL,
// 3 TR, 4 BR, 5 L, 6 R, 7 T, 8 B (4S edge bands), 400 close box (the
// title bar's first 25S), 402 title drag, 9 client, 0 outside.
#pragma once

namespace goc::game::ui {

inline constexpr int kWatchMinClient = 96;   // [WSS] §6.2 min client 96x96
inline constexpr int kWatchDefaultW = 220;
inline constexpr int kWatchDefaultH = 170;

inline int watch_outer_w(int cw, int S) { return cw * S + 8 * S; }
inline int watch_outer_h(int ch, int S) { return ch * S + 25 * S; }

inline int watch_hit_code(float mx, float my, float wx, float wy, int cw,
                          int ch, int S) {
    const int ox = static_cast<int>(wx), oy = static_cast<int>(wy);
    const int ow = watch_outer_w(cw, S), oh = watch_outer_h(ch, S);
    if (mx < ox || mx >= ox + ow || my < oy || my >= oy + oh) return 0;
    const bool lft = mx < ox + 4 * S, rgt = mx >= ox + ow - 4 * S;
    const bool top = my < oy + 4 * S, bot = my >= oy + oh - 4 * S;
    if (top && lft) return 1;
    if (bot && lft) return 2;
    if (top && rgt) return 3;
    if (bot && rgt) return 4;
    if (lft) return 5;
    if (rgt) return 6;
    if (top) return 7;
    if (bot) return 8;
    if (my < oy + 21 * S) return (mx - ox - 4 * S) < 25 * S ? 400 : 402;
    return 9;
}

// Resize clamp (the 0x736230 min/max rule mapped onto client design px).
inline int watch_clamp_client(int v, int fb_px, int chrome_px, int S) {
    const int maxc = (fb_px - chrome_px) / S;
    if (v < kWatchMinClient) return kWatchMinClient;
    return v > maxc ? maxc : v;
}

}  // namespace goc::game::ui
