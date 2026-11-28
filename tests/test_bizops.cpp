// Business-acquisition executor tests: BuyPremises ownership + money,
// RunBusiness
// manager swap, SetUpBusiness illegal convert + legal build, DeliverMoney
// goodwill, AdjustProtection level stamping, and the block-sweep collection
// with backlog.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t find_gangster(const goc::core::World& w) {
    const auto& all = w.entities().all();
    for (int tag : {29, 28, 27, 26, 31})
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == tag)
                return i;
    return SIZE_MAX;
}

// Park an entity on a walkable cell near a target position.
bool park_near(goc::core::World& w, std::size_t ent, int tc, int tr) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

void run_order(goc::core::World& w, std::size_t ent, const goc::core::Order& o,
               int max_ticks = 3000) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current(); ++t)
        w.debug_run_ticks(1);
}

// (wave-15): run an order while watching the per-tick feedback surface
// for a plain Msg_OrderFailed from `ent` (the feedback vector self-drains
// each tick, so the watch must ride the loop).
bool run_order_watch_fail(goc::core::World& w, std::size_t ent,
                          const goc::core::Order& o, int max_ticks = 3000) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    bool failed = false;
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current();
         ++t) {
        w.debug_run_ticks(1);
        for (const auto& fb : w.orders().feedback())
            if (fb.entity_index == ent && fb.kind == o.kind &&
                fb.reason == goc::core::kRefusalNone)
                failed = true;
    }
    return failed;
}

}  // namespace

