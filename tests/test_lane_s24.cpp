// (2026-11-14): the +0x27C port on lane/s13, continued (onward).
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

std::optional<goc::data::CrimeTable> s24_crimes() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

// Scene1 as the app loads it: the Crime table set before the load (session.cpp).
std::optional<World> s24_scene1(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// S24: task 30 0x6760B0 marks the posting spots in a 200x160 cell bitmap
// along the 0x60AD60 spiral from the HQ (+0x2D0), up to 0x568160(15) of them (0x675F50
// returns count < cap), and 0x6753B0 batches the marks into at most 10 crew-1 area orders,
// each grown by 0x6756F0 nearest-next until the 0x5679E0 case-15 tour from the HQ beats
// city+0x86E8 (12,000). The capacity is 11000 * 32000 / the case-15 tour of the whole map
// from (100, 80); for case 18 the same formula gives 24, which C6's spiral cap 1,296 =
// 6 * (int16)(9 * cap) reads. Retail at counter 0 (C4,
// c4_rival_growth_log.txt: the four ORD lines of task 30 per gang, their areas in the GT
// lines): g1 5 / 7 / 5 / 3 cells, g2 7 / 7 / 2 / 4. The recode reads g2's exactly and
// g1's first two and its total (its third and fourth split 6 / 2: one cell moves; not
// settled statically). S23's port planted 10 single-site orders, taken in
// grid order.
GOC_TEST(s24_task30_batches_the_posting_spots_into_area_orders) {
    auto ct = s24_crimes();
    auto w = s24_scene1(ct ? &*ct : nullptr);
    if (!w || !ct) { std::printf("  (skipped: no install)\n"); return; }
    const int cap18 = w->debug_ai_order_capacity(OrderKind::ExtortBusiness);
    const int cap15 = w->debug_ai_order_capacity(OrderKind::Recruit);
    std::printf("  0x568160: case 18 %d, case 15 %d\n", cap18, cap15);
    EXPECT_EQ(cap18, 24);
    EXPECT(cap15 >= 20);   // Scene1's 20 sites all fit
    goc::core::OrderTimeEnv env;
    env.grid = w->grid();
    env.entities = &w->entities();
    env.crimes = &*ct;
    for (std::size_t g = 1; g <= 2; ++g) {
        const auto& gd = w->gangs()[g];
        const std::vector<Order> batch = w->debug_ai_recruit_batch(g);
        std::vector<int> sizes;
        int total = 0;
        for (const Order& o : batch) {
            EXPECT(o.kind == OrderKind::Recruit);
            EXPECT_EQ(static_cast<int>(o.crew), 1);
            EXPECT_EQ(static_cast<int>(o.area.w), 200);
            const int n = o.area.count();
            const int t = goc::core::order_time_cost(o, gd.hq_col, gd.hq_row, false, env);
            std::printf("  g%zu order: %d cells, tour %d:", g, n, t);
            for (int y = 0; y < o.area.h; ++y)
                for (int x = 0; x < o.area.w; ++x)
                    if (o.area.test(x, y)) std::printf(" (%d,%d)", x, y);
            std::printf("\n");
            EXPECT(n > 0);
            EXPECT(t <= goc::core::kGroupTimeBudget);
            sizes.push_back(n);
            total += n;
        }
        std::printf("  g%zu: %zu orders, %d cells\n", g, batch.size(), total);
        EXPECT_EQ(batch.size(), 4u);
        EXPECT_EQ(total, 20);
        if (g == 2) EXPECT(sizes == (std::vector<int>{7, 7, 2, 4}));
        if (g == 1 && sizes.size() >= 2) EXPECT(sizes[0] == 5 && sizes[1] == 7);
    }
}

// S24 (replaces s14_ai_hire_rolls_its_intelligence_off_the_table, whose subject was the
// retired HQ spawn's chargen roll): what 0x6D7080's hire arm does to a listed free hood.
// L285-L300 (tag 29, no employer): the register 0x6D8D10 puts him in the gang (+0x74, the
// faction bits L26), sets his position to the HQ +0x2D0 (vt+0x04, L28) and his home
// +0x3E / +0x3F to it (L29-L31), quotes him (0x404A16 -> 0x460A20, L32) and pays that:
// +0x7E := +0x9A (L34); his gun goes into the gang's stock and +0xC4 := 0 (L36-L60). Back in
// 0x6D7080 his +0xBC / +0xC0 crew links are zeroed. The recode left him where he stood.
GOC_TEST(s24_ai_hire_arm_stamps_the_listed_man) {
    auto ct = s24_crimes();
    auto w = s24_scene1(ct ? &*ct : nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& gd = w->gangs()[1];
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::Entity fa;
    fa.id = 0xFA243000u;
    fa.kind = goc::core::EntityKind::Person;
    fa.raw_tag = 29;
    fa.source_section = 0xFE;
    fa.gang = -1;
    fa.fine_col = static_cast<std::uint16_t>(gd.hq_col + 9);
    fa.fine_row = static_cast<std::uint16_t>(gd.hq_row + 4);
    fa.intelligence = 70;
    fa.stealth = 30;
    fa.intimidation = 25;
    fa.firearms = 35;
    fa.weapon = 9;   // a pistol
    ents.add(fa);
    const std::size_t man = ents.all().size() - 1;
    w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
    w->debug_set_gang_budget(1, 50000);
    // The gang's +0x828 holds a failed Explore, so 0x6F9F60 passes him (L285-L286).
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    long stock0 = 0;
    for (int s = 0; s < World::kArmorySlots; ++s) stock0 += w->armory(1)[s];
    w->debug_run_ai_recruit(1);
    const goc::core::Entity& e = w->entities().all()[man];
    long stock1 = 0;
    for (int s = 0; s < World::kArmorySlots; ++s) stock1 += w->armory(1)[s];
    std::printf("  gang %d at (%u,%u) home (%u,%u) wage %u demand %u quote %d weapon %u stock %ld -> %ld\n",
                e.gang, e.fine_col, e.fine_row, e.home_col, e.home_row, e.wage, e.wage_demand,
                goc::core::wage_quote(e), e.weapon, stock0, stock1);
    EXPECT_EQ(e.gang, 1);
    EXPECT_EQ(static_cast<int>(e.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(e.fine_row), gd.hq_row);
    EXPECT(e.has_home);
    EXPECT_EQ(static_cast<int>(e.home_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(e.home_row), gd.hq_row);
    EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e));
    EXPECT_EQ(e.wage_demand, e.wage);
    EXPECT_EQ(static_cast<int>(e.weapon), 0);
    EXPECT_EQ(stock1, stock0 + 1);
    EXPECT_EQ(e.crew_leader_index1, 0u);
}

// S24: 0x6D7080 L268-L300 hires a listed hood with no employer only when one of the three
// money clauses holds AND he is a tag 29 AND (0x6F9F60(him, +0x828) || +0x148 < 4).
// 0x6F9F60 is 0 for a man under Intelligence 32; else 1 for a failed kind outside its table
// (12 Explore among them), or for a tabled kind whose skills he holds at 20 or more. The
// recode ORed that arm with the money clauses, so a gang under its roster target (30 + a / 2,
// L268) hired every listed man.
GOC_TEST(s24_free_hood_is_hired_for_a_failed_kind_only) {
    auto ct = s24_crimes();
    struct Case { const char* what; std::uint8_t intel; std::uint32_t mask; int gang; };
    const Case cases[] = {
        {"no failed kind", 70, 0u, -1},            // not hired, though g1 is under its target
        {"failed Explore", 70, 1u << 12, 1},       // kind 12 is outside 0x6F9F60's table
        {"Intelligence 20", 20, 1u << 12, -1},     // under 32: 0x6F9F60 returns 0
        {"failed Intimidate, no skill", 70, 1u << 19, -1},   // 0x40: Intimidation under 20
    };
    for (const Case& k : cases) {
        auto w = s24_scene1(ct ? &*ct : nullptr);
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        const auto& gd = w->gangs()[1];
        auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
        goc::core::Entity fa;
        fa.id = 0xFA244000u;
        fa.kind = goc::core::EntityKind::Person;
        fa.raw_tag = 29;
        fa.source_section = 0xFE;
        fa.gang = -1;
        fa.fine_col = static_cast<std::uint16_t>(gd.hq_col + 1);
        fa.fine_row = static_cast<std::uint16_t>(gd.hq_row + 1);
        fa.intelligence = k.intel;
        fa.intimidation = 10;
        ents.add(fa);
        const std::size_t man = ents.all().size() - 1;
        w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
        w->debug_set_gang_budget(1, 50000);
        w->debug_set_gang_failed_kinds(1, k.mask);
        w->debug_run_ai_recruit(1);
        std::printf("  %s: gang %d\n", k.what, w->entities().all()[man].gang);
        EXPECT_EQ(w->entities().all()[man].gang, k.gang);
    }
}

// S24: an AI gang's Recruit order with no person walks its area (0x4CF0A0 without a target):
// ph0 0x4D8950 takes the nearest cell 0x4D8EA0's kind-15 arm accepts (a type 3 / 9 building),
// ph3 offers to the free men there, ph4 waits CrimeTime[15] and clears the cell, and back to
// ph0 until none is left. S23's executor walked to the order's one destination, swept it
// once and ended, so a task-30 area order listed men at its first site only.
GOC_TEST(s24_ai_recruit_area_order_walks_every_site) {
    auto ct = s24_crimes();
    auto w = s24_scene1(ct ? &*ct : nullptr);
    if (!w || !ct) { std::printf("  (skipped: no install)\n"); return; }
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    std::size_t rec = SIZE_MAX;
    for (int outdoor = 1; outdoor >= 0 && rec == SIZE_MAX; --outdoor)
        for (std::size_t i = 0; i < all.size() && rec == SIZE_MAX; ++i) {
            const goc::core::Entity& e = all[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == 1 &&
                e.raw_tag == 29 && !e.arrested && !e.custody &&
                (!outdoor || w->movement().walkable(e.fine_col, e.fine_row)))
                rec = i;
        }
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    // g1's first task-30 order: the five sites nearest its HQ, chained.
    const std::vector<Order> batch = w->debug_ai_recruit_batch(1);
    EXPECT(!batch.empty());
    if (batch.empty()) return;
    Order o = batch.front();
    std::vector<std::pair<int, int>> sites;
    for (int y = 0; y < o.area.h; ++y)
        for (int x = 0; x < o.area.w; ++x)
            if (o.area.test(x, y)) sites.push_back({x, y});
    EXPECT(sites.size() >= 2u);
    // One free hood beside each site, as the weekly supply 0x661160 stations them.
    // S25 set-up re-pin (main's approval): 0x4CF0A0 ph3 (L553-L861) sweeps only the occupant
    // chain of the building at the order's cell and refuses a hood whose top passes
    // (40 + Intelligence) / 4 (L600-L604): each hood stands on its site with low skills.
    std::vector<std::size_t> men;
    for (std::size_t k = 0; k < sites.size(); ++k) {
        goc::core::Entity fa;
        fa.id = 0xFA240000u + static_cast<std::uint32_t>(k);
        fa.kind = goc::core::EntityKind::Person;
        fa.raw_tag = 29;
        fa.source_section = 0xFE;
        fa.gang = -1;
        fa.fine_col = static_cast<std::uint16_t>(sites[k].first);
        fa.fine_row = static_cast<std::uint16_t>(sites[k].second);
        fa.intelligence = 50;
        fa.stealth = fa.intimidation = fa.firearms = fa.business = fa.organisation = 10;
        fa.skills_aux = {6, 7, 8, 9, 10};
        ents.add(fa);
        men.push_back(ents.all().size() - 1);
    }
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    int t = 0;
    for (; t < 40000 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    std::printf("  %zu sites, the order ended after %d ticks\n", sites.size(), t);
    EXPECT(!w->orders().queue(rec)->has_current());
    int listed = 0;
    for (const std::size_t i : men)
        for (const std::uint32_t v : w->recruit_list(1))
            if (v == i + 1) ++listed;
    std::printf("  listed %d of %zu\n", listed, men.size());
    EXPECT_EQ(static_cast<std::size_t>(listed), men.size());
}

namespace {
int s24_free_men(const World& w, std::uint8_t tag) {
    int n = 0;
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang < 0 && e.raw_tag == tag &&
            e.source_section == World::kFreeMenSource && e.on_map())
            ++n;
    return n;
}
}  // namespace

// S24: a scenario load builds section 5's L6 men (0x450F80
// @0x453AEC..0x453BE2, appended to city+0x124 by 0x434960 @0x453BC8) and L5's hoods (city+0x64,
// 0x45C670 @0x453AAC) as free persons at their file cells. Scene1: 73 L6 men (14 tag 26, 14
// tag 27, 45 tag 29), all bits 15 and no employer, standing at the supply's quotas (5 hoods at
// the docks (118,123), 5 tag 26 at the bank (113,27)). The recode built none: 0 free 26 / 27 /
// 29 at the load, so week 0's Recruit sweeps found nobody, and the 26 / 27 parse dropped the
// men's cells.
GOC_TEST(s24_scenario_load_builds_section5_free_men) {
    auto w = s24_scene1(nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int n26 = s24_free_men(*w, 26), n27 = s24_free_men(*w, 27), n29 = s24_free_men(*w, 29);
    int docks = 0, bank = 0;
    for (const auto& e : w->entities().all()) {
        if (e.source_section != World::kFreeMenSource) continue;
        if (e.raw_tag == 29 && std::abs(e.fine_col - 118) <= 1 && std::abs(e.fine_row - 123) <= 1) ++docks;
        if (e.raw_tag == 26 && std::abs(e.fine_col - 113) <= 1 && std::abs(e.fine_row - 27) <= 1) ++bank;
    }
    std::printf("  free men at the load: 26 %d, 27 %d, 29 %d; docks %d hoods, bank %d clerks\n", n26, n27,
                n29, docks, bank);
    EXPECT_EQ(n26, 14);
    EXPECT_EQ(n27, 14);
    EXPECT(n29 >= 45);   // L6's 45, plus L5's placed hoods
    EXPECT_EQ(docks, 5);
    EXPECT_EQ(bank, 5);
}

// GOCS v65: the cohort round-trips; a v64 store written without it loads (the arm
// withdraws it).
GOC_TEST(s24_savestate_v65_free_men_ladder) {
    auto w = s24_scene1(nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int n0 = s24_free_men(*w, 29);
    const std::string tmp = goctest::temp_fixture("goc_s24_v65_free_men");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = s24_scene1(nullptr);
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(s24_free_men(*w2, 29), n0);
    }
    // A v64 writer had no cohort: drop it from the store, save, restamp 64.
    {
        auto& ev = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        ev.erase(std::remove_if(ev.begin(), ev.end(),
                                [](const goc::core::Entity& e) {
                                    return e.source_section == World::kFreeMenSource;
                                }),
                 ev.end());
        auto& store = const_cast<goc::core::EntityStore&>(w->entities());
        w->movement().bind(store);
        w->orders().bind(store, /*preserve=*/true);
    }
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 64));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = s24_scene1(nullptr);
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT_EQ(s24_free_men(*w3, 29), 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
