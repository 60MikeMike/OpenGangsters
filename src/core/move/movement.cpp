#include <cstdio>
#include "core/move/movement.h"

#include <algorithm>

#include "core/move/civilian_director.h"
#include "core/move/ped_router.h"
#include "core/move/traffic.h"
#include "core/move/walk_quads.h"

namespace goc::core {
namespace {

// Spec §5.4 ctor tables (city+0x94C / city+0x955), indexed (sx+1)*3 + (sy+1):
//   t8 : (-1,-1)->2 (-1,0)->1 (-1,+1)->0 (0,-1)->3 (0,0)->0 (0,+1)->7
//        (+1,-1)->4 (+1,0)->5 (+1,+1)->6
constexpr std::uint8_t kT8[9] = {2, 1, 0, 3, 0, 7, 4, 5, 6};
constexpr std::uint8_t kT8F[9] = {6, 5, 4, 7, 4, 3, 0, 1, 2};

inline int sign(int v) { return v < 0 ? -1 : (v > 0 ? 1 : 0); }

// The STOCK section-11 walk-quadrant plane: core/move/walk_quads.h
// (kStockQuadRows, shared with the generator's 0x609CF0 door test).

// Fence/wall street-furniture bank types:
// 5 = wall/railing sections, 28 = fence, 37 = wall variant of 5. These are
// the authored yard/park/compound fence lines (Scene1: 411 props; the yard
// probes show them hugging cell edges at sub 0/3 and 92 with gate gaps).
inline bool fence_prop(const CellProp& p) {
    return p.type_idx == 5 || p.type_idx == 28 || p.type_idx == 37;
}

// Which half of an edge a fence panel covers: nearest half by the panel's
// sub position along the edge (panel art spans ~48 px around its anchor);
// an anchor dead on 48 straddles both halves.
inline std::uint8_t half_bits(int s) {
    if (s == 48) return 0x3;
    return s < 48 ? 0x1 : 0x2;
}

}  // namespace

MovementSystem::MovementSystem() {
    std::copy(std::begin(kStockQuadRows), std::end(kStockQuadRows),
              quad_rows_.begin());
}

void MovementSystem::set_walk_quadrants(const std::uint8_t* table,
                                        std::size_t n) {
    if (table == nullptr || n != 376) return;   // u8[94][2][2] only
    for (std::size_t s = 0; s < quad_rows_.size(); ++s) {
        std::uint8_t m = 0;
        for (int q = 0; q < 4; ++q)
            if (table[4 * s + static_cast<std::size_t>(q)] != 0)
                m |= static_cast<std::uint8_t>(1u << q);
        quad_rows_[s] = m;
    }
    cache_valid_ = false;
}

// Pedestrian walkability — "Pedestrian walkability"
// (walk_IsQuadrantWalkable 0x606450): `GetType()==0 &&
// game[0x1220 + 4*shape + quadrant] != 0`. Type gate first: EVERY built cell
// (section-2 types 1..13 — Lot/Building/Business/Variant*/Base) blocks all
// routers (spec §1.1), including single-level shells; the old
// `levels.size() <= 1` proxy admitted those and pedestrians strolled through
// them. Within type 0 the cell-level reduction is:
//   attr bit0 (pavement — lanes, kerb bulbs, alleys, median refuges 0x0b) or
//   attr bit1 (road net — asphalt lanes, boulevard 54s: persons CROSS roads,
//   / the path_BuildCrossingLeg legs walk the roadway) or
//   a nonzero section-11 quadrant row (kerb art on attr-0 cells; also keeps
//   the church-seam alleys with the attr byte zeroed — 16_city_generation
//   §3.8 "fence suppression" — passable).
// This blocks exactly the ground/park family (shapes 56..63: park greens,
// FENCED YARDS, forecourts — attr 0, quadrant row zero; the original's
// wander/endpoint code never admits them) and the river family 68+ (attr 0
// or 0x10 water, row zero) — the old `shape < 68` rule admitted the ground
// family and pedestrians cut straight through park/yard fence lines.
// Validated across all 30 installed .dats (probe_quad_model.py): no type-0
// cell has a PARTIAL quadrant row without attr bits 0/1, so this cell-level
// reduction loses nothing vs quadrant granularity; Scene1: 2,506 cells
// blocked vs the old rule, 0 newly walkable. Bridges stay walkable (lane
// shapes with attr 3 inside the river band).
bool MovementSystem::cell_walkable(const Cell& c) const {
    if (c.type != 0) return false;
    if (legacy_walk_) return c.shape < 68;   // pre-v0.13.24 rule (tests)
    if ((c.attr & 0x03) != 0) return true;
    return c.shape < quad_rows_.size() && quad_rows_[c.shape] != 0;
}

std::uint8_t MovementSystem::facing_from_delta(int dx, int dy) {
    return kT8[(sign(dx) + 1) * 3 + (sign(dy) + 1)];
}
std::uint8_t MovementSystem::flip_from_delta(int dx, int dy) {
    return kT8F[(sign(dx) + 1) * 3 + (sign(dy) + 1)];
}

// t16[-16..+16] (the ctor @0x651E22..0x651F05, centred at city+0x969;
// Re-extracted from the instruction stream).
constexpr std::uint8_t kT16[33] = {2,  10, 9,  9,  8,  7,  7,  6,  6,  6,  5,
                                   5,  4,  3,  3,  2,  2,  2,  1,  1,  0,  15,
                                   15, 14, 14, 14, 13, 13, 12, 11, 11, 10, 10};

void MovementSystem::face_toward(int dx, int dy, int facings, std::uint8_t& facing,
                                 std::uint8_t& flip) {
    const auto iabs = [](int v) { return v < 0 ? -v : v; };
    if (facings == 8) {   // 0x5D7FA0 L23-41
        const int ay = iabs(dy);
        if (ay / 2 > iabs(dx)) dx = 0;
        const int ax = iabs(dx);
        if (ax / 2 > ay) dy = 0;
        facing = facing_from_delta(dx, dy);
        flip = flip_from_delta(dx, dy);
        return;
    }
    // 0x5D7FA0 L43-106: v9 = sign(dx) (0 at 0), v19 = dy >= 0 ? 1 : -1.
    const int v9 = dx > 0 ? 1 : (dx < 0 ? -1 : 0);
    const int v19 = dy >= 0 ? 1 : -1;
    const int ay = iabs(dy), ax = iabs(dx);
    int v13 = 0, v15 = 0;
    if (ay <= ax) {
        int v17;
        if (dy) {
            const int q = ax >> 2;
            if (3 * q <= ay) v17 = 0;
            else if (2 * q <= ay) v17 = v9;
            else if (q <= ay) v17 = 2 * v9;
            else v17 = 3 * v9;
        } else {
            v17 = 4 * v9;
        }
        v13 = v17 + 4 * v9;
    } else if (dx) {
        const int q = ay >> 2;
        if (3 * q <= ax) v15 = 4 * v9;
        else if (2 * q <= ax) v15 = 3 * v9;
        else if (q <= ax) v15 = 2 * v9;
        else v15 = v9;
    }
    const int idx = v19 * (v15 + v13 + 8);   // -16..+16
    facing = kT16[idx + 16];
    flip = static_cast<std::uint8_t>((facing + 8) & 0xF);
}

bool MovementSystem::walkable(int fine_col, int fine_row) const {
    if (cache_valid_) return walk_fast(fine_col, fine_row);
    if (!grid_) return false;
    if (fine_col < 0 || fine_row < 0 ||
        fine_col >= static_cast<int>(grid_->fine_width()) ||
        fine_row >= static_cast<int>(grid_->fine_height()))
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    return c != nullptr && cell_walkable(*c);
}

bool MovementSystem::reachable(int from_col, int from_row, int to_col,
                               int to_row) const {
    if (!cache_valid_) rebuild_walk_cache();
    if (!cache_valid_) return false;
    if (!walk_fast(from_col, from_row) || !walk_fast(to_col, to_row))
        return false;
    const std::size_t fi =
        static_cast<std::size_t>(from_row) * walk_w_ + from_col;
    const std::size_t ti = static_cast<std::size_t>(to_row) * walk_w_ + to_col;
    return comp_[fi] == comp_[ti];
}

// One pass per tick: flat walk bitmap + fence-edge bits + connected
// components under the SAME adjacency rule as find_path (4-connected, fenced
// edges pruned), so component equality is EXACT reachability and doomed
// searches never flood.
void MovementSystem::rebuild_walk_cache() const {
    if (!grid_) { cache_valid_ = false; return; }
    const int fw = static_cast<int>(grid_->fine_width());
    const int fh = static_cast<int>(grid_->fine_height());
    const std::size_t n = static_cast<std::size_t>(fw) * fh;
    walk_w_ = fw;
    walk_h_ = fh;
    river_ = RiverCourse::from_grid(*grid_);   // (block zones)
    walk_.assign(n, 0);
    fence_.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        const Cell& c = grid_->cells()[i];
        // cells() is row-major fine grid (index = row * fw + col).
        const std::size_t idx =
            static_cast<std::size_t>(c.fine_row) * fw + c.fine_col;
        walk_[idx] = cell_walkable(c) ? 1 : 0;
        // Fence half-edge bits from the cell's wall/fence props. Panels hug
        // edges in the <=12 / >=84 sub bands (probe_fence_yards.py: yard and
        // compound lines anchor at 0/3/92); panels deeper inside the cell are
        // parapets/median railings on cells whose far side is blocked anyway.
        std::uint8_t fb = 0;
        for (const CellProp& p : c.props) {
            if (!fence_prop(p)) continue;
            const int sx = p.sub_x, sy = p.sub_y;
            if (sx <= 12) fb |= static_cast<std::uint8_t>(half_bits(sy) << 0);
            if (sx >= 84) fb |= static_cast<std::uint8_t>(half_bits(sy) << 4);
            if (sy <= 12) fb |= static_cast<std::uint8_t>(half_bits(sx) << 2);
            if (sy >= 84) fb |= static_cast<std::uint8_t>(half_bits(sx) << 6);
        }
        fence_[idx] = fb;
    }
    comp_.assign(n, 0);
    bfs_queue_.clear();
    std::uint16_t next_comp = 0;
    static const int kDx[4] = {-1, 0, 0, 1};
    static const int kDy[4] = {0, -1, 1, 0};
    for (std::size_t seed = 0; seed < n; ++seed) {
        if (!walk_[seed] || comp_[seed] != 0) continue;
        ++next_comp;
        comp_[seed] = next_comp;
        bfs_queue_.clear();
        bfs_queue_.push_back(static_cast<std::uint32_t>(seed));
        for (std::size_t head = 0; head < bfs_queue_.size(); ++head) {
            const std::uint32_t cur = bfs_queue_[head];
            const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
            const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
            for (int i = 0; i < 4; ++i) {
                const int nc = cc + kDx[i], nr = cr + kDy[i];
                if (nc < 0 || nr < 0 || nc >= fw || nr >= fh) continue;
                const std::size_t ni = static_cast<std::size_t>(nr) * fw + nc;
                if (!walk_[ni] || comp_[ni] != 0) continue;
                if (edge_bits_raw(cc, cr, kDx[i], kDy[i]) == 3) continue;
                comp_[ni] = next_comp;
                bfs_queue_.push_back(static_cast<std::uint32_t>(ni));
            }
        }
    }
    cache_valid_ = true;
}

