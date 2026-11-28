// (batch 4, 2026-11-05):  (the +0x180 team box, the
// 0x495770 handback, the 0x6DF4C0 income classifier) and the later rows'
// pins.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/vehicle_aux.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::GangDef;
using goc::core::Order;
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

std::vector<Entity>& ents(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}
std::vector<GangDef>& gangs(goc::core::World& w) {
    return const_cast<std::vector<GangDef>&>(w.gangs());
}

// A live hood (tag 29) whose top crew head is a different live person.
bool hood_and_head(goc::core::World& w, std::size_t& hood, std::size_t& head) {
    auto& all = ents(w);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 29 || e.gang < 0)
            continue;
        const std::uint32_t h1 =
            goc::core::crew_head_of(all, static_cast<std::uint32_t>(i) + 1);
        if (h1 == 0 || h1 - 1 == i) continue;
        hood = i;
        head = h1 - 1;
        return true;
    }
    // No authored crew link: attach the first live non-head gang person to
    // a live tag-28 lieutenant of his gang.
    for (std::size_t l = 0; l < all.size(); ++l) {
        const Entity& lt = all[l];
        if (lt.kind != EntityKind::Person || !lt.alive || lt.raw_tag != 28 || lt.gang < 0)
            continue;
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (i == l || e.kind != EntityKind::Person || !e.alive ||
                e.gang != lt.gang || e.raw_tag == 28 || e.raw_tag == 31)
                continue;
            e.crew_leader_index1 = static_cast<std::uint32_t>(l) + 1;
            hood = i;
            head = l;
            return true;
        }
    }
    return false;
}

}  // namespace

// --- 0x495770 — the kind 7/18/21 OrderTarget handback --------
// The member's till moves into his crew head's +0x180 box; the gang's +0x838
// (7/18) / +0x83C (21) gains the HEAD's own +0x134 till (not the moved
// amount); other kinds move nothing; a head running the order himself adds 0.
GOC_TEST(sweep14_handback_0x495770) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);   // binds the order system's world context
    std::size_t hood = 0, head = 0;
    EXPECT(hood_and_head(w, hood, head));
    if (!hood_and_head(w, hood, head)) return;
    auto& all = ents(w);
    const std::size_t g = static_cast<std::size_t>(all[head].gang);
    gangs(w)[g].week_protection_take = 0;
    gangs(w)[g].week_raid_take = 0;
    all[head].team_box = 0;
    all[hood].till = 100;
    all[head].till = 7;
    w.orders().order_target_handback(hood, OrderKind::CollectProtection);
    EXPECT_EQ(all[head].team_box, 100);
    EXPECT_EQ(all[hood].till, 0);
    EXPECT_EQ(gangs(w)[g].week_protection_take, 7);
    all[hood].till = 40;
    w.orders().order_target_handback(hood, OrderKind::Raid);
    EXPECT_EQ(all[head].team_box, 140);
    EXPECT_EQ(gangs(w)[g].week_raid_take, 7);
    all[hood].till = 9;
    w.orders().order_target_handback(hood, OrderKind::BombBusiness);
    EXPECT_EQ(all[hood].till, 9);
    EXPECT_EQ(all[head].team_box, 140);
    // The head himself (a3 == this): his till moves, the add reads 0.
    w.orders().order_target_handback(head, OrderKind::ExtortBusiness);
    EXPECT_EQ(all[head].team_box, 147);
    EXPECT_EQ(all[head].till, 0);
    EXPECT_EQ(gangs(w)[g].week_protection_take, 7);
}

