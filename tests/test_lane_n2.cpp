// (wave 42, 2026-11-23): HUMAN-BUY-SETTLE - the human's Buy settles at the rollover, after
// the human men's weekly order delete; EXPLORE-DRAW - case 0xC's 0x609CF0 draw.
#include <algorithm>
#include <cstddef>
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
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

bool n2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Loaded in place: the order system keeps references into its World.
bool n2_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

// The opening planning runs first, as in the Z1 pins.
void n2_open(World& w) { w.advance(0.002); }

std::vector<Entity>& n2_store(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

int n2_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// A live, on-map man of the human gang with the given tag (and a wage, when asked).
std::size_t n2_human_man(const World& w, int tag, bool wage) {
    const int g = n2_human(w);
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang == g && all[i].raw_tag == tag && (!wage || all[i].wage > 0) &&
            !all[i].aboard && !all[i].arrested && !all[i].custody)
            return i;
    return SIZE_MAX;
}

bool n2_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = n2_store(w);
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

// The gang's free cars taken, so the buyer walks the one cell (the 0x4BFE00 gate).
void n2_no_cars(World& w, int g) {
    for (auto& v : n2_store(w))
        if (v.kind == EntityKind::Vehicle && v.raw_tag == 13 && v.gang == g && v.driver_index1 == 0)
            v.driver_index1 = 1;
}

// The human's Buy card: a booked order with no auto-issued bit and the quote's price.
Order n2_human_buy(const Cell& c) {
    Order buy;
    buy.kind = OrderKind::BuyPremises;
    buy.dest_col = c.fine_col;
    buy.dest_row = c.fine_row;
    buy.money = 0;   // settle_buy quotes the price (0x5271C0 / the 500 floor)
    return buy;
}

// One rollover at a short week (the settle sits in the head weeklies' report walk).
void n2_roll(World& w) {
    w.set_ticks_per_week(200);
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
}

// Counts the draws; the stream itself is a DefaultRng.
class N2CountRng final : public goc::core::IRng {
public:
    std::uint32_t next_u32() override {
        ++draws;
        return base_.next_u32();
    }
    void seed(std::uint32_t s) override { base_.seed(s); }
    int draws = 0;

private:
    goc::core::DefaultRng base_{12345u};
};

}  // namespace

// HUMAN-BUY-SETTLE (occupied shop): 0x4CC470 has no AI test. Its phase 3 on a keeper's shop no
// gang holds plays the local gang's bark 15 and posts the buyer (+0x150 |= 1, @0x4CC7D2), sets
// phase 4 and the done bit, and its done branch stands him on 0x565C30(1, 0) with the order
// alive (@0x4CC8A4). The settle 0x4CC8F0 comes at the rollover from his own report (0x4C7DE0
// case 6, @0x4C7EDB, in his lieutenant's 0x49B700 walk; C24.4 saw g0's 0x48E140 run). Red
// before N2: the recode settled the human's Buy on arrival (the shop was his gang's at once).
GOC_TEST(n2_human_buyer_stands_posted_until_the_rollover) {
    if (!n2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(n2_load(w));
    n2_open(w);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    const int g = n2_human(w);
    EXPECT(g >= 0);
    const std::size_t man = n2_human_man(w, 29, true);
    EXPECT(man != SIZE_MAX);
    if (g < 0 || man == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.occupied == 0 || c.vacant || c.premises) continue;
        if (c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0) continue;
        if (goc::core::buy_target_class(*grid, c.fine_col, c.fine_row) !=
            goc::core::BuyTarget::Business)
            continue;
        if (!n2_park_near(w, man, c.fine_col, c.fine_row)) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    n2_no_cars(w, g);
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    w.orders().clear(man);
    w.orders().assign(man, n2_human_buy(*shop));
    int t = 0;
    for (; t < 4000; ++t) {
        const Order* cur = w.orders().queue(man)->current();
        if (!cur || cur->phase() == 4 || shop->runner_gang >= 0) break;
        w.debug_run_ticks(1);
    }
    const Order* cur = w.orders().queue(man)->current();
    std::printf("  g%d buyer %zu at (%u,%u) after %d ticks: order %s phase %d, host %d\n", g, man,
                shop->fine_col, shop->fine_row, t, cur ? "alive" : "gone",
                cur ? static_cast<int>(cur->phase()) : -1, shop->runner_gang);
    EXPECT(cur != nullptr);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);   // not settled on arrival
    if (!cur) return;
    EXPECT(cur->kind == OrderKind::BuyPremises);
    EXPECT_EQ(static_cast<int>(cur->phase()), 4);
    const auto& e = w.entities().all()[man];
    const std::uint16_t c0 = e.fine_col, r0 = e.fine_row;
    const std::int64_t cash0 = w.gangs()[static_cast<std::size_t>(g)].cash;
    for (int k = 0; k < 1000; ++k) w.debug_run_ticks(1);
    EXPECT(w.orders().queue(man)->has_current());
    EXPECT_EQ(e.fine_col, c0);
    EXPECT_EQ(e.fine_row, r0);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
    EXPECT(w.gangs()[static_cast<std::size_t>(g)].cash >= cash0);   // nothing paid yet
    // The rollover's report settles it: the shop is the human's, run by the buyer.
    n2_roll(w);
    std::printf("  after the rollover: host %d runner %u, order %s\n", shop->runner_gang,
                shop->runner_entity, w.orders().queue(man)->has_current() ? "alive" : "gone");
    EXPECT_EQ(static_cast<int>(shop->runner_gang), g);
    EXPECT_EQ(shop->runner_entity, static_cast<std::uint32_t>(man) + 1);
}

