// (wave 40): the area orders' door probe (AREA-DOOR-PROBE: 0x609CF0 in full in
// 0x4D8EA0's cases 7 / 0xF / 0x12 / 0x13) and the Buy exec's phase-1 site test (VACANT-B (2):
// 0x609F40 with its Lot arm, 0x60DB50).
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

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool z4_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool z4_load(World& w, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs) && w.grid() != nullptr;
}

int z4_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A type-3 / 9 cell (a master or one of its parts) of a free shop: its master has no racket
// and no runner, is not burning and has the Extort arm's flags (0x480 / 4 / 2) clear.
bool z4_free_shop_cell(const World& w, const Cell& c) {
    if (c.type != 3 && c.type != 9) return false;
    const Cell* m = &c;
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) m = w.grid()->at(c.master_col, c.master_row);
    return m && m->racket_gang < 0 && m->runner_gang < 0 && m->works_state == 0 &&
           (m->order_flags & (0x480 | 4 | 2)) == 0;
}

std::size_t z4_spawn(World& w, int gang, int c, int r) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity e;
    e.id = 0xEE400000u + static_cast<std::uint32_t>(ents.size());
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

}  // namespace

// AREA-DOOR-PROBE (.4 / Z4.1): 0x4D8EA0's Extort arm (case 0x12) calls 0x408C33 =
// 0x609CF0 on the point (@0x4D915A) after its type 3 / 9 test, so a shop cell whose template
// opens no door onto a pavement cell is no candidate and the extorter's 0x4D8950 search passes
// it for the next one. Scene1's free shop masters all have a door; 992 of its 2,678 type 3 / 9
// part cells have none. Before the port the arm took any type 3 / 9 cell with the master's flag
// window and works state clear (the doorless part was picked).
GOC_TEST(z4_extort_area_search_skips_a_doorless_shop) {
    if (!z4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    const bool ok = z4_load(w, "Scene1");
    EXPECT(ok);
    if (!ok) return;
    const auto* grid = w.grid();
    // A doorless free shop cell D (no block centre, which fails anyway) and a free shop cell P
    // with a door (the control).
    const Cell* d = nullptr;
    const Cell* p = nullptr;
    for (const Cell& c : grid->cells()) {
        if (!z4_free_shop_cell(w, c) || (c.fine_col % 5 == 2 && c.fine_row % 5 == 2)) continue;
        const bool door = w.debug_site_has_door(c.fine_col, c.fine_row);
        if (!door && !d) d = &c;
        if (door && !p) p = &c;
    }
    EXPECT(d != nullptr && p != nullptr);
    if (!d || !p) return;
    std::printf("  doorless shop cell (%u,%u) type %d, door cell (%u,%u) type %d\n", d->fine_col,
                d->fine_row, d->type, p->fine_col, p->fine_row, p->type);
    const int g = z4_human(w);
    // One Extort whose area is the one cell; true = ph0 took it as the sweep's cell.
    const auto picks = [&](const Cell& c) {
        const std::size_t me = z4_spawn(w, g, c.fine_col, c.fine_row);
        if (me == SIZE_MAX) return false;
        Order o;
        o.kind = OrderKind::ExtortBusiness;
        o.area.resize(static_cast<std::uint16_t>(grid->width() * 5),
                      static_cast<std::uint16_t>(grid->height() * 5));
        o.area.set(c.fine_col, c.fine_row);
        o.dest_col = c.fine_col;
        o.dest_row = c.fine_row;
        w.orders().assign(me, o);
        w.debug_tick_orders();
        const auto* q = w.orders().queue(me);
        const bool took = q && q->has_current() && q->current()->dest_col == c.fine_col &&
                          q->current()->dest_row == c.fine_row;
        std::printf("  (%u,%u): %s\n", c.fine_col, c.fine_row,
                    took ? "taken" : (q && q->has_current() ? "other" : "no candidate, ended"));
        return took;
    };
    EXPECT(picks(*p));    // the control: a shop cell with a door is a candidate
    EXPECT(!picks(*d));   // 0x609CF0 refuses the doorless one: no candidate, the order ends
}

namespace {

// The block's inner ring cells (block slots 6..8, 11, 13, 16..18) of (fc, fr).
std::vector<Cell*> z4_inner_ring(CityGrid& grid, int fc, int fr) {
    std::vector<Cell*> out;
    const int bx = fc / 5, by = fr / 5;
    for (int v = 1; v < 4; ++v)
        for (int i = 1; i < 4; ++i) {
            if (v == 2 && i == 2) continue;
            Cell* c = grid.at_mutable(static_cast<std::uint32_t>(bx * 5 + i),
                                      static_cast<std::uint32_t>(by * 5 + v));
            if (c) out.push_back(c);
        }
    return out;
}

// Runs gang g's Buy of (fc, fr) by a new man parked beside it until the order ends or the
// cell takes a runner; returns the cell's runner gang.
int z4_run_buy(World& w, int g, int fc, int fr) {
    const std::size_t man = z4_spawn(w, g, fc, fr);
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
    // HUMAN-BUY-SETTLE (main-approved): no Buy settles on arrival; the vacant
    // stand's record waits on the +0x258 book until the rollover's 0x49B700 case 6
    // (@0x49B8B5) settles it.
    w.debug_settle_week_buys();
    std::printf("  buy of (%d,%d) by g%d: %d ticks, runner %d, order %s\n", fc, fr, g, t,
                c->runner_gang, w.orders().queue(man)->has_current() ? "on" : "ended");
    return c->runner_gang;
}

}  // namespace

// VACANT-B (2) (.3 / Z4.2): the Buy exec's phase-1 test 0x609F40 (0x4CC470 phase 1,
// @0x4CC587). A vacant Lot whose own door fails 0x60DB50 is bought only through a cell of its
// block's inner ring that has a door (0x60DB50) and that the gang runs or protects; with none
// the test fails and the order ends (bark, Msg_OrderFailed, done bit) with no settle. Red
// before the port: the recode settled every Lot Buy at the arrival.
GOC_TEST(z4_lot_buy_needs_a_held_inner_cell_with_a_door) {
    if (!z4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    const bool ok = z4_load(w, "Scene1");
    EXPECT(ok);
    if (!ok) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const auto& civ = w.civilians();
    const int g = z4_human(w);
    // A free doorless Lot whose ring holds no cell of g and at least one free cell with a door.
    Cell* lot = nullptr;
    Cell* inner = nullptr;
    for (const Cell& cc : grid->cells()) {
        Cell& c = *grid->at_mutable(cc.fine_col, cc.fine_row);
        if (c.type != 1 || c.runner_gang >= 0 || c.master_col != 0xFFFF ||
            civ.own_door(c.fine_col, c.fine_row, w.movement()))
            continue;
        bool held = false;
        Cell* free_door = nullptr;
        for (Cell* r : z4_inner_ring(*grid, c.fine_col, c.fine_row)) {
            if (r == &c) continue;
            if (r->runner_gang == g || r->racket_gang == g) held = true;
            if (!free_door && r->type >= 2 && r->type <= 10 && r->runner_gang < 0 &&
                r->racket_gang < 0 && civ.own_door(r->fine_col, r->fine_row, w.movement()))
                free_door = r;
        }
        if (held || !free_door) continue;
        lot = &c;
        inner = free_door;
        break;
    }
    EXPECT(lot != nullptr && inner != nullptr);
    if (!lot || !inner) return;
    std::printf("  doorless Lot (%u,%u), ring cell (%u,%u) type %d\n", lot->fine_col,
                lot->fine_row, inner->fine_col, inner->fine_row, inner->type);
    // No held ring cell: refused, the Lot stays free.
    EXPECT_EQ(z4_run_buy(w, g, lot->fine_col, lot->fine_row), -1);
    // The gang protects the ring cell's building (vt+0x60). The racket word is the master's,
    // and a part forwards vt+0x58 / vt+0x60 to it (+0x6C: 0x6B7AB0 / 0x6B7AD0,
    // RING-MASTER-FORWARD), so the word goes on inner's master: the Lot arm finds the ring
    // cell and the Buy settles.
    Cell* held = inner;
    if (inner->master_col != 0xFFFF || inner->master_row != 0xFFFF)
        held = grid->at_mutable(inner->master_col, inner->master_row);
    EXPECT(held != nullptr);
    if (!held) return;
    held->racket_gang = static_cast<std::int8_t>(g);
    EXPECT_EQ(z4_run_buy(w, g, lot->fine_col, lot->fine_row), g);
}
