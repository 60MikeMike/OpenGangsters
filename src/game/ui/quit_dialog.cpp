#include "game/ui/quit_dialog.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "game/pixel_font.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

namespace {
// Buttons.spr frame sizes and TextFont's line, if the art is missing.
constexpr int kBtnW = 55, kBtnH0 = 32, kLineH = 15;
// The margins of 0x4A5480: +0x84 top 4, +0x86/+0x87 sides 4, +0x88 bottom 4,
// +0x89 8 between the buttons, +0x85 32 of room over the button row.
constexpr int kMargin = 4, kBetween = 8, kRoom = 32;

const SprFont* text_font(const AppAssets& a) {
    return a.ui_font ? &*a.ui_font : nullptr;
}
int frame_w(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size())
        return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].w;
}
int frame_h(const AppAssets& a, int fr, int fallback) {
    if (!a.msgbox_buttons || static_cast<std::size_t>(fr) >= a.msgbox_buttons->size())
        return fallback;
    return (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].h;
}
// 0x401ED8 + 0x6A36C0: greedy wrap between the side margins.
std::vector<std::string> wrapped(const AppAssets& a, int cw) {
    return wrap_text(text_font(a), book::kOptQuitAsk, cw - 2 * kMargin);
}
// 0x408FC6: inside the frame, on one of its opaque pixels.
bool over_face(const AppAssets& a, int fr, int rx, int ry) {
    if (!a.msgbox_buttons) {
        return rx >= 0 && ry >= 0 && rx < kBtnW && ry < 30;
    }
    if (static_cast<std::size_t>(fr) >= a.msgbox_buttons->size()) return false;
    const assets::Sprite& s = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)];
    if (rx < 0 || ry < 0 || rx >= s.w || ry >= s.h) return false;
    return s.pixels[static_cast<std::size_t>(ry) * s.w + rx].a != 0;
}
}  // namespace

QuitDialogWindow::Geometry QuitDialogWindow::measure(int sw, int sh, int w_yes,
                                                     int w_no, int h0,
                                                     int line_h, int lines) {
    Geometry g;
    // 0x4A5830: the buttons set the width, 0x736B90 aligns it down to 4.
    g.cw = (w_yes + w_no + kBetween + 2 * kMargin) & ~3;
    // 0x6A36C0 returns top + lines * step; the client grows a line at a time.
    const int base = kRoom + h0;
    const int text = kMargin + lines * line_h;
    const int steps = line_h > 0 ? (text + line_h - 1) / line_h : 0;
    g.ch = base + steps * line_h;
    // The button row: h + 32 - 4 - base, so h - 4 - h0. With two buttons the
    // spare width goes between them.
    g.btn_y = g.ch + kRoom - kMargin - base;
    g.yes_x = kMargin;
    g.no_x = kMargin + (g.cw - 2 * kMargin - w_yes - w_no) + w_yes;
    // 0x4A6010 centres the client's size, then 0x736B90 aligns x down.
    g.x = ((sw - g.cw) >> 1) & ~3;
    g.y = (sh - g.ch) >> 1;
    return g;
}

void QuitDialogWindow::place() {
    const int w_yes = frame_w(assets_, kFaceYes, kBtnW);
    const int w_no = frame_w(assets_, kFaceNo, kBtnW);
    const int h0 = frame_h(assets_, 0, kBtnH0);
    const SprFont* f = text_font(assets_);
    const int lh = f ? f->line_height(1) : kLineH;
    const int cw = (w_yes + w_no + kBetween + 2 * kMargin) & ~3;
    const int lines = static_cast<int>(wrapped(assets_, cw).size());
    geo_ = measure(sw_, sh_, w_yes, w_no, h0, lh, lines);
}

void QuitDialogWindow::raise() {
    if (active_) return;   // 0x738EB0: 0x62ED40(17), never a second one
    active_ = true;
    held_ = 0;
    pressed_ = false;
    dragging_ = false;
    place();
}

void QuitDialogWindow::close() {
    active_ = false;
    held_ = 0;
    pressed_ = false;
    dragging_ = false;
}

void QuitDialogWindow::confirm() {
    if (!active_) return;
    close();
    if (on_yes) on_yes();
}

int QuitDialogWindow::code_at(int S, float x, float y) const {
    if (!active_) return 0;
    const int code = wnd_hit(S, geo_.x * S, geo_.y * S, geo_.cw, geo_.ch, 0, 0, x, y);
    if (code != 9) return code;
    const int rx = (static_cast<int>(std::floor(x)) - geo_.x * S) / S - kMargin;
    const int ry = (static_cast<int>(std::floor(y)) - geo_.y * S) / S - 21;
    if (over_face(assets_, kFaceYes, rx - geo_.yes_x, ry - geo_.btn_y)) return kYesId;
    if (over_face(assets_, kFaceNo, rx - geo_.no_x, ry - geo_.btn_y)) return kNoId;
    return 9;
}