// --- the vt+0x160 report moves + the 0x48E140 box remit ------
// A live member on a CURRENT Collect order hands his till to the head's box
// and +0x838 gains it (0x4CDDA0); a member on another order keeps his till.
// The rollover remit then banks the box into the illegal lane +0x4F4 and
// zeroes it.
GOC_TEST(sweep14_report_moves_and_box_remit) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    std::size_t hood = 0, head = 0;
    EXPECT(hood_and_head(w, hood, head));
    if (!hood_and_head(w, hood, head)) return;
    auto& all = ents(w);
    const std::size_t g = static_cast<std::size_t>(all[hood].gang);
    for (Entity& e : all) { e.till = 0; e.team_box = 0; }
    for (GangDef& gd : gangs(w)) { gd.week_protection_take = 0; gd.week_raid_take = 0; }
    w.orders().clear(hood);
    w.orders().clear(head);
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.dest_col = all[hood].fine_col;
    o.dest_row = all[hood].fine_row;
    w.orders().assign(hood, o);
    all[hood].till = 250;
    all[head].till = 0;
    const auto pre = w.debug_takings_reports();
    EXPECT_EQ(pre[g][0], 0);
    EXPECT_EQ(all[hood].till, 0);
    EXPECT_EQ(all[head].team_box, 250);
    EXPECT_EQ(gangs(w)[g].week_protection_take, 250);
    // No money order -> nothing moves.
    w.orders().clear(hood);
    all[hood].till = 30;
    (void)w.debug_takings_reports();
    EXPECT_EQ(all[hood].till, 30);
    EXPECT_EQ(all[head].team_box, 250);
}

// --- 0x6DF4C0 — the income classifier -------------------------
// biz = the rival's premises profits (+0x46) + its run businesses' profits
// (+0x56); prot = +0x838, rob = max(+0x83C, 0); the 54..57 decision table.
// A rival slot BELOW me is read after its own finance core (this week's
// takings); one above me is read as it stood before its core (pre-fill).
GOC_TEST(sweep14_income_classifier_0x6DF4C0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    EXPECT(grid != nullptr);
    if (!grid) return;
    auto& gs = gangs(w);
    EXPECT(gs.size() >= 4);
    if (gs.size() < 4) return;
    for (GangDef& gd : gs) gd.active = true;
    // Strip every business / premises profit, then give rival 1 one run
    // business of profit 100.
    Cell* biz = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.premises) c.premises->profit = 0;
        c.biz_profit = 0;
        if (!biz && c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            !c.premises)
            biz = &c;
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    for (Cell& c : grid->cells_mutable())
        if (c.runner_gang == 1) c.runner_gang = -1;
    biz->runner_gang = 1;
    biz->biz_profit = 100;
    std::array<std::array<std::int32_t, 2>, 4> pre{};
    const auto run = [&](std::int32_t prot, std::int32_t rob) {
        gs[1].week_protection_take = prot;
        gs[1].week_raid_take = rob;
        pre[1] = {prot, rob};
        w.debug_income_classifier(pre);
        return w.intel(0, 1).income_task;   // gang 0 classifying rival 1
    };
    EXPECT_EQ(run(0, 0), 55);      // prot <= biz
    EXPECT_EQ(run(150, 0), 56);    // prot > biz
    EXPECT_EQ(run(-5, 0), 55);     // prot < 0, biz >= 0
    EXPECT_EQ(run(50, 30), 55);    // rob > 0, prot >= rob, prot <= biz
    EXPECT_EQ(run(150, 120), 56);  // prot >= rob, prot > biz
    EXPECT_EQ(run(20, 90), 55);    // prot < rob, rob <= biz
    EXPECT_EQ(run(20, 300), 54);   // prot < rob, rob > biz
    biz->biz_profit = -10;
    EXPECT_EQ(run(-5, 0), 57);     // prot < 0, biz < 0
    EXPECT_EQ(run(0, -40), 56);    // rob clamps to 0; prot 0 > biz -10
    // Slot order: gang 2 reads rival 1 (below it) live, gang 0 reads
    // rival 1 (above it) at the pre-fill value.
    biz->biz_profit = 100;
    gs[1].week_protection_take = 500;
    pre[1] = {0, 0};
    w.debug_income_classifier(pre);
    EXPECT_EQ(w.intel(0, 1).income_task, 55);
    EXPECT_EQ(w.intel(2, 1).income_task, 56);
    // An absent rival keeps the ctor's 56.
    gs[3].active = false;
    w.debug_set_income_task(0, 3, 54);
    w.debug_income_classifier(pre);
    EXPECT_EQ(w.intel(0, 3).income_task, 56);
}

