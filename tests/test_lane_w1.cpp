// (wave 37, 2026-11-20): the AI's kind-0x11 Bribe on a person (the Assets block of
// 0x4B3C50 and its gate 0x4B4500), task 21 Sell Empty Land (0x691C20), the staff pay
// 0x4B4D40's heat flag and +0x15C tail.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/gang_host.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool w1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> w1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

CityGrid& w1_grid(World& w) { return const_cast<CityGrid&>(*w.grid()); }

}  // namespace

// W1.2: task 21 Sell Empty Land 0x691C20 sells the first owned Lot of the lowest land value
// in its column-major scan (0x691B80 on block +0x68) through 0x6D8E60: the Lot's vt+0xE8
// 0x527890 tears it down (vt+0xAC(0): the host's claim -1, the +0x34 timer 4) and the wealth
// and the sales lane +0x4F8 take vt+0xE0(15) = 6 * ELC[lv >> 4] / 5. A Lot hosted by a posted
// man is picked but not sold (0x6D8E60 case 1). Red before: the recode had no path.
GOC_TEST(w1_task21_sells_the_cheapest_owned_lot) {
    if (!w1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w1_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_economics_table(*w);
    CityGrid& grid = w1_grid(*w);
    const std::size_t g = 2;
    // Clear any land the gang holds, then hand it three Lots: two dear, one cheap.
    for (Cell& c : grid.cells_mutable())
        if (c.type == 1 && c.runner_gang == static_cast<int>(g)) goc::core::set_gang_host(grid, c, -1);
    std::vector<Cell*> lots;
    for (Cell& c : grid.cells_mutable()) {
        if (c.type != 1 || c.runner_gang >= 0 || c.racket_gang >= 0) continue;
        lots.push_back(&c);
        if (lots.size() == 3) break;
    }
    EXPECT_EQ(lots.size(), std::size_t{3});
    if (lots.size() < 3) return;
    lots[0]->land_value = 120;
    lots[1]->land_value = 40;   // the cheapest, picked
    lots[2]->land_value = 120;
    for (Cell* c : lots) goc::core::set_gang_host(grid, *c, static_cast<int>(g));
    const int blocks0 = grid.claimed_blocks(static_cast<int>(g));
    const std::int64_t cash0 = w->gangs()[g].cash;
    const std::int64_t sales0 = w->gangs()[g].ledger.sales_income;
    const int quote = w->economy()->quote_empty_land(40);
    EXPECT(w->debug_ai_sell_empty_land(g));
    EXPECT_EQ(lots[1]->runner_gang, -1);
    EXPECT_EQ(static_cast<int>(lots[1]->closed_weeks), 4);
    EXPECT_EQ(lots[0]->runner_gang, static_cast<int>(g));
    EXPECT_EQ(lots[2]->runner_gang, static_cast<int>(g));
    EXPECT_EQ(w->gangs()[g].cash, cash0 + quote);
    EXPECT_EQ(w->gangs()[g].ledger.sales_income, sales0 + quote);
    EXPECT(grid.claimed_blocks(static_cast<int>(g)) <= blocks0);
    std::printf("  sold the lv-40 Lot for %d, blocks %d -> %d\n", quote, blocks0,
                grid.claimed_blocks(static_cast<int>(g)));
    // A posted man on the next cheapest: picked, not sold, and the task still returns 2.
    lots[0]->land_value = 30;
    lots[0]->runner_entity = 1;
    const std::int64_t cash1 = w->gangs()[g].cash;
    EXPECT(w->debug_ai_sell_empty_land(g));
    EXPECT_EQ(lots[0]->runner_gang, static_cast<int>(g));
    EXPECT_EQ(w->gangs()[g].cash, cash1);
    // No owned Lot left that it can pick: the task fails.
    goc::core::set_gang_host(grid, *lots[0], -1);
    lots[0]->runner_entity = 0;
    goc::core::set_gang_host(grid, *lots[2], -1);
    EXPECT(!w->debug_ai_sell_empty_land(g));
}

namespace {
void w1_set_skills(Entity& e, std::uint8_t v) {
    e.stealth = e.intimidation = e.firearms = e.business = e.organisation = v;
    for (auto& s : e.skills_aux) s = v;
}
}  // namespace

// W1.3: the staff pay 0x4B4D40 gives every pool / lieutenant-walk man whose +0x7C is over
// 5 * (4 * +0x4BA + 32) the +0x84 bit 0x40000, and 0x6D4690's free pool (L228) skips it in the
// same plan (the reset 0x460300 clears it before the next). Red before: the hot men were
// bound to the week's teams like any other (pass 3 binds every man left).
GOC_TEST(w1_heat_flag_keeps_hot_men_out_of_the_bind) {
    if (!w1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w1_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->debug_skip_opening_plan();
    const std::size_t g = 2;
    w->debug_set_gang_budget(g, 1000000);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> hot;
    for (std::size_t i = 0; i < all.size() && hot.size() < 4; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 || e.crew_leader_index1 != 0 || !e.on_map()) continue;
        e.suspicion = 400;   // over 5 * (4 * 0 + 32) = 160
        hot.push_back(i);
    }
    EXPECT_EQ(hot.size(), std::size_t{4});
    w->debug_run_gang_ai();
    int bound_hot = 0, bound_cold = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        const bool bound = e.crew_leader_index1 != 0 || (e.raw_tag == 28 && e.type_index == 31);
        const bool is_hot = std::find(hot.begin(), hot.end(), i) != hot.end();
        if (bound && is_hot) ++bound_hot;
        if (bound && !is_hot) ++bound_cold;
    }
    std::printf("  bound: hot %d of %zu, others %d\n", bound_hot, hot.size(), bound_cold);
    EXPECT_EQ(bound_hot, 0);
    EXPECT(bound_cold > 0);
}

