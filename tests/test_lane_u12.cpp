// Retail's Business-strip cover rule. Set Up
// Business (item 1) is live iff the human holds a vacant cell (a Lot), the
// card's size cap / illegal list follow the held vacant cells, Export (item 5)
// is live iff a warehouse of the human's holds stock, and all of it is
// computed once per planning phase (0x5A9CE0 -> 0x5AB500 / 0x5AB220). The
// rig is R1's (tests/rev3_rig.h); the strip is driven through the page's own
// widgets.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/setup_cover.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/verb_picker.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::Cell;
using goc::core::CellClass;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkipU12 = "  (no install - skip)\n";
constexpr int kSlotSetUp = 1;    // kVerbsBusiness[1] = 0x09
constexpr int kSlotExport = 5;   // kVerbsBusiness[5] = 0x1F

bool stage_lieutenant(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.st.book_open = true;
    r.st.book_cat = 0;   // Business Orders
    return true;
}

// A press on Business slot `slot`; true when it armed that verb's card.
bool press_business(BookRig& r, int slot) {
    const PageSpace ps = ui::page_space(640, 480);
    r.st.book_open = true;
    r.st.book_cat = 0;
    press(r.screen->gang, ps, book::kVerbSlotId0 + slot);
    const bool armed =
        r.st.order_pending == static_cast<int>(ui::kVerbsBusiness[slot].kind);
    if (armed) press(r.screen->gang, ps, book::kTrayCancelId);
    return armed;
}

goc::core::CityGrid& grid_of(BookRig& r) {
    return const_cast<goc::core::CityGrid&>(*r.world.grid());
}

// The cell becomes a Lot the human holds (what 0x557AF0's shut-raze or a
// bought Lot leaves: type 1, the owner gang's command as its occupier).
void make_held_lot(Cell& c, int h) {
    c.type = 1;
    c.kind_code = 1;
    c.cls = CellClass::Lot;
    c.master_col = 0xFFFF;
    c.master_row = 0xFFFF;
    c.premises.reset();
    c.biz_kind = 0x80;
    c.racket_gang = -1;
    c.runner_entity = 0;
    c.occupied = 0;
    c.runner_gang = static_cast<std::int8_t>(h);
}

// A block whose inner 3x3 nobody holds (no gang binding, no premises).
bool free_block(BookRig& r, int* bx, int* by) {
    const goc::core::CityGrid& g = *r.world.grid();
    for (int y = 1; y + 1 < static_cast<int>(g.height()); ++y)
        for (int x = 1; x + 1 < static_cast<int>(g.width()); ++x) {
            bool ok = true;
            for (int dy = 1; dy <= 3 && ok; ++dy)
                for (int dx = 1; dx <= 3 && ok; ++dx) {
                    const Cell* c = g.at(static_cast<std::uint32_t>(5 * x + dx),
                                         static_cast<std::uint32_t>(5 * y + dy));
                    ok = c && c->runner_gang < 0 && c->runner_entity == 0 && !c->premises &&
                         c->type >= 1 && c->type <= 10;
                }
            if (ok) {
                *bx = x;
                *by = y;
                return true;
            }
        }
    return false;
}

void hold_inner_ring(BookRig& r, int bx, int by, int h) {
    for (int dy = 1; dy <= 3; ++dy)
        for (int dx = 1; dx <= 3; ++dx)
            make_held_lot(*grid_of(r).at_mutable(static_cast<std::uint32_t>(5 * bx + dx),
                                                 static_cast<std::uint32_t>(5 * by + dy)),
                          h);
}

// The next planning phase: the world's week moves on, so the next read takes
// a new HUD snapshot (the sim's own rollover is not needed for the rule).
void next_week(BookRig& r) { r.world.debug_set_week(r.world.week() + 1); }

}  // namespace

// C14.2 (natural run): Scene1's human holds nothing vacant and no warehouse,
// so 0x5AB220 writes 2 into items 1 and 5 from week 1: both faces covered, a
// press does nothing (0x62A6C0 answers 0 for a state-2 button).
GOC_TEST(u12_scene1_week1_setup_and_export_are_covered) {
    BookRig r("u12s1");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    EXPECT(!press_business(r, kSlotSetUp));
    EXPECT(!r.st.setup.open);
    EXPECT(!press_business(r, kSlotExport));
    // The rest of the strip is untouched by this rule: Buy still arms.
    EXPECT(press_business(r, 0));
}