// --- GOCS v51 round-trip -------------------------------------
GOC_TEST(savestate_v51_team_box_and_income_task) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(0);
    auto& all = ents(*w);
    std::size_t hood = 0, head = 0;
    EXPECT(hood_and_head(*w, hood, head));
    if (!hood_and_head(*w, hood, head)) return;
    all[head].team_box = 1234;
    gangs(*w)[1].week_protection_take = 77;
    gangs(*w)[2].week_raid_take = -3;
    w->debug_set_income_task(1, 2, 57);
    w->debug_set_income_task(3, 0, 54);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v51_teambox");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->entities().all()[head].team_box, 1234);
    EXPECT_EQ(w2->gangs()[1].week_protection_take, 77);
    EXPECT_EQ(w2->gangs()[2].week_raid_take, -3);
    EXPECT_EQ(w2->intel(1, 2).income_task, 57);
    EXPECT_EQ(w2->intel(3, 0).income_task, 54);
    EXPECT_EQ(w2->intel(0, 1).income_task, 56);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the tag-36 HQ-patrol spies ------------------------------------
// The 3 authored section-5 L2 spies join the store as tag-36 persons
// (source 0xFA, the tail cohort) with their 0x630D80 tail: slot, index,
// four waypoints.
GOC_TEST(sweep24_authored_spy_cohort) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    const auto& sp = w.spy_patrol().spies();
    EXPECT_EQ(sp.size(), static_cast<std::size_t>(3));
    const auto& all = w.entities().all();
    int set_wps = 0;
    for (const auto& s : sp) {
        EXPECT(s.entity_index < all.size());
        if (s.entity_index >= all.size()) continue;
        EXPECT_EQ(static_cast<int>(all[s.entity_index].raw_tag), 36);
        EXPECT_EQ(static_cast<int>(all[s.entity_index].source_section),
                  static_cast<int>(goc::core::SpyPatrol::kSpySource));
        EXPECT(s.wp_index < 4);
        for (const auto& wp : s.wp)
            if (wp.set()) ++set_wps;
    }
    EXPECT(set_wps > 0);
    // S25 re-pin on main's ruling (the spy-cohort ruling, brief S25 step 1): the spies are one
    // contiguous load cohort in authored order. Retail's scenario loader 0x450F80 reads
    // section 5's L2 spies (ctor 0x630B30 via 0x40924B @0x45346E, list city+0x144) before
    // L5's hoods (0x45C670 @0x453AAC) and L6's free men (0x434960 @0x453BC8), so since
    // c5939650 the only load cohort after the spies is section 5's free men (source 0xF8).
    // The old pin read the spies as the store's tail, which they were only while the
    // recode built no free men.
    for (std::size_t i = 1; i < sp.size(); ++i)
        EXPECT_EQ(static_cast<std::size_t>(sp[i].entity_index),
                  static_cast<std::size_t>(sp[0].entity_index) + i);
    if (!sp.empty()) {
        for (std::size_t i = static_cast<std::size_t>(sp.back().entity_index) + 1; i < all.size();
             ++i)
            EXPECT_EQ(static_cast<int>(all[i].source_section),
                      static_cast<int>(goc::core::World::kFreeMenSource));
    }
}

