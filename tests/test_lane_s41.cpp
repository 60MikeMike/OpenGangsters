// (2026-11-19): SHOP-VACATE, SIM-EXTORT-RESIST, CLAIM-PAIRING, CLAIM-ARMS - what
// empties a shop, and the occupier setter 0x525710's claim and racket steps.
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
#include "core/fire/fire_system.h"
#include "core/map/gang_host.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool s41_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<std::vector<goc::data::Section>> s41_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

void s41_roll_weeks(World& w, int n) {
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

// A free type-3/9 business master with a class-15 keeper: occupied, no gang host, no racket,
// open, not burning.
bool s41_free_keeper_shop(const Cell& c) {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    if (c.type != 3 && c.type != 9) return false;
    if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0) return false;
    if (c.premises && c.premises->ill_type <= 14) return false;
    return c.racket_gang < 0 && c.closed_weeks == 0 && c.works_state == 0 &&
           c.pending_disposal() == 0 && c.is_business();
}

int s41_claim(const CityGrid& grid, const Cell& c, int g) {
    const auto* b = grid.block_claims(c.fine_col / 5u, c.fine_row / 5u);
    return b ? static_cast<int>((*b)[static_cast<std::size_t>(g)]) : -1;
}

std::size_t s41_human_hood(const World& w, int min_intimidation) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 29 && all[i].intimidation >= min_intimidation)
            return i;
    return SIZE_MAX;
}

}  // namespace

// SHOP-VACATE (1): the head of the business master's weekly cell tick 0x6272B0 (the rollover's
// 0x557A40 block walk) tears down an occupier whose +0x24 state is dead (0x10000000 /
// 0x18000000): vt+0xAC(0) = 0x626F90 -> 0x525710 with a null occupier. A front whose manager
// died during the week falls vacant: the gang host's claim steps down (the teardown arm), the
// racket clears (vt+0xB4(0, 0), its claim step), every known bit clears (vt+0x9C) and the shop
// is closed 4 weeks (vt+0xBC(4)). Before S41 the recode kept the gang running the cell.
GOC_TEST(s41_dead_manager_leaves_a_vacant_shut_shop) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = s41_human_hood(w, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    // The human's front: his man installed as the occupier (the 0x525710 class-28 install
    // arm's claim step) and the racket his.
    goc::core::set_gang_host(*grid, *shop, 0);
    shop->runner_entity = static_cast<std::uint32_t>(man) + 1;
    grid->step_block_claim(shop->fine_col, shop->fine_row, 0, +1);
    shop->racket_gang = 0;
    shop->racket_level = 2;
    shop->known_mask = 0x3;
    const int claim_held = s41_claim(*grid, *shop, 0);
    w.entities_mutable().all_mutable()[man].alive = false;   // his manager dies
    s41_roll_weeks(w, 1);
    std::printf("  shop (%u,%u) after the rollover: host %d runner %u occupied %u racket %d "
                "known %u closed %u, g0 claim %d -> %d\n",
                shop->fine_col, shop->fine_row, shop->runner_gang, shop->runner_entity,
                shop->occupied, shop->racket_gang, shop->known_mask, shop->closed_weeks,
                claim_held, s41_claim(*grid, *shop, 0));
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->runner_entity), 0);
    EXPECT_EQ(static_cast<int>(shop->occupied), 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0);
    EXPECT_EQ(static_cast<int>(shop->closed_weeks), 4);
    EXPECT_EQ(s41_claim(*grid, *shop, 0), claim_held - 2);
}

// SHOP-VACATE (1): a blast that kills the keeper (0x524820 step 5: skill + power > 32 on a
// live class-15 occupier) removes him through his vt+8 = 0x5A3830, which detaches him from
// the cell (vt+0xAC(0) -> 0x525710's null arm): the racket clears, every gang's known bit
// clears and the shop is closed 4 weeks. Before S41 the blast cleared the keeper and the
// racket only (the racket gang's known bit, closure 0).
GOC_TEST(s41_blast_on_a_keeper_shop_vacates_and_shuts_it) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    grid->step_block_claim(shop->fine_col, shop->fine_row, 2, +1);
    shop->racket_gang = 2;
    shop->racket_level = 2;
    shop->known_mask = 0xF;
    const int claim_held = s41_claim(*grid, *shop, 2);
    goc::core::FireContext fc;
    fc.grid = grid;
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    goc::core::DefaultRng rng(41);
    w.fire().cell_violence_event(fc, shop->fine_col, shop->fine_row, /*bomb*/ 1, 0, rng);
    std::printf("  shop (%u,%u) after the bomb: occupied %u racket %d known %u closed %u "
                "works %u, g2 claim %d -> %d\n",
                shop->fine_col, shop->fine_row, shop->occupied, shop->racket_gang,
                shop->known_mask, shop->closed_weeks, shop->works_state, claim_held,
                s41_claim(*grid, *shop, 2));
    EXPECT_EQ(static_cast<int>(shop->occupied), 0);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->known_mask), 0);
    EXPECT_EQ(static_cast<int>(shop->closed_weeks), 4);
    EXPECT_EQ(s41_claim(*grid, *shop, 2), claim_held - 1);
}

