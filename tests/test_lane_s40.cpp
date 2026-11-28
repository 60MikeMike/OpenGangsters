// (wave 35): S37's leftovers - the Bribe cover and the tip mark, the Run /
// Guard map picks, 0x556110 cases 6 / 7 (and mode 9), the works latch, the churn's
// size-3 line. "S40".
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

#include "core/economy/lot_churn.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/setup_cover.h"
#include "game/target_gate.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::core::Cell;
using goc::core::CityGrid;
using goc::game::SetupSites;
using goc::game::StripCover;

[[maybe_unused]] std::optional<goc::core::World> scene1() {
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

[[maybe_unused]] std::size_t find_gangster(const goc::core::World& w) {
    const auto& all = w.entities().all();
    for (int tag : {29, 28})
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
                all[i].raw_tag == tag && all[i].gang >= 0)
                return i;
    return SIZE_MAX;
}

[[maybe_unused]] bool park_near(goc::core::World& w, std::size_t ent, int tc, int tr) {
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

[[maybe_unused]] void run_order(goc::core::World& w, std::size_t ent, const goc::core::Order& o,
               int max_ticks = 3000) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current(); ++t)
        w.debug_run_ticks(1);
}

[[maybe_unused]] SetupSites planes(rev3::BookRig& b) {
    return goc::game::build_setup_sites(*b.world.grid(), b.world.entities().all(), b.human(),
                                        &b.world.movement().walk_quad_rows(),
                                        &b.world.newspaper_orgs());
}

}  // namespace

// ---- S40.2: the Run / Guard map picks read their own planes ---------------------------

// 0x5B1D70 case 3 hands Run Business's page +0x19C to 0x5AB150, case 8 Guard's +0x1AC
// (as case 4 does Collect's +0xBC). Red at the base: both had no page plane (the pick
// fell through to stage_cell_ok / pick_cell_ok).
GOC_TEST(s40_run_and_guard_pages_read_their_own_planes) {
    const SetupSites s;
    EXPECT(goc::game::ground_page_plane(s, 0x02) == &s.run);
    EXPECT(goc::game::ground_page_plane(s, 0x01) == &s.guard);
    EXPECT(goc::game::ground_page_plane(s, 0x07) == &s.collect);
}

// ---- S40.3: 0x556110 cases 6 / 7 (warehouse / charity) and mode 9 -----------------------

namespace {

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

// Book a Set Up of mode `mode`, kind `kind` at the block's (col, row) and run it.
bool run_setup(goc::core::World& w, std::size_t thug, std::size_t blk, int col, int row,
               int mode, int kind) {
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
    o.money = 900;
    run_order(w, thug, o);
    return true;
}

}  // namespace

// 0x556110 case 6: the block's inner 3x3 become nine type-6 cells under the first
// warehouse row's works stanza, zone 10, NP[grp4start] += 64 once; the settle binds
// the builder on the (1, 1) cell and pools the money there. Red at the base: the
// settle built nothing (the warehouse row went to the legal build, which refuses a
// row past grp2start).
GOC_TEST(s40_warehouse_setup_builds_the_inner_block) {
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
    const int np0 = w->econ_state()->records[g4s].number_present;
    const int weeks = w->econ_state()->records[g4s].setup_time_factor;
    EXPECT(run_setup(*w, thug, blk, 2, 3, 6, 0));
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            const Cell& c = slot_of(*w, blk, a, b);
            EXPECT_EQ(static_cast<int>(c.type), 6);
            EXPECT(c.master_col == 0xFFFF);
            EXPECT_EQ(static_cast<int>(c.works_state), 4);
            // S43: 0x4CD2E0's first tick (@0x4CD6AC 0x52D330, on the (1, 1) cell only).
            EXPECT_EQ(static_cast<int>(c.works_weeks),
                      (weeks > 0 ? weeks : 1) - (a == 1 && b == 1 ? 1 : 0));
            if (a != 1 || b != 1) EXPECT_EQ(static_cast<int>(c.runner_gang), -1);
        }
    const Cell& an = slot_of(*w, blk, 1, 1);
    EXPECT_EQ(static_cast<int>(an.runner_gang), g);
    // S43: 0x4CD2E0's first tick (@0x4CD6AC 0x52D330).
    EXPECT_EQ(an.works_pool, 900u - 900u / static_cast<std::uint32_t>(weeks > 0 ? weeks : 1));
    EXPECT_EQ(w->grid()->block_zone(blk), 10u);
    EXPECT_EQ(w->econ_state()->records[g4s].number_present, np0 + 64);
}

