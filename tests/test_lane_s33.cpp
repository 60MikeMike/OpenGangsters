// (2026-11-17): sim fidelity leftovers.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/gen_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool s33_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<std::vector<goc::data::Section>> s33_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

void s33_roll_weeks(World& w, int n) {
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

std::size_t s33_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

}  // namespace

// SG5-06-TOMB: retail's elimination writes no book row. 0x65FA00 L396-L420 calls 0x6D1410
// (thunk 0x404C5A) and clears the enable byte city+0x20C+g; 0x6D1410's failing gates jump to
// LABEL_47 -> 0x6E01B0 (thunk 0x4017BC), which frees the gang's lists and cell ties and touches
// no +0x18 book, +0x4BB / +0x4BF stance, +0x4C7 aggression, +0x52C window or +0x81E snapshot, of
// the dead gang or of any other. So the human's snapshot toward a dead gang (written by nothing
// in the human's week: the stance machine runs on AI gangs) and a dead AI gang's pending row
// (never written after setup) come through the elimination as they stood.
GOC_TEST(s33_tomb_elimination_writes_no_book_row) {
    if (!s33_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s33_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    const std::size_t h = s33_human(w);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    std::uint8_t pending_before[4] = {};
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        if (g == h) continue;
        w.debug_set_gang_cash(g, -50000);
        gangs[h].hostility[g] = 200;
        gangs[h].hostility_snapshot[g] = 177;
        pending_before[g] = gangs[g].pending_stance[h];
    }
    s33_roll_weeks(w, 1);
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        if (g == h) continue;
        EXPECT(!gangs[g].active);
        std::printf("  g%zu dead: human book %u snap %u stance %u; its pending toward g%zu %u "
                    "(before %u)\n",
                    g, gangs[h].hostility[g], gangs[h].hostility_snapshot[g], gangs[h].stance[g], h,
                    gangs[g].pending_stance[h], pending_before[g]);
        EXPECT_EQ(static_cast<int>(gangs[h].hostility_snapshot[g]), 177);
        EXPECT(gangs[h].hostility[g] > 106);
        EXPECT_EQ(static_cast<int>(gangs[g].pending_stance[h]),
                  static_cast<int>(pending_before[g]));
    }
}