// Blocked-half bits for one axis crossing: this cell's near-edge nibble OR'd
// with the neighbor's opposing nibble (a fence line between two cells is
// authored on either side's prop list). bit0 = cross-sub < 48 half.
// Raw variant: fence_/walk_w_ must already be populated (rebuild internals).
std::uint8_t MovementSystem::edge_bits_raw(int col, int row, int dx,
                                           int dy) const {
    if (legacy_walk_) return 0;
    const std::uint8_t a = fence_at(col, row);
    const std::uint8_t b = fence_at(col + dx, row + dy);
    if (dx > 0) return static_cast<std::uint8_t>(((a >> 4) & 3) | (b & 3));
    if (dx < 0) return static_cast<std::uint8_t>((a & 3) | ((b >> 4) & 3));
    if (dy > 0) return static_cast<std::uint8_t>(((a >> 6) & 3) | ((b >> 2) & 3));
    if (dy < 0) return static_cast<std::uint8_t>(((a >> 2) & 3) | ((b >> 6) & 3));
    return 0;
}

std::uint8_t MovementSystem::edge_blocked_bits(int col, int row, int dx,
                                               int dy) const {
    if (legacy_walk_) return 0;
    if (!cache_valid_) {
        if (!grid_) return 0;
        rebuild_walk_cache();
        if (!cache_valid_) return 0;
    }
    return edge_bits_raw(col, row, dx, dy);
}

// ---- road-crossing interaction (USER-PED) ---------------------------------
// Retail adjudication (gangsters.exe, IDA): PEDESTRIANS STOP FOR CARS — the
// big-family Walk goal (ai_Person_GoalExecutor 0x5D2740 case 2) checks every
// 48-px quadrant-boundary crossing on road cells: stepping off the pavement
// half of a lane cell (shapes 0..3/8..0xB, cases @0x5D2D0E/@0x5D2DB5/
// @0x5D2E5D/@0x5D2EFF) or off a corner cell's walkable quadrant (shapes
// 4..7/0xC..0xF, @0x5D303F) runs the approach scan sub_5DC8C0 along the
// crossing axis; a hit pushes a 16-tick Stop goal (sub_565C30(0,16), person
// +100 bit0, stand anim @LABEL_121) and the step is NOT applied — the person
// holds at the kerb, then re-checks. The scan tests the per-direction
// vehicle-approach counters (cell+44 bits 8..23) that every driving
// small-family vehicle maintains over the next 5 cells of its waypoint path
// (9 near junction-gated cells): masks 0xF0F000/0x0F0F00 (vertical scans,
// keyed on the sub_x half) and 0x00FF00/0xFF0000 (horizontal, sub_y half) =
// "a vehicle will sweep my half of this cell soon". CARS NEVER BRAKE for
// big-family persons — the vehicle mover's braking (0x611300 lookahead claim
// tests + 0x617540 follow + 0x616F50 edge brake) keys exclusively on
// small-family claim nibbles, and the leader search (0x6145C0) accepts kinds
// 8/12/13 only. The recode port keeps the ped-side geometry exact but
// re-checks every heavy tick instead of per 16-tick stop (equivalent holds,
// releases sooner, and — carrying zero persistent state — replays exactly
// across save/load).

bool MovementSystem::ped_safe_at(int col, int row, int sub_x,
                                 int sub_y) const {
    if (!grid_) return true;
    if (col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col),
                              static_cast<std::uint32_t>(row));
    if (!TrafficSystem::drivable(c)) return true;   // vehicles cannot be here
    const std::uint8_t row_mask =
        c->shape < quad_rows_.size() ? quad_rows_[c->shape] : 0;
    const int q = 2 * (sub_x >= 48 ? 1 : 0) + (sub_y >= 48 ? 1 : 0);
    return (row_mask & (1u << q)) != 0;   // pavement quadrant of a road cell
}

bool MovementSystem::crossing_blocked(int col, int row, int sub_x, int sub_y,
                                      int ddx, int ddy, const State& s) const {
    if (!traffic_ || !grid_) return false;
    // The pedestrian's row/column half, constant along the scan (0x5DC8C0
    // keys the counter masks on the CROSS-axis sub): vertical scans check
    // the sub_x half's quadrant pair, horizontal scans the sub_y half's.
    const std::uint8_t half_mask =
        (ddy != 0) ? (sub_x >= 48 ? 0xC : 0x3) : (sub_y >= 48 ? 0xA : 0x5);
    int c = col, r = row;
    for (int i = 0; i <= 7; ++i) {   // own cell + up to 7 ahead (v4 < 7 loop)
        if (i > 0) {
            c += ddx;
            r += ddy;
        }
        // Scan ends at the walk destination (retail stops at the goal
        // target cell — a person may approach a car door / roadside dest).
        if (s.directed && c == s.dest_col && r == s.dest_row) return false;
        if (c < 0 || r < 0 || c >= static_cast<int>(grid_->fine_width()) ||
            r >= static_cast<int>(grid_->fine_height()))
            return false;
        const Cell* cell = grid_->at(static_cast<std::uint32_t>(c),
                                     static_cast<std::uint32_t>(r));
        if (!cell || cell->type != 0) return false;   // left the road grid
        if ((traffic_->sweep_at(c, r) & half_mask) != 0)
            return true;   // a vehicle sweeps this half soon: wait
        // Far kerb reached: the quadrant row marks our half walkable
        // (retail: the game+0x1220 row bytes end the scan).
        const std::uint8_t row_mask =
            cell->shape < quad_rows_.size() ? quad_rows_[cell->shape] : 0;
        if (i > 0 && (row_mask & half_mask) != 0) return false;
    }
    return false;
}

bool MovementSystem::car_step_blocked(int wx, int wy, int ddx, int ddy) const {
    return traffic_ != nullptr && traffic_->ped_blocks_car_at(wx, wy, ddx, ddy);
}

bool MovementSystem::stand_clear_of_traffic(int fine_col, int fine_row) const {
    if (!walkable(fine_col, fine_row)) return false;
    if (!grid_) return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fine_col),
                              static_cast<std::uint32_t>(fine_row));
    return !TrafficSystem::drivable(c);
}

MovementSystem::StepGate MovementSystem::substep_gate(
    int from_col, int from_row, int from_sx, int from_sy, int to_col,
    int to_row, int to_sx, int to_sy, int ddx, int ddy, const State& s,
    int& box_wx, int& box_wy) const {
    if (!crossing_checks_ || !traffic_) return StepGate::Clear;
    // Footprint backstop: never step inside an active vehicle's box. The
    // caller sidesteps around the body (StepGate::Box) — freezing here
    // deadlocked against the car-side hold (each waiting on the other).
    if (traffic_->box_blocked(to_col * 96 + to_sx, to_row * 96 + to_sy,
                              &box_wx, &box_wy))
        return StepGate::Box;
    // PED-MEDIAN-KERB: retail scans only for a step
    // inside one cell that crosses a quadrant line (0x5D2740 case 2,
    // 005D2740.txt:627-635), through the switch on the cell's shape byte
    // +0x6C whose scan arms are shapes 0..15 (:652-768). A step into another
    // cell (:769-795) re-reads +0x6C and runs no scan, so a man leaving a
    // median refuge (37 / 38) or crossing 54 never waits at the kerb.
    if (from_col != to_col || from_row != to_row || !grid_ || from_col < 0 || from_row < 0 ||
        from_col >= static_cast<int>(grid_->fine_width()) ||
        from_row >= static_cast<int>(grid_->fine_height()))
        return StepGate::Clear;
    if (const Cell* fc = grid_->at(static_cast<std::uint32_t>(from_col),
                                   static_cast<std::uint32_t>(from_row));
        !fc || fc->type != 0 || fc->shape > 15)
        return StepGate::Clear;
    // Kerb-wait: only on pavement -> roadway-half transitions (the retail
    // trigger is the walkable->non-walkable quadrant boundary; mid-road
    // halves re-gate only when the person is on a safe refuge — median,
    // kerb — so a committed crossing always finishes).
    if (!ped_safe_at(from_col, from_row, from_sx, from_sy))
        return StepGate::Clear;
    if (ped_safe_at(to_col, to_row, to_sx, to_sy)) return StepGate::Clear;
    return crossing_blocked(to_col, to_row, to_sx, to_sy, ddx, ddy, s)
               ? StepGate::Hold
               : StepGate::Clear;
}

const AnimFacingShape* MovementSystem::shape(const Entity& e) const {
    if (e.anim_id >= shapes_.size()) return nullptr;
    const auto& row = shapes_[e.anim_id];
    if (row.empty()) return nullptr;
    const std::size_t f = e.facing < row.size() ? e.facing : 0;
    return &row[f];
}

void MovementSystem::start_stand(Entity& e, State& s, IRng& rng) const {
    s.mode = Mode::Stand;
    s.idle_ticks = 60 + static_cast<int>(rng.next_u32() % 240u);
    // Never LOITER on the carriageway (USER-PED): retail civilians wander
    // building-to-building and only ever CROSS roads;
    // idling minutes mid-asphalt walled off junctions against the car-side
    // hold. A walker whose leg ends on a driving half moves straight on.
    if (crossing_checks_ && traffic_ &&
        !ped_safe_at(e.fine_col, e.fine_row, e.sub_x, e.sub_y))
        s.idle_ticks = 1;
    e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
    e.frame = 0;
    s.frame_accum = 0;
}

void MovementSystem::start_walk(Entity& e, State& s, int dx, int dy) const {
    s.mode = Mode::Walk;
    s.dx = dx;
    s.dy = dy;
    s.target_col = static_cast<std::uint16_t>(e.fine_col + dx);
    s.target_row = static_cast<std::uint16_t>(e.fine_row + dy);
    // (I7): the Walk goal's speed byte +0x10 — 0 Walk / 1 Run
    // (0x5D7110 goal 2: action := goal.speed) — from the order's run bit.
    const std::uint8_t walk = walk_action(e, s);
    const std::uint8_t new_facing = facing_from_delta(dx, dy);
    // Frame resets on action/animId/facing change (spec §5.3); a continuing
    // straight leg keeps the cycle running.
    const bool continuing = (e.action == walk && e.facing == new_facing);
    e.action = walk;
    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
    e.facing = new_facing;
    if (!continuing) {
        e.frame = 0;
        s.frame_accum = 0;
    }
}

std::uint8_t MovementSystem::walk_action(const Entity& e, const State& s) {
    if (fleeing(e, s)) return static_cast<std::uint8_t>(data::PersonAction::Flee);
    return static_cast<std::uint8_t>((s.directed && s.run) || s.zone_run
                                         ? data::PersonAction::Run
                                         : data::PersonAction::Walk);
}

MovementSystem::State* MovementSystem::state_for(std::size_t entity_index) {
    if (entity_index >= agent_of_.size()) return nullptr;
    const std::int32_t i = agent_of_[entity_index];
    return i < 0 ? nullptr : &states_[static_cast<std::size_t>(i)];
}
const MovementSystem::State* MovementSystem::state_for(std::size_t entity_index) const {
    if (entity_index >= agent_of_.size()) return nullptr;
    const std::int32_t i = agent_of_[entity_index];
    return i < 0 ? nullptr : &states_[static_cast<std::size_t>(i)];
}

