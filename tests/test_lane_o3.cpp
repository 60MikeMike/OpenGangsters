// (wave 43): PLANNER-SITE-PROBE and RING-MASTER-FORWARD.
//
// RING-MASTER-FORWARD: the "runs or protects" test of 0x609F40's rings (the Buy exec's
// phase-1 site test, 0x4CC470 @0x4CC587) and of 0x607530's centre ring is vt+0x58(g) ||
// vt+0x60(g) on the ring cell. A part (class 0x781260) forwards both to its master (+0x6C:
// 0x6B7AB0 / 0x6B7AD0), and the racket word is the master's. The block's cell array is
// column-major (slot = 5 * col + row), so the ring walks column 1 top to
// bottom, then column 2, then column 3.
//
// PLANNER-SITE-PROBE: retail runs the full 0x609F40 (its door scan and the scan's
// rand(0x13) % 4) inside the AI planners: task 6's site rank 0x692140 on every type-1 /
// type-3 ring cell (parts too, GetType forwarded), task 15's spiral test 0x690F50 on every
// type-3 / 9 master it reaches, and task 12's 0x6911E0 on its block-(0, 0) candidates.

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
#include "core/move/civilian_director.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::CivilianDirector;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool o3_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool o3_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

int o3_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

const Cell* o3_master(const CityGrid& grid, const Cell& c) {
    if (c.master_col == 0xFFFF && c.master_row == 0xFFFF) return &c;
    return grid.at(c.master_col, c.master_row);
}

}  // namespace

namespace {

std::size_t o3_spawn(World& w, int gang, int c, int r) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity e;
    e.id = 0xEE430000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    for (int rad = 0; rad <= 10; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (!w.movement().walkable(c + dx, r + dy)) continue;
                e.fine_col = static_cast<std::uint16_t>(c + dx);
                e.fine_row = static_cast<std::uint16_t>(r + dy);
                ents.add(e);
                w.movement().bind(ents);
                w.orders().bind(ents, /*preserve=*/true);
                return ents.size() - 1;
            }
    return SIZE_MAX;
}

// Gang g's Buy of (fc, fr) by a new man beside it, to the order's end and the week's book
// settle (as test_lane_z4's z4_run_buy); returns the cell's runner gang.
int o3_run_buy(World& w, int g, int fc, int fr) {
    const std::size_t man = o3_spawn(w, g, fc, fr);
    if (man == SIZE_MAX) return -99;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    Order buy;
    buy.kind = OrderKind::BuyPremises;
    buy.dest_col = static_cast<std::uint16_t>(fc);
    buy.dest_row = static_cast<std::uint16_t>(fr);
    buy.money = 800;
    w.orders().assign(man, buy);
    const Cell* c = w.grid()->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    int t = 0;
    while (t < 3000 && c->runner_gang < 0 && w.orders().queue(man)->has_current()) {
        w.debug_run_ticks(1);
        ++t;
    }
    w.debug_settle_week_buys();
    std::printf("  buy of (%d,%d) by g%d: %d ticks, runner %d\n", fc, fr, g, t, c->runner_gang);
    return c->runner_gang;
}

// The ring cells of (fc, fr)'s block, in retail's block-slot order (column-major) or by rows.
std::vector<Cell*> o3_ring(CityGrid& grid, int fc, int fr, bool column_major) {
    std::vector<Cell*> out;
    const int bx = fc / 5, by = fr / 5;
    for (int a = 1; a < 4; ++a)
        for (int b = 1; b < 4; ++b) {
            if (a == 2 && b == 2) continue;
            const int col = column_major ? a : b, row = column_major ? b : a;
            Cell* c = grid.at_mutable(static_cast<std::uint32_t>(bx * 5 + col),
                                      static_cast<std::uint32_t>(by * 5 + row));
            if (c) out.push_back(c);
        }
    return out;
}

}  // namespace