// C14.3 (SYNTHETIC in retail, the same shape here): a held vacant 3x3 gives
// +0x10C = the centre, +0x11C / +0x12C / +0x13C = the ring, +0x14C = all nine:
// cap 9, illegal 1, and 0x541260(9, 1)'s lists 117 / 32 / 1 / 1 / 15.
GOC_TEST(u12_held_vacant_3x3_gives_cap_9_and_the_illegal_list) {
    BookRig r("u12b9");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const int h = r.human();
    int bx = -1, by = -1;
    EXPECT(free_block(r, &bx, &by));
    if (bx < 0) return;
    hold_inner_ring(r, bx, by, h);
    const PageSpace ps = ui::page_space(640, 480);
    press(r.screen->gang, ps, book::kVerbSlotId0 + kSlotSetUp);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::SetUpBusiness));
    EXPECT(r.st.setup.open);
    std::printf("  lists %zu / %zu / %zu / %zu / %zu\n", r.st.setup.lists[0].size(),
                r.st.setup.lists[1].size(), r.st.setup.lists[2].size(),
                r.st.setup.lists[3].size(), r.st.setup.lists[4].size());
    EXPECT_EQ(r.st.setup.lists[0].size(), std::size_t{117});
    EXPECT_EQ(r.st.setup.lists[1].size(), std::size_t{32});
    EXPECT_EQ(r.st.setup.lists[2].size(), std::size_t{1});
    EXPECT_EQ(r.st.setup.lists[3].size(), std::size_t{1});
    EXPECT_EQ(r.st.setup.lists[4].size(), std::size_t{15});
    press(r.screen->gang, ps, book::kTrayCancelId);
    // The masks behind it.
    const auto& s = r.st.strip_cover.sites;
    const int cx = 5 * bx + 2, cy = 5 * by + 2;
    EXPECT(s.ill.test(cx, cy));
    EXPECT(!s.s1.test(cx, cy));
    EXPECT(s.s1.test(cx - 1, cy - 1) && s.s1.test(cx + 1, cy + 1));
    EXPECT(s.s3.test(cx, cy - 1) && s.s3.test(cx - 1, cy));
    EXPECT(s.s8.test(cx + 1, cy + 1) && !s.s8.test(cx, cy));
    EXPECT(s.s9.test(cx, cy) && s.s9.test(cx - 1, cy + 1));
    EXPECT_EQ(r.st.strip_cover.cover.size_cap, 9);
    EXPECT(r.st.strip_cover.cover.illegal);
    // 0x69DAB0: the centre's front. All eight neighbours are held Lots (none a
    // type 3 / 9 master), so retail opens its chooser; the named reduction
    // takes the first in scan order, N.
    const goc::core::CityGrid& g = *r.world.grid();
    const auto& ents = r.world.entities().all();
    int fx = -1, fy = -1;
    EXPECT(goc::game::setup_front(g, ents, h, cx, cy, &fx, &fy));
    EXPECT_EQ(fx, cx);
    EXPECT_EQ(fy, cy - 1);
    // With exactly one type 3 master among them, the cascade keeps the
    // highest set bit of all the passing neighbours: NW (0x80).
    Cell& nw = *grid_of(r).at_mutable(static_cast<std::uint32_t>(cx - 1),
                                      static_cast<std::uint32_t>(cy - 1));
    nw.type = 3;
    nw.cls = CellClass::Business;
    EXPECT(goc::game::setup_front(g, ents, h, cx, cy, &fx, &fy));
    EXPECT_EQ(fx, cx - 1);
    EXPECT_EQ(fy, cy - 1);
    // A single passing neighbour is the front: only E held.
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (dx != 0 || dy != 0)
                grid_of(r)
                    .at_mutable(static_cast<std::uint32_t>(cx + dx),
                                static_cast<std::uint32_t>(cy + dy))
                    ->runner_gang = static_cast<std::int8_t>(dx == 1 && dy == 0 ? h : -1);
    EXPECT(goc::game::setup_front(g, ents, h, cx, cy, &fx, &fy));
    EXPECT_EQ(fx, cx + 1);
    EXPECT_EQ(fy, cy);
}

