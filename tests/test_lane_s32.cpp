// (2026-11-16): the AI collectors' money path.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool s32_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s32_scene1() {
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

std::size_t s32_first_of_tag(const World& w, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
            all[i].gang >= 0 && all[i].gang < 4)
            return i;
    return SIZE_MAX;
}

bool s32_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = w.entities_mutable().all_mutable();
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

}  // namespace

// The Collect exec 0x4CD730 is a case of Person_Tick 0x4C3DD0,
// the class-28 / class-31 Update (vt+0x4C: 0x77EF60 +0x4C = 0x405FB5 -> 0x4C3DD0; 0x77E848
// +0x4C = 0x401A5A -> 0x496DF0 -> 0x405FB5). 0x663EF0 walks the vt+0x4C lists only on the
// heavy phase (city+0x86F8 set, every other tick, L322-L830), so ph3's CrimeTime[7] timer
// (order +8, less the speed byte per call, @0x4CDD26 / @0x4CDD4E) counts person updates: 166
// of them, 332 ticks at speed 1. The tour planner prices it in the same unit (0x5679E0 case 7:
// CrimeTime[7] + 400 a block, 48 a fine cell on foot; 12,000 = city+0x86E8 = the week).
GOC_TEST(s32_collect_wait_counts_person_updates) {
    if (!s32_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s32_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const std::size_t thug = s32_first_of_tag(*w, 29);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    const auto G = static_cast<std::size_t>(g);
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        const int sa = c.fine_col % 5, sb = c.fine_row % 5;
        if (sa < 1 || sa > 3 || sb < 1 || sb > 3) continue;
        if ((c.type != 3 && c.type != 9) || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises || c.closed_weeks != 0 ||
            c.biz_kind == 0x80)
            continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    // Only this shop on its block pays us.
    const int bx = shop->fine_col / 5, by = shop->fine_row / 5;
    for (int a = 0; a < 5; ++a)
        for (int b = 0; b < 5; ++b) {
            Cell* c = grid->at_mutable(static_cast<std::uint32_t>(bx * 5 + a),
                                       static_cast<std::uint32_t>(by * 5 + b));
            if (c && c != shop && c->racket_gang == g) c->racket_gang = -1;
        }
    shop->racket_gang = static_cast<std::int8_t>(g);
    shop->racket_level = 2;
    shop->occ_fear[G] = 255;
    shop->occ_hostility[G] = 0;
    shop->biz_till = 5000;
    shop->biz_backlog = 0;
    EXPECT(s32_park_near(*w, thug, shop->fine_col, shop->fine_row));
    Order col;
    col.kind = OrderKind::CollectProtection;
    col.dest_col = shop->fine_col;
    col.dest_row = shop->fine_row;
    w->orders().clear(thug);
    w->orders().assign(thug, col);
    int served = -1, done = -1;
    for (int t = 0; t < 3000; ++t) {
        w->debug_run_ticks(1);
        if (served < 0 && shop->biz_till < 5000) served = t;
        if (!w->orders().queue(thug)->has_current()) {
            done = t;
            break;
        }
    }
    std::printf("  served @%d, done @%d: the wait took %d ticks\n", served, done, done - served);
    EXPECT(served >= 0);
    EXPECT(done - served >= 2 * 166 - 4 && done - served <= 2 * 166 + 4);
}

// S32 (.1): every order exec steps once per person update. The Extort exec
// 0x4D0B10 is another case of Person_Tick 0x4C3DD0 (vt+0x4C, walked by 0x663EF0 only on the
// heavy phase, city+0x86F8): ph3's word (order +8, CrimeTime[0x12], less the speed byte per
// call) runs 166 person updates after the roll, 332 ticks at speed 1, before ph0 finds the
// area empty and the order ends.
GOC_TEST(s32_extort_dwell_counts_person_updates) {
    if (!s32_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s32_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const std::size_t thug = s32_first_of_tag(*w, 29);
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.runner_entity != 0 || c.premises ||
            c.closed_weeks != 0 || c.biz_kind == 0x80)
            continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    EXPECT(s32_park_near(*w, thug, shop->fine_col, shop->fine_row));
    Order ext;
    ext.kind = OrderKind::ExtortBusiness;
    ext.dest_col = shop->fine_col;
    ext.dest_row = shop->fine_row;
    w->orders().clear(thug);
    w->orders().assign(thug, ext);
    int rolled = -1, done = -1;
    for (int t = 0; t < 3000; ++t) {
        w->debug_run_ticks(1);
        const auto* q = w->orders().queue(thug);
        if (rolled < 0 && q->has_current() && q->current()->phase() == 3) rolled = t;
        if (!q->has_current()) {
            done = t;
            break;
        }
    }
    std::printf("  gang %d: rolled @%d, done @%d: the dwell took %d ticks\n", g, rolled, done,
                done - rolled);
    EXPECT(rolled >= 0);
    EXPECT(done - rolled >= 2 * 166 - 4 && done - rolled <= 2 * 166 + 4);
}

// / (.1 / S32.3): an AI gang's week re-makes its lieutenants. 0x6D6DA0
// releases every lieutenant into a new 0xCC hood (0x6F1AC0 / 0x6F8C60: class byte 29, wage
// +0x7E and demand +0x9A copied by 0x4614C0); the quota team (0x6D7080 L436-L466 -> 0x48C950 +
// 0x499F80) and 0x6D5870's group head take class 31, with no 0x460870 re-quote. So after the
// first AI week: every quota man is type 31 (one already on the gang's roster with the wage
// he had), and no AI lieutenant who serves under another head is still type 31.
GOC_TEST(s32_ai_week_heads_class31_release_class29) {
    if (!s32_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s32_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    std::vector<int> wage0, gang0;
    int guard = 0;
    while (w->week() < 1 && ++guard < 200000) {
        wage0.clear();
        gang0.clear();
        for (const Entity& e : w->entities().all()) {
            wage0.push_back(e.wage);
            gang0.push_back(e.gang);
        }
        w->advance(0.25);
    }
    EXPECT_EQ(w->week(), 1u);
    const auto& all = w->entities().all();
    int quota = 0, quota31 = 0, quota_old = 0, wage_kept = 0, stale31 = 0, released29 = 0;
    for (std::size_t g = 1; g <= 3; ++g) {
        for (const std::size_t i : w->debug_ai_week_quota(g)) {
            ++quota;
            if (all[i].type_index == 31) ++quota31;
            // A man hired at this rollover takes the register's quote (0x6D8D10 L32-L34).
            if (i >= wage0.size() || gang0[i] != static_cast<int>(g)) continue;
            ++quota_old;
            // Merge 36 (main's ruling): no 0x460870 re-quote at the team build, but the same
            // rollover's Assets staff pay 0x4B4D40 may set the wage to the demand.
            if (all[i].wage == wage0[i] || all[i].wage == all[i].wage_demand) ++wage_kept;
        }
        for (const Entity& e : all) {
            if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g) ||
                e.raw_tag != 28)
                continue;
            if (e.type_index == 29) ++released29;
            if (e.type_index == 31 && e.crew_leader_index1 != 0) ++stale31;
        }
    }
    std::printf("  quota men %d (type 31: %d; %d on the roster before, wage kept: %d); AI rank-28 "
                "men at type 29: %d, type 31 under another head: %d\n",
                quota, quota31, quota_old, wage_kept, released29, stale31);
    EXPECT(quota > 0);
    EXPECT_EQ(quota31, quota);
    EXPECT_EQ(wage_kept, quota_old);
    EXPECT_EQ(stale31, 0);
}

