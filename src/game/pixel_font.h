// Tiny built-in 5x7 pixel font for menus/HUD text (A-Z, 0-9, basic punctuation).
// Dependency-free: rasterizes straight into the CPU framebuffer at any integer
// scale. Original game fonts (.spr) replace this once the font bank is mapped.
#pragma once

#include <string>

#include "present/views/iso_view.h"

namespace goc::game {

// Width in pixels of `text` at `scale` (6px advance per glyph: 5 + 1 spacing).
int text_width(const std::string& text, int scale);

// Draw `text` with its top-left at (x, y). Unknown characters render as space.
// Lowercase is folded to uppercase.
void draw_text(goc::present::Framebuffer& fb, int x, int y, int scale,
               goc::assets::Rgba colour, const std::string& text);

// Centre `text` horizontally around cx.
void draw_text_centred(goc::present::Framebuffer& fb, int cx, int y, int scale,
                       goc::assets::Rgba colour, const std::string& text);

// Solid / outlined rectangles (menu widgets).
void fill_rect(goc::present::Framebuffer& fb, int x, int y, int w, int h,
               goc::assets::Rgba colour);
void outline_rect(goc::present::Framebuffer& fb, int x, int y, int w, int h,
                  int thickness, goc::assets::Rgba colour);
// Alpha-blended fill (HUD panel backgrounds); alpha 0..255.
void fill_rect_alpha(goc::present::Framebuffer& fb, int x, int y, int w, int h,
                     goc::assets::Rgba colour, int alpha);

}  // namespace goc::game