// SHOP-VACATE (2): 0x4D8EA0's kind-0x12 arm calls 0x609CF0 on the cell, which refuses a cell
// whose works state (vt+0xC8, +0x38 & 7) is not 0. So an Extort booked on a shop that burns
// after a blast finds no candidate at ph0 and ends at ph4 without the 0x4DD9C0 roll (C18d: 12
// of the human's c10-14 orders and 4 of c15-19 ended so, on vacant shops). The same vacant
// shop, not burning, reaches the roll and fails at the occupant test (flags |= 4).
GOC_TEST(s41_extort_on_a_burning_shop_ends_without_the_roll) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = s41_human_hood(w, 40);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            shops.push_back(&c);
            if (shops.size() == 2) break;
        }
    EXPECT_EQ(static_cast<int>(shops.size()), 2);
    if (shops.size() != 2) return;
    const auto try_extort = [&](Cell& c) {
        auto& am = w.entities_mutable().all_mutable();
        bool parked = false;
        for (int r = 1; r <= 3 && !parked; ++r)
            for (int dy = -r; dy <= r && !parked; ++dy)
                for (int dx = -r; dx <= r && !parked; ++dx)
                    if (std::max(std::abs(dx), std::abs(dy)) == r &&
                        w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                        am[man].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                        am[man].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                        parked = true;
                    }
        goc::core::Order o;
        o.kind = goc::core::OrderKind::ExtortBusiness;
        o.dest_col = c.fine_col;
        o.dest_row = c.fine_row;
        o.area.resize(static_cast<std::uint16_t>(grid->fine_width()),
                      static_cast<std::uint16_t>(grid->fine_height()));
        o.area.set(c.fine_col, c.fine_row);
        w.orders().clear(man);
        w.orders().assign(man, o);
        for (int t = 0; t < 3000 && w.orders().queue(man)->has_current(); ++t)
            w.debug_run_ticks(1);
    };
    for (Cell* c : shops) c->occupied = 0;   // both vacant (the keeper is gone)
    shops[0]->works_state = 2;               // the first one burns
    shops[0]->works_weeks = 3;
    try_extort(*shops[0]);
    const std::uint16_t burning_flags = shops[0]->order_flags;   // merge 36: S43 widened the word to u16
    try_extort(*shops[1]);
    std::printf("  burning vacant shop (%u,%u): flags %u; vacant shop (%u,%u): flags %u\n",
                shops[0]->fine_col, shops[0]->fine_row, burning_flags, shops[1]->fine_col,
                shops[1]->fine_row, shops[1]->order_flags);
    EXPECT_EQ(static_cast<int>(burning_flags & 4), 0);
    EXPECT_EQ(static_cast<int>(shops[1]->order_flags & 4), 4);
    EXPECT_EQ(static_cast<int>(shops[0]->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shops[1]->racket_gang), -1);
}

