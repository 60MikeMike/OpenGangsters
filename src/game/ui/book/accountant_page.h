// The LEFT accountant book page (left mode 7) — the
// retail draw 0x4747C0, the view-model refresh 0x6004C0, the click handler
// 0x5E84B0 and the hit-test 0x591250. Tab 701 opens it beside the city map
// ((7,2), 0x5E5E70 psL67-71). The page holds the accountant's card header
// (portrait states, names, the wage / demand plate, the Intelligence pips
// and the four card buttons — Sack / Kill / Pay / Evade Tax), the Reports /
// Orders column toggles (118 / 119) with their AcctLeft strips (Reports
// 719-723, Orders 729 Audit) and the Tax Evasion / Audit report panels.
// The Finances report (719) is the only route to the right-page ledger.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <utility>

#include "game/ui/book/book_page.h"

namespace goc::assets {
struct Sprite;
}

namespace goc::game::ui::book {

// The record ids (0x5E84B0 switch cases; the 0x591250 hit records).
inline constexpr int kAcctSackId = 'e', kAcctKillId = 'f',
                     kAcctEvadeId = 'g', kAcctPayId = 'j',
                     kAcctTaxCloseId = 'n';
inline constexpr int kAcctReportsTogId = 'v', kAcctOrdersTogId = 'w';
inline constexpr int kAcctReportId0 = 719;   // + 0..4
inline constexpr int kAcctAuditOrderId = 729;
inline constexpr int kAcctReports = 5;

// Help.dat / Tooltips.dat caption rows (record help/tip u16 - 1
// header caption rule): the four card buttons (records +204/+218/+232/+246
// help 356..359), the Reports strip (help 360+i), the Orders strip (365).
inline constexpr int kAcctBtnCap[4] = {355, 356, 357, 358};
inline constexpr int kAcctReportCap0 = 359;
inline constexpr int kAcctAuditOrderCap = 364;

// The 0x6004C0 Intelligence pip table: count = T[intelligence >> 4].
inline constexpr std::array<int, 16> kAcctIntPips = {
    1, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8, 8, 8, 9, 10, 10};

// The 0x51F450 ring read: WEEK 1 = ring[slot], then slot-1, ... wrapping
// 0 -> 15. Returns the ring index of week row w (0..7).
inline constexpr int acct_ring_index(int slot, int w) {
    return ((slot - w) % 16 + 16) % 16;
}

struct AccountantHooks {
    // The composed portrait for an entity (the book's face cache).
    std::function<const assets::Sprite*(std::size_t)> portrait;
};

class AccountantPage {
public:
    explicit AccountantPage(const BookContext& bx) : bx_(bx) {}

    void set_hooks(AccountantHooks h) { hooks_ = std::move(h); }

    // The widget list in the 0x591250 hit order.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    void draw(const BookPaint& p, float mx, float my) const;

    // The page's view-model questions (0x6004C0).
    // The human gang's living accountant (entity index), or SIZE_MAX.
    std::size_t accountant() const;
    // The Reports item states 0 (enabled) / 2 (disabled) (VM +472..476)
    // and the Orders item state (VM +477).
    std::array<int, kAcctReports> report_states() const;
    int audit_order_state() const;

    // 0x5207F0: close the open report (switch on +5324).
    void close_report() const;

private:
    const BookContext& bx_;
    AccountantHooks hooks_;
};

}  // namespace goc::game::ui::book