// SG5-06-TOMB, the stance machine (main's ruling): 0x6DD950's rival loop skips only the
// gang's own slot (no enable-byte test), so a live AI gang keeps smoothing and laddering its
// row toward a dead gang every week and writes the +0x81E snapshot from it. One AI gang (g3)
// is bankrupted; at the next rollover g1's snapshot toward it is its book again.
GOC_TEST(s33_tomb_stance_machine_walks_the_dead_slot) {
    if (!s33_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s33_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    EXPECT(gangs.size() >= 4 && !gangs[1].human && !gangs[3].human);
    if (gangs.size() < 4) return;
    w.debug_set_gang_cash(3, -50000);
    s33_roll_weeks(w, 1);
    EXPECT(!gangs[3].active);
    EXPECT(gangs[1].active);
    if (gangs[3].active || !gangs[1].active) return;
    gangs[1].hostility[3] = 200;
    gangs[1].hostility_snapshot[3] = 177;
    s33_roll_weeks(w, 1);
    std::printf("  g1 toward dead g3: book %u snap %u stance %u aggr %u\n", gangs[1].hostility[3],
                gangs[1].hostility_snapshot[3], gangs[1].stance[3], gangs[1].stance_aggr[3]);
    EXPECT(gangs[1].hostility_snapshot[3] != 177);
    EXPECT_EQ(static_cast<int>(gangs[1].hostility_snapshot[3]),
              static_cast<int>(gangs[1].hostility[3]));
}

namespace {

auto& s33_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A Scene1 world with the tables the Kill pins wire.
std::optional<World> s33_scene1_wired() {
    auto secs = s33_sections("Scene1");
    if (!secs) return std::nullopt;
    World w;
    if (!w.load(*secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

}  // namespace

// S31's kill search walks run. 0x5DF4C0 phase 1 (the search): every walk it starts, to
// 0x4E2130(man) when not at a bar and to the next bar or the closer point after 0x4E1F00's
// answer 0 / 1, calls 0x407068 = 0x564060 with speed byte 1 (L232, L248, L265 of the export's
// pseudocode), as the pursuit does (S32.4). Set-up as the first pin: an unseen g1 man
// indoors 20-40 cells off, a g0 hood given the Kill.
GOC_TEST(s33_kill_search_walk_runs) {
    if (!s33_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s33_scene1_wired();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = s33_people(*w);
    std::uint32_t t1 = 0;
    const std::uint32_t boss1 = w->designated_boss_index1(1);
    for (int tag : {26, 29})
        for (std::size_t i = 0; i < all.size() && t1 == 0; ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang != 1 ||
                e.raw_tag != tag || i + 1 == boss1)
                continue;
            if (w->movement().walkable(e.fine_col, e.fine_row)) continue;
            t1 = static_cast<std::uint32_t>(i) + 1;
        }
    EXPECT(t1 != 0);
    if (t1 == 0) return;
    const Entity& tgt = all[t1 - 1];
    int hc = -1, hr = -1;
    for (int rad = 20; rad <= 40 && hc < 0; ++rad)
        for (int dx = -rad; dx <= rad && hc < 0; ++dx) {
            const int c = tgt.fine_col + dx, r = tgt.fine_row + rad;
            if (c >= 0 && r >= 0 && w->movement().walkable(c, r)) { hc = c; hr = r; }
        }
    EXPECT(hc >= 0);
    if (hc < 0) return;
    std::size_t att = all.size();
    for (std::size_t i = 0; i < all.size() && att == all.size(); ++i) {
        Entity& e = all[i];
        if (i + 1 == t1 || e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != 0 || e.raw_tag != 29)
            continue;
        w->orders().clear(i);
        w->movement().cancel_goto(i);
        e.fine_col = static_cast<std::uint16_t>(hc);
        e.fine_row = static_cast<std::uint16_t>(hr);
        e.sub_x = e.sub_y = 48;
        e.weapon = 9;
        e.firearms = 255;
        att = i;
    }
    EXPECT(att < all.size());
    if (att >= all.size()) return;
    for (Entity& e : all) e.seen_cooldown = {};
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_index1 = t1;
    o.target_id = all[t1 - 1].id;
    w->orders().clear_feedback();
    w->orders().set_order(att, o);
    for (int t = 0; t < 6; ++t) w->advance(w->scheduler().tick_seconds());
    const auto* q = w->orders().queue(att);
    const Order* cur = q ? q->current() : nullptr;
    EXPECT(cur != nullptr && cur->kind == OrderKind::KillPerson);
    if (!cur) return;
    EXPECT_EQ(static_cast<int>(cur->phase()), static_cast<int>(goc::core::kOrderPhaseKillSearch));
    std::printf("  search walk live %d, running %d\n", w->movement().goto_active(att) ? 1 : 0,
                w->movement().running(att) ? 1 : 0);
    EXPECT(w->movement().goto_active(att));
    EXPECT(w->movement().running(att));
}

namespace {


// A position key of a person (cell and sub-cell).
std::uint64_t s33_pos(const Entity& e) {
    return (static_cast<std::uint64_t>(e.fine_col) << 32) |
           (static_cast<std::uint64_t>(e.fine_row) << 16) |
           (static_cast<std::uint64_t>(e.sub_x) << 8) | e.sub_y;
}

// The parity bookkeeping: -1 none seen yet, -2 seen on both parities.
int s33_parity(int prev, int par) {
    if (prev == -2) return -2;
    return (prev >= 0 && prev != par) ? -2 : par;
}

// A gang-2 man on a walkable cell (not `skip`), his orders cleared and sent walking to a
// walkable cell 10+ cells off: his steps mark the movement tick (MovementSystem::tick runs on
// the World's heavy tick only). Returns all.size() when none.
std::size_t s33_walker(World& w, std::size_t skip) {
    auto& all = s33_people(w);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (i == skip || e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != 2 || e.vehicle_index1 != 0 ||
            !w.movement().walkable(e.fine_col, e.fine_row))
            continue;
        for (int rad = 10; rad <= 30; ++rad)
            for (int dx = -rad; dx <= rad; ++dx) {
                const int c = e.fine_col + dx, r = e.fine_row + rad;
                if (c < 0 || r < 0 || !w.movement().walkable(c, r)) continue;
                w.orders().clear(i);
                w.movement().ensure_agent(i);
                if (w.movement().order_goto(i, c, r)) return i;
            }
    }
    return all.size();
}

}  // namespace

// CHOREO-PARITY: the burning goal (0x5D2740 case 9), the flee goal (case 5), the fall and
// goal 13's bouts are person goals. 0x5D2740 runs from 0x5D26C0 (thunk 0x402A4F, the person
// vt+0x4C slot at 0x77E744 / 0x77EE4C / 0x77F44C / 0x78040C) and the hood's 0x6F22D0 from
// vt+0x4C too, which 0x663EF0 walks only while city+0x86F8 is set. So a burning man steps on
// the walkers' tick (the World's heavy tick), not on the other one.
GOC_TEST(s33_choreo_steps_on_the_person_update_tick) {
    if (!s33_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s33_scene1_wired();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = s33_people(*w);
    std::size_t b = all.size();
    for (std::size_t i = 0; i < all.size() && b == all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == 3 &&
            e.vehicle_index1 == 0 && w->movement().walkable(e.fine_col, e.fine_row))
            b = i;
    }
    EXPECT(b < all.size());
    if (b >= all.size()) return;
    const std::size_t wk = s33_walker(*w, b);
    EXPECT(wk < all.size());
    if (wk >= all.size()) return;
    all[b].burning = true;   // in place: no drift, timer 0
    all[b].burn_timer = 0;
    all[b].burn_dx = 0;
    all[b].burn_dy = 0;
    int burn_par = -1, walk_par = -1, burn_steps = 0;
    for (int t = 0; t < 8; ++t) {
        const std::uint64_t p0 = s33_pos(all[wk]);
        const std::uint8_t bt = all[b].burn_timer;
        w->advance(w->scheduler().tick_seconds());
        const int par = static_cast<int>(w->sim_ticks() & 1u);
        if (s33_pos(all[wk]) != p0) walk_par = s33_parity(walk_par, par);
        if (all[b].burning && all[b].burn_timer != bt) {
            ++burn_steps;
            burn_par = s33_parity(burn_par, par);
        }
    }
    std::printf("  burn steps %d on parity %d; walkers on parity %d\n", burn_steps, burn_par,
                walk_par);
    EXPECT(burn_steps >= 3);
    EXPECT(walk_par >= 0);
    EXPECT_EQ(burn_par, walk_par);
}

// MEETING-CADENCE: the week-order mode machine (the 0x4C3AA0 completion in Person_Tick
// 0x4C3DD0, the class-28 vt+0x4C) and the +0x2A8 meetings' vt+0x10 (0x663EF0, inside the
// city+0x86F8 branch, 1/16 by ((obj+0x20 + (city+0x504 >> 1)) & 0xF) == 0) step only on the
// person-update tick. A man in week-order mode with nothing left to do goes back to Normal on
// the walkers' tick.
GOC_TEST(s33_meeting_mode_steps_on_the_person_update_tick) {
    if (!s33_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s33_scene1_wired();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = s33_people(*w);
    std::size_t m = all.size();
    for (std::size_t i = 0; i < all.size() && m == all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == 1 &&
            e.raw_tag == 29)
            m = i;
    }
    EXPECT(m < all.size());
    if (m >= all.size()) return;
    const std::size_t wk = s33_walker(*w, m);
    EXPECT(wk < all.size());
    if (wk >= all.size()) return;
    int flip_par = -1, walk_par = -1, flips = 0;
    for (int t = 0; t < 8; ++t) {
        w->orders().clear(m);
        all[m].week_order_mode = goc::core::kModeInWeekOrder;
        const std::uint64_t p0 = s33_pos(all[wk]);
        w->advance(w->scheduler().tick_seconds());
        const int par = static_cast<int>(w->sim_ticks() & 1u);
        if (s33_pos(all[wk]) != p0) walk_par = s33_parity(walk_par, par);
        if (all[m].week_order_mode == goc::core::kModeNormal) {
            ++flips;
            flip_par = s33_parity(flip_par, par);
        }
    }
    std::printf("  back to Normal %d times on parity %d; walkers on parity %d\n", flips, flip_par,
                walk_par);
    EXPECT(flips >= 3);
    EXPECT(walk_par >= 0);
    EXPECT_EQ(flip_par, walk_par);
}
