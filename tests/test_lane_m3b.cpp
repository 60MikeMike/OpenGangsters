// (wave 41, 2026-11-22): PLANNER-5F2F60 part (b), retail's car planner whole.
// Route_planSegment 0x5F2F60 (opposite banks -> the bridge waypoint 0x5F26D0 + two floods,
// an end strictly inside the river band +-5 -> the flood 0x5F6880, else the greedy tracer
// 0x5F4E70), wired into DrivingSystem::plan_route (at boarding, to retail_car_target) and
// TrafficSystem::plan_trip (0x6121F0's resolve 0x606AF0 -> 0x60C0D0 -> 0x607B10 -> 0x6161E0).
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/move/car_planner.h"
#include "core/move/driving.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/traffic.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CarPlanner;
using goc::core::CarPos;
using goc::core::CarRouteNode;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::RiverCourse;
using goc::core::World;

namespace {

std::optional<World> m3b_load(const char* folder, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / folder / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A hand-built street grid of bw x bh blocks: the two-lane streets on every block boundary
// as the stock pattern lays them: x%5 == 4 southbound (0), x%5 == 0
// northbound (1), y%5 == 4 westbound (2), y%5 == 0 eastbound (3), the corners (4, 0) 4,
// (0, 0) 5, (0, 4) 6, (4, 4) 7, all with the road bit; block interiors forecourt 60 (no
// road bit). No river (the generator's 5H / H + 4 band), no avenue records.
CityGrid m3b_streets(std::uint32_t bw, std::uint32_t bh) {
    std::vector<Cell> cells;
    for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
        const std::uint32_t bc = blk % bw, br = blk / bw;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            Cell c;
            c.type = 0;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            const int mx = c.fine_col % 5, my = c.fine_row % 5;
            const bool vx = mx == 0 || mx == 4, hy = my == 0 || my == 4;
            if (vx && hy) c.shape = static_cast<std::uint8_t>(mx == 4 ? (my == 0 ? 4 : 7) : (my == 0 ? 5 : 6));
            else if (vx) c.shape = static_cast<std::uint8_t>(mx == 4 ? 0 : 1);
            else if (hy) c.shape = static_cast<std::uint8_t>(my == 4 ? 2 : 3);
            else c.shape = 60;
            c.attr = c.shape == 60 ? 0 : 2;
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    CityGrid g = CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
    g.set_river_band(static_cast<std::uint8_t>(5 * bh), static_cast<std::uint8_t>(bh + 4));
    return g;
}

CarPos at(int x, int y, int sx = 48, int sy = 48) {
    CarPos p;
    p.x = x;
    p.y = y;
    p.sub_x = static_cast<std::uint8_t>(sx);
    p.sub_y = static_cast<std::uint8_t>(sy);
    return p;
}

bool node_is(const CarRouteNode& n, int x, int y, int dx, int dy) {
    return n.pos.x == x && n.pos.y == y && n.dx == dx && n.dy == dy;
}

void dump(const char* tag, const std::vector<CarRouteNode>& l) {
    std::printf("  %s:", tag);
    for (const auto& n : l) std::printf(" (%d,%d)%+d%+d", n.pos.x, n.pos.y, n.dx, n.dy);
    std::printf("\n");
}

}  // namespace

// 0x5F6880 on a hand-built grid: the first-step gate v52 and the a6 retry. From (4, 9)
// heading south, a ray's first cell (4, 10) (an eastbound row, y%5 == 0) takes the east turn
// only when the entry carries a6 (005F6880.txt:289-331: `!v52 && dy != -1` skips it). With
// the column blocked below at (4, 11), the a6 = 0 queue runs dry and the search restarts
// with a6 = 1 (:185-189), which turns east at (4, 10) and arrives at (7, 10); the back-walk
// gives one node per heading change, the turn point carrying the earlier ray's heading. A
// second dry queue (east blocked too) fails - the port's cap (retail loops forever).
GOC_TEST(m3b_flood_first_step_gate_and_a6_retry) {
    CityGrid g = m3b_streets(8, 8);
    g.at_mutable(4, 11)->shape = 60;
    g.at_mutable(4, 11)->attr = 0;
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 1;
    EXPECT(p.flood(at(4, 9), at(7, 10), dx, dy, false, l));
    dump("a6 retry", l);
    EXPECT(p.last_flood_passes == 2);
    EXPECT(l.size() == 2);
    if (l.size() == 2) {
        EXPECT(node_is(l[0], 4, 10, 0, 1));
        EXPECT(node_is(l[1], 7, 10, 1, 0));
    }
    EXPECT(dx == 1 && dy == 0);
    // Unblocked: the first pass finds a route that does not take the gated turn at (4, 10).
    CityGrid g2 = m3b_streets(8, 8);
    const RiverCourse rc2 = RiverCourse::from_grid(g2);
    CarPlanner p2(g2, rc2);
    std::vector<CarRouteNode> l2;
    dx = 0;
    dy = 1;
    EXPECT(p2.flood(at(4, 9), at(7, 10), dx, dy, false, l2));
    dump("a6 = 0", l2);
    EXPECT(p2.last_flood_passes == 1);
    EXPECT(!l2.empty() && !node_is(l2[0], 4, 10, 0, 1));
    // Both ways out blocked: two dry passes, no nodes.
    g.at_mutable(5, 10)->shape = 60;
    g.at_mutable(5, 10)->attr = 0;
    CarPlanner p3(g, rc);
    std::vector<CarRouteNode> l3;
    dx = 0;
    dy = 1;
    EXPECT(!p3.flood(at(4, 9), at(7, 10), dx, dy, false, l3));
    EXPECT(p3.last_flood_passes == 2);
    EXPECT(l3.empty());
}

// 0x5F6880's lane-change seed (005F6880.txt:130-171): a westbound start (dx < 0) on sub x 72
// also seeds a northbound ray from the start, parented to entry 0. From (5, 14) west on sub
// x 72 the seed runs up the northbound column x = 5 and reaches (5, 7): the back-walk emits
// the seed's node and entry 0's (the start cell, entry 0's heading). On sub x 48 there is no
// seed and the route differs.
GOC_TEST(m3b_flood_lane_change_seed) {
    const CityGrid g = m3b_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = -1, dy = 0;
    EXPECT(p.flood(at(5, 14, 72, 48), at(5, 7), dx, dy, false, l));
    dump("seed", l);
    EXPECT(l.size() == 2);
    if (l.size() == 2) {
        EXPECT(node_is(l[0], 5, 14, -1, 0));
        EXPECT(node_is(l[1], 5, 7, 0, -1));
    }
    std::vector<CarRouteNode> l2;
    dx = -1;
    dy = 0;
    EXPECT(p.flood(at(5, 14, 48, 48), at(5, 7), dx, dy, false, l2));
    dump("no seed", l2);
    EXPECT(l2.size() != 2 || !node_is(l2[1], 5, 7, 0, -1) || !node_is(l2[0], 5, 14, -1, 0));
}

// 0x5F5BE0: a westbound ray along row 9 stops on (6, 9), the westbound lane beside the
// eastbound target (6, 10) (one-axis 4-adjacency, outside every avenue record, codes 2 and
// 3), and the probe keeps its own cell. A target on a forecourt cell is reached because the
// arrival test runs before the cell test (005F6880.txt:241-283): the southbound ray steps
// into the blocked (4, 11) and arrives there. FIFO order gives the fewest turns: from (4, 9)
// south to (2, 24) the one-turn route (south, then west at the westbound row 24) wins.
GOC_TEST(m3b_flood_arrival_and_turn_order) {
    CityGrid g = m3b_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    {
        CarPlanner p(g, rc);
        CarPos probe = at(6, 9);
        EXPECT(p.arrival(probe, at(6, 10, 24, 24)));
        EXPECT(probe.x == 6 && probe.y == 9 && probe.sub_x == 48);
        CarPos same = at(6, 10);
        EXPECT(p.arrival(same, at(6, 10, 24, 24)) && same.sub_x == 24);
        CarPos wrong = at(5, 10);   // a corner beside it: no
        EXPECT(!p.arrival(wrong, at(6, 10)));
        std::vector<CarRouteNode> l;
        std::int8_t dx = -1, dy = 0;
        EXPECT(p.flood(at(9, 9), at(6, 10), dx, dy, false, l));
        dump("opposite lane", l);
        EXPECT(l.size() == 1 && node_is(l[0], 6, 9, -1, 0));
        std::vector<CarRouteNode> l3;
        dx = 0;
        dy = 1;
        EXPECT(p.flood(at(4, 9), at(2, 24), dx, dy, false, l3));
        dump("one turn", l3);
        EXPECT(l3.size() == 2);
        if (l3.size() == 2) {
            EXPECT(node_is(l3[0], 4, 24, 0, 1));
            EXPECT(node_is(l3[1], 2, 24, -1, 0));
        }
    }
    g.at_mutable(4, 11)->shape = 60;
    g.at_mutable(4, 11)->attr = 0;
    CarPlanner p(g, rc);
    std::vector<CarRouteNode> l;
    std::int8_t dx = 0, dy = 1;
    EXPECT(p.flood(at(4, 9), at(4, 11), dx, dy, false, l));
    EXPECT(l.size() == 1 && node_is(l[0], 4, 11, 0, 1));
    EXPECT(p.last_flood_passes == 1);
}

// 0x5F4E70 on a hand-built grid. A straight run: one node at the target. A turn: the ray
// keeps the turn points 0x5F46C0 accepts toward the wanted side (the corners whose next cell
// is that direction's lane), and once a turn point lies past the target's coordinate it
// turns at the one before. A blocked ray with a turn point turns there; with none it flips
// the wanted turn twice, then runs on to the 10,000-step cap (`v83 > 10000 -> return 0`).
GOC_TEST(m3b_tracer_runs_turns_and_cap) {
    CityGrid g = m3b_streets(8, 8);
    const RiverCourse rc = RiverCourse::from_grid(g);
    {
        CarPlanner p(g, rc);
        std::vector<CarRouteNode> l;
        CarPos to = at(4, 18);
        EXPECT(p.trace(at(4, 6), to, 0, 0, 1, l));
        dump("straight", l);
        EXPECT(l.size() == 1 && node_is(l[0], 4, 18, 0, 1));
        // 0x5F46C0: east from the corner (4, 10) onto the corner (5, 10) - yes; from the
        // southbound lane (4, 7) onto the northbound (5, 7) - no.
        EXPECT(p.scan_for_turn(at(4, 10), at(12, 20), 1, 0, true));
        EXPECT(!p.scan_for_turn(at(4, 7), at(12, 20), 1, 0, true));
        EXPECT(!p.scan_for_turn(at(4, 7), at(12, 20), 1, 1, true));
        std::vector<CarRouteNode> l2;
        CarPos to2 = at(12, 20);
        EXPECT(p.trace(at(4, 6), to2, 0, 0, 1, l2));
        dump("one turn", l2);
        EXPECT(l2.size() == 2);
        if (l2.size() == 2) {
            EXPECT(node_is(l2[0], 4, 20, 0, 1));
            EXPECT(node_is(l2[1], 12, 20, 1, 0));
        }
    }
    {
        // Column 4 blocked at (4, 17): turn at the last turn point (4, 15), then the
        // corners (9, 15) and (9, 25).
        CityGrid gb = m3b_streets(8, 8);
        gb.at_mutable(4, 17)->shape = 60;
        gb.at_mutable(4, 17)->attr = 0;
        const RiverCourse rcb = RiverCourse::from_grid(gb);
        CarPlanner p(gb, rcb);
        std::vector<CarRouteNode> l;
        CarPos to = at(12, 25);
        EXPECT(p.trace(at(4, 6), to, 0, 0, 1, l));
        dump("blocked", l);
        EXPECT(l.size() == 4);
        if (l.size() == 4) {
            EXPECT(node_is(l[0], 4, 15, 0, 1));
            EXPECT(node_is(l[1], 9, 15, 1, 0));
            EXPECT(node_is(l[2], 9, 25, 0, 1));
            EXPECT(node_is(l[3], 12, 25, 1, 0));
        }
    }
    {
        // Blocked at (4, 8) before any turn point: two flips, then the cap.
        CityGrid gb = m3b_streets(8, 8);
        gb.at_mutable(4, 8)->shape = 60;
        gb.at_mutable(4, 8)->attr = 0;
        const RiverCourse rcb = RiverCourse::from_grid(gb);
        CarPlanner p(gb, rcb);
        std::vector<CarRouteNode> l;
        CarPos to = at(12, 25);
        EXPECT(!p.trace(at(4, 6), to, 0, 0, 1, l));
        EXPECT(p.last_trace_steps == 10001);
        EXPECT(l.empty());
    }
}

// 0x5F26D0 on a hand-built river (straight on block row 4, avenue columns 3 and 6): the
// nearest avenue column outward from `from`, the cheaper of the two (|c - from| + |c - to|,
// ties west), the waypoint (5c + 1 from the north bank, 5c + 3 from the south, 5 * row + 2,
// subs 48); an end inside the column on its own half keeps its x. No avenue column: none,
// and 0x5F2F60 fails the route.
GOC_TEST(m3b_bridge_waypoint) {
    CityGrid g = m3b_streets(10, 10);
    g.set_avenue_records({{3, 6, -1, -1}}, {{-1, -1, -1, -1}});
    RiverCourse rc = RiverCourse::from_grid(g);
    for (auto& r : rc.row) r = 4;
    rc.band_top = 20;
    rc.band_bottom = 24;
    CarPlanner p(g, rc);
    CarPos wp;
    EXPECT(p.bridge_waypoint(at(22, 10), at(22, 35), wp));
    EXPECT(wp.x == 16 && wp.y == 22 && wp.sub_x == 48 && wp.sub_y == 48);
    EXPECT(p.bridge_waypoint(at(27, 10), at(27, 35), wp));
    EXPECT(wp.x == 31 && wp.y == 22);
    EXPECT(p.bridge_waypoint(at(27, 35), at(27, 10), wp));   // from the south bank
    EXPECT(wp.x == 33 && wp.y == 22);
    EXPECT(p.bridge_waypoint(at(30, 10), at(40, 35), wp));   // inside column 6, west half
    EXPECT(wp.x == 30 && wp.y == 22);
    // The dispatch: opposite banks -> the bridge arm, waypoint then two floods.
    EXPECT(rc.opposite_banks(22, 10, 22, 35));
    std::vector<CarRouteNode> l;
    CarPos to = at(22, 35);
    p.plan_segment(at(24, 10), to, 0, 0, 1, l);
    EXPECT(p.last_arm == CarPlanner::Arm::Bridge);
    EXPECT(p.last_waypoint.x == 16 && p.last_waypoint.y == 22);
    // No avenue column at all.
    CityGrid g0 = m3b_streets(10, 10);
    CarPlanner p0(g0, rc);
    EXPECT(!p0.bridge_waypoint(at(22, 10), at(22, 35), wp));
    std::vector<CarRouteNode> l0;
    CarPos to0 = at(22, 35);
    EXPECT(!p0.plan_segment(at(24, 10), to0, 0, 0, 1, l0));
    EXPECT(p0.last_arm == CarPlanner::Arm::BridgeMissing);
    EXPECT(l0.empty());
}

// 0x5F2F60's dispatch on Scene1 (band 105..129, avenue columns 8 17 31 35): a north-bank pair
// away from the band (rows < 101) goes to the tracer 0x5F4E70; an end on rows 101..133 to the
// flood 0x5F6880; an opposite-bank pair through 0x5F26D0's waypoint on its avenue column at
// 5 * riverRow + 2. Every route's cells run contiguous from the start to the tail, which is
// the target or the opposite lane beside it - except where the tracer circles a block to its
// cap (retail behaviour, pinned below).
GOC_TEST(m3b_scene1_dispatch_cases) {
    auto w = m3b_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    const RiverCourse rc = RiverCourse::from_grid(g);
    EXPECT(rc.band_top == 105 && rc.band_bottom == 129);
    CarPlanner p(g, rc);
    const auto lane = [&](int x, int y) {
        const Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        return c && c->type == 0 && (c->shape <= 3 || (c->shape >= 8 && c->shape <= 11));
    };
    // Lane cells: find one near each wanted point.
    const auto near_lane = [&](int x, int y, int& ox, int& oy) {
        for (int r = 0; r < 6; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx)
                    if (lane(x + dx, y + dy)) {
                        ox = x + dx;
                        oy = y + dy;
                        return true;
                    }
        return false;
    };
    struct Case {
        int fx, fy, tx, ty;
        CarPlanner::Arm arm;
        bool capped;
    };
    const Case cases[] = {
        {40, 40, 120, 80, CarPlanner::Arm::Trace, true},
        {120, 30, 60, 95, CarPlanner::Arm::Trace, false},
        {40, 60, 100, 103, CarPlanner::Arm::Flood, false},
        {100, 131, 140, 140, CarPlanner::Arm::Flood, false},
        {60, 60, 70, 150, CarPlanner::Arm::Bridge, false},
        {150, 150, 30, 40, CarPlanner::Arm::Bridge, false},
    };
    for (const Case& k : cases) {
        int fx = 0, fy = 0, tx = 0, ty = 0;
        EXPECT(near_lane(k.fx, k.fy, fx, fy) && near_lane(k.tx, k.ty, tx, ty));
        CarPos from = at(fx, fy);
        int dx = 0, dy = 0;
        goc::core::route_start_heading(g.at(static_cast<std::uint32_t>(fx), static_cast<std::uint32_t>(fy)), 0, from, dx, dy);
        CarPos to = at(tx, ty);
        std::vector<CarRouteNode> l;
        p.plan_segment(from, to, 0, dx, dy, l);
        std::printf("  (%d,%d) -> (%d,%d) arm %d nodes %zu tail (%d,%d)\n", fx, fy, tx, ty,
                    static_cast<int>(p.last_arm), l.size(), to.x, to.y);
        EXPECT(p.last_arm == k.arm);
        EXPECT(!l.empty());
        if (k.arm == CarPlanner::Arm::Bridge) {
            const int c = p.last_waypoint.x / 5;
            bool rec = false;
            for (int i = 0; i < 4; ++i) rec = rec || g.avenue_col(i) == c;
            EXPECT(rec);
            EXPECT(p.last_waypoint.y == 5 * rc.row[static_cast<std::size_t>(c)] + 2);
            EXPECT(p.last_waypoint.x % 5 == (rc.side(fx, fy) < 0 ? 1 : 3));
        }
        std::vector<std::pair<int, int>> cells;
        CarPlanner::expand_cells(fx, fy, l, cells);
        bool contiguous = true;
        for (std::size_t i = 1; i < cells.size(); ++i)
            contiguous = contiguous && std::abs(cells[i].first - cells[i - 1].first) +
                                               std::abs(cells[i].second - cells[i - 1].second) == 1;
        EXPECT(contiguous);
        EXPECT(cells.back().first == to.x && cells.back().second == to.y);
        if (k.capped) {
            // The tracer's ray steps (v91 > 1) bar the turn onto the second cell of a ray, so
            // the northbound (120, 80) beside the corner (119, 80) (no opposite-lane arrival on a
            // corner) is never reached: the trace circles the block (119..125, 74..85) to the
            // 10,000-step cap and returns 0 with its nodes kept; 0x5F2F60 reports success.
            EXPECT(p.last_arm == CarPlanner::Arm::Trace && !p.last_trace_ok);
            EXPECT(l.size() > 100);
            EXPECT(l.size() > 9 && l[5].pos.x == 125 && l[5].pos.y == 85 && l[9].pos.x == 125 &&
                   l[9].pos.y == 85);
        } else {
            EXPECT(std::abs(to.x - tx) + std::abs(to.y - ty) <= 1);
        }
    }
}

// End to end, a journey (DrivingSystem::plan_route): the car is planned when the driver
// boards (0x4C3DD0 @0x4C457D -> 0x617010 -> 0x617090), to retail_car_target's cell, by the
// dispatched planner from the car's cell with 0x618360's start heading; the car then drives
// exactly the planner's cells and stops on the route's tail. Red before: the BFS park search.
GOC_TEST(m3b_journey_drives_the_planner_route_to_the_car_target) {
    auto w = m3b_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    const int dests[3][2] = {{120, 70}, {150, 100}, {40, 30}};
    int ran = 0;
    for (const auto& d : dests) {
        goc::core::EntityStore es = w->entities();
        auto& all = es.all_mutable();
        std::size_t car = static_cast<std::size_t>(-1), person = static_cast<std::size_t>(-1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (car == static_cast<std::size_t>(-1) && e.kind == EntityKind::Vehicle &&
                e.raw_tag == 13 && e.gang == 0 && e.driver_index1 == 0)
                car = i;
        }
        if (car == static_cast<std::size_t>(-1)) continue;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.on_map() && e.gang == 0 &&
                (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31)) {
                person = i;
                break;
            }
        }
        if (person == static_cast<std::size_t>(-1)) continue;
        for (std::size_t i = 0; i < all.size(); ++i)   // the test car is the only gang-0 car
            if (i != car && all[i].kind == EntityKind::Vehicle && all[i].gang == 0)
                all[i].alive = false;
        goc::core::MovementSystem ms;
        ms.set_grid(&g);
        ms.bind(es);
        // The rider beside the car: on a walkable cell of its ring.
        Entity& c = all[car];
        bool placed = false;
        for (int dy = -1; dy <= 1 && !placed; ++dy)
            for (int dx = -1; dx <= 1 && !placed; ++dx)
                if ((dx || dy) && ms.walkable(c.fine_col + dx, c.fine_row + dy)) {
                    all[person].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    all[person].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                    placed = true;
                }
        if (!placed) continue;
        ms.bind(es);
        goc::core::DrivingSystem ds;
        ds.bind(es, g);
        // The expected route, from a twin stream.
        goc::core::DefaultRng twin(7u), rng(7u);
        goc::core::DrivingSystem::CarTarget t;
        EXPECT(ds.retail_car_target(es, car, d[0], d[1], twin, t));
        CarPos from = at(c.fine_col, c.fine_row, static_cast<std::uint8_t>(c.sub_x),
                         static_cast<std::uint8_t>(c.sub_y));
        int hdx = 0, hdy = 0;
        goc::core::route_start_heading(g.at(c.fine_col, c.fine_row), c.facing, from, hdx, hdy);
        CarPos to = at(t.col, t.row, t.sub_x, t.sub_y);
        CarPlanner planner(g, ds.river_course());
        std::vector<CarRouteNode> nodes;
        planner.plan_segment(from, to, 0, hdx, hdy, nodes);
        std::vector<std::pair<int, int>> want;
        CarPlanner::expand_cells(c.fine_col, c.fine_row, nodes, want);
        if (!ds.maybe_start_journey(es, person, static_cast<std::uint16_t>(d[0]),
                                    static_cast<std::uint16_t>(d[1]), ms))
            continue;
        std::vector<std::pair<int, int>> seen;
        seen.emplace_back(c.fine_col, c.fine_row);
        for (int tick = 0; tick < 30000 && ds.riding(person); ++tick) {
            ds.tick(es, ms, 1, nullptr, &rng);
            const Entity& cc = es.all()[car];
            if (seen.back() != std::make_pair(static_cast<int>(cc.fine_col), static_cast<int>(cc.fine_row)))
                seen.emplace_back(cc.fine_col, cc.fine_row);
        }
        std::printf("  dest (%d,%d) target (%d,%d) arm %d tail (%d,%d) cells %zu seen %zu\n", d[0],
                    d[1], t.col, t.row, static_cast<int>(planner.last_arm), to.x, to.y, want.size(),
                    seen.size());
        EXPECT(!ds.riding(person));
        EXPECT(seen.size() >= want.size());
        bool prefix = seen.size() >= want.size();
        for (std::size_t i = 0; prefix && i < want.size(); ++i) prefix = seen[i] == want[i];
        EXPECT(prefix);
        ++ran;
    }
    EXPECT(ran >= 2);
}