// Main's ruling (with SHOP-VACATE): 0x524820 reads the perp's skill byte for a perp of class
// 28 / 31 / 29 (the +0x0A compares @0x5248CB / @0x524921 / @0x524958): +0xB1 for a bomb, +0xAC
// for a molotov and +0xAD for any other kind (@0x5248DC), else 32. A torch (power -63) kills
// the keeper when +0xAD - 63 > 32: a hood with +0xAD 96 empties the shop, one with 95 does not,
// and so does a perp outside the three classes (32 - 63). Before S41 every perp rolled 32.
GOC_TEST(s41_torch_reads_the_perps_fists_byte) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = s41_human_hood(w, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            shops.push_back(&c);
            if (shops.size() == 3) break;
        }
    EXPECT_EQ(static_cast<int>(shops.size()), 3);
    if (shops.size() != 3) return;
    goc::core::FireContext fc;
    fc.grid = grid;
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    goc::core::DefaultRng rng(41);
    auto& perp = w.entities_mutable().all_mutable()[man];
    const auto perp1 = static_cast<std::uint32_t>(man) + 1;
    perp.skills_aux[1] = 96;   // +0xAD
    w.fire().cell_violence_event(fc, shops[0]->fine_col, shops[0]->fine_row, /*torch*/ 3, perp1, rng);
    perp.skills_aux[1] = 95;
    w.fire().cell_violence_event(fc, shops[1]->fine_col, shops[1]->fine_row, 3, perp1, rng);
    perp.skills_aux[1] = 255;
    perp.raw_tag = 16;         // a civilian perp rolls 32
    w.fire().cell_violence_event(fc, shops[2]->fine_col, shops[2]->fine_row, 3, perp1, rng);
    std::printf("  torch keepers: +0xAD 96 -> occupied %u, 95 -> %u, civilian perp -> %u\n",
                shops[0]->occupied, shops[1]->occupied, shops[2]->occupied);
    EXPECT_EQ(static_cast<int>(shops[0]->occupied), 0);
    EXPECT_EQ(static_cast<int>(shops[0]->closed_weeks), 4);
    EXPECT_EQ(static_cast<int>(shops[1]->occupied), 1);
    EXPECT_EQ(static_cast<int>(shops[2]->occupied), 1);
}

// CLAIM-ARMS (main's approval): 0x525710's gang install arms end `if (!vt+0x60(g))
// vt+0xB4(command, 0)` (L637-L650 / L671-L676): a gang that comes to host a cell takes its
// racket through 0x526570 (the old owner's known bit and claim -1 @0x5265E4, the new owner's
// claim +1 @0x52682A). A sale installs a fresh keeper (0x6D8E60 -> vt+0xE8 = 0x626FA0 ->
// vt+0xAC), whose class-15 arm clears the racket (vt+0xB4(0, 0)). Before S41 the install
// stepped the host claim alone and left g2's racket on g0's business.
GOC_TEST(s41_gang_install_takes_the_racket_and_a_sale_clears_it) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    grid->step_block_claim(shop->fine_col, shop->fine_row, 2, +1);   // g2's racket
    shop->racket_gang = 2;
    shop->known_mask = 0x4;
    const int g0_before = s41_claim(*grid, *shop, 0);
    const int g2_before = s41_claim(*grid, *shop, 2);
    goc::core::set_gang_host(*grid, *shop, 0);   // g0 installs (0x525710's class-30 arm)
    std::printf("  install: racket %d known %u, g0 claim %d -> %d, g2 claim %d -> %d\n",
                shop->racket_gang, shop->known_mask, g0_before, s41_claim(*grid, *shop, 0),
                g2_before, s41_claim(*grid, *shop, 2));
    EXPECT_EQ(static_cast<int>(shop->racket_gang), 0);
    EXPECT_EQ(static_cast<int>(shop->known_mask & 0x5), 1);
    EXPECT_EQ(s41_claim(*grid, *shop, 0), g0_before + 2);
    EXPECT_EQ(s41_claim(*grid, *shop, 2), g2_before - 1);
    // W2 (main's approval): Gang_SellCell 0x6D8E60 (L81-L85) sells only with a class-28
    // occupier of the seller's gang: a live member is stationed as the runner.
    for (std::size_t i = 0; i < w.entities().all().size(); ++i) {
        const auto& p = w.entities().all()[i];
        if (p.kind == goc::core::EntityKind::Person && p.alive && p.gang == 0) {
            shop->runner_entity = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    }
    shop->order_flags = static_cast<std::uint16_t>((shop->order_flags & 0xFCBFu) | 0x240u);   // g0 sells it (settled at the rollover)
    s41_roll_weeks(w, 1);
    std::printf("  sale: host %d racket %d occupied %u, g0 claim %d\n", shop->runner_gang,
                shop->racket_gang, shop->occupied, s41_claim(*grid, *shop, 0));
    EXPECT_EQ(static_cast<int>(shop->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shop->occupied), 1);
    EXPECT_EQ(s41_claim(*grid, *shop, 0), g0_before);
}