GOC_TEST(bizops_buy_run_and_setup) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0);
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 50000);

    // BUY an unowned civilian business.
    goc::core::Cell* target = nullptr;
    for (auto& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.runner_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.closed_weeks != 0) continue;
        target = &c;
        break;
    }
    EXPECT(target != nullptr);
    if (!target) return;
    EXPECT(park_near(*w, thug, target->fine_col, target->fine_row));
    const std::int64_t cash0 = w->gangs()[static_cast<std::size_t>(g)].cash;
    goc::core::Order buy;
    buy.kind = goc::core::OrderKind::BuyPremises;
    buy.dest_col = target->fine_col;
    buy.dest_row = target->fine_row;
    buy.money = 800;
    run_order(*w, thug, buy);
    // HUMAN-BUY-SETTLE: 0x4CC470 never settles; the buyer stands posted at phase 4
    // (@0x4CC7D2 / @0x4CC8A4) until the rollover's report settles him (0x49B700 -> 0x4C7DE0 case 6
    // @0x4C7EDB -> 0x4CC8F0), for every gang (no gang test in the exec).
    w->debug_settle_week_buys();
    EXPECT_EQ(static_cast<int>(target->runner_gang), g);
    EXPECT_EQ(target->runner_entity, static_cast<std::uint32_t>(thug) + 1);
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, cash0 - 800);

    // RUN: swap the manager to a different unit.
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == thug) continue;
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive) continue;
        if (all[i].gang != g) continue;
        if (all[i].raw_tag < 26 || all[i].raw_tag > 31) continue;
        other = i;
        break;
    }
    if (other != SIZE_MAX) {
        EXPECT(park_near(*w, other, target->fine_col, target->fine_row));
        goc::core::Order run;
        run.kind = goc::core::OrderKind::RunBusiness;
        run.dest_col = target->fine_col;
        run.dest_row = target->fine_row;
        run_order(*w, other, run);
        EXPECT_EQ(target->runner_entity, static_cast<std::uint32_t>(other) + 1);
    }

    // SET UP an illegal premises (mode 2) behind the bought front. S37 (UI-SETUP-B
    // (2), main's ruling): 0x556110 case 2 takes only a type-1 Lot at the destination
    // (@0x556238, else 0x4CD2E0 fails) and makes it a type-2 premises cell, so the
    // order goes to the target's block-centre Lot, held by the gang (else the first
    // centre Lot whose LV fits kind 7), with the bought target as its front (+70).
    const auto& lsh = w->econ_state()->illegal_records[7];
    auto* sgrid = const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* centre = sgrid->at_mutable(target->fine_col / 5u * 5u + 2u,
                                                target->fine_row / 5u * 5u + 2u);
    if (!centre || centre->type != 1 || centre->premises) {
        centre = nullptr;
        for (auto& c : sgrid->cells_mutable())
            if (c.type == 1 && c.fine_col % 5 == 2 && c.fine_row % 5 == 2 && !c.premises &&
                c.land_value >= lsh.lv_min && c.land_value <= lsh.lv_max) {
                centre = &c;
                break;
            }
    }
    if (centre && centre->land_value >= lsh.lv_min && centre->land_value <= lsh.lv_max) {
        centre->runner_gang = static_cast<std::int8_t>(g);
        EXPECT(park_near(*w, thug, centre->fine_col, centre->fine_row));
        const std::int32_t np0 = w->econ_state()->illegal_records[7].number_present;
        goc::core::Order setup;
        setup.kind = goc::core::OrderKind::SetUpBusiness;
        setup.dest_col = centre->fine_col;
        setup.dest_row = centre->fine_row;
        setup.front_col = target->fine_col;
        setup.front_row = target->fine_row;
        setup.setup_mode = 2;
        setup.bkind = 7;
        setup.money = lsh.setup_cost;
        run_order(*w, thug, setup);
        EXPECT(centre->premises.has_value());
        if (centre->premises) {
            EXPECT_EQ(static_cast<int>(centre->premises->ill_type), 7);
            EXPECT_EQ(static_cast<int>(centre->premises->status), 4);
        }
        EXPECT_EQ(w->econ_state()->illegal_records[7].number_present, np0 + 64);
    }

    // LEGAL BUILD (mode 3) on a Lot.
    goc::core::Cell* lot = nullptr;
    for (auto& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (c.type != 1 || c.runner_gang >= 0) continue;
        lot = &c;
        break;
    }
    EXPECT(lot != nullptr);
    if (lot) {
        EXPECT(park_near(*w, thug, lot->fine_col, lot->fine_row));
        goc::core::Order b3;
        b3.kind = goc::core::OrderKind::SetUpBusiness;
        b3.dest_col = lot->fine_col;
        b3.dest_row = lot->fine_row;
        b3.setup_mode = 3;
        b3.bkind = 16;   // Cafe (size 1; S37: a size-3 row builds only its line, 0x556110 case 3)
        b3.money = 1000;
        const std::int32_t np_legal =
            w->econ_state()->records[16].number_present;
        run_order(*w, thug, b3);
        EXPECT_EQ(static_cast<int>(lot->type), 3);
        EXPECT_EQ(static_cast<int>(lot->biz_kind), 16);
        EXPECT_EQ(static_cast<int>(lot->runner_gang), g);
        EXPECT_EQ(w->econ_state()->records[16].number_present, np_legal + 64);
    }
}