// S32 (.1), the fix of 6c837f50: Person_Tick 0x4C3DD0 runs the order exec and
// the goal runner 0x6F22D0 in the same vt+0x4C call (L163, L952), so an exec steps on the
// tick the movement steps on. A walking man's position changes on one parity of the tick;
// an Extort issued on either parity leaves ph0 (its first exec step) on that same parity.
GOC_TEST(s32_exec_steps_on_the_movement_tick) {
    if (!s32_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s32_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    std::size_t walker = SIZE_MAX, thug = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 29 || e.gang < 0 ||
            e.gang > 3)
            continue;
        if (walker == SIZE_MAX) walker = i;
        else if (thug == SIZE_MAX) { thug = i; break; }
    }
    EXPECT(walker != SIZE_MAX && thug != SIZE_MAX);
    if (walker == SIZE_MAX || thug == SIZE_MAX) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.runner_entity != 0 || c.premises ||
            c.closed_weeks != 0 || c.biz_kind == 0x80)
            continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    // The walker: a GoTo 15 cells along a row from a walkable start.
    EXPECT(s32_park_near(*w, walker, shop->fine_col, shop->fine_row));
    Order go;
    go.kind = OrderKind::GoTo;
    go.dest_col = static_cast<std::uint16_t>(all[walker].fine_col >= 20 ? all[walker].fine_col - 15
                                                                        : all[walker].fine_col + 15);
    go.dest_row = all[walker].fine_row;
    w->orders().clear(walker);
    w->orders().assign(walker, go);
    int move_parity[2] = {0, 0};
    const auto pos = [&](const Entity& e) {
        return (static_cast<long long>(e.fine_col) << 32) | (static_cast<long long>(e.fine_row) << 16) |
               (static_cast<long long>(static_cast<std::uint8_t>(e.sub_x)) << 8) |
               static_cast<std::uint8_t>(e.sub_y);
    };
    int tick = 0;
    for (int k = 0; k < 60; ++k, ++tick) {
        const long long before = pos(all[walker]);
        w->debug_run_ticks(1);
        if (pos(all[walker]) != before) ++move_parity[tick & 1];
    }
    EXPECT((move_parity[0] == 0) != (move_parity[1] == 0));   // he moves on one parity only
    const int mp = move_parity[0] != 0 ? 0 : 1;
    // The Extort, issued once on each parity: ph0 -> ph1 on its first exec step.
    for (int round = 0; round < 2; ++round) {
        if ((tick & 1) != round) {
            w->debug_run_ticks(1);
            ++tick;
        }
        EXPECT(s32_park_near(*w, thug, shop->fine_col, shop->fine_row));
        Order ext;
        ext.kind = OrderKind::ExtortBusiness;
        ext.dest_col = shop->fine_col;
        ext.dest_row = shop->fine_row;
        w->orders().clear(thug);
        w->orders().assign(thug, ext);
        int stepped = -1;
        for (int k = 0; k < 6 && stepped < 0; ++k, ++tick) {
            w->debug_run_ticks(1);
            const auto* q = w->orders().queue(thug);
            if (!q->has_current() || q->current()->phase() != 0) stepped = tick;
        }
        std::printf("  walker moved on parity %d (%d / %d); Extort issued on parity %d stepped on "
                    "tick %d (parity %d)\n",
                    mp, move_parity[0], move_parity[1], round, stepped, stepped & 1);
        EXPECT(stepped >= 0);
        EXPECT_EQ(stepped & 1, mp);
        w->orders().clear(thug);
    }
}