// CLAIM-PAIRING: the Shut Down raze 0x557AF0 tears the master's occupier down through the
// master's vt+0xF0 (0x6277B0), whose tail 0x527900 = vt+0xAC(0) runs 0x525710's null arm (the
// host's and the racket's claims -1), then installs the old occupier's command on every new
// Lot through the Lot's vt+0xAC = 0x525710 (claim +1 and the racket follow-up, +1). A g0
// front of N cells: g0's block byte goes b + 2 (the install) -> b + 2N. Before S41 the raze
// stepped nothing (b + 2) and the Lots held no racket.
GOC_TEST(s41_shut_raze_tears_down_and_installs_each_lot) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* shop = nullptr;
    int n = 0;
    for (Cell& c : grid->cells_mutable()) {
        if (!s41_free_keeper_shop(c)) continue;
        const std::size_t blk = grid->cell_index_of(c) / 25;
        int cells = 1;
        for (int sub = 0; sub < 25; ++sub) {
            const Cell& p = grid->cell_at_slot(blk, sub);
            if (&p != &c && p.master_col == c.fine_col && p.master_row == c.fine_row) ++cells;
        }
        if (cells < 2) continue;
        shop = &c;
        n = cells;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    const int b0 = s41_claim(*grid, *shop, 0);
    goc::core::set_gang_host(*grid, *shop, 0);   // g0 hosts it (claim +1, racket +1)
    const int b_held = s41_claim(*grid, *shop, 0);
    const std::size_t blk = grid->cell_index_of(*shop) / 25;
    const std::uint16_t mc = shop->fine_col, mr = shop->fine_row;
    shop->order_flags = static_cast<std::uint16_t>((shop->order_flags & ~0x100u) | 0xC0u);   // Shut Down, settled at the rollover
    s41_roll_weeks(w, 1);
    int lots_held = 0, lots_racket = 0;
    for (int sub = 0; sub < 25; ++sub) {
        const Cell& p = grid->cell_at_slot(blk, sub);
        if (p.type != 1) continue;
        if (p.runner_gang == 0) ++lots_held;
        if (p.racket_gang == 0) ++lots_racket;
    }
    const Cell* m = grid->at(mc, mr);
    std::printf("  %d-cell front (%u,%u): g0 claim %d -> %d -> %d; master type %u, Lots held %d, "
                "with g0's racket %d\n",
                n, mc, mr, b0, b_held, s41_claim(*grid, *m, 0), m->type, lots_held, lots_racket);
    EXPECT_EQ(b_held, b0 + 2);
    EXPECT_EQ(static_cast<int>(m->type), 1);
    EXPECT_EQ(s41_claim(*grid, *m, 0), b0 + 2 * n);
    EXPECT(lots_held >= n);
    EXPECT(lots_racket >= n);
}

// CLAIM-PAIRING: raze_premises_cell (S37's raid raze, a CHOICE modelling 0x557AF0's tail) runs
// the same teardown on the premises cell (vt+0xF0 = 0x6ED390 -> 0x527900 -> 0x6EC830 ->
// 0x525710's null arm). Razed with no holder, the gang's host and racket claims both step
// down; before S41 the raze left them on the block.
GOC_TEST(s41_premises_raze_releases_the_claims) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* cell = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (s41_free_keeper_shop(c)) {
            cell = &c;
            break;
        }
    EXPECT(cell != nullptr);
    if (!cell) return;
    const int b0 = s41_claim(*grid, *cell, 1);
    cell->type = 2;   // a session-converted premises cell whose premises the raid removed
    cell->premises.reset();
    grid->log_churn(grid->cell_index_of(*cell));
    goc::core::set_gang_host(*grid, *cell, 1);   // g1 hosts it (claim +1, racket +1)
    const int b_held = s41_claim(*grid, *cell, 1);
    EXPECT(goc::core::raze_premises_cell(*grid, grid->cell_index_of(*cell), -1));
    std::printf("  premises (%u,%u): g1 claim %d -> %d -> %d, type %u host %d racket %d\n",
                cell->fine_col, cell->fine_row, b0, b_held, s41_claim(*grid, *cell, 1),
                cell->type, cell->runner_gang, cell->racket_gang);
    EXPECT_EQ(b_held, b0 + 2);
    EXPECT_EQ(s41_claim(*grid, *cell, 1), b0);
    EXPECT_EQ(static_cast<int>(cell->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(cell->racket_gang), -1);
}