// W1.3: the staff pay's +0x15C tail (0x4B4D40 L744-L792): a parked man whose vt+0x10C
// (0x6F95C0: (+0x80 / 4 + the ten skills) / 11) reads under 32 goes through 0x6D8360: 0x6D40A0
// (-10) on the lists, off the gang, dead; every pool man fears the gang 16 more (0x5A2BB0).
// One at 32 or more stays parked. Red before: both stayed parked.
GOC_TEST(w1_staff_pay_executes_a_weak_parked_man) {
    if (!w1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w1_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->debug_skip_opening_plan();
    const std::size_t g = 2;
    w->debug_set_gang_budget(g, 1000000);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 3; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 || e.crew_leader_index1 != 0 || !e.on_map()) continue;
        men.push_back(i);
    }
    EXPECT_EQ(men.size(), std::size_t{3});
    if (men.size() < 3) return;
    Entity& weak = all[men[0]];
    Entity& strong = all[men[1]];
    Entity& pool_man = all[men[2]];
    for (Entity* p : {&weak, &strong}) {
        p->parked = true;
        p->arrested = true;
        p->custody = true;
    }
    weak.intelligence = 40;
    w1_set_skills(weak, 10);      // (10 + 100) / 11 = 10
    strong.intelligence = 200;
    w1_set_skills(strong, 60);    // (50 + 600) / 11 = 59
    pool_man.attitude_fear[g] = 100;
    pool_man.loyalty = 100;
    if (pool_man.wage == 0) pool_man.wage = 50;
    w->debug_run_gang_ai();
    EXPECT(!weak.alive);
    EXPECT_EQ(weak.gang, -1);
    EXPECT(!weak.parked);
    EXPECT(strong.alive);
    EXPECT(strong.parked);
    EXPECT_EQ(strong.gang, static_cast<int>(g));
    std::printf("  pool man fear %d loyalty %d\n", static_cast<int>(pool_man.attitude_fear[g]),
                static_cast<int>(pool_man.loyalty));
    EXPECT_EQ(static_cast<int>(pool_man.attitude_fear[g]), 116);
    EXPECT_EQ(static_cast<int>(pool_man.loyalty), 90);
}

