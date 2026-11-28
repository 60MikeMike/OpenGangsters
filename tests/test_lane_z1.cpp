// (wave 40, 2026-11-22): AI-BUY-SETTLE - the AI Buy settles at the rollover.
// (reads V4.1, Y1.2; capture C24.1).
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
#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool z1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Loaded in place: the order system keeps references into its World.
bool z1_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// The first advance runs the opening planning, whose order recall would take the
// test's card: run it before the card is handed out.
void z1_open(World& w) { w.advance(0.002); }

std::vector<Entity>& z1_store(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// An AI gang's live lieutenant (tag 31, else 28): his own crew head, so his report is walked.
std::size_t z1_ai_head(const World& w) {
    const auto& all = w.entities().all();
    for (int tag : {31, 28})
        for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
            if (w.gangs()[g].human || !w.gangs()[g].active) continue;
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
                    all[i].gang == static_cast<int>(g) && all[i].raw_tag == tag)
                    return i;
        }
    return SIZE_MAX;
}

bool z1_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = z1_store(w);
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
void z1_no_cars(World& w, int g) {
    for (auto& v : z1_store(w))
        if (v.kind == EntityKind::Vehicle && v.raw_tag == 13 && v.gang == g && v.driver_index1 == 0)
            v.driver_index1 = 1;
}

goc::core::Order z1_ai_buy(const Cell& c) {
    goc::core::Order buy;
    buy.kind = goc::core::OrderKind::BuyPremises;
    buy.flags = goc::core::kOrderAutoIssued;
    buy.dest_col = c.fine_col;
    buy.dest_row = c.fine_row;
    buy.money = 0;   // task 6 / task 3 leave the word 0 (0x566900 L28)
    return buy;
}

// One rollover at a short week (the settle sits in the head weeklies' report walk).
void z1_roll(World& w) {
    w.set_ticks_per_week(200);
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
}

}  // namespace

// AI-BUY-SETTLE (occupied shop): 0x4CC470 phase 3 on a keeper's shop no gang holds posts the
// buyer (+0x150 |= 1, @0x4CC7D2), sets phase 4 and the done bit, and its done branch stands
// him on 0x565C30(1, 0) with the order alive (@0x4CC8A4). The settle 0x4CC8F0 comes at the
// rollover from his own report, 0x4C7DE0 case 6 (@0x4C7EDB) in his lieutenant's 0x49B700
// walk; types 3 / 9 install the settler (vt+0xAC, L274-L281). C24.1: (106,101)'s buyer,
// head 19386, settled through 0x4C7EE0 at the next rollover. Red before Z1: the recode
// settled on arrival (the shop was g's and the order gone before the rollover).
GOC_TEST(z1_ai_buyer_stands_posted_until_the_rollover) {
    if (!z1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(z1_load(w));
    z1_open(w);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    const std::size_t man = z1_ai_head(w);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const int g = w.entities().all()[man].gang;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.occupied == 0 || c.vacant || c.premises) continue;
        if (c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0) continue;
        if (goc::core::buy_target_class(*grid, c.fine_col, c.fine_row) !=
            goc::core::BuyTarget::Business)
            continue;
        if (!z1_park_near(w, man, c.fine_col, c.fine_row)) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    z1_no_cars(w, g);
    w.orders().clear(man);
    w.orders().assign(man, z1_ai_buy(*shop));
    int t = 0;
    for (; t < 4000; ++t) {
        const goc::core::Order* cur = w.orders().queue(man)->current();
        if (!cur || cur->phase() == 4 || shop->runner_gang >= 0) break;
        w.debug_run_ticks(1);
    }
    const goc::core::Order* cur = w.orders().queue(man)->current();
    std::printf("  g%d buyer %zu at (%u,%u) after %d ticks: order %s phase %d, host %d\n", g, man,
                shop->fine_col, shop->fine_row, t, cur ? "alive" : "gone",
                cur ? static_cast<int>(cur->phase()) : -1, shop->runner_gang);
    EXPECT(cur != nullptr);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);   // not settled on arrival
    if (!cur) return;
    EXPECT(cur->kind == goc::core::OrderKind::BuyPremises);
    EXPECT_EQ(static_cast<int>(cur->phase()), 4);
    // He stands, posted, with the order alive.
    const auto& e = w.entities().all()[man];
    const std::uint16_t c0 = e.fine_col, r0 = e.fine_row;
    for (int k = 0; k < 2000; ++k) w.debug_run_ticks(1);
    EXPECT(w.orders().queue(man)->has_current());
    EXPECT_EQ(e.fine_col, c0);
    EXPECT_EQ(e.fine_row, r0);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
    // The rollover's report settles it: the shop is g's, run by the buyer.
    z1_roll(w);
    std::printf("  after the rollover: host %d runner %u\n", shop->runner_gang,
                shop->runner_entity);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), g);
    EXPECT_EQ(shop->runner_entity, static_cast<std::uint32_t>(man) + 1);
}