// (wave-15): the settlement contract end to end — staging-accepts =>
// settles-or-messages, NEVER silent. Covers the two audit branches (soup
// kitchen + normal business), the new warehouse arm, and the refusal
// feedback for contract breaches and funds-short sweeps.
GOC_TEST(bizops_buy_settles_or_messages) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    const auto gs = static_cast<std::size_t>(g);
    w->debug_set_gang_cash(gs, 50000);
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());

    // --- Charity branch: a soup kitchen (single-cell type 7) ---------------
    goc::core::Cell* kitchen = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 7 || c.runner_gang >= 0) continue;
        if (grid->charity_subkind(c.fine_col, c.fine_row) != 0) continue;
        kitchen = &c;
        break;
    }
    EXPECT(kitchen != nullptr);
    if (kitchen) {
        EXPECT(goc::core::buy_target_class(*grid, kitchen->fine_col,
                                           kitchen->fine_row) ==
               goc::core::BuyTarget::Kitchen);
        EXPECT(park_near(*w, thug, kitchen->fine_col, kitchen->fine_row));
        const std::int64_t cash0 = w->gangs()[gs].cash;
        goc::core::Order buy;
        buy.kind = goc::core::OrderKind::BuyPremises;
        buy.dest_col = kitchen->fine_col;
        buy.dest_row = kitchen->fine_row;
        buy.money = 0;   // settle falls back to the charity quote
        const bool failed = run_order_watch_fail(*w, thug, buy);
        EXPECT(!failed);
        // HUMAN-BUY-SETTLE: posted until the rollover's report (0x4C7DE0 case 6).
        w->debug_settle_week_buys();
        EXPECT_EQ(static_cast<int>(kitchen->runner_gang), g);
        EXPECT(w->gangs()[gs].cash < cash0);   // the quote was charged
    }

    // --- Warehouse branch (type 6, the new 0x4CC8F0 case-6 arm) ------------
    goc::core::Cell* wh = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.type != 6 || c.runner_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        wh = &c;
        break;
    }
    if (wh) {   // stock scenes carry warehouses; guard stays honest
        EXPECT(goc::core::buy_target_class(*grid, wh->fine_col,
                                           wh->fine_row) ==
               goc::core::BuyTarget::Warehouse);
        EXPECT(park_near(*w, thug, wh->fine_col, wh->fine_row));
        const std::int64_t cash0 = w->gangs()[gs].cash;
        goc::core::Order buy;
        buy.kind = goc::core::OrderKind::BuyPremises;
        buy.dest_col = wh->fine_col;
        buy.dest_row = wh->fine_row;
        buy.money = 0;   // settle falls back to the warehouse quote
        const bool failed = run_order_watch_fail(*w, thug, buy);
        EXPECT(!failed);
        // HUMAN-BUY-SETTLE: posted until the rollover's report (0x4C7DE0 case 6).
        w->debug_settle_week_buys();
        EXPECT_EQ(static_cast<int>(wh->runner_gang), g);
        EXPECT(w->gangs()[gs].cash < cash0);
    }

    // --- Contract breach: a booked buy on a NON-purchasable building -------
    // (the audit's normal branch: residential/civic staged then dropped).
    // The stage gate refuses these now; a stale/bypassed booking must
    // message, not vanish.
    goc::core::Cell* res = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (c.is_business() || c.type < 1 || c.type > 11) continue;
        if (c.type == 6 || c.type == 7 || c.type == 1) continue;   // A lot is a target
        if (c.runner_gang >= 0 || c.closed_weeks > 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        res = &c;
        break;
    }
    EXPECT(res != nullptr);
    if (res) {
        EXPECT(goc::core::buy_target_class(*grid, res->fine_col,
                                           res->fine_row) ==
               goc::core::BuyTarget::No);
        EXPECT(park_near(*w, thug, res->fine_col, res->fine_row));
        goc::core::Order buy;
        buy.kind = goc::core::OrderKind::BuyPremises;
        buy.dest_col = res->fine_col;
        buy.dest_row = res->fine_row;
        buy.money = 500;
        EXPECT(run_order_watch_fail(*w, thug, buy));   // messaged, not silent
        EXPECT(res->runner_gang < 0);                  // and no transfer
    }

    // --- Funds-short sweep gate: messaged, not silent -----------------------
    goc::core::Cell* biz = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.runner_gang >= 0)
            continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.closed_weeks != 0) continue;
        biz = &c;
        break;
    }
    EXPECT(biz != nullptr);
    if (biz) {
        w->debug_set_gang_cash(gs, 10);
        EXPECT(park_near(*w, thug, biz->fine_col, biz->fine_row));
        goc::core::Order buy;
        buy.kind = goc::core::OrderKind::BuyPremises;
        buy.dest_col = biz->fine_col;
        buy.dest_row = biz->fine_row;
        buy.money = 800;
        // HUMAN-BUY-SETTLE: the funds gate is the rollover report's (0x4C7DE0 case 6
        // L78-L81, +0x514 >= +0x1C, else LABEL_7: the failed report), so the arrival posts
        // him with no message and the settle reports the failure.
        EXPECT(!run_order_watch_fail(*w, thug, buy));
        w->orders().clear_feedback();
        w->debug_settle_week_buys();
        bool short_failed = false;
        for (const auto& fb : w->orders().feedback())
            if (fb.entity_index == thug && fb.kind == buy.kind &&
                fb.reason == goc::core::kRefusalNone)
                short_failed = true;
        EXPECT(short_failed);
        EXPECT(biz->runner_gang < 0);
    }
}

