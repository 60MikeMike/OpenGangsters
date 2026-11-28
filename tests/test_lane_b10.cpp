// (batch 2, 2026-11-04): the AI / move / population leftovers of
//  (the event-0 / event-21 consumers 0x4CA5E0 / 0x4CA710),
// then the later rows' pins.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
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

std::vector<goc::core::GangDef>& gangs_of(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t first_of(const goc::core::World& w, int gang, std::uint8_t tag,
                     std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person &&
            all[i].gang == gang && all[i].raw_tag == tag && all[i].alive)
            return i;
    return SIZE_MAX;
}

void place(Entity& e, int col, int row) {
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    e.aboard = false;
    e.custody = false;
}

// A road (type 0) square of side 2r+1 cells, nobody standing within 12
// cells of its centre (so the 0x4C6600 / 0x4C6E00 counts see only the
// fixture's men).
// (A run of 8 road cells along a row; everybody else within 12 cells is
// taken off the street — custody drops them from the occupant index.)
bool quiet_road(goc::core::World& w, int& col, int& row) {
    const auto* g = w.grid();
    if (!g) return false;
    const int fw = static_cast<int>(g->fine_width());
    const int fh = static_cast<int>(g->height() * 5);
    for (int y = 14; y < fh - 14; ++y)
        for (int x = 14; x < fw - 22; ++x) {
            bool ok = true;
            for (int k = 0; k < 8 && ok; ++k) {
                const auto* c = g->at(static_cast<std::uint32_t>(x + k),
                                      static_cast<std::uint32_t>(y));
                ok = c && c->type == 0;
            }
            if (!ok) continue;
            col = x + 3;
            row = y;
            for (Entity& e : people_of(w)) {
                if (e.kind != EntityKind::Person) continue;
                if (std::abs(static_cast<int>(e.fine_col) - col) <= 14 &&
                    std::abs(static_cast<int>(e.fine_row) - row) <= 14)
                    e.custody = true;
            }
            return true;
        }
    return false;
}

struct B10Fixture {
    std::optional<goc::core::World> w;
    std::size_t g0 = SIZE_MAX, g1 = SIZE_MAX, boss = SIZE_MAX, rival = SIZE_MAX;
    int col = 0, row = 0;
    bool ok = false;
};

// Gang A's head (tag 28) and gang B's head two cells apart on a
// quiet road square; both crews detached so only the fixture counts.
// CLASS30-READERS (set-up change approved by main): scenario_load maps
// section-15 tag 31 to raw 28, so raw 31 is now only the gang's class-30 command
// (the boss), whose vt+0x5C is 0x5D6B70, not 0x4C9A60, and whom 0x4C9A60's tables
// (@0x4CA497 / @0x4C9FB6) send to def_4C9B8E as a target. Class 28 heads reach
// 0x4C9A60 and are case 28 of both tables.
B10Fixture fixture() {
    B10Fixture f;
    f.w = world_of("Scene1");
    if (!f.w) return f;
    f.w->debug_run_ticks(0);   // re-point the systems at the moved world
    auto& w = *f.w;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (!w.gangs()[g].active) continue;
        if (f.g0 == SIZE_MAX) f.g0 = g;
        else if (f.g1 == SIZE_MAX) f.g1 = g;
    }
    if (f.g1 == SIZE_MAX) { std::printf("  fixture: <2 gangs\n"); return f; }
    f.boss = first_of(w, static_cast<int>(f.g0), 28);
    f.rival = first_of(w, static_cast<int>(f.g1), 28);
    if (f.boss == SIZE_MAX || f.rival == SIZE_MAX) {
        std::printf("  fixture: no tag-28 %zu %zu\n", f.boss, f.rival);
        return f;
    }
    if (!quiet_road(w, f.col, f.row)) { std::printf("  fixture: no quiet road\n"); return f; }
    auto& all = people_of(w);
    for (Entity& e : all)
        if (e.crew_leader_index1 == f.boss + 1 || e.crew_leader_index1 == f.rival + 1)
            e.crew_leader_index1 = 0;
    all[f.boss].crew_leader_index1 = 0;
    all[f.rival].crew_leader_index1 = 0;
    place(all[f.boss], f.col, f.row);
    place(all[f.rival], f.col + 2, f.row);
    all[f.boss].arrested = false;
    // Neutral attitude pair: 0x5A4400 = (128 - 128 + 256) >> 1 = 128, no
    // bias bump (the stream-seeded bytes vary per person).
    all[f.boss].attitude_hostility.fill(128);
    all[f.boss].attitude_fear.fill(128);
    w.orders().clear(f.boss);
    w.orders().clear(f.rival);
    f.ok = true;
    return f;
}