// 0x631190: waypoint slot table[row][g] = gang g's HQ front (its office's
// +0x56 tile), row = rand & 0x1F; a gang without an HQ leaves its slot empty.
GOC_TEST(sweep24_hq_front_waypoints_0x631190) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    auto gs = w.gangs();
    EXPECT(gs.size() >= 4);
    if (gs.size() < 4) return;
    for (auto& g : gs) g.active = true;
    gs[3].hq_col = -1;   // gang 3: no HQ -> its slot stays empty
    goc::core::Msvc1998Rng probe(77);
    const std::uint32_t row = probe.next_u32() & 0x1Fu;
    static const int kPerm0[24][4] = {
        {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,2,3,1},{0,3,1,2},{0,3,2,1},{1,0,2,3},{1,0,3,2},
        {1,2,0,3},{1,2,3,0},{1,3,0,2},{1,3,2,0},{2,0,1,3},{2,0,3,1},{2,1,0,3},{2,1,3,0},
        {2,3,0,1},{2,3,1,0},{3,0,1,2},{3,0,2,1},{3,1,0,2},{3,1,2,0},{3,2,0,1},{3,2,1,0}};
    const int* perm = kPerm0[row % 24];   // rows 24..31 repeat rows 0..7
    goc::core::Msvc1998Rng rng(77);
    goc::core::SpyPatrol::Spy s;
    goc::core::SpyPatrol::build_waypoints(s, gs, *w.grid(), rng);
    for (int g = 0; g < 3; ++g) {
        const Cell* hq = w.grid()->at(static_cast<std::uint32_t>(gs[static_cast<std::size_t>(g)].hq_col),
                                      static_cast<std::uint32_t>(gs[static_cast<std::size_t>(g)].hq_row));
        EXPECT(hq && hq->premises);
        if (!hq || !hq->premises) continue;
        const auto& wp = s.wp[static_cast<std::size_t>(perm[g])];
        EXPECT_EQ(wp.col, hq->premises->tile_col);
        EXPECT_EQ(wp.row, hq->premises->tile_row);
    }
    EXPECT(!s.wp[static_cast<std::size_t>(perm[3])].set());
}

// 0x630F30: phase 0 picks the next set waypoint and walks to its door point
// (phase 1); the walk's end stands 32 ticks (phase 2) and returns to 0.
GOC_TEST(sweep24_walker_cycle_0x630F30) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);   // re-anchors the systems' grid after the move
    for (const auto& s : w.spy_patrol().spies()) {
        const Entity& e = w.entities().all()[s.entity_index];
        std::printf("  spy %u at (%u,%u) home (%u,%u) alive %d idx %u wp", s.entity_index,
                    e.fine_col, e.fine_row, e.home_col, e.home_row, e.alive ? 1 : 0,
                    s.wp_index);
        for (const auto& wp : s.wp) {
            const Cell* c = w.grid()->at(wp.col, wp.row);
            std::printf(" (%u,%u t%d door%d)", wp.col, wp.row, c ? c->type : -1,
                        w.civilians().has_door(wp.col, wp.row, w.movement()) ? 1 : 0);
        }
        const Cell* here = w.grid()->at(e.fine_col, e.fine_row);
        std::printf(" walkable-here %d type %d door %d master %u,%u\n",
                    w.movement().walkable(e.fine_col, e.fine_row) ? 1 : 0,
                    here ? here->type : -1,
                    w.civilians().has_door(e.fine_col, e.fine_row, w.movement()) ? 1 : 0,
                    here ? here->master_col : 0u, here ? here->master_row : 0u);
    }
    bool walked = false, stood = false;
    for (int t = 0; t < 6000 && !(walked && stood); ++t) {
        w.debug_run_ticks(1);
        for (const auto& s : w.spy_patrol().spies()) {
            if (s.phase == 1) walked = true;
            if (s.phase == 2) {
                stood = true;
                EXPECT(s.wait > 0 && s.wait <= 32);
            }
        }
    }
    EXPECT(walked);
    EXPECT(stood);
}

