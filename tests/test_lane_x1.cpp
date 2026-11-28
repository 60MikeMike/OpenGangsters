// (wave 29): B5 (a pin: retail plants tasks 23 / 26 / 59 on the
// planner's own gang), B6 (the four mid-week rebinds touch only the men they
// add or move) and D10 (Adjust Protection SETS the keepers' demand on rows
// 1..3 x columns 0..3 of each picked block). And "X1".
#include <cstdlib>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::MovementSystem;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Heap-built in place: the World's systems keep pointers into its own members.
std::unique_ptr<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

EntityStore& store_of(World& w) { return const_cast<EntityStore&>(w.entities()); }

int human_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// ---- B6 helpers -----------------------------------------------------------
using Probes = std::vector<MovementSystem::WalkProbe>;

Probes probes_of(const World& w) {
    Probes out;
    for (std::size_t i = 0; i < w.entities().all().size(); ++i)
        out.push_back(w.movement().walk_probe(i));
    return out;
}

bool same_walk(const MovementSystem::WalkProbe& a, const MovementSystem::WalkProbe& b) {
    return a.has_agent == b.has_agent && a.walking == b.walking && a.directed == b.directed &&
           a.done == b.done && a.arrived == b.arrived && a.controlled == b.controlled &&
           a.stop_bit == b.stop_bit && a.held == b.held && a.dest_col == b.dest_col &&
           a.dest_row == b.dest_row && a.path_len == b.path_len &&
           a.idle_ticks == b.idle_ticks;
}

// A civilian on an errand, mid-route: his directed walk has a planned path.
std::size_t mid_route_walker(World& w) {
    const auto& all = w.entities().all();
    for (int t = 0; t < 1500; ++t) {
        w.debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || e.raw_tag != 16 || !e.alive) continue;
            const auto p = w.movement().walk_probe(i);
            if (p.has_agent && p.directed && !p.done && p.walking && p.path_len > 2) return i;
        }
    }
    return SIZE_MAX;
}

struct RebindRead {
    std::size_t walker = SIZE_MAX;
    std::size_t added = 0;       // men appended by the site
    std::size_t changed = 0;     // pre-existing men, not moved by the site, whose walk changed
    bool walker_kept = false;
    bool added_have_agents = true;
};

// Runs `site` with a walker mid-route; every man the site neither added nor moved
// must keep his walk state exactly (retail creates or re-registers one person).
RebindRead read_site(World& w, const std::function<void()>& site,
                     std::size_t skip = SIZE_MAX) {
    RebindRead r;
    r.walker = mid_route_walker(w);
    if (r.walker == SIZE_MAX) return r;
    const auto& all = w.entities().all();
    const std::size_t n0 = all.size();
    std::vector<std::pair<std::uint16_t, std::uint16_t>> pos;
    std::vector<bool> person;
    for (const Entity& e : all) {
        pos.emplace_back(e.fine_col, e.fine_row);
        person.push_back(e.kind == EntityKind::Person);
    }
    const Probes before = probes_of(w);
    site();
    const Probes after = probes_of(w);
    r.added = all.size() - n0;
    for (std::size_t i = 0; i < n0; ++i) {
        if (i == skip) continue;
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !person[i]) continue;          // destroyed
        if (e.fine_col != pos[i].first || e.fine_row != pos[i].second) continue;   // moved
        if (!same_walk(before[i], after[i])) ++r.changed;
    }
    const auto& wb = before[r.walker];
    const auto& wa = after[r.walker];
    r.walker_kept = same_walk(wb, wa) && wa.directed && !wa.done;
    for (std::size_t i = n0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && !after[i].has_agent) r.added_have_agents = false;
    return r;
}

void report(const char* site, const RebindRead& r) {
    std::printf("  %s: walker %zu kept %d, %zu added (agents %d), %zu other walkers changed\n",
                site, r.walker, r.walker_kept ? 1 : 0, r.added, r.added_have_agents ? 1 : 0,
                r.changed);
}

}  // namespace