const Order* current(goc::core::World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}

}  // namespace

// --- 0x4CA710 → 0x4CACE0 — an idle rival head draws a Kill order --
// Neither side fighting (v4 = v18 = 2), my employer's stance toward his gang
// > 1, the bias byte 0 - 1 (intelligence > 0x20) wraps and clamps to 3:
// 3 - (his men 1) + (mine 1) + 1 = 4 >= 3 and armed → a kind-26 order
// (+0x0C |= 2) on him through 0x4C8A70. At peace (stance 1) nothing.
GOC_TEST(ai12b_idle_rival_head_draws_kill_order) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    all[f.boss].weapon = 9;
    all[f.boss].intelligence = 200;
    gangs_of(w)[f.g0].stance[f.g1] = goc::core::kStancePeace;
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT(current(w, f.boss) == nullptr);
    gangs_of(w)[f.g0].stance[f.g1] = goc::core::kStanceWar;
    const auto k0 = w.street_look_stats().kill_orders;
    w.debug_street_look_event(f.boss, f.rival, 0);
    const Order* o = current(w, f.boss);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == OrderKind::KillPerson);
    EXPECT_EQ(o->target_index1, static_cast<std::uint32_t>(f.rival) + 1);
    EXPECT((o->flags & goc::core::kOrderAggressive) != 0);
    EXPECT_EQ(w.street_look_stats().kill_orders, k0 + 1);
    // Unarmed (vt+0x148 false: no gun, no armed staff) → no order.
    w.orders().clear(f.boss);
    all[f.boss].weapon = 0;
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT(current(w, f.boss) == nullptr);
}

// --- 0x4CA710 → 0x4CA9D0 — a rival in a Shoot goal is engaged ------
// He fights (v18 = 0); I have no order (v4 = 2, bias 0 - 1 → 3); v8 = mine
// + 1 + bias - his = 1 + 1 + 3 - 1 = 4 >= 4 and armed → vt+0x14C =
// 0x4C8520: his group (a lone head) → my 0x6F7360 Shoot push on him (a
// bare host order). With a Stand order the bias is 1 - 1 = 0: v8 = 1, no
// engage.
GOC_TEST(ai12b_fighting_rival_is_engaged) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    all[f.boss].weapon = 1;
    all[f.boss].intelligence = 200;
    Order shoot;
    shoot.kind = OrderKind::Shoot;
    shoot.target_index1 = static_cast<std::uint32_t>(f.boss) + 1;
    shoot.target_id = all[f.boss].id;
    w.orders().assign(f.rival, shoot);
    Order stand;
    stand.kind = OrderKind::Stand;
    w.orders().assign(f.boss, stand);
    const auto e0 = w.street_look_stats().engages;
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT_EQ(w.street_look_stats().engages, e0);
    EXPECT(current(w, f.boss)->kind == OrderKind::Stand);
    w.orders().clear(f.boss);
    w.debug_street_look_event(f.boss, f.rival, 0);
    const Order* o = current(w, f.boss);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == OrderKind::Shoot);
    EXPECT_EQ(o->target_index1, static_cast<std::uint32_t>(f.rival) + 1);
    EXPECT_EQ(w.street_look_stats().engages, e0 + 1);
    // Already in a Shoot goal: 0x6F7360's vt+0xB4 == -1 gate refuses.
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT_EQ(w.street_look_stats().engages, e0 + 1);
}