// 0x556110 case 7: the Lot becomes a type-7 cell of the order's sub-kind (1 = church)
// under the charity row's works stanza; the builder binds there with the money.
GOC_TEST(s40_charity_setup_builds_the_charity_cell) {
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
    EXPECT(run_setup(*w, thug, blk, 1, 1, 7, 1));
    const Cell& c = slot_of(*w, blk, 1, 1);
    EXPECT_EQ(static_cast<int>(c.type), 7);
    EXPECT_EQ(w->grid()->charity_subkind(c.fine_col, c.fine_row), 1);
    // S43: 0x4CD2E0's first tick (@0x4CD6F8 0x55F270): pool / count paid once at the
    // settle; a one-week row completes there (state 0, pool 0).
    EXPECT_EQ(static_cast<int>(c.works_state), (weeks > 0 ? weeks : 1) > 1 ? 4 : 0);
    EXPECT_EQ(static_cast<int>(c.works_weeks), (weeks > 0 ? weeks : 1) - 1);
    EXPECT_EQ(static_cast<int>(c.runner_gang), g);
    EXPECT_EQ(c.works_pool, 900u - 900u / static_cast<std::uint32_t>(weeks > 0 ? weeks : 1));
    const std::uint32_t z = w->grid()->block_zone(blk);
    EXPECT(z >= 15 && z <= 18);
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 2, 1).type), 1);   // one cell only
}

// 0x556110's switch has no mode 9 arm (default: return 0), so the settle fails and
// the Lot stays. Not red at the base: the base handed the grp7 row to the legal
// build, which refuses rows past grp2start (a pin of the same outcome).
GOC_TEST(s40_mode9_setup_builds_nothing) {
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
    EXPECT(run_setup(*w, thug, blk, 1, 1, 9, 0));
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) EXPECT_EQ(static_cast<int>(slot_of(*w, blk, a, b).type), 1);
}

// ---- S40.5: the order build's works stanza sets the latch ----------------------------

// 0x556110's stanza (`if (!0x529470()) { 0x7265D0; 0x529450(1); 0x529420(1); vt+0xCC(4)
// }`) sets cell+0x40 bit 0, the recode's works_marked. Red at the base: S37 left it
// clear (both the size-1 build and the line / landmark stanza).
GOC_TEST(s40_order_build_sets_the_works_latch) {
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
    EXPECT(run_setup(*w, thug, blk, 2, 2, 3, 16));   // Cafe, size 1
    const Cell& c = slot_of(*w, blk, 2, 2);
    EXPECT_EQ(static_cast<int>(c.type), 3);
    EXPECT_EQ(static_cast<int>(c.works_state), 4);
    EXPECT(c.works_marked);
    EXPECT(run_setup(*w, thug, blk, 1, 3, 3, 96));   // Restaurant, the line
    for (int b = 1; b <= 3; ++b) EXPECT(slot_of(*w, blk, 1, b).works_marked);
}

// ---- S40.7: the churn's size-3 line is 0x552910's ----------------------------------

namespace {

// The block's inner 3x3 as fresh Lots on timer 0, nobody's.
void clear_inner(CityGrid& grid, std::size_t blk) {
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
            c.runner_gang = -1;
            c.premises.reset();
        }
}

bool linked(const Cell& c, const Cell& m) {
    return c.type == 3 && c.master_col == m.fine_col && c.master_row == m.fine_row;
}

}  // namespace

