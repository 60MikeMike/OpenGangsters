// (wave 42): CANCEL-GOTO-REVIEW - where retail empties a walker's goals (the
// order install / delete 0x407FD1 = 0x5631B0, or the pop of the goal that owns the step),
// the step he was on goes with them (the step is the walk goal's own, 0x5D2740 L605-L610),
// so he stands where he is. cancel_goto alone left him in Walk mode and the wander arm of
// MovementSystem::tick finished his leg to the next cell's centre ('s D5 finding).
// VAN-SOUND-ROWS - 0x6A89D0's class 0xC (van) rows and the class 0xD (car) first voice.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/driving.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/sound_events.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderQueue;

namespace {

bool n3_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> n3_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A person the predicate accepts, walking (Walk mode, a step in hand) in the half of his
// step that leaves his cell, a good way short of the edge.
std::size_t n3_walker(goc::core::World& w, const std::function<bool(std::size_t)>& ok) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard) continue;
        int dx = 0, dy = 0;
        if (!w.movement().walk_dir(i, dx, dy) || (dx == 0 && dy == 0)) continue;
        const bool out_x = dx == 0 || (dx > 0 ? e.sub_x > 56 && e.sub_x < 80
                                              : e.sub_x < 40 && e.sub_x > 16);
        const bool out_y = dy == 0 || (dy > 0 ? e.sub_y > 56 && e.sub_y < 80
                                              : e.sub_y < 40 && e.sub_y > 16);
        if (out_x && out_y && ok(i)) return i;
    }
    return SIZE_MAX;
}

std::size_t n3_find(goc::core::World& w, const std::function<bool(std::size_t)>& ok) {
    std::size_t who = SIZE_MAX;
    for (int t = 0; t < 60 && who == SIZE_MAX; ++t) {
        w.debug_run_ticks(t == 0 ? 1200 : 7);
        who = n3_walker(w, ok);
    }
    return who;
}

bool n3_walking(goc::core::World& w, std::size_t i) {
    int dx = 0, dy = 0;
    return w.movement().walk_dir(i, dx, dy);
}

// Sends person i on a directed walk up to 8 cells along his row and runs the world until he is
// in the outbound half of an x step (his leg's target the next cell). False when none is found.
bool n3_mid_step(goc::core::World& w, std::size_t i) {
    const auto& all = w.entities().all();
    int dc = 0;
    for (int d = 8; d >= 3 && dc == 0; --d)
        for (int sgn : {1, -1})
            if (dc == 0 && w.movement().walkable(all[i].fine_col + sgn * d, all[i].fine_row))
                dc = sgn * d;
    if (dc == 0) return false;
    w.movement().ensure_agent(i);
    if (!w.movement().order_goto(i, all[i].fine_col + dc, all[i].fine_row)) return false;
    for (int t = 0; t < 400; ++t) {
        w.debug_run_ticks(1);
        int dx = 0, dy = 0;
        const Entity& e = all[i];
        if (w.movement().goto_active(i) && w.movement().walk_dir(i, dx, dy) && dy == 0 &&
            dx != 0 && (dx > 0 ? e.sub_x > 56 && e.sub_x < 80 : e.sub_x < 40 && e.sub_x > 16))
            return true;
    }
    return false;
}

void n3_print(const char* what, std::size_t i, const Entity& a, const Entity& b) {
    std::printf("  %s #%zu (%u,%u) sub (%d,%d) -> (%u,%u) sub (%d,%d)\n", what, i, a.fine_col,
                a.fine_row, a.sub_x, a.sub_y, b.fine_col, b.fine_row, b.sub_x, b.sub_y);
}

}  // namespace

