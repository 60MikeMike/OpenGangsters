// (sweep 2026-11-11, file E1): economy, fire and police rules. One section per
// finding, E1-1 to E1-12 (E1-7 is retail's own behaviour, pinned here with no code
// change; E1-11 is in city_gen.cpp and has no section). The rule cases run on a
// one-block grid built here, so they need no install; the Scene1 cases skip without one.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/economy/lot_churn.h"
#include "core/entity/entity.h"
#include "core/fire/appearance_gen.h"
#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/police/payroll.h"
#include "core/police/raid_squad.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/econ_state.h"
#include "test_framework.h"

namespace rev6_test {

using goc::core::Cell;
using goc::core::CellClass;
using goc::core::CityGrid;

// bw x bh blocks of vacant Lots, dense block-major, sub = 5 * row + col. Every Lot's
// develop timer is `timer` (200 = parked for the whole test).
inline CityGrid lot_blocks(std::uint32_t bw, std::uint32_t bh, std::uint8_t timer) {
    std::vector<Cell> cells(static_cast<std::size_t>(bw) * bh * 25);
    for (std::uint32_t by = 0; by < bh; ++by)
        for (std::uint32_t bx = 0; bx < bw; ++bx)
            for (int sub = 0; sub < 25; ++sub) {
                Cell& c = cells[(static_cast<std::size_t>(by) * bw + bx) * 25 +
                                static_cast<std::size_t>(sub)];
                c.type = 1;
                c.kind_code = 1;
                c.cls = CellClass::Lot;
                c.fine_col = static_cast<std::uint16_t>(bx * 5 + sub % 5);
                c.fine_row = static_cast<std::uint16_t>(by * 5 + sub / 5);
                c.levels.assign(1, 1);
                c.level_lifts.assign(1, 0);
                c.closed_weeks = timer;
            }
    CityGrid g = CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
    return g;
}

// The stock record partition (1.3): 117 commercial, 33 industrial,
// Empty Land 150, 151, Warehouse 152, 3 charity, 14 municipal, residential 170. Every
// record is a size-1 business any land value takes, with demand to spare.
inline goc::data::EconState stock_shaped_econ() {
    goc::data::EconState st;
    st.records.resize(171);
    st.group_counts = {117, 33, 1, 1, 1, 3, 14, 1};
    st.group_starts = {0, 117, 150, 151, 152, 153, 156, 170};
    for (goc::data::EconRecord& r : st.records) {
        r.size = 1;
        r.lv_min = 0;
        r.lv_max = 255;
        r.city_capacity = 64000;
        r.float_max = 100;
    }
    return st;
}

inline Cell& make_master(CityGrid& g, std::size_t blk, int sub, int kind) {
    Cell& c = g.cell_at_slot(blk, sub);
    c.type = 3;
    c.kind_code = 3;
    c.cls = CellClass::Business;
    c.biz_kind = static_cast<std::uint8_t>(kind);
    c.occupied = 1;
    c.biz_till = 100;
    c.closed_weeks = 0;
    return c;
}

// A linked footprint part as the stock scenes, city_gen and the large builders stamp
// it: its own kind byte is 0x80 (all 29,869 parts of Scene1-10 carry 0x80).
inline Cell& make_part(CityGrid& g, std::size_t blk, int sub, const Cell& master) {
    Cell& c = g.cell_at_slot(blk, sub);
    c.type = master.type;
    c.kind_code = 3;
    c.cls = CellClass::BusinessB;
    c.master_col = master.fine_col;
    c.master_row = master.fine_row;
    c.biz_kind = 0x80;
    c.closed_weeks = 0;
    return c;
}

struct Rig {
    CityGrid grid;
    goc::data::EconState econ;
    goc::core::EntityStore entities;
    goc::core::FireSystem fire;
    std::vector<goc::core::GangDef> gangs;
    goc::core::DefaultRng rng{5};

    explicit Rig(std::uint8_t timer = 200)
        : grid(lot_blocks(1, 1, timer)), econ(stock_shaped_econ()) {}