GOC_TEST(bizops_protection_level_and_collect_sweep) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;

    // Give the gang a racket in some block's interior.
    goc::core::Cell* biz = nullptr;
    for (auto& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int sc = c.fine_col % 5, sr = c.fine_row % 5;
        if (sc < 1 || sc > 3 || sr < 1 || sr > 3) continue;   // inner 3x3
        if (c.biz_till < 200) continue;
        // The sweep pays only at a class-15 keeper's counter
        // (0x4CD730's vt+0xA8 test) - a keeper-run (occupied) civilian shop.
        if (!c.occupied || c.runner_gang >= 0 || c.premises) continue;
        if (c.type != 3 && c.type != 9) continue;
        biz = &c;
        break;
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    biz->racket_gang = static_cast<std::int8_t>(g);
    biz->racket_level = 2;
    biz->occ_fear[g] = 255;        // resistance << 180: they pay
    biz->occ_hostility[g] = 100;

    // AdjustProtection: raise the level to 4 over the block.
    goc::core::Order adj;
    adj.kind = goc::core::OrderKind::AdjustProtection;
    adj.dest_col = biz->fine_col;
    adj.dest_row = biz->fine_row;
    adj.money = 4;    // level
    run_order(*w, thug, adj, 50);
    EXPECT_EQ(static_cast<int>(biz->racket_level), 4);
    const auto* tiers = w->grid()->block_prot_levels(biz->fine_col / 5,
                                                     biz->fine_row / 5);
    EXPECT(tiers && (*tiers)[static_cast<std::size_t>(g)] == 4);

    // Collect: the block sweep takes protection + backlog into the carry.
    EXPECT(park_near(*w, thug, biz->fine_col, biz->fine_row));
    int protection = 20;
    if (biz->biz_kind < w->econ_state()->records.size())
        protection = w->econ_state()->records[biz->biz_kind].protection;
    const int expected = protection * 4 / 2;
    const std::int32_t till0 = biz->biz_till;
    const std::int32_t carry0 = all[thug].till;
    goc::core::Order col;
    col.kind = goc::core::OrderKind::CollectProtection;
    col.dest_col = biz->fine_col;
    col.dest_row = biz->fine_row;
    run_order(*w, thug, col);
    std::printf("  collect: expected %d, carry %d -> %d, till %d -> %d\n",
                expected, carry0, all[thug].till, till0, biz->biz_till);
    EXPECT(all[thug].till >= carry0 + expected);
    EXPECT(biz->biz_till <= till0 - expected);

    // RE-PIN (it pinned "hostility rises" on a dry till): a till
    // short of the demand books the demand into the backlog and only
    // squeals (the >200 crime gate) - 0x4CD730's v21 < 0 arm carries no
    // attitude write. The +16 (occupier vt+0x6C @0x4CDBEE) belongs to the
    // else arm alone: a keeper whose resistance runs >= 180 refuses
    // outright, unserved.
    // RE-PIN: the paid sweep marked the counter served
    // this week (cell flags |= 1 @0x4CDBC6), so a same-week re-sweep skips
    // it; the later legs run as next week's sweeps (the flag word cleared).
    EXPECT(biz->order_flags & 1);
    biz->order_flags = 0;
    biz->biz_till = 0;
    const std::uint8_t host0 = biz->occ_hostility[g];
    const std::uint16_t backlog0 = biz->biz_backlog;
    run_order(*w, thug, col);
    EXPECT(biz->biz_backlog > backlog0);
    EXPECT_EQ(static_cast<int>(biz->occ_hostility[g]), static_cast<int>(host0));
    // The hot keeper: (110 - 0 + 256) >> 1 = 183 >= 180 -> +16, no serve.
    EXPECT(biz->order_flags & 8);   // The short till |= 8
    biz->order_flags = 0;
    biz->biz_till = 5000;
    biz->occ_fear[g] = 0;
    biz->occ_hostility[g] = 110;
    const std::uint16_t backlog1 = biz->biz_backlog;
    const std::int32_t carry1 = all[thug].till;
    run_order(*w, thug, col);
    EXPECT_EQ(static_cast<int>(biz->occ_hostility[g]), 126);
    EXPECT_EQ(biz->biz_till, 5000);
    EXPECT_EQ(biz->biz_backlog, backlog1);
    EXPECT_EQ(all[thug].till, carry1);
}

