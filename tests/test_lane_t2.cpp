// (wave 44): TASK3-CANDIDATES.
//
// Task 3 Buy Legal 0x6958E0 (069/006958E0.txt, asm tail @0x695B10..@0x695B67), planted only
// by task 32 FBI (0x4B1D50 L22-28):
//  - 0x68FDD0: the gang runs more than half of its turf's type-3 cells -> 0;
//  - 0x68FAD0: no frontier cell -> child 14 {+8 = 4}, run at once, adopted on 1 or 2;
//  - 0x68FF20: every turf block's blocks within +-2 (block column / row 0 never, each block
//    once), their cells column 1..3, row 0..3, parts included: GetType 3 that no gang runs,
//    then the full 0x609F40 on the cell's own point (its draw);
//  - the list sorted by 0x4FA550 with 0x6906B0 -> 0x6906E0 on the cells' kinds;
//  - the first cell whose vt+0xE0(g) (0x626CA0 on the master) is under the budget +0x518 is
//    bought: ORDER 6 at its point and 2, or with the child +0x44 = 1 and 1 (no order).
// The recode's staged pick (the first unrun business master on turf in grid order, at
// 500 + till) bought only on turf.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool t2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool t2_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

std::size_t t2_first_ai_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

const Cell* t2_master(const CityGrid& grid, const Cell& c) {
    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return grid.at(c.master_col, c.master_row);
}

// GetType 3 as task 3 reads it: the master's type, a premises front read as type 2.
bool t2_type3(const CityGrid& grid, const Cell& c) {
    const Cell* m = t2_master(grid, c);
    return m && m->type == 3 && !m->premises;
}

bool t2_run_by_any(const CityGrid& grid, const Cell& c) {
    const Cell* m = t2_master(grid, c);
    return m && m->kind_code >= 1 && m->kind_code <= 10 && m->runner_gang >= 0 &&
           m->runner_gang <= 3;
}

// The gang's turf reduced to the one block (bx, by).
void t2_claim_only(CityGrid& grid, std::size_t g, std::uint32_t bx, std::uint32_t by) {
    for (std::uint32_t y = 0; y < grid.height(); ++y)
        for (std::uint32_t x = 0; x < grid.width(); ++x)
            if (auto* cl = grid.block_claims_mutable(x, y)) (*cl)[g] = 0;
    if (auto* cl = grid.block_claims_mutable(bx, by)) (*cl)[g] = 1;
}

int t2_type3_inner(const CityGrid& grid, std::uint32_t bx, std::uint32_t by) {
    int n = 0;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            const Cell* c = grid.at(bx * 5 + col, by * 5 + row);
            if (c && t2_type3(grid, *c)) ++n;
        }
    return n;
}

}  // namespace