void MovementSystem::ensure_agent(std::size_t entity_index) {
    if (entity_index < agent_of_.size() && agent_of_[entity_index] >= 0) return;
    if (entity_index >= agent_of_.size()) agent_of_.resize(entity_index + 1, -1);
    State s;
    s.entity_index = static_cast<std::uint32_t>(entity_index);
    s.mode = Mode::Stand;
    s.idle_ticks = 1 << 30;   // controlled agents wait for their controller
    agent_of_[entity_index] = static_cast<std::int32_t>(states_.size());
    states_.push_back(s);
}

void MovementSystem::reset_agent(std::size_t entity_index) {
    State* s = state_for(entity_index);
    if (!s) return;
    State fresh;
    fresh.entity_index = static_cast<std::uint32_t>(entity_index);
    fresh.mode = Mode::Stand;
    fresh.idle_ticks = 1 << 30;   // as ensure_agent: he waits for a controller
    *s = std::move(fresh);
}

// 0x609170, a position's sub bytes carried into its
// cell when one is outside 0..95 (the byte compared unsigned, added signed).
namespace {
void carry_sub(int& col, int& row, std::int8_t& sx, std::int8_t& sy) {
    if (static_cast<std::uint8_t>(sx) >= 0x60) {
        const int v = 96 * (col + 200) + sx;
        col = v / 96 - 200;
        sx = static_cast<std::int8_t>(v % 96);
    }
    if (static_cast<std::uint8_t>(sy) >= 0x60) {
        const int v = 96 * (row + 200) + sy;
        row = v / 96 - 200;
        sy = static_cast<std::int8_t>(v % 96);
    }
}
inline std::int8_t sub_add(std::int8_t s, int d) {   // a byte add, as retail's
    return static_cast<std::int8_t>(static_cast<std::uint8_t>(static_cast<std::uint8_t>(s) + d));
}
}  // namespace

// 0x60BE90 (060/0060BE90.txt): rand(0x27D) & 1 plus twice the caller's
// argument is the side; rand(0x27C) picks +0x14; rand(0x27E) % (2 * side) is
// where on the square the ring starts, and the sub bytes move 16 per unit there.
void MovementSystem::spot_ring_seed(SpotRing& r, int col, int row, int sub_x, int sub_y, int a3,
                                    IRng& rng) {
    const int v4 = static_cast<int>(rng.next_u32() & 1u) + 2 * a3;
    r.col = col;
    r.row = row;
    r.sx = static_cast<std::int8_t>(sub_x);
    r.sy = static_cast<std::int8_t>(sub_y);
    r.count = 0;
    r.side = 0;
    r.axis = 0;
    r.dir = (rng.next_u32() & 1u) == 0 ? 1 : -1;
    if (v4 == 0) return;
    r.side = v4;
    const int roll = static_cast<int>(rng.next_u32() % static_cast<std::uint32_t>(2 * v4));
    r.count = roll;
    int dx = 0, dy = 0;
    if (v4 & 1) {
        if (v4 > roll) {
            r.axis = 1;
            dx = (v4 >> 1) - roll;
            dy = -(v4 >> 1);
        } else {
            r.count = roll - v4;
            r.axis = 0;
            dx = -((v4 + 1) >> 1);
            dy = (roll - v4) - (v4 >> 1);
        }
    } else if (v4 > roll) {
        r.axis = 1;
        dx = roll - (v4 >> 1);
        dy = v4 >> 1;
    } else {
        r.count = roll - v4;
        r.axis = 0;
        dx = v4 >> 1;
        dy = (v4 >> 1) - (roll - v4);
    }
    r.sx = sub_add(static_cast<std::int8_t>(sub_x), 16 * dx);
    r.sy = sub_add(static_cast<std::int8_t>(sub_y), 16 * dy);
}

bool MovementSystem::building_cell(int col, int row) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()))
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    return c && c->type >= 1 && c->type <= 11;
}

// 0x609AC0 (060/00609AC0.txt).
bool MovementSystem::street_quadrant(int col, int row, int sub_x, int sub_y) const {
    if (!grid_ || col < 0 || row < 0 || col >= static_cast<int>(grid_->fine_width()) ||
        row >= static_cast<int>(grid_->fine_height()) || sub_x < 0 || sub_y < 0 || sub_x > 95 ||
        sub_y > 95)
        return false;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
    if (!c || c->type != 0 || c->shape >= quad_rows_.size()) return false;
    return ((quad_rows_[c->shape] >> (2 * (sub_x / 48) + sub_y / 48)) & 1u) != 0;
}

// 0x60BAB0 (060/0060BAB0.txt).
void MovementSystem::spot_ring_next(SpotRing& r, IRng& rng, int& col, int& row, int& sub_x,
                                    int& sub_y, RingPoint* ring_point) const {
    const auto cell_at = [&](int c, int w) -> const Cell* {   // 0x664D50
        if (!grid_ || c < 0 || w < 0 || c >= static_cast<int>(grid_->fine_width()) ||
            w >= static_cast<int>(grid_->fine_height()))
            return nullptr;
        return grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(w));
    };
    // A street cell whose quadrant under the sub bytes is walkable (game+0x1220).
    const auto quad_ok = [&](int c, int w, int sx, int sy) {
        const Cell* cell = cell_at(c, w);
        if (!cell || cell->type != 0 || cell->shape >= quad_rows_.size()) return false;
        return ((quad_rows_[cell->shape] >> (2 * (sx / 48) + sy / 48)) & 1u) != 0;
    };
    // A street cell of shape <= 0x36 with attr bit 0.
    const auto lane_ok = [&](int c, int w) {
        const Cell* cell = cell_at(c, w);
        return cell && cell->type == 0 && cell->shape <= 0x36 && (cell->attr & 1u) != 0;
    };
    const auto out = [&](int c, int w, std::int8_t sx, std::int8_t sy) {
        col = c;
        row = w;
        sub_x = sx;
        sub_y = sy;
        if (ring_point) *ring_point = RingPoint{r.col, r.row, r.sx, r.sy};
    };
    if (!grid_) return out(r.col, r.row, r.sx, r.sy);
    int n = 0;   // ebp: the try counter and the step counter at once
    for (;;) {
        if (n >= 256) return out(r.col, r.row, r.sx, r.sy);
        ++n;
        if (r.axis)
            r.sx = sub_add(r.sx, (r.side & 1) ? -16 : 16);
        else
            r.sy = sub_add(r.sy, (r.side & 1) ? 16 : -16);
        carry_sub(r.col, r.row, r.sx, r.sy);
        if (++n >= r.side) {
            n = 0;
            r.axis = r.axis == 0 ? 1 : 0;
            if (r.axis) ++r.side;
        }
        if (!quad_ok(r.col, r.row, r.sx, r.sy) || !lane_ok(r.col, r.row)) continue;
        // rand(0x27A) % 8 - 4 and rand(0x27B) % 8 - 4, kept when the jittered
        // cell is a lane cell too.
        int jc = r.col, jr = r.row;
        std::int8_t jx = sub_add(r.sx, static_cast<int>(rng.next_u32() & 7u) - 4);
        std::int8_t jy = sub_add(r.sy, static_cast<int>(rng.next_u32() & 7u) - 4);
        carry_sub(jc, jr, jx, jy);
        if (quad_ok(r.col, r.row, r.sx, r.sy) && lane_ok(jc, jr)) return out(jc, jr, jx, jy);
        return out(r.col, r.row, r.sx, r.sy);
    }
}

void MovementSystem::set_pinned(std::size_t entity_index, bool pinned) {
    // S24: a fighter who came out of a building since the last bind has no agent yet, and
    // the pin was dropped with nowhere to land (close_combat_load_pins_and_checks_the_records:
    // both men unpinned for the whole fight once 113cc6df retired the spawn whose rebind had
    // given them one). Pinning makes his agent first.
    if (pinned && !state_for(entity_index)) ensure_agent(entity_index);
    if (State* s = state_for(entity_index)) s->pinned = pinned;
}

bool MovementSystem::pinned(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->pinned;
}

// The two ends of a hold. Every release path of the order system
// (and World's prisoner release) calls set_controlled(false), which made the
// released man uncontrolled whatever he had been: a civilian, who is the
// director's (controlled, walking only its errands), joined the ambient
// wander for good. The hold remembers the state under it and the release
// gives it back. An owner's set_controlled(true) on a held man (a rebind of
// his own system) moves the remembered state, not the hold.
void MovementSystem::set_controlled(std::size_t entity_index, bool controlled) {
    State* s = state_for(entity_index);
    if (!s) return;
    if (controlled) {
        if (s->hold_restore != 0) s->hold_restore = 2;
        s->controlled = true;
        return;
    }
    s->controlled = s->hold_restore == 2;
    s->hold_restore = 0;
}

void MovementSystem::hold(std::size_t entity_index) {
    State* s = state_for(entity_index);
    if (!s) return;
    if (s->hold_restore == 0) s->hold_restore = s->controlled ? 2 : 1;
    s->controlled = true;
}

void MovementSystem::set_private_stream(std::size_t entity_index, bool on) {
    if (State* s = state_for(entity_index)) s->private_stream = on;
}

namespace {
inline std::uint32_t pack_cell(int col, int row) {
    return (static_cast<std::uint32_t>(row) << 16) |
           static_cast<std::uint32_t>(col & 0xFFFF);
}
}  // namespace