// 0x6633F0: week 0 spawns 3 - n at once; later weeks arm city[8488] = 3 - n
// (city[8487] = 0) and spawn one on counter steps 2 / 4 / 8.
GOC_TEST(sweep24_keeper_0x6633F0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    for (const auto& s : w.spy_patrol().spies()) ents(w)[s.entity_index].alive = false;
    const std::size_t n0 = ents(w).size();
    w.debug_set_week(5);
    EXPECT_EQ(w.debug_spy_keeper(), 0);   // arm: owed 3, counter 0
    EXPECT_EQ(w.spy_patrol().owed(), 3);
    EXPECT_EQ(w.spy_patrol().counter(), 0);
    EXPECT_EQ(w.debug_spy_keeper(), 0);   // counter 1
    EXPECT_EQ(w.debug_spy_keeper(), 1);   // counter 2 -> spawn
    EXPECT_EQ(w.spy_patrol().owed(), 2);
    EXPECT_EQ(ents(w).size(), n0 + 1);
    const Entity& spawned = ents(w).back();
    EXPECT_EQ(static_cast<int>(spawned.raw_tag), 36);
    EXPECT_EQ(static_cast<int>(spawned.attitude_hostility[0]), 64);
    const auto& last = w.spy_patrol().spies().back();
    EXPECT(last.slot < 3);
    EXPECT(last.b99 >= 1 && last.b99 <= 3);
    // owed 2 >= 3 - 1 live: counter 3, then 4 -> spawn.
    EXPECT_EQ(w.debug_spy_keeper(), 0);
    EXPECT_EQ(w.debug_spy_keeper(), 1);
    // Week 0: the remainder at once.
    w.debug_set_week(0);
    EXPECT_EQ(w.debug_spy_keeper(), 1);
    EXPECT_EQ(w.spy_patrol().live_count(w.entities()), 3);
    EXPECT_EQ(w.debug_spy_keeper(), 0);   // three live: nothing
}

// GOCS v51: the spy registry and the keeper counters round-trip.
GOC_TEST(savestate_v51_spy_registry) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(30);
    auto& sp = w->spy_patrol_mutable().spies_mutable();
    EXPECT(sp.size() >= 3);
    if (sp.size() < 3) return;
    sp[0].phase = 2;
    sp[0].wait = 17;
    sp[0].wp_index = 3;
    sp[1].b98 = 9;
    w->spy_patrol_mutable().set_counters(4, 2);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v51_spies");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& s2 = w2->spy_patrol().spies();
    EXPECT_EQ(s2.size(), sp.size());
    if (s2.size() == sp.size()) {
        EXPECT_EQ(static_cast<int>(s2[0].phase), 2);
        EXPECT_EQ(s2[0].wait, 17);
        EXPECT_EQ(static_cast<int>(s2[0].wp_index), 3);
        EXPECT_EQ(static_cast<int>(s2[1].b98), 9);
        EXPECT_EQ(s2[2].wp[0].col, sp[2].wp[0].col);
    }
    EXPECT_EQ(w2->spy_patrol().counter(), 4);
    EXPECT_EQ(w2->spy_patrol().owed(), 2);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- 9d: the vehicle part phase model (0x611300 / 0x6153F0) ------
