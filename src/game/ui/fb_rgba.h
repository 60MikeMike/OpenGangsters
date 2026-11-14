// Framebuffer -> packed RGBA8 bytes: the ONE copy routine behind the
// PNG dumps (portraits / menu / clipboard / frame) and the reel present
// (+ its debug shots) — six hand-rolled loops before. The interactive frame
// loop stays zero-copy: Framebuffer::px IS the presented RGBA (app.cpp's
// fb_bytes() + its static_assert on the Rgba layout).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "present/views/iso_view.h"

namespace goc::game::ui {

// Packs fb.px into `out` (resized to px.size() * 4). `opaque` forces alpha
// 255 (the reel frames: the decoder's alpha is not a presentation alpha);
// otherwise each pixel keeps its framebuffer alpha.
inline void fb_to_rgba(const present::Framebuffer& fb,
                       std::vector<std::uint8_t>& out, bool opaque) {
    out.resize(fb.px.size() * 4);
    for (std::size_t i = 0; i < fb.px.size(); ++i) {
        out[i * 4 + 0] = fb.px[i].r;
        out[i * 4 + 1] = fb.px[i].g;
        out[i * 4 + 2] = fb.px[i].b;
        out[i * 4 + 3] = opaque ? std::uint8_t{255} : fb.px[i].a;
    }
}
inline std::vector<std::uint8_t> fb_to_rgba(const present::Framebuffer& fb,
                                            bool opaque) {
    std::vector<std::uint8_t> out;
    fb_to_rgba(fb, out, opaque);
    return out;
}

}  // namespace goc::game::ui
