// The street Order Box (see order_box.h for the retail anchors).
#include "game/ui/order_box.h"

#include <algorithm>
#include <cstddef>

#include "game/pixel_font.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"

namespace goc::game::ui {

void OrderBox::size_from(const AppAssets& assets, int S) {
    const auto& bank = assets.winicons_bank;
    if (!bank || bank->size() <= static_cast<std::size_t>(kFrameBase)) {
        set_size(0, 0);
        return;
    }
    const goc::assets::Sprite& f = (*bank)[static_cast<std::size_t>(kFrameBase)];
    set_size(f.w * S, f.h * S);
}

void OrderBox::open_at(int mx, int my, const Rect& client,
                       const ClockRect& clock, int screen_w) {
    // 0x70DA90 L29-45: the mouse, held inside the client for the box size.
    x_ = mx;
    y_ = my;
    if (x_ < client.l) x_ = client.l;
    if (y_ < client.t) y_ = client.t;
    if (w_ + x_ > client.r) x_ = client.r - w_;
    if (h_ + y_ > client.b) y_ = client.b - h_;
    // L46-58: clear of the clock (inclusive edges, as retail compares).
    if (x_ + w_ >= clock.x) {
        const int clock_r = clock.x + clock.w;
        if (clock_r >= x_ && clock.y + clock.h >= y_ && h_ + y_ >= clock.y) {
            if ((screen_w >> 1) <= clock.x)
                x_ = clock.x - w_ - 1;
            else
                x_ = clock_r + 1;
        }
    }
    // L59-70: held inside the client again.
    if (x_ < client.l) x_ = client.l;
    if (y_ < client.t) y_ = client.t;
    if (w_ + x_ > client.r) x_ = client.r - w_;
    if (h_ + y_ > client.b) y_ = client.b - h_;
}

int OrderBox::hit(float mx, float my, int S) const {
    if (!open()) return 0;
    // 0x70BC00 L44-52: the pointer as a whole pixel (dword_80C9D0 / D4).
    const int px = static_cast<int>(mx), py = static_cast<int>(my);
    if (x_ + kInset * S > px) return 0;
    if (x_ + (kInset + kButtonW) * S < px) return 0;
    if (py < y_ + kInset * S) return 0;
    // L53-103: six 22-px bands, 413..418; past y + 136 nothing.
    for (int i = 0; i < 6; ++i)
        if (py < y_ + (kInset + kButtonH * (i + 1)) * S) return kFirstId + i;
    return 0;
}

void OrderBox::draw(present::Framebuffer& out, const AppAssets& assets, int S,
                    int armed_mode) const {
    if (!open()) return;
    const auto& bank = assets.winicons_bank;
    if (!bank) return;
    // 0x40658C -> 0x6A0820 adds the frame's hotspot.
    const auto put = [&](int fr, int px, int py) {
        if (fr < 0 || static_cast<std::size_t>(fr) >= bank->size()) return;
        const goc::assets::Sprite& s = (*bank)[static_cast<std::size_t>(fr)];
        if (s.w <= 0 || s.h <= 0) return;
        draw_sprite_scaled(out, s, px + s.hotspot_x * S, py + s.hotspot_y * S,
                           s.w * S, s.h * S);
    };
    put(kFrameBase, x_, y_);
    // L111-126 with the 0x709380 L597-607 states: only the armed mode's
    // button is 1 (lit); no button is ever 2 (fr 44).
    if (armed_mode >= 0 && armed_mode < 5)
        put(kFrameLit0 + armed_mode, x_ + kInset * S,
            y_ + (kInset + kButtonH * armed_mode) * S);
}

void OrderBox::draw_caption(present::Framebuffer& out, const AppAssets& assets,
                            int S, int id) const {
    const int row = caption_row(id);
    if (!open() || row <= 0 || !assets.pal) return;
    const auto& tips = assets.tooltips;
    const std::size_t ti = static_cast<std::size_t>(row - 1);
    if (ti >= tips.size() || tips[ti].empty()) return;
    const std::string& cap = tips[ti];
    const SprFont* cf = assets.tip_font  ? &*assets.tip_font
                        : assets.ui_font ? &*assets.ui_font
                                         : nullptr;
    const int tw = cf ? cf->text_width(cap, 1) : static_cast<int>(cap.size()) * 6;
    const int th = cf ? cf->line_height(1) : 10;
    const int w = tw + 12, h = th + 8;
    // 0x70BC00: the anchor this[65] / this[66] = (x + 34, the band's top).
    int ax = x_ + kCaptionDx * S;
    int ay = y_ + (kInset + kButtonH * (id - kFirstId)) * S;
    ax = std::clamp(ax, 0, std::max(0, out.w - w));
    ay = std::clamp(ay, 0, std::max(0, out.h - h));
    // The strip captions' plate (world_strip.cpp: palette 253 / 213 / 134).
    const auto& pal = *assets.pal;
    fill_rect_alpha(out, ax, ay, w, h, pal[253], 245);
    outline_rect(out, ax, ay, w, h, 1, pal[213]);
    hud_text(out, cf, ax + 6, ay + 4, 2, pal[134], cap);
}

}  // namespace goc::game::ui
