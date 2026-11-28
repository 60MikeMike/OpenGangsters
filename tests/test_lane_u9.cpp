// (rows M1 / M3 / M5 and the Donate
// note): the book's job cards that booked nothing of what the player chose.
// Retail reads are The rig is R1's
// (tests/rev3_rig.h); the card is driven through the page's own widgets.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "core/sim/business_rows.h"
#include "game/target_gate.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/verb_picker.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkipU9 = "  (no install - skip)\n";

// A lieutenant row on the gang / map spread (U8's stage_crew without the hood).
bool stage_lieutenant(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    return true;
}

bool arm_verb(BookRig& r, const PageSpace& ps, OrderKind kind) {
    for (int cat = 0; cat < 4; ++cat)
        for (int i = 0; i < ui::kVerbCats[cat].count; ++i)
            if (ui::kVerbCats[cat].verbs[i].kind == static_cast<std::uint8_t>(kind)) {
                r.st.book_open = true;
                r.st.book_cat = cat;
                press(r.screen->gang, ps, book::kVerbSlotId0 + i);
                return r.st.order_pending == static_cast<int>(kind);
            }
    return false;
}

// The human gang's booked week-plan entries of `kind`.
std::vector<goc::core::Order> booked(const BookRig& r, OrderKind kind) {
    std::vector<goc::core::Order> out;
    const int h = r.human();
    if (h < 0) return out;
    for (const auto& e : r.world.week_plan(static_cast<std::size_t>(h)).entries)
        if (e.order.kind == kind) out.push_back(e.order);
    // Out of planning the tray issues live (SimCommands' routing): the units'
    // queues.
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang != h) continue;
        const goc::core::OrderQueue* q = r.world.orders().queue(i);
        if (!q) continue;
        if (q->current() && q->current()->kind == kind) out.push_back(*q->current());
        for (const goc::core::Order& o : q->pending())
            if (o.kind == kind) out.push_back(o);
    }
    if (out.empty()) std::printf("  booked none; status '%s'\n", r.st.order_status.c_str());
    return out;
}

}  // namespace

