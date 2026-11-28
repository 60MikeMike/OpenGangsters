// (batch 2, 2026-11-04): the orders / combat / police
// leftovers — (combat choreography) onward, plus the
// GOCS v44 ladder. (the pins live in test_group_time.cpp.)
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

#include "core/map/gang_host.h"
#include "core/combat/choreo.h"
#include "core/police/justice.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/target_gate.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::vector<char> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

// A scripted draw sequence (each next_u32 returns the next value, then 0).
struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return i < v.size() ? v[i++] : 0; }
    void seed(std::uint32_t) override {}
};

Entity person(std::uint16_t c, std::uint16_t r) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 16;
    e.fine_col = c;
    e.fine_row = r;
    e.sub_x = 48;
    e.sub_y = 48;
    return e;
}

}  // namespace

// §1.4: 0x5DC080 on the street — rng(0x1D7)%3-1 / rng(0x1D8)%3-1
// (both 0 -> dx forced 1), the timer rng(0x2A6)%100; the person leaves the
// alive state at once. A dead person does not catch fire.
GOC_TEST(regrade40_set_on_fire_street_draws) {
    goc::core::BurnEnv env;   // no grid: not inside a building
    Entity e = person(10, 10);
    ScriptRng r;
    r.v = {1, 1, 237};   // dx 0, dy 0 -> forced (1, 0); timer 37
    EXPECT(goc::core::set_on_fire(e, env, r));
    EXPECT(!e.alive);
    EXPECT(e.burning);
    EXPECT_EQ(static_cast<int>(e.burn_dx), 1);
    EXPECT_EQ(static_cast<int>(e.burn_dy), 0);
    EXPECT_EQ(static_cast<int>(e.burn_timer), 37);
    EXPECT_EQ(r.i, 3u);
    Entity f = person(10, 10);
    ScriptRng r2;
    r2.v = {0, 2, 5};   // dx -1, dy +1
    EXPECT(goc::core::set_on_fire(f, env, r2));
    EXPECT_EQ(static_cast<int>(f.burn_dx), -1);
    EXPECT_EQ(static_cast<int>(f.burn_dy), 1);
    EXPECT(!goc::core::set_on_fire(f, env, r2));   // burning != alive
}

// §1.4: the goal-9 executor — death at timer >= 100 (the timer
// steps by tickSpeed per person update) or on crossing into a missing /
// built cell; the body is action 13.
GOC_TEST(regrade40_burning_run_ends_in_death) {
    std::vector<Entity> all{person(10, 10)};
    all[0].alive = false;
    all[0].burning = true;
    all[0].burn_dx = 0;
    all[0].burn_dy = 0;   // standing burn: no crossing
    all[0].burn_timer = 98;
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 1), 0);   // 98 -> 99
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 1), 0);   // 99 -> 100
    EXPECT(all[0].burning);
    EXPECT_EQ(goc::core::tick_burning(all, nullptr, 1), 1);   // >= 100: Die
    EXPECT(!all[0].burning);
    EXPECT_EQ(static_cast<int>(all[0].action), 13);
    // A crossing with no grid cell beyond is a wall: Die in place.
    std::vector<Entity> run{person(10, 10)};
    run[0].alive = false;
    run[0].burning = true;
    run[0].burn_dx = 1;
    run[0].sub_x = 94;
    EXPECT_EQ(goc::core::tick_burning(run, nullptr, 1), 1);
    EXPECT_EQ(static_cast<int>(run[0].fine_col), 10);
}

// §1.6: 0x6201F0 — variant rng(0x2E6)%3 (the 0x43E100 ctor),
// then sub +- rng(0x273/0x274)%48 - 24 clamped 0..95; 32-tick life.
GOC_TEST(regrade40_impact_puff_draws_and_clamp) {
    Entity t = person(7, 9);
    t.sub_x = 10;
    t.sub_y = 90;
    ScriptRng r;
    r.v = {5, 0, 47};   // variant 2; x = 0 + 10 - 24 -> 0; y = 47 + 90 - 24 -> 95
    const goc::core::ImpactPuff p = goc::core::spawn_impact_puff(t, r);
    EXPECT_EQ(static_cast<int>(p.variant), 2);
    EXPECT_EQ(static_cast<int>(p.sub_x), 0);
    EXPECT_EQ(static_cast<int>(p.sub_y), 95);
    EXPECT_EQ(static_cast<int>(p.col), 7);
    EXPECT_EQ(static_cast<int>(p.row), 9);
    EXPECT_EQ(static_cast<int>(p.life), 32);
}

