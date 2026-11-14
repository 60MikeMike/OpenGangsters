// The floating-window chrome (wnd_draw_chrome 0x736FA0
// §1/§2) and its title-bar hit test (wnd_hit_test 0x735820), shared by every
// floating window — the telegram reader, the week-end interstitial, the
// business popup, the watch windows. Moved out of app.cpp's run().
//
// Geometry: borders L/R 4 px, title 21 px, bottom 4 px; outer = (cw+8,
// ch+25) design px, every term times the chrome tier S (game::wnd_tier).
#pragma once

#include <string>

#include "game/app_assets.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

inline constexpr assets::Rgba kCream{251, 244, 224, 255};   // client fill
                                                            // (palette 255)

// Themed frame from Sprites.spr: cap fr 17 (one close box) + fr 1 corner +
// fr 2 top tiles; fr 3/4 side columns; fr 5/6 bottom corners + fr 7 tiles;
// the title left-aligned at capWidth-41 in TextFont. Asset-less boots get a
// plain panel.
void draw_chrome_window(present::Framebuffer& out, const AppAssets& assets,
                        int S, int x, int y, int cw, int ch,
                        const std::string& title);

// Title-bar hit codes (wnd_hit_test 0x735820) for the window whose outer
// top-left is (x,y): 400 close box, 402 title drag, 0 elsewhere.
int chrome_hit(int S, int x, int y, float mx, float my);

// The chrome alone (0x736FA0 L117-206): no client fill and no title, for a
// window that paints its own client (a full-screen view keeps the world).
void draw_chrome_frame(present::Framebuffer& out, const AppAssets& assets,
                       int S, int x, int y, int cw, int ch);
// The title centred between the cap and the right border (0x736FA0 L235-246,
// align mode 0), in `ink` (the 0x7388B0 renderer's colour argument).
void draw_chrome_title_centred(present::Framebuffer& out,
                               const AppAssets& assets, int S, int x, int y,
                               int cw, const std::string& title,
                               assets::Rgba ink);
// A sprite cut off at x = clip_right (the clip 0x736FA0 L169-171 holds).
void draw_sprite_clipped(present::Framebuffer& out,
                         const assets::Sprite& spr, int px, int py, int S,
                         int clip_right);

// The flip badge: WindowIcons (dword_80CA24) frame 79,
// which retail paints right after the compose of a flipped view - the street
// draw 0x7074E0 (L58-62) and the watch window's draw 0x4A8D10 (L40-47) - at
// x = view_x + view_w - w(79) - 10, y = view_y + 5, plus the frame's hotspot
// (0x6A0820 adds its +4 / +6). view_x / view_y = the view's top-left under
// the strip (the street's client, the watch window's client below its
// strip), view_w = the width the draw hands it (the street: its OUTER window
// width, 0x738490; the watch window: its client width), all in screen px;
// the sprite terms are times S.
void draw_flip_badge(present::Framebuffer& out, const AppAssets& assets,
                     int S, int view_x, int view_y, int view_w);

// The whole wnd_hit_test 0x735820 for a themed window of client size
// (cw,ch) with a title cap of style 2 (one box): 0 outside, 1-8 the edge
// bands (1 TL, 2 BL, 3 TR, 4 BR, 5 L, 6 R, 7 T, 8 B), 400 close box, 402
// title, 9 client; with a strip (strip_h > 0), 100+n its slots and 11 past
// the strip's art (strip_w px). All terms times S; the mouse is taken as a
// whole pixel, as retail's dword_80C9D0/D4.
int wnd_hit(int S, int x, int y, int cw, int ch, int strip_h, int strip_w,
            float mx, float my);

}  // namespace goc::game::ui