// U9.2 (M3): Adjust Protection's card opens at level 2 (0x5B1D70 L258), 197 /
// 198 step it within 0..4 (0x5B1600 L156-L230; a button at its end takes no
// press), and the confirm packs the level into the order's +28 (0x5B8DC0 case
// 5 L227). The book always booked 0.
GOC_TEST(u9_adjust_protection_card_books_the_picked_level) {
    BookRig r("u9lvl");
    if (!r.load()) {
        std::printf(kSkipU9);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(arm_verb(r, ps, OrderKind::AdjustProtection));
    EXPECT_EQ(r.st.prot_level, 2);
    EXPECT(std::string(book::prot_level_caption(r.st.prot_level)) == "Level: Normal");
    EXPECT(press(r.screen->gang, ps, book::kJcLevelUpId));
    EXPECT(press(r.screen->gang, ps, book::kJcLevelUpId));
    EXPECT_EQ(r.st.prot_level, 4);
    EXPECT(!press(r.screen->gang, ps, book::kJcLevelUpId));   // state 2 at the top
    EXPECT_EQ(r.st.prot_level, 4);
    for (int i = 0; i < 4; ++i) EXPECT(press(r.screen->gang, ps, book::kJcLevelDownId));
    EXPECT_EQ(r.st.prot_level, 0);
    EXPECT(!press(r.screen->gang, ps, book::kJcLevelDownId));   // and at the bottom
    EXPECT(press(r.screen->gang, ps, book::kJcLevelUpId));
    EXPECT(press(r.screen->gang, ps, book::kJcLevelUpId));
    EXPECT(press(r.screen->gang, ps, book::kJcLevelUpId));
    EXPECT_EQ(r.st.prot_level, 3);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    const std::vector<goc::core::Order> b = booked(r, OrderKind::AdjustProtection);
    EXPECT_EQ(b.size(), std::size_t{1});
    if (b.empty()) return;
    EXPECT_EQ(b[0].money, 3);
    // A fresh card opens at Normal again (0x5B1D70 L258 runs at every open).
    EXPECT(arm_verb(r, ps, OrderKind::AdjustProtection));
    EXPECT_EQ(r.st.prot_level, 2);
    press(r.screen->gang, ps, book::kTrayCancelId);

    // The executor's effect (0x4C9820): the booked level lands on the order's
    // blocks. The card's block pick is the map's; here the order carries
    // the lieutenant's own block as that pick would.
    const std::size_t lead = r.st.roster[static_cast<std::size_t>(r.st.roster_sel)];
    const goc::core::Entity& le = r.world.entities().all()[lead];
    const goc::core::CityGrid& g = *r.world.grid();
    goc::core::Order o = b[0];
    o.area.resize(static_cast<std::uint16_t>(g.width()), static_cast<std::uint16_t>(g.height()));
    o.area.set(le.fine_col / 5, le.fine_row / 5);
    r.world.orders().clear(lead);
    r.world.orders().assign(lead, o);
    for (int t = 0; t < 50 && r.world.orders().queue(lead)->has_current(); ++t)
        r.world.debug_run_ticks(1);
    const auto* tiers = g.block_prot_levels(le.fine_col / 5u, le.fine_row / 5u);
    EXPECT(tiers != nullptr);
    if (tiers) EXPECT_EQ(static_cast<int>((*tiers)[static_cast<std::size_t>(le.gang)]), 3);
}

// U9.4 (the audit's unverified Donate amount): retail has no picker and no
// constant. 0x5B8920 L83-L100 quotes +12612 = 0x55EC80 on the target's cell =
// 1250 * (block LV >> 4) + 2500 and 0x5B8DC0 case 7 packs it into +28. The
// book booked nothing, so the settle took its $500 fallback.
GOC_TEST(u9_donate_card_books_the_retail_amount) {
    BookRig r("u9don");
    if (!r.load()) {
        std::printf(kSkipU9);
        return;
    }
    EXPECT(stage_lieutenant(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    const PageSpace ps = ui::page_space(640, 480);
    // A cell the card stages (the map's own gate) whose land value gives an
    // amount other than the $500 fallback.
    int fc = -1, fr = -1;
    for (int y = 0; y < static_cast<int>(g.fine_height()) && fc < 0; ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()) && fc < 0; ++x)
            if (goc::game::pick_cell_ok(g, x, y, r.human(), OrderKind::DeliverMoney)) {
                fc = x;
                fr = y;
            }
    EXPECT(fc >= 0);
    if (fc < 0) return;
    const int lv = g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr))->land_value;
    const int want = 1250 * (lv >> 4) + 2500;
    std::printf("  target (%d,%d) LV %d -> $%d\n", fc, fr, lv, want);
    EXPECT(arm_verb(r, ps, OrderKind::DeliverMoney));
    // The map's stage (map_page.cpp's KnownBuilding arm) as a click there
    // would leave it.
    r.st.target_fc = fc;
    r.st.target_fr = fr;
    r.st.target_victim = SIZE_MAX;
    r.st.target_staged = true;
    EXPECT_EQ(r.wq->donate_quote_at(fc, fr), want);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    const std::vector<goc::core::Order> b = booked(r, OrderKind::DeliverMoney);
    EXPECT_EQ(b.size(), std::size_t{1});
    if (!b.empty()) EXPECT_EQ(b[0].money, want);
}

namespace {

// Walk the open Clipboard's people columns for a row naming `ent` and press it
// (the page's own widgets). False when no column lists him.
bool clip_press_person(BookRig& r, const PageSpace& ps, std::size_t ent) {
    for (int c = 0; c < 8; ++c) {
        if (r.st.cb.cat_state[static_cast<std::size_t>(c)] == 2) continue;
        press(r.screen->gang, ps, book::kClipCatId0 + c);
        for (int s = 0; s < 9; ++s) {
            if (r.st.cb.sub_state[static_cast<std::size_t>(s)] == 2) continue;
            press(r.screen->gang, ps, book::kClipSubId0 + s);
            const auto& rows = r.st.cb.rows;
            for (std::size_t i = 0; i < rows.size(); ++i)
                if (rows[i].ent == ent) {
                    r.st.cb.scroll = static_cast<int>(i);
                    return press(r.screen->gang, ps, book::kClipRowId0);
                }
        }
    }
    return false;
}

}  // namespace