// Uniform FIFO flood over walkable cells (the recovered planners are BFS-class:
// System B; no costs/heuristics). 4-connected: BOTH
// recovered pedestrian planners emit only axis-aligned legs — System A pushes
// L-dogleg Walk goals with dir (sx,0) then (0,sy) (path_PushLeg), and
// System B floods straight x/y rays. The old 8-connected flood produced
// mostly-diagonal legs, and a diagonal leg moves 2 px on BOTH axes per tick
// (spec §5.2 math) = 2.83 px/tick euclidean — walkers visibly ~40% faster
// than the spec's 2 px/tick walk ("run speed" at 1X). Axis legs restore the
// cadence of one 96-px cell per 48 ticks (validation #6).
// Returns the cell chain from AFTER src to dest (empty when unreachable or
// already there). Flat epoch-stamped workspace: 2,000 concurrent civilians
// replan routinely, so per-search allocation/hashing is the hot path.
std::vector<std::uint32_t> MovementSystem::find_path(int src_col, int src_row,
                                                     int dest_col, int dest_row) const {
    std::vector<std::uint32_t> out;
    if (!grid_) return out;
    if (src_col == dest_col && src_row == dest_row) return out;
    if (!walkable(dest_col, dest_row)) return out;
    // O(1) reachability gate: different walk components can never connect —
    // without this, every unreachable destination flooded the whole map.
    if (cache_valid_ && walk_fast(src_col, src_row)) {
        const std::size_t si =
            static_cast<std::size_t>(src_row) * walk_w_ + src_col;
        const std::size_t di =
            static_cast<std::size_t>(dest_row) * walk_w_ + dest_col;
        if (comp_[si] != comp_[di]) return out;
    }
    const int fw = static_cast<int>(grid_->fine_width());
    const int fh = static_cast<int>(grid_->fine_height());
    const std::size_t n_cells = static_cast<std::size_t>(fw) * fh;
    if (bfs_seen_.size() != n_cells) {
        bfs_seen_.assign(n_cells, 0);
        bfs_parent_.assign(n_cells, 0);
        bfs_epoch_ = 0;
    }
    ++bfs_epoch_;
    if (bfs_epoch_ == 0) {   // stamp wrap: reset
        bfs_seen_.assign(n_cells, 0);
        bfs_epoch_ = 1;
    }
    bfs_queue_.clear();

    static const int kDx[4] = {-1, 0, 0, 1};
    static const int kDy[4] = {0, -1, 1, 0};
    const auto idx_of = [&](int c, int r) {
        return static_cast<std::size_t>(r) * fw + c;
    };
    const std::size_t src = idx_of(src_col, src_row);
    const std::size_t dst = idx_of(dest_col, dest_row);
    bfs_seen_[src] = bfs_epoch_;
    bfs_parent_[src] = static_cast<std::uint32_t>(src);
    bfs_queue_.push_back(static_cast<std::uint32_t>(src));
    bool found = false;
    for (std::size_t head = 0; head < bfs_queue_.size(); ++head) {
        const std::uint32_t cur = bfs_queue_[head];
        if (cur == dst) { found = true; break; }
        const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
        const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
        for (int i = 0; i < 4; ++i) {
            const int nc = cc + kDx[i], nr = cr + kDy[i];
            if (nc < 0 || nr < 0 || nc >= fw || nr >= fh) continue;
            const std::size_t ni = idx_of(nc, nr);
            if (bfs_seen_[ni] == bfs_epoch_) continue;
            if (!walkable(nc, nr)) { bfs_seen_[ni] = bfs_epoch_; continue; }
            // A fully fenced edge is impassable, but the CELL may still be
            // reached around the fence line: skip WITHOUT stamping seen.
            if (cache_valid_ && edge_bits_raw(cc, cr, kDx[i], kDy[i]) == 3)
                continue;
            bfs_seen_[ni] = bfs_epoch_;
            bfs_parent_[ni] = cur;
            bfs_queue_.push_back(static_cast<std::uint32_t>(ni));
        }
    }
    if (!found && (bfs_seen_[dst] != bfs_epoch_)) return out;
    // Walk back dst -> src; store reversed (back() = next step).
    std::size_t cur = dst;
    while (cur != src) {
        const int cc = static_cast<int>(cur % static_cast<std::uint32_t>(fw));
        const int cr = static_cast<int>(cur / static_cast<std::uint32_t>(fw));
        out.push_back(pack_cell(cc, cr));
        cur = bfs_parent_[cur];
    }
    return out;
}

// The System A route between two walkable cells (a6 = 0, the
// flags word every person-side 0x407068 caller but the order compiler
// 0x568870 passes — the civilian brain 0x5D2740 L2371 included), checked
// against the recode's walk model cell by cell (walkable, no fully fenced
// edge — the section-11 quadrants / fence props are the recode's, so a
// leg retail's quadrant walker would take may be refused here).
std::vector<std::uint32_t> MovementSystem::ped_path(const Entity& e, const State& s,
                                                    std::uint32_t salt) const {
    std::vector<std::uint32_t> out;
    const int src_col = e.fine_col, src_row = e.fine_row;
    const int dest_col = s.dest_col, dest_row = s.dest_row;
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) return out;
    if (src_col == dest_col && src_row == dest_row) return out;
    if (!walkable(src_col, src_row) || !walkable(dest_col, dest_row)) return out;
    if (!cache_valid_) rebuild_walk_cache();
    PedRouter r(*grid_, river_, salt);
    const PedPos from{src_col, src_row, e.sub_x, e.sub_y};
    PedPos to{dest_col, dest_row, 48, 48};
    // REDUCTION: an order's own Pos6 is not carried; its walk ends on the
    // cell centre, as the Pos6 ctor 0x606340 leaves it.
    if (s.dest_sx >= 0 && s.dest_sy >= 0) {
        to.sx = s.dest_sx;
        to.sy = s.dest_sy;
    }
    if (!r.route(from, to, 0)) return out;
    std::vector<std::uint32_t> chain = r.steps(from, ped_lanes_);
    if (chain.empty()) return out;
    int pc = src_col, pr = src_row;
    for (const std::uint32_t k : chain) {
        const int c = ped_node_col(k), rr = ped_node_row(k);
        if (c == pc && rr == pr) continue;   // a move inside the cell
        if (!walkable(c, rr)) return out;
        if (cache_valid_ && edge_bits_raw(pc, pr, c - pc, rr - pr) == 3) return out;
        pc = c;
        pr = rr;
    }
    if (pc != dest_col || pr != dest_row) return out;
    out.assign(chain.rbegin(), chain.rend());   // back() = the next step
    return out;
}

bool MovementSystem::order_goto(std::size_t entity_index, int dest_col, int dest_row) {
    State* s = state_for(entity_index);
    if (!s) return false;
    Entity* e = nullptr;   // resolved in tick; path from the CURRENT position
    (void)e;
    s->directed = true;
    s->done = false;
    s->arrived = false;
    s->dest_col = static_cast<std::uint16_t>(dest_col);
    s->dest_row = static_cast<std::uint16_t>(dest_row);
    s->path.clear();       // (re)planned on the next directed step
    s->repath = 0;
    s->run = false;        // Each order carries its own run bit
    s->zone_run = false;   // Fresh Walk goals carry speed 0
    s->leg_stop = 0;
    s->dest_sx = s->dest_sy = -1;
    s->lane_x = s->lane_y = -1;
    s->lane.clear();   // LANE-CHAIN: set_lane after the walk is issued
    s->lane_at = 0;
    s->lane_stop_x = s->lane_stop_y = -1;
    // ORDER-GOTO-STEP: the new walk starts from where he stands. Every retail walk
    // install puts its goals at the head of the order's goal list (0x407FD1 = 0x5631B0 empties
    // the list first, or 0x405461 = 0x563080 / 0x40124E = 0x565C30 push on top; the tail append
    // 0x563120 has one caller, 0x569660's list copy), and the step is the head goal's own
    // (0x5D2740 case 2, L605-L610: the stride along the goal's sign bytes from his position).
    // The recode kept a Walk-mode agent on the leg in hand to its cell's centre band before
    // it planned, so every re-issued walk finished the old step first. He now stands between
    // legs (as a directed walker does after each leg) and plans on his next update.
    if (s->mode == Mode::Walk) s->mode = Mode::Stand;
    if (s->mode == Mode::Stand) s->idle_ticks = 0;   // step immediately
    return true;
}

// LANE-CHAIN: 0x565120 (056/00565120.txt) with start and end on one cell, not in a
// building (0x4080C6 false: the L13 test). The goals are pushed at the list head, the
// full-destination goal first, so the second runs first: |dy| <= |dx| runs y (to the
// start's x) then x, else x (to the start's y) then y. An axis with no distance pushes none.
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_route(int ax, int ay, int bx,
                                                                 int by) {
    const int dx = bx - ax, dy = by - ay;
    const auto sgn = [](int v) {
        return static_cast<std::int8_t>(v > 0 ? 1 : (v < 0 ? -1 : 0));
    };
    std::vector<LaneGoal> out;
    LaneGoal gx, gy;
    if (std::abs(dy) <= std::abs(dx)) {
        gy.sx = static_cast<std::int8_t>(ax);
        gy.sy = static_cast<std::int8_t>(by);
        gy.gy = sgn(dy);
        gx.sx = static_cast<std::int8_t>(bx);
        gx.sy = static_cast<std::int8_t>(by);
        gx.gx = sgn(dx);
        if (dy != 0) out.push_back(gy);
        if (dx != 0) out.push_back(gx);
    } else {
        gx.sx = static_cast<std::int8_t>(bx);
        gx.sy = static_cast<std::int8_t>(ay);
        gx.gx = sgn(dx);
        gy.sx = static_cast<std::int8_t>(bx);
        gy.sy = static_cast<std::int8_t>(by);
        gy.gy = sgn(dy);
        if (dx != 0) out.push_back(gx);
        if (dy != 0) out.push_back(gy);
    }
    return out;
}

void MovementSystem::set_lane(std::size_t entity_index, const std::vector<LaneGoal>& goals) {
    if (State* s = state_for(entity_index)) {
        s->lane = goals;
        s->lane_at = 0;
        s->lane_stop_x = s->lane_stop_y = -1;
    }
}

std::vector<MovementSystem::LaneGoal> MovementSystem::lane_of(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->lane : std::vector<LaneGoal>{};
}

namespace {
// W4: a lane holds goals across cells (MovementSystem::lane_far).
bool far_lane(const std::vector<MovementSystem::LaneGoal>& lane) {
    for (const MovementSystem::LaneGoal& g : lane)
        if (g.dc != 0 || g.dr != 0 || g.pass) return true;
    return false;
}
}  // namespace

// W4 (.1): 0x564060 from one street Pos6 to another, as goals in walk order: the same
// cell -> 0x565120; the same bank -> 0x563DB0 (0x564850's crawler, whose goals carry +4 = 0);
// across the river -> 0x5643A0's bridge point and two halves. PedRouter is that port,
// with its reductions: the crawler's and the lane roll's rand draws are hashes of the salt. M4
// An end off its walkable quadrant is snapped by 0x608140 towards the other end,
// a near pair with a clear box (0x60C3C0) takes one 0x565120, and the connector legs come back
// flagged (+4 bit 0 = WorldGoal::flag), as 0x565F00 / 0x562990 read them.
bool MovementSystem::route_goals(std::size_t entity_index, int fc, int fr, int fsx, int fsy,
                                 int tc, int tr, int tsx, int tsy, std::uint8_t repath,
                                 std::vector<WorldGoal>& out) const {
    out.clear();
    if (!grid_ || legacy_walk_ || grid_->fine_height() > 256) return false;
    if (!cache_valid_) rebuild_walk_cache();
    const std::uint32_t salt =
        (seed_store_ ? seed_store_->seed_index(entity_index)
                     : static_cast<std::uint32_t>(entity_index)) *
            2654435761u ^
        repath;
    PedRouter r(*grid_, river_, salt);
    if (!r.route(PedPos{fc, fr, fsx, fsy}, PedPos{tc, tr, tsx, tsy}, 0)) return false;
    for (auto it = r.goals().rbegin(); it != r.goals().rend(); ++it)
        out.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, it->flag});
    return !out.empty();
}

