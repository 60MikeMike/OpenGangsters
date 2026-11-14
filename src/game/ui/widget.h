// The per-frame widget list — ONE geometry per screen per
// frame, consumed by every pass (draw, hover, the cursor pick, click
// routing). Before it each pass re-derived its rects: the book carries three
// copies of its geometry (draw / hover / click) and the floating windows
// recomputed theirs in four places. The menu's layout_page -> vector<Widget>
// pattern, generalised.
//
// Immediate mode: a widget carries geometry, identity and its action, never
// its appearance. Consumers read the live state when they paint, so a click
// earlier in the frame shows in that frame's pixels.
//
// Rects are relative to the list's ORIGIN (a floating window's outer top-
// left; 0,0 for a full-screen list), so a list built once per frame stays
// exact while its window is dragged or clamped later in the same frame:
// every consumer passes the window's CURRENT integer origin, and the tests
// are the half-open window-space ui::point_in_rect the callers used.
//
// Hit order: the FIRST widget added that contains the point wins (list
// order = front-to-back). Paint passes walk the list in add order too.
//
// The controller seam: focus_order ranks the focusable widgets for
// d-pad navigation (-1 = skipped). The modding seam: rects come
// from the tables (ui/book_tables.h) wherever a table exists.
#pragma once

#include <cstddef>
#include <functional>
#include <utility>
#include <vector>

#include "game/ui/page_space.h"

namespace goc::game::ui {

// A widget rect in window px, relative to the list origin.
struct WidgetRect {
    int x = 0, y = 0, w = 0, h = 0;
};

struct Widget {
    WidgetRect rect;                  // relative to the list origin
    int id = 0;                       // stable id: the retail widget id where
                                      // one exists (e.g. the reader's 408-413)
    bool hover = false;               // under the pointer (WidgetList::hover)
    std::function<void()> on_click;   // the click action (empty = inert)
    int focus_order = -1;             // d-pad focus slot (-1 = not focusable)
    // False = a click target the cursor pick reports as dead
    // paper — a pre-existing cursor/click disagreement the book's page
    // moves keep as data (named at each layout site) until its own fix.
    bool live = true;
};

class WidgetList {
public:
    Widget& add(int id, WidgetRect r, std::function<void()> on_click = {},
                int focus_order = -1) {
        Widget w;
        w.rect = r;
        w.id = id;
        w.on_click = std::move(on_click);
        w.focus_order = focus_order;
        ws_.push_back(std::move(w));
        return ws_.back();
    }
    void clear() { ws_.clear(); }
    bool empty() const { return ws_.empty(); }
    std::size_t size() const { return ws_.size(); }
    const std::vector<Widget>& widgets() const { return ws_; }

    // The front-most widget under window point (px,py) for a list placed at
    // (ox,oy); nullptr when the point misses every widget.
    template <typename P>
    const Widget* at(P px, P py, int ox = 0, int oy = 0) const {
        for (const Widget& w : ws_)
            if (contains(w, px, py, ox, oy)) return &w;
        return nullptr;
    }
    // The hover pass: refresh every widget's hover flag for the pointer;
    // returns the front-most hovered widget (nullptr = none).
    template <typename P>
    const Widget* hover(P px, P py, int ox = 0, int oy = 0) {
        const Widget* front = nullptr;
        for (Widget& w : ws_) {
            w.hover = contains(w, px, py, ox, oy);
            if (w.hover && front == nullptr) front = &w;
        }
        return front;
    }
    // Click routing: run the hit widget's action. true = a widget took the
    // click (an inert one consumes it too — a dead hit, like retail's
    // hit code 11).
    template <typename P>
    bool click(P px, P py, int ox = 0, int oy = 0) const {
        const Widget* w = at(px, py, ox, oy);
        if (w == nullptr) return false;
        if (w->on_click) w->on_click();
        return true;
    }

    // seam: the focusable widget `dir` (+1 / -1) steps from widget
    // `id` in focus_order (wrapping); an unknown / unfocusable `id` starts
    // from the first (dir > 0) or last (dir < 0) slot. nullptr = nothing in
    // the list is focusable.
    const Widget* focus_step(int id, int dir) const {
        std::vector<const Widget*> ring;
        for (const Widget& w : ws_)
            if (w.focus_order >= 0) ring.push_back(&w);
        if (ring.empty()) return nullptr;
        for (std::size_t i = 1; i < ring.size(); ++i)   // stable insertion
            for (std::size_t j = i; j > 0 &&
                                    ring[j]->focus_order <
                                        ring[j - 1]->focus_order;
                 --j)
                std::swap(ring[j], ring[j - 1]);
        const std::size_t n = ring.size();
        for (std::size_t i = 0; i < n; ++i)
            if (ring[i]->id == id)
                return ring[dir < 0 ? (i + n - 1) % n : (i + 1) % n];
        return dir < 0 ? ring.back() : ring.front();
    }

private:
    template <typename P>
    static bool contains(const Widget& w, P px, P py, int ox, int oy) {
        return point_in_rect(px, py, ox + w.rect.x, oy + w.rect.y, w.rect.w,
                             w.rect.h);
    }

    std::vector<Widget> ws_;
};

}  // namespace goc::game::ui