// A held vacant cell that is not a block centre: +0x11C only, cap 1, no
// illegal list (0x5AB46D-0x5AB4F4): the legal lists hold size-1 rows only.
GOC_TEST(u12_held_vacant_non_centre_cell_gives_cap_1_no_illegal) {
    BookRig r("u12b1");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const int h = r.human();
    int bx = -1, by = -1;
    EXPECT(free_block(r, &bx, &by));
    if (bx < 0) return;
    make_held_lot(*grid_of(r).at_mutable(static_cast<std::uint32_t>(5 * bx + 1),
                                         static_cast<std::uint32_t>(5 * by + 1)),
                  h);
    const PageSpace ps = ui::page_space(640, 480);
    press(r.screen->gang, ps, book::kVerbSlotId0 + kSlotSetUp);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::SetUpBusiness));
    EXPECT(r.st.setup.open);
    EXPECT(r.st.setup.lists[4].empty());
    std::size_t legal = 0;
    for (int c = 0; c < 4; ++c)
        for (const auto& row : r.st.setup.lists[static_cast<std::size_t>(c)]) {
            ++legal;
            EXPECT(row.size <= 1);
        }
    EXPECT(legal > 0);
    EXPECT_EQ(r.st.strip_cover.cover.size_cap, 1);
    EXPECT(!r.st.strip_cover.cover.illegal);
    // The one site is that cell, for a size-1 row only.
    press(r.screen->gang, ps, book::kTrayCancelId);
}

// 0x5AF5E0-0x5AF727: a warehouse the human owns that holds stock fills
// +0x35C, so Export is live; an owned warehouse without stock stays covered
// (C14.2 counter 1).
GOC_TEST(u12_owned_warehouse_with_stock_makes_export_live) {
    BookRig r("u12ex");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const int h = r.human();
    Cell* wh = nullptr;
    for (Cell& c : grid_of(r).cells_mutable())
        if (c.type == 6 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang < 0) {
            wh = &c;
            break;
        }
    EXPECT(wh != nullptr);
    if (!wh) return;
    wh->runner_gang = static_cast<std::int8_t>(h);   // bought: owned, no stock
    EXPECT(!press_business(r, kSlotExport));
    wh->biz_stock_liquor = 300;
    EXPECT(!press_business(r, kSlotExport));   // not until the next HUD build
    r.st.strip_cover.invalidate();             // the next HUD build
    EXPECT(press_business(r, kSlotExport));
    // Stock of any of the three goods counts (0x52CB30 / 0x52CCC0 / 0x52CE40).
    wh->biz_stock_liquor = 0;
    wh->biz_stock_cfeit = 1;
    r.st.strip_cover.invalidate();
    EXPECT(press_business(r, kSlotExport));
    // A warehouse another gang owns does not.
    wh->runner_gang = static_cast<std::int8_t>((h + 1) % 4);
    r.st.strip_cover.invalidate();
    EXPECT(!press_business(r, kSlotExport));
}

// 0x5AB220 runs once per HUD build: a vacant cell gained inside the planning
// phase does not un-cover Set Up, and a booked Set Up does not re-run it (it
// only drops a booked centre's +0x10C bit, 0x5B9C00 @0x5BA250); the next
// week's build does.
GOC_TEST(u12_cover_is_computed_once_per_planning_phase) {
    BookRig r("u12ph");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const int h = r.human();
    EXPECT(!press_business(r, kSlotSetUp));   // the week's snapshot: covered
    int bx = -1, by = -1;
    EXPECT(free_block(r, &bx, &by));
    if (bx < 0) return;
    hold_inner_ring(r, bx, by, h);
    EXPECT(!press_business(r, kSlotSetUp));   // same phase: still covered
    next_week(r);
    EXPECT(press_business(r, kSlotSetUp));
    const int cx = 5 * bx + 2, cy = 5 * by + 2;
    EXPECT(r.st.strip_cover.sites.ill.test(cx, cy));
    // Book an illegal Set Up at the centre through the card: the booking drops
    // the centre's illegal-site bit (0x5BA250) and re-runs nothing else.
    const goc::core::Cell* centre =
        r.world.grid()->at(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy));
    const auto& irec = r.world.econ_state()->illegal_records;
    int itype = -1;
    for (std::size_t t = 0; t < irec.size() && t < 15 && itype < 0; ++t)
        if (centre->land_value >= irec[t].lv_min && centre->land_value <= irec[t].lv_max)
            itype = static_cast<int>(t);
    EXPECT(itype >= 0);
    if (itype < 0) return;
    r.world.debug_set_gang_cash(static_cast<std::size_t>(h), 500000);
    const PageSpace ps = ui::page_space(640, 480);
    press(r.screen->gang, ps, book::kVerbSlotId0 + kSlotSetUp);
    EXPECT(r.st.setup.open);
    EXPECT(press(r.screen->gang, ps, book::kSetupCatId0 + 4));
    while (itype >= r.st.setup.scroll + book::kSetupRows)
        if (!press(r.screen->gang, ps, book::kSetupDownId)) break;
    EXPECT(press(r.screen->gang, ps, book::kSetupRowId0 + (itype - r.st.setup.scroll)));
    EXPECT_EQ(r.st.setup.mode, 2);
    EXPECT(book::setup_site_ok(r.world, r.st.setup, cx, cy, h));
    r.st.target_fc = cx;
    r.st.target_fr = cy;
    r.st.target_staged = true;
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    std::printf("  booked: '%s'\n", r.st.order_status.c_str());
    EXPECT(!r.st.strip_cover.sites.ill.test(cx, cy));
    EXPECT(r.st.strip_cover.cover.illegal);        // 0x5AB220 not re-run
    EXPECT(!r.st.strip_cover.cover.setup_covered);
    // The next card this phase still lists the illegal types, but the booked
    // centre is no longer a site.
    press(r.screen->gang, ps, book::kVerbSlotId0 + kSlotSetUp);
    EXPECT_EQ(r.st.setup.lists[4].size(), std::size_t{15});
    EXPECT(press(r.screen->gang, ps, book::kSetupCatId0 + 4));
    while (itype >= r.st.setup.scroll + book::kSetupRows)
        if (!press(r.screen->gang, ps, book::kSetupDownId)) break;
    press(r.screen->gang, ps, book::kSetupRowId0 + (itype - r.st.setup.scroll));
    EXPECT(!book::setup_site_ok(r.world, r.st.setup, cx, cy, h));
    press(r.screen->gang, ps, book::kTrayCancelId);
}