// 0x68FDD0 (068/0068FDD0.txt): over the turf blocks' inner 3x3, `total >> 1 < run` with
// total the GetType-3 cells and run those vt+0x58(g) runs (a part forwarded to its master).
GOC_TEST(t2_task3_gate_counts_the_turfs_type3_cells) {
    if (!t2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t2_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = t2_first_ai_gang(w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    // A block with at least two type-3 inner masters.
    std::uint32_t bx = 0, by = 0;
    std::vector<Cell*> shops;
    for (std::uint32_t y = 1; y < grid->height() && shops.size() < 2; ++y)
        for (std::uint32_t x = 1; x < grid->width() && shops.size() < 2; ++x) {
            shops.clear();
            for (std::uint32_t col = 1; col <= 3; ++col)
                for (std::uint32_t row = 1; row <= 3; ++row) {
                    Cell* c = grid->at_mutable(x * 5 + col, y * 5 + row);
                    if (c && t2_type3(*grid, *c) && c->master_col == 0xFFFF &&
                        c->kind_code >= 1 && c->kind_code <= 10)
                        shops.push_back(c);
                }
            if (shops.size() >= 2) {
                bx = x;
                by = y;
            }
        }
    EXPECT(shops.size() >= 2);
    if (shops.size() < 2) return;
    t2_claim_only(*grid, g, bx, by);
    const int total = t2_type3_inner(*grid, bx, by);
    for (Cell* c : shops) c->runner_gang = -1;
    std::printf("  block (%u,%u): %d type-3 inner cells, %zu masters\n", bx, by, total,
                shops.size());
    EXPECT(!w.debug_buy_legal_gate(g));
    // Every type-3 master of the block run by g.
    for (Cell* c : shops) c->runner_gang = static_cast<std::int8_t>(g);
    int run = 0;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            const Cell* c = grid->at(bx * 5 + col, by * 5 + row);
            const Cell* m = c ? t2_master(*grid, *c) : nullptr;
            if (m && t2_type3(*grid, *c) && m->runner_gang == static_cast<int>(g)) ++run;
        }
    std::printf("  run %d of %d\n", run, total);
    EXPECT(run > 0);
    EXPECT_EQ(w.debug_buy_legal_gate(g), (total >> 1) < run);
    // A rival running them: the gang passes again.
    for (Cell* c : shops) c->runner_gang = static_cast<std::int8_t>((g + 1) & 3);
    EXPECT(!w.debug_buy_legal_gate(g));
}

// 0x68FF20 (068/0068FF20.txt) / 0x68FAD0: the scan's blocks and cells. One turf block: every
// candidate lies in a block within +-2 of it with block column and row above 0, in column 1..3
// and row 0..3, is GetType 3 and run by no gang; the list runs in scan order (block x, block
// y, column, row), each cell once; the frontier test finds a cell exactly when the list has
// one. The candidate is the cell visited, so a part can be one (the old pick took masters).
GOC_TEST(t2_task3_candidates_walk_retails_blocks_and_cells) {
    if (!t2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t2_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = t2_first_ai_gang(w);
    if (g == SIZE_MAX) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    int parts = 0, checked = 0, off_turf = 0;
    for (const std::uint32_t bx : {1u, 6u, 12u})
        for (const std::uint32_t by : {1u, 7u}) {
            if (bx >= grid->width() || by >= grid->height()) continue;
            t2_claim_only(*grid, g, bx, by);
            goc::core::DefaultRng r1(77u), r2(77u);
            const bool any = w.debug_buy_legal_frontier(g, r1);
            const auto list = w.debug_buy_legal_candidates(g, r2, false);
            EXPECT_EQ(any, !list.empty());
            std::uint32_t last_key = 0;
            for (std::size_t i = 0; i < list.size(); ++i) {
                const std::uint32_t col = list[i] & 0xFFFF, row = list[i] >> 16;
                const int cbx = static_cast<int>(col / 5), cby = static_cast<int>(row / 5);
                EXPECT(std::abs(cbx - static_cast<int>(bx)) <= 2);
                EXPECT(std::abs(cby - static_cast<int>(by)) <= 2);
                EXPECT(cbx > 0 && cby > 0);
                EXPECT(col % 5 >= 1 && col % 5 <= 3);
                EXPECT(row % 5 <= 3);
                const Cell* c = grid->at(col, row);
                EXPECT(c != nullptr);
                if (!c) continue;
                EXPECT(t2_type3(*grid, *c));
                EXPECT(!t2_run_by_any(*grid, *c));
                if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) ++parts;
                if (cbx != static_cast<int>(bx) || cby != static_cast<int>(by)) ++off_turf;
                const std::uint32_t key = (static_cast<std::uint32_t>(cbx) << 24) |
                                          (static_cast<std::uint32_t>(cby) << 16) |
                                          ((col % 5) << 8) | (row % 5);
                if (i > 0) EXPECT(key > last_key);
                last_key = key;
                ++checked;
            }
            std::printf("  turf (%u,%u): frontier %d, %zu candidates\n", bx, by, any ? 1 : 0,
                        list.size());
        }
    std::printf("  %d candidates checked, %d parts, %d off the turf block\n", checked, parts,
                off_turf);
    EXPECT(checked > 0);
    EXPECT(parts > 0);
    EXPECT(off_turf > 0);
}

// 0x6906E0 (069/006906E0.txt), the sort key on two legal kinds: kind 0x8B first; then supply
// short of capacity (record +0x58 / +0x64 >= 1.0, a supply of 0 short); then a kind with a
// non-zero Business Suspicion byte; then the higher profit group (less the gang's profile
// byte +0x4B5 where it owns one), e first on a tie. It never returns 0.
GOC_TEST(t2_task3_sort_key_reads_supply_cover_and_group) {
    if (!t2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t2_load(w, "Scene1"));
    if (!w.grid() || !w.econ_state()) return;
    w.set_suspicion_table(suspicion_table_for_tests());
    const std::size_t g = t2_first_ai_gang(w);
    if (g == SIZE_MAX) return;
    auto& recs = const_cast<goc::data::EconState*>(w.econ_state())->records;
    EXPECT(recs.size() > 0x8B);
    if (recs.size() <= 0x8B) return;
    const auto* sus = suspicion_table_for_tests();
    const auto hosts = [&](int k) {
        if (!sus) return true;
        for (std::size_t i = 0; i < 15; ++i)
            if (sus->at(static_cast<std::size_t>(k), i) != 0) return true;
        return false;
    };
    // Two kinds that host some illegal kind, neither 0x8B, and one that hosts none.
    int a = -1, b = -1, none = -1;
    for (int k = 0; k < static_cast<int>(recs.size()) && k < 150; ++k) {
        if (k == 0x8B) continue;
        if (hosts(k)) {
            if (a < 0) a = k;
            else if (b < 0) b = k;
        } else if (none < 0) {
            none = k;
        }
    }
    std::printf("  kinds a %d, b %d, none %d\n", a, b, none);
    EXPECT(a >= 0 && b >= 0);
    if (a < 0 || b < 0) return;
    const auto save_a = recs[static_cast<std::size_t>(a)];
    const auto save_b = recs[static_cast<std::size_t>(b)];
    auto& ra = recs[static_cast<std::size_t>(a)];
    auto& rb = recs[static_cast<std::size_t>(b)];
    ra.owned_per_gang = {};
    rb.owned_per_gang = {};
    // Short supply first: a short, b not -> -1 (b after a); swapped -> 1.
    ra.city_capacity = 100;
    ra.number_present = 64;
    rb.city_capacity = 50;
    rb.number_present = 64;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), -1);
    EXPECT_EQ(w.debug_legal_kind_cmp(g, b, a), 1);
    // A supply of 0 reads short (the x87 quotient is +inf or NaN).
    rb.number_present = 0;
    rb.city_capacity = 0;
    ra.city_capacity = 10;
    ra.number_present = 64;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), 1);
    // Both short: the higher profit group first, e first on a tie.
    rb.city_capacity = 100;
    rb.number_present = 64;
    ra.city_capacity = 100;
    ra.number_present = 64;
    ra.profit_group = 30;
    rb.profit_group = 36;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), 1);
    EXPECT_EQ(w.debug_legal_kind_cmp(g, b, a), -1);
    rb.profit_group = 30;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), 1);
    EXPECT_EQ(w.debug_legal_kind_cmp(g, b, a), 1);
    // The gang owning one of b: b's group less the profile byte +0x4B5.
    auto& gd = const_cast<std::vector<goc::core::GangDef>&>(w.gangs())[g];
    const auto save_p1 = gd.profile[1];
    gd.profile[1] = 5;
    rb.profit_group = 33;
    rb.owned_per_gang[g & 3] = 1;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), -1);   // 33 - 5 < 30
    rb.owned_per_gang[g & 3] = 0;
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, b), 1);    // 33 >= 30
    gd.profile[1] = save_p1;
    // A kind that hosts no illegal kind goes after one that does (same supply).
    if (none >= 0) {
        auto& rn = recs[static_cast<std::size_t>(none)];
        const auto save_n = rn;
        rn.city_capacity = 100;
        rn.number_present = 64;
        rn.profit_group = 40;
        EXPECT_EQ(w.debug_legal_kind_cmp(g, a, none), -1);
        EXPECT_EQ(w.debug_legal_kind_cmp(g, none, a), 1);
        rn = save_n;
    }
    // Kind 0x8B first, whatever the rest.
    EXPECT_EQ(w.debug_legal_kind_cmp(g, 0x8B, a), -1);
    EXPECT_EQ(w.debug_legal_kind_cmp(g, a, 0x8B), 1);
    ra = save_a;
    rb = save_b;
}

