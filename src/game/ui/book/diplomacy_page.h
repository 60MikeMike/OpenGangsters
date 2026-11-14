// The diplomacy page (left page mode 14, the Diplomacy tab 703).
// Rebuilt from 0x4785D0 / 0x5ECBA0 (table +5140): the gang tabs 709-713
// over the boss's card, the five settings 100-104 (cmd 45), the three
// Snitch tabs 714-716 with their offer on the money clip (116 Accept;
// 117 Reject is drawn but has no handler in retail, so no widget), and Map / Gangsters 708 with the known names. The
// prisoner actions live on the gang page's Prisoners report.
#pragma once

#include <cstddef>
#include <functional>
#include <vector>

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

inline constexpr int kDiploStanceId0 = 100;     // + 0..4
inline constexpr int kDiploTabId0 = 709;        // + gang row
inline constexpr int kDiploSnitchTabId0 = 714;  // + 0..2
inline constexpr int kDiploListId = 708;
inline constexpr int kDiploAcceptId = 116;
inline constexpr int kDiploOfferId0 = 0x2420;   // + gang row
inline constexpr int kDiploRowId0 = 0x2430;     // + name row

class DiplomacyPage {
public:
    explicit DiplomacyPage(const BookContext& bx) : bx_(bx) {}

    // The rival blocks: active gangs other than the human one in slot
    // order, at most kDiploRivalRows (one 82-px block each from y 78).
    // The authored berths (3: the retail four-gang session's
    // rivals) — the capacity, no longer a fixed four-slot walk.
    static constexpr std::size_t kDiploRivalRows = 3;
    std::vector<std::size_t> rival_rows() const;
    // The prisoner rows: indices into the abductions table whose captor is
    // a human-gang member and whose captive lives, at most 4.
    std::vector<std::size_t> prisoner_rows() const;

    // The named people of a gang (Map / Gangsters rows).
    std::vector<std::size_t> known_people(std::size_t g) const;

    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p, float mx = -1.0f, float my = -1.0f) const;
    void draw_cards(const BookPaint& p, float mx, float my) const;
    std::vector<std::size_t> card_rows() const;
    // The snitch's money clip, over the right page.
    void draw_right(const BookPaint& p) const;
    void set_portrait(std::function<const assets::Sprite*(std::size_t)> f) {
        portrait_ = std::move(f);
    }

private:
    void layout_cards(const PageSpace& ps, WidgetList& wl) const;
    std::function<const assets::Sprite*(std::size_t)> portrait_;
    const BookContext& bx_;
};

}  // namespace goc::game::ui::book
