// (wave 36): SETTLE-FIRST-TICK - 0x4CD2E0 runs each new cell's weekly once at
// the settle (case 2 0x6ED000 + 0x6EC580, case 3 0x6272B0 + 0x626DC0, case 6 0x52D330,
// case 7 0x55F270). "S43".
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

using goc::core::Cell;
using goc::core::CityGrid;

std::optional<goc::core::World> scene1() {
    std::ifstream f(std::filesystem::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t find_gangster(const goc::core::World& w) {
    const auto& all = w.entities().all();
    for (int tag : {29, 28})
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == tag && all[i].gang >= 0)
                return i;
    return SIZE_MAX;
}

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

// A block whose inner 3x3 is made nine fresh Lots held by gang g ('s rig).
std::size_t lot_block(goc::core::World& w, int g) {
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    for (std::uint32_t by = 1; by + 1 < grid.height(); ++by)
        for (std::uint32_t bx = 1; bx + 1 < grid.width(); ++bx) {
            bool ok = true;
            for (int sub = 0; sub < 25 && ok; ++sub) {
                const Cell& c = grid.cell_at_slot(by * grid.width() + bx, sub);
                const int a = sub % 5, b = sub / 5;
                const bool inner = a >= 1 && a <= 3 && b >= 1 && b <= 3;
                if (c.premises || c.runner_gang >= 0 || c.runner_entity != 0 ||
                    c.racket_gang >= 0)
                    ok = false;
                if (inner && (c.type < 1 || c.type > 9 || c.type == 2 || c.type == 4 ||
                              c.type == 5 || c.type == 6 || c.type == 7 || c.type == 8))
                    ok = false;
            }
            if (!ok) continue;
            const std::size_t blk = by * grid.width() + bx;
            for (int a = 1; a <= 3; ++a)
                for (int b = 1; b <= 3; ++b) {
                    Cell& c = grid.cell_at_slot(blk, 5 * b + a);
                    c.type = 1;
                    c.kind_code = 1;
                    c.cls = goc::core::CellClass::Lot;
                    c.master_col = 0xFFFF;
                    c.master_row = 0xFFFF;
                    c.biz_kind = 0x80;
                    c.closed_weeks = 0;
                    c.works_weeks = 0;
                    c.works_state = 0;
                    c.runner_gang = static_cast<std::int8_t>(g);
                }
            return blk;
        }
    return SIZE_MAX;
}

Cell& slot_of(goc::core::World& w, std::size_t blk, int col, int row) {
    return const_cast<CityGrid&>(*w.grid()).cell_at_slot(blk, 5 * row + col);
}

bool run_setup(goc::core::World& w, std::size_t thug, std::size_t blk, int col, int row,
               int mode, int kind, std::int32_t money) {
    Cell& c = slot_of(w, blk, col, row);
    const int g = w.entities().all()[thug].gang;
    const_cast<goc::core::GangDef&>(w.gangs()[static_cast<std::size_t>(g)]).cash = 100000;
    if (!park_near(w, thug, c.fine_col, c.fine_row)) return false;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SetUpBusiness;
    o.dest_col = c.fine_col;
    o.dest_row = c.fine_row;
    o.setup_mode = static_cast<std::uint8_t>(mode);
    o.bkind = static_cast<std::uint8_t>(kind);
    o.money = money;
    run_order(w, thug, o);
    return true;
}

const goc::core::GangLedger& ledger(const goc::core::World& w, int g) {
    return w.gangs()[static_cast<std::size_t>(g)].ledger;
}

// The works stanza's count and pool after one tick of `weeks` over `money`.
int weeks_after(int weeks) { return (weeks > 0 ? weeks : 1) - 1; }
std::uint32_t pool_after(std::uint32_t money, int weeks) {
    const int w = weeks > 0 ? weeks : 1;
    return w == 1 ? 0u : money - money / static_cast<std::uint32_t>(w);
}

}  // namespace

// ---- case 2: the premises weekly 0x6ED000 then the money tick 0x6EC580 ----------------