// RING-MASTER-FORWARD: 0x609F40's Lot arm asks vt+0x60(g) || vt+0x58(g) of the ring cell
// (@0x60A0AA / @0x60A0BA); a part forwards both to its master (0x6B7AD0 / 0x6B7AB0). A racket
// word written on a part alone (which retail cannot hold: its racket is the master's) is not
// seen; the master's racket is seen through every part. Red before: the ring read the raw
// part cell, so the part's own word bought the Lot.
GOC_TEST(o3_lot_ring_reads_the_ring_buildings_master) {
    if (!o3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(o3_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const int g = o3_human(w);
    // A free doorless Lot whose ring's first cell with a door (block-slot order) is a part
    // whose master is in the same ring, nothing in the ring held.
    Cell* lot = nullptr;
    Cell* part = nullptr;
    Cell* master = nullptr;
    for (const Cell& cc : grid.cells()) {
        Cell& c = *grid.at_mutable(cc.fine_col, cc.fine_row);
        if (c.type != 1 || c.runner_gang >= 0 || c.master_col != 0xFFFF ||
            civ.own_door(c.fine_col, c.fine_row, w.movement()))
            continue;
        bool held = false;
        Cell* first = nullptr;
        for (Cell* r : o3_ring(grid, c.fine_col, c.fine_row, true)) {
            const Cell* m = o3_master(grid, *r);
            if (r->runner_gang == g || r->racket_gang == g ||
                (m && (m->runner_gang == g || m->racket_gang == g)))
                held = true;
            if (!first && civ.own_door(r->fine_col, r->fine_row, w.movement())) first = r;
        }
        if (held || !first || first->master_col == 0xFFFF) continue;
        Cell* m = grid.at_mutable(first->master_col, first->master_row);
        if (!m || m->runner_gang >= 0 || m->racket_gang >= 0) continue;
        bool in_ring = false;
        for (Cell* r : o3_ring(grid, c.fine_col, c.fine_row, true)) in_ring |= r == m;
        if (!in_ring) continue;
        lot = &c;
        part = first;
        master = m;
        break;
    }
    EXPECT(lot && part && master);
    if (!lot || !part || !master) return;
    std::printf("  Lot (%u,%u), ring part (%u,%u) of master (%u,%u)\n", lot->fine_col,
                lot->fine_row, part->fine_col, part->fine_row, master->fine_col,
                master->fine_row);
    // The racket word on the part alone: the part forwards to its unprotected master.
    part->racket_gang = static_cast<std::int8_t>(g);
    EXPECT_EQ(o3_run_buy(w, g, lot->fine_col, lot->fine_row), -1);
    // On the master: seen through the part (and the master itself).
    part->racket_gang = -1;
    master->racket_gang = static_cast<std::int8_t>(g);
    EXPECT_EQ(o3_run_buy(w, g, lot->fine_col, lot->fine_row), g);
}

// RING-MASTER-FORWARD: 0x607530's centre ring (a centre that is not a type-2 office) walks
// the block's slots column-major (slot = 5 * col + row): column 1 top to bottom,
// then column 2, then column 3, and takes the first cell the gang runs or protects (a part
// forwarding to its master) that passes 0x609CF0; 0x408AEE then moves the scan to its
// master. With two protected ring buildings A (first by rows) and E (first by columns) the
// door point is E's. Red before: the ring walked row by row.
GOC_TEST(o3_gang_door_centre_ring_walks_column_major) {
    if (!o3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(o3_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const int g = o3_human(w);
    const auto door = [&](const Cell& c) { return w.debug_site_has_door(c.fine_col, c.fine_row); };
    const auto free_master = [&](const Cell& c) {
        return c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.type >= 3 &&
               c.type <= 10 && c.runner_gang < 0 && c.racket_gang < 0;
    };
    Cell* centre = nullptr;
    Cell* a = nullptr;
    Cell* e = nullptr;
    for (std::uint32_t by = 0; by < grid.height() && !centre; ++by)
        for (std::uint32_t bx = 0; bx < grid.width() && !centre; ++bx) {
            Cell* ctr = grid.at_mutable(bx * 5 + 2, by * 5 + 2);
            if (!ctr || ctr->type != 1) continue;
            const auto rows = o3_ring(grid, ctr->fine_col, ctr->fine_row, false);
            const auto cols = o3_ring(grid, ctr->fine_col, ctr->fine_row, true);
            Cell* ra = nullptr;
            for (Cell* r : rows)
                if (free_master(*r) && door(*r)) { ra = r; break; }
            if (!ra) continue;
            // E: the master of the first column-order cell with a door outside A's building.
            Cell* re = nullptr;
            for (Cell* r : cols) {
                const Cell* m = o3_master(grid, *r);
                if (!m || m == ra || !door(*r)) continue;
                Cell* mm = grid.at_mutable(m->fine_col, m->fine_row);
                if (free_master(*mm)) re = mm;
                break;
            }
            if (!re) continue;
            // E comes first by columns: no door cell of A's building before E's first.
            bool a_first = false;
            for (Cell* r : cols) {
                const Cell* m = o3_master(grid, *r);
                if (m == re) break;
                if (m == ra && door(*r)) { a_first = true; break; }
            }
            if (a_first) continue;
            if (std::abs(ra->fine_col - re->fine_col) + std::abs(ra->fine_row - re->fine_row) < 3)
                continue;
            centre = ctr;
            a = ra;
            e = re;
        }
    EXPECT(centre && a && e);
    if (!centre || !a || !e) return;
    std::printf("  centre (%u,%u): A (%u,%u) first by rows, E (%u,%u) first by columns\n",
                centre->fine_col, centre->fine_row, a->fine_col, a->fine_row, e->fine_col,
                e->fine_row);
    centre->type = 7;   // a centre that is no type-2 office: 0x607530's ring arm
    a->racket_gang = static_cast<std::int8_t>(g);
    e->racket_gang = static_cast<std::int8_t>(g);
    goc::core::DefaultRng rng(0x43u);
    CivilianDirector::DoorPoint pt;
    EXPECT(w.civilians().gang_door(centre->fine_col, centre->fine_row, g, w.movement(), rng, pt));
    std::printf("  door point (%d,%d)\n", pt.col, pt.row);
    EXPECT_EQ(std::abs(pt.col - e->fine_col) + std::abs(pt.row - e->fine_row), 1);
}

namespace {

// A stream that counts its draws (always 0).
class O3CountRng final : public goc::core::IRng {
public:
    std::uint32_t next_u32() override {
        ++draws;
        return 0;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

bool o3_clean_front(const Cell& m) {   // 0x609F40's front gate on the master
    return m.type >= 1 && m.type <= 10 && (m.order_flags & 0x480u) == 0 && m.works_state == 0;
}

}  // namespace

// PLANNER-SITE-PROBE: task 6's site rank 0x692140 walks the ring in block-slot order
// (column-major), visits parts (GetType, vt+0x58, vt+0xDC, vt+0x12C forwarded to the master)
// and runs the full 0x609F40 on every type-1 / type-3 cell's own point (@0x692247 /
// @0x692299), each with the door scan's rand(0x13) % 4; the site keeps the cell visited, so a
// shop's part with a door ahead of its master is the host the order names (0x6937D0 writes
// v8[4] / v8[5]). Red before: the rank skipped parts, walked by rows and drew nothing.
GOC_TEST(o3_task6_site_rank_probes_each_ring_cell_and_names_the_part) {
    if (!o3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(o3_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    int g = -1;
    for (std::size_t i = 0; i < w.gangs().size() && i < 4; ++i)
        if (!w.gangs()[i].human && w.gangs()[i].active) { g = static_cast<int>(i); break; }
    EXPECT(g >= 0);
    if (g < 0) return;
    // A Lot-centred site whose ring holds only type-3 shops nobody runs, clean fronts, and
    // whose first ring cell (column order) with its own door is a part of its shop.
    int sbx = -1, sby = -1, want_draws = 0;
    const Cell* want = nullptr;
    for (std::uint32_t by = 0; by < grid.height() && !want; ++by)
        for (std::uint32_t bx = 0; bx < grid.width() && !want; ++bx) {
            const Cell* ctr = grid.at(bx * 5 + 2, by * 5 + 2);
            if (!ctr || ctr->type != 1) continue;
            bool ok = true;
            int draws = 0;
            const Cell* first = nullptr;
            for (Cell* r : o3_ring(grid, ctr->fine_col, ctr->fine_row, true)) {
                const Cell* m = o3_master(grid, *r);
                if (!m || m->type == 1 || (m->type == 3 && (m->runner_gang >= 0 ||
                                                            !o3_clean_front(*m)))) {
                    ok = false;
                    break;
                }
                if (m->type != 3) continue;
                ++draws;
                if (!first && civ.own_door(r->fine_col, r->fine_row, w.movement())) first = r;
            }
            if (!ok || !first || first->master_col == 0xFFFF) continue;
            sbx = static_cast<int>(bx);
            sby = static_cast<int>(by);
            want = first;
            want_draws = draws;
        }
    EXPECT(want != nullptr);
    if (!want) return;
    const Cell* wm = o3_master(grid, *want);
    std::printf("  site (%d,%d): host part (%u,%u) of (%u,%u), %d type-3 ring cells\n", sbx,
                sby, want->fine_col, want->fine_row, wm->fine_col, wm->fine_row, want_draws);
    O3CountRng rng;
    int hc = -1, hr = -1;
    const int cls = w.debug_illegal_site_rank(static_cast<std::size_t>(g),
                                              static_cast<std::uint32_t>(sbx),
                                              static_cast<std::uint32_t>(sby), 0, rng, hc, hr);
    std::printf("  class %d host (%d,%d) draws %d\n", cls, hc, hr, rng.draws);
    EXPECT_EQ(cls, 1);   // a shop nobody runs that may host (no cover table: every shop may)
    EXPECT_EQ(hc, static_cast<int>(want->fine_col));
    EXPECT_EQ(hr, static_cast<int>(want->fine_row));
    EXPECT_EQ(rng.draws, want_draws);
    // The gang runs the shop (on its master): class 4, the same part.
    const_cast<Cell*>(wm)->runner_gang = static_cast<std::int8_t>(g);
    O3CountRng rng2;
    EXPECT_EQ(w.debug_illegal_site_rank(static_cast<std::size_t>(g),
                                        static_cast<std::uint32_t>(sbx),
                                        static_cast<std::uint32_t>(sby), 0, rng2, hc, hr),
              4);
    EXPECT_EQ(hc, static_cast<int>(want->fine_col));
    EXPECT_EQ(hr, static_cast<int>(want->fine_row));
}

// PLANNER-SITE-PROBE: task 15's spiral test 0x690F50 runs the full 0x609F40 on every type-3 /
// 9 master it reaches (@0x691074), its rand(0x13) % 4 drawn whether the door scan finds a
// door or not, before the gang tests; a doorless shop is no candidate, a part draws nothing.
// Red before: the test was the extort list alone (no door test, no draw).
GOC_TEST(o3_task15_spiral_test_runs_the_site_probe) {
    if (!o3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(o3_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    int g = -1;
    for (std::size_t i = 0; i < w.gangs().size() && i < 4; ++i)
        if (!w.gangs()[i].human && w.gangs()[i].active) { g = static_cast<int>(i); break; }
    EXPECT(g >= 0);
    if (g < 0) return;
    // Every Scene1 shop master has a door; a free one, made doorless below by taking the
    // walkable bit (+0x28 bit 0) off its four neighbours (0x609F40's door scan wants a
    // type-0 neighbour with it on a door side).
    Cell* shop = nullptr;
    const Cell* part = nullptr;
    for (const Cell& c : grid.cells()) {
        if (!part && (c.type == 3 || c.type == 9) && c.master_col != 0xFFFF) part = &c;
        if (shop || (c.type != 3 && c.type != 9) || c.master_col != 0xFFFF ||
            c.master_row != 0xFFFF || c.runner_gang >= 0 || c.racket_gang >= 0 ||
            (c.premises && c.premises->owner_gang >= 0) || !o3_clean_front(c) ||
            (c.fine_col % 5 == 2 && c.fine_row % 5 == 2))
            continue;
        if (civ.own_door(c.fine_col, c.fine_row, w.movement()))
            shop = grid.at_mutable(c.fine_col, c.fine_row);
    }
    EXPECT(shop && part);
    if (!shop || !part) return;
    std::printf("  shop (%u,%u), part (%u,%u)\n", shop->fine_col, shop->fine_row,
                part->fine_col, part->fine_row);
    const std::size_t gs = static_cast<std::size_t>(g);
    O3CountRng a, b, c;
    EXPECT(w.debug_extort_site(gs, shop->fine_col, shop->fine_row, a));
    EXPECT_EQ(a.draws, 1);
    EXPECT(!w.debug_extort_site(gs, part->fine_col, part->fine_row, c));
    EXPECT_EQ(c.draws, 0);
    static const int kD[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto& d : kD) {
        Cell* n = grid.at_mutable(static_cast<std::uint32_t>(shop->fine_col + d[0]),
                                  static_cast<std::uint32_t>(shop->fine_row + d[1]));
        if (n && n->type == 0) n->attr = static_cast<std::uint8_t>(n->attr & ~1u);
    }
    EXPECT(!civ.own_door(shop->fine_col, shop->fine_row, w.movement()));
    EXPECT(!w.debug_extort_site(gs, shop->fine_col, shop->fine_row, b));
    EXPECT_EQ(b.draws, 1);
}

// PLANNER-SITE-PROBE: task 12's candidates (0x6911E0, block (0, 0) alone) run the full
// 0x609F40 on each cell past its tests (@0x6914DA); a doorless type-3 master is no candidate.
// Red before: the door test was not read.
GOC_TEST(o3_task12_candidates_run_the_site_probe) {
    if (!o3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(o3_load(w, "Scene1"));
    if (!w.grid()) return;
    auto& grid = *const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const std::size_t g = 2;
    if (w.gangs().size() <= g) return;
    // Every block-(0, 0) inner cell made a type-3 master nobody runs: those whose template
    // opens a door onto pavement are candidates, the rest are not.
    std::vector<std::uint32_t> want;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            Cell* c = grid.at_mutable(col, row);
            if (!c) continue;
            c->type = 3;
            c->kind_code = 3;
            c->master_col = c->master_row = 0xFFFF;
            c->runner_gang = -1;
            c->order_flags = 0;
            c->works_state = 0;
        }
    int doorless = 0;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            const bool centre = col == 2 && row == 2;
            // The centre (2, 2) is not a type-2 office: 0x609F40's ring arm, nobody holds.
            if (!centre && civ.own_door(static_cast<int>(col), static_cast<int>(row), w.movement()))
                want.push_back((row << 16) | col);
            else
                ++doorless;
        }
    const auto got = w.debug_rob_candidates(g);
    std::printf("  block (0,0): %zu candidates (want %zu, %d without a door)\n", got.size(),
                want.size(), doorless);
    EXPECT(doorless > 0);
    EXPECT(got == want);
}