// ---- REJECTED (retail) - the planner's own gang -------------------
// 0x73A130 L73-L95 picks every live gang whose stance byte planner+1211+slot is >= 2,
// its own slot included, and plants 26 {+8 = slot}; 0x73A3D0 L35-L39 gates 26 on the
// same byte and the target's life with no compare against the planner, and plants 59;
// 0x73F0F0 L159-L166 gates 59 on the target object alone, and its mayor arm (L272,
// case 1 L533-L541) orders a Kill on the target's lawyer. Scene1's g1 and g2 read
// Cease-fire on their own byte, so in the live plan a campaigning g1 / g2 runs
// 23 -> 26 -> 59 on itself and, when the rng gives 1, names its own lawyer; g3 (self
// byte 1) never plants 26 on itself. The recode has no `tg != g` test at any of the
// three (world.cpp case 23 / 26 / 59) and must not grow one (the sweep's proposed
// fix). s11_stop_winning_runs_against_the_planner_itself pins 59 alone (the
// debug_plan_attack hook); this pins the chain through the live plan.
// One stream (the user's ruling of 2026-11-25: the pin plays several RNG streams, as Q1's
// gates do; the roll-driven checks must hold on most of them, values unchanged, and the
// scene-data and lawyer-target checks on every stream). Stream k burns 11 * k draws after
// the set-up; stream 0 is the old one-game pin.
struct X1B5Checks {
    bool ran = false;
    std::array<bool, 2> ok{};
};
X1B5Checks x1_b5_stream(int burn) {
    X1B5Checks out;
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return out;
    wire_app_chargen_table(*w);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    // S32: a second tick, so the scene's orders take one person update (Person_Tick 0x4C3DD0
    // runs on the heavy tick only) before the AI weeks.
    w->advance(w->scheduler().tick_seconds());
    if (burn != 0) w->debug_burn_rng(burn);
    std::printf("  stream burn %d\n", burn);
    for (std::size_t g = 1; g < 4; ++g) w->politics().campaigning[g] = true;
    const std::array<std::uint8_t, 4> self0 = {w->gangs()[0].stance[0], w->gangs()[1].stance[1],
                                               w->gangs()[2].stance[2], w->gangs()[3].stance[3]};
    int own[4] = {}, plans = 0;
    for (int run = 0; run < 24; ++run) {
        w->debug_run_gang_ai();
        ++plans;
        for (const auto& n : w->ai_attack_notes())
            if (n.task == 59 && n.gang == n.target && n.gang < 4 &&
                n.kind == OrderKind::KillPerson) {
                ++own[n.gang];
                EXPECT_EQ(n.target_index1, w->gangs()[n.gang].attorney_index1);
            }
    }
    std::printf("  %d plans, self stance g1 %d g2 %d g3 %d: 59's Kill on the planner's own "
                "lawyer g1 %d, g2 %d, g3 %d\n", plans, self0[1], self0[2], self0[3], own[1],
                own[2], own[3]);
    EXPECT(self0[1] >= goc::core::kStanceCeaseFire);
    EXPECT(self0[2] >= goc::core::kStanceCeaseFire);
    EXPECT(self0[3] < goc::core::kStanceCeaseFire);
    // One sighting is the proof (the rng's case 1 is one in three; a gang with no lawyer
    // takes the Bomb wave instead).
    out.ran = true;
    out.ok[0] = own[1] + own[2] >= 1;
    out.ok[1] = own[3] == 0;
    return out;
}

// 27 streams by default (the user's ruling 2026-11-27, merge 45: the 59 rate is about 59%,
// 79 / 135 streams, too near a 9-stream majority; GOC_X1B5_STREAMS=<n> overrides); each roll check holds on more
// than half of them.
GOC_TEST(x1_b5_tasks_23_26_59_plant_on_the_planner_itself) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int n = 27;
    {
        char buf[16] = {};
        std::size_t len = 0;
#if defined(_MSC_VER)
        if (getenv_s(&len, buf, sizeof(buf), "GOC_X1B5_STREAMS") == 0 && len != 0)
            n = std::max(1, std::atoi(buf));
#else
        (void)len;
        (void)buf;
        if (const char* v = std::getenv("GOC_X1B5_STREAMS")) n = std::max(1, std::atoi(v));
#endif
    }
    static const char* kNames[2] = {"59 names g1's / g2's own lawyer", "g3 never on itself"};
    std::array<int, 2> pass{};
    int ran = 0;
    for (int k = 0; k < n; ++k) {
        const X1B5Checks r = x1_b5_stream(11 * k);
        if (!r.ran) continue;
        ++ran;
        for (int i = 0; i < 2; ++i)
            if (r.ok[static_cast<std::size_t>(i)]) ++pass[static_cast<std::size_t>(i)];
    }
    EXPECT(ran * 2 > n);
    for (int i = 0; i < 2; ++i) {
        std::printf("  check %-34s %d / %d streams\n", kNames[i],
                    pass[static_cast<std::size_t>(i)], ran);
        EXPECT(pass[static_cast<std::size_t>(i)] * 2 > ran);
    }
}

// ---- the rebinds --------------------------------------------------
// MovementSystem::bind cleared every walker's state (all Stand: every directed walk,
// every director's `controlled` flag and every hold gone) and CivilianDirector::bind
// put every civilian back Inside, at four mid-week sites. Retail touches one person:
// the spawns construct a new object with its own empty goal stack, and the hire
// register 0x6D8D10 works on its argument only. Each site now gives
// the men it appends an agent (ensure_agent, as hire() does) and resets the walk of a
// man it moves; every other walker keeps his walk.
GOC_TEST(x1_b6_police_reserve_spawn_keeps_the_walkers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const RebindRead r = read_site(*w, [&] { w->debug_run_police_upkeep(); });
    report("police upkeep", r);
    EXPECT(r.walker != SIZE_MAX);
    EXPECT(r.added > 0);
    EXPECT(r.walker_kept);
    EXPECT(r.added_have_agents);
    EXPECT_EQ(r.changed, 0u);
}