// HUMAN-BUY-SETTLE (vacant site): on a Lot the exec plants Stop(0, 500) (@0x4CC7DD); when it
// ends, the done path 0x4C5D70 puts the order's record on the lieutenant's +0x258 book
// (0x495770), which 0x49B700 case 6 (@0x49B8B5) settles at the rollover. No gang test on the
// path. Red before N2: the human's Lot was his on arrival.
GOC_TEST(n2_human_lot_buy_waits_on_the_book_until_the_rollover) {
    if (!n2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(n2_load(w));
    n2_open(w);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    const int g = n2_human(w);
    const std::size_t man = n2_human_man(w, 29, true);
    EXPECT(g >= 0 && man != SIZE_MAX);
    if (g < 0 || man == SIZE_MAX) return;
    Cell* lot = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.type != 1) continue;
        if (c.runner_gang >= 0 || c.premises) continue;
        if (goc::core::buy_target_class(*grid, c.fine_col, c.fine_row) !=
            goc::core::BuyTarget::Lot)
            continue;
        if (!n2_park_near(w, man, c.fine_col, c.fine_row)) continue;
        lot = &c;
        break;
    }
    EXPECT(lot != nullptr);
    if (!lot) return;
    // VACANT-B (2): 0x4CC470 phase 1 runs 0x609F40 on the Lot (@0x4CC574-@0x4CC587).
    // Every Scene1 Lot is a block centre with no door of its own (0x60DB50 fails: its four
    // neighbours are ring buildings), so the Lot arm (L55-L91) takes it only through an
    // inner-ring cell with a door that the gang runs (vt+0x58) or protects (vt+0x60); with
    // none it returns 0 and the order ends with no stand. The gang protects the ring
    // building: the racket word (+0x30) sits on its master (a part forwards vt+0x58 /
    // vt+0x60 to +0x6C: 0x6B7AB0 / 0x6B7AD0).
    Cell* held = nullptr;
    for (int v = 1; v < 4 && !held; ++v)
        for (int i = 1; i < 4 && !held; ++i) {
            if (v == 2 && i == 2) continue;
            Cell* rc = grid->at_mutable(
                static_cast<std::uint32_t>(lot->fine_col / 5 * 5 + i),
                static_cast<std::uint32_t>(lot->fine_row / 5 * 5 + v));
            if (rc && rc->master_col == 0xFFFF && rc->master_row == 0xFFFF &&
                (rc->type == 3 || rc->type == 9) && rc->runner_gang < 0 &&
                rc->racket_gang < 0 &&
                w.civilians().own_door(rc->fine_col, rc->fine_row, w.movement()))
                held = rc;
        }
    EXPECT(held != nullptr);
    if (!held) return;
    held->racket_gang = static_cast<std::int8_t>(g);
    n2_no_cars(w, g);
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 100000);
    w.orders().clear(man);
    w.orders().assign(man, n2_human_buy(*lot));
    int t = 0;
    while (t < 6000 && w.orders().queue(man)->has_current() && lot->runner_gang < 0) {
        w.debug_run_ticks(1);
        ++t;
    }
    while (t < 6000 && w.orders().queue(man)->has_current()) {
        w.debug_run_ticks(1);
        ++t;
    }
    std::printf("  g%d buyer %zu, Lot (%u,%u): order %s after %d ticks, host %d, book %zu\n", g,
                man, lot->fine_col, lot->fine_row,
                w.orders().queue(man)->has_current() ? "alive" : "done", t, lot->runner_gang,
                w.orders().buy_book().size());
    EXPECT(!w.orders().queue(man)->has_current());
    EXPECT_EQ(static_cast<int>(lot->runner_gang), -1);
    EXPECT_EQ(w.orders().buy_book().size(), static_cast<std::size_t>(1));
    n2_roll(w);
    std::printf("  after the rollover: host %d\n", lot->runner_gang);
    EXPECT_EQ(static_cast<int>(lot->runner_gang), g);
}