// The sweep serves EVERY racket counter of the block's inner 3x3 in
// one pass from its stand (0x4CD730 ph3's first tick, the timer still at
// CrimeTime[7]) and then waits that Crime-table time (Crime.xtx row 7, stock
// 166 person updates; S32) out before the order ends - the old port walked to each counter and
// paused Stop(160) at every one (no 0x40124E(0,160) in this exec).
GOC_TEST(bizops_collect_one_pass_then_crime_wait_ord10) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto G = static_cast<std::size_t>(g);
    // A block whose inner 3x3 holds two keeper-run shops (not adjacent, so a
    // per-counter walk would show).
    goc::core::Cell* a = nullptr;
    goc::core::Cell* b = nullptr;
    for (std::uint32_t by = 0; by < grid->height() && !b; ++by)
        for (std::uint32_t bx = 0; bx < grid->width() && !b; ++bx) {
            goc::core::Cell* found[2] = {nullptr, nullptr};
            int n = 0;
            for (int sa = 1; sa <= 3; ++sa)
                for (int sb = 1; sb <= 3; ++sb) {
                    goc::core::Cell* c = grid->at_mutable(bx * 5 + sa, by * 5 + sb);
                    if (!c || (c->type != 3 && c->type != 9) || !c->occupied)
                        continue;
                    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
                        continue;
                    if (c->runner_gang >= 0 || c->runner_entity != 0 ||
                        c->premises || c->closed_weeks != 0 ||
                        c->biz_kind == 0x80)
                        continue;
                    if (n == 1 &&
                        std::max(std::abs(c->fine_col - found[0]->fine_col),
                                 std::abs(c->fine_row - found[0]->fine_row)) < 2)
                        continue;
                    if (n < 2) found[n++] = c;
                }
            if (n == 2) {
                a = found[0];
                b = found[1];
            }
        }
    EXPECT(a != nullptr && b != nullptr);
    if (!a || !b) return;
    for (goc::core::Cell* c : {a, b}) {
        c->racket_gang = static_cast<std::int8_t>(g);
        c->racket_level = 2;
        c->occ_fear[G] = 255;   // resistance << 180: both pay
        c->occ_hostility[G] = 0;
        c->biz_till = 5000;
        c->biz_backlog = 0;
    }
    EXPECT(park_near(*w, thug, a->fine_col, a->fine_row));
    goc::core::Order col;
    col.kind = goc::core::OrderKind::CollectProtection;
    col.dest_col = a->fine_col;
    col.dest_row = a->fine_row;
    w->orders().clear(thug);
    w->orders().assign(thug, col);
    int ta = -1, tb = -1, done = -1;
    std::uint16_t stand_c = 0, stand_r = 0;
    for (int t = 0; t < 3000; ++t) {
        w->debug_run_ticks(1);
        if (ta < 0 && a->biz_till < 5000) {
            ta = t;
            stand_c = all[thug].fine_col;
            stand_r = all[thug].fine_row;
        }
        if (tb < 0 && b->biz_till < 5000) tb = t;
        if (!w->orders().queue(thug)->has_current()) {
            done = t;
            break;
        }
    }
    std::printf("  served a@%d b@%d, done@%d (wait %d ticks)\n", ta, tb, done,
                done - ta);
    EXPECT(ta >= 0);
    EXPECT_EQ(ta, tb);                       // one pass: the same tick
    EXPECT(done - ta >= 328 && done - ta <= 340);   // CrimeTime[7] = 166 person updates, 2 ticks each (0x663EF0 heavy phase; S32)
    EXPECT_EQ(all[thug].fine_col, stand_c);  // no walk to the far counter
    EXPECT_EQ(all[thug].fine_row, stand_r);
}

// ---- wave-16: building-panel Shut Down / Sell / Sack sim backing -----------

namespace {
// Pick an unlinked civilian-run type-3 business master (fresh state).
goc::core::Cell* pick_civilian_master(goc::core::World& w) {
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (c.type != 3 || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0) continue;
        if (c.premises || c.closed_weeks != 0) continue;
        return &c;
    }
    return nullptr;
}
int human_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}
}  // namespace