// vt+0xE0(g) on a type-3 cell (0x626CA0 on the master, a part forwarding it, 0x6B77C0): 6 / 5
// of the 0x627DE0 asset value, the value itself on a vacant cell, the block's empty-land quote
// 0x527530 in works state 3.
GOC_TEST(t2_task3_price_is_the_masters_vt_e0) {
    if (!t2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t2_load(w, "Scene1"));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* part = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.master_col != 0xFFFF && t2_type3(*grid, c)) {
            part = &c;
            break;
        }
    EXPECT(part != nullptr);
    if (!part) return;
    Cell* m = grid->at_mutable(part->master_col, part->master_row);
    EXPECT(m != nullptr);
    if (!m) return;
    m->vacant = false;
    m->works_state = 0;
    const std::int64_t q = w.sale_value_at(m->fine_col, m->fine_row);
    std::printf("  master (%u,%u) value %lld, part (%u,%u)\n", m->fine_col, m->fine_row,
                static_cast<long long>(q), part->fine_col, part->fine_row);
    EXPECT(q > 0);
    EXPECT_EQ(w.debug_legal_price(m->fine_col, m->fine_row), 6 * q / 5);
    EXPECT_EQ(w.debug_legal_price(part->fine_col, part->fine_row), 6 * q / 5);
    m->vacant = true;
    EXPECT_EQ(w.debug_legal_price(part->fine_col, part->fine_row), q);
    m->vacant = false;
    m->works_state = 3;
    const std::int64_t land =
        w.economy() ? w.economy()->quote_empty_land(m->land_value) : -1;
    EXPECT_EQ(w.debug_legal_price(part->fine_col, part->fine_row), land);
}