// The weekly reset 0x460300 deletes the man's order with its goal stack (L63-L67) and sets
// him on the HQ point (vt+4 with gang +0x2D0). Red at cff72f61: he walked on from the HQ
// point in the direction of the step he had been on.
GOC_TEST(n3_weekly_reset_member_stands_on_the_hq_point) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    w->debug_run_ticks(600);
    // A wage earner of an active gang (most stand in the HQ cell by now), set on a street cell
    // beside the HQ, then sent on a walk of the test's own.
    std::size_t m = SIZE_MAX;
    int sc = -1, sr = -1;
    for (std::size_t i = 0; i < all.size() && m == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard) continue;
        if (e.gang < 0 || e.gang >= 4 || e.raw_tag < 26 || e.raw_tag > 30 || e.wage == 0)
            continue;
        if (e.custody || e.arrested || e.parked) continue;
        const auto& g = w->gangs()[static_cast<std::size_t>(e.gang)];
        if (!g.active || g.hq_col < 0 || g.hq_row < 0) continue;
        for (int r = 1; r <= 3 && sc < 0; ++r)
            for (int dy = -r; dy <= r && sc < 0; ++dy)
                for (int dx = -r; dx <= r && sc < 0; ++dx)
                    if (w->movement().walkable(g.hq_col + dx, g.hq_row + dy)) {
                        sc = g.hq_col + dx;
                        sr = g.hq_row + dy;
                    }
        if (sc >= 0) m = i;
    }
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    all[m].fine_col = static_cast<std::uint16_t>(sc);
    all[m].fine_row = static_cast<std::uint16_t>(sr);
    all[m].sub_x = 48;
    all[m].sub_y = 48;
    w->orders().clear(m);   // his walk is the test's own (a directed walk, no order)
    const bool mid = n3_mid_step(*w, m);
    EXPECT(mid);
    if (!mid) return;
    const Entity before = all[m];
    const int g = before.gang;
    w->debug_run_weekly_crew_morale();
    const Entity& e = all[m];
    if (e.gang != g) { std::printf("  (#%zu left the gang at the reset)\n", m); return; }
    const auto& gd = w->gangs()[static_cast<std::size_t>(g)];
    EXPECT_EQ(static_cast<int>(e.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(e.fine_row), gd.hq_row);
    EXPECT(!n3_walking(*w, m));
    w->debug_run_ticks(1);
    const OrderQueue* q = w->orders().queue(m);
    const bool ordered = q && q->has_current();
    n3_print("member", m, before, e);
    if (!ordered) {
        EXPECT_EQ(static_cast<int>(e.fine_col), gd.hq_col);
        EXPECT_EQ(static_cast<int>(e.fine_row), gd.hq_row);
        EXPECT_EQ(static_cast<int>(e.sub_x), 48);
        EXPECT_EQ(static_cast<int>(e.sub_y), 48);
    }
}

// The hire register 0x6D8D10 (here by the human's Pool hire) sets the man on the HQ point (L28) and deletes his order
// (L61-L65). Red at cff72f61: the step he was on carried him off it.
GOC_TEST(n3_hired_walker_stands_on_the_hq_point) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t human = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (w->gangs()[g].human && w->gangs()[g].hq_col >= 0) human = g;
    EXPECT(human != SIZE_MAX);
    if (human == SIZE_MAX) return;
    const auto& all = w->entities().all();
    const std::size_t m = n3_find(*w, [&](std::size_t i) {
        const Entity& e = all[i];
        return e.raw_tag == 16 && e.gang < 0;
    });
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    const Entity before = all[m];
    // The human's list, then the Pool hire (0x681460 -> the register 0x6D8D10).
    w->debug_list_recruit(human, static_cast<std::uint32_t>(m) + 1);
    EXPECT(w->hire_listed(m, goc::core::World::ListedHire::Pool));
    const auto& gd = w->gangs()[human];
    EXPECT(!n3_walking(*w, m));
    w->debug_run_ticks(1);
    const Entity& e = all[m];
    n3_print("hire", m, before, e);
    EXPECT_EQ(static_cast<int>(e.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(e.fine_row), gd.hq_row);
    EXPECT_EQ(static_cast<int>(e.sub_x), 48);
    EXPECT_EQ(static_cast<int>(e.sub_y), 48);
}