// --- 0x4CA5E0 — a cop: outnumbered → flee, else a Kill order -------
// 5 * (my men near me / 4) > the police near me (0x4C6600 / 0x4C6E00): a
// lone head scores 5 * (1 / 4) = 0 and runs (0x4CB790: the no-distract
// host + the 0x5DBF30 flee, away from the cop); with three more of his men
// at hand 5 * (4 / 4) = 5 > 0 (a constable outside a squad is not
// counted) → the kind-26 order on the cop.
GOC_TEST(ai12b_consider_attack_flee_or_kill) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 && all[i].alive)
            cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    place(all[cop], f.col + 3, f.row);
    place(all[f.rival], f.col - 30, f.row);   // out of the way
    w.orders().clear(cop);
    all[f.boss].weapon = 9;
    const auto fl0 = w.street_look_stats().flees;
    w.debug_street_look_event(f.boss, cop, 0);
    const Order* o = current(w, f.boss);
    EXPECT(o != nullptr);
    if (!o) return;
    // The flee is the 0x5DBF30 goal (start_flee) — the
    // auto-issued no-distract GoTo preempting the 0x4CB790 host (planned +
    // no-distract, aimed at the same end point), flee_from1 = the cop.
    EXPECT(o->kind == OrderKind::GoTo);
    EXPECT((o->flags & goc::core::kOrderNoDistract) != 0);
    EXPECT((o->flags & goc::core::kOrderAutoIssued) != 0);
    EXPECT(o->dest_col < all[f.boss].fine_col);   // away from the cop
    EXPECT_EQ(all[f.boss].flee_from1, static_cast<std::uint32_t>(cop) + 1);
    {
        const auto* q = w.orders().queue(f.boss);
        EXPECT(q != nullptr && q->pending_count() == 1);
        if (q && q->pending_count() == 1) {
            const Order& h = q->pending().front();
            EXPECT(h.kind == OrderKind::GoTo);
            EXPECT((h.flags & goc::core::kOrderPlanned) != 0);
            EXPECT((h.flags & goc::core::kOrderNoDistract) != 0);
            EXPECT_EQ(h.dest_col, o->dest_col);
            EXPECT_EQ(h.dest_row, o->dest_row);
        }
    }
    EXPECT_EQ(w.street_look_stats().flees, fl0 + 1);
    // A no-distract GoTo current → 0x4CB790 does nothing more.
    w.debug_street_look_event(f.boss, cop, 0);
    EXPECT_EQ(w.street_look_stats().flees, fl0 + 1);
    // Three of his own men beside him: attack.
    w.orders().clear(f.boss);
    int placed = 0;
    for (std::size_t i = 0; i < all.size() && placed < 3; ++i)
        if (i != f.boss && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(f.g0) && all[i].raw_tag == 29) {
            place(all[i], f.col - 3 + placed, f.row);
            all[i].crew_leader_index1 = 0;
            ++placed;
        }
    EXPECT_EQ(placed, 3);
    w.debug_street_look_event(f.boss, cop, 0);
    o = current(w, f.boss);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT(o->kind == OrderKind::KillPerson);
    EXPECT_EQ(o->target_index1, static_cast<std::uint32_t>(cop) + 1);
}

// --- case 0 holds on a Guard-location order and on +0x84 bit 7 ----
GOC_TEST(ai12b_event0_gates) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    all[f.boss].weapon = 9;
    all[f.boss].intelligence = 200;
    gangs_of(w)[f.g0].stance[f.g1] = goc::core::kStanceWar;
    Order guard;
    guard.kind = OrderKind::GuardLocation;
    w.orders().assign(f.boss, guard);
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT(current(w, f.boss)->kind == OrderKind::GuardLocation);
    w.orders().clear(f.boss);
    all[f.boss].arrested = true;
    w.debug_street_look_event(f.boss, f.rival, 0);
    EXPECT(current(w, f.boss) == nullptr);
}

