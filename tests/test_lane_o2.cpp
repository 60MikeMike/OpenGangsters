// (wave 43): the movement follow-ups.
// ORDER-GOTO-STEP - every retail walk install puts its goals at the head of the goal list
// (0x407FD1 = 0x5631B0 empties it first, or 0x563080 / 0x565C30 push on top), and the step
// is the head goal's own (0x5D2740 case 2, L605-L610), so a re-issued walk starts from where
// he stands. MovementSystem::order_goto kept a Walk-mode agent on the leg in hand to its end.
// DRIVE-BOARD-STEP - the car goal's boarding phase (0x4C3DD0 case 10, +12 == 1) runs with the
// walk goals popped and moves nobody, so the rider stands through the door wait.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/driving.h"
#include "core/orders/order_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderQueue;

namespace {

bool o2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> o2_world(const std::string& scene) {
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

int o2_wx(const Entity& e) { return static_cast<int>(e.fine_col) * 96 + e.sub_x; }
int o2_wy(const Entity& e) { return static_cast<int>(e.fine_row) * 96 + e.sub_y; }

// A wage earner of an active AI-or-human gang, with no order, set on a street cell with at
// least `run` walkable cells to both sides along its row. SIZE_MAX when none is found.
std::size_t o2_street_man(goc::core::World& w, int run, int& col, int& row) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto open_run = [&](int c, int r) {
        for (int d = -run; d <= run; ++d)
            if (!w.movement().walkable(c + d, r)) return false;
        return true;
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.aboard) continue;
        if (e.gang < 0 || e.gang >= 4 || e.raw_tag < 26 || e.raw_tag > 30 || e.wage == 0)
            continue;
        if (e.custody || e.arrested || e.parked) continue;
        const auto& g = w.gangs()[static_cast<std::size_t>(e.gang)];
        if (!g.active || g.hq_col < 0 || g.hq_row < 0) continue;
        for (int r = 1; r <= 12; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!open_run(g.hq_col + dx, g.hq_row + dy)) continue;
                    col = g.hq_col + dx;
                    row = g.hq_row + dy;
                    w.orders().clear(i);
                    all[i].fine_col = static_cast<std::uint16_t>(col);
                    all[i].fine_row = static_cast<std::uint16_t>(row);
                    all[i].sub_x = 48;
                    all[i].sub_y = 48;
                    return i;
                }
    }
    return SIZE_MAX;
}

}  // namespace