// W4 (.1): 0x747F90 -> 0x565F00 for a post man off the squad's first goal's cell. The
// prefix 0x565E40 pushes is 0x564060(his Pos6, that goal's Pos6, its speed, 0): across cells
// that is 0x5642C0's route (route_goals); 0x562990 rolls its unflagged goals and the squad's
// goals after them (lane_chain), 0x565F00 re-makes the flagged connector legs by 0x565120 from
// the point before them (M4, PedRouter::leg in world px), and 0x563670 merges and cuts the lot.
// The mover walks a goal per cell: a goal along one axis through several cells is cut into pass
// goals (the cells crossed) and the goal's end in the last cell.
bool MovementSystem::lane_far(std::size_t entity_index, int col, int row, int sx, int sy,
                              const std::vector<WorldGoal>& squad, IRng& rng,
                              std::vector<LaneGoal>& out) const {
    out.clear();
    if (squad.empty()) return false;
    const WorldGoal& f = squad.front();
    std::vector<WorldGoal> l;
    if (!route_goals(entity_index, col, row, sx, sy, f.x / 96, f.y / 96, f.x % 96, f.y % 96, 0,
                     l))
        return false;
    l.insert(l.end(), squad.begin(), squad.end());
    const int mx = col * 96 + sx, my = row * 96 + sy;
    const auto quad = [this](int x, int y) {
        return x >= 0 && y >= 0 && street_quadrant(x / 96, y / 96, x % 96, y % 96);
    };
    // M4 (0x565F00): 0x565120(the point before, the goal's end, its speed, 1) in world px.
    const PedRouter legs(*grid_, river_, 0u);
    const auto leg = [&legs](int px, int py, int x, int y) {
        std::vector<WorldGoal> s;
        if (px < 0 || py < 0 || x < 0 || y < 0) return s;
        const PedPos from{px / 96, py / 96, px % 96, py % 96};
        const PedPos to{x / 96, y / 96, x % 96, y % 96};
        const std::vector<PedGoal> p = legs.leg(from, to, true);
        for (auto it = p.rbegin(); it != p.rend(); ++it)
            s.push_back({it->x * 96 + it->sx, it->y * 96 + it->sy, it->dx, it->dy, false, true});
        return s;
    };
    const std::vector<WorldGoal> k = lane_chain(mx, my, std::move(l), rng, quad, leg);
    const auto sgn = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    int ccol = col, crow = row;
    for (const WorldGoal& g : k) {
        const int ecol = g.x / 96, erow = g.y / 96;
        LaneGoal p;
        p.sx = static_cast<std::int8_t>(g.x % 96);
        p.sy = static_cast<std::int8_t>(g.y % 96);
        p.gx = static_cast<std::int8_t>(g.gx);
        p.gy = static_cast<std::int8_t>(g.gy);
        p.pass = true;
        while (g.gy == 0 && std::abs(ecol - ccol) > 1) {
            p.dc = static_cast<std::int8_t>(sgn(ecol - ccol));
            p.dr = 0;
            out.push_back(p);
            ccol += p.dc;
        }
        while (g.gx == 0 && std::abs(erow - crow) > 1) {
            p.dc = 0;
            p.dr = static_cast<std::int8_t>(sgn(erow - crow));
            out.push_back(p);
            crow += p.dr;
        }
        p.pass = false;
        p.cut = g.cut;
        p.dc = static_cast<std::int8_t>(std::clamp(ecol - ccol, -1, 1));
        p.dr = static_cast<std::int8_t>(std::clamp(erow - crow, -1, 1));
        out.push_back(p);
        ccol = ecol;
        crow = erow;
    }
    return !out.empty();
}

void MovementSystem::set_dest_sub(std::size_t entity_index, int sub_x, int sub_y) {
    if (State* s = state_for(entity_index)) {
        s->dest_sx = static_cast<std::int8_t>(sub_x);
        s->dest_sy = static_cast<std::int8_t>(sub_y);
    }
}

void MovementSystem::set_run(std::size_t entity_index, bool run) {
    if (State* s = state_for(entity_index)) s->run = run;
}
bool MovementSystem::running(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->run;
}
std::uint8_t MovementSystem::zone_of_agent(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->zone : 0xFF;
}
bool MovementSystem::zone_running(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->zone_run;
}

bool MovementSystem::goto_done(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? s->done : true;   // no agent = nothing will ever move: done
}
bool MovementSystem::goto_arrived(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s ? (s->done && s->arrived) : false;
}
std::uint8_t MovementSystem::plan_source(std::size_t entity_index) const {
    const State* st = state_for(entity_index);
    return st ? st->plan_src : 0;
}
MovementSystem::WalkProbe MovementSystem::walk_probe(std::size_t entity_index) const {
    WalkProbe p;
    const State* s = state_for(entity_index);
    if (!s) return p;
    p.has_agent = true;
    p.walking = s->mode == Mode::Walk;
    p.directed = s->directed;
    p.done = s->done;
    p.arrived = s->arrived;
    p.controlled = s->controlled;
    p.stop_bit = s->stop_bit;
    p.held = s->held_now;
    p.zone = s->zone;
    p.plan_src = s->plan_src;
    p.dest_col = s->dest_col;
    p.dest_row = s->dest_row;
    p.path_len = static_cast<std::uint32_t>(s->path.size());
    p.idle_ticks = s->idle_ticks;
    p.plan_wait = s->plan_wait;
    p.drift_replans = s->drift_replans;
    return p;
}
bool MovementSystem::goto_active(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s && s->directed && !s->done;
}
void MovementSystem::cancel_goto(std::size_t entity_index) {
    if (State* s = state_for(entity_index)) {
        s->directed = false;
        s->done = false;
        s->arrived = false;
        s->lane.clear();   // LANE-CHAIN: the goals go with the walk
        s->lane_at = 0;
        s->lane_stop_x = s->lane_stop_y = -1;
    }
}

void MovementSystem::halt_walk(Entity& e, std::size_t entity_index, IRng& rng) {
    State* s = state_for(entity_index);
    if (s == nullptr || s->directed || s->mode != Mode::Walk) return;
    // A corpse keeps his death pose (tick never moves him again anyway).
    if (!e.alive) return;
    start_stand(e, *s, s->private_stream ? static_cast<IRng&>(press_rng_) : rng);
}

bool MovementSystem::crossing_held(std::size_t entity_index) const {
    const State* s = state_for(entity_index);
    return s != nullptr && s->held_now;
}

bool MovementSystem::walk_dir(std::size_t entity_index, int& dx, int& dy) const {
    const State* s = state_for(entity_index);
    if (s == nullptr || s->mode != Mode::Walk) return false;
    dx = s->dx;
    dy = s->dy;
    return true;
}

// Consume the BFS path cell-by-cell; (re)plan when empty or desynced.
// S39: 0x564060's door scan (0x6071E0, then the master 0x5C4610 and the scan again) finds a
// door for a start inside a building at (fc, fr). The scan's own draws only order the sides,
// so whether one is found reads the sides without them (CivilianDirector::has_door).
bool MovementSystem::door_start(int fc, int fr) const {
    if (!door_finder_ || !grid_ || walkable(fc, fr)) return false;
    if (door_finder_->has_door(fc, fr, *this)) return true;
    const Cell* c = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    return c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
           door_finder_->has_door(c->master_col, c->master_row, *this);
}

// LANE-CHAIN: the next lane goal, each a leg on its sign bytes (both set: a diagonal), ending on
// its bytes (0x5D2740's Walk goal clamps each axis onto them, L619-L627) in the cell it names
// (W4: dc / dr from his cell; a pass goal ends at the centre band); the last one ends the walk.
void MovementSystem::run_lane_goal(Entity& e, State& s) const {
    if (s.lane_at < s.lane.size()) {
        const LaneGoal g = s.lane[s.lane_at++];
        start_walk(e, s, g.gx, g.gy);
        s.leg_stop = 0;
        s.lane_stop_x = g.gx != 0 && !g.pass ? g.sx : -1;
        s.lane_stop_y = g.gy != 0 && !g.pass ? g.sy : -1;
        s.lane_x = g.gx != 0 ? static_cast<std::int8_t>(-1) : e.sub_x;
        s.lane_y = g.gy != 0 ? static_cast<std::int8_t>(-1) : e.sub_y;
        s.target_col = static_cast<std::uint16_t>(e.fine_col + g.dc);
        s.target_row = static_cast<std::uint16_t>(e.fine_row + g.dr);
        s.path.clear();
        return;
    }
    s.lane.clear();
    s.lane_at = 0;
    s.lane_stop_x = s.lane_stop_y = -1;
    s.directed = false;
    s.done = true;
    s.arrived = e.fine_col == s.dest_col && e.fine_row == s.dest_row;
}

