// The gang page (left mode 3): the person
// card (Team Details Panel, W-B), the squad / skills plate, the
// REPORTS column pages (the 0x4ADxxx family), the orders book (the
// category column 729-732, the job card + its option chips, the
// 736/737 issue / cancel tray) and the right-page order-VERB strip
// (743+i, ui/verb_picker.h) the map page hosts; the PRE-WEEK PLANNING rows
// (booked orders + their [X] chips + the D8 edit-on-click text) and the
// ONE widget list per pass in the click
// chain's order; the cursor pick reads the same list (the
// disagreements stay as `live = false` data, named at their sites).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "game/ui/book/book_page.h"

namespace goc::assets {
struct Sprite;
}
namespace goc::core {
class World;
}

namespace goc::game::ui {
struct DragPayload;
struct Inbox;
}  // namespace goc::game::ui

namespace goc::game::ui::book {

// Which verbs carry which "Special" job-card tri-state —
// the retail panel shows Public/Private on the violent-sabotage cards
// (smash/torch/bomb) and Repeat on the standing-duty cards
// (patrol/collect; guard rides the same weekly-repeat family).
bool kind_has_public_private(int k);
bool kind_has_repeat(int k);

// Widget ids: the retail ids where a record exists (the toggles 118/119,
// the category tabs 729-732, the reports tabs 719-724, the verb slots
// 743+i, the job card's Confirm / Cancel 736/737); recode ids otherwise.
inline constexpr int kTogReportsId = 118, kTogOrdersId = 119;
inline constexpr int kTeamRowId0 = 121;         // + row (121-129)
inline constexpr int kHoodBtnId0 = 108;         // + 0..4 (108-112)
inline constexpr int kSheetBackId = 107;        // 'k': the hood sheet back to the list
inline constexpr int kRepTabId0 = 719;
inline constexpr int kCatTabId0 = 729;
inline constexpr int kTrayIssueId = 736, kTrayCancelId = 737;
inline constexpr int kVerbSlotId0 = 743;
inline constexpr int kCardBtnId0 = 0x2400;      // + 0..4
inline constexpr int kJcEditId = 0x2410, kJcPrevId = 0x2411, kJcNextId = 0x2412;
inline constexpr int kJcPrioId = 0x2430, kJcSpecId = 0x2431,
                     kJcWaitId = 0x2432, kJcMenId = 0x2433;
inline constexpr int kRepPrevId = 223, kRepNextId = 224, kRepEditId = 225, kRepCloseId = 229;
inline constexpr int kRepToldPrevId = 226, kRepToldNextId = 227, kRepRetryId = 228;
inline constexpr int kRepStripId0 = 0x2440;     // retail 743-746, right-page strip

// The shell-owned state the page reads (held by reference).
struct GangShell {
    const DragPayload& drag;   // the drag machine (lifted rows)
};
// The shell's services the page calls back into.
struct GangHooks {
    // The card's demote button rides the drag verbs.
    std::function<void(std::size_t)> demote_lieutenant;
    std::function<void(std::size_t)> demote_member;
    // The composed portrait for an entity (the book's face cache).
    std::function<const assets::Sprite*(std::size_t)> portrait;
    // The retained message log the REPORTS pages read.
    const Inbox* inbox = nullptr;
    // The hood sheet's Promote button rides the drag verb (0x5EDB40).
    std::function<void(std::size_t)> promote_member;
};

// Re-derive the job card's crew cap (+11824) as 0x5B6900 does:
// the selected lieutenant's team count + 1, held to the pending kind's max
// manpower (0x5B6AE0). Run where retail runs 0x5B6900: a card open, a team
// row or a roster tab pressed with a card up, the Edit Order re-open.
void card_crew_cap(BookState& st, const core::World& w);

// 0x5FF5E0 L656: does report tab t (0..5) have anything to show?
bool gang_report_enabled(const BookContext& bx, const Inbox* inbox, int tab);

class GangPage {
public:
    const Inbox* inbox() const { return hooks_.inbox; }

public:
    GangPage(const BookContext& bx, const GangShell& sh) : bx_(bx), sh_(sh) {}

    void set_hooks(GangHooks h) { hooks_ = std::move(h); }

    void layout(const PageSpace& ps, WidgetList& wl) const;
    // The right-click verbs (PAY -$5, the MEN spinner's decrement); true =
    // consumed.
    bool right_click(const PageSpace& ps, float x, float y) const;

    // The left page; the right-page verb strip (the map page hosts it).
    void draw(const BookPaint& p, float mx, float my) const;
    void draw_verbs(const BookPaint& p, float mx, float my) const;

private:
    // The sack / kill confirm for a team member (ids 109 / 110; 0x67CAA0 /
    // 0x67CED0 dialog flow).
    void confirm_fire(std::size_t ent, bool kill) const;
    // The hood whose sheet is up (SIZE_MAX none).
    std::size_t hood_sheet() const;

    const BookContext& bx_;
    GangShell sh_;
    GangHooks hooks_;
};

}  // namespace goc::game::ui::book