// ORDER-GOTO-STEP: a man walking east, in the outbound half of his step, is sent back west.
// Retail's new walk goal is the head goal at once and steps him along its own signs from where
// he stands (0x5D2740 L605-L610). Red at af4dc204: he walked on east to the next cell's centre
// band before the new walk planned.
GOC_TEST(o2_reissued_walk_starts_from_where_he_stands) {
    if (!o2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = o2_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(600);
    int col = -1, row = -1;
    const std::size_t m = o2_street_man(*w, 6, col, row);
    EXPECT(m != SIZE_MAX);
    if (m == SIZE_MAX) return;
    const auto& all = w->entities().all();
    w->movement().ensure_agent(m);
    EXPECT(w->movement().order_goto(m, col + 6, row));
    bool mid = false;
    for (int t = 0; t < 400 && !mid; ++t) {
        w->debug_run_ticks(1);
        int dx = 0, dy = 0;
        const Entity& e = all[m];
        mid = w->movement().goto_active(m) && w->movement().walk_dir(m, dx, dy) && dx > 0 &&
              dy == 0 && e.sub_x > 56 && e.sub_x < 80 && e.fine_col < col + 5;
    }
    EXPECT(mid);
    if (!mid) return;
    const Entity at = all[m];
    EXPECT(w->movement().order_goto(m, col - 6, row));
    int max_x = o2_wx(at);
    for (int t = 0; t < 6; ++t) {
        w->debug_run_ticks(1);
        max_x = std::max(max_x, o2_wx(all[m]));
    }
    const Entity& e = all[m];
    std::printf("  #%zu re-sent at (%u,%u) sub (%d,%d); 6 ticks on (%u,%u) sub (%d,%d), max x +%d\n",
                m, at.fine_col, at.fine_row, at.sub_x, at.sub_y, e.fine_col, e.fine_row, e.sub_x,
                e.sub_y, max_x - o2_wx(at));
    EXPECT_EQ(max_x, o2_wx(at));   // never one pixel further east
    EXPECT(o2_wx(e) < o2_wx(at));  // and on his way west
}

// DRIVE-BOARD-STEP: 0x4C3DD0 case 10 phase 1 (goal +12 == 1) opens the door and waits for
// the squad with no position write; the walk goals that brought him are popped. Red at
// af4dc204: the boarding cancel at d <= 1 left him walking his step through the door wait.
GOC_TEST(o2_boarding_rider_stands_through_the_door_wait) {
    if (!o2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = o2_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->advance(0.0);
    w->debug_run_ticks(2);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    std::size_t car = SIZE_MAX, cop = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size(); ++i) {
        const Entity& e = ents.all()[i];
        if (car == SIZE_MAX && e.kind == EntityKind::Vehicle && (e.id >> 24) == 0xFCu &&
            e.alive && e.driver_index1 == 0)
            car = i;   // a precinct fleet car (seed_police_cars)
        if (cop == SIZE_MAX && e.kind == EntityKind::Person && e.alive && e.on_map() &&
            e.raw_tag == 17)
            cop = i;
    }
    EXPECT(car != SIZE_MAX && cop != SIZE_MAX);
    if (car == SIZE_MAX || cop == SIZE_MAX) return;
    w->orders().clear(cop);
    // A rider is an order's man (gang members never wander; an officer's order holds him), so
    // the recode's ambient wander arm does not take him while he stands at the door.
    w->movement().ensure_agent(cop);
    w->movement().set_controlled(cop, true);
    const Entity& c = ents.all()[car];
    // The officer set down 4-6 cells off the car on a walkable cell, so he walks to it.
    int sc = -1, sr = -1;
    for (int r = 6; r >= 4 && sc < 0; --r)
        for (int dy = -r; dy <= r && sc < 0; ++dy)
            for (int dx = -r; dx <= r && sc < 0; ++dx)
                if (std::max(std::abs(dx), std::abs(dy)) == r &&
                    w->movement().walkable(c.fine_col + dx, c.fine_row + dy) &&
                    w->movement().reachable(c.fine_col + dx, c.fine_row + dy, c.fine_col,
                                            c.fine_row)) {
                    sc = c.fine_col + dx;
                    sr = c.fine_row + dy;
                }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    Entity& p = ents.all_mutable()[cop];
    p.fine_col = static_cast<std::uint16_t>(sc);
    p.fine_row = static_cast<std::uint16_t>(sr);
    p.sub_x = 48;
    p.sub_y = 48;
    EXPECT(w->driving().start_squad_ride(ents, cop, car, 179, 50, w->movement()));
    const auto cheb = [&] {
        return std::max(std::abs(static_cast<int>(p.fine_col) - static_cast<int>(c.fine_col)),
                        std::abs(static_cast<int>(p.fine_row) - static_cast<int>(c.fine_row)));
    };
    int t = 0;
    for (; t < 4000 && !p.aboard && cheb() > 1; ++t) w->debug_run_ticks(1);
    EXPECT(!p.aboard && cheb() <= 1);
    if (p.aboard || cheb() > 1) return;
    const Entity at = p;
    int moved = 0, waited = 0;
    for (; waited < 400 && !p.aboard; ++waited) {
        w->debug_run_ticks(1);
        if (!p.aboard && (o2_wx(p) != o2_wx(at) || o2_wy(p) != o2_wy(at))) ++moved;
    }
    std::printf("  cop %zu reached d<=1 at tick %d, (%u,%u) sub (%d,%d); aboard after %d ticks, "
                "%d ticks off the spot\n",
                cop, t, at.fine_col, at.fine_row, at.sub_x, at.sub_y, waited, moved);
    EXPECT(p.aboard);
    EXPECT_EQ(moved, 0);
}

// STOP-PUSH-WALK: the lawyer's Employ Police search (0x75E0E0, run while his ph0 walk goal is
// on top) empties his goal list (0x407FD1 @L101) when an officer consents, then pushes the
// 160..319 wait (0x402DB0) and the run to him (0x407068): no walk resumes under the wait, and
// the step that was the walk goal's goes with it. Red at af4dc204: the recode cancelled the
// walk and he walked on to the end of his step.
GOC_TEST(o2_employ_police_find_stops_the_lawyer_where_he_stands) {
    if (!o2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = o2_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    int g = -1;
    for (std::size_t k = 0; k < w->gangs().size() && k < 4; ++k)
        if (w->gangs()[k].active && !w->gangs()[k].human) {
            g = static_cast<int>(k);
            break;
        }
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    const goc::core::CityGrid& grid = *w->grid();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size() && cop == SIZE_MAX; ++i) {
        const Entity& p = ents.all()[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() ||
            (p.raw_tag != 17 && p.raw_tag != 18))
            continue;
        const goc::core::Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) cop = i;
    }
    EXPECT(cop != SIZE_MAX && g >= 0);
    if (cop == SIZE_MAX || g < 0) return;
    const auto G = static_cast<std::size_t>(g);
    // Every officer refuses at first (hostility - fear = 255 > the lawyer's +0x80), with no
    // crime channel to file on.
    const auto set_officers = [&](int hostility) {
        for (Entity& p : ents.all_mutable())
            if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
                p.attitude_hostility[G] = static_cast<std::uint8_t>(hostility);
                p.attitude_fear[G] = static_cast<std::uint8_t>(hostility == 255 ? 0 : 128);
                p.attitude_crime[G] = 0;
            }
    };
    set_officers(255);
    Entity law;
    law.id = 0xEE500000u + static_cast<std::uint32_t>(ents.size());
    law.kind = EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = g;
    law.loyalty = 200;
    law.fine_col = ents.all()[cop].fine_col;
    law.fine_row = ents.all()[cop].fine_row;
    ents.add(law);
    const std::size_t lw = ents.size() - 1;
    w->orders().bind(ents, true);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()),
                  static_cast<std::uint16_t>(grid.height()));
    o.area.set(law.fine_col / 5, law.fine_row / 5);
    w->orders().clear(lw);
    w->orders().assign(lw, o);
    const auto& all = ents.all();
    const auto phase = [&] {
        const OrderQueue* q = w->orders().queue(lw);
        return q && q->has_current() ? static_cast<int>(q->current()->phase()) : -1;
    };
    // His ph0 walk, caught in the outbound half of a step.
    bool mid = false;
    for (int t = 0; t < 3000 && !mid; ++t) {
        w->debug_run_ticks(1);
        int dx = 0, dy = 0;
        const Entity& e = all[lw];
        if (phase() != 0 || !w->movement().goto_active(lw) || !w->movement().walk_dir(lw, dx, dy))
            continue;
        const bool ox = dx == 0 || (dx > 0 ? e.sub_x > 52 && e.sub_x < 72
                                           : e.sub_x < 44 && e.sub_x > 24);
        const bool oy = dy == 0 || (dy > 0 ? e.sub_y > 52 && e.sub_y < 72
                                           : e.sub_y < 44 && e.sub_y > 24);
        mid = ox && oy && (dx != 0 || dy != 0);
    }
    EXPECT(mid);
    if (!mid) return;
    set_officers(128);   // hostility - fear = 0: the next asked officer consents
    int t = 0;
    for (; t < 400 && phase() == 0; ++t) w->debug_run_ticks(1);
    const Entity& e = all[lw];
    int dx = 0, dy = 0;
    const bool walking = w->movement().walk_dir(lw, dx, dy);
    const bool directed = w->movement().goto_active(lw);
    std::printf("  lawyer %zu: ph1 after %d ticks at (%u,%u) sub (%d,%d); walking %d directed %d\n",
                lw, t, e.fine_col, e.fine_row, e.sub_x, e.sub_y, walking ? 1 : 0, directed ? 1 : 0);
    EXPECT_EQ(phase(), 1);
    if (phase() != 1) return;
    // The tick that found him halted the step; the run to him (a directed walk) may start on
    // the next order pass, never the old step.
    EXPECT(!walking || directed);
}