void MovementSystem::pick_directed_step(Entity& e, State& s, IRng& rng) const {
    // W4 (.1): a post man's copy across cells (lane_far) runs from wherever he stands;
    // he walks retail's goals, not a planned path.
    if (!s.lane.empty() && far_lane(s.lane)) {
        run_lane_goal(e, s);
        return;
    }
    if (e.fine_col == s.dest_col && e.fine_row == s.dest_row) {
        // A police post man's kind-0x1E walk ends on its
        // Pos6, sub bytes included (0x744A70 -> 0x568870 case 0: the route
        // 0x564060 to the order's dest; C13 s3: the men walk 1-2 sub a tick
        // inside the post cell). Only these walks carry dest sub bytes on a
        // police walker (set_dest_sub); every other walk arrives on the cell
        // as before. REDUCTION: inside the cell he takes the y byte, then the x
        // byte (C13's heads 7648 / 6397 do); retail's lane chain through the
        // cell (0x564060's in-cell nodes) is not reproduced. Eight in-cell legs
        // that never reach the bytes give up (a blocked step).
        // LANE-CHAIN (.4): a walk with in-cell goals (set_lane: a post
        // man's 0x565F00 copy, his head's 0x565120 route) runs them in order, each a leg on
        // its sign bytes (both set: a diagonal), ending on its bytes (0x5D2740's Walk goal
        // clamps each axis onto them, L619-L627); the last one ends the walk.
        if (!s.lane.empty()) {
            run_lane_goal(e, s);
            return;
        }
        const bool police = e.raw_tag >= 17 && e.raw_tag <= 20;
        if (police && s.dest_sx >= 0 && s.dest_sy >= 0 &&
            (e.sub_x != s.dest_sx || e.sub_y != s.dest_sy) && s.repath < 8) {
            ++s.repath;
            const bool along_y = e.sub_y != s.dest_sy;
            const int stop = along_y ? s.dest_sy : s.dest_sx;
            const int d = sign(stop - (along_y ? e.sub_y : e.sub_x));
            start_walk(e, s, along_y ? 0 : d, along_y ? d : 0);
            s.leg_stop = static_cast<std::uint8_t>(stop + 1);
            if (along_y) {
                s.lane_x = e.sub_x;   // the x byte he holds on the y leg
                s.lane_y = static_cast<std::int8_t>(stop);
            } else {
                s.lane_x = static_cast<std::int8_t>(stop);
                s.lane_y = e.sub_y;
            }
            s.target_col = e.fine_col;
            s.target_row = e.fine_row;
            s.path.clear();
            return;
        }
        s.directed = false;
        s.done = true;
        s.arrived = true;
        return;
    }
    if (s.path.empty()) {
        if (s.repath >= 8) {           // consecutive failed plans only
            s.directed = false;
            s.done = true;
            s.arrived = false;         // unreachable / repeatedly blocked
            return;
        }
        // Per-tick plan budget spent: stay put and retry next tick (keeps the
        // sim tick cost flat at fast-forward instead of scaling with the
        // replan rate; no repath charge — this is deferral, not failure).
        // Retail has no such budget. The budget goes in agent
        // order, and police agents are made last (ensure_agent at the first
        // order), so at speed 4 every officer's next leg waited for a tick the
        // civilians left spare: 36 patrols stood a mean 15,945 ticks. Police
        // plan outside it. Everyone else keeps it: lifting it for all moves the
        // AI's first 100 blocks from week 3-4 to week 1-2 (retail 4).
        // Gang persons keep the budget. The stall that
        // once exempted them was the drift rule's needless re-plans
        // with that fixed the demand is ~5.5 plans a tick against 24.
        const bool budgeted = !(e.raw_tag >= 17 && e.raw_tag <= 20);
        if (budgeted && plan_budget_ <= 0) {
            if (s.plan_wait < 0xFFFF) ++s.plan_wait;
            return;
        }
        s.plan_wait = 0;
        ++s.repath;
        if (budgeted) --plan_budget_;
        // S39 (.2): a walk that starts inside a building starts from its door.
        // The route entry 0x564060 (from 0x407068) copies the start Pos6 and, when
        // 0x6064C0 reads it inside a building, runs the door scan 0x6071E0 on the copy
        // (@0x5640E4; none found, the master 0x5C4610 and the scan again @0x564130). It
        // routes from that door point, and the start-to-door leg is the indoor walk
        // 0x565120. g3's HQ (82,67) is a type-2 premises at a block centre: the scan jumps
        // to its link words (+0x56 / +0x58), the front tile (81,67), whose west door opens
        // onto (80,67): C18.2's 24 of 24 departures
        // from (81,67) straight onto (80,67). The recode found the first walkable cell of
        // the radius-2 ring below, (80,65). REDUCTION: the recode's walkers do not walk
        // inside a building, so the man is set down at the door point.
        if (door_finder_ && !walkable(e.fine_col, e.fine_row)) {
            CivilianDirector::DoorPoint door;
            bool found = door_finder_->door_exit(e.fine_col, e.fine_row, *this, rng, door);
            if (!found && grid_) {
                const Cell* c = grid_->at(e.fine_col, e.fine_row);
                if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                    found = door_finder_->door_exit(c->master_col, c->master_row, *this, rng, door);
            }
            if (found && walkable(door.col, door.row)) {
                e.fine_col = static_cast<std::uint16_t>(door.col);
                e.fine_row = static_cast<std::uint16_t>(door.row);
                e.sub_x = static_cast<std::uint8_t>(door.sub_x);
                e.sub_y = static_cast<std::uint8_t>(door.sub_y);
            }
        }
        // S39: the destination arm of 0x564060 (@0x564159 onward): when 0x6064C0 reads the
        // destination copy inside a building, the same door scan 0x6071E0 (none found: the
        // master 0x5C4610 and the scan again) moves it to that building's door point, and the
        // walk ends there (the door-to-dest leg is indoors, 0x565120). So a walk from inside
        // a building to the same building is door to door. The order system hands a built
        // destination through when MovementSystem::door_start finds its door; one with none
        // still goes to its ring anchor. REDUCTION: the walk ends on the door point's cell
        // (no Pos6 sub bytes, as the planner's other ends).
        if (door_finder_ && !walkable(s.dest_col, s.dest_row)) {
            CivilianDirector::DoorPoint door;
            bool found = door_finder_->door_exit(s.dest_col, s.dest_row, *this, rng, door);
            if (!found && grid_) {
                const Cell* c = grid_->at(s.dest_col, s.dest_row);
                if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                    found = door_finder_->door_exit(c->master_col, c->master_row, *this, rng, door);
            }
            if (found && walkable(door.col, door.row)) {
                s.dest_col = static_cast<std::uint16_t>(door.col);
                s.dest_row = static_cast<std::uint16_t>(door.row);
            }
        }
        if (e.fine_col == s.dest_col && e.fine_row == s.dest_row) {
            s.directed = false;
            s.done = true;
            s.arrived = true;
            return;
        }
        // Retail walks the System A pavement route; the BFS stays
        // the fallback where the router fails (see ped_path).
        s.path = ped_path(e, s,
                          (seed_store_ ? seed_store_->seed_index(s.entity_index) : s.entity_index) *
                                  2654435761u ^
                              s.repath);
        s.lane_x = s.lane_y = -1;
        s.plan_src = 1;
        if (s.path.empty()) {
            s.plan_src = 2;
            s.path = find_path(e.fine_col, e.fine_row, s.dest_col, s.dest_row);
        }
        if (s.path.empty()) {
            s.plan_src = 3;
            // Enclosed pocket (walkable yard ringed by buildings): step out
            // through the radius-1..2 ring like a door anchor, then route.
            bool deferred = false;
            for (int radius = 1; radius <= 2 && s.path.empty() && !deferred;
                 ++radius) {
                for (int dy = -radius; dy <= radius && s.path.empty() && !deferred;
                     ++dy) {
                    for (int dx = -radius;
                         dx <= radius && s.path.empty() && !deferred; ++dx) {
                        const int m = std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
                        if (m != radius) continue;
                        const int nc = e.fine_col + dx, nr = e.fine_row + dy;
                        if (!walkable(nc, nr)) continue;
                        // The radius-1 hop is a doorway step, not a wall
                        // pass: an axis-adjacent exit must not jump a fully
                        // fenced edge (deeper hops model interior doors).
                        if (radius == 1 && (dx == 0 || dy == 0) &&
                            edge_blocked_bits(e.fine_col, e.fine_row, dx,
                                              dy) == 3)
                            continue;
                        // A ring cell that cannot reach the
                        // destination (the component map: no search runs)
                        // costs nothing. Each used to take a unit of the
                        // tick's budget before that test, so one walker with
                        // nowhere to go spent all 24 plans, every tick it
                        // was asked, and everybody behind it in agent order
                        // waited.
                        if (!(nc == s.dest_col && nr == s.dest_row) &&
                            !reachable(nc, nr, s.dest_col, s.dest_row))
                            continue;
                        if (budgeted && plan_budget_ <= 0) { deferred = true; break; }
                        if (budgeted) --plan_budget_;
                        std::vector<std::uint32_t> alt =
                            find_path(nc, nr, s.dest_col, s.dest_row);
                        if (alt.empty() &&
                            !(nc == s.dest_col && nr == s.dest_row))
                            continue;
                        e.fine_col = static_cast<std::uint16_t>(nc);
                        e.fine_row = static_cast<std::uint16_t>(nr);
                        e.sub_x = 48;
                        e.sub_y = 48;
                        s.path = std::move(alt);
                    }
                }
            }
            if (deferred && s.path.empty()) {
                if (s.plan_wait < 0xFFFF) ++s.plan_wait;
                // The scan was cut short by the budget, not by the
                // map: retry next tick, and the plan does not count as a
                // failed one (eight deferrals used to read "unreachable"
                // with no scan ever finished).
                if (s.repath > 0) --s.repath;
                return;
            }
            if (s.path.empty() &&
                !(e.fine_col == s.dest_col && e.fine_row == s.dest_row)) {
                s.directed = false;
                s.done = true;
                s.arrived = false;
                return;
            }
        }
    }
    if (s.path.empty()) {   // ring hop landed exactly on the destination
        s.directed = false;
        s.done = true;
        s.arrived = true;
        return;
    }
    // Consume nodes we already stand on (axis-blocked diagonals drift onto
    // the next planned cell); only a genuinely non-adjacent node desyncs.
    int dx = 0, dy = 0;
    int stop = -1;
    bool in_cell = false;
    while (!s.path.empty()) {
        const std::uint32_t next = s.path.back();
        const int nc = ped_node_col(next);
        const int nr = ped_node_row(next);
        dx = nc - static_cast<int>(e.fine_col);
        dy = nr - static_cast<int>(e.fine_row);
        stop = ped_node_sub(next);
        if (dx == 0 && dy == 0) {
            // A goal that ends inside this cell walks to its byte
            // (the corner a leg just reached carries the next leg's lane).
            if (stop >= 0) {
                const bool along_y = ped_node_axis(next) != 0;
                const int cur = along_y ? e.sub_y : e.sub_x;
                if (cur != stop) {
                    (along_y ? dy : dx) = sign(stop - cur);
                    in_cell = true;
                    break;
                }
            }
            s.path.pop_back();
            continue;
        }
        break;
    }
    if (s.path.empty()) return;   // consumed to the end: arrival check next call
    if (dx < -1 || dx > 1 || dy < -1 || dy > 1) {
        s.path.clear();   // desynced from the plan; replan next tick
        return;
    }
    s.path.pop_back();
    s.repath = 0;         // progress resets the replan budget
    start_walk(e, s, dx, dy);
    s.leg_stop = static_cast<std::uint8_t>(stop + 1);
    if (stop >= 0) {
        if (s.dx != 0) s.lane_x = static_cast<std::int8_t>(stop);
        else s.lane_y = static_cast<std::int8_t>(stop);
    }
    if (in_cell) {
        s.target_col = e.fine_col;
        s.target_row = e.fine_row;
    }
}

void MovementSystem::bind(EntityStore& entities) {
    seed_store_ = &entities;
    states_.clear();
    auto& all = entities.all_mutable();
    agent_of_.assign(all.size(), -1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        // A press walker is bound indoors too: his org sends him out (source
        // 0xF9, ReporterPatrol). Everyone else indoors stays put.
        const bool press = e.source_section == 0xF9;
        if (!press && !walkable(e.fine_col, e.fine_row)) continue;
        State s;
        s.entity_index = static_cast<std::uint32_t>(i);
        s.controlled = press;
        s.private_stream = press;
        s.mode = Mode::Stand;
        s.idle_ticks = static_cast<int>((e.id * 37u) % 300u) + 30;  // staggered start
        s.stop_bit = e.raw_tag == 12 && e.pcore_suppressed;
        agent_of_[i] = static_cast<std::int32_t>(states_.size());
        states_.push_back(s);
    }
}

void MovementSystem::weekly_stop_reroll(EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    for (State& s : states_) {
        if (s.entity_index >= all.size()) continue;
        Entity& e = all[s.entity_index];
        if (e.raw_tag != 12 || !e.alive) continue;
        const bool stop = (rng.next_u32() % 7u) == 0 && !e.aboard;
        s.stop_bit = stop;
        if (!stop) continue;
        // He stands where he is, whatever leg he was on.
        s.mode = Mode::Stand;
        s.idle_ticks = 1;
        s.frame_accum = 0;
        e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
        if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
        e.frame = 0;
    }
}

std::size_t MovementSystem::stopped_count() const {
    std::size_t n = 0;
    for (const State& s : states_)
        if (s.stop_bit) ++n;
    return n;
}

