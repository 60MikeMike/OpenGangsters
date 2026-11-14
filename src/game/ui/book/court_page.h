// Right page 8, the lawyer's Most Wanted report
// (0x475DA0; Reports strip id 719 -> setMode(0,8)). Read-only: the cards
// take no clicks. The crime-type strip 743-753 is the lawyer page's (it
// rides the right pass over whatever right page is up).
#pragma once

#include <cstddef>
#include <vector>

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

class CourtPage {
public:
    explicit CourtPage(const BookContext& bx) : bx_(bx) {}

    // The card persons (entity indices, at most six).
    std::vector<std::size_t> most_wanted() const;

    // No live widgets (the cards are a read-only report).
    void layout(const PageSpace& ps, WidgetList& wl) const {
        (void)ps;
        (void)wl;
    }
    void draw(const BookPaint& p) const;

private:
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