// 0x54FA60 case 3: the (1, 1) corner takes its clockwise line first, ring code 0 dir +1
// = (1,1), (2,1), (3,1), the master in the middle (0x552910). With (3, 1) on another
// timer it takes the counter-clockwise line (1,1), (1,2), (1,3) (dir -1). A business
// master on both lines builds nothing (no tolerated master). Red at the base: the
// churn built the column line (1,1)-(1,3) first and deleted one master in the way.
GOC_TEST(s40_churn_line_is_0x552910s) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& grid = const_cast<CityGrid&>(*w->grid());
    goc::data::EconState& st = const_cast<goc::data::EconState&>(*w->econ_state());
    const std::size_t blk = grid.width() + 1;
    goc::core::DefaultRng rng(7);
    clear_inner(grid, blk);
    EXPECT(goc::core::churn_line_build(grid, st, blk, 1, 1, 96, rng, nullptr));
    const Cell& m = grid.cell_at_slot(blk, 5 * 1 + 2);
    EXPECT_EQ(static_cast<int>(m.type), 3);
    EXPECT_EQ(static_cast<int>(m.biz_kind), 96);
    EXPECT(linked(grid.cell_at_slot(blk, 5 * 1 + 1), m));
    EXPECT(linked(grid.cell_at_slot(blk, 5 * 1 + 3), m));
    EXPECT_EQ(static_cast<int>(grid.cell_at_slot(blk, 5 * 2 + 1).type), 1);
    const std::uint32_t z = grid.block_zone(blk);
    EXPECT(z >= 15 && z <= 18);
    // Counter-clockwise when (3, 1) is on another timer.
    clear_inner(grid, blk);
    grid.cell_at_slot(blk, 5 * 1 + 3).closed_weeks = 2;
    EXPECT(goc::core::churn_line_build(grid, st, blk, 1, 1, 96, rng, nullptr));
    const Cell& m2 = grid.cell_at_slot(blk, 5 * 2 + 1);
    EXPECT_EQ(static_cast<int>(m2.type), 3);
    EXPECT(linked(grid.cell_at_slot(blk, 5 * 1 + 1), m2));
    EXPECT(linked(grid.cell_at_slot(blk, 5 * 3 + 1), m2));
    EXPECT_EQ(static_cast<int>(grid.cell_at_slot(blk, 5 * 1 + 2).type), 1);
    // A master on each line: nothing.
    clear_inner(grid, blk);
    grid.cell_at_slot(blk, 5 * 1 + 2).type = 3;
    grid.cell_at_slot(blk, 5 * 2 + 1).type = 3;
    EXPECT(!goc::core::churn_line_build(grid, st, blk, 1, 1, 96, rng, nullptr));
    EXPECT_EQ(static_cast<int>(grid.cell_at_slot(blk, 5 * 1 + 1).type), 1);
}

// ---- S40.1: the tip mark (person / keeper +0x24 bits 20..23) and the Bribe cover ---------

// 0x5AB3DA-0x5AB408: Minor Crimes item 0 (Bribe, +0x37C) is 2 when the +0x2AC plane
// is empty and its count +0x5D4 is 0; one bit uncovers it and nothing else. Red at the
// base: Bribe was never covered (no kStripItemBribe, no plane).
GOC_TEST(s40_bribe_item_follows_its_plane) {
    const StripCover c0 = goc::game::strip_cover_of(SetupSites{});
    EXPECT(goc::game::strip_item_covered(c0, 2, goc::game::kStripItemBribe));
    SetupSites s;
    s.bribe.reset(10, 10);
    s.bribe.set(3, 4);
    const StripCover c1 = goc::game::strip_cover_of(s);
    EXPECT(!goc::game::strip_item_covered(c1, 2, goc::game::kStripItemBribe));
    EXPECT(goc::game::strip_item_covered(c1, 2, goc::game::kStripItemIntimidate));
}

// The +0x2AC arm on Scene1: every newspaper org of city+0x44 lights its cell (no
// test), so Bribe is never covered in a stock scene; a civilian with the tip mark
// for the human lights his home cell, one for another gang does not; a keeper with
// the mark lights his shop.
GOC_TEST(s40_bribe_plane_lights_the_papers_and_the_marked) {
    rev3::BookRig b("s40_bribe");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const int h = b.human();
    const SetupSites s0 = planes(b);
    EXPECT(!b.world.newspaper_orgs().empty());
    for (const goc::core::NewspaperOrg& o : b.world.newspaper_orgs())
        EXPECT(s0.bribe.test(o.office_col, o.office_row));
    EXPECT(!goc::game::strip_cover_of(s0).bribe_covered);
    auto& all = const_cast<goc::core::EntityStore&>(b.world.entities()).all_mutable();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || e.raw_tag != 16 || !e.alive ||
            s0.bribe.test(e.home_col, e.home_row))
            continue;
        const Cell* hc = b.world.grid()->at(e.home_col, e.home_row);
        if (hc && hc->type != 7) civ = i;
    }
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    all[civ].tip_marks = static_cast<std::uint8_t>(1u << ((h + 1) % 4));
    EXPECT(!planes(b).bribe.test(all[civ].home_col, all[civ].home_row));
    all[civ].tip_marks = static_cast<std::uint8_t>(1u << h);
    EXPECT(planes(b).bribe.test(all[civ].home_col, all[civ].home_row));
    all[civ].tip_marks = 0;
    // A keeper's mark on his cell.
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    Cell* shop = nullptr;
    for (Cell& c : g.cells_mutable())
        if (c.type == 3 && c.master_col == 0xFFFF && !s0.bribe.test(c.fine_col, c.fine_row)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->occ_tip_marks = static_cast<std::uint8_t>(1u << h);
    EXPECT(planes(b).bribe.test(shop->fine_col, shop->fine_row));
}

