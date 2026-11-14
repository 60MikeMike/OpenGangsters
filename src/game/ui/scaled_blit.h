// Nearest-neighbour stretch blits into a Framebuffer (opaque pixels only) —
// the app shell's one copy (hoisted out of app.cpp so the extracted
// dump drivers draw with the same routine as the live UI).
#pragma once

#include <cstddef>

#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

// Stretch-blit a tile into a destination rect (nearest; opaque pixels only).
inline void draw_tile_scaled(present::Framebuffer& fb,
                             const goc::assets::Tile& t, int dx, int dy,
                             int dw, int dh) {
    if (t.w <= 0 || t.h <= 0 || dw <= 0 || dh <= 0) return;
    for (int y = 0; y < dh; ++y) {
        const int py = dy + y;
        if (py < 0 || py >= fb.h) continue;
        const int sy = static_cast<int>(static_cast<long long>(y) * t.h / dh);
        for (int x = 0; x < dw; ++x) {
            const int px = dx + x;
            if (px < 0 || px >= fb.w) continue;
            const int sx = static_cast<int>(static_cast<long long>(x) * t.w / dw);
            const goc::assets::Rgba c =
                t.pixels[static_cast<std::size_t>(sy) * t.w + sx];
            if (c.a == 0) continue;
            fb.px[static_cast<std::size_t>(py) * fb.w + px] = c;
        }
    }
}

inline void draw_sprite_scaled(present::Framebuffer& fb,
                               const goc::assets::Sprite& s, int dx, int dy,
                               int dw, int dh) {
    goc::assets::Tile t;
    t.w = s.w;
    t.h = s.h;
    t.pixels = s.pixels;
    draw_tile_scaled(fb, t, dx, dy, dw, dh);
}

}  // namespace goc::game::ui