// W1.1: Assets' keeper pass 0x4B4500 counts the gang's racket keepers whose 0x5A4400 is over
// 3 * +0x4B4 + 140; with a count the bribe block (0x4B3C50 L133-L316) picks, among the
// priests whose hostility - 32 * +0x4BA is over 160, the one with the most turf cells within
// 25 of his +0x70, and plants kind 0x11 {+0x20 him, +0x18 his spot, +0x24 RELIGIOUS 2000 +
// 2000 * res / 255}, the budget +0x518 paying. Not under the budget: GainMoney's price.
// Red before: the recode never planted a kind-0x11 order on a person.
GOC_TEST(w1_assets_bribes_the_hostile_priest_on_its_turf) {
    if (!w1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w1_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    CityGrid& grid = w1_grid(*w);
    const std::size_t g = 1;
    // The keeper gate: one of the gang's racket shops on its turf made hostile.
    Cell* shop = nullptr;
    for (Cell& c : grid.cells_mutable()) {
        if (c.racket_gang != static_cast<int>(g) || c.master_col != 0xFFFF) continue;
        if (c.type < 1 || c.type > 11 || !goc::core::keeper_is_class15(c)) continue;
        const int r = static_cast<int>(c.fine_row % 5), k = static_cast<int>(c.fine_col % 5);
        if (r < 1 || r > 3 || k < 1 || k > 3) continue;
        const auto* cl = grid.block_claims(c.fine_col / 5u, c.fine_row / 5u);
        if (!cl || (*cl)[g] == 0) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    for (Cell& c : grid.cells_mutable())
        for (std::size_t k = 0; k < 4; ++k) {
            c.occ_hostility[k] = 100;
            c.occ_fear[k] = 100;
        }
    EXPECT_EQ(w->debug_ai_keeper_tolerance(g), 0);
    shop->occ_hostility[g] = 250;
    shop->occ_fear[g] = 0;   // (250 + 256) >> 1 = 253 > 3 * 5 + 140
    EXPECT_EQ(w->debug_ai_keeper_tolerance(g), 1);
    // The priests: all calm, then two hostile, one on the turf.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> priests;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Building && all[i].raw_tag == 24 && all[i].alive) {
            all[i].attitude_hostility[g] = 150;
            priests.push_back(i);
        }
    std::printf("  %zu priests\n", priests.size());
    EXPECT(priests.size() >= 2u);
    if (priests.size() < 2) return;
    Entity& far = all[priests[0]];
    Entity& near = all[priests[1]];
    far.anchor_col = 2;   // off any turf: no count
    far.anchor_row = 2;
    near.anchor_col = static_cast<std::int16_t>(shop->fine_col);
    near.anchor_row = static_cast<std::int16_t>(shop->fine_row);
    far.attitude_hostility[g] = 220;
    near.attitude_hostility[g] = 200;
    near.attitude_fear[g] = 40;
    goc::core::Order o;
    std::int64_t price = 0;
    w->debug_set_gang_budget(g, 1000000);
    const std::int64_t budget0 = w->gangs()[g].ledger.ai_budget;
    const int r = w->debug_ai_assets_bribe(g, &o, &price);
    std::printf("  bribe result %d kind %d target %u money %d\n", r, static_cast<int>(o.kind),
                o.target_index1, o.money);
    EXPECT_EQ(r, 1);
    const int res = ((200 - 40 + 256) >> 1) & 0xFF;
    const int quote = 2000 + 2000 * res / 255;
    EXPECT(o.kind == goc::core::OrderKind::BribePerson);
    EXPECT_EQ(o.target_index1, static_cast<std::uint32_t>(priests[1]) + 1);
    EXPECT_EQ(o.money, quote);
    EXPECT_EQ(static_cast<int>(o.dest_col), static_cast<int>(near.anchor_col));
    EXPECT_EQ(w->gangs()[g].ledger.ai_budget, budget0 - quote);
    // 160 after the band: no pick. Not under the budget: GainMoney's price.
    near.attitude_hostility[g] = 160;
    EXPECT_EQ(w->debug_ai_assets_bribe(g, nullptr, &price), 0);
    near.attitude_hostility[g] = 200;
    w->debug_set_gang_budget(g, quote);
    price = 0;
    EXPECT_EQ(w->debug_ai_assets_bribe(g, nullptr, &price), 2);
    EXPECT_EQ(price, static_cast<std::int64_t>(quote));
}

// W1.1: the planted kind-0x11 order runs through the order system's existing Bribe exec
// (0x4D0060 -> 0x4DD6A0): a briber whose +0x80 + +0xB2 beats the priest's 0x5A4400 sets the
// priest's hostility toward the gang to 80% and his fear to 110% (C19: 178 / 68 -> 142 / 74).
// Red before: no planter made the order.
GOC_TEST(w1_planted_priest_bribe_runs_the_bribe_exec) {
    if (!w1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w1_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->debug_skip_opening_plan();
    const std::size_t g = 1;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t pi = SIZE_MAX, man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (pi == SIZE_MAX && all[i].kind == EntityKind::Building && all[i].raw_tag == 24 &&
            all[i].alive)
            pi = i;
        if (man == SIZE_MAX && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == 29 && all[i].on_map())
            man = i;
    }
    EXPECT(pi != SIZE_MAX && man != SIZE_MAX);
    if (pi == SIZE_MAX || man == SIZE_MAX) return;
    Entity& priest = all[pi];
    priest.attitude_hostility[g] = 178;
    priest.attitude_fear[g] = 68;
    Entity& b = all[man];
    b.intelligence = 250;
    b.intimidation = 250;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BribePerson;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_id = priest.id;
    o.target_index1 = static_cast<std::uint32_t>(pi) + 1;
    o.dest_col = static_cast<std::uint16_t>(priest.anchor_col);
    o.dest_row = static_cast<std::uint16_t>(priest.anchor_row);
    o.money = 100;
    w->debug_set_gang_cash(g, 100000);
    w->orders().assign(man, o);
    int ticks = 0;
    for (; ticks < 20000 && priest.attitude_hostility[g] == 178; ++ticks) w->debug_run_ticks(1);
    std::printf("  priest at (%d,%d) fine (%u,%u); after %d ticks: hostility %u fear %u\n",
                priest.anchor_col, priest.anchor_row, priest.fine_col, priest.fine_row, ticks,
                priest.attitude_hostility[g], priest.attitude_fear[g]);
    EXPECT_EQ(static_cast<int>(priest.attitude_hostility[g]), 142);
    EXPECT_EQ(static_cast<int>(priest.attitude_fear[g]), 74);
}