// 0x70C6D0 L26: a man with the tip mark for the human passes the map's person gate.
GOC_TEST(s40_tip_marked_man_passes_the_person_gate) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = 16;
    e.gang = -1;
    e.alive = true;
    e.fine_col = 10;
    e.fine_row = 10;
    const bool before = goc::game::stage_person_ok(e, 2);
    e.tip_marks = 1u << 2;
    EXPECT(!before);
    EXPECT(goc::game::stage_person_ok(e, 2));
    e.tip_marks = 1u << 1;
    EXPECT(!goc::game::stage_person_ok(e, 2));
}

// The writers: a Bribe refusal whose target's +0x20 channel runs over 200 files the
// crime and marks the target for the briber's gang (0x4DD6A0 @0x4DD8AF); at 200 it
// files nothing and marks nothing. An Intimidate keeper's hard resist marks the shop
// (0x4DE030 @0x4DE340). Red at the base: no mark.
GOC_TEST(s40_refusals_that_file_mark_the_victim) {
    auto ow = scene1();
    if (!ow) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::core::World& w = *ow;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const std::size_t thug = find_gangster(w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    const auto G = static_cast<std::size_t>(g);
    const auto bit = static_cast<std::uint8_t>(1u << G);
    w.debug_set_gang_cash(G, 1000000);
    all[thug].intimidation = 100;
    all[thug].intelligence = 100;   // v14 = 200 <= the target's resistance 255
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].raw_tag == 16)
            civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    const auto bribe = [&] {
        EXPECT(park_near(w, civ, all[thug].fine_col, all[thug].fine_row));
        goc::core::Order o;
        o.kind = goc::core::OrderKind::BribePerson;
        o.target_index1 = static_cast<std::uint32_t>(civ) + 1;
        o.target_id = all[civ].id;
        o.money = 10;
        run_order(w, thug, o, 2000);
    };
    all[civ].attitude_hostility[G] = 255;
    all[civ].attitude_fear[G] = 0;
    all[civ].attitude_crime[G] = 200;
    bribe();
    EXPECT_EQ(static_cast<int>(all[civ].tip_marks), 0);
    all[civ].attitude_crime[G] = 201;
    bribe();
    EXPECT_EQ(static_cast<int>(all[civ].tip_marks), static_cast<int>(bit));
    // The keeper arm of Intimidate.
    CityGrid& grid = const_cast<CityGrid&>(*w.grid());
    auto& mv = w.movement();
    Cell* k = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied || c.premises) continue;
        if (c.master_col != 0xFFFF || c.racket_gang >= 0 || c.runner_gang >= 0 ||
            c.runner_entity != 0 || c.closed_weeks != 0)
            continue;
        bool pave = false;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx || dy) && mv.walkable(c.fine_col + dx, c.fine_row + dy)) pave = true;
        if (pave) {
            k = &c;
            break;
        }
    }
    EXPECT(k != nullptr);
    if (!k) return;
    k->occ_hostility[G] = 250;
    k->occ_fear[G] = 0;
    EXPECT(park_near(w, thug, k->fine_col, k->fine_row));
    goc::core::Order o;
    o.kind = goc::core::OrderKind::IntimidatePerson;
    o.dest_col = k->fine_col;
    o.dest_row = k->fine_row;
    run_order(w, thug, o, 2000);
    EXPECT_EQ(static_cast<int>(k->occ_tip_marks), static_cast<int>(bit));
}

// GOCS v79: the marks round-trip (persons and keeper cells).
GOC_TEST(s40_v79_tip_marks_round_trip) {
    auto ow = scene1();
    if (!ow) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::core::World& w = *ow;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].raw_tag == 16) civ = i;
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    all[civ].tip_marks = 0x5;
    CityGrid& g = const_cast<CityGrid&>(*w.grid());
    std::size_t ci = SIZE_MAX;
    for (std::size_t i = 0; i < g.cells().size(); ++i)
        if (g.cells()[i].type == 3) {
            ci = i;
            break;
        }
    EXPECT(ci != SIZE_MAX);
    if (ci == SIZE_MAX) return;
    g.cells_mutable()[ci].occ_tip_marks = 0xA;
    const std::string path =
        (std::filesystem::temp_directory_path() / "s40_v79.gocs").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    auto ow2 = scene1();
    EXPECT(ow2.has_value());
    if (!ow2) return;
    EXPECT(goc::core::load_world_state(*ow2, "Scene1", path));
    EXPECT_EQ(static_cast<int>(ow2->entities().all()[civ].tip_marks), 0x5);
    EXPECT_EQ(static_cast<int>(ow2->grid()->cells()[ci].occ_tip_marks), 0xA);
    std::filesystem::remove(path);
}
