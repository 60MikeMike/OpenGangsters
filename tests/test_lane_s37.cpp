// (wave 35): UI-SETUP-B (2) the illegal settle's type-2 premises
// cell and its front, (3) the size 3 / 8 / 9 legal builds, and the rest of
// 0x5AB220's strip covers. "S37".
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
#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/setup_cover.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::core::Cell;
using goc::core::CityGrid;
using goc::game::SetupSites;
using goc::game::StripCover;

const Cell* master_of(const CityGrid& g, int x, int y) {
    const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = g.at(c->master_col, c->master_row);
    return c;
}

SetupSites planes(rev3::BookRig& b) {
    return goc::game::build_setup_sites(*b.world.grid(), b.world.entities().all(), b.human(),
                                        &b.world.movement().walk_quad_rows());
}

// The masks of a SetupSites, sized and empty.
SetupSites empty_sites(int w, int h) {
    SetupSites s;
    for (goc::game::SiteMask* m :
         {&s.ill, &s.s1, &s.s3, &s.s8, &s.s9, &s.held, &s.exp, &s.buy, &s.adjust, &s.patrol,
          &s.ambush, &s.go_to, &s.explore, &s.run, &s.collect, &s.guard, &s.extort})
        m->reset(w, h);
    return s;
}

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

// A block-centre Lot whose LV fits one of the first ten illegal kinds.
Cell* centre_lot_for(goc::core::World& w, int* kind) {
    CityGrid& g = const_cast<CityGrid&>(*w.grid());
    const auto& recs = w.econ_state()->illegal_records;
    for (Cell& c : g.cells_mutable()) {
        if (c.type != 1 || c.fine_col % 5 != 2 || c.fine_row % 5 != 2 || c.premises) continue;
        for (int k = 0; k < 10 && static_cast<std::size_t>(k) < recs.size(); ++k)
            if (c.land_value >= recs[static_cast<std::size_t>(k)].lv_min &&
                c.land_value <= recs[static_cast<std::size_t>(k)].lv_max) {
                *kind = k;
                return &c;
            }
    }
    return nullptr;
}

}  // namespace

// ---- 0x5AB220's strip covers ------------------------------------------------------

// 0x5AB2BA-0x5AB438: with every plane empty, the Business strip's Run /
// Collect / Adjust, the Personnel strip's Guard / Patrol / Explore and Minor
// Crimes' item 1 are covered (state 2); Donate, Recruit, Go to, Extort, Raid,
// Kidnap (single player) and every Violent Crimes item never are. Red at the
// base: only Buy / Set Up / Export were ever covered.
GOC_TEST(s37_strip_items_covered_when_their_planes_are_empty) {
    const StripCover c = goc::game::strip_cover_of(SetupSites{});
    EXPECT(goc::game::strip_item_covered(c, 0, 2));   // Run
    EXPECT(goc::game::strip_item_covered(c, 0, 3));   // Collect
    EXPECT(goc::game::strip_item_covered(c, 0, 4));   // Adjust
    EXPECT(!goc::game::strip_item_covered(c, 0, 6));  // Donate +0x372 = 0
    EXPECT(goc::game::strip_item_covered(c, 1, 0));   // Guard
    EXPECT(goc::game::strip_item_covered(c, 1, 1));   // Patrol
    EXPECT(goc::game::strip_item_covered(c, 1, 2));   // Explore
    EXPECT(!goc::game::strip_item_covered(c, 1, 3));  // Recruit +0x377 = 0
    EXPECT(!goc::game::strip_item_covered(c, 1, 4));  // Go to +0x378 = 0
    EXPECT(goc::game::strip_item_covered(c, 2, 1));   // +0x37D (the +0xDC plane)
    EXPECT(!goc::game::strip_item_covered(c, 2, 2));  // Extort +0x37E = 0
    EXPECT(!goc::game::strip_item_covered(c, 2, 3));  // Raid +0x37F = 0
    EXPECT(!goc::game::strip_item_covered(c, 2, 4));  // Kidnap: net flag only
    for (int i = 0; i < 6; ++i) EXPECT(!goc::game::strip_item_covered(c, 3, i));
}