// The handler: a gang whose one turf block holds no type-3 cell passes the gate (0 >> 1 < 0
// fails), the frontier finds a cell in a block within +-2, and task 3 plants its ORDER 6 there
// (0x6958E0 @0x695B17). The old staged pick bought only on turf: no order at all.
GOC_TEST(t2_task3_buys_a_frontier_shop_off_the_turf) {
    if (!t2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(t2_load(w, "Scene1"));
    if (!w.grid()) return;
    const std::size_t g = t2_first_ai_gang(w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    // A block with no type-3 inner cell and unrun type-3 cells within +-2 blocks.
    std::uint32_t tbx = 0, tby = 0;
    bool found = false;
    for (std::uint32_t y = 2; y + 2 < grid->height() && !found; ++y)
        for (std::uint32_t x = 2; x + 2 < grid->width() && !found; ++x) {
            if (t2_type3_inner(*grid, x, y) != 0) continue;
            int near = 0;
            for (std::uint32_t yy = y - 2; yy <= y + 2; ++yy)
                for (std::uint32_t xx = x - 2; xx <= x + 2; ++xx)
                    for (std::uint32_t col = 1; col <= 3; ++col)
                        for (std::uint32_t row = 0; row <= 3; ++row) {
                            const Cell* c = grid->at(xx * 5 + col, yy * 5 + row);
                            if (c && t2_type3(*grid, *c) && !t2_run_by_any(*grid, *c)) ++near;
                        }
            if (near >= 4) {
                tbx = x;
                tby = y;
                found = true;
            }
        }
    EXPECT(found);
    if (!found) return;
    t2_claim_only(*grid, g, tbx, tby);
    for (std::size_t k = 0; k < 4; ++k) w.justice().fbi().pressure[k] = 0;
    w.justice().fbi().pressure[g] = 40;
    auto& gd = const_cast<std::vector<goc::core::GangDef>&>(w.gangs())[g];
    gd.profile[2] = 0;   // GainMoney's row 0: task 6's shop buy is not first
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    if (gd.accountant_index1 == 0 || !all[gd.accountant_index1 - 1].alive)
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive &&
                all[i].gang == static_cast<int>(g)) {
                gd.accountant_index1 = static_cast<std::uint32_t>(i) + 1;
                break;
            }
    w.debug_set_gang_cash(g, 200000);
    w.debug_set_gang_budget(g, 200000);
    w.debug_run_gang_ai();
    int buys = 0, off_turf = 0, in_reach = 0;
    for (const auto& n : w.debug_ai_week_plants(g)) {
        if (n.task != 3 || n.order.kind != OrderKind::BuyPremises) continue;
        ++buys;
        const int bx = n.order.dest_col / 5, by = n.order.dest_row / 5;
        if (bx != static_cast<int>(tbx) || by != static_cast<int>(tby)) ++off_turf;
        if (std::abs(bx - static_cast<int>(tbx)) <= 2 &&
            std::abs(by - static_cast<int>(tby)) <= 2)
            ++in_reach;
        const Cell* c = grid->at(n.order.dest_col, n.order.dest_row);
        EXPECT(c && t2_type3(*grid, *c));
        std::printf("  task 3 buys (%u,%u), turf block (%u,%u)\n", n.order.dest_col,
                    n.order.dest_row, tbx, tby);
    }
    std::printf("  task 3 Buy orders: %d\n", buys);
    EXPECT_EQ(buys, 1);
    EXPECT_EQ(off_turf, buys);
    EXPECT_EQ(in_reach, buys);
}