// The disposal REFUSAL CONTRACT: the shared gate (panel enable = deny line =
// settle eligibility, the doctrine) refuses every retail-disable arm
// with its reason — never silently.
GOC_TEST(bizops_disposal_refusal_contract) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    using DR = goc::core::World::DisposalRefusal;
    const int g = human_of(*w);
    EXPECT(g >= 0);
    goc::core::Cell* biz = pick_civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;

    // (1) Not run by the gang -> NotYours (both actions; racket-only too —
    // the retail racket-only sale is a dead letter, world.h note).
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, false) ==
           DR::NotYours);
    biz->racket_gang = static_cast<std::int8_t>(g);
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, true) ==
           DR::NotYours);
    EXPECT(w->book_shutdown(biz->fine_col, biz->fine_row, g) == DR::NotYours);
    EXPECT_EQ(static_cast<int>(biz->pending_disposal()), 0);
    biz->racket_gang = -1;

    // (2) Ours: both gates open; a booked shut then reports AlreadyShutting
    // to BOTH arms (the retail @006B174D disable pair).
    biz->runner_gang = static_cast<std::int8_t>(g);
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, false) == DR::Ok);
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, true) == DR::Ok);
    EXPECT(w->book_shutdown(biz->fine_col, biz->fine_row, g) == DR::Ok);
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, false) ==
           DR::AlreadyShutting);
    EXPECT(w->book_sale(biz->fine_col, biz->fine_row, g) ==
           DR::AlreadyShutting);
    biz->order_flags = static_cast<std::uint16_t>(biz->order_flags & ~0x280u);

    // (3) A premises master sells never, shuts fine (populate rule d /
    // 0x557AF0's type-2 arm).
    EXPECT(w->install_premises(biz->fine_col, biz->fine_row, /*ill*/ 3, g,
                               500));
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, true) ==
           DR::HostsPremises);
    EXPECT(w->disposal_gate(biz->fine_col, biz->fine_row, g, false) == DR::Ok);
    EXPECT(w->remove_premises(biz->fine_col, biz->fine_row));

    // (4) The HQ family refuses as OwnHeadquarters (the @006B178B arm):
    // type-5 masters / Office premises.
    for (auto& c :
         const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable()) {
        if (c.type != 5 || c.master_col != 0xFFFF) continue;
        if (c.runner_gang != g) continue;
        EXPECT(w->disposal_gate(c.fine_col, c.fine_row, g, false) ==
               DR::OwnHeadquarters);
        EXPECT(w->disposal_gate(c.fine_col, c.fine_row, g, true) ==
               DR::OwnHeadquarters);
        break;
    }
}