void MovementSystem::tick(EntityStore& entities, IRng& rng, int tick_scale) {
    if (!grid_ || tick_scale <= 0) return;
    rebuild_walk_cache();   // ~0.2 ms; makes every walkable()/BFS this tick flat
    // Crossing interaction: refresh the vehicle approach sweeps/boxes from
    // the CURRENT car state (pure function of serialized state — a loaded
    // game re-derives the same holds; nothing is saved).
    if (traffic_ && crossing_checks_) traffic_->rebuild_sweep(entities);
    plan_budget_ = kPlanBudgetPerTick;
    auto& all = entities.all_mutable();
    for (State& s : states_) {
        if (s.entity_index >= all.size()) continue;
        s.held_now = false;
        Entity& e = all[s.entity_index];
        if (!e.alive || e.custody) continue;   // corpses hold their cell; jail is off-map
        if (e.aboard) continue;   // riding hidden in a car (driving system)
        if (s.stop_bit) continue;   // K21 (0x611300 @0x6113B6)
        if (s.pinned) continue;     // Goal 13 has him

        if (s.mode == Mode::Stand) {
            // S18: a directed walker between two legs is a
            // walker, not a stander. The shuffle below is the recode's own
            // (df6f8315: retail's walk goal 0x5D2740 never moves a person
            // aside for a car, and its vehicle mover never brakes for one);
            // the recode's one-tick Stand between legs let it push a walker
            // across a cell edge every tick. Scene1's g2 lawyer (his week-0
            // chief bribe) and the civilians behind him, with a car held at
            // walking pace behind them on the kerb lane of (139,80), were
            // pushed into (139,81); the diagonal leg back to (138,80) was
            // axis-blocked at (138,81), only re-entered (139,80) off the
            // plan, and they stood again, all week. A walker now takes his
            // next node first (the substep gates sidestep a car body); only
            // one still standing after it shuffles.
            const bool was_directed = s.directed;
            if (was_directed) pick_directed_step(e, s, rng);
            // The crowd parts for a car: a STANDING person inside (or a
            // hair from) an active vehicle's swept corridor shuffles out
            // sideways — mustered crews and idlers otherwise pin a car
            // whose own approach sweeps then pin every crossing around it
            // (the 8-week soak's residual walk-overdue knot). Retail just
            // drove through standing crowds; with the last-metre hold the
            // crowd must give way instead. Walkers self-resolve (sidestep).
            if (s.mode == Mode::Stand && crossing_checks_ && traffic_) {
                int bwx = 0, bwy = 0, bdx = 0;
                const int wx = e.fine_col * 96 + e.sub_x;
                const int wy = e.fine_row * 96 + e.sub_y;
                if (traffic_->box_near(wx, wy, 4, &bwx, &bwy, &bdx)) {
                    // Escape across the cell edge when the shuffle would
                    // clamp against it (SG5-01): a stander wedged at the
                    // boundary of a corridor that spans the edge otherwise
                    // never leaves it and the held car waits a full week
                    // (the route-left-1 abort signature at HQ kerbs).
                    int nx = e.sub_x, ny = e.sub_y;
                    if (bdx != 0)   // x-travel corridor: step out along y
                        ny += (wy >= bwy ? 1 : -1) * 2 * tick_scale;
                    else
                        nx += (wx >= bwx ? 1 : -1) * 2 * tick_scale;
                    int ncol = e.fine_col, nrow = e.fine_row;
                    int wnx = nx, wny = ny;
                    while (wnx < 0) { wnx += 96; --ncol; }
                    while (wnx >= 96) { wnx -= 96; ++ncol; }
                    while (wny < 0) { wny += 96; --nrow; }
                    while (wny >= 96) { wny -= 96; ++nrow; }
                    const bool crossed =
                        ncol != static_cast<int>(e.fine_col) ||
                        nrow != static_cast<int>(e.fine_row);
                    if (crossed && walkable(ncol, nrow) &&
                        edge_blocked_bits(
                            e.fine_col, e.fine_row,
                            sign(ncol - static_cast<int>(e.fine_col)),
                            sign(nrow - static_cast<int>(e.fine_row))) != 3) {
                        e.fine_col = static_cast<std::uint16_t>(ncol);
                        e.fine_row = static_cast<std::uint16_t>(nrow);
                        e.sub_x = static_cast<std::int8_t>(wnx);
                        e.sub_y = static_cast<std::int8_t>(wny);
                    } else {
                        // In-cell shuffle (blocked edges clamp, old rule).
                        e.sub_x =
                            static_cast<std::int8_t>(std::clamp(nx, 4, 91));
                        e.sub_y =
                            static_cast<std::int8_t>(std::clamp(ny, 4, 91));
                    }
                }
            }
            if (was_directed) {
                if (s.mode == Mode::Stand) continue;   // arrived / gave up / stalled
            } else if (s.controlled) {
                continue;   // waits for its controller (director/orders)
            } else if (e.gang >= 0) {
                // Gang-affiliated persons never join the ambient idle
                // wander: retail made men hold their post between goals
                // (the 0x34 wander payloads + civilian errands are the
                // ONLY ambient walkers — 16_city_generation step 19,
                //). The idle shuffle detached whole
                // crews from their racket district week over week
                // (SG4-02): lieutenants drifted, weekly musters anchored
                // at the drift point, and the collection walks starved.
                continue;
            } else {
                s.idle_ticks -= tick_scale;
                if (s.idle_ticks > 0) continue;
                // Pick a random adjacent walkable cell (8-neighbourhood, like
                // the wander errands); re-idle when boxed in. Axis picks may
                // not start into a fully fenced edge (diagonals resolve
                // per-axis below and get the same gate there).
                const int dir = static_cast<int>(rng.next_u32() & 7u);
                static const int kDx[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
                static const int kDy[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
                const int dx = kDx[dir], dy = kDy[dir];
                if (walkable(e.fine_col + dx, e.fine_row + dy) &&
                    !((dx == 0 || dy == 0) &&
                      edge_bits_raw(e.fine_col, e.fine_row, dx, dy) == 3)) {
                    start_walk(e, s, dx, dy);
                } else {
                    start_stand(e, s, rng);
                    continue;
                }
            }
        }

        // --- Walk (spec §5.2/§5.3): stride-locked stepping ---
        const AnimFacingShape* sh = shape(e);
        const int n_frames = (sh && sh->n_frames > 0) ? sh->n_frames : 12;
        int stride = 2;   // PeopleSprites anim-0 stride bytes are all 2
        if (sh && e.frame < sh->strides.size())
            stride = sh->strides[e.frame];
        // A kerb-held walker carries the STAND pose (stride 0) while its
        // mode stays Walk; probe with the walk stride so the crossing
        // re-check runs every tick and the step resumes the moment the
        // road clears (the retail Stop goal re-checked after 16 ticks).
        // A directed run walks the Run row (goal speed byte 1).
        std::uint8_t walk_act = walk_action(e, s);
        if (e.action != walk_act && stride <= 0) stride = 2;

        int step_px = tick_scale * stride;
        // FLEE-SPEED: the flee goal (0x5D2740 case 5, L2350-L2352) moves 4 px a
        // person update, speed class 4 on 0x60AC10 / 0x60AC50, with no tickSpeed factor (the
        // Walk goal's step is tickSpeed x the stride byte, L605-L610) and no 1-in-32 jitter
        // draw (case 5 calls no 0x408D96). REDUCTION: the recode's flee is still a walk to a
        // point 11 cells away (start_flee), so the 4 px run along its legs, not on retail's
        // 0..255 heading from the threat (0x60A970).
        if (fleeing(e, s)) {
            step_px = kFleeStepPx;
        } else {
            IRng& jitter = s.private_stream ? static_cast<IRng&>(press_rng_) : rng;
            if ((jitter.next_u32() & 31u) == 0)   // 1-in-32 jitter (spec §5.2 :609)
                step_px += static_cast<int>(jitter.next_u32() % 3u) - 1;
        }
        if (step_px < 0) step_px = 0;

        // Axis-sequential move with 96-px wrap (sub_609A00) and per-axis
        // walkability: a diagonal step may not cut through a built corner
        // cell (the original's next-cell picker only emits legal cells).
        // Cell-boundary crossings additionally respect the fence half-edge
        // masks: a fenced half blocks the crossing; when the OTHER half is
        // open (a gate), the step is spent sliding along the fence toward
        // the gate instead — walkers visibly funnel through gaps in the
        // fence line rather than clipping through the art.
        const int pcol = e.fine_col, prow = e.fine_row, px = e.sub_x, py = e.sub_y;
        int col = e.fine_col, row = e.fine_row;
        int x = e.sub_x, y = e.sub_y;
        // Crossing hold: a Hold-gated substep is NOT applied — the walker
        // waits at the boundary (kerb line) and re-probes next tick. A
        // Box-gated substep (a vehicle body in the way) SIDESTEPS along
        // the flank instead — the retail detour builders' "sidestep
        // within the lane" (0x5DB620 family) — so a walker and a yielded
        // car never freeze waiting on each other.
        bool held = false;
        bool deflected = false;   // A sidestep or a fence slide this tick
        int bwx = 0, bwy = 0;
        // Slide along the vehicle's flank, strictly AWAY from the box
        // centre. Monotone escape: the move is applied even while still
        // inside the box footprint region (a body can noses up around a
        // walker faster than one stride exits it) — every tick puts more
        // distance in, so the walker always works itself free.
        // S13: a sidestep pinned at the cell edge crosses into
        // the neighbouring cell when that cell is walkable, the edge's half is
        // not fenced and the landing point is clear of every vehicle body.
        // Retail's detour (0x5D8BA0 family, side pick 0x5DB620) steps 30 px
        // aside in world position and walks on past the blocker wherever the
        // cell edge falls; the recode kept the sidestep inside the cell, so a
        // walker pinned at an edge by a standing car body waited on it for
        // good. CHOICE: the crossing lands just past the edge (the detour's
        // 30 px and its pass-and-rejoin legs are not ported).
        const auto cross_aside = [&](int dcol, int drow) {
            const int nc = col + dcol, nr = row + drow;
            if (!walkable(nc, nr)) return false;
            const std::uint8_t eb = edge_bits_raw(col, row, dcol, drow);
            const std::uint8_t half = dcol != 0 ? ((y < 48) ? 1 : 2) : ((x < 48) ? 1 : 2);
            if ((eb & half) != 0) return false;
            const int tx = dcol > 0 ? 4 : dcol < 0 ? 91 : x;
            const int ty = drow > 0 ? 4 : drow < 0 ? 91 : y;
            if (crossing_checks_ && traffic_ && traffic_->box_blocked(nc * 96 + tx, nr * 96 + ty))
                return false;
            col = nc;
            row = nr;
            x = tx;
            y = ty;
            return true;
        };
        const auto sidestep_y = [&](int away_from_wy) {
            deflected = true;
            const int dir = (row * 96 + y >= away_from_wy) ? 1 : -1;
            int ny = y + step_px * dir;
            if (ny < 4) ny = 4;
            if (ny > 91) ny = 91;
            if ((ny - y) * dir > 0)
                y = ny;
            else if (!cross_aside(0, dir))
                held = true;   // clamped at the cell edge, no way across: wait
        };
        const auto sidestep_x = [&](int away_from_wx) {
            deflected = true;
            const int dir = (col * 96 + x >= away_from_wx) ? 1 : -1;
            int nx = x + step_px * dir;
            if (nx < 4) nx = 4;
            if (nx > 91) nx = 91;
            if ((nx - x) * dir > 0)
                x = nx;
            else if (!cross_aside(dir, 0))
                held = true;
        };
        // POST-DOOR-STEP: a lane goal's overshoot clamps onto the goal in world
        // position, cell included, before the step is tested. 0x5D2740 case 2 (005D2740.txt:
        // 609-620) adds the stride, re-reads the sign to the goal per axis (0x609B30 /
        // 0x609B70) and, when it no longer matches the goal's sign byte, sets that axis to the
        // goal's cell and byte. The recode clamped only inside the goal's cell, so a stride
        // (20 px at speed 4) that crossed the cell edge carried the walker past the goal into
        // the next cell, and the goals after it ran from the wrong cell.
        const auto lane_clamp = [&](int pos, int cell, int dir, int stop, int target) {
            if (!s.directed || stop < 0 || dir == 0) return pos;
            const int goal = target * 96 + stop, nw = cell * 96 + pos;
            return (dir > 0 ? nw >= goal : nw <= goal) ? goal - cell * 96 : pos;
        };
        {
            int nx = lane_clamp(x + step_px * s.dx, col, s.dx, s.lane_stop_x, s.target_col);
            int ncol = col;
            while (nx < 0) { nx += 96; --ncol; }
            while (nx >= 96) { nx -= 96; ++ncol; }
            if (ncol == col) {
                if (nx != x) {
                    const StepGate g = substep_gate(col, row, x, y, col, row,
                                                    nx, y, s.dx, 0, s, bwx,
                                                    bwy);
                    if (g == StepGate::Clear) x = nx;
                    else if (g == StepGate::Hold) held = true;
                    else sidestep_y(bwy);
                }
            } else if (walkable(ncol, row)) {
                const std::uint8_t eb =
                    edge_bits_raw(col, row, sign(ncol - col), 0);
                const std::uint8_t half = (y < 48) ? 1 : 2;
                if ((eb & half) == 0) {
                    const StepGate g = substep_gate(col, row, x, y, ncol, row,
                                                    nx, y, s.dx, 0, s, bwx,
                                                    bwy);
                    if (g == StepGate::Clear) {
                        x = nx;
                        col = ncol;
                    } else if (g == StepGate::Hold) {
                        held = true;
                    } else {
                        sidestep_y(bwy);
                    }
                } else if ((eb & 3) != 3) {   // gate on the other half
                    deflected = true;
                    int ny = y + step_px * ((half == 1) ? 1 : -1);
                    if (ny < 4) ny = 4;
                    if (ny > 91) ny = 91;
                    y = ny;
                }
            }
        }
        {
            int ny = lane_clamp(y + step_px * s.dy, row, s.dy, s.lane_stop_y, s.target_row);
            int nrow = row;
            while (ny < 0) { ny += 96; --nrow; }
            while (ny >= 96) { ny -= 96; ++nrow; }
            if (nrow == row) {
                if (ny != y) {
                    const StepGate g = substep_gate(col, row, x, y, col, row,
                                                    x, ny, 0, s.dy, s, bwx,
                                                    bwy);
                    if (g == StepGate::Clear) y = ny;
                    else if (g == StepGate::Hold) held = true;
                    else sidestep_x(bwx);
                }
            } else if (walkable(col, nrow)) {
                const std::uint8_t eb =
                    edge_bits_raw(col, row, 0, sign(nrow - row));
                const std::uint8_t half = (x < 48) ? 1 : 2;
                if ((eb & half) == 0) {
                    const StepGate g = substep_gate(col, row, x, y, col, nrow,
                                                    x, ny, 0, s.dy, s, bwx,
                                                    bwy);
                    if (g == StepGate::Clear) {
                        y = ny;
                        row = nrow;
                    } else if (g == StepGate::Hold) {
                        held = true;
                    } else {
                        sidestep_x(bwx);
                    }
                } else if ((eb & 3) != 3) {
                    deflected = true;
                    int nx2 = x + step_px * ((half == 1) ? 1 : -1);
                    if (nx2 < 4) nx2 = 4;
                    if (nx2 > 91) nx2 = 91;
                    x = nx2;
                }
            }
        }
        // Back to the leg's lane once clear of whatever pushed the
        // walker off it. REDUCTION: retail's goal snaps the byte in one step
        // (0x5D2740 L619-627); this walks it, at the stride.
        // Not on the tick of a crossing: the fence check above passed at the sub
        // position it read, and the walker must leave the edge on that side.
        if (s.directed && !held && !deflected && col == pcol &&
            row == prow) {
            int bx = x, by = y;
            if (s.dy != 0 && s.dx == 0 && s.lane_x >= 0)
                bx += std::clamp(s.lane_x - x, -step_px, step_px);
            else if (s.dx != 0 && s.dy == 0 && s.lane_y >= 0)
                by += std::clamp(s.lane_y - y, -step_px, step_px);
            // Never into a vehicle body (the substep gate's footprint rule).
            if ((bx != x || by != y) &&
                !(crossing_checks_ && traffic_ &&
                  traffic_->box_blocked(col * 96 + bx, row * 96 + by))) {
                x = bx;
                y = by;
            }
        }
        e.sub_x = static_cast<std::int8_t>(x);
        e.sub_y = static_cast<std::int8_t>(y);
        e.fine_col = static_cast<std::uint16_t>(col);
        e.fine_row = static_cast<std::uint16_t>(row);

        // On a cell entry the zone byte +0x6C follows the cell
        // (0x5D2740 L770-L790 / 0x5D1E50); entering a boulevard (54) or a
        // median (37 / 38) forces the walk goal's speed byte to Run (+0x64
        // bit 1 marks it), any other zone drops a forced run back to Walk;
        // vt+0x80 refreshes the anim at once. A walk already at Run keeps it.
        if (e.fine_col != pcol || e.fine_row != prow || s.zone == 0xFF) {
            const Cell* zc = grid_ ? grid_->at(e.fine_col, e.fine_row) : nullptr;
            s.zone = !zc ? 54 : (zc->type != 0 ? 41 : zc->shape);
            const bool fast_lane = zc && zc->type == 0 &&
                                   (zc->shape == 54 || zc->shape == 37 || zc->shape == 38);
            const bool before = s.zone_run;
            if (fast_lane) {
                if (!(s.directed && s.run) && !s.zone_run) s.zone_run = true;
            } else if (s.zone_run) {
                s.zone_run = false;
            }
            if (s.zone_run != before && !fleeing(e, s)) {   // the flee keeps action 3
                walk_act = walk_action(e, s);
                if (e.action != static_cast<std::uint8_t>(data::PersonAction::Stand)) {
                    e.action = walk_act;
                    if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
                    e.frame = 0;
                    s.frame_accum = 0;
                }
            }
        }

        const bool moved = (e.fine_col != pcol || e.fine_row != prow ||
                            e.sub_x != px || e.sub_y != py);
        s.held_now = held && !moved;
        if (held && !moved) {
            // Fully held at the kerb: stand pose, frame frozen (retail
            // LABEL_121 pushes Stop + refreshes the stand anim).
            const std::uint8_t stand_act =
                static_cast<std::uint8_t>(data::PersonAction::Stand);
            if (e.action != stand_act) {
                e.action = stand_act;
                if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
                e.frame = 0;
                s.frame_accum = 0;
            }
        } else {
            if (moved && e.action != walk_act) {
                // Resumed from a kerb hold: back to the walk cycle.
                e.action = walk_act;
                if (actions_) e.anim_id = actions_->anim_for(e.anim_set, e.action);
                e.frame = 0;
                s.frame_accum = 0;
            }
            // Frame advance: frame += tickScale, wrap % nFrames (loops).
            s.frame_accum += tick_scale;
            e.frame = static_cast<std::uint8_t>(s.frame_accum % n_frames);
        }

        // Arrived at the target cell's centre band -> next leg (directed) or
        // stand. A fully blocked step (moveState 4 analogue) stands down too;
        // a crossing HOLD is an intentional wait, not a blocked step — the
        // walker keeps its leg and re-probes (no repath, no journey abort).
        const bool at_cell = (e.fine_col == s.target_col && e.fine_row == s.target_row);
        // A goal's last cell stops on the goal's byte (0x5D2740
        // L619-627 clamps the overshoot onto it); any other cell at its centre.
        const int stop_at = s.directed && s.leg_stop ? s.leg_stop - 1 : 48;
        // LANE-CHAIN: a lane goal's axes clamp onto its bytes one by one (0x5D2740 L619-L627)
        // and an axis that has arrived stops.
        const bool lane_leg = s.directed && (s.lane_stop_x >= 0 || s.lane_stop_y >= 0);
        if (lane_leg && at_cell) {
            if (s.dx != 0 && (s.dx > 0 ? e.sub_x >= s.lane_stop_x : e.sub_x <= s.lane_stop_x)) {
                e.sub_x = s.lane_stop_x;
                s.dx = 0;
            }
            if (s.dy != 0 && (s.dy > 0 ? e.sub_y >= s.lane_stop_y : e.sub_y <= s.lane_stop_y)) {
                e.sub_y = s.lane_stop_y;
                s.dy = 0;
            }
        }
        const bool x_done = (s.dx == 0) ||
                            (!lane_leg && (s.dx > 0 ? e.sub_x >= stop_at : e.sub_x <= stop_at));
        const bool y_done = (s.dy == 0) ||
                            (!lane_leg && (s.dy > 0 ? e.sub_y >= stop_at : e.sub_y <= stop_at));
        if (s.directed && s.leg_stop && at_cell && x_done && y_done) {
            if (s.dx != 0) e.sub_x = static_cast<std::int8_t>(stop_at);
            if (s.dy != 0) e.sub_y = static_cast<std::int8_t>(stop_at);
        }
        const bool stuck = (step_px > 0 && !moved && !held);
        const bool cell_changed = (e.fine_col != pcol || e.fine_row != prow);
        if (s.directed) {
            // Directed legs end on arrival, on any off-plan cell change (an
            // axis-blocked diagonal drifts into a different cell -> resync),
            // or when fully blocked.
            if ((at_cell && x_done && y_done) ||
                (cell_changed && !at_cell) || stuck) {
                if (cell_changed && !at_cell && !far_lane(s.lane)) {
                    // Off-plan drift: replan ONLY when the next path node is
                    // no longer adjacent. At fast-forward, cells are crossed
                    // every tick and blocked-corner diagonals drift
                    // constantly; nuking the path each time turned every
                    // drift into a full-map BFS (the 10X "mov" blow-up).
                    bool keep = false;
                    if (!s.path.empty()) {
                        const std::uint32_t nx = s.path.back();
                        const int nc = ped_node_col(nx);
                        const int nr = ped_node_row(nx);
                        const int ddx = nc - static_cast<int>(e.fine_col);
                        const int ddy = nr - static_cast<int>(e.fine_row);
                        keep = ddx >= -1 && ddx <= 1 && ddy >= -1 && ddy <= 1 &&
                               (ddx != 0 || ddy != 0);
                    }
                    // The leg's own target was popped when
                    // the leg began (pick_directed_step), so on a diagonal leg the
                    // test above reads the node AFTER it, two cells from where the
                    // walker stands when one axis crossed first (a lane-offset
                    // walker's x and y reach the cell edge on different ticks).
                    // Every such leg cleared its path and re-planned: some 500
                    // civilians planned every second heavy tick and spent the whole
                    // per-tick budget. A drift that leaves the walker beside his
                    // leg's target is not off the plan: the target goes back on
                    // the path and he finishes the leg.
                    if (!keep &&
                        std::max(std::abs(static_cast<int>(e.fine_col) - static_cast<int>(s.target_col)),
                                 std::abs(static_cast<int>(e.fine_row) - static_cast<int>(s.target_row))) == 1) {
                        s.path.push_back((static_cast<std::uint32_t>(s.target_row) << 16) | s.target_col);
                        keep = true;
                    }
                    if (!keep) {
                        s.path.clear();   // replan
                        ++s.drift_replans;
                    }
                }
                s.mode = Mode::Stand;
                s.idle_ticks = 0;
            }
        } else if ((at_cell && x_done && y_done) || stuck ||
                   (cell_changed && !at_cell)) {
            // A wander leg is a ONE-CELL stroll. Deflections (kerb holds,
            // box sidesteps, fence slides, the 1-in-32 jitter) can push the
            // step off its planned cell; without this arm the leg's target
            // never matches again and the walker BEELINES in its last
            // direction until physically stuck — SG4-02's cold-seed AI
            // starvation: idle gang members drained to the map border,
            // weekly musters anchored at the stranded lieutenants, and the
            // racket-collection walks never reached the district. Any
            // off-plan cell change now parks the walker exactly like an
            // arrival (the directed branch resyncs via replan; a wander
            // leg has nothing to resync — it just ends).
            start_stand(e, s, s.private_stream ? static_cast<IRng&>(press_rng_) : rng);
        }
    }
}

}  // namespace goc::core