// Each cover follows its own plane: one bit uncovers that item alone.
GOC_TEST(s37_each_cover_follows_its_own_plane) {
    struct Row {
        goc::game::SiteMask SetupSites::*mask;
        int cat, item;
    };
    const Row rows[] = {
        {&SetupSites::run, 0, goc::game::kStripItemRun},
        {&SetupSites::collect, 0, goc::game::kStripItemCollect},
        {&SetupSites::adjust, 0, goc::game::kStripItemAdjust},
        {&SetupSites::guard, 1, goc::game::kStripItemGuard},
        {&SetupSites::patrol, 1, goc::game::kStripItemPatrol},
        {&SetupSites::explore, 1, goc::game::kStripItemExplore},
        {&SetupSites::extort, 2, goc::game::kStripItemIntimidate},
    };
    for (const Row& r : rows) {
        SetupSites s = empty_sites(10, 10);
        (s.*r.mask).set(6, 7);
        const StripCover c = goc::game::strip_cover_of(s);
        EXPECT(!goc::game::strip_item_covered(c, r.cat, r.item));
        int others = 0;
        for (const Row& o : rows)
            if (&o != &r && !goc::game::strip_item_covered(c, o.cat, o.item)) ++others;
        EXPECT_EQ(others, 0);
    }
}

// Collect Protection's page 4 takes +0xBC (0x5B1D70 case 4). Red at the
// base: the book read Collect through stage_cell_ok (no page plane).
GOC_TEST(s37_collect_page_reads_its_own_plane) {
    const SetupSites s;
    EXPECT(goc::game::ground_page_plane(s, 0x07) != nullptr);
    EXPECT(goc::game::ground_page_plane(s, 0x07) == &s.collect);
}

// The planes on Scene1 (0x5AB500's arms): Guard = the held masters of types
// 1..10; Run = the held masters of types 2..10 less an Office premises;
// Collect = Adjust's set; +0xDC = kinds 3 / 5 / 9 nobody of the human's holds
// or protects, not type 6. Each with its footprint.
GOC_TEST(s37_run_guard_collect_extort_planes_follow_0x5AB500) {
    rev3::BookRig b("s37_planes");
    if (!b.load()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    CityGrid& g = const_cast<CityGrid&>(*b.world.grid());
    const int h = b.human();
    const auto& ents = b.world.entities().all();
    const SetupSites s = planes(b);
    int bad_guard = 0, bad_run = 0, bad_coll = 0, bad_ext = 0;
    int guard = 0, run = 0, ext = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x) {
            const Cell* m = master_of(g, x, y);
            const bool bld = m && m->type >= 1 && m->type <= 10;
            const bool held = bld && goc::game::cell_held_by(g, ents, x, y, h);
            const bool office = m && m->type == 2 && m->premises && m->premises->ill_type == 10;
            const bool want_ext = bld && !held && m->racket_gang != h && m->type != 6 &&
                                  (m->kind_code == 3 || m->kind_code == 5 || m->kind_code == 9);
            guard += s.guard.test(x, y) ? 1 : 0;
            run += s.run.test(x, y) ? 1 : 0;
            ext += s.extort.test(x, y) ? 1 : 0;
            bad_guard += s.guard.test(x, y) != held ? 1 : 0;
            bad_run += s.run.test(x, y) != (held && m->type >= 2 && !office) ? 1 : 0;
            bad_coll += s.collect.test(x, y) != s.adjust.test(x, y) ? 1 : 0;
            bad_ext += s.extort.test(x, y) != want_ext ? 1 : 0;
        }
    std::printf("  guard %d cells, run %d, extort %d\n", guard, run, ext);
    EXPECT(guard > 0);
    EXPECT(run > 0);
    EXPECT(ext > 0);
    EXPECT_EQ(bad_guard, 0);
    EXPECT_EQ(bad_run, 0);
    EXPECT_EQ(bad_coll, 0);
    EXPECT_EQ(bad_ext, 0);
    // The human HQ is held: on Guard, off +0xDC.
    for (const goc::core::GangDef& gd : b.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            EXPECT(s.guard.test(gd.hq_col, gd.hq_row));
            EXPECT(!s.extort.test(gd.hq_col, gd.hq_row));
        }
}

// ---- UI-SETUP-B (2): the illegal settle (0x4CD2E0 case 2 -> 0x556110 case 2) -----