// HUMAN-BUY-SETTLE (the delete): every man's weekly deletes his order before any test:
// 0x4C3AA0 L22-L27 (`+0x54`, then 0x403BF2), reached from 0x48E140 through 0x4049B2 on every
// branch (L1295 / L1312 / L1329), and 0x460300 L72-L78. The recode's reset deleted only a
// wage earner's; the human's boss (tag 31, no person reset) kept a week-old order across the
// rollover. Red before N2: his GoTo was still current after it.
GOC_TEST(n2_human_boss_order_is_deleted_at_the_rollover) {
    if (!n2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(n2_load(w));
    n2_open(w);
    const std::size_t boss = n2_human_man(w, 31, false);
    EXPECT(boss != SIZE_MAX);
    if (boss == SIZE_MAX) return;
    const auto& e = w.entities().all()[boss];
    // A walk to the far side of the city: it outlasts the short week.
    const auto* grid = w.grid();
    int tc = -1, tr = -1;
    const int W = static_cast<int>(grid->width()) * 5, H = static_cast<int>(grid->height()) * 5;
    const int fc = e.fine_col < W / 2 ? W - 10 : 10, fr = e.fine_row < H / 2 ? H - 10 : 10;
    for (int r = 0; r < 20 && tc < 0; ++r)
        for (int dy = -r; dy <= r && tc < 0; ++dy)
            for (int dx = -r; dx <= r && tc < 0; ++dx)
                if (w.movement().walkable(fc + dx, fr + dy)) {
                    tc = fc + dx;
                    tr = fr + dy;
                }
    EXPECT(tc >= 0);
    if (tc < 0) return;
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(tc);
    go.dest_row = static_cast<std::uint16_t>(tr);
    n2_no_cars(w, e.gang);   // he walks: a rider keeps his order (the journey owns the seat)
    w.orders().clear(boss);
    w.orders().assign(boss, go);
    w.debug_run_ticks(5);
    EXPECT(w.orders().queue(boss)->has_current());
    n2_roll(w);
    std::printf("  human boss %zu (tag %d, wage %d): order %s after the rollover\n", boss,
                e.raw_tag, static_cast<int>(e.wage),
                w.orders().queue(boss)->has_current() ? "alive" : "deleted");
    EXPECT(!w.orders().queue(boss)->has_current());
}

// EXPLORE-DRAW: 0x4D8EA0 case 0xC calls 0x408C33 = 0x609CF0 on the point (@0x4D9059) after its
// type 1..11 test; past 0x609CF0's front gate (type 1..10, flags & 0x480 clear, vt+0xC8 0, the
// block-centre office arm) it draws rand(0x13) % 4 (0x408D96) for the start side. The recode's
// Explore arm took no draw (V5). Red before N2: the scout's candidate search took no draw, and a
// direct probe with the movement and rng ran no door test.
GOC_TEST(n2_explore_search_draws_past_the_front_gate) {
    if (!n2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(n2_load(w));
    const auto* grid = w.grid();
    if (!grid) return;
    const int g = n2_human(w);
    EXPECT(g >= 0);
    if (g < 0) return;
    // A free shop master with a door, unknown to the human, its flags & 2 clear.
    const Cell* shop = nullptr;
    for (const Cell& c : grid->cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || c.known_to(g) || (c.order_flags & (0x480 | 2)) != 0) continue;
        if (c.works_state != 0 || (c.fine_col % 5 == 2 && c.fine_row % 5 == 2)) continue;
        if (!w.debug_site_has_door(c.fine_col, c.fine_row)) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    const std::size_t man = n2_human_man(w, 29, false);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const Entity& e = w.entities().all()[man];
    Order o;
    o.kind = OrderKind::Explore;
    o.area.resize(static_cast<std::uint16_t>(grid->width()),
                  static_cast<std::uint16_t>(grid->height()));
    o.area.set(shop->fine_col / 5, shop->fine_row / 5);
    o.dest_col = shop->fine_col;
    o.dest_row = shop->fine_row;
    // (1) The probe on the shop: one draw, a candidate.
    N2CountRng rng;
    const bool took = w.orders().area_candidate(e, o, shop->fine_col, shop->fine_row,
                                                &w.movement(), &rng);
    std::printf("  shop (%u,%u): candidate %d, draws %d\n", shop->fine_col, shop->fine_row,
                took ? 1 : 0, rng.draws);
    EXPECT(took);
    EXPECT_EQ(rng.draws, 1);
    // (2) A point that fails the front gate (a pavement cell beside it): no draw.
    int sc = -1, sr = -1;
    for (int dy = -2; dy <= 2 && sc < 0; ++dy)
        for (int dx = -2; dx <= 2 && sc < 0; ++dx) {
            const Cell* n = grid->at(static_cast<std::uint32_t>(shop->fine_col + dx),
                                     static_cast<std::uint32_t>(shop->fine_row + dy));
            if (n && n->type == 0) {
                sc = shop->fine_col + dx;
                sr = shop->fine_row + dy;
            }
        }
    EXPECT(sc >= 0);
    if (sc >= 0) {
        N2CountRng r2;
        EXPECT(!w.orders().area_candidate(e, o, sc, sr, &w.movement(), &r2));
        EXPECT_EQ(r2.draws, 0);
    }
    // (3) The scout's own search (0x4D8950 over case 0xC) draws on the exec's rng.
    std::uint16_t nc = 0, nr = 0;
    N2CountRng r3;
    const bool found = w.orders().nearest_area_cell(e, o, nc, nr, &w.movement(), &r3);
    std::printf("  search from (%u,%u): found %d at (%u,%u), draws %d\n", e.fine_col, e.fine_row,
                found ? 1 : 0, nc, nr, r3.draws);
    EXPECT(found);
    EXPECT(r3.draws >= 1);
}