// §1.2: the flee goal ends past 960 px (10 cells) on an axis.
GOC_TEST(regrade40_flee_end_distance) {
    Entity threat = person(50, 50);
    Entity e = person(60, 50);   // exactly 960 px: still fleeing
    EXPECT(!goc::core::flee_far_enough(e, threat));
    e.sub_x = 49;
    EXPECT(goc::core::flee_far_enough(e, threat));
    Entity n = person(50, 39);
    n.sub_y = 47;
    EXPECT(goc::core::flee_far_enough(n, threat));
}

// §1.2 (0x5DBF30): a civilian on the street flees — an auto
// GoTo preempts his queue, away from the threat; it ends 10 cells out.
GOC_TEST(regrade40_start_flee_preempts_and_ends) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    std::size_t civ = SIZE_MAX, thr = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        if (civ == SIZE_MAX && w->orders().queue(i)) civ = i;
        else if (thr == SIZE_MAX) thr = i;
    }
    EXPECT(civ != SIZE_MAX && thr != SIZE_MAX);
    if (civ == SIZE_MAX || thr == SIZE_MAX) return;
    all[thr].fine_col = all[civ].fine_col;
    all[thr].fine_row = static_cast<std::uint16_t>(all[civ].fine_row + 1);
    w->reanchor_systems();   // the moved World's system contexts
    auto& orders = const_cast<goc::core::OrderSystem&>(w->orders());
    EXPECT(orders.start_flee(civ, thr, const_cast<goc::core::EntityStore&>(w->entities()),
                             w->movement()));
    EXPECT_EQ(all[civ].flee_from1, static_cast<std::uint32_t>(thr) + 1);
    const goc::core::Order* cur = w->orders().queue(civ)->current();
    EXPECT(cur && cur->kind == OrderKind::GoTo);
    if (cur) {
        EXPECT((cur->flags & goc::core::kOrderAutoIssued) != 0);
        EXPECT(cur->dest_row < all[civ].fine_row || all[civ].fine_row == 0);
    }
    // A second notify while running is ignored.
    EXPECT(!orders.start_flee(civ, thr, const_cast<goc::core::EntityStore&>(w->entities()),
                              w->movement()));
    // Ten cells clear of the threat: the goal pops on the next person update.
    all[civ].fine_row = static_cast<std::uint16_t>(all[thr].fine_row >= 12 ? all[thr].fine_row - 12 : all[thr].fine_row + 12);
    w->debug_tick_orders();
    w->debug_tick_orders();
    EXPECT_EQ(all[civ].flee_from1, 0u);
}

