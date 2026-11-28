// (wave 41, PLANNER-5F2F60 part (b)): retail's car planner, whole.
//
// Route_planSegment 0x5F2F60 (the dispatch) with its three arms - the bridge
// waypoint 0x5F26D0 + two ray floods, the ray flood 0x5F6880 (arrival test
// 0x5F5BE0, per-axis two-level seen bitmaps 0x5F7980) and the greedy tracer
// 0x5F4E70 (Route_scanForTurn 0x5F46C0, the corner exits 0x5F4CB0, the river
// band test 0x5F4DC0) - plus the pieces of the target resolve the two
// consumers share: 0x6161E0's parking spiral (LABEL_109), its first step from
// the car's facing, 0x607B10's lane point and 0x618360's start heading.
// .
//
// Output: retail's RouteNode list (kind, Pos6, step dx/dy; "travel dx/dy until
// you reach (x, y)", in travel order). The recode's cars move cell by cell, so
// the consumers expand the list into cells (expand_cells).
//
// Reductions (named):
// - The hard-coded 200 x 160 bounds and the 40-block row stride of 0x5F6880 /
//   0x5F46C0 are the grid's own fine width / height (the recode's maps are not
//   all 40 x 32 blocks); identical on the stock 40 x 32 maps.
// - 0x5F6880's a6 retry stops after the a6 = 1 pass (a second dry queue loops
//   forever in retail, 005F6880.txt:185-189); a dry second pass adds no nodes.
//   A seed with no heading (dx = dy = 0) is refused (retail steps in place
//   forever). The 20,000-entry ring keeps retail's pop wrap; a push past the
//   last entry (retail overruns the ring into its head / tail words) fails
//   the search.
// - The post-passes 0x5F3560 / 0x5F31E0 (sub bytes and corner nodes) are not
//   run: the recode's car takes cells, and TrafficSystem::turn_lane ports
//   0x5F3560's turn offset. Their result (ANDed into 0x5F2F60's) is taken as 1.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"

namespace goc::core {

// Pos6 {s16 x, s16 y, u8 subX, u8 subY} (ctor 0x606340: subs 48).
struct CarPos {
    int x = 0, y = 0;
    std::uint8_t sub_x = 48, sub_y = 48;
};

// RouteNode 0x18 (kind +0, Pos6 +2, step dx/dy +0x0A/+0x0B).
struct CarRouteNode {
    std::uint8_t kind = 0;
    CarPos pos;
    std::int8_t dx = 0, dy = 0;
};

class CarPlanner {
public:
    CarPlanner(const CityGrid& grid, const RiverCourse& river) : g_(grid), rc_(river) {}

    // 0x5F2F60 (this = the list, from, to, a4 = the tracer's final node kind,
    // a5 / a6 = the start heading). Appends to `list`; `to` becomes the tail
    // node's Pos6 after the terminal lane fix (005F2F60.txt:81-128), as retail
    // writes it back (0x618360 then stores it in +0x12C).
    bool plan_segment(const CarPos& from, CarPos& to, std::uint8_t kind, int dx, int dy,
                      std::vector<CarRouteNode>& list);

    // 0x5F6880 (a6 = the relaxed first step). io_dx / io_dy: the seed heading in,
    // the final ray's heading out (when found).
    bool flood(const CarPos& from, const CarPos& to, std::int8_t& io_dx, std::int8_t& io_dy,
               bool a6, std::vector<CarRouteNode>& list);
    // 0x5F5BE0: probe on `to`'s cell (probe := to), or on the opposite lane
    // 4-adjacent to it outside every avenue record.
    bool arrival(CarPos& probe, const CarPos& to) const;
    // 0x5F4E70 (10,000-step cap). `to` is overwritten by the arrival probe.
    bool trace(const CarPos& from, CarPos& to, std::uint8_t kind, int a5, int a6,
               std::vector<CarRouteNode>& list);
    // 0x5F46C0 Route_scanForTurn(from, to, dx, dy, force).
    bool scan_for_turn(const CarPos& from, const CarPos& to, int dx, int dy, bool force) const;
    // 0x5F4CB0: true = the cell ends the tracer's ray (no road, or a corner
    // exit 16..19 the ray / wanted turn pair refuses).
    bool corner_exit_blocks(const CarPos& p, int dx, int dy, int want_x, int want_y) const;
    // 0x5F4DC0 Route_posInStreetBand: the river's rows in this block column,
    // +-1 where an avenue row abuts.
    bool in_river_band(const CarPos& p) const;
    // 0x5F26D0: the bridge waypoint on the nearest avenue column. False = none.
    bool bridge_waypoint(const CarPos& from, const CarPos& to, CarPos& out) const;

    bool in_avenue_col(int x) const;
    bool in_avenue_row(int y) const;

    // Which arm the last plan_segment took, and the last flood / trace stats
    // (tests, [tperf]).
    enum class Arm : std::uint8_t { None, SameCell, Bridge, BridgeMissing, Flood, Trace };
    Arm last_arm = Arm::None;
    int last_flood_passes = 0;    // 1, or 2 with the a6 retry
    bool last_flood_found = false;
    long long last_flood_pops = 0;
    int last_trace_steps = 0;
    bool last_trace_ok = false;
    CarPos last_waypoint;