// The civilian weekly 0x5D1EC0 empties the goal stack (0x407FD1) and SetPos's him home;
// the mode-3 redistribute sets him on its point. Red at cff72f61: still in Walk mode.
GOC_TEST(n3_weekly_home_civilian_stands_where_he_is_set) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const auto& all = w->entities().all();
    const std::size_t c = n3_find(*w, [&](std::size_t i) {
        const OrderQueue* q = w->orders().queue(i);
        return all[i].raw_tag == 16 && all[i].gang < 0 && !(q && q->has_current());
    });
    EXPECT(c != SIZE_MAX);
    if (c == SIZE_MAX) return;
    const Entity before = all[c];
    w->debug_run_weekly_entity_sweep();
    const Entity& e = all[c];
    n3_print("civ", c, before, e);
    EXPECT(!n3_walking(*w, c));
    EXPECT_EQ(static_cast<int>(e.sub_x), 48);
    EXPECT_EQ(static_cast<int>(e.sub_y), 48);
}

// Person_Arrest 0x4616D0 empties the suspect's goal stack (0x407FD1) before it pushes the
// follow. Red at cff72f61: the cuffed suspect stayed in Walk mode on his errand's step.
GOC_TEST(n3_cuffed_suspect_stops_his_step) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t officer = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && officer == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].raw_tag == 17)
            officer = i;
    EXPECT(officer != SIZE_MAX);
    if (officer == SIZE_MAX) return;
    const std::size_t s = n3_find(*w, [&](std::size_t i) {
        const OrderQueue* q = w->orders().queue(i);
        return i != officer && all[i].raw_tag == 16 && all[i].gang < 0 &&
               !(q && q->has_current());
    });
    EXPECT(s != SIZE_MAX);
    if (s == SIZE_MAX) return;
    // The officer beside him (same cell), idle; the arrest's chase phase cuffs at range 1.
    w->orders().clear(officer);
    all[officer].fine_col = all[s].fine_col;
    all[officer].fine_row = all[s].fine_row;
    all[officer].sub_x = 48;
    all[officer].sub_y = 48;
    Order o;
    o.kind = OrderKind::ArrestEscort;
    o.target_index1 = static_cast<std::uint32_t>(s) + 1;
    w->orders().assign(officer, o);
    const Entity before = all[s];
    bool walking_at_cuff = true;
    for (int t = 0; t < 12 && !all[s].arrested; ++t) {
        w->debug_run_ticks(1);
        if (all[s].arrested) walking_at_cuff = n3_walking(*w, s);
    }
    EXPECT(all[s].arrested);
    n3_print("suspect", s, before, all[s]);
    EXPECT(!walking_at_cuff);
}

// The watch strip's Continue (0x4DC2E0) sets the hold's done bit and empties its goal stack
// (0x407FD1): a guard released on his walk stands where he is. Red at cff72f61: he finished
// his step.
GOC_TEST(n3_released_guard_stops_his_step) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    w->debug_run_ticks(600);
    std::size_t m = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && m == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && !e.aboard &&
            e.gang >= 0 && e.gang < 4 && e.raw_tag == 29 && !e.custody && !e.arrested)
            m = i;
    }
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    // A guard order 8 cells off along a walkable row, then the walk until mid-step.
    w->orders().clear(m);
    Order o;
    o.kind = OrderKind::GuardPosition;
    int dc = 0;
    for (int d = 8; d >= 3 && dc == 0; --d)
        for (int sgn : {1, -1})
            if (dc == 0 && w->movement().walkable(all[m].fine_col + sgn * d, all[m].fine_row))
                dc = sgn * d;
    EXPECT(dc != 0);
    if (dc == 0) return;
    o.dest_col = static_cast<std::uint16_t>(all[m].fine_col + dc);
    o.dest_row = all[m].fine_row;
    w->orders().assign(m, o);
    bool mid = false;
    for (int t = 0; t < 400 && !mid; ++t) {
        w->debug_run_ticks(1);
        int dx = 0, dy = 0;
        const Entity& e = all[m];
        if (w->movement().goto_active(m) && w->movement().walk_dir(m, dx, dy) && dy == 0 &&
            dx != 0 && (dx > 0 ? e.sub_x > 56 && e.sub_x < 80 : e.sub_x < 40 && e.sub_x > 16))
            mid = true;
    }
    EXPECT(mid);
    if (!mid) return;
    // The hold: wait_hold would put a GuardPosition hold over the order; the guard order
    // itself is a GuardPosition, so Continue releases it directly.
    const Entity before = all[m];
    EXPECT(w->orders().release_hold(m));
    // The executor's next step ends the hold (the person update runs every other tick).
    for (int t = 0; t < 8; ++t) {
        const OrderQueue* q = w->orders().queue(m);
        if (!(q && q->has_current() && q->current()->kind == OrderKind::GuardPosition)) break;
        w->debug_run_ticks(1);
    }
    const Entity at = all[m];
    n3_print("guard released", m, before, at);
    w->debug_run_ticks(30);
    const Entity& e = all[m];
    n3_print("guard", m, before, e);
    EXPECT(!n3_walking(*w, m));
    const OrderQueue* q = w->orders().queue(m);
    if (!(q && q->has_current())) {
        EXPECT_EQ(e.fine_col, at.fine_col);
        EXPECT_EQ(e.sub_x, at.sub_x);
    }
}