// 0x4CD2E0 @0x4CD3F6 / @0x4CD403: the new premises pays its first set-up installment
// (pool / count out of the treasury into the +0x508 lane), counts a week down, and its
// money tick pays the occupier (the builder) and moves the trend. The settle runs
// mid-week: the closed week's report rows stay as they were. Red at the base: the count
// stayed at Time and the pool at the order's money.
GOC_TEST(s43_illegal_settle_runs_the_premises_weekly_once) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    CityGrid& grid = const_cast<CityGrid&>(*w->grid());
    const auto& recs = w->econ_state()->illegal_records;
    Cell* lot = nullptr;
    int kind = -1;
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 1 || c.fine_col % 5 != 2 || c.fine_row % 5 != 2 || c.premises) continue;
        for (int k = 0; k < 10 && static_cast<std::size_t>(k) < recs.size() && !lot; ++k)
            if (recs[static_cast<std::size_t>(k)].setup_weeks > 1 &&
                c.land_value >= recs[static_cast<std::size_t>(k)].lv_min &&
                c.land_value <= recs[static_cast<std::size_t>(k)].lv_max) {
                lot = &c;
                kind = k;
            }
        if (lot) break;
    }
    EXPECT(lot != nullptr);
    if (!lot) return;
    lot->runner_gang = static_cast<std::int8_t>(g);
    const int weeks = recs[static_cast<std::size_t>(kind)].setup_weeks;
    const_cast<goc::core::GangDef&>(w->gangs()[static_cast<std::size_t>(g)]).cash = 100000;
    const std::int64_t paid0 = ledger(*w, g).setup_paid;
    const std::int64_t cash0 = 100000;
    const std::int32_t till0 = w->entities().all()[thug].till;
    const int premises0 = w->last_week().premises;
    EXPECT(park_near(*w, thug, lot->fine_col, lot->fine_row));
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SetUpBusiness;
    o.dest_col = lot->fine_col;
    o.dest_row = lot->fine_row;
    o.front_col = static_cast<std::uint16_t>(lot->fine_col - 1);
    o.front_row = lot->fine_row;
    o.setup_mode = 2;
    o.bkind = static_cast<std::uint8_t>(kind);
    o.money = 1234;
    run_order(*w, thug, o);
    EXPECT(lot->premises.has_value());
    if (!lot->premises) return;
    const std::uint32_t inst = 1234u / static_cast<std::uint32_t>(weeks);
    EXPECT_EQ(static_cast<int>(lot->premises->count), weeks - 1);
    EXPECT_EQ(static_cast<int>(lot->premises->status), 4);
    EXPECT_EQ(lot->premises->pool, 1234u - inst);
    EXPECT_EQ(ledger(*w, g).setup_paid - paid0, static_cast<std::int64_t>(inst));
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash,
              cash0 - static_cast<std::int64_t>(inst));
    // The money tick (0x6EC580, tag-28 arm): the occupier's till takes the profit.
    EXPECT_EQ(w->entities().all()[thug].till - till0,
              static_cast<std::int32_t>(lot->premises->profit));
    EXPECT_EQ(lot->premises->last_profit, lot->premises->profit);
    EXPECT_EQ(w->last_week().premises, premises0);
}

// ---- case 3: the business weekly 0x6272B0 then the money tick 0x626DC0 ----------------

// 0x4CD2E0 @0x4CD649 / @0x4CD65A: the built master's works stanza pays pool / count and
// counts down, then its money tick trades under works at the running cost (gang-run, no
// stationed runner: the treasury and the +0x4F0 lane). Red at the base: the master kept
// the full count and pool.
GOC_TEST(s43_legal_settle_runs_the_master_weekly_once) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    const std::size_t blk = lot_block(*w, g);
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    const int weeks = w->econ_state()->records[16].setup_time_factor;
    const std::int64_t paid0 = ledger(*w, g).setup_paid;
    const std::int64_t legal0 = ledger(*w, g).legal_income;
    const int biz0 = w->last_week().businesses;
    EXPECT(run_setup(*w, thug, blk, 2, 2, 3, 16, 900));   // Cafe, size 1
    const Cell& m = slot_of(*w, blk, 2, 2);
    EXPECT_EQ(static_cast<int>(m.type), 3);
    EXPECT_EQ(static_cast<int>(m.biz_kind), 16);
    EXPECT_EQ(static_cast<int>(m.works_weeks), weeks_after(weeks));
    EXPECT_EQ(m.works_pool, pool_after(900, weeks));
    const std::int64_t inst = 900 / (weeks > 0 ? weeks : 1);
    EXPECT_EQ(ledger(*w, g).setup_paid - paid0, inst);
    EXPECT(m.biz_profit < 0);
    EXPECT_EQ(ledger(*w, g).legal_income - legal0, static_cast<std::int64_t>(m.biz_profit));
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash,
              100000 - inst + static_cast<std::int64_t>(m.biz_profit));
    EXPECT_EQ(w->last_week().businesses, biz0);
}

