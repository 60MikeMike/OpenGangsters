// The System A pedestrian router (§3, "Pathfinding chain"). Retail anchors,
// all read:
//   0x564060  path_BuildRoute       (thunk 0x407068, 33 callers)
//   0x5642C0  path_RouteSegment     (thunk 0x408242, recursive)
//   0x5643A0  Path_FindRiverCrossing (thunk 0x405AD8) — the bridge column
//   0x563DB0  path_BuildCrossingLeg (thunk 0x4073F6) — the river band
//   0x564850  path_BuildPavementLeg (thunk 0x407D1F) — the crawler
//   0x565120  path_PushLeg          (thunk 0x4041E7) — the L dogleg
//   0x608140  the end snap          (thunk 0x4083F0) — M4: with 0x608090 /
//             0x608B00 / 0x609060, and the short hop's box test 0x60C3C0
//   0x606700  Pos6_isOnPavementOrRoad (thunk 0x402E23) — the step test
//   0x606540  walk_StreetSideOf / 0x606670 (river side, RiverCourse)
// The router emits Walk goals (dir +8/+9, Pos +0xA) onto a LIFO goal
// stack; here the goals are collected in the same push order and expanded
// to the movement system's cell chain. the goals carry the
// Pos6 sub bytes and the 0x607D90 lane roll (thunk 0x4063F7) on every corner
// candidate, because the roll is what keeps a walker on the pavement half of
// a lane cell: a lane cell is half pavement, half carriageway. Reductions,
// each named at its site: the crawler's rand % 2 (0x712500, call tag 6) and
// the lane roll's rand % 12 (call tag 0x14) are pure hashes of the caller's
// salt (no RNG draw — the v0.13.44 doctrine the street look follows); the
// 8 px corner cuts of 0x563670 are not ported; a route any part of which
// fails returns false and the caller keeps its own planner.
#pragma once

#include <cstdint>
#include <vector>

#include "core/map/city_grid.h"
#include "core/move/river_course.h"

namespace goc::core {

struct PedGoal {
    int x = 0, y = 0;     // +0xA / +0xC fine cell the leg ends on
    int dx = 0, dy = 0;   // +8 / +9 unit walk direction
    int sx = 48, sy = 48; // +0xE / +0xF sub bytes the leg ends on
    bool flag = false;    // +4 bit 0: 0x565120's a5 (M4: 1 on 0x564060's connector legs and
                          // 0x5642C0's same-cell leg; 0x562990 does not roll such a goal)
};

// A Pos6: fine cell + sub bytes.
struct PedPos {
    int x = 0, y = 0, sx = 48, sy = 48;
};

// One node of a walker's reversed chain (MovementSystem::State::path): cell
// (col bits 0-15, row bits 16-23) plus, on the node that ends a goal, the sub
// byte the walker stops on (bits 24-30 = sub + 1, 0 = none) and that byte's
// axis (bit 31: 0 x, 1 y). A plain row << 16 | col is a node with no stop, so
// BFS chains and pre-v57 saves read unchanged.
inline std::uint32_t ped_node(int col, int row, int sub = -1, int axis = 0) {
    return static_cast<std::uint32_t>(col & 0xFFFF) |
           (static_cast<std::uint32_t>(row & 0xFF) << 16) |
           (static_cast<std::uint32_t>((sub + 1) & 0x7F) << 24) |
           (static_cast<std::uint32_t>(axis & 1) << 31);
}
inline int ped_node_col(std::uint32_t n) { return static_cast<int>(n & 0xFFFFu); }
inline int ped_node_row(std::uint32_t n) { return static_cast<int>((n >> 16) & 0xFFu); }
inline int ped_node_sub(std::uint32_t n) { return static_cast<int>((n >> 24) & 0x7Fu) - 1; }
inline int ped_node_axis(std::uint32_t n) { return static_cast<int>(n >> 31); }

class PedRouter {
public:
    PedRouter(const CityGrid& g, const RiverCourse& rc, std::uint32_t salt)
        : g_(g), rc_(rc), salt_(salt) {}