// U9.3 (M5): the Recruit card's type strip 754-756 (0x5B10E0 L104-L170) sets
// the class (29 at every open, 0x5B1D70 L371), names it on line 2 (0x5BB570)
// and swaps the Clipboard's mask (0x5BB160 / 0x5BC170: people for hoods only).
// 0x4CF0A0 never reads the record's class; the class reaches the order as the
// person the hood card stages (0x5B85F0), and the offer recruits him.
GOC_TEST(u9_recruit_type_strip_picks_the_class_and_the_hood_card_recruits_one) {
    BookRig r("u9rec");
    if (!r.load()) {
        std::printf(kSkipU9);
        return;
    }
    EXPECT(stage_lieutenant(r));
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(arm_verb(r, ps, OrderKind::Recruit));
    EXPECT_EQ(r.st.recruit_class, 29);
    EXPECT(std::string(book::recruit_class_caption(r.st.recruit_class)) == "Recruit a hood");
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 0));
    EXPECT_EQ(r.st.recruit_class, 26);
    EXPECT(std::string(book::recruit_class_caption(26)) == "Recruit an accountant");
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 1));
    EXPECT_EQ(r.st.recruit_class, 27);
    EXPECT(std::string(book::recruit_class_caption(27)) == "Recruit a lawyer");
    // The accountant / lawyer masks offer buildings 9 and 12 and no people;
    // the hood mask is UI id 11's.
    for (const int cls : {26, 27}) {
        const book::ClipMask m = book::clipboard_recruit_mask(cls, 0);
        for (int i = 1; i <= 8; ++i) EXPECT_EQ(static_cast<int>(m[static_cast<std::size_t>(i)]), 0);
        EXPECT_EQ(static_cast<int>(m[9]), 0xFF);
        EXPECT_EQ(static_cast<int>(m[12]), 0xFF);
    }
    EXPECT(book::clipboard_recruit_mask(29, 1) == book::clipboard_verb_mask(11, 1));
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 2));
    EXPECT_EQ(r.st.recruit_class, 29);
    // A new card opens on hoods again.
    press(r.screen->gang, ps, book::kRecruitTypeId0 + 0);
    press(r.screen->gang, ps, book::kTrayCancelId);
    EXPECT(arm_verb(r, ps, OrderKind::Recruit));
    EXPECT_EQ(r.st.recruit_class, 29);

    // The hood card: a free hood's Clipboard row (the free-hoods list 17, the
    // hood mask's people category 4 bit 0x40; it lists the hoods whose
    // identity the gang knows) stages him and the confirm books the targeted
    // offer.
    const auto& all = r.world.entities().all();
    const int h = r.human();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang < 0 && all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    r.ent(hood).identity_known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(h));
    book::clipboard_open(r.bx());
    book::clipboard_track(r.bx());
    const bool listed = clip_press_person(r, ps, hood);
    std::printf("  hood %zu listed on the Clipboard: %d\n", hood, listed ? 1 : 0);
    EXPECT(listed);
    if (!listed) return;
    EXPECT(r.st.target_staged);
    EXPECT_EQ(r.st.target_victim, hood);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    const std::vector<goc::core::Order> b = booked(r, OrderKind::Recruit);
    EXPECT_EQ(b.size(), std::size_t{1});
    if (b.empty()) return;
    EXPECT_EQ(b[0].target_index1, static_cast<std::uint32_t>(hood) + 1);
    EXPECT_EQ(static_cast<int>(all[b[0].target_index1 - 1].raw_tag), 29);
}