    goc::core::FireContext ctx() {
        goc::core::FireContext fc;
        fc.grid = &grid;
        fc.entities = &entities;
        fc.econ = &econ;
        return fc;
    }
    // One weekly rollover in World's order: the block churn, the fire pre-pass, the
    // works countdown, the ruins mark and raze, the fire post-pass (world.cpp
    // run_weekly_economy, then the "fire system" stanza).
    goc::core::ChurnStats rollover() {
        const goc::core::ChurnStats cs =
            goc::core::weekly_lot_churn(grid, econ, rng);
        const goc::core::FireContext fc = ctx();
        fire.weekly_pre_works(fc, rng);
        goc::core::weekly_works_pass(grid, gangs, nullptr);
        fire.weekly_ruins_mark(fc);   // W6: 0x527640's state-3 arm, then 0x557A40's raze (World's order)
        fire.weekly_ruins_raze(fc);
        fire.weekly_post_works(fc, rng);
        return cs;
    }
};

inline std::optional<goc::core::World> scene1_world() {
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

inline goc::core::FireContext world_fire_ctx(goc::core::World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

}  // namespace rev6_test

// ---------------------------------------------------------------------------
// E1-1: the ruins Lot keeps the burn (works weeks and state 3, 0x557AF0's copy), the
// churn's develop gate reads only the timer and the occupier (0x5511A0 case 0), and
// the master init kept whatever works fields the Lot carried. A blaze with five or
// more weeks to run (a bomb on any size-3 or larger shop: 5 to 8 weeks, 0x627F90)
// outlasts the 4-week rubble cooldown, so the Lot was built on in the churn and burned
// down again by the fire pre-pass of the same rollover. Retail builds a fresh cell
// object (0x54FA60: new + ctor 0x626520, whose base ctor 0x523FD0 zeroes +0x34, +0x35
// and the +0x38 state bits), so the new business starts with no works at all.
GOC_TEST(rev6_e1_1_business_built_on_a_burning_ruin_starts_clean) {
    rev6_test::Rig rig;
    rig.grid.set_block_zone(0, 15);          // commercial: the picker takes a grp0 kind
    rig.grid.set_block_last_biz(0, 0);       // the LV rescale stays out of this case
    goc::core::Cell& shop = rev6_test::make_master(rig.grid, 0, 6, 5);
    rig.econ.records[5].number_present = 64;
    shop.works_state = 3;                    // blazing, seven weeks to run
    shop.works_weeks = 7;
    shop.fire_flags = 1;

    // Rollover 1: an independent blazing master collapses into a ruins Lot that keeps
    // burning (4-week cooldown, the works pass counts the burn down from 7).
    rig.rollover();
    EXPECT_EQ(static_cast<int>(shop.type), 1);
    EXPECT_EQ(static_cast<int>(shop.closed_weeks), 4);
    EXPECT_EQ(static_cast<int>(shop.works_state), 3);
    EXPECT_EQ(static_cast<int>(shop.works_weeks), 6);
    EXPECT_EQ(rig.econ.records[5].number_present, 0);

    // Rollovers 2-4: the cooldown runs down, the rubble still burns.
    for (int wk = 2; wk <= 4; ++wk) {
        const goc::core::ChurnStats cs = rig.rollover();
        EXPECT_EQ(cs.develops, 0);
        EXPECT_EQ(static_cast<int>(shop.type), 1);
    }
    EXPECT_EQ(static_cast<int>(shop.closed_weeks), 1);
    EXPECT_EQ(static_cast<int>(shop.works_weeks), 3);

    // Rollover 5: the cooldown ends and the churn builds on the Lot (retail's gate has
    // no works test). The new business is a fresh cell: no works, no fire, and the fire
    // pre-pass of this same rollover leaves it standing.
    const goc::core::ChurnStats cs = rig.rollover();
    EXPECT_EQ(cs.develops, 1);
    EXPECT_EQ(static_cast<int>(shop.type), 3);
    EXPECT_EQ(static_cast<int>(shop.works_state), 0);
    EXPECT_EQ(static_cast<int>(shop.works_weeks), 0);
    EXPECT_EQ(static_cast<int>(shop.fire_flags), 0);
    EXPECT(!shop.works_marked);
    EXPECT_EQ(rig.fire.stats().ruins, 0);
    EXPECT_EQ(rig.econ.records[shop.biz_kind].number_present, 64);
    std::printf("  rebuilt as kind %d, works %d/%d, ruins this pass %d\n",
                shop.biz_kind, shop.works_state, shop.works_weeks,
                rig.fire.stats().ruins);
}

// ---------------------------------------------------------------------------
// E1-2: the footprint rule 0x558D00 compares kind(trigger) with kind(cell) through
// vt+0x12C, and a linked part's getter 0x6B7600 returns its MASTER's kind. The port
// compared the part's own byte, which is 0x80 on every part the stock scenes, city_gen
// and the large builders carry, so no part ever joined its master's footprint: the
// blast's occupant test, the state-3 spread and the completion re-roll reached the
// master cell alone.
GOC_TEST(rev6_e1_2_linked_parts_belong_to_their_masters_footprint) {
    rev6_test::Rig rig;
    goc::core::Cell& shop = rev6_test::make_master(rig.grid, 0, 11, 5);   // (1,2)
    shop.occupied = 0;                       // no keeper: deaths count occupants only
    shop.runner_gang = 0;                    // gang-run: rebuilds, never ruins
    rig.econ.records[5].size = 3;
    goc::core::Cell& west = rev6_test::make_part(rig.grid, 0, 6, shop);    // (1,1)
    goc::core::Cell& east = rev6_test::make_part(rig.grid, 0, 16, shop);   // (1,3)

    // A passer-by (tag 16, flat defence 32) inside the west part.
    goc::core::Entity walker;
    walker.kind = goc::core::EntityKind::Person;
    walker.raw_tag = 16;
    walker.fine_col = west.fine_col;
    walker.fine_row = west.fine_row;
    rig.entities.add(walker);

    // A bomb on the master cell: the master forwards the event to every part
    // (0x627700), so the man in the west part faces the blast.
    const goc::core::FireContext fc = rig.ctx();
    rig.fire.cell_violence_event(fc, shop.fine_col, shop.fine_row, /*bomb*/ 1, 0,
                                 rig.rng);
    EXPECT_EQ(static_cast<int>(shop.works_state), 3);
    EXPECT_EQ(rig.fire.stats().deaths, 1);
    EXPECT(!rig.entities.all()[0].alive || rig.entities.all()[0].burning);

    // The weekly pre-pass masks the whole structure (0x558D00 tail on every marked
    // cell), not the master alone.
    rig.fire.weekly_pre_works(fc, rig.rng);
    EXPECT_EQ(rig.fire.stats().spreads, 3);
    EXPECT(shop.tile_skip_mask != 0);
    EXPECT(west.tile_skip_mask != 0);
    EXPECT(east.tile_skip_mask != 0);
    EXPECT_EQ(static_cast<int>(west.fire_flags), static_cast<int>(shop.fire_flags));

    // A Lot and a neighbouring master of the same kind stay outside it.
    EXPECT_EQ(static_cast<int>(rig.grid.cell_at_slot(0, 7).tile_skip_mask), 0);
}

GOC_TEST(rev6_e1_2_scene1_blaze_spreads_through_a_stock_building) {
    auto w = rev6_test::scene1_world();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    // The first independent type-3 master with at least two linked parts.
    goc::core::Cell* shop = nullptr;
    int parts = 0;
    for (goc::core::Cell& c : grid.cells_mutable()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.runner_gang >= 0 ||
            c.works_weeks != 0 || c.premises || c.biz_kind == 0x80)
            continue;
        const std::size_t blk = grid.cell_index_of(c) / 25;
        int n = 0;
        for (int sub = 0; sub < 25; ++sub) {
            const goc::core::Cell& p = grid.cell_at_slot(blk, sub);
            if (p.master_col == c.fine_col && p.master_row == c.fine_row) ++n;
        }
        if (n >= 2) { shop = &c; parts = n; break; }
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    goc::core::DefaultRng rng(5);
    const goc::core::FireContext fc = rev6_test::world_fire_ctx(*w);
    const int kind = shop->biz_kind;         // the ruins below reset the byte
    w->fire().cell_violence_event(fc, shop->fine_col, shop->fine_row, 1, 0, rng);
    EXPECT_EQ(static_cast<int>(shop->works_state), 3);
    w->debug_run_fire_week();
    std::printf("  kind %d at (%u,%u): %d parts, %d cells masked\n", kind,
                shop->fine_col, shop->fine_row, parts, w->fire().stats().spreads);
    EXPECT_EQ(w->fire().stats().spreads, parts + 1);
}

// ---------------------------------------------------------------------------
// E1-3: block+0x6E (the business count at the last churn) is 0 in a generated city.
// Retail's generator allocates every block through the ctor 0x545890, which zeroes it
// (@0x545896); the only other writers are the scenario loader (header byte 2) and the
// churn's own rescale, which never runs while the byte is 0. from_generated seeded it
// with the placed master count (type-5 cells included), which switched the land-value
// rescale on in every generated city: a block that lost its only business went to land
// value 0 and stayed there.
GOC_TEST(rev6_e1_3_generated_city_starts_with_no_business_count) {
    rev6_test::Rig rig;
    rev6_test::make_master(rig.grid, 0, 6, 5);
    // Rebuild the grid from its own cells, as the generator hands them over.
    std::vector<goc::core::Cell> cells = rig.grid.cells();
    goc::core::CityGrid grid =
        goc::core::CityGrid::from_generated(1, 1, std::move(cells), {}, {});
    EXPECT_EQ(static_cast<int>(grid.block_last_biz(0)), 0);

    // The block's one business goes broke and is demolished: the land value stays.
    goc::data::EconState econ = rev6_test::stock_shaped_econ();
    econ.records[5].number_present = 64;
    grid.cell_at_slot(0, 6).biz_till = -5;
    goc::core::DefaultRng rng(5);
    const goc::core::ChurnStats cs = goc::core::weekly_lot_churn(grid, econ, rng);
    EXPECT_EQ(cs.demolitions, 1);
    EXPECT_EQ(static_cast<int>(grid.cell_at_slot(0, 6).type), 1);
    EXPECT_EQ(static_cast<int>(grid.cell_at_slot(0, 12).land_value), 58);
    EXPECT_EQ(static_cast<int>(grid.block_last_biz(0)), 0);

    // The rescale itself is unchanged where the byte is set (a loaded Scene10 block).
    rev6_test::Rig live;
    rev6_test::make_master(live.grid, 0, 6, 5).biz_till = -5;
    live.econ.records[5].number_present = 64;
    live.grid.set_block_last_biz(0, 2);
    (void)goc::core::weekly_lot_churn(live.grid, live.econ, live.rng);
    EXPECT_EQ(static_cast<int>(live.grid.cell_at_slot(0, 12).land_value), 0);
    EXPECT_EQ(static_cast<int>(live.grid.block_last_biz(0)), 0);
}

// ---------------------------------------------------------------------------
// E1-4: Economics row 128 (0x80) is a real industrial business ("Engineers"; 16
// masters across Scene1-10, 2 in Scene1). The damage twin 0x627F90 indexes the record
// by the cell's kind byte with no test on it; the port read 0x80 as "no kind" and gave
// a bombed kind-128 business no works, no repair bill, no fire and no ruins.
GOC_TEST(rev6_e1_4_kind_128_business_takes_blast_damage) {
    rev6_test::Rig rig;
    goc::core::Cell& works = rev6_test::make_master(rig.grid, 0, 6, 128);
    goc::core::Cell& other = rev6_test::make_master(rig.grid, 0, 8, 5);
    const goc::core::FireContext fc = rig.ctx();
    rig.fire.cell_violence_event(fc, other.fine_col, other.fine_row, 1, 0, rig.rng);
    rig.fire.cell_violence_event(fc, works.fine_col, works.fine_row, 1, 0, rig.rng);
    EXPECT_EQ(static_cast<int>(other.works_state), 3);
    EXPECT_EQ(static_cast<int>(works.works_state), 3);
    // Size 1: 10 * 4 * (32 + 63) * (80..100) / 102400 + 1 = 3 or 4 weeks.
    EXPECT(works.works_weeks >= 3 && works.works_weeks <= 4);
    std::printf("  kind 128: state %d, %d weeks; kind 5: state %d, %d weeks\n",
                works.works_state, works.works_weeks, other.works_state,
                other.works_weeks);
}

GOC_TEST(rev6_e1_4_scene1_engineers_take_blast_damage) {
    auto w = rev6_test::scene1_world();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    int masters = 0, started = 0;
    goc::core::DefaultRng rng(5);
    const goc::core::FireContext fc = rev6_test::world_fire_ctx(*w);
    for (goc::core::Cell& c : grid.cells_mutable()) {
        if (c.type != 3 || c.biz_kind != 0x80 || c.master_col != 0xFFFF) continue;
        ++masters;
        w->fire().cell_violence_event(fc, c.fine_col, c.fine_row, 1, 0, rng);
        if (c.works_state == 3 && c.works_weeks > 0) ++started;
    }
    std::printf("  Scene1 kind-128 masters: %d, works started on %d\n", masters, started);
    EXPECT_EQ(masters, 2);
    EXPECT_EQ(started, masters);
}

// ---------------------------------------------------------------------------
// E1-5: "bought land never develops" is the churn's test on the Lot it starts from
// (0x5511A0 case 0: timer 0 and no occupier). The other Lots a size-3 line or a
// size-8/9 block build takes are tested for type and timer only (0x54FA60), destroyed
// and replaced by fresh cell objects, so retail does build over a neighbour's bought
// Lot and the new building is nobody's. The port kept the Lot's gang binding through
// the build: the gang found itself running (and paying for) a business or a warehouse
// it never set up.
GOC_TEST(rev6_e1_5_line_build_over_bought_land_is_not_gang_run) {
    rev6_test::Rig rig;
    rig.grid.set_block_zone(0, 15);
    rig.grid.set_block_last_biz(0, 0);
    for (int k = 0; k < 117; ++k) rig.econ.records[static_cast<std::size_t>(k)].size = 3;
    // The line through the corner (1,1): slots 6, 11, 16. The corner is free land
    // whose cooldown has ended; the middle Lot was bought by gang 0.
    goc::core::Cell& corner = rig.grid.cell_at_slot(0, 6);
    goc::core::Cell& middle = rig.grid.cell_at_slot(0, 11);
    goc::core::Cell& far_end = rig.grid.cell_at_slot(0, 16);
    corner.closed_weeks = 0;
    middle.closed_weeks = 0;
    far_end.closed_weeks = 0;
    middle.runner_gang = 0;
    middle.known_mask = 1;

    const goc::core::ChurnStats cs =
        goc::core::weekly_lot_churn(rig.grid, rig.econ, rig.rng);
    EXPECT_EQ(cs.develops, 1);
    int masters = 0;
    for (goc::core::Cell* c : {&corner, &middle, &far_end}) {
        EXPECT_EQ(static_cast<int>(c->type), 3);
        EXPECT_EQ(static_cast<int>(c->runner_gang), -1);
        EXPECT_EQ(c->runner_entity, 0u);
        if (c->master_col == 0xFFFF) {
            ++masters;
            EXPECT_EQ(static_cast<int>(c->occupied), 1);   // the new shopkeeper
        }
    }
    EXPECT_EQ(masters, 1);

    // The gate on the starting Lot is unchanged: bought land is never the anchor.
    rev6_test::Rig own;
    own.grid.set_block_zone(0, 15);
    own.grid.cell_at_slot(0, 6).closed_weeks = 0;
    own.grid.cell_at_slot(0, 6).runner_gang = 0;
    EXPECT_EQ(goc::core::weekly_lot_churn(own.grid, own.econ, own.rng).develops, 0);
    EXPECT_EQ(static_cast<int>(own.grid.cell_at_slot(0, 6).type), 1);
    EXPECT_EQ(static_cast<int>(own.grid.cell_at_slot(0, 6).runner_gang), 0);
}

GOC_TEST(rev6_e1_5_block_build_over_bought_land_is_not_gang_run) {
    rev6_test::Rig rig;
    rig.grid.set_block_zone(0, 10);          // warehouse zone: kind = grp4 start
    rig.grid.set_block_last_biz(0, 0);
    rig.econ.records[152].size = 9;
    rig.grid.cell_at_slot(0, 6).closed_weeks = 0;    // the anchor, free land
    rig.grid.cell_at_slot(0, 13).runner_gang = 1;    // a bought Lot in the ring

    const goc::core::ChurnStats cs =
        goc::core::weekly_lot_churn(rig.grid, rig.econ, rig.rng);
    EXPECT_EQ(cs.large_builds, 1);
    for (int row = 1; row <= 3; ++row)
        for (int col = 1; col <= 3; ++col) {
            const goc::core::Cell& c = rig.grid.cell_at_slot(0, 5 * row + col);
            EXPECT_EQ(static_cast<int>(c.type), 6);
            EXPECT_EQ(static_cast<int>(c.runner_gang), -1);
        }
}

// ---------------------------------------------------------------------------
// E1-6: a master that carries a gang's illegal premises (the recode's overlay; retail
// keeps a premises in a type-2 cell of its own) was demolished by the churn like any
// broke business, and the premises rode along on the vacant Lot with no host: it kept
// its place in the illegal table and re-appeared inside whatever was built there next.
// Retail's churn never demolishes a premises cell (0x5511A0 case 1 runs its money and
// nothing else; the size-3 and block builders take Lots and type-3/9 masters only).
// CHOICE (retail has no cell that is both): the churn treats a premises-bearing master
// as the premises cell it stands for. It is not demolished on a negative till, is not
// the one deletable master of a line, and makes a block's inner ring unclearable.
GOC_TEST(rev6_e1_6_churn_leaves_a_premises_bearing_master_standing) {
    const auto with_front = [](goc::core::Cell& c) {
        goc::core::CellPremises pr;
        pr.ill_type = 12;                    // a speakeasy of gang 0
        pr.owner_gang = 0;
        c.premises = pr;
    };
    {   // The till test.
        rev6_test::Rig rig;
        goc::core::Cell& host = rev6_test::make_master(rig.grid, 0, 6, 5);
        goc::core::Cell& plain = rev6_test::make_master(rig.grid, 0, 8, 7);
        rig.econ.records[5].number_present = 64;
        rig.econ.records[7].number_present = 64;
        host.biz_till = -5;
        plain.biz_till = -5;
        with_front(host);
        const goc::core::ChurnStats cs =
            goc::core::weekly_lot_churn(rig.grid, rig.econ, rig.rng);
        EXPECT_EQ(cs.demolitions, 1);                        // the plain one only
        EXPECT_EQ(static_cast<int>(plain.type), 1);
        EXPECT_EQ(static_cast<int>(host.type), 3);
        EXPECT(host.premises.has_value());
        EXPECT_EQ(rig.econ.records[5].number_present, 64);
        EXPECT(!goc::core::demolish_master(rig.grid, rig.econ,
                                           rig.grid.cell_index_of(host)));
    }
    {   // No Lot anywhere carries a premises after the churn.
        rev6_test::Rig rig;
        goc::core::Cell& host = rev6_test::make_master(rig.grid, 0, 6, 5);
        rig.econ.records[5].number_present = 64;
        host.biz_till = -5;
        with_front(host);
        (void)goc::core::weekly_lot_churn(rig.grid, rig.econ, rig.rng);
        for (const goc::core::Cell& c : rig.grid.cells())
            EXPECT(!(c.type == 1 && c.premises.has_value()));
    }
    {   // A block build does not clear a ring that holds one.
        rev6_test::Rig rig;
        rig.grid.set_block_zone(0, 10);
        rig.econ.records[152].size = 9;
        goc::core::Cell& host = rev6_test::make_master(rig.grid, 0, 12, 5);
        with_front(host);
        rig.grid.cell_at_slot(0, 6).closed_weeks = 0;
        const goc::core::ChurnStats cs =
            goc::core::weekly_lot_churn(rig.grid, rig.econ, rig.rng);
        EXPECT_EQ(cs.large_builds, 0);
        EXPECT_EQ(cs.skipped_large, 1);
        EXPECT_EQ(static_cast<int>(host.type), 3);
        EXPECT(host.premises.has_value());
    }
}

// ---------------------------------------------------------------------------
// E1-7 (pins, no code change): the lawyer's police payroll keeps retail's shape. The
// sweep read two things as faults; both are what retail's code does.
//   - A dead officer stays on the retainer list and is paid. The weekly retainer
//     0x75DA90 walks the lawyer's +0xCC nodes with no test of the officer's fate, and
//     the only unlink, 0x75D6E0, is called by the AI's dismissal 0x4B4AE0, the F.B.I.
//     crackdown 0x4F6750 and the book's dismiss 0x686B90 / 0x686CA0 / 0x687630: none
//     of them is a death path.
//   - Officers keep flag A (+0x90 bit g) after the lawyer is gone. His destructor
//     0x75C660 frees the nodes and never calls the clear 0x51B390, whose only callers
//     are 0x75D6E0 and 0x75DA90. The flag still buys the +64 of the sighting gate
//     0x7496F0, and 0x75D3B0 refuses to enlist a flagged officer a second time.
GOC_TEST(rev6_e1_7_dead_officer_stays_on_the_retainer_list) {
    using goc::core::Entity;
    goc::core::EntityStore store;
    Entity lawyer;
    lawyer.kind = goc::core::EntityKind::Person;
    lawyer.raw_tag = 27;
    lawyer.gang = 2;
    store.add(lawyer);
    for (int k = 0; k < 2; ++k) {
        Entity cop;
        cop.kind = goc::core::EntityKind::Person;
        cop.raw_tag = 17;
        store.add(cop);
    }
    auto& all = store.all_mutable();
    EXPECT(goc::core::payroll_enlist(all[0], 1, store));
    EXPECT(goc::core::payroll_enlist(all[0], 2, store));
    all[1].alive = false;                    // the first officer is shot dead

    // Two weeks on an ample treasury: both fees are booked, the dead man's included,
    // and nothing leaves the list.
    for (int wk = 0; wk < 2; ++wk) {
        EXPECT_EQ(goc::core::payroll_weekly_retainer(all[0], 100000, store), 2ll * 114);
        EXPECT_EQ(all[0].payroll.size(), 2u);
    }
    EXPECT_EQ(all[0].payroll[0].officer_index1, 2u);
    EXPECT(goc::core::on_payroll_of(all[1], 2));
}

GOC_TEST(rev6_e1_7_officers_keep_flag_a_after_the_lawyer_leaves) {
    using goc::core::Entity;
    goc::core::EntityStore store;
    for (int k = 0; k < 3; ++k) {            // lawyer, officer, the next lawyer
        Entity e;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = static_cast<std::uint8_t>(k == 1 ? 17 : 27);
        e.gang = k == 1 ? -1 : 2;
        store.add(e);
    }
    std::vector<goc::core::GangDef> gangs(3);
    gangs[2].active = true;
    gangs[2].cash = 100000;
    gangs[2].attorney_index1 = 1;
    auto& all = store.all_mutable();
    EXPECT(goc::core::payroll_enlist(all[0], 1, store));

    // A week with the lawyer: the finance core books the fee (wages lane only).
    std::vector<goc::core::GangLedger> led;
    goc::core::weekly_finance_pass(gangs, store, nullptr, nullptr, nullptr, &led, 0);
    EXPECT_EQ(static_cast<long long>(led[2].wages_paid), 114ll);

    // The lawyer is killed. No retainer is booked without him (0x6CFB30 pays it
    // through gang+0x48C only), and the officer's flag is still set.
    all[0].alive = false;
    gangs[2].ledger = goc::core::GangLedger{};   // the rollover's reset
    goc::core::weekly_finance_pass(gangs, store, nullptr, nullptr, nullptr, &led, 0);
    EXPECT_EQ(static_cast<long long>(led[2].wages_paid), 0ll);
    EXPECT(goc::core::on_payroll_of(all[1], 2));

    // The flag still makes him look away (suspicion 127 + hostility 64 < fear 128 +
    // 64), and the gang's next lawyer cannot put him on a list again.
    Entity suspect;
    suspect.kind = goc::core::EntityKind::Person;
    suspect.gang = 2;
    suspect.suspicion = 127;
    EXPECT(goc::core::police_sighting_ignores(all[1], suspect));
    gangs[2].attorney_index1 = 3;
    EXPECT(!goc::core::payroll_enlist(all[2], 1, store));
    EXPECT(all[2].payroll.empty());
}

// ---------------------------------------------------------------------------
// E1-8: JusticeSystem::clear() runs at every scene load on the one reused World and
// left the week's press arrests and the queued chief strikes behind, so a new game's
// first paper could print the last game's arrest. (The chiefs' posts are set by
// World::load ahead of this call and are not cleared here.)
GOC_TEST(rev6_e1_8_justice_clear_drops_press_arrests_and_chief_hits) {
    goc::core::JusticeSystem js;
    js.news_arrests().push_back({7, 3});
    js.chief_struck(0);
    js.chief_struck(1);
    js.set_chief_post(0, 96, 52);
    js.clear();
    EXPECT(js.news_arrests().empty());
    EXPECT_EQ(js.take_chief_hits(), 0u);
    EXPECT_EQ(js.chief_post(0).col, 96);     // the loader's, kept
}

// ---------------------------------------------------------------------------
// E1-9: the squads' stagger clock rides the save (GOCS v20) but clear() left it
// running, so a scene loaded second pumped its raid squads on a different phase than
// the same scene loaded first.
GOC_TEST(rev6_e1_9_raid_squad_clear_resets_the_pump_clock) {
    goc::core::PoliceRaidSquads squads;
    goc::core::EntityStore entities;
    goc::core::OrderSystem orders;
    orders.bind(entities);
    for (int i = 0; i < 5; ++i) squads.tick(entities, orders, 12000);
    EXPECT_EQ(squads.pump_tick(), 5u);
    squads.clear();
    EXPECT_EQ(squads.pump_tick(), 0u);
    EXPECT_EQ(squads.next_id(), 1u);
}

// ---------------------------------------------------------------------------
// E1-10: the tick's compaction move-assigned a squad onto itself whenever no earlier
// squad had been dropped. That leaves a std::vector in an unspecified state by the
// standard; libstdc++ empties it (the squad would lose its members), MSVC's checks for
// self and keeps it. This pin holds on both: squads that are not dropped keep their
// rosters. It cannot fail on the MSVC build this project ships from.
GOC_TEST(rev6_e1_10_raid_squads_keep_their_rosters_through_a_tick) {
    goc::core::EntityStore entities;
    for (int i = 0; i < 6; ++i) {
        goc::core::Entity cop;
        cop.kind = goc::core::EntityKind::Person;
        cop.raw_tag = 17;
        cop.fine_col = static_cast<std::uint16_t>(10 + i);
        cop.fine_row = 10;
        entities.add(cop);
    }
    goc::core::OrderSystem orders;
    orders.bind(entities);
    std::vector<goc::core::RaidSquad> made(2);
    for (int s = 0; s < 2; ++s) {
        made[static_cast<std::size_t>(s)].id = static_cast<std::uint32_t>(s + 1);
        made[static_cast<std::size_t>(s)].phase = goc::core::RaidSquadPhase::Execute;
        for (int k = 0; k < 3; ++k) {
            goc::core::RaidSquadMember m;
            m.index1 = static_cast<std::uint32_t>(s * 3 + k + 1);
            made[static_cast<std::size_t>(s)].members.push_back(m);
        }
    }
    goc::core::PoliceRaidSquads squads;
    squads.restore(std::move(made), 3, 0);
    for (int i = 0; i < 40; ++i) squads.tick(entities, orders, 12000);
    EXPECT_EQ(squads.squads().size(), 2u);
    for (const goc::core::RaidSquad& sq : squads.squads()) {
        EXPECT_EQ(sq.members.size(), 3u);
        if (sq.members.size() == 3)
            EXPECT_EQ(sq.members[2].index1, (sq.id - 1) * 3 + 3);
    }
}

// ---------------------------------------------------------------------------
// E1-12: the derived registry stores a template's variant group as one byte and
// wrote `groups.size() & 0xFF`, so the 257th template with a body pointed at group 0
// (another building's floors); the cap written after it compared a byte with a count
// above 255 and could not fire. Templates past the 256th group now carry no variant.
GOC_TEST(rev6_e1_12_derived_registry_never_aliases_a_variant_group) {
    // 300 cells, each its own three-level template t = 1..300 with middle 1000 + t
    // and roof 2000 + t.
    goc::core::CityGrid grid = rev6_test::lot_blocks(4, 3, 200);
    std::uint16_t t = 0;
    for (goc::core::Cell& c : grid.cells_mutable()) {
        ++t;
        c.levels = {t, static_cast<std::uint16_t>(1000 + t),
                    static_cast<std::uint16_t>(2000 + t)};
        c.level_lifts = {0, 2, 4};
    }
    const goc::core::AppearanceRegistry reg =
        goc::core::AppearanceRegistry::derive_from_grid(grid);
    EXPECT_EQ(reg.templates.size(), 301u);
    EXPECT(reg.groups.size() <= 256u);
    int with_variant = 0, wrong = 0;
    for (std::size_t i = 1; i < reg.templates.size(); ++i) {
        const goc::core::AppearanceTemplate& tpl = reg.templates[i];
        if (tpl.variants.empty()) continue;
        ++with_variant;
        const std::size_t g = tpl.variants[0];
        if (g >= reg.groups.size() || reg.groups[g].tab0.size() != 1 ||
            static_cast<std::size_t>(reg.groups[g].tab0[0]) != 1000 + i ||
            reg.groups[g].tab2.size() != 1 ||
            static_cast<std::size_t>(reg.groups[g].tab2[0]) != 2000 + i)
            ++wrong;
    }
    std::printf("  %d templates carry a variant, %d point at another's group\n",
                with_variant, wrong);
    EXPECT_EQ(with_variant, 256);
    EXPECT_EQ(wrong, 0);
}