// The held centre Lot becomes a type-2 premises cell (cell+0x07 := 2): the
// premises behind the order's front (+70 -> +86), status 4, the order's money in
// the pool, NP += 64, the builder its occupier, the Lot's appearance stack kept
// (0x527A40). Red at the base: the premises rode the type-1 Lot, its own cell as
// the tile.
GOC_TEST(s37_illegal_settle_builds_a_type2_premises_cell_behind_its_front) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    int kind = -1;
    Cell* lot = centre_lot_for(*w, &kind);
    EXPECT(thug != SIZE_MAX && lot != nullptr);
    if (thug == SIZE_MAX || !lot) return;
    const int g = w->entities().all()[thug].gang;
    lot->runner_gang = static_cast<std::int8_t>(g);
    const auto levels0 = lot->levels;
    const std::size_t k = static_cast<std::size_t>(kind);
    const std::int32_t np0 = w->econ_state()->illegal_records[k].number_present;
    const_cast<goc::core::GangDef&>(w->gangs()[static_cast<std::size_t>(g)]).cash = 100000;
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
    EXPECT_EQ(static_cast<int>(lot->type), 2);
    EXPECT_EQ(static_cast<int>(lot->kind_code), 2);
    EXPECT(lot->cls == goc::core::CellClass::Building);
    EXPECT(lot->premises.has_value());
    if (!lot->premises) return;
    EXPECT_EQ(static_cast<int>(lot->premises->ill_type), kind);
    EXPECT_EQ(static_cast<int>(lot->premises->status), 4);
    EXPECT_EQ(static_cast<int>(lot->premises->owner_gang), g);
    EXPECT_EQ(static_cast<int>(lot->premises->tile_col), lot->fine_col - 1);
    EXPECT_EQ(static_cast<int>(lot->premises->tile_row), static_cast<int>(lot->fine_row));
    {   // S43: 0x4CD2E0's first tick (@0x4CD3F6 0x6ED000): pool / count paid at the settle.
        const int t = w->econ_state()->illegal_records[k].setup_weeks;
        EXPECT_EQ(lot->premises->pool, 1234u - 1234u / static_cast<std::uint32_t>(t > 0 ? t : 1));
    }
    EXPECT_EQ(w->econ_state()->illegal_records[k].number_present, np0 + 64);
    EXPECT_EQ(lot->runner_entity, static_cast<std::uint32_t>(thug) + 1);
    EXPECT(lot->known_to(g));
    EXPECT(lot->levels == levels0);
}

// 0x556110 @0x556238: anything but a type-1 Lot at the destination returns 0 and
// 0x4CD2E0 fails: no premises on a business. Red at the base: the recode
// installed the premises on the business master.
GOC_TEST(s37_illegal_settle_takes_only_a_lot) {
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
    Cell* biz = nullptr;
    int kind = -1;
    const auto& recs = w->econ_state()->illegal_records;
    for (Cell& c : grid.cells_mutable()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.premises) continue;
        for (int k = 0; k < 10 && !biz; ++k)
            if (c.land_value >= recs[static_cast<std::size_t>(k)].lv_min &&
                c.land_value <= recs[static_cast<std::size_t>(k)].lv_max) {
                biz = &c;
                kind = k;
            }
        if (biz) break;
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    biz->runner_gang = static_cast<std::int8_t>(g);
    const_cast<goc::core::GangDef&>(w->gangs()[static_cast<std::size_t>(g)]).cash = 100000;
    EXPECT(park_near(*w, thug, biz->fine_col, biz->fine_row));
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SetUpBusiness;
    o.dest_col = biz->fine_col;
    o.dest_row = biz->fine_row;
    o.setup_mode = 2;
    o.bkind = static_cast<std::uint8_t>(kind);
    run_order(*w, thug, o);
    EXPECT(!biz->premises.has_value());
    EXPECT(biz->type != 2);
}