// ---- case 6: the warehouse weekly 0x52D330 on the handed-back cell -----------------------

// 0x4CD2E0 @0x4CD6AC: only the (1, 1) cell the settle installs on runs its weekly - the
// first crate installment out of its pool; the other eight keep their full count. Red at
// the base: the (1, 1) cell kept the full count and pool.
GOC_TEST(s43_warehouse_settle_ticks_the_handed_back_cell) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    const std::size_t blk = lot_block(*w, g);
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    const std::size_t g4s = w->econ_state()->group_starts[4];
    const int weeks = w->econ_state()->records[g4s].setup_time_factor;
    const std::int64_t paid0 = ledger(*w, g).setup_paid;
    EXPECT(run_setup(*w, thug, blk, 2, 3, 6, 0, 900));
    const Cell& an = slot_of(*w, blk, 1, 1);
    EXPECT_EQ(static_cast<int>(an.type), 6);
    EXPECT_EQ(static_cast<int>(an.works_weeks), weeks_after(weeks));
    EXPECT_EQ(an.works_pool, pool_after(900, weeks));
    EXPECT_EQ(ledger(*w, g).setup_paid - paid0,
              static_cast<std::int64_t>(900 / (weeks > 0 ? weeks : 1)));
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 2, 2).works_weeks), weeks > 0 ? weeks : 1);
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 3, 3).works_weeks), weeks > 0 ? weeks : 1);
}

// ---- case 7: the charity weekly 0x55F270 -------------------------------------------------

// 0x4CD2E0 @0x4CD6F8: under its works count the charity pays the first installment (no
// running cost: 0x55F270 charges vt+0x108 only on its count-0 arm). Red at the base: the
// cell kept the full count and pool.
GOC_TEST(s43_charity_settle_pays_its_first_installment) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = w->entities().all()[thug].gang;
    const std::size_t blk = lot_block(*w, g);
    EXPECT(blk != SIZE_MAX);
    if (blk == SIZE_MAX) return;
    const std::size_t row = w->econ_state()->group_starts[5] + 1;
    const int weeks = w->econ_state()->records[row].setup_time_factor;
    const std::int64_t paid0 = ledger(*w, g).setup_paid;
    const std::int64_t legal0 = ledger(*w, g).legal_income;
    EXPECT(run_setup(*w, thug, blk, 1, 1, 7, 1, 900));
    const Cell& c = slot_of(*w, blk, 1, 1);
    EXPECT_EQ(static_cast<int>(c.type), 7);
    EXPECT_EQ(static_cast<int>(c.works_weeks), weeks_after(weeks));
    EXPECT_EQ(c.works_pool, pool_after(900, weeks));
    const std::int64_t inst = 900 / (weeks > 0 ? weeks : 1);
    EXPECT_EQ(ledger(*w, g).setup_paid - paid0, inst);
    EXPECT_EQ(ledger(*w, g).legal_income, legal0);
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, 100000 - inst);
}

// ---- the charity weekly 0x55F270's cost arm ----------------------------------------------

// 0x55F270: under a works count (vt+0xC0 != 0) the gang-run charity runs the works stanza
// and nothing else; `+0x514 += vt+0x108` (the running cost) is its count-0 arm only. Red at
// the base: the recode charged the cost every week, works or not.
GOC_TEST(s43_charity_weekly_charges_its_cost_only_with_no_works_count) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& grid = const_cast<CityGrid&>(*w->grid());
    Cell* ch = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 7 || c.master_col != 0xFFFF) continue;
        const int sub = grid.charity_subkind(c.fine_col, c.fine_row);
        if (w->economy()->charity_weekly_cost(sub, c.land_value) > 0) {
            ch = &c;
            break;
        }
    }
    EXPECT(ch != nullptr);
    if (!ch) return;
    const int g = 1;
    ch->runner_gang = static_cast<std::int8_t>(g);
    const int cost =
        w->economy()->charity_weekly_cost(grid.charity_subkind(ch->fine_col, ch->fine_row),
                                          ch->land_value);
    w->debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    const std::int64_t legal0 = ledger(*w, g).legal_income;
    ch->works_weeks = 3;
    ch->works_state = 4;
    w->debug_run_charity_weekly(*ch);
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, 50000);
    EXPECT_EQ(ledger(*w, g).legal_income, legal0);
    ch->works_weeks = 0;
    ch->works_state = 0;
    w->debug_run_charity_weekly(*ch);
    EXPECT_EQ(w->gangs()[static_cast<std::size_t>(g)].cash, 50000 - cost);
    EXPECT_EQ(ledger(*w, g).legal_income, legal0 - cost);
}