// GOCS v44: the burning / flee goal state round-trips; a v41
// file (pre-v44) loads with nobody burning or fleeing.
GOC_TEST(savestate_v44_lane_b7_choreography_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive) {
            if (a == SIZE_MAX) a = i;
            else { b = i; break; }
        }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    all[a].alive = false;
    all[a].burning = true;
    all[a].burn_timer = 41;
    all[a].burn_dx = -1;
    all[a].burn_dy = 1;
    all[b].flee_from1 = static_cast<std::uint32_t>(a) + 1;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v44_b7");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e41 = 0, e42 = 0, e43 = 0, e44 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v41") e41 = end;
            if (name == "v42") e42 = end;
            if (name == "v43") e43 = end;
            if (name == "v44") e44 = end;
        }
        // Stitch: the v42 and the v43 sit between v41 and v44;
        // v44 = 4 (count) + 2 x 12 (two sparse rows) after v43.
        EXPECT(e41 > 0 && e41 < e42 && e42 < e43 && e43 + 4 + 2 * 12 == e44 &&
               e44 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& p = w2->entities().all();
        EXPECT(p[a].burning);
        EXPECT_EQ(static_cast<int>(p[a].burn_timer), 41);
        EXPECT_EQ(static_cast<int>(p[a].burn_dx), -1);
        EXPECT_EQ(static_cast<int>(p[a].burn_dy), 1);
        EXPECT_EQ(p[b].flee_from1, static_cast<std::uint32_t>(a) + 1);
    }
    EXPECT(restamp(tmp, 41));
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        people_of(*w3)[b].flee_from1 = 3;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (const Entity& e : w3->entities().all()) {
            EXPECT(!e.burning);
            EXPECT_EQ(e.flee_from1, 0u);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The 0x576B30 detective draw — the pool officer
// minimising |R - res_o(g)| + |R - o+0x70| (R = 128, the documented
// department reduction), first minimum in pool order; the squeal skill is
// that officer's +0x70 (police_stats[0]).
GOC_TEST(regrade39_pick_detective_minimises_comparator) {
    std::vector<Entity> all(4);
    for (Entity& e : all) {
        e.kind = EntityKind::Person;
        e.raw_tag = 17;
    }
    all[0].police_stats[0] = 40;    // |128-40| = 88
    all[1].police_stats[0] = 150;   // 22
    all[2].police_stats[0] = 110;   // 18 ...
    all[2].attitude_hostility[1] = 168;   // ... + |128 - (168-128+256)/2 = 148| = 20 -> 38
    all[3].police_stats[0] = 106;   // 22 (ties officer 1; officer 1 is first)
    const std::vector<std::size_t> pool{0, 1, 2, 3};
    EXPECT_EQ(goc::core::pick_detective(pool, 0, all, 1), 1u);
    EXPECT_EQ(goc::core::pick_detective(pool, 2, all, 1), 3u);   // searched from 2
    EXPECT_EQ(goc::core::pick_detective(pool, 0, all, -1), 2u);  // no gang: res = 128
    EXPECT_EQ(goc::core::pick_detective(pool, 4, all, 1), 4u);   // exhausted
}

// The Ambush exec 0x4D2840 — an empty area ends
// the order; with an area the squad heads for a random point inside it
// (phase 1) and does not complete on its own.
GOC_TEST(sweep17_ambush_random_area_point_loop) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->reanchor_systems();
    auto& all = people_of(*w);
    std::size_t u = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map() && all[i].gang >= 0 &&
            all[i].raw_tag == 29 && w->orders().queue(i)) {
            u = i;
            break;
        }
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    {   // stand him on pavement (scenario hoods start indoors)
        bool parked = false;
        for (int r = 0; r <= 12 && !parked; ++r)
            for (int dy = -r; dy <= r && !parked; ++dy)
                for (int dx = -r; dx <= r && !parked; ++dx) {
                    const int c = 100 + dx, rr = 80 + dy;
                    if (!w->movement().walkable(c, rr)) continue;
                    all[u].fine_col = static_cast<std::uint16_t>(c);
                    all[u].fine_row = static_cast<std::uint16_t>(rr);
                    parked = true;
                }
        EXPECT(parked);
    }
    auto& orders = const_cast<goc::core::OrderSystem&>(w->orders());
    goc::core::Order o;
    o.kind = OrderKind::Ambush;
    o.area.resize(40, 32);
    const int bx = all[u].fine_col / 5, by = all[u].fine_row / 5;
    o.area.set(bx, by);
    orders.clear(u);
    orders.assign(u, o);
    w->debug_tick_orders();
    const goc::core::Order* cur = w->orders().queue(u)->current();
    EXPECT(cur && cur->kind == OrderKind::Ambush);
    if (cur) {
        EXPECT_EQ(static_cast<int>(cur->phase()), 1);
        EXPECT_EQ(cur->dest_col / 5, bx);
        EXPECT_EQ(cur->dest_row / 5, by);
    }
    for (int k = 0; k < 400; ++k) w->debug_tick_orders();
    cur = w->orders().queue(u)->current();
    EXPECT(cur && cur->kind == OrderKind::Ambush);   // loops, never springs-and-ends
    // An order whose blob A is empty (no area, no destination) ends at once.
    goc::core::Order none;
    none.kind = OrderKind::Ambush;
    orders.clear(u);
    orders.assign(u, none);
    w->debug_tick_orders();
    EXPECT(!w->orders().queue(u)->has_current());
}

