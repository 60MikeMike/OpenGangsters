// The focus ring over widget lists: the gamepad d-pad
// walks the focusable widgets of the screen that is up (the menu page, the
// management book's live pages), the virtual cursor jumps onto the focused
// widget and the pad's South button presses it — so every screen built on
// a WidgetList is pad-drivable without per-screen code. A ring outlines the
// focused widget while focus is active.
//
// Retail read no pad (a recode extension): focus only becomes active on a
// d-pad press and drops as soon as the mouse moves, so a mouse/keyboard
// session (and every golden capture) never shows a ring.
//
// Focusable = a live widget with a click action. A widget's focus_order
// (>= 0) puts it first in its own focus_step ring; the d-pad uses SPATIAL
// navigation: the nearest widget whose centre lies in the pressed
// direction (primary distance + 2 x the off-axis distance).
#pragma once

#include <cmath>
#include <cstdlib>

#include "assets/pal/palette.h"
#include "game/ui/widget.h"

namespace goc::present {
struct Framebuffer;
}

namespace goc::game::ui {

class FocusRing {
public:
    bool active() const { return active_; }
    int id() const { return id_; }
    const WidgetRect& rect() const { return rect_; }
    // The focused widget's centre (window px) — where the cursor sits.
    float cx() const { return static_cast<float>(rect_.x) + rect_.w * 0.5f; }
    float cy() const { return static_cast<float>(rect_.y) + rect_.h * 0.5f; }

    void drop() { active_ = false; }

    // Re-find the focused widget in this frame's list (widgets move with
    // the layout); drops the focus when it is gone.
    void refresh(const WidgetList& wl) {
        if (!active_) return;
        for (const Widget& w : wl.widgets())
            if (w.id == id_ && focusable(w)) {
                rect_ = w.rect;
                return;
            }
        active_ = false;
    }

    // One d-pad press (dx, dy in {-1, 0, 1}, one axis). From no focus the
    // press focuses the focusable widget nearest the cursor (px, py).
    // Returns true when the focus moved / appeared.
    bool step(const WidgetList& wl, int dx, int dy, float px, float py) {
        const Widget* best = nullptr;
        float best_score = 0.0f;
        const float ox = active_ ? cx() : px, oy = active_ ? cy() : py;
        for (const Widget& w : wl.widgets()) {
            if (!focusable(w) || (active_ && w.id == id_)) continue;
            const float wx = w.rect.x + w.rect.w * 0.5f - ox;
            const float wy = w.rect.y + w.rect.h * 0.5f - oy;
            float score;
            if (active_) {
                const float primary = dx != 0 ? wx * dx : wy * dy;
                const float off = dx != 0 ? std::fabs(wy) : std::fabs(wx);
                if (primary <= 0.0f) continue;
                score = primary + 2.0f * off;
            } else {
                score = std::fabs(wx) + std::fabs(wy);
            }
            if (!best || score < best_score) {
                best = &w;
                best_score = score;
            }
        }
        if (!best) return false;
        active_ = true;
        id_ = best->id;
        rect_ = best->rect;
        return true;
    }

    static bool focusable(const Widget& w) {
        return w.live && static_cast<bool>(w.on_click) && w.rect.w > 0 &&
               w.rect.h > 0;
    }

private:
    bool active_ = false;
    int id_ = 0;
    WidgetRect rect_{};
};

// The ring: a 2-px outline just outside the focused widget's rect.
void draw_focus_ring(present::Framebuffer& fb, const FocusRing& f,
                     assets::Rgba colour);

}  // namespace goc::game::ui