// --- (I7): the 1-in-64 runners -----------------------------------
// 0x5D25A0 rolls order+12 bit 4 = (rand(0x281) & 0x3F) == 0 after the
// destination; 0x568870 L60-63 copies it into the Walk goals' speed byte
// (+0x10 = 1 Run) and 0x5D7110 goal 2 sets action := the speed byte. A
// directed walker with the bit walks the Run row; order_goto clears it.
GOC_TEST(sweep20_run_bit_walks_the_run_row) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& mv = w.movement();
    auto& all = people_of(w);
    mv.ensure_agent(f.boss);
    mv.set_controlled(f.boss, true);
    EXPECT(mv.order_goto(f.boss, f.col - 3, f.row));
    EXPECT(!mv.running(f.boss));
    mv.set_run(f.boss, true);
    EXPECT(mv.running(f.boss));
    bool ran = false;
    for (int t = 0; t < 40 && !ran; ++t) {
        w.debug_run_ticks(1);
        ran = all[f.boss].action == static_cast<std::uint8_t>(goc::data::PersonAction::Run);
    }
    EXPECT(ran);
    EXPECT(mv.order_goto(f.boss, f.col + 2, f.row));
    EXPECT(!mv.running(f.boss));
}

// --- GOCS v46 round-trips the run bits ---------------------------
GOC_TEST(savestate_v46_run_bit_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& mv = w.movement();
    mv.ensure_agent(f.boss);
    mv.set_controlled(f.boss, true);
    EXPECT(mv.order_goto(f.boss, f.col - 3, f.row));
    mv.set_run(f.boss, true);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v46_run");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->debug_run_ticks(0);
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(w2->movement().running(f.boss));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the zone byte +0x6C and the boulevard / median run --------
// 0x5D2740 L770-L790: on each cell entry +0x6C := the cell's +0x29 shape (41
// on a built cell, 54 off the map, 0x5D1E50); a shape-54 boulevard or a
// 37/38 median forces the walk goal to Run (+0x64 bit 1), any other cell
// drops the forced run.
GOC_TEST(regrade33_zone_byte_and_boulevard_run) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    B10Fixture f = fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& mv = w.movement();
    auto& all = people_of(w);
    const auto& g = *w.grid();
    // A fast-lane cell (54 / 37 / 38) with an ordinary walkable west
    // neighbour and an ordinary walkable cell two to the west.
    int fc = -1, fr = -1;
    const auto fast = [&](int c, int r) {
        const auto* p = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return p && p->type == 0 && (p->shape == 54 || p->shape == 37 || p->shape == 38);
    };
    for (const goc::core::Cell& c : g.cells()) {
        const int x = c.fine_col, y = c.fine_row;
        if (x < 3 || !fast(x, y)) continue;
        if (fast(x - 1, y) || fast(x - 2, y)) continue;
        if (!mv.walkable(x, y) || !mv.walkable(x - 1, y) || !mv.walkable(x - 2, y)) continue;
        fc = x;
        fr = y;
        break;
    }
    if (fc < 0) { std::printf("  (skipped: no boulevard / median cell)\n"); return; }
    place(all[f.boss], fc - 2, fr);
    mv.ensure_agent(f.boss);
    mv.set_controlled(f.boss, true);
    EXPECT(mv.order_goto(f.boss, fc, fr));
    bool hit = false;
    for (int t = 0; t < 600 && !hit; ++t) {
        w.debug_run_ticks(1);
        hit = all[f.boss].fine_col == fc && all[f.boss].fine_row == fr;
    }
    EXPECT(hit);
    if (!hit) return;
    const auto* fcell = g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    EXPECT_EQ(static_cast<int>(mv.zone_of_agent(f.boss)), static_cast<int>(fcell->shape));
    EXPECT(mv.zone_running(f.boss));
    // A fresh order's Walk goals carry speed 0 again (0x568870).
    EXPECT(mv.order_goto(f.boss, fc - 2, fr));
    EXPECT(!mv.zone_running(f.boss));
}