// GOCS v77: an order's front survives a save in the order book; an order
// without one keeps 0xFFFF.
GOC_TEST(s37_v77_order_front_round_trips) {
    std::optional<goc::core::World> w = scene1();
    if (!w) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const std::size_t thug = find_gangster(*w);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SetUpBusiness;
    o.dest_col = 101;
    o.dest_row = 82;
    o.front_col = 100;
    o.front_row = 83;
    o.setup_mode = 2;
    o.bkind = 3;
    w->orders().clear(thug);
    w->orders().assign(thug, o);
    goc::core::Order p = o;
    p.front_col = 0xFFFF;
    p.front_row = 0xFFFF;
    w->orders().assign(thug, p);   // pending, no front
    const std::string path = goctest::temp_fixture("goc_s37_v77");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    std::optional<goc::core::World> w2 = scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    const goc::core::OrderQueue* q = w2->orders().queue(thug);
    EXPECT(q && q->current());
    if (!q || !q->current()) return;
    EXPECT_EQ(static_cast<int>(q->current()->front_col), 100);
    EXPECT_EQ(static_cast<int>(q->current()->front_row), 83);
    EXPECT_EQ(q->pending_count(), 1u);
    if (q->pending_count() == 1)
        EXPECT_EQ(static_cast<int>(q->pending().front().front_col), 0xFFFF);
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

// ---- UI-SETUP-B (3): the size 3 / 8 / 9 legal builds (0x556110 case 3) ----------

namespace {

// A block away from every gang's buildings, its inner 3x3 made the gang's vacant
// Lots (the sites the book's +0x12C / +0x13C / +0x14C masks hold).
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

// Book a legal Set Up of `kind` at the block's (col, row) and run it.
bool run_legal(goc::core::World& w, std::size_t thug, std::size_t blk, int col, int row, int kind) {
    Cell& c = slot_of(w, blk, col, row);
    const int g = w.entities().all()[thug].gang;
    const_cast<goc::core::GangDef&>(w.gangs()[static_cast<std::size_t>(g)]).cash = 100000;
    if (!park_near(w, thug, c.fine_col, c.fine_row)) return false;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::SetUpBusiness;
    o.dest_col = c.fine_col;
    o.dest_row = c.fine_row;
    o.setup_mode = 3;
    o.bkind = static_cast<std::uint8_t>(kind);
    o.money = 900;
    run_order(w, thug, o);
    return true;
}

bool linked_to(const Cell& c, const Cell& m) {
    return c.type == 3 && c.master_col == m.fine_col && c.master_row == m.fine_row;
}

}  // namespace

// 0x556110 @0x5564EB / 0x552910: a size-3 kind (96 Restaurant) on the column-1
// side takes the line (1,3), (1,2), (1,1) (ring code 6): the master in the middle,
// two parts, every cell under the works stanza (state 4, the Time weeks); the
// builder runs it and the money pools on the master. Red at the base: one cell
// was built.
GOC_TEST(s37_size3_order_takes_the_line) {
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
    // The slot is 5 * row + col (fine col % 5 = col).
    EXPECT_EQ(slot_of(*w, blk, 1, 3).fine_col % 5, 1);
    EXPECT_EQ(slot_of(*w, blk, 1, 3).fine_row % 5, 3);
    EXPECT(run_legal(*w, thug, blk, 1, 3, 96));
    const Cell& m = slot_of(*w, blk, 1, 2);
    const int weeks = w->econ_state()->records[96].setup_time_factor;
    EXPECT_EQ(static_cast<int>(m.type), 3);
    EXPECT_EQ(static_cast<int>(m.biz_kind), 96);
    EXPECT(m.master_col == 0xFFFF);
    EXPECT(linked_to(slot_of(*w, blk, 1, 1), m));
    EXPECT(linked_to(slot_of(*w, blk, 1, 3), m));
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 2, 2).type), 1);   // off the line
    for (int b = 1; b <= 3; ++b) {
        EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 1, b).works_state), 4);
        // S43: 0x4CD2E0's first tick (@0x4CD649 0x6272B0, on the master (1, 2) only).
        EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 1, b).works_weeks),
                  (weeks > 0 ? weeks : 1) - (b == 2 ? 1 : 0));
    }
    EXPECT_EQ(static_cast<int>(m.runner_gang), g);
    // S43: 0x4CD2E0's first tick (@0x4CD649 0x6272B0).
    EXPECT_EQ(m.works_pool, 900u - 900u / static_cast<std::uint32_t>(weeks > 0 ? weeks : 1));
}

