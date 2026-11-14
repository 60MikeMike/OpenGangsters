// The app shell's shared UI palette and HUD text helpers, moved out of
// app.cpp's anonymous namespace so the extracted screen modules and
// the remaining shell draw with the same constants. These are recode chrome
// colours, not retail palette entries (the retail tones come from game.pal
// at the call sites, e.g. the tooltip chip's 253 / 213 / 134).
#pragma once

#include <cstddef>
#include <string>

#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "present/views/iso_view.h"

namespace goc::game {

inline constexpr assets::Rgba kBg{10, 12, 18, 255};
inline constexpr assets::Rgba kMenuBg{16, 18, 26, 255};
inline constexpr assets::Rgba kGold{212, 175, 55, 255};
inline constexpr assets::Rgba kWhite{230, 230, 230, 255};
inline constexpr assets::Rgba kGrey{140, 140, 150, 255};
inline constexpr assets::Rgba kBtn{40, 44, 58, 255};
inline constexpr assets::Rgba kBtnHover{58, 64, 84, 255};
inline constexpr assets::Rgba kBtnBorder{120, 128, 150, 255};
inline constexpr assets::Rgba kPanel{14, 16, 24, 255};
inline constexpr assets::Rgba kAccent{212, 175, 55, 255};

// Per-gang HUD colours (same palette as the entity markers/washes; the
// ring/dot ART tones — NOT the retail text LUT, present/views/gang_text.h).
inline assets::Rgba hud_gang_colour(std::size_t i) {
    static const assets::Rgba kC[] = {
        {230, 60, 60, 255}, {60, 120, 230, 255}, {70, 200, 90, 255},
        {230, 200, 60, 255}};
    return kC[i % 4];
}

// Text helpers: the original TextFont.spr when present, the pixel font as
// the fallback (`scale` applies to the fallback only).
inline int hud_text_width(const SprFont* font, const std::string& s,
                          int scale) {
    return font ? font->text_width(s) : text_width(s, scale);
}
inline int hud_line_height(const SprFont* font, int scale) {
    return font ? font->line_height() + 2 : 9 * scale;
}
inline void hud_text(present::Framebuffer& fb, const SprFont* font, int x,
                     int y, int scale, assets::Rgba colour,
                     const std::string& s) {
    if (font)
        font->draw(fb, x, y, s, colour);
    else
        draw_text(fb, x, y, scale, colour, s);
}

}  // namespace goc::game