void QuitDialogWindow::pointer(const FrameContext& fc,
                               const platform::InputFrame& in) {
    if (!active_) return;
    const int S = std::max(1, fc.wnd_scale);
    if (in.clicked) {
        const int code = code_at(S, in.click_x, in.click_y);
        if (code == 400) {   // 0x4A5E60
            close();
            return;
        }
        if (code == 402) {   // 0x7360C0
            dragging_ = true;
            last_x_ = static_cast<int>(in.click_x) / S;
            last_y_ = static_cast<int>(in.click_y) / S;
        }
        if (code != 0) pressed_ = true;
        held_ = (code == kYesId || code == kNoId) ? code : 0;
    }
    if (dragging_) {
        if (in.lmb_down) {
            // 0x736110: bounds x in [-w, screen], y in [0, screen].
            const int mx = static_cast<int>(in.mouse_x) / S;
            const int my = static_cast<int>(in.mouse_y) / S;
            geo_.x = std::clamp(geo_.x - (last_x_ & ~3) + mx, -geo_.cw, sw_) & ~3;
            geo_.y = std::clamp(geo_.y - last_y_ + my, 0, sh_);
            last_x_ = mx;
            last_y_ = my;
        } else {
            dragging_ = false;
        }
    }
    if (pressed_ && !in.lmb_down) {
        pressed_ = false;
        held_ = 0;
        const int code = code_at(S, in.mouse_x, in.mouse_y);
        if (code == kYesId) {
            confirm();
        } else if (code == kNoId) {
            close();
        }
    }
}

void QuitDialogWindow::layout(const FrameContext& fc) {
    const int S = std::max(1, fc.wnd_scale);
    const int sw = fc.fb.w / S, sh = fc.fb.h / S;
    if (sw == sw_ && sh == sh_) return;
    sw_ = sw;
    sh_ = sh;
    if (active_) place();   // the screen changed under it: centred again
}

void QuitDialogWindow::draw(FrameContext& fc) {
    if (!active_) return;
    present::Framebuffer& out = fc.fb;
    const int S = std::max(1, fc.wnd_scale);
    const int x = geo_.x * S, y = geo_.y * S;
    const int cx = x + kMargin * S, cy = y + 21 * S;
    const assets::Rgba fill =
        assets_.pal ? (*assets_.pal)[kFill] : assets::Rgba{212, 196, 160, 255};
    const assets::Rgba ink =
        assets_.pal ? (*assets_.pal)[kInk] : assets::Rgba{40, 28, 12, 255};
    fill_rect(out, cx, cy, geo_.cw * S, geo_.ch * S, fill);
    draw_chrome_frame(out, assets_, S, x, y, geo_.cw, geo_.ch);
    if (const SprFont* f = text_font(assets_)) {
        const int lh = f->line_height(S);
        int ty = cy + kMargin * S;
        for (const std::string& line : wrapped(assets_, geo_.cw)) {
            f->draw(out, cx + kMargin * S, ty, line, ink, S);
            ty += lh;
        }
    }
    if (assets_.msgbox_buttons) {
        const auto put = [&](int fr, int bx) {
            if (static_cast<std::size_t>(fr) >= assets_.msgbox_buttons->size()) return;
            const assets::Sprite& s =
                (*assets_.msgbox_buttons)[static_cast<std::size_t>(fr)];
            if (s.w > 0)
                draw_sprite_scaled(out, s, cx + bx * S, cy + geo_.btn_y * S,
                                   s.w * S, s.h * S);
        };
        put(kFaceYes + (held_ == kYesId ? 1 : 0), geo_.yes_x);
        put(kFaceNo + (held_ == kNoId ? 1 : 0), geo_.no_x);
    }
}

int QuitDialogWindow::hit(const FrameContext& fc, float x, float y) const {
    if (!active_) return -1;
    switch (code_at(std::max(1, fc.wnd_scale), x, y)) {
        case 400:
        case kYesId:
        case kNoId: return 8;
        case 402: return 11;   // +0x2C: movable
        case 9: return 10;
        // The grab: outside it, no window is hovered (0x62D850: the deny
        // cursor), and +0x30 clear makes the edges deny too.
        default: return 9;
    }
}

}  // namespace goc::game::ui