// 0x552910: kinds 15 / 95 put the master on the line's first cell (row 1 side,
// ring code 0: (1,1), (2,1), (3,1)).
GOC_TEST(s37_size3_cab_company_anchors_the_master_first) {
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
    EXPECT(run_legal(*w, thug, blk, 2, 1, 15));
    const Cell& m = slot_of(*w, blk, 1, 1);
    EXPECT_EQ(static_cast<int>(m.type), 3);
    EXPECT_EQ(static_cast<int>(m.biz_kind), 15);
    EXPECT(linked_to(slot_of(*w, blk, 2, 1), m));
    EXPECT(linked_to(slot_of(*w, blk, 3, 1), m));
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 2, 1).runner_gang), -1);
    EXPECT_EQ(static_cast<int>(m.runner_gang), g);   // the anchor's master
}

// 0x556110 @0x556B0E / 0x5532D0: Bank (Large) (67, size 8) takes the inner ring:
// one master on an edge centre, seven linked parts, the centre left alone; the
// zone becomes 50. Red at the base: one cell was built.
GOC_TEST(s37_size8_order_builds_the_landmark_ring) {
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
    EXPECT(run_legal(*w, thug, blk, 1, 1, 67));
    const Cell* m = nullptr;
    int masters = 0, parts = 0;
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            if (a == 2 && b == 2) continue;
            const Cell& c = slot_of(*w, blk, a, b);
            if (c.type == 3 && c.master_col == 0xFFFF) {
                ++masters;
                m = &c;
            }
        }
    EXPECT_EQ(masters, 1);
    if (!m) return;
    EXPECT_EQ(static_cast<int>(m->biz_kind), 67);
    EXPECT((m->fine_col % 5 == 2) != (m->fine_row % 5 == 2));   // an edge centre
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b)
            if (!(a == 2 && b == 2) && linked_to(slot_of(*w, blk, a, b), *m)) ++parts;
    EXPECT_EQ(parts, 7);
    EXPECT_EQ(static_cast<int>(slot_of(*w, blk, 2, 2).type), 1);
    EXPECT_EQ(w->grid()->block_zone(blk), 50u);
    EXPECT_EQ(static_cast<int>(m->works_state), 4);
    EXPECT_EQ(static_cast<int>(m->runner_gang), g);
}

// 0x556110 @0x556330: an industrial kind (120 Cement Factory) takes all nine
// inner cells (the 0x552170 ring with its centre part) and an industrial zone
// 11..14. Red at the base: one cell was built.
GOC_TEST(s37_industrial_order_builds_the_ring) {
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
    EXPECT(run_legal(*w, thug, blk, 2, 2, 120));
    const Cell* m = nullptr;
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b) {
            const Cell& c = slot_of(*w, blk, a, b);
            if (c.type == 3 && c.master_col == 0xFFFF) m = &c;
        }
    EXPECT(m != nullptr);
    if (!m) return;
    int linked = 0;
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b)
            if (linked_to(slot_of(*w, blk, a, b), *m)) ++linked;
    EXPECT_EQ(linked, 8);
    const std::uint32_t z = w->grid()->block_zone(blk);
    EXPECT(z >= 11 && z <= 14);
    EXPECT_EQ(static_cast<int>(m->works_state), 4);
    EXPECT_EQ(static_cast<int>(m->runner_gang), g);
}

// 0x556110 @0x5564EB: a size-3 kind on an anchor off the ring sides (here the
// block centre (2,2)) matches none of the four arms and builds nothing; the call
// still returns the anchor cell, a Lot, so 0x4CD2E0's switch takes its default arm
// (`return 1`): no business, no binding, no NP, and no failure report. (Main asked
// for this pin with "the order fails"; retail as read does not fail it.)
GOC_TEST(s37_size3_order_off_the_ring_sides_builds_nothing) {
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
    const std::int32_t np0 = w->econ_state()->records[96].number_present;
    EXPECT(run_legal(*w, thug, blk, 2, 2, 96));
    int built = 0;
    for (int a = 1; a <= 3; ++a)
        for (int b = 1; b <= 3; ++b)
            if (slot_of(*w, blk, a, b).type != 1) ++built;
    EXPECT_EQ(built, 0);
    EXPECT_EQ(w->econ_state()->records[96].number_present, np0);
    EXPECT_EQ(slot_of(*w, blk, 2, 2).works_pool, 0u);
}