GOC_TEST(x1_b6_spy_keeper_spawn_keeps_the_walkers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    // A spy down: the week-0 keeper (0x6633F0) makes the one he leaves.
    const RebindRead r = read_site(*w, [&] {
        for (Entity& e : store_of(*w).all_mutable())
            if (e.kind == EntityKind::Person && e.raw_tag == 36 && e.alive) {
                e.alive = false;
                break;
            }
        (void)w->debug_spy_keeper();
    });
    report("spy keeper", r);
    EXPECT(r.walker != SIZE_MAX);
    EXPECT(r.added > 0);
    EXPECT(r.walker_kept);
    EXPECT(r.added_have_agents);
    EXPECT_EQ(r.changed, 0u);
}

GOC_TEST(x1_b6_weekly_population_keeps_the_walkers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const RebindRead r = read_site(*w, [&] { w->debug_run_weekly_population(); });
    report("weekly population", r);
    EXPECT(r.walker != SIZE_MAX);
    EXPECT(r.added > 0);
    EXPECT(r.walker_kept);
    EXPECT(r.added_have_agents);
    EXPECT_EQ(r.changed, 0u);
}

// The AI hire (0x6D7080's register 0x6D8D10): the hired man is set down at the HQ with
// his order deleted, so his walk ends; nobody else's does.
GOC_TEST(x1_b6_ai_recruit_resets_only_the_hired_man) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    wire_app_chargen_table(*w);
    const auto& gd = w->gangs()[1];
    EntityStore& ents = store_of(*w);
    Entity fa;
    fa.id = 0xFA1B6000u;
    fa.kind = EntityKind::Person;
    fa.raw_tag = 29;
    fa.source_section = 0xFE;
    fa.gang = -1;
    fa.sub_x = 48;
    fa.sub_y = 48;
    bool placed = false;
    for (int rad = 2; rad <= 12 && !placed; ++rad)
        for (int dy = -rad; dy <= rad && !placed; ++dy)
            for (int dx = -rad; dx <= rad && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (!w->movement().walkable(gd.hq_col + dx, gd.hq_row + dy)) continue;
                fa.fine_col = static_cast<std::uint16_t>(gd.hq_col + dx);
                fa.fine_row = static_cast<std::uint16_t>(gd.hq_row + dy);
                placed = true;
            }
    EXPECT(placed);
    if (!placed) return;
    fa.intelligence = 70;
    ents.add(fa);
    const std::size_t man = ents.all().size() - 1;
    w->movement().ensure_agent(man);
    w->orders().bind(ents, /*preserve=*/true);
    // He is walking somewhere when the hire takes him.
    EXPECT(w->movement().order_goto(man, gd.hq_col + 30, gd.hq_row));
    w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
    w->debug_set_gang_budget(1, 50000);
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    const RebindRead r = read_site(*w, [&] { w->debug_run_ai_recruit(1); }, man);
    const auto p = w->movement().walk_probe(man);
    std::printf("  hired man gang %d at (%u,%u): agent %d directed %d\n",
                ents.all()[man].gang, ents.all()[man].fine_col, ents.all()[man].fine_row,
                p.has_agent ? 1 : 0, p.directed ? 1 : 0);
    report("ai recruit", r);
    EXPECT_EQ(ents.all()[man].gang, 1);
    EXPECT(!p.directed);
    EXPECT(r.walker != SIZE_MAX);
    EXPECT(r.walker_kept);
    EXPECT_EQ(r.changed, 0u);
}

