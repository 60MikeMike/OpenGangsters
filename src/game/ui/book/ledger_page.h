// The accountant ledger (right page mode 7 — opened by the left
// accountant page's Finances report 719):
// the human gang's weekly ledger snapshot in the ctor's named label rows
// (colour 146) — 3 income lanes, 4 expense lanes, the 20% boss levy and the
// accountant's launder pool — the W19-5 six-week page markers, the
// MoneyClip block (§6) and the retail close control 146.
#pragma once

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

// The retail close control (record id 146) + the recode's page markers.
inline constexpr int kLedgerCloseId = 146;

class LedgerPage {
public:
    explicit LedgerPage(const BookContext& bx) : bx_(bx) {}

    // Click precedence: the 146 close control, then the page markers (one
    // per banked week, 17-px pitch from (302,288)).
    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p) const;

private:
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