// End to end, an ambient trip (TrafficSystem::plan_trip): 0x6121F0's resolve - the door
// (0x606AF0 + 0x60C0D0), 0x607B10's lane point, 0x6161E0's spiral from it with the first step
// by the car's facing - then 0x5F2F60 to it; the trip's target is the route's tail. Red
// before: the flow-net BFS to the lane nearest the door.
GOC_TEST(m3b_ambient_trip_resolves_through_the_spiral) {
    auto w = m3b_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    goc::core::TrafficSystem ts0;
    ts0.bind(es, g);
    // Car k <-> entity: bind's filter.
    std::vector<std::size_t> ent;
    for (std::size_t i = 0; i < es.size(); ++i) {
        const Entity& e = es.all()[i];
        if (e.kind != EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12)) continue;
        if (e.gang >= 0 || e.source_section == goc::core::TrafficSystem::kPoliceSource) continue;
        ent.push_back(i);
    }
    EXPECT(ent.size() == ts0.vehicle_count());
    int checked = 0;
    for (std::size_t k = 0; k < ent.size() && checked < 6; ++k) {
        const Entity& e = es.all()[ent[k]];
        if (!goc::core::TrafficSystem::drivable(g.at(e.fine_col, e.fine_row))) continue;
        goc::core::TrafficSystem ts;   // fresh: no other car's trip target as a claim
        ts.bind(es, g);
        goc::core::DefaultRng twin(11u + static_cast<std::uint32_t>(k)), rng(11u + static_cast<std::uint32_t>(k));
        // The resolve, written out (no claims: no trips yet, no store in a bare call).
        const int fc = e.fine_col, fr = e.fine_row;
        const Cell* car_cell = g.at(e.fine_col, e.fine_row);
        CarPos target;
        bool got = false;
        for (int round = 0; round < 8 && !got; ++round) {
            int dc = 0, dr = 0;
            if (!ts.pick_destination(&fc, &fr, twin, dc, dr)) break;
            CarPos door = at(dc, dr);
            goc::core::lane_point_607b10(g, door, twin);
            int sdx = 0, sdy = 0;
            goc::core::spiral_first_step(e.facing, car_cell, twin, sdx, sdy);
            int oc = 0, orow = 0, lc = 0, lr = 0;
            const auto none = [](int, int) { return false; };
            const bool found = goc::core::parking_spiral(g, door.x, door.y, sdx, sdy, none, oc, orow, lc, lr);
            target = found ? at(oc, orow) : at(lc, lr);
            if (found) {
                const Cell* tc = g.at(static_cast<std::uint32_t>(oc), static_cast<std::uint32_t>(orow));
                switch (tc->shape) {
                    case 0: case 8: target.sub_x = 72; target.sub_y = 24; break;
                    case 1: case 9: target.sub_x = 24; target.sub_y = 72; break;
                    case 2: case 0xA: target.sub_x = 72; target.sub_y = 72; break;
                    case 3: case 0xB: target.sub_x = 24; target.sub_y = 24; break;
                    default: break;
                }
            }
            got = target.x != fc && target.y != fr;
        }
        CarPos from = at(fc, fr);
        int hdx = 0, hdy = 0;
        goc::core::route_start_heading(car_cell, e.facing, from, hdx, hdy);
        CarPlanner planner(g, ts.river_course());
        std::vector<CarRouteNode> nodes;
        if (got) planner.plan_segment(from, target, 0, hdx, hdy, nodes);
        const int before = ts.plans_made();
        const bool planned = ts.debug_plan(k, rng);
        EXPECT(planned == (got && !nodes.empty()));
        if (!planned) continue;
        EXPECT(ts.plans_made() == before + 1);
        int tc = -1, tr = -1;
        EXPECT(ts.car_trip_target(k, tc, tr));
        std::printf("  car %zu at (%d,%d) target (%d,%d) arm %d\n", k, fc, fr, tc, tr,
                    static_cast<int>(planner.last_arm));
        EXPECT(tc == target.x && tr == target.y);
        // The draws match too: both streams stand at the same point.
        EXPECT(twin.next_u32() == rng.next_u32());
        ++checked;
    }
    EXPECT(checked >= 3);
}