// Init (0x610F50): count from the type record, phases -1, dirs 0 (hidden).
// Open (0x615240) steps 0, 1, .. max-1 and stops (dir 0) - "fully open"
// (0x615360) is max - phase == 1; close (0x615260) steps down and parks at
// -1. The getter reads -1 past the count.
GOC_TEST(regrade12_9d_vehicle_aux_phases) {
    goc::core::VehicleAuxTable t;
    t.max.resize(3);
    t.max[2] = {{4, 4, 3, 3}, {2, 2, 2, 2}};   // type 2: two parts
    Entity car;
    car.kind = EntityKind::Vehicle;
    car.raw_tag = 13;
    car.sprite_row = 2;
    car.facing = 2;
    EXPECT(goc::core::aux_vehicle(car));
    EXPECT_EQ(goc::core::aux_phase(car, 0), -1);   // not initialised
    goc::core::aux_step(car, t);
    EXPECT_EQ(static_cast<int>(car.aux_n), 2);
    EXPECT_EQ(goc::core::aux_phase(car, 0), -1);
    EXPECT_EQ(goc::core::aux_phase(car, 5), -1);   // past the count
    goc::core::aux_open(car, 0);
    std::vector<int> seen;
    for (int k = 0; k < 6; ++k) {
        goc::core::aux_step(car, t);
        seen.push_back(goc::core::aux_phase(car, 0));
    }
    // facing 2 -> max 3: 0, 1, 2 then held at 2.
    EXPECT(seen == std::vector<int>({0, 1, 2, 2, 2, 2}));
    EXPECT_EQ(static_cast<int>(car.aux_dir[0]), 0);
    EXPECT(goc::core::aux_fully_open(car, 0, t));
    EXPECT_EQ(goc::core::aux_phase(car, 1), -1);   // the other part untouched
    goc::core::aux_close(car, 0);
    seen.clear();
    for (int k = 0; k < 5; ++k) {
        goc::core::aux_step(car, t);
        seen.push_back(goc::core::aux_phase(car, 0));
    }
    EXPECT(seen == std::vector<int>({1, 0, -1, -1, -1}));
    EXPECT_EQ(static_cast<int>(car.aux_dir[0]), 0);
    // Rail kinds are not on the model.
    Entity train = car;
    train.raw_tag = 9;
    EXPECT(!goc::core::aux_vehicle(train));
}

// --- (I9 home cells): 0x606FF0(9) + the 0x5D1EC0 home step ----------
// The re-pick only ever lands on a type-9 cell with a door; a person whose
// home fails the 0x609CF0 gate gets that cell as his home and stands on it
// at sub 48/48; a passing home is kept (and still SetPos'd).
GOC_TEST(sweep20_home_cells_0x606FF0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto wo = world_of("Scene1");
    EXPECT(wo.has_value());
    if (!wo) return;
    auto& w = *wo;
    w.debug_run_ticks(0);
    goc::core::Msvc1998Rng rng(5);
    const auto& civ = w.civilians();
    auto& mv = const_cast<goc::core::MovementSystem&>(w.movement());
    for (int k = 0; k < 8; ++k) {
        int c = -1, r = -1;
        EXPECT(civ.pick_home(mv, rng, 9, c, r));
        const Cell* cell = w.grid()->at(static_cast<std::uint32_t>(c),
                                        static_cast<std::uint32_t>(r));
        EXPECT(cell && cell->type == 9);
        EXPECT(civ.has_door(c, r, mv));
    }
    // Home (0, 0) is no site: the gate fails, the re-pick becomes the home.
    Entity e;
    e.kind = EntityKind::Person;
    e.home_col = 0;
    e.home_row = 0;
    EXPECT(civ.weekly_home(e, 0, mv, rng));
    EXPECT(e.home_col != 0 || e.home_row != 0);
    const Cell* home = w.grid()->at(e.home_col, e.home_row);
    EXPECT(home && home->type == 9);
    EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(e.home_col));
    EXPECT_EQ(static_cast<int>(e.fine_row), static_cast<int>(e.home_row));
    EXPECT_EQ(static_cast<int>(e.sub_x), 48);
    // A home that passes the gate is kept.
    if (civ.site_gate(e.home_col, e.home_row, mv, nullptr)) {
        const auto hc = e.home_col, hr = e.home_row;
        e.fine_col = 1;
        EXPECT(civ.weekly_home(e, 0, mv, rng));
        EXPECT_EQ(static_cast<int>(e.home_col), static_cast<int>(hc));
        EXPECT_EQ(static_cast<int>(e.home_row), static_cast<int>(hr));
        EXPECT_EQ(static_cast<int>(e.fine_col), static_cast<int>(hc));
    }
}