// Shut Down settles at the weekly rollover: the footprint razes to Lots THE
// GANG KEEPS (0x557AF0 SetOwner @0x558B1B), 4-week cooldown (SetTimer(4)),
// NP -64, premises' illegal-table -64, occupier evicted — and NO money moves
// (retail's shutdown banks nothing).
GOC_TEST(bizops_shutdown_settles_at_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_of(*w);
    EXPECT(g >= 0);
    goc::core::Cell* biz = pick_civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;
    const std::uint16_t fc = biz->fine_col, fr = biz->fine_row;
    biz->runner_gang = static_cast<std::int8_t>(g);
    biz->runner_entity = 0;
    // Premises upstairs: the shut razes them WITH the -64 bookkeeping.
    EXPECT(w->install_premises(fc, fr, /*ill*/ 3, g, 500));
    auto& illrec = const_cast<goc::data::EconState*>(w->econ_state())
                       ->illegal_records[3];
    const int ill_np0 = illrec.number_present;
    const int biz_np0 =
        w->econ_state()->records[biz->biz_kind].number_present;
    const std::uint8_t kind0 = biz->biz_kind;

    EXPECT(w->book_shutdown(fc, fr, g) ==
           goc::core::World::DisposalRefusal::Ok);
    EXPECT_EQ(static_cast<int>(biz->pending_disposal()), 1);
    const long long sales0 = w->telemetry().sales;
    w->set_ticks_per_week(400);
    const std::uint32_t wk0 = w->week();
    for (int i = 0; i < 4000 && w->week() == wk0; ++i) w->advance(0.05);
    EXPECT(w->week() > wk0);   // one rollover ran

    const goc::core::Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    EXPECT_EQ(static_cast<int>(after->type), 1);            // razed to a Lot
    EXPECT_EQ(static_cast<int>(after->runner_gang), g);     // gang keeps land
    EXPECT_EQ(static_cast<int>(after->closed_weeks), 4);    // churn cooldown
    EXPECT_EQ(static_cast<int>(after->pending_disposal()), 0);
    EXPECT(!after->premises);
    EXPECT_EQ(illrec.number_present,
              ill_np0 < 96 ? 32 : ill_np0 - 64);            // -64 floor 32
    EXPECT_EQ(w->econ_state()->records[kind0].number_present, biz_np0 - 64);
    EXPECT_EQ(w->telemetry().sales, sales0);                // no sale banked
    EXPECT_EQ(w->telemetry().shutdowns, 1ll);
    // The gang lot never redevelops while held (the churn's bought-land
    // skip): run six more weeks past the cooldown.
    const std::uint32_t hold_until = w->week() + 6;
    for (int i = 0; i < 24000 && w->week() < hold_until; ++i) w->advance(0.05);
    const goc::core::Cell* later = w->grid()->at(fc, fr);
    EXPECT_EQ(static_cast<int>(later->type), 1);
    EXPECT_EQ(static_cast<int>(later->runner_gang), g);
}

// Sell settles at the weekly rollover: the owner gang banks the quoted
// value into cash + the +0x4F8 sales lane (Gang_SellCell 0x6D8E60), the
// business returns to CIVILIAN hands (the type-3 vt+0xE8 fresh-keeper
// install, 0x626FA0), and the building survives.
GOC_TEST(bizops_sale_settles_at_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_of(*w);
    EXPECT(g >= 0);
    goc::core::Cell* biz = pick_civilian_master(*w);
    EXPECT(biz != nullptr);
    if (!biz) return;
    const std::uint16_t fc = biz->fine_col, fr = biz->fine_row;
    biz->runner_gang = static_cast<std::int8_t>(g);
    biz->occupied = 1;
    // W2 (main's approval): Gang_SellCell 0x6D8E60 (L81-L85) sells only with a class-28
    // occupier of the seller's gang: a live member is stationed as the runner.
    for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
        const auto& p = w->entities().all()[i];
        if (p.kind == goc::core::EntityKind::Person && p.alive && p.gang == g) {
            biz->runner_entity = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    }
    const int quote = w->sale_value_at(fc, fr);
    EXPECT(quote > 0);
    EXPECT(w->book_sale(fc, fr, g) ==
           goc::core::World::DisposalRefusal::Ok);
    EXPECT_EQ(static_cast<int>(biz->pending_disposal()), 2);

    w->set_ticks_per_week(400);
    const std::uint32_t wk0 = w->week();
    for (int i = 0; i < 4000 && w->week() == wk0; ++i) w->advance(0.05);
    EXPECT(w->week() > wk0);   // one rollover ran

    const goc::core::Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    EXPECT_EQ(static_cast<int>(after->type), 3);          // building stands
    EXPECT_EQ(static_cast<int>(after->runner_gang), -1);  // civilian again
    EXPECT_EQ(after->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(after->occupied), 1);      // fresh keeper
    EXPECT_EQ(static_cast<int>(after->pending_disposal()), 0);
    EXPECT_EQ(w->telemetry().sales, 1ll);
    // The banked amount rides the +0x4F8 sales lane of the finance
    // snapshot (the settle recomputes the value AFTER the final money
    // tick, so compare against the lane itself).
    const auto& ledgers = w->last_week().gang_ledgers;
    EXPECT(static_cast<std::size_t>(g) < ledgers.size());
    if (static_cast<std::size_t>(g) < ledgers.size()) {
        const long long banked =
            ledgers[static_cast<std::size_t>(g)].sales_income;
        std::printf("  sale: quote $%d, banked $%lld\n", quote, banked);
        EXPECT(banked > 0);
    }
}