// 0x6A89D0 case 0xC (the van, class 12 from 0x605EB0): +79 == 1 (moving) asks for def 5,
// any other running state for def 3; case 0xD (the car): +79 != 0 asks for def 2 whether
// it moves or is held. Red at cff72f61: the van had def 2 while moving and nothing while
// held, the held car def 3.
GOC_TEST(n3_van_and_car_first_voices_0x6A89D0) {
    if (!n3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = n3_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t van = SIZE_MAX, car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Vehicle || !e.on_map() ||
            !goc::core::DrivingSystem::ambient_traffic(e, *w->grid()))
            continue;
        if (e.raw_tag == 12 && van == SIZE_MAX) van = i;
        if (e.raw_tag == 13 && car == SIZE_MAX) car = i;
    }
    EXPECT(van != SIZE_MAX);
    EXPECT(car != SIZE_MAX);
    if (van == SIZE_MAX || car == SIZE_MAX) return;
    using goc::game::LoopWant;
    using goc::game::SoundEventService;
    using goc::game::SoundListener;
    SoundEventService svc;
    svc.set_pan_curve(goc::game::PanCurve::synthetic());
    const auto voices = [&](std::size_t who, bool wiggle, int updates) {
        SoundListener lis;
        int ex = 0, ey = 0;
        SoundEventService::entity_iso_pos(all[who], ex, ey);
        lis.x = static_cast<float>(ex);
        lis.y = static_cast<float>(ey);
        std::vector<int> seen;
        for (int t = 0; t < updates; ++t) {
            if (wiggle) all[who].sub_x = static_cast<std::int8_t>((t & 1) ? 40 : 44);
            (void)svc.update(*w, lis, 0.25);
            for (const LoopWant& lw : svc.loops())
                if (lw.entity == static_cast<std::uint32_t>(who)) seen.push_back(lw.sample);
        }
        return seen;
    };
    const auto has = [](const std::vector<int>& v, int s) {
        for (int x : v)
            if (x == s) return true;
        return false;
    };
    const std::vector<int> van_held = voices(van, false, 8);
    const std::vector<int> van_moving = voices(van, true, 8);
    const std::vector<int> car_held = voices(car, false, 8);
    std::printf("  van #%zu held %zu wants, moving %zu; car #%zu held %zu\n", van,
                van_held.size(), van_moving.size(), car, car_held.size());
    EXPECT(has(van_held, goc::game::kSampleVehicleIdle));
    EXPECT(!has(van_held, goc::game::kSampleVehicleDrive));
    EXPECT(has(van_moving, goc::game::kSampleEngineStart));   // no Sound.dat: listed as a want
    EXPECT(!has(van_moving, goc::game::kSampleVehicleDrive));
    EXPECT(has(car_held, goc::game::kSampleVehicleDrive));
    EXPECT(!has(car_held, goc::game::kSampleVehicleIdle));
}