// ---- 0x6EC740 / 0x6EC640: one production step per weekly call ---------------------------

// 0x6ED000's tail calls the press (0x6EC740, type 2) or the still (0x6EC640, type 8) once;
// each has that one caller, and 0x6ED000 is the weekly vt+0x18 of the 0x557A40 block walk.
// One weekly tick adds one step: still 10000 * s / 252 + 8000, press (1000 * s / 252 + 800)
// >> 1, s = 2 with no tag-28 front. Red at the base: the recode ran 7 "daily" steps.
GOC_TEST(s43_premises_production_is_one_step_a_week) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& grid = const_cast<CityGrid&>(*w->grid());
    Cell* c = nullptr;
    for (Cell& x : grid.cells_mutable())
        if (x.is_business() && x.master_col == 0xFFFF && !x.premises && x.runner_gang < 0 &&
            x.runner_entity == 0) {
            c = &x;
            break;
        }
    EXPECT(c != nullptr);
    if (!c) return;
    for (int t : {8, 2}) {
        goc::core::CellPremises pr;
        pr.ill_type = static_cast<std::uint8_t>(t);
        pr.status = 0;
        pr.count = 0;
        pr.owner_gang = -1;
        pr.size = 100;
        c->premises = pr;
        c->order_flags = static_cast<decltype(c->order_flags)>(c->order_flags | 0x100);
        w->debug_run_premises_cell(*c);
        const int cap = w->econ_state()->illegal_records[static_cast<std::size_t>(t)].capacity;
        if (t == 8) {
            const int step = 10000 * 2 / 252 + 8000;
            EXPECT_EQ(static_cast<int>(c->premises->liquor), std::min(step, 1000 * cap));
        } else {
            const int step = (1000 * 2 / 252 + 800) >> 1;
            EXPECT_EQ(static_cast<int>(c->premises->cfeit), std::min(step, 5 * 20 * cap));
        }
    }
    c->premises.reset();
}

// ---- FLAG-100: the cell's 11-bit order flag word ---------------------------------------

namespace {

using FlagWord = decltype(Cell{}.order_flags);
FlagWord fw(unsigned v) { return static_cast<FlagWord>(v); }
unsigned fl(const Cell& c) { return static_cast<unsigned>(c.order_flags); }

Cell* civilian_master(goc::core::World& w) {
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    for (Cell& c : grid.cells_mutable())
        if (c.is_business() && c.master_col == 0xFFFF && !c.premises && c.runner_gang < 0 &&
            c.runner_entity == 0 && c.works_weeks == 0 && c.biz_kind < 0x80)
            return &c;
    return nullptr;
}

}  // namespace

// The word is +0x38 bits 3..13 (vt+0x88 0x5275A0 `(this[14] >> 3) & 0x7FF`), and the cell
// pack carries it at bytes 6..7 (0x5243B0). Scene1's stock business masters load with the
// operational bit 0x100. Red at the base: the recode read no flag word (all 0).
GOC_TEST(s43_flag_word_loads_from_the_cell_pack) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    int masters = 0, op = 0, win = 0, other = 0;
    for (const Cell& c : w->grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF) continue;
        ++masters;
        if (fl(c) & 0x100) ++op;
        if (fl(c) & 0x40) ++win;
        if (fl(c) & ~0x140u) ++other;
    }
    int prem = 0, prem_op = 0;
    for (const Cell& c : w->grid()->cells())
        if (c.premises) {
            ++prem;
            if (fl(c) & 0x100) ++prem_op;
        }
    std::printf("  business masters %d: 0x100 %d, 0x40 %d, other bits %d; premises %d: 0x100 %d\n",
                masters, op, win, other, prem, prem_op);
    EXPECT(masters > 0);
    EXPECT_EQ(op, masters);
    EXPECT_EQ(prem_op, prem);
}

// 0x663A00 (rollover L760) keeps `flags & 0x1C0` on every type 1..10 cell. Red at the base:
// the recode cleared the whole word.
GOC_TEST(s43_flag_rollover_keeps_the_0x1C0_bits) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* c = civilian_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    w->debug_run_ticks(1);
    c->order_flags = fw(0x7FF);
    w->debug_set_week(w->week() + 1);
    w->debug_run_ticks(1);
    EXPECT_EQ(fl(*c), 0x1C0u);
}