namespace {

// Park `ent` on a walkable cell next to (tc, tr) (test_bizops.cpp park_near).
bool park_by(BookRig& r, std::size_t ent, int tc, int tr) {
    auto& mv = r.world.movement();
    for (int d = 1; d <= 5; ++d)
        for (int dy = -d; dy <= d; ++dy)
            for (int dx = -d; dx <= d; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != d) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    r.ent(ent).fine_col = static_cast<std::uint16_t>(tc + dx);
                    r.ent(ent).fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

// Select list `cat`'s row `idx` through the picker's widgets (tab, pages, row).
bool pick_type(BookRig& r, const PageSpace& ps, int cat, int idx) {
    if (r.st.setup.cat != cat && !press(r.screen->gang, ps, book::kSetupCatId0 + cat))
        return false;
    while (idx >= r.st.setup.scroll + book::kSetupRows)
        if (!press(r.screen->gang, ps, book::kSetupDownId)) return false;
    return press(r.screen->gang, ps, book::kSetupRowId0 + (idx - r.st.setup.scroll));
}

// U12: the cell becomes a Lot the human holds (a shut-razed or
// bought Lot: type 1, the gang command its occupier), so it is a held vacant
// cell of 0x5AB500's site masks.
void make_held_lot(goc::core::Cell& c, int h) {
    c.type = 1;
    c.kind_code = 1;
    c.cls = goc::core::CellClass::Lot;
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
bool free_block(const goc::core::CityGrid& g, int* bx, int* by) {
    for (int y = 1; y + 1 < static_cast<int>(g.height()); ++y)
        for (int x = 1; x + 1 < static_cast<int>(g.width()); ++x) {
            bool ok = true;
            for (int dy = 1; dy <= 3 && ok; ++dy)
                for (int dx = 1; dx <= 3 && ok; ++dx) {
                    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(5 * x + dx),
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

void run_booked(BookRig& r, std::size_t ent, const goc::core::Order& o) {
    r.world.orders().clear(ent);
    r.world.orders().assign(ent, o);
    for (int t = 0; t < 3000 && r.world.orders().queue(ent)->has_current(); ++t)
        r.world.debug_run_ticks(1);
}

}  // namespace

// U9.1 (M1): the Set Up card opens the type picker (0x5B1D70 case 2), a row
// stages the type (0x542540 -> 0x541F70: +12624 kind / +12628 mode), the map
// stages a site the type takes, and the confirm packs mode / kind / the
// 0x5271C0 quote into +68 / +69 / +28 (0x5B8DC0 case 2); settle_setup then
// builds that type, legal on a lot or illegal on the gang's own front, and
// the cost is the quote. The book built legal row 0 for $0 every time.
GOC_TEST(u9_setup_card_books_the_picked_type_legal_and_illegal) {
    BookRig r("u9set");
    if (!r.load()) {
        std::printf(kSkipU9);
        return;
    }
    EXPECT(stage_lieutenant(r));
    if (!r.world.grid() || !r.world.econ_state() || !r.world.economy()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    const int h = r.human();
    const std::size_t lead = r.st.roster[static_cast<std::size_t>(r.st.roster_sel)];
    const PageSpace ps = ui::page_space(640, 480);
    r.world.debug_set_gang_cash(static_cast<std::size_t>(h), 500000);
    // U12 (.3): the human holds a free block's inner 3x3 as Lots,
    // so Set Up is live with cap 9 and the illegal list (the centre).
    int bx = -1, by = -1;
    EXPECT(free_block(g, &bx, &by));
    if (bx < 0) return;
    for (int dy = 1; dy <= 3; ++dy)
        for (int dx = 1; dx <= 3; ++dx)
            make_held_lot(*const_cast<goc::core::CityGrid&>(g).at_mutable(
                              static_cast<std::uint32_t>(5 * bx + dx),
                              static_cast<std::uint32_t>(5 * by + dy)),
                          h);

    EXPECT(arm_verb(r, ps, OrderKind::SetUpBusiness));
    EXPECT(r.st.setup.open);
    EXPECT_EQ(r.st.setup.cat, 0);
    EXPECT(!r.st.setup.lists[0].empty());
    EXPECT(!r.st.setup.lists[1].empty());
    EXPECT_EQ(r.st.setup.lists[4].size(), std::size_t{15});   // C14: a held vacant centre (0x5AB4E5)
    EXPECT_EQ(r.st.setup.kind, -1);
    // No type: the confirm books nothing.
    press(r.screen->gang, ps, book::kTrayIssueId);
    EXPECT(booked(r, OrderKind::SetUpBusiness).empty());

    // ---- legal: a Commercial row on a held lot ----
    // U12: the ring's corner is in all four size masks (0x5AF9B0), so the
    // picked row has a site whatever its size class.
    const int lc = 5 * bx + 1, lr = 5 * by + 1;
    const int lot_lv =
        g.at(static_cast<std::uint32_t>(lc), static_cast<std::uint32_t>(lr))->land_value;
    const auto& com = r.st.setup.lists[0];
    int row = -1;
    // The last priced row (not row 0, the old default type).
    for (std::size_t i = com.size(); i-- > 1 && row < 0;)
        if (r.world.economy()->quote_order_money(3, com[i].kind, lot_lv) > 0)
            row = static_cast<int>(i);
    EXPECT(row >= 0);
    if (row < 0) return;
    EXPECT(pick_type(r, ps, 0, row));
    const int kind = com[static_cast<std::size_t>(row)].kind;
    EXPECT_EQ(r.st.setup.kind, kind);
    EXPECT_EQ(r.st.setup.mode, 3);
    // The map's stage (map_page.cpp: setup_site_ok) as a click there leaves it.
    EXPECT(book::setup_site_ok(r.world, r.st.setup, lc, lr, h));
    r.st.target_fc = lc;
    r.st.target_fr = lr;
    r.st.target_staged = true;
    const std::int32_t quote = book::setup_quote(r.world, r.st.setup, lc, lr);
    EXPECT_EQ(quote, r.world.economy()->quote_order_money(3, kind, lot_lv));
    EXPECT(quote > 0);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    std::vector<goc::core::Order> b = booked(r, OrderKind::SetUpBusiness);
    EXPECT_EQ(b.size(), std::size_t{1});
    if (b.empty()) return;
    EXPECT_EQ(static_cast<int>(b[0].setup_mode), 3);
    EXPECT_EQ(static_cast<int>(b[0].bkind), kind);
    EXPECT_EQ(b[0].money, quote);
    EXPECT_EQ(static_cast<int>(b[0].dest_col), lc);
    EXPECT(!r.st.setup.open);   // the card's teardown shut the picker
    // settle_setup: the type on the lot, run by us, the quote pooled on the building.
    EXPECT(park_by(r, lead, lc, lr));
    const std::int64_t cash0 = r.world.gangs()[static_cast<std::size_t>(h)].cash;
    run_booked(r, lead, b[0]);
    const goc::core::Cell* lot =
        g.at(static_cast<std::uint32_t>(lc), static_cast<std::uint32_t>(lr));
    std::printf("  legal: lot (%d,%d) type %d kind %d runner %d, cash %lld -> %lld (quote %d)\n",
                lc, lr, lot->type, lot->biz_kind, lot->runner_gang,
                static_cast<long long>(cash0),
                static_cast<long long>(r.world.gangs()[static_cast<std::size_t>(h)].cash), quote);
    EXPECT_EQ(static_cast<int>(lot->type), 3);
    EXPECT_EQ(static_cast<int>(lot->biz_kind), kind);
    EXPECT_EQ(static_cast<int>(lot->runner_gang), h);
    {   // 0x628D60: pooled, paid by installments (0x6272B0). S43: 0x4CD2E0's first tick
        // (@0x4CD649 0x6272B0) paid pool / count at the settle.
        const int wk = r.world.econ_state()->records[static_cast<std::size_t>(kind)].setup_time_factor;
        const auto q = static_cast<std::uint32_t>(quote);
        EXPECT_EQ(lot->works_pool, q - q / static_cast<std::uint32_t>(wk > 0 ? wk : 1));
    }

    // ---- illegal: a type of the illegal list on the held vacant centre ----
    // U12 (.1): the illegal sites are the held vacant block
    // centres (+0x10C); the centre is still in this phase's mask.
    goc::core::Cell* centre = const_cast<goc::core::CityGrid&>(g).at_mutable(
        static_cast<std::uint32_t>(5 * bx + 2), static_cast<std::uint32_t>(5 * by + 2));
    int itype = -1;
    const auto& irec = r.world.econ_state()->illegal_records;
    for (std::size_t t = 0; centre && t < irec.size() && t < 15 && itype < 0; ++t)
        if (centre->land_value >= irec[t].lv_min && centre->land_value <= irec[t].lv_max &&
            r.world.economy()->quote_order_money(2, static_cast<int>(t), centre->land_value) > 0)
            itype = static_cast<int>(t);
    EXPECT(centre != nullptr && itype >= 0);
    if (!centre || itype < 0) return;
    EXPECT(arm_verb(r, ps, OrderKind::SetUpBusiness));
    EXPECT(pick_type(r, ps, 4, itype));
    EXPECT_EQ(r.st.setup.mode, 2);
    EXPECT_EQ(r.st.setup.kind, itype);
    EXPECT(r.st.setup.name == goc::core::illegal_row_name(itype));
    const int fc = centre->fine_col, fr = centre->fine_row;
    EXPECT(book::setup_site_ok(r.world, r.st.setup, fc, fr, h));
    r.st.target_fc = fc;
    r.st.target_fr = fr;
    r.st.target_staged = true;
    const std::int32_t iq = book::setup_quote(r.world, r.st.setup, fc, fr);
    EXPECT_EQ(iq, r.world.economy()->quote_order_money(2, itype, centre->land_value));
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    b = booked(r, OrderKind::SetUpBusiness);
    // The first card ran to its settle above (live issue: off the queue), so
    // the new booking is the last one.
    EXPECT(!b.empty());
    if (b.empty()) return;
    EXPECT_EQ(static_cast<int>(b.back().setup_mode), 2);
    EXPECT_EQ(static_cast<int>(b.back().bkind), itype);
    EXPECT_EQ(b.back().money, iq);
    EXPECT(park_by(r, lead, fc, fr));
    run_booked(r, lead, b.back());
    EXPECT(centre->premises.has_value());
    if (centre->premises) {
        EXPECT_EQ(static_cast<int>(centre->premises->ill_type), itype);
        EXPECT_EQ(static_cast<int>(centre->premises->owner_gang), h);
        // S43: 0x4CD2E0's first tick (@0x4CD3F6 0x6ED000): pool / count paid at the settle.
        const int t = irec[static_cast<std::size_t>(itype)].setup_weeks;
        const auto ip = static_cast<std::uint32_t>(iq);
        EXPECT_EQ(static_cast<std::int64_t>(centre->premises->pool),
                  static_cast<std::int64_t>(ip - ip / static_cast<std::uint32_t>(t > 0 ? t : 1)));
    }
}
