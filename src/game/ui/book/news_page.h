// The newspaper page's INPUT (mode 11; the paper's pixels are
// the game/ui/newspaper module): the seven section tabs (ids 101-107
// at y 95 — the strip art orders the icons SECTIONS-FIRST with the mini
// front page LAST), the reader-opened paper's shared top-tab map (retail
// 0x5EB600 dispatches 700-707 like every page handler — the
// double-switch), the corner fold (News fr27), and the auto-presented
// paper's click-anywhere dismiss (P2-4: edge-triggered, to the city — or,
// while PLANNING, to the book, where the plan is assigned).
#pragma once

#include <functional>

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

// The shell's half of the paper's exits: close the book back to the city
// with the §1.3 player-HQ scroll (close_clipboard_home — the street camera
// is the shell's).
struct NewsHooks {
    std::function<void()> close_home;
    // The packed page count of section tab 1..6 (0 = no story:
    // the tab is disabled, 0x59DB60). Unset = every tab live.
    std::function<int(int)> section_pages;
};

// Retail section-tab ids 101-107 (strip position order); the auto paper's
// dismiss surface has no record (recode id).
inline constexpr int kNewsTabId0 = 101;
// The section pager (0x477910 L47-68 records +0x238 / +0x246).
inline constexpr int kNewsPrevId = 108;
inline constexpr int kNewsNextId = 109;
inline constexpr int kNewsFoldId = 0x2700;
inline constexpr int kNewsDismissId = 0x2701;

class NewsPage {
public:
    explicit NewsPage(const BookContext& bx) : bx_(bx) {}

    void set_hooks(NewsHooks h) { hooks_ = std::move(h); }

    // Click precedence: the section tabs, then (reader-opened paper) the
    // left tabs 700-703 and the right tabs 705-707, the fold, then (auto
    // paper) the whole-window dismiss. The book consumes every paper click.
    void layout(const PageSpace& ps, WidgetList& wl) const;

private:
    const BookContext& bx_;
    NewsHooks hooks_;
};

}  // namespace goc::game::ui::book