// SHOP-VACATE (1b): the warehouse weekly 0x52D330 and the charity weekly 0x55F270 open with
// 0x6272B0's test (a dead occupier -> vt+0xAC(0) -> 0x525710's null arm), so a g0 warehouse
// whose manager died is released at the rollover. Before S41 the warehouse pass dropped the
// dead runner and kept g0 hosting it.
GOC_TEST(s41_dead_manager_releases_a_warehouse) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w.grid());
    const std::size_t man = s41_human_hood(w, 0);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Cell* wh = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.type == 6 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang < 0 && c.runner_entity == 0) {
            wh = &c;
            break;
        }
    EXPECT(wh != nullptr);
    if (!wh) return;
    const int b0 = s41_claim(*grid, *wh, 0);
    goc::core::set_gang_host(*grid, *wh, 0);
    wh->runner_entity = static_cast<std::uint32_t>(man) + 1;
    w.entities_mutable().all_mutable()[man].alive = false;
    s41_roll_weeks(w, 1);
    std::printf("  warehouse (%u,%u) after the rollover: host %d runner %u racket %d closed %u, "
                "g0 claim %d -> %d\n",
                wh->fine_col, wh->fine_row, wh->runner_gang, wh->runner_entity, wh->racket_gang,
                wh->closed_weeks, b0, s41_claim(*grid, *wh, 0));
    EXPECT_EQ(static_cast<int>(wh->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(wh->racket_gang), -1);
    EXPECT_EQ(s41_claim(*grid, *wh, 0), b0);
}

// PRIEST-16281 (C19 item 3): retail's only writer of priest 16281's g1 pair in counters 0-12 was
// a g1 Bribe that succeeded (0x4D0060 -> 0x4DD6A0 @0x4DD772 / @0x4DD799): on a class 15 / 0x18 /
// 0x19 / 0x23 target hostility[g] := 80 * h / 100 (vt+0x68 = 0x5A2C50, a byte store) and
// fear[g] := 110 * f / 100 (0x5A42E0, clamped 0..255), g = the briber's +0x84 & 0x1F. C19 read
// 178 -> 142 and 68 -> 74. The recode's Bribe success gives the same numbers on the priest.
GOC_TEST(s41_bribe_on_priest_16281_reads_c19) {
    if (!s41_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s41_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t priest = SIZE_MAX, man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (priest == SIZE_MAX && all[i].kind == EntityKind::Building && all[i].raw_tag == 24 &&
            all[i].anchor_col == 118 && all[i].anchor_row == 12)
            priest = i;
        if (man == SIZE_MAX && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == 1 && all[i].raw_tag == 29)
            man = i;
    }
    EXPECT(priest != SIZE_MAX && man != SIZE_MAX);
    if (priest == SIZE_MAX || man == SIZE_MAX) return;
    EXPECT_EQ(static_cast<int>(all[priest].attitude_hostility[1]), 178);
    EXPECT_EQ(static_cast<int>(all[priest].attitude_fear[1]), 68);
    all[man].intelligence = 255;   // the bribe must take (v14 > resistance 183)
    all[man].intimidation = 255;
    bool parked = false;
    for (int r = 1; r <= 3 && !parked; ++r)
        for (int dy = -r; dy <= r && !parked; ++dy)
            for (int dx = -r; dx <= r && !parked; ++dx)
                if (std::max(std::abs(dx), std::abs(dy)) == r &&
                    w.movement().walkable(all[man].fine_col + dx, all[man].fine_row + dy)) {
                    all[priest].fine_col = static_cast<std::uint16_t>(all[man].fine_col + dx);
                    all[priest].fine_row = static_cast<std::uint16_t>(all[man].fine_row + dy);
                    parked = true;
                }
    w.debug_set_gang_cash(1, 50000);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BribePerson;
    o.target_index1 = static_cast<std::uint32_t>(priest) + 1;
    o.money = 100;
    w.orders().clear(man);
    w.orders().assign(man, o);
    for (int t = 0; t < 3000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
    std::printf("  priest 16281 toward g1 after the bribe: hostility %u fear %u (C19: 142 / 74)\n",
                all[priest].attitude_hostility[1], all[priest].attitude_fear[1]);
    EXPECT_EQ(static_cast<int>(all[priest].attitude_hostility[1]), 142);
    EXPECT_EQ(static_cast<int>(all[priest].attitude_fear[1]), 74);
    EXPECT_EQ(static_cast<int>(all[priest].attitude_hostility[0]), 47);   // other gangs untouched
}