// The racket setter's claim steps (0x526570 @0x5265E4 / @0x52682A)
// — CityGrid::step_block_claim; a keeper install (0x526570's teardown) steps -1.
GOC_TEST(ord10b_racket_setter_claim_steps) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    goc::core::Cell* rk = nullptr;
    for (goc::core::Cell& c : grid->cells_mutable())
        if (c.racket_gang >= 0 && c.racket_gang < 4) { rk = &c; break; }
    EXPECT(rk != nullptr);
    if (!rk) return;
    const int g = rk->racket_gang;
    const auto claim = [&]() {
        return static_cast<int>(
            (*grid->block_claims(rk->fine_col / 5u, rk->fine_row / 5u))[static_cast<std::size_t>(g)]);
    };
    const int before = claim();
    grid->step_block_claim(rk->fine_col, rk->fine_row, g, +1);
    EXPECT_EQ(claim(), std::min(255, before + 1));
    grid->step_block_claim(rk->fine_col, rk->fine_row, g, -1);
    EXPECT_EQ(claim(), before);
    goc::core::keeper_install_clears_racket(*grid, *rk);
    EXPECT_EQ(claim(), std::max(0, before - 1));
    EXPECT_EQ(static_cast<int>(rk->racket_gang), -1);
}

// The Intimidate site predicate (target_gate.h) — a keeper-run
// type 3/9 business with a clean flag word stages; a flagged shop, a
// fronted business and the street refuse.
GOC_TEST(ord6b_intimidate_site_stage_predicate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    int human = 0;
    for (std::size_t gi = 0; gi < w->gangs().size(); ++gi)
        if (w->gangs()[gi].human) human = static_cast<int>(gi);
    goc::core::Cell* shop = nullptr;
    goc::core::Cell* street = nullptr;
    for (goc::core::Cell& c : grid->cells_mutable()) {
        if (!shop && (c.type == 3 || c.type == 9) && c.master_col == 0xFFFF &&
            c.occupied && c.runner_gang < 0 && !c.premises)
            shop = &c;
        if (!street && c.type == 0) street = &c;
    }
    EXPECT(shop != nullptr && street != nullptr);
    if (!shop || !street) return;
    shop->order_flags = 0;
    EXPECT(goc::game::stage_intimidate_site_ok(*grid, shop->fine_col, shop->fine_row, human));
    shop->order_flags = 4;
    EXPECT(!goc::game::stage_intimidate_site_ok(*grid, shop->fine_col, shop->fine_row, human));
    shop->order_flags = 0;
    shop->runner_gang = static_cast<std::int8_t>(human);
    EXPECT(!goc::game::stage_intimidate_site_ok(*grid, shop->fine_col, shop->fine_row, human));
    shop->runner_gang = -1;
    EXPECT(!goc::game::stage_intimidate_site_ok(*grid, street->fine_col, street->fine_row, human));
}

// (04 §4 step 6): a held lawyer (tag 27, +0xEC) / accountant
// (tag 26, +0xAC) loses its vehicle-list head on the prisoner pass.
GOC_TEST(regrade38_prisoner_pass_drops_vehicle_lists) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    std::size_t lw = SIZE_MAX, hd = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive) continue;
        if (lw == SIZE_MAX && all[i].raw_tag == 27) lw = i;
        else if (hd == SIZE_MAX && all[i].raw_tag == 28) hd = i;
    }
    EXPECT(lw != SIZE_MAX && hd != SIZE_MAX);
    if (lw == SIZE_MAX || hd == SIZE_MAX) return;
    for (std::size_t i : {lw, hd}) {
        all[i].custody = true;
        all[i].arrested = true;
        all[i].lt_vehicles = {1, 2, 0};
    }
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    goc::core::DefaultRng rng;
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(all[lw].lt_vehicles[0], 0);
    EXPECT_EQ(all[lw].lt_vehicles[1], 0);
    EXPECT_EQ(all[hd].lt_vehicles[0], 1);   // a lieutenant's +0x220 list stays
}