// W19-8 (setup_protection §5 / 7.5): the racket-tier attitude drift
// {0:-16, 1:-8, 2:0, 3:+2, 4:+10} toward the racket gang, booked ONCE a week by the
// business master's weekly cell tick 0x6272B0 (cell vt+0x18, called only from the
// rollover's block walk 0x557A40; S36 / main's ruling replaced the old x7 "daily" fold).
// Both keepers are the grid's first two business masters, inside priest 16281's
// +/-50 cells, so the same rollover's opinion spread 0x4692D0 then pulls each toward
// the priest's g0 hostility 47 by (47 - h) / 10, truncated toward zero as C does:
// level 4: 100 + 10 = 110, then -6 -> 104; level 1: 100 - 8 = 92, then -4 -> 88.
GOC_TEST(bizops_racket_attitude_drift_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& cells =
        const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    goc::core::Cell* harsh = nullptr;
    goc::core::Cell* light = nullptr;
    for (auto& c : cells) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!c.occupied || c.works_weeks > 0) continue;
        if (!harsh) { harsh = &c; continue; }
        light = &c;
        break;
    }
    EXPECT(harsh != nullptr && light != nullptr);
    if (!harsh || !light) return;
    harsh->racket_gang = 0;
    harsh->racket_level = 4;
    harsh->occ_hostility[0] = 100;
    light->racket_gang = 0;
    light->racket_level = 1;
    light->occ_hostility[0] = 100;
    w->set_ticks_per_week(100);
    w->scheduler().set_speed_level(0);
    const std::uint32_t wk = w->week();
    while (w->week() == wk) w->advance(0.001);
    std::printf("  level-4 hostility 100 -> %d, level-1 100 -> %d\n",
                static_cast<int>(harsh->occ_hostility[0]),
                static_cast<int>(light->occ_hostility[0]));
    EXPECT_EQ(static_cast<int>(harsh->occ_hostility[0]), 104);   // +10, then 0x4692D0 -6
    EXPECT_EQ(static_cast<int>(light->occ_hostility[0]), 88);    // -8, then 0x4692D0 -4
}

// Sack (panel widget 408, 0x686870): the stationed manager leaves the gang
// (the roster-sack dismiss), his orders cancel (0x50F510), the post
// vacates — the gang keeps the business. Refusals: no manager / the boss.
GOC_TEST(bizops_sack_manager) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const int g = human_of(*w);
    EXPECT(g >= 0);
    goc::core::Cell* biz = pick_civilian_master(*w);
    const std::size_t thug = find_gangster(*w);
    EXPECT(biz != nullptr && thug != SIZE_MAX);
    if (!biz || thug == SIZE_MAX) return;

    // No manager stationed -> refuses.
    EXPECT(!w->sack_manager(biz->fine_col, biz->fine_row, g));

    // Station our manager (the wave-15 fixture shape: runner_gang +
    // runner_entity), give him a live order + a wage.
    all[thug].gang = g;
    all[thug].wage = 44;
    biz->runner_gang = static_cast<std::int8_t>(g);
    biz->runner_entity = static_cast<std::uint32_t>(thug) + 1;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Stand;
    w->orders().assign(thug, o);
    EXPECT(w->orders().queue(thug)->has_current());

    EXPECT(w->sack_manager(biz->fine_col, biz->fine_row, g));
    EXPECT_EQ(all[thug].gang, -1);                    // released to the streets
    EXPECT_EQ(static_cast<int>(all[thug].wage), 0);   // payroll stops
    EXPECT(!w->orders().queue(thug)->has_current());  // orders cancelled
    EXPECT_EQ(biz->runner_entity, 0u);                // post vacated
    EXPECT_EQ(static_cast<int>(biz->runner_gang), g); // gang keeps the shop

    // The boss is unsackable (the card-sack guard).
    std::size_t boss = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 31 && all[i].gang == g) {
            boss = i;
            break;
        }
    if (boss != SIZE_MAX) {
        biz->runner_entity = static_cast<std::uint32_t>(boss) + 1;
        EXPECT(!w->sack_manager(biz->fine_col, biz->fine_row, g));
        EXPECT_EQ(all[boss].gang, g);
        biz->runner_entity = 0;
    }
}