// ---- the demand SET ----------------------------------------------
// 0x4C9820 L40-L64 (04C/004C9820.txt): for each picked block, block +121 + code :=
// level, then the block's cells at rows 1..3 x columns 0..3 (block +20, three rows of
// four pointers, row stride 20 bytes): a type 3 / 9 cell whose occupier (vt+0xA8) is
// class 15 and whose racket (vt+0xB0) is the order-giver's gang gets vt+0x138 :=
// 50 * Protection(Economics +58) * level / 100. A SET: a lower level lowers the demand.
// The recode raised the demand only, on all 25 cells of ours, keeper or not.
GOC_TEST(x1_d10_adjust_protection_sets_the_keepers_demand) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto g = static_cast<std::size_t>(hg);
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const auto keeper = [](const Cell& c) {
        return (c.type == 3 || c.type == 9) && c.master_col == 0xFFFF &&
               c.master_row == 0xFFFF && c.occupied && c.runner_gang < 0 && !c.premises;
    };
    const auto inside = [](const Cell& c) {
        const int sc = c.fine_col % 5, sr = c.fine_row % 5;
        return sc <= 3 && sr >= 1 && sr <= 3;
    };
    // A keeper in a block's window; a gang-run business (occupier class 28 / 30, not a
    // keeper) in a window; and a cell of the keeper's block outside the window, row 0.
    // Stock blocks keep their businesses inside rows 1..3 x columns 0..3, so the third
    // is the block's row-0 street cell, given our racket: the old walk read any of the
    // 25 cells whose racket was ours.
    Cell* in = nullptr;
    Cell* run = nullptr;
    const int bw = static_cast<int>(grid->width()), bh = static_cast<int>(grid->height());
    for (auto& x : grid->cells_mutable()) {
        if (!in && keeper(x) && inside(x)) in = &x;
        if (!run && (x.type == 3 || x.type == 9) && x.master_col == 0xFFFF &&
            x.master_row == 0xFFFF && inside(x) && (x.runner_gang >= 0 || x.premises))
            run = &x;
    }
    EXPECT(in != nullptr && run != nullptr);
    if (!in || !run) return;
    Cell* edge = grid->at_mutable(in->fine_col / 5u * 5u + 2u, in->fine_row / 5u * 5u);
    EXPECT(edge != nullptr);
    if (!edge) return;
    const auto protection = [&](const Cell& c) {
        int p = 20;
        if (c.biz_kind < w->econ_state()->records.size())
            p = w->econ_state()->records[c.biz_kind].protection;
        return p;
    };
    for (Cell* c : {in, run, edge}) {
        c->racket_gang = static_cast<std::int8_t>(hg);
        c->racket_level = 2;
    }
    in->biz_prot_demand = 999;   // a raise-only stamp would leave it
    run->biz_prot_demand = 0;    // not a keeper: no stamp
    edge->biz_prot_demand = 0;   // outside the window: no stamp
    const std::size_t lt = [&] {
        EntityStore& ents = store_of(*w);
        Entity e;
        e.id = 0xEE10D000u;
        e.kind = EntityKind::Person;
        e.raw_tag = 28;
        e.source_section = 0xFF;
        e.gang = hg;
        e.fine_col = in->fine_col;
        e.fine_row = in->fine_row;
        ents.add(e);
        w->orders().bind(ents, /*preserve=*/true);
        return ents.all().size() - 1;
    }();
    Order adj;
    adj.kind = OrderKind::AdjustProtection;
    adj.money = 1;
    adj.area.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
    adj.area.set(in->fine_col / 5, in->fine_row / 5);
    adj.area.set(run->fine_col / 5, run->fine_row / 5);
    w->orders().assign(lt, adj);
    w->debug_run_ticks(2);
    const auto* tiers = grid->block_prot_levels(in->fine_col / 5u, in->fine_row / 5u);
    std::printf("  keeper (%u,%u) P %d: demand %u; gang-run (%u,%u): %u; row-0 cell (%u,%u): "
                "%u; tier %d\n",
                in->fine_col, in->fine_row, protection(*in), in->biz_prot_demand, run->fine_col,
                run->fine_row, run->biz_prot_demand, edge->fine_col, edge->fine_row,
                edge->biz_prot_demand, tiers ? (*tiers)[g] : -1);
    EXPECT(tiers && (*tiers)[g] == 1);
    EXPECT_EQ(static_cast<int>(in->biz_prot_demand), 50 * protection(*in) * 1 / 100);
    EXPECT_EQ(static_cast<int>(run->biz_prot_demand), 0);
    EXPECT_EQ(static_cast<int>(edge->biz_prot_demand), 0);
    EXPECT_EQ(static_cast<int>(in->racket_level), 1);
}

// ---- a moved World's movement reads its own store ------------------
// MovementSystem keeps a pointer to the EntityStore its path roll indexes
// (seed_index). Only bind and the GOCS load set it, so a World
// moved after either (every test that returns std::optional<World>) kept the
// moved-from World's store: dead memory once that World was gone, until the next
// weekly rebind (lane/x1-b6's per-index registration retires those, and the
// Release ASan tree then showed the save/load replay digests diverging).
// reanchor_systems (run before every tick) now re-points it, with the grid and
// the traffic links. Red without the fix: one tick after a move, no rebind runs.
GOC_TEST(x1_moved_world_movement_reads_its_own_store) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto src = scene1();
    EXPECT(src != nullptr);
    if (!src) return;
    EXPECT(src->movement().seed_store() == &src->entities());
    World moved(std::move(*src));
    src.reset();   // the moved-from World is gone, as a returned local is
    moved.debug_run_ticks(1);
    EXPECT(moved.movement().seed_store() == &moved.entities());
}
