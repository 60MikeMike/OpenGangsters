#include "game/ui/street_overlays.h"

#include <algorithm>
#include <cstdio>

#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"

namespace goc::game::ui {

using assets::Rgba;

// ---- week-ended interstitial ----------------------------------------------

void WeekEndWindow::origin(const present::Framebuffer& out, int S, int& x,
                           int& y) {
    x = (out.w - (kW + 8) * S) / 2;
    y = (out.h - (kH + 25) * S) / 2 - 60;
}

WidgetRect WeekEndWindow::ok_rect(const present::Framebuffer& out, int S) {
    int x, y;
    origin(out, S, x, y);
    return {x + 4 * S + (kW / 2 - 32) * S, y + 21 * S + (kH - 24) * S, 64 * S,
            16 * S};
}

// The OK widget (window px, list origin 0,0) — the one rect the
// draw, the cursor walk and the click routing read.
void WeekEndWindow::layout(const FrameContext& fc) {
    widgets_.clear();
    widgets_.add(kOkId, ok_rect(fc.fb, fc.wnd_scale), [this] {
        state.ok = true;   // OK (widget 408): advance this frame
    });
}

void WeekEndWindow::draw(FrameContext& fc) {
    if (!state.active) return;
    if (widgets_.empty()) layout(fc);
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    int x, y;
    origin(out, S, x, y);
    draw_chrome_window(out, assets_, S, x, y, kW, kH, "Week Ended");
    const auto& ui_font = assets_.ui_font;
    if (!ui_font) return;
    char t[48];
    std::snprintf(t, sizeof(t), "Week %u has ended.", state.week);
    ui_font->draw_centred(out, x + (4 + kW / 2) * S, y + 21 * S + 10 * S, t,
                          Rgba{10, 10, 10, 255}, static_cast<float>(S));
    const WidgetRect& r = widgets_.widgets().front().rect;
    const int rx = r.x, ry = r.y, rw = r.w, rh = r.h;
    fill_rect_alpha(out, rx, ry, rw, rh, Rgba{60, 50, 38, 255}, 230);
    outline_rect(out, rx, ry, rw, rh, 2, kAccent);
    ui_font->draw_centred(out, rx + rw / 2,
                          ry + (rh - ui_font->line_height(1.5f)) / 2, "OK",
                          Rgba{235, 225, 200, 255}, 1.5f);
    // Hint rides ABOVE the OK row: at 720p the old below-the-button berth
    // clipped against the panel's bottom border (round-2 P3-1, re-confirmed
    // round 3 crop_hh08_caption).
    ui_font->draw_centred(out, x + (4 + kW / 2) * S,
                          ry - ui_font->line_height(1.0f) - 2 * S,
                          "RETURN reads the paper", Rgba{90, 80, 65, 255},
                          1.0f);
}

// The type-18 window is not movable: its title maps 402 -> deny 9.
int WeekEndWindow::hit(const FrameContext& fc, float x, float y) const {
    if (!state.active) return -1;
    const int S = fc.wnd_scale;
    int wx0, wy0;
    origin(fc.fb, S, wx0, wy0);
    if (!point_in_rect(x, y, wx0, wy0, (kW + 8) * S, (kH + 25) * S))
        return -1;
    const int h0 = chrome_hit(S, wx0, wy0, x, y);
    int want = h0 == 402 ? 9 : h0 == 400 ? 8 : 10;
    if (widgets_.at(x, y)) want = 8;   // OK widget
    return want;
}

// The OK widget acts; the rest of the window body swallows the press.
bool WeekEndWindow::click(FrameContext& fc, float x, float y) {
    if (!state.active) return false;
    if (widgets_.click(x, y)) return true;
    const int S = fc.wnd_scale;
    int wx0, wy0;
    origin(fc.fb, S, wx0, wy0);
    return point_in_rect(x, y, wx0, wy0, (kW + 8) * S, (kH + 25) * S);
}

// ---- pre-week planning plaque ----------------------------------------------

WidgetRect PlanningPlaque::button_rect(const present::Framebuffer& out) const {
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int wpre = hud_text_width(f, kPre, 2);
    const int wbtn = hud_text_width(f, kBtn, 2);
    const int lh = hud_line_height(f, 2);
    const int x2 = (out.w - (wpre + wbtn)) / 2;
    return {x2 + wpre - 6, kTop + lh + 12 - 4, wbtn + 12, lh + 8};
}

bool PlanningPlaque::up() const {
    return world_.planning() && !book_open_ && !week_end_.active;
}

void PlanningPlaque::layout(const FrameContext& fc) {
    widgets_.clear();
    widgets_.add(kBeginId, button_rect(fc.fb), [this] { on_begin_(); });
}

void PlanningPlaque::draw(FrameContext& fc) {
    if (!up()) return;
    if (widgets_.empty()) layout(fc);
    present::Framebuffer& out = fc.fb;
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    char l1[48];
    // 1-based display (the upcoming week; original 0x5EE370 titles
    // "Week %i [of %i]" with counter+1).
    std::snprintf(l1, sizeof(l1), "WEEK %u - PLANNING", world_.week() + 1);
    const int w1 = hud_text_width(f, l1, 2);
    const int wpre = hud_text_width(f, kPre, 2);
    const int wbtn = hud_text_width(f, kBtn, 2);
    const int lh = hud_line_height(f, 2);
    const int wall = std::max(w1, wpre + wbtn) + 24;
    const int x = (out.w - wall) / 2, y = kTop;
    const int hall = lh * 2 + 26;
    fill_rect_alpha(out, x, y, wall, hall, Rgba{34, 28, 16, 255}, 225);
    outline_rect(out, x, y, wall, hall, 2, kAccent);
    hud_text(out, f, (out.w - w1) / 2, y + 6, 2, kAccent, l1);
    const int x2 = (out.w - (wpre + wbtn)) / 2;
    hud_text(out, f, x2, y + lh + 12, 2, kWhite, kPre);
    const WidgetRect& r = widgets_.widgets().front().rect;
    fill_rect_alpha(out, r.x, r.y, r.w, r.h, Rgba{60, 50, 38, 255}, 230);
    outline_rect(out, r.x, r.y, r.w, r.h, 1, kAccent);
    hud_text(out, f, x2 + wpre, y + lh + 12, 2, Rgba{235, 225, 200, 255},
             kBtn);
}

// Only the begin-week hotspot is live: the plaque body neither shows the
// arrow nor swallows a press (the city click below it still lands).
int PlanningPlaque::hit(const FrameContext& fc, float x, float y) const {
    (void)fc;
    if (!up()) return -1;
    return widgets_.at(x, y) ? 8 : -1;
}

bool PlanningPlaque::click(FrameContext& fc, float x, float y) {
    (void)fc;
    if (!up()) return false;
    return widgets_.click(x, y);
}

// ---- tooltip chip -----------------------------------------------------------

void TooltipChip::draw(FrameContext& fc) {
    if (!state.active) return;
    present::Framebuffer& out = fc.fb;
    // Tooltip chip surface (0x754570): palette-253 fill, 213 rule,
    // colour-134 text — set in the ORIGINAL'S TOOLTIP FONT (spec §3.3;
    // TextFont was standing in before the bank was loaded).
    const auto& pal = assets_.pal;
    const Rgba bg = (*pal)[253], rule = (*pal)[213], tink = (*pal)[134];
    fill_rect_alpha(out, state.x, state.y, state.w, state.h, bg, 245);
    outline_rect(out, state.x, state.y, state.w, state.h, 1, rule);
    const SprFont* cf = assets_.tip_font
                            ? &*assets_.tip_font
                            : (assets_.ui_font ? &*assets_.ui_font : nullptr);
    hud_text(out, cf, state.x + 6, state.y + 4, 2, tink, state.label);
}

}  // namespace goc::game::ui