    // 0x564060 between two type-0 cells, a6 = the flags word (0 = road-net
    // cells crossable too; 1 = pavement only — order flag bit 3 via
    // 0x568870). The goals in push order (the last pushed walks first).
    bool route(int fx, int fy, int tx, int ty, int a6);
    // The same with the real Pos6 ends (a walker's sub bytes, a door point). M4: an end off
    // its walkable quadrant is snapped by 0x608140 towards the other end, a near pair with a
    // clear box takes one leg (0x60C3C0), else the flag-1 connector legs and 0x5642C0.
    bool route(const PedPos& from, const PedPos& to, int a6);
    const std::vector<PedGoal>& goals() const { return goals_; }
    // The goals in WALK order, expanded to the visited cells (from after
    // the start to the end), packed row << 16 | col.
    std::vector<std::uint32_t> cells(int fx, int fy) const;
    // The goals in WALK order as chain nodes (ped_node): the same cells, the
    // node ending a goal carrying its stop sub, and a same-cell node where a
    // goal moves only inside the walker's cell. `lanes` false = no subs (the
    // cell-granular earlier chain, the diagnostic switch).
    std::vector<std::uint32_t> steps(const PedPos& from, bool lanes = true) const;

    // The primitives (public for the pins).
    bool crossable(int x, int y, int a6) const;   // 0x606700
    bool pavement(int x, int y) const;            // GetType 0 && +0x28 bit 0
    int side(int x, int y) const { return rc_.side(x, y); }
    bool pavement_leg(int fx, int fy, int tx, int ty, int a6);   // 0x564850
    bool pavement_leg(const PedPos& f, const PedPos& t, int a6);
    // 0x607D90 on the Pos6 `p` for a goal walking along x (or y): the goal's
    // own axis takes 18..29 when the near quadrant at p's other sub is
    // walkable (section-11 plane), else 66..77.
    void lane_roll(PedPos& p, bool along_x);
    // 0x607E80 (thunk 0x408274): a position on a pavement-bit cell whose
    // quadrant is not walkable takes the first walkable quadrant's 18..29
    // pair (42..53 when the cell has none). Other cells keep their bytes.
    void quad_align(PedPos& p);
    // 0x606450 on the Pos6.
    bool quad_walkable(const PedPos& p) const;
    // M4: 0x565120 from f to t, its goals in push order with +4 = flag, the axis
    // from the building / mixed-quadrant / block-kind rules.
    std::vector<PedGoal> leg(const PedPos& f, const PedPos& t, bool flag) const;
    // 0x608140 (thunk 0x4083F0): the end snap of p towards the other end o.
    void snap(PedPos& p, const PedPos& o);
    bool building(int x, int y) const;    // 0x6064C0: GetType 1..11
    bool lane_cell(int x, int y) const;   // 0x609060
    int block_kind(int x, int y) const;   // the block's +0x64 kind (CityGrid::block_zone)
    bool box_clear(const PedPos& a, const PedPos& b) const;   // 0x60C3C0
    bool find_bridge(int fx, int tx, int fy, int& mx, int& my) const;   // 0x5643A0

private:
    void push(const PedGoal& g) { goals_.push_back(g); }
    void push_leg(const PedPos& f, const PedPos& t, bool flag);   // 0x565120
    void snap_walk(PedPos& p, int dx, int dy);   // 0x608090 / 0x608140's lane walks
    void snap_ring(PedPos& p);                   // 0x608B00
    bool crossing_leg(const PedPos& f, const PedPos& t, int a6);  // 0x563DB0
    bool segment(const PedPos& f, const PedPos& t, int a6, int depth);   // 0x5642C0
    int roll2();    // the rand % 2 stand-in
    int roll12();   // the rand % 12 stand-in

    const CityGrid& g_;
    const RiverCourse& rc_;
    std::uint32_t salt_ = 0;
    std::uint32_t rolls_ = 0;
    std::uint32_t lane_rolls_ = 0;
    std::vector<PedGoal> goals_;
};

}  // namespace goc::core