// S32 (.4): a Kill's pursuit runs. Goal 6 walks to the target with the Walk goals'
// speed byte 1 (0x5DF4C0 -> 0x407068(..., 1, 0) -> 0x565120 +0x10; the twin 0x5DE990 through
// 0x5E03A0(pos, 1)). An armed hood given a Kill on a man 20 cells off walks the leg at Run.
GOC_TEST(s32_kill_pursuit_runs) {
    if (!s32_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s32_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_combat_tables(*w);   // a tables-less world completes a Kill at once
    auto& all = w->entities_mutable().all_mutable();
    const std::size_t hunter = s32_first_of_tag(*w, 29);
    EXPECT(hunter != SIZE_MAX);
    if (hunter == SIZE_MAX) return;
    // A civilian standing on the street 15 to 30 cells from the hunter's walkable spot.
    w->debug_run_ticks(2);
    std::size_t target = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && target == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 16 || e.id == 0) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        target = i;
    }
    EXPECT(target != SIZE_MAX);
    if (target == SIZE_MAX) return;
    EXPECT(s32_park_near(*w, hunter, all[target].fine_col + 18, all[target].fine_row));
    all[hunter].weapon = 9;   // a pistol, so the Kill stays a Kill
    Order kill;
    kill.kind = OrderKind::KillPerson;
    kill.target_id = all[target].id;
    kill.target_index1 = static_cast<std::uint32_t>(target) + 1;
    w->orders().clear(hunter);
    w->orders().assign(hunter, kill);
    bool ran = false, walked_leg = false;
    int phase = -1;
    for (int t = 0; t < 200; ++t) {
        w->debug_run_ticks(1);
        const auto p = w->movement().walk_probe(hunter);
        if (p.has_agent && p.directed && !p.done) {
            walked_leg = true;
            if (w->movement().running(hunter)) ran = true;
        }
        const auto* q = w->orders().queue(hunter);
        if (q && q->has_current()) phase = q->current()->phase();
    }
    std::printf("  pursuit leg %d, at Run %d (Kill phase %d)\n", walked_leg ? 1 : 0, ran ? 1 : 0,
                phase);
    EXPECT(walked_leg);
    EXPECT(ran);
}
