#include "game/ui/chrome.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#include "game/pixel_font.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"

namespace goc::game::ui {

void draw_sprite_clipped(present::Framebuffer& out,
                         const assets::Sprite& spr, int px, int py, int S,
                         int clip_right) {
    const int vis = std::min(spr.w, (clip_right - px) / std::max(1, S));
    if (vis <= 0 || spr.h <= 0) return;
    if (vis == spr.w) {
        draw_sprite_scaled(out, spr, px, py, spr.w * S, spr.h * S);
        return;
    }
    assets::Tile t;
    t.w = vis;
    t.h = spr.h;
    t.pixels.reserve(static_cast<std::size_t>(vis) * spr.h);
    for (int r = 0; r < spr.h; ++r)
        for (int c = 0; c < vis; ++c)
            t.pixels.push_back(
                spr.pixels[static_cast<std::size_t>(r) * spr.w + c]);
    draw_tile_scaled(out, t, px, py, vis * S, spr.h * S);
}

void draw_flip_badge(present::Framebuffer& out, const AppAssets& assets,
                     int S, int view_x, int view_y, int view_w) {
    const auto& bank = assets.winicons_bank;
    if (!bank || bank->size() <= 79) return;
    const goc::assets::Sprite& b = (*bank)[79];
    if (b.w <= 0 || b.h <= 0) return;
    const int x = view_x + view_w - (b.w + 10) * S + b.hotspot_x * S;
    const int y = view_y + 5 * S + b.hotspot_y * S;
    draw_sprite_scaled(out, b, x, y, b.w * S, b.h * S);
}

void draw_chrome_frame(present::Framebuffer& out, const AppAssets& assets,
                       int S, int x, int y, int cw, int ch) {
    const auto& ui_chrome = assets.ui_chrome;
    if (!ui_chrome || ui_chrome->size() < 19) {
        outline_rect(out, x, y, cw * S + 8 * S, ch * S + 25 * S, 2,
                     kBtnBorder);
        return;
    }
    const auto put = [&](std::size_t fr, int px, int py) {
        const goc::assets::Sprite& s = (*ui_chrome)[fr];
        if (s.w <= 0) return;
        draw_sprite_scaled(out, s, px, py, s.w * S, s.h * S);
    };
    put(17, x, y);                                   // title cap
    put(1, x + (cw + 4 - 32) * S, y);                // top-right corner
    put(5, x, y + (ch + 21 - 32) * S);               // bottom-left
    put(6, x + (cw + 4 - 32) * S, y + (ch + 21 - 32) * S);  // bottom-right
    const int cols = (ch % 32) ? ch / 32 : ch / 32 - 1;
    for (int i = 0; i < cols; ++i) {
        put(3, x, y + (21 + 32 * i) * S);
        put(4, x + (cw + 4) * S, y + (21 + 32 * i) * S);
    }
    // The edge rows stop at the right corner (0x736FA0 L169-171: the clip
    // right = x+w+4-32, so a tile never overdraws it), and the top row starts
    // past the 64 px the cap covers.
    const int clip = x + (cw + 4 - 32) * S;
    const goc::assets::Sprite& top = (*ui_chrome)[2];
    const goc::assets::Sprite& bot = (*ui_chrome)[7];
    if (top.w > 0)
        for (int i = 2; x + (4 + 32 * i) * S < clip; ++i)
            draw_sprite_clipped(out, top, x + (4 + 32 * i) * S, y, S, clip);
    if (bot.w > 0)
        for (int i = 1; x + (4 + 32 * i) * S < clip; ++i)
            draw_sprite_clipped(out, bot, x + (4 + 32 * i) * S,
                                y + (ch + 21) * S, S, clip);
}

void draw_chrome_title_centred(present::Framebuffer& out,
                               const AppAssets& assets, int S, int x, int y,
                               int cw, const std::string& title,
                               assets::Rgba ink) {
    const auto& ui_font = assets.ui_font;
    const auto& ui_chrome = assets.ui_chrome;
    if (!ui_font || title.empty()) return;
    const int cap = ui_chrome && ui_chrome->size() > 17 ? (*ui_chrome)[17].w : 68;
    const int left = x + (cap - 41) * S;     // v59
    const int right = x + (4 + cw) * S;      // v61
    const int tw = ui_font->text_width(title, S);
    const int tx = left + ((right - tw - left) >> 1);
    const int ty = y + 2 * S + ((21 * S - ui_font->line_height(S)) >> 1);
    ui_font->draw(out, tx, ty, title, ink, S);
}

void draw_chrome_window(present::Framebuffer& out, const AppAssets& assets,
                        int S, int x, int y, int cw, int ch,
                        const std::string& title) {
    if (!assets.ui_chrome || assets.ui_chrome->size() < 19) {
        fill_rect_alpha(out, x, y, cw * S + 8 * S, ch * S + 25 * S, kPanel,
                        225);
        outline_rect(out, x, y, cw * S + 8 * S, ch * S + 25 * S, 2,
                     kBtnBorder);
        return;
    }
    // Client fill first (panels paint their surface over the chrome).
    fill_rect(out, x + 4 * S, y + 21 * S, cw * S, ch * S, kCream);
    draw_chrome_frame(out, assets, S, x, y, cw, ch);
    // Title text: left-aligned at capWidth-41 (align mode 1), font 3.
    const auto& ui_font = assets.ui_font;
    if (ui_font && !title.empty()) {
        const int tx = x + (69 - 41) * S;
        const int ty = y + 2 * S + (21 * S - ui_font->line_height(S)) / 2;
        ui_font->draw(out, tx, ty, title, assets::Rgba{10, 10, 10, 255}, S);
    }
}

int wnd_hit(int S, int x, int y, int cw, int ch, int strip_h, int strip_w,
            float mx, float my) {
    const int m_x = static_cast<int>(std::floor(mx));
    const int m_y = static_cast<int>(std::floor(my));
    // L52-71: the bands, 4 px wide at the left and top, 8 at the right and
    // bottom (they overlap the border and the client's last pixels).
    if (x > m_x || x + (cw + 8) * S < m_x) return 0;
    if (y > m_y || y + (ch + 25) * S < m_y) return 0;
    const bool left = x + 4 * S > m_x;
    const bool right = x + cw * S < m_x;
    const bool top = y + 4 * S > m_y;
    const bool bottom = y + (ch + 17) * S < m_y;
    if (left && top) return 1;
    if (left && bottom) return 2;
    if (right && top) return 3;
    if (right && bottom) return 4;
    if (left) return 5;
    if (right) return 6;
    if (top) return 7;
    if (bottom) return 8;
    const int v11 = m_x - x - 4 * S;
    if (strip_h > 0) {
        if (y + (21 + strip_h) * S < m_y) return 9;
        if (y + 21 * S < m_y) {
            if (strip_w * S < v11) return 11;
            return 100 + v11 / (24 * S);
        }
    } else if (y + 21 * S <= m_y) {
        return 9;
    }
    // L371-374: style 2 has one box, so past it is all title.
    return v11 < 25 * S ? 400 : 402;
}

int chrome_hit(int S, int x, int y, float mx, float my) {
    if (my < y || my >= y + 21 * S) return 0;
    const float v11 = mx - x - 4 * S;
    if (v11 < 0) return 0;
    if (v11 < 25 * S) return 400;
    return 402;
}

}  // namespace goc::game::ui
