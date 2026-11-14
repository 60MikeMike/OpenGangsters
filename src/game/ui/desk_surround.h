// The 1024-model desk surround (newspaper1024.bmp) the book spread and the
// newspaper page share (W-D): scaled by the page scale and anchored so the
// bmp's page origin (112,84) lands on the canvas origin — at exactly
// 1024x768 / s=1 that is the authored 1:1 composition; other window shapes
// keep the desk under the borders and fall back to felt where the bmp runs
// out. Moved out of app.cpp's run() with the newspaper.
#pragma once

#include <cstddef>
#include <optional>

#include "assets/bmp/bmp.h"
#include "game/ui/page_space.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

inline void draw_desk_surround(present::Framebuffer& out, const PageSpace& ps,
                               const std::optional<assets::Bmp8>& desk) {
    if (!desk || desk->image.w <= 0) {
        out.clear(assets::Rgba{12, 10, 8, 255});
        return;
    }
    const assets::Tile& bm = desk->image;
    const assets::Rgba felt =
        bm.pixels[static_cast<std::size_t>(4) * bm.w + 4];
    // Window px -> bmp px: the bmp's (112,84) pins to (ox,oy).
    const float inv = 1.0f / ps.s;
    for (int y = 0; y < out.h; ++y) {
        const int by = 84 + static_cast<int>((y - ps.oy) * inv);
        const bool yok = by >= 0 && by < bm.h;
        for (int x = 0; x < out.w; ++x) {
            const int bx = 112 + static_cast<int>((x - ps.ox) * inv);
            out.px[static_cast<std::size_t>(y) * out.w + x] =
                (yok && bx >= 0 && bx < bm.w)
                    ? bm.pixels[static_cast<std::size_t>(by) * bm.w + bx]
                    : felt;
        }
    }
}

}  // namespace goc::game::ui