// Every vt+0x84 damage twin (0x627F90 business, 0x6EE290 premises, 0x6FD9D0 municipal)
// writes `flags & 0xFEFF | 0x40`. Red at the base: the word was not touched.
GOC_TEST(s43_damage_twin_clears_the_operational_bit) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* c = civilian_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    c->order_flags = fw(0x100);
    goc::core::FireContext ctx;
    ctx.grid = const_cast<CityGrid*>(w->grid());
    ctx.entities = &const_cast<goc::core::EntityStore&>(w->entities());
    ctx.econ = const_cast<goc::data::EconState*>(w->econ_state());
    ctx.economy = w->economy();
    goc::core::Msvc1998Rng rng(7);
    w->fire().cell_violence_event(ctx, c->fine_col, c->fine_row, /*molotov*/ 2, 0, rng);
    EXPECT(c->works_weeks > 0);
    EXPECT_EQ(fl(*c) & 0x100u, 0u);
    EXPECT_EQ(fl(*c) & 0x40u, 0x40u);
}

// The works stanza's count 0 sets 0x100 on the gang branch (0x6272B0, a tag-28 / 30
// occupier); the base weekly 0x527640 (a civilian keeper) counts down and sets nothing.
// Red at the base: neither set it.
GOC_TEST(s43_works_completion_sets_the_bit_on_the_gang_branch) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& grid = const_cast<CityGrid&>(*w->grid());
    Cell* civ = civilian_master(*w);
    EXPECT(civ != nullptr);
    if (!civ) return;
    Cell* run = nullptr;
    for (Cell& c : grid.cells_mutable())
        if (&c != civ && c.is_business() && c.master_col == 0xFFFF && !c.premises &&
            c.works_weeks == 0) {
            run = &c;
            break;
        }
    EXPECT(run != nullptr);
    if (!run) return;
    run->runner_gang = 1;
    for (Cell* c : {civ, run}) {
        c->order_flags = fw(0);
        c->works_weeks = 1;
        c->works_state = 1;
    }
    std::vector<goc::core::GangDef> gs = w->gangs();
    goc::core::weekly_works_pass(grid, gs, nullptr);
    EXPECT_EQ(static_cast<int>(run->works_weeks), 0);
    EXPECT_EQ(fl(*run) & 0x100u, 0x100u);
    EXPECT_EQ(static_cast<int>(civ->works_weeks), 0);
    EXPECT_EQ(fl(*civ) & 0x100u, 0u);
}

// 0x6ED000 without the operational bit: production 0x6EC740 / 0x6EC640 makes nothing
// (`state == 0 && flags & 0x100`), and the flag step sets the window bit 0x40; with it,
// the still produces and 0x40 clears. Red at the base: the still produced on status 0
// alone and the word had no step.
GOC_TEST(s43_premises_tick_reads_the_operational_bit) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* c = civilian_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    goc::core::CellPremises pr;
    pr.ill_type = 8;
    pr.status = 0;
    pr.count = 0;
    pr.owner_gang = -1;
    pr.size = 100;
    c->premises = pr;
    c->order_flags = fw(0);
    w->debug_run_premises_cell(*c);
    EXPECT_EQ(static_cast<int>(c->premises->liquor), 0);
    EXPECT_EQ(fl(*c) & 0x40u, 0x40u);
    c->order_flags = fw(0x140);
    w->debug_run_premises_cell(*c);
    EXPECT(c->premises->liquor > 0);
    EXPECT_EQ(fl(*c) & 0x40u, 0u);
    c->premises.reset();
}

// GOCS v86: the word's high bits (0x100 / 0x200 / 0x400) ride their own tail beside the
// v40 tail's low byte. Red at the base: the save kept the low byte only.
GOC_TEST(s43_save_keeps_the_whole_flag_word) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    Cell* c = civilian_master(*w);
    EXPECT(c != nullptr);
    if (!c) return;
    const std::size_t ci = w->grid()->cell_index_of(*c);
    c->order_flags = fw(0x340);
    const std::string path =
        (std::filesystem::temp_directory_path() / "s43_v86.gocs").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(fl(w2->grid()->cells()[ci]), 0x340u);
    std::filesystem::remove(path);
}