    // The node list as cells from (from_col, from_row): each node walked along
    // its step axis to its coordinate, then the other axis (an unaligned node -
    // none from these planners - closes with a straight leg). The start cell is
    // the first entry.
    static void expand_cells(int from_col, int from_row, const std::vector<CarRouteNode>& list,
                             std::vector<std::pair<int, int>>& cells);

private:
    const Cell* street(int x, int y) const;   // the cell, or null out of the grid
    int fine_w() const { return static_cast<int>(g_.fine_width()); }
    int fine_h() const { return static_cast<int>(g_.fine_height()); }

    const CityGrid& g_;
    const RiverCourse& rc_;

    struct FloodEntry {
        int x = 0, y = 0;
        int parent = -1;
        std::int8_t dx = 0, dy = 0;
    };
    std::vector<FloodEntry> ring_;
    std::vector<std::uint8_t> seen_h_, seen_v_;   // 0..2 per cell and axis (0x5F7980)
};

// ---- the target resolve pieces both consumers share ------------------------

// 0x6161E0 LABEL_109 onward: the square parking spiral from (col, row), first
// step (dx, dy). Runs 1, 1, 2, 2, ...; at most 10,000 steps. A cell is taken
// when it is not the start, 5 <= x < 5W - 5, 5 <= y < 5H - 5, type 0, not
// claimed (+0x2C 0x80 / 0x40 / 0x20), its code is 0/8, 1/9, 2/A or 3/B with the
// vertex gate clear, and its partner lane is an unclaimed type-0 cell.
// last_col / last_row = the last spiral position (retail's a3 on a miss).
template <class Claimed>
bool parking_spiral(const CityGrid& grid, int col, int row, int dx, int dy,
                    const Claimed& claimed, int& out_col, int& out_row, int& last_col,
                    int& last_row) {
    auto street = [&](int c, int r) -> const Cell* {   // vt+0x20 == 0: a type-0 cell
        if (c < 0 || r < 0) return nullptr;
        const Cell* p = grid.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return (p && p->type == 0) ? p : nullptr;
    };
    const int max_x = static_cast<int>(grid.fine_width()) - 5;    // 5 * width - 5
    const int max_y = static_cast<int>(grid.fine_height()) - 5;
    int x = col, y = row, run = 1, step = 0;
    bool grow = false;
    for (int left = 10000; left > 0; --left) {
        x += dx;
        y += dy;
        last_col = x;
        last_row = y;
        bool found = false;
        if ((x != col || y != row) && x >= 5 && x < max_x && y >= 5 && y < max_y) {
            const Cell* c = street(x, y);
            if (c && !claimed(x, y) && !c->vertex_gate) {
                int px = x, py = y;
                bool lane = true;
                switch (c->shape) {
                    case 0: case 8: px = x + 1; break;
                    case 1: case 9: px = x - 1; break;
                    case 2: case 0xA: py = y + 1; break;
                    case 3: case 0xB: py = y - 1; break;
                    default: lane = false; break;
                }
                found = lane && street(px, py) != nullptr && !claimed(px, py);
            }
        }
        if (++step == run) {   // the turn: an x run -> y by its sign, a y run -> x against it
            step = 0;
            if (grow) ++run;
            if (dx != 0) {
                dy = dx <= 0 ? -1 : 1;
                dx = 0;
            } else {
                dx = dy <= 0 ? 1 : -1;
                dy = 0;
            }
            grow = !grow;
        }
        if (found) {
            out_col = x;
            out_row = y;
            return true;
        }
    }
    return false;
}

// 0x6161E0 LABEL_109's first step: the facing +0x4A (the recode's 16-facing car
// pose: 0 north, 4 east, 8 south, 12 west); another facing takes the car's
// cell code (0/8 south, 1/9 north, 2/A east, 3/B west); a code without a
// direction draws rand(0x2F5) & 1 for the axis, then rand(0x2F6) / rand(0x2F7)
// & 1 for the sign (0 -> -1).
void spiral_first_step(std::uint8_t facing, const Cell* car_cell, IRng& rng, int& dx, int& dy);

// 0x607B10 on a Pos6: rand(0x275) / rand(0x276) pick random subs; on a kerb
// bulb (code 20) rand(0x277) & 3 / rand(0x278) & 1 walk the four neighbours
// for a lane cell inside the 5-cell margin (road bit set) and step onto it;
// a lane code then sets the subs: 0/8 (72, 24), 1/9 (24, 72), 2/A (72, 72),
// 3/B (24, 24). A building cell keeps the random subs.
void lane_point_607b10(const CityGrid& grid, CarPos& p, IRng& rng);

// 0x618360's start heading when the route has no step node (L16-L80): the
// cell code 0/8 (0, 1) subX 72, 1/9 (0, -1) subX 24, 2/A (-1, 0) subY 72,
// 3/B (1, 0) subY 24; else the facing (n = 16): 0 (0, -1), n/4 (1, 0), n/2
// (0, 1), 3n/4 (-1, 0), another (0, 0), the subs pulled to 24 / 72.
void route_start_heading(const Cell* car_cell, std::uint8_t facing, CarPos& from, int& dx,
                         int& dy);

}  // namespace goc::core