// Main's item 4 (.1; 0x5AB500 @0x5AC3ED-0x5AC52E, 0x5B05E0): the
// Buy pick is the phase's +0xFC mask, which holds Lots within reach of the
// human's blocks. Every Scene1 Lot is a block centre, so a Lot is a Buy site
// only once the human knows it (0x61F870 case 1: an unknown centre is 8). A
// bought Lot is a held vacant centre; it stays out of +0x10C until one of its
// eight neighbours is the human's (0x5AF9B0's centre drop), and then the next
// phase's Set Up is live with the illegal list: the natural route to the card.
GOC_TEST(u12_buy_mask_reaches_a_lot_and_the_bought_lot_opens_set_up) {
    BookRig r("u12buy");
    if (!r.load()) {
        std::printf(kSkipU12);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const int h = r.human();
    goc::core::CityGrid& g = grid_of(r);
    // An unheld Lot nobody knows.
    Cell* lot = nullptr;
    for (Cell& c : g.cells_mutable())
        if (c.type == 1 && c.runner_gang < 0 && !c.premises && !c.known_to(h)) {
            lot = &c;
            break;
        }
    EXPECT(lot != nullptr);
    if (!lot) return;
    const int lc = lot->fine_col, lr = lot->fine_row;
    EXPECT(lc % 5 == 2 && lr % 5 == 2);
    if (auto* cl = g.block_claims_mutable(static_cast<std::uint32_t>(lc / 5),
                                          static_cast<std::uint32_t>(lr / 5)))
        (*cl)[static_cast<std::size_t>(h)] = 1;   // the gang's turf holds the block
    EXPECT(goc::game::buy_block_reach(g, h, lc, lr));
    r.st.strip_cover.invalidate();
    r.st.strip_cover.refresh(r.world);
    EXPECT(!r.st.strip_cover.sites.buy.test(lc, lr));   // an unknown centre: 8
    lot->known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(h));
    r.st.strip_cover.invalidate();
    r.st.strip_cover.refresh(r.world);
    EXPECT(r.st.strip_cover.sites.buy.test(lc, lr));
    EXPECT(r.st.strip_cover.cover.setup_covered);
    const std::int32_t q = r.wq->buy_quote_at(lc, lr);
    EXPECT(q > 0);
    // A held cell is never a Buy site (0x5AC428-0x5AC44C).
    for (const Cell& c : g.cells())
        if (c.runner_gang == h && c.master_col == 0xFFFF && c.master_row == 0xFFFF)
            EXPECT(!r.st.strip_cover.sites.buy.test(c.fine_col, c.fine_row));
    // The settle (0x4CC8F0's vacant-cell branch; OrderSystem::settle_buy's Lot
    // arm) makes the Lot the gang's.
    // VACANT-B (2): the Buy exec's phase-1 test 0x609F40 (0x4CC470 @0x4CC587)
    // takes this doorless centre Lot (0x60DB50 fails) only through an inner-ring cell with
    // a door that h runs (vt+0x58) or protects (vt+0x60); with none it returns 0 and the
    // order ends. h protects the ring building (the racket word +0x30 sits on its master; a
    // part forwards vt+0x58 / vt+0x60 to +0x6C: 0x6B7AB0 / 0x6B7AD0). A protected cell is
    // not held (+0x1DC), so the HUD reads below are unchanged.
    Cell* held = nullptr;
    for (int v = 1; v < 4 && !held; ++v)
        for (int i = 1; i < 4 && !held; ++i) {
            if (v == 2 && i == 2) continue;
            Cell* rc = g.at_mutable(
                static_cast<std::uint32_t>(lc / 5 * 5 + i),
                static_cast<std::uint32_t>(lr / 5 * 5 + v));
            if (rc && rc->master_col == 0xFFFF && rc->master_row == 0xFFFF &&
                (rc->type == 3 || rc->type == 9) && rc->runner_gang < 0 &&
                rc->racket_gang < 0 &&
                r.world.civilians().own_door(rc->fine_col, rc->fine_row, r.world.movement()))
                held = rc;
        }
    EXPECT(held != nullptr);
    if (!held) return;
    held->racket_gang = static_cast<std::int8_t>(h);
    r.world.debug_set_gang_cash(static_cast<std::size_t>(h), 500000);
    const std::size_t lead = r.st.roster[static_cast<std::size_t>(r.st.roster_sel)];
    goc::core::Order o;
    o.kind = OrderKind::BuyPremises;
    o.dest_col = static_cast<std::uint16_t>(lc);
    o.dest_row = static_cast<std::uint16_t>(lr);
    o.money = q;
    auto& mv = r.world.movement();
    bool parked = false;
    for (int d = 1; d <= 5 && !parked; ++d)
        for (int dy = -d; dy <= d && !parked; ++dy)
            for (int dx = -d; dx <= d && !parked; ++dx)
                if (mv.walkable(lc + dx, lr + dy)) {
                    r.ent(lead).fine_col = static_cast<std::uint16_t>(lc + dx);
                    r.ent(lead).fine_row = static_cast<std::uint16_t>(lr + dy);
                    parked = true;
                }
    r.world.orders().clear(lead);
    r.world.orders().assign(lead, o);
    for (int t = 0; t < 3000 && r.world.orders().queue(lead)->has_current(); ++t)
        r.world.debug_run_ticks(1);
    // HUMAN-BUY-SETTLE: the Lot stand's record waits on the +0x258 book until the
    // rollover's 0x49B700 case 6 (@0x49B8B5) settles it.
    r.world.debug_settle_week_buys();
    std::printf("  lot (%d,%d) runner %d quote %d\n", lc, lr, lot->runner_gang, q);
    EXPECT_EQ(static_cast<int>(lot->runner_gang), h);
    // The next HUD build: the held vacant centre has no neighbour of the
    // human's, so 0x5AF9B0 drops it and Set Up stays covered.
    r.st.strip_cover.invalidate();
    r.st.strip_cover.refresh(r.world);
    EXPECT(!r.st.strip_cover.sites.ill.test(lc, lr));
    EXPECT(r.st.strip_cover.cover.setup_covered);
    // With a neighbour of the human's (+0x1DC), the centre stays: Set Up is
    // live with cap 0 and the illegal list only.
    Cell* nb = g.at_mutable(static_cast<std::uint32_t>(lc), static_cast<std::uint32_t>(lr - 1));
    EXPECT(nb != nullptr);
    if (!nb) return;
    if (nb->master_col != 0xFFFF || nb->master_row != 0xFFFF)
        nb = g.at_mutable(nb->master_col, nb->master_row);
    EXPECT(nb != nullptr && nb->type >= 1 && nb->type <= 10);
    if (!nb) return;
    nb->runner_gang = static_cast<std::int8_t>(h);
    r.st.strip_cover.invalidate();
    r.st.strip_cover.refresh(r.world);
    EXPECT(r.st.strip_cover.sites.ill.test(lc, lr));
    EXPECT(!r.st.strip_cover.cover.setup_covered);
    EXPECT_EQ(r.st.strip_cover.cover.size_cap, 0);
    EXPECT(r.st.strip_cover.cover.illegal);
    const PageSpace ps = ui::page_space(640, 480);
    press(r.screen->gang, ps, book::kVerbSlotId0 + kSlotSetUp);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::SetUpBusiness));
    EXPECT(r.st.setup.lists[0].empty() && r.st.setup.lists[1].empty());
    EXPECT_EQ(r.st.setup.lists[4].size(), std::size_t{15});
}