// AI-BUY-SETTLE (vacant site): on a Lot the exec plants Stop(0, 500) (@0x4CC7DD); when it
// ends, the done path 0x4C5D70 updates the order's record on the lieutenant's +0x258 book
// (0x495770), which 0x49B700 case 6 (@0x49B8B5, ecx = the lieutenant) settles at the
// rollover: the raze arm installs the command (L319-L328). C24.1: (107,102) was settled by
// lieutenant 16267 through 0x49B8BA at the c9 rollover, a counter after the c8 plant. The
// book is saved (GOCS v95): a save between the stand and the rollover settles on load.
// Red before Z1: the Lot was g's on arrival.
GOC_TEST(z1_ai_lot_buy_waits_on_the_book_until_the_rollover) {
    if (!z1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(z1_load(w));
    z1_open(w);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    const std::size_t man = z1_ai_head(w);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    const int g = w.entities().all()[man].gang;
    Cell* lot = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.type != 1) continue;
        if (c.runner_gang >= 0 || c.premises) continue;
        if (goc::core::buy_target_class(*grid, c.fine_col, c.fine_row) !=
            goc::core::BuyTarget::Lot)
            continue;
        if (!z1_park_near(w, man, c.fine_col, c.fine_row)) continue;
        lot = &c;
        break;
    }
    EXPECT(lot != nullptr);
    if (!lot) return;
    const std::size_t li = grid->cell_index_of(*lot);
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
    z1_no_cars(w, g);
    w.orders().clear(man);
    w.orders().assign(man, z1_ai_buy(*lot));
    int t = 0;
    while (t < 6000 && w.orders().queue(man)->has_current() && lot->runner_gang < 0) {
        w.debug_run_ticks(1);
        ++t;
    }
    // The stand runs out (the order ends); the Lot stays unowned until the rollover.
    while (t < 6000 && w.orders().queue(man)->has_current()) {
        w.debug_run_ticks(1);
        ++t;
    }
    std::printf("  g%d buyer %zu, Lot (%u,%u): order %s after %d ticks, host %d\n", g, man,
                lot->fine_col, lot->fine_row,
                w.orders().queue(man)->has_current() ? "alive" : "done", t, lot->runner_gang);
    EXPECT(!w.orders().queue(man)->has_current());
    EXPECT_EQ(static_cast<int>(lot->runner_gang), -1);
    const std::string path = (fs::temp_directory_path() / "z1_v95.gocs").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    z1_roll(w);
    std::printf("  after the rollover: host %d\n", lot->runner_gang);
    EXPECT_EQ(static_cast<int>(lot->runner_gang), g);
    {
        World w2;
        EXPECT(z1_load(w2));
        EXPECT(goc::core::load_world_state(w2, "Scene1", path));
        EXPECT_EQ(static_cast<int>(w2.grid()->cells()[li].runner_gang), -1);
        z1_roll(w2);
        std::printf("  loaded save, after the rollover: host %d\n",
                    w2.grid()->cells()[li].runner_gang);
        EXPECT_EQ(static_cast<int>(w2.grid()->cells()[li].runner_gang), g);
    }
    std::error_code ec;
    fs::remove(path, ec);
}
