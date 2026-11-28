#include "core/move/traffic.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>

#include "core/move/car_planner.h"
#include "core/move/template_exits.h"

namespace goc::core {
namespace {

// [tperf] timer helper: seconds since `a` (only called when GOC_TPERF=1).
inline double tperf_secs(std::chrono::steady_clock::time_point a) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - a)
        .count();
}

// GOC_TRAFFIC_DEBUG="col,row,radius": per-tick stderr trail of every traffic
// agent within radius cells of (col,row) — entity id, cell, shape, sub, the
// live heading and the pending junction exit. Diagnostic channel for lane-
// geometry QA (the sidewalk-driving report); costs nothing when unset.
struct TrafficDebugWindow {
    bool on = false;
    int col = 0, row = 0, radius = 0;
};

const TrafficDebugWindow& traffic_debug_window() {
    static const TrafficDebugWindow w = [] {
        TrafficDebugWindow out;
        char buf[64]{};
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_TRAFFIC_DEBUG") != 0 ||
            len == 0)
            return out;
        out.on = sscanf_s(buf, "%d,%d,%d", &out.col, &out.row,
                          &out.radius) == 3;
        return out;
    }();
    return w;
}

// Directed lane shape -> unit direction, straight
// (0/8 southbound on x%5==4/0 columns, 1/9 northbound, 2/10 westbound on
// y%5==4/0 rows, 3/11 eastbound). Verified against the row-major cell walk:
// every shape-0/1 cell sits in a single fine COLUMN and runs along +/-row,
// every 2/3 in a single fine ROW (100%).
bool lane_direction(std::uint8_t shape, int& dx, int& dy) {
    switch (shape & 0x7F) {
        case 0: case 8: dx = 0; dy = 1; return true;    // south = +row
        case 1: case 9: dx = 0; dy = -1; return true;   // north = -row
        case 2: case 10: dx = -1; dy = 0; return true;  // west  = -col
        case 3: case 11: dx = 1; dy = 0; return true;   // east  = +col
        default: return false;
    }
}

// Legal-entry direction bits (flow_ mask values).
enum : std::uint8_t { kDirE = 1, kDirW = 2, kDirS = 4, kDirN = 8 };

std::uint8_t dir_bit(int dx, int dy) {
    if (dx > 0) return kDirE;
    if (dx < 0) return kDirW;
    return dy > 0 ? kDirS : kDirN;
}

// True + unit vector when the mask is a single direction (directed lanes and
// band-half 54s); false for corner pairs / crossing quadrants.
bool flow_dir(std::uint8_t flow, int& dx, int& dy) {
    switch (flow) {
        case kDirE: dx = 1; dy = 0; return true;
        case kDirW: dx = -1; dy = 0; return true;
        case kDirS: dx = 0; dy = 1; return true;
        case kDirN: dx = 0; dy = -1; return true;
        default: return false;
    }
}

// Per-shape legal ENTRY directions — the Route_scanForTurn (0x5F46C0) shape
// sets inverted per shape (travelling east may enter
// {3,4,5,11,12,13}, west {2,6,7,10,14,15}, north {1,5,6,9,13,14}, south
// {0,4,7,8,12,15}; corner-exits 16..19 pattern-match 4..7 in the stock data:
// probe_wide_roads.py neighbourhoods — 16 fed south exits east, 17 fed east
// exits north, 18 fed north exits west, 19 fed west exits south). Corner
// pairs are POSITION-INDEPENDENT: e.g. 12 sits at the (southbound kerb x
// eastbound row) meet on both vertical- and horizontal-avenue crossings.
// 54 is band-dependent and resolved in rebuild_index; medians 37/38/39 and
// everything off the roadway whitelist stay 0 (never enterable).
std::uint8_t shape_entry_dirs(std::uint8_t s) {
    switch (s & 0x7F) {
        case 0: case 8: return kDirS;
        case 1: case 9: return kDirN;
        case 2: case 10: return kDirW;
        case 3: case 11: return kDirE;
        case 4: case 12: case 16: return kDirS | kDirE;
        case 5: case 13: case 17: return kDirN | kDirE;
        case 6: case 14: case 18: return kDirN | kDirW;
        case 7: case 15: case 19: return kDirS | kDirW;
        default: return 0;
    }
}

// Vehicle facing (16-facing furniture records) from our unit direction.
// Pinned EMPIRICALLY from the bank-1 car sprites (contact sheet of type 9,
// details[0]): the 16 facings rotate CLOCKWISE on screen starting at
// f0 = screen-NW — f2 is a tail view (north), f4 points NE, f6 east, f8 SE,
// f10 is a head-on front view (south), f12 SW, f14 west. Our grid axes on
// screen: +col = NE, -col = SW, +row = SE, -row = NW (draw_vehicle anchor
// math), so:
std::uint8_t heading_of(int dx, int dy) {
    if (dx > 0) return 4;    // +col = screen NE
    if (dx < 0) return 12;   // -col = screen SW
    if (dy > 0) return 8;    // +row = screen SE
    return 0;                // -row = screen NW
}

// Right-hand lane point on the cross axis — the planSegment terminal lane
// table (0/8 south -> subX 72, 1/9 north -> subX 24,
// 2/10 west -> subY 72, 3/11 east -> subY 24). Cross-axis value given the
// unit heading: southbound/westbound ride at 72, northbound/eastbound at 24.
int lane_point(int dx, int dy) { return (dy > 0 || dx < 0) ? 72 : 24; }

// Lane point by ROAD CLASS: kerb/minor lanes take the by-direction 24/72
// terminal point; a boulevard through lane (54) takes the car's turn-
// assigned offset (Car::lane, TrafficSystem::turn_lane = 0x5F3560)
// and this mid-lane 48 only before the car's first turn (a car adopted or
// spawned onto the band - reduction: retail plans every car's route). `code` is a
// road_ byte (0x80 | shape) or a raw shape.
int lane_point_for(std::uint8_t code, int dx, int dy) {
    return (code & 0x7F) == 54 ? 48 : lane_point(dx, dy);
}

}  // namespace

// (J.8): Route_assignLaneOffsets 0x5F3560 at a TURN node (the
// node's heading +0x0A/+0x0B differs from the next node's): the new leg's
// cross-axis offset. A kerb/corner cell takes the terminal-table point L =
// lane_point(new heading) (e.g. W->S on shapes {0,2,7,8,10,15,19} -> 72,
// E->N on {1,3,5,9,11,13,17} -> 24). A boulevard-54 cell first tests the
// cross coordinate against the 4 avenue records (city+800 for a new N-S
// leg by the column, city+1072 for a new E-W leg by the row: 5*rec <= v <=
// 5*rec+4); off every avenue -> L; else by v % 5: the kerb-side edge cell
// (0 for L = 72, 4 for L = 24) -> L, the interior -> rng 50/50
// ((rand & 1) == 0 ? 72 : 24; ids 0x2FF..0x306, one per case). The far
// edge leaves the node's offset unchanged in retail - unreachable here (the
// band's one-way halves put an L = 72 flow on cells 0/1, L = 24 on 3/4).
int TrafficSystem::turn_lane(int c, int r, int ndx, int ndy, IRng& rng) const {
    const int L = lane_point(ndx, ndy);
    if ((road_at(c, r) & 0x7F) != 54) return L;
    const int v = ndy != 0 ? c : r;
    const std::vector<std::uint8_t>& band = ndy != 0 ? vband_ : hband_;
    const std::size_t b = static_cast<std::size_t>(v / 5);
    if (v < 0 || b >= band.size() || band[b] == 0) return L;
    const int m = v % 5;
    if (m == 0) return L == 72 ? 72 : 48;
    if (m == 4) return L == 24 ? 24 : 48;
    return (rng.next_u32() & 1u) == 0 ? 72 : 24;
}

namespace {

inline std::uint32_t pack_cell(int c, int r) {
    return (static_cast<std::uint32_t>(r) << 16) |
           static_cast<std::uint32_t>(c & 0xFFFF);
}

// typeRec+4 walk speed by car type (A/C = 3, B = 4).
int car_speed(std::uint16_t type_index) { return type_index == 1 ? 4 : 3; }

}  // namespace

namespace {
// force_perf latch (tests): -1 = follow the env, else 0/1 override.
int g_tperf_force = -1;
}  // namespace

bool TrafficSystem::perf_enabled() {
    if (g_tperf_force >= 0) return g_tperf_force != 0;
    static const bool on = [] {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_TPERF");
        return len != 0;
#else
        return std::getenv("GOC_TPERF") != nullptr;
#endif
    }();
    return on;
}

void TrafficSystem::force_perf(bool on) { g_tperf_force = on ? 1 : 0; }

bool TrafficSystem::drivable(const Cell* c) {
    // ROADWAY whitelist: directed lanes 0-3/8-11, junction corners 4..19,
    // boulevard through lane 54. Stricter than the raw BFS cell test
    // (0x5F6880 admits medians 37/38 and stray shape 39 too): ambient cars
    // must never sit on the grassed/lamp-lined median strips or any
    // pavement-family cell, so those are fenced out of the drive set. The
    // median cells a street crosses on its lane rows join the ambient net in
    // rebuild_index.
    if (!c || c->type != 0 || c->shape == 0xFF) return false;
    return c->shape <= 19 || c->shape == 54;
}

// ---- pedestrian/vehicle crossing interaction (USER-PED) -------------------

namespace {
// Quadrant mask (bit 2*qx+qy) for the half of a cell a vehicle sweeps when
// travelling along (dx,dy) at cross-axis lane point `lane` — the recode
// reduction of the retail claim nibble (sub_614100: an X-travel vehicle on
// the sub_y<48 half claims the two north quadrants, etc.). Corner cells and
// mid-band 48 riders sweep both halves (the turn elbow crosses the middle).
std::uint8_t sweep_mask(int dx, int lane) {
    if (lane >= 48 - goc::core::TrafficSystem::kBoxAcrossHalf &&
        lane <= 48 + goc::core::TrafficSystem::kBoxAcrossHalf)
        return 0xF;
    if (dx != 0)   // X travel: mark the sub_y half (qy bits)
        return lane < 48 ? 0x5 : 0xA;
    return lane < 48 ? 0x3 : 0xC;   // Y travel: the sub_x half (qx bits)
}
}  // namespace

void TrafficSystem::mark_box(int wx, int wy, int dx, int dy) const {
    boxes_.push_back(SweepBox{wx, wy, dx, dy});
    // Mark every cell the box can reach (prune grid for box_blocked). The
    // ped-side test is orientation-independent (point_in_box_any), so mark
    // with the union reach on both axes.
    const int h = kBoxAlongHalf;
    const int c0 = (wx - h) / 96, c1 = (wx + h) / 96;
    const int r0 = (wy - h) / 96, r1 = (wy + h) / 96;
    for (int r = r0; r <= r1; ++r)
        for (int c = c0; c <= c1; ++c)
            if (in_bounds(c, r))
                boxcell_[static_cast<std::size_t>(r) * road_w_ + c] = 1;
}

// Walk the projection from `col,row` along the vehicle's COMMITTED path,
// marking the swept half of each cell — the recode equivalent of the retail
// 12-entry lookahead claim window (sub_6145C0 rebuilds it along the waypoint
// deque; sub_6144D0 bumps the per-direction counters over lookahead-count
// cells — 5 straight, 9 junction-gated). Retail vehicles carry their whole
// waypoint route; recode ambient cars roll each junction exit on ENTRY, so
// the committed path is: the current cell's pend exit, then straight with
// per-cell one-way flow adoption, ENDING at the first unresolved corner
// (marked, not entered — an early branching variant blanketed junctions and
// gridlocked crossings against the car-side hold). The last-metre yield
// covers the unmarked post-corner residual.
void TrafficSystem::project_sweep(int col, int row, int sub_x, int sub_y,
                                  int dx, int dy, int pend_dx,
                                  int pend_dy) const {
    (void)dy;   // the own-cell cross axis is fully determined by dx
    if (!in_bounds(col, row)) return;
    const bool tp = perf_enabled();
    // Own cell: the half under the vehicle now (straddles mark both).
    const int cross = (dx != 0) ? sub_y : sub_x;
    sweep_[static_cast<std::size_t>(row) * road_w_ + col] |=
        sweep_mask(dx, cross);
    if (tp) ++tperf_.sweep_marks;

    int c = col, r = row, ldx = pend_dx, ldy = pend_dy;
    for (int steps = 0; steps < kSweepStraight; ++steps) {
        c += ldx;
        r += ldy;
        const std::uint8_t code = road_at(c, r);
        if (!code) break;   // off the roadway: the path ends here
        const std::uint8_t shape = code & 0x7F;
        if (shape >= 4 && shape <= 19) {
            // Junction corner: the exit is not chosen until entry — mark
            // only the ENTRY half (the lane band the car carries into the
            // cell) and stop. Blanket-marking the whole corner starved the
            // corner-pavement crossings behind it (every passing car
            // poisoned all four quadrants including ones its legal turns
            // can never sweep); the live own-cell mark repaints the swept
            // half tick-by-tick once the car is actually turning inside.
            sweep_[static_cast<std::size_t>(r) * road_w_ + c] |=
                sweep_mask(ldx, lane_point(ldx, ldy));
            if (tp) ++tperf_.sweep_marks;
            break;
        }
        // Lane / through-lane cell: adopt the one-way flow when single
        // (avenue-crossing 54 quadrants carry two flows; a straight
        // crosser keeps its heading through them).
        const std::uint8_t f = flow_at(c, r);
        int fdx = 0, fdy = 0;
        if (flow_dir(f, fdx, fdy)) {
            ldx = fdx;
            ldy = fdy;
        }
        sweep_[static_cast<std::size_t>(r) * road_w_ + c] |=
            sweep_mask(ldx, lane_point_for(code, ldx, ldy));
        if (tp) ++tperf_.sweep_marks;
    }
}

void TrafficSystem::rebuild_sweep(const EntityStore& entities) const {
    if (road_.empty()) return;
    const bool tp = perf_enabled();
    const auto t0 = std::chrono::steady_clock::now();
    sweep_.assign(road_.size(), 0);
    boxcell_.assign(road_.size(), 0);
    boxes_.clear();
    // Ambient agents: exact heading + committed junction exit. A car held
    // in place past the stationary debounce projects NO approach marks
    // (SG5-01): a stopped car threatens no crossing — the pedestrians it
    // was kerb-gating release, finish crossing, and clear its corridor
    // instead of deadlocking against the car-side hold. Its body box
    // still casts (physical footprint; the ped-side backstop/sidestep
    // handles walkers meeting the parked-in-traffic body).
    std::vector<std::uint8_t> ambient(entities.all().size(), 0);
    const auto& all = entities.all();
    for (const Car& car : cars_) {
        if (car.entity_index >= all.size()) continue;
        ambient[car.entity_index] = 1;
        if (car.parked || car.stop_bit) continue;
        const Entity& e = all[car.entity_index];
        if (car.blocked_ticks <= kStationarySweepUnits)
            project_sweep(e.fine_col, e.fine_row, e.sub_x, e.sub_y, car.dx,
                          car.dy, car.pend_dx, car.pend_dy);
        mark_box(e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y, car.dx,
                 car.dy);
    }
    // Driven non-ambient tag-13s (order journeys): heading from the facing
    // quartet. Active = the driver person rides ABOARD (the Drive/Alight
    // stages — DrivingSystem hides the rider at Board-dwell end), so
    // genuinely parked cars stay quiet and pedestrians walk right past
    // (and up to) them, while a garage car WAKING inside the mustered
    // HQ crowd casts its box immediately and the crowd is shooed clear
    // (movement.cpp Stand-branch) before it needs to move.
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (ambient[i]) continue;
        if (e.driver_index1 == 0 || e.driver_index1 > all.size()) continue;
        if (!all[e.driver_index1 - 1].aboard) continue;   // not underway
        if (road_at(e.fine_col, e.fine_row) == 0) continue;
        int dx = 0, dy = 0;
        switch (e.facing) {
            case 4: dx = 1; break;
            case 12: dx = -1; break;
            case 8: dy = 1; break;
            case 0: dy = -1; break;
            default: continue;   // off-quartet pose: not driving a lane
        }
        // Stationary-sweep suppression, journey side (SG5-01): the hold
        // probe reads the journey's serialized held_ticks.
        if (!hold_probe_ ||
            hold_probe_->car_hold_age(static_cast<std::uint32_t>(i)) <=
                kStationarySweepUnits)
            project_sweep(e.fine_col, e.fine_row, e.sub_x, e.sub_y, dx, dy,
                          dx, dy);
        mark_box(e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y, dx, dy);
    }
    if (tp) {
        tperf_.t_sweep += tperf_secs(t0);
        ++tperf_.sweep_calls;
        tperf_.sweep_boxes += static_cast<long long>(boxes_.size());
    }
}

bool TrafficSystem::box_blocked(int wx, int wy, int* box_wx,
                                int* box_wy) const {
    if (boxcell_.empty()) return false;
    const int c = wx / 96, r = wy / 96;
    if (!in_bounds(c, r) ||
        boxcell_[static_cast<std::size_t>(r) * road_w_ + c] == 0)
        return false;
    for (const SweepBox& b : boxes_)
        if (point_in_box_any(wx, wy, b.wx, b.wy)) {
            if (box_wx) *box_wx = b.wx;
            if (box_wy) *box_wy = b.wy;
            return true;
        }
    return false;
}

bool TrafficSystem::box_near(int wx, int wy, int margin, int* box_wx,
                             int* box_wy, int* box_dx) const {
    if (boxes_.empty()) return false;
    const int c = wx / 96, r = wy / 96;
    // boxcell_ marks the union reach; a small margin stays within the same
    // 3x3 neighbourhood, so prune on it.
    bool near = false;
    for (int nr = r - 1; nr <= r + 1 && !near; ++nr)
        for (int nc = c - 1; nc <= c + 1 && !near; ++nc)
            near = in_bounds(nc, nr) &&
                   boxcell_[static_cast<std::size_t>(nr) * road_w_ + nc] != 0;
    if (!near) return false;
    for (const SweepBox& b : boxes_) {
        const int ax = wx - b.wx, ay = wy - b.wy;
        const int along = (b.dx != 0) ? ax : ay;
        const int across = (b.dx != 0) ? ay : ax;
        if (along > -(kBoxAlongHalf + margin) &&
            along < kBoxAlongHalf + margin &&
            across > -(kBoxAcrossHalf + margin) &&
            across < kBoxAcrossHalf + margin) {
            if (box_wx) *box_wx = b.wx;
            if (box_wy) *box_wy = b.wy;
            if (box_dx) *box_dx = b.dx;
            return true;
        }
    }
    return false;
}

// Persons on the map this tick — the car-side last-metre index. Everyone is
// indexed (a footprint can poke over a cell edge near kerbs and corners);
// the exact box test in ped_in_path keeps ordinary pavement walkers from
// stalling traffic (a car's box never reaches the kerb half of its own
// lane: across-half 14 < the 24 px gap from the 72/24 lane points).
// on_map() excludes corpses/custody/aboard — only live street persons hold
// cars. QA7-01: bucketed by cell (head/next chains over road_peds_) so the
// probe below tests neighbourhood occupants instead of the whole city.
void TrafficSystem::rebuild_road_peds(const EntityStore& entities) {
    const bool tp = perf_enabled();
    const auto t0 = std::chrono::steady_clock::now();
    pedhead_.assign(road_.size(), -1);
    pednext_.clear();
    road_peds_.clear();
    if (road_.empty()) return;
    for (const Entity& e : entities.all()) {
        if (e.kind != EntityKind::Person || !e.on_map()) continue;
        const int c = e.fine_col, r = e.fine_row;
        if (!in_bounds(c, r)) continue;
        const std::size_t cell = static_cast<std::size_t>(r) * road_w_ + c;
        const std::int32_t idx = static_cast<std::int32_t>(road_peds_.size());
        road_peds_.push_back(PedPoint{c * 96 + e.sub_x, r * 96 + e.sub_y});
        pednext_.push_back(pedhead_[cell]);   // push-front: newest first
        pedhead_[cell] = idx;
    }
    if (tp) {
        tperf_.t_peds += tperf_secs(t0);
        tperf_.peds_indexed += static_cast<long long>(road_peds_.size());
    }
}

bool TrafficSystem::ped_in_path(int wx, int wy, int dx, int dy) const {
    const bool tp = perf_enabled();
    if (tp) ++tperf_.pip_calls;
    // Candidate set: persons bucketed in the 3x3 cells around the probe —
    // the box reach (kBoxAlongHalf 24 px) is under one 96-px cell in every
    // direction, so this superset contains EVERY possible hit: the walk
    // below answers byte-identically to the old whole-list scan (any-hit
    // boolean over a candidate superset), at neighbourhood cost (QA7-01;
    // the old flat scan charged ~2,700 tests per probed pixel and was the
    // tutorial-map traffic cliff).
    const int c = wx / 96, r = wy / 96;
    bool scanned = false;
    for (int nr = r - 1; nr <= r + 1; ++nr)
        for (int nc = c - 1; nc <= c + 1; ++nc) {
            if (!in_bounds(nc, nr)) continue;
            std::int32_t i =
                pedhead_[static_cast<std::size_t>(nr) * road_w_ + nc];
            if (i < 0) continue;
            if (tp && !scanned) {
                scanned = true;   // occupied neighbourhood (old prune-pass)
                ++tperf_.pip_scans;
            }
            // ORIENTED along the px step being taken: the car brakes only
            // for persons truly inside its swept corridor (across-half
            // 14 px) — kerb waiters holding 24+ px off the lane line never
            // stall traffic (the union box here deadlocked junctions: held
            // crossers at the far kerb line sat exactly on the box border
            // of passing cars).
            for (; i >= 0; i = pednext_[static_cast<std::size_t>(i)]) {
                if (tp) ++tperf_.pip_tests;
                const PedPoint& p = road_peds_[static_cast<std::size_t>(i)];
                if (point_in_box(p.wx, p.wy, wx, wy, dx, dy)) {
                    last_block_ped_wx_ = p.wx;
                    last_block_ped_wy_ = p.wy;
                    return true;
                }
            }
        }
    return false;
}

std::size_t TrafficSystem::driving_count() const {
    std::size_t n = 0;
    for (const Car& c : cars_)
        if (!c.parked) ++n;
    return n;
}

std::size_t TrafficSystem::spawn_ambient(EntityStore& entities,
                                         const CityGrid& grid, IRng& rng) {
    const int w = static_cast<int>(grid.fine_width());
    const int h = static_cast<int>(grid.fine_height());
    if (w <= 0 || h <= 0) return 0;

    // Spawn candidates: straight directed lane cells (unambiguous heading).
    std::vector<std::uint32_t> lanes;
    lanes.reserve(4096);
    for (const Cell& c : grid.cells()) {
        if (c.type != 0) continue;
        int dx = 0, dy = 0;
        if (lane_direction(c.shape, dx, dy))
            lanes.push_back(pack_cell(c.fine_col, c.fine_row));
    }
    if (lanes.empty()) return 0;

    // 0x53B0A0: the blocks of contents 1..4, 6..18, 39, 42..57.
    std::size_t built_blocks = 0;
    for (std::size_t blk = 0; blk < grid.width() * grid.height(); ++blk) {
        const std::uint32_t z = grid.block_zone(blk);
        if ((z >= 1 && z <= 18 && z != 5) || z == 39 || (z >= 42 && z <= 57)) ++built_blocks;
    }
    const std::size_t target = std::min(built_blocks / 5, kMaxCars);

    // Every vehicle's cell is blocked for spawning.
    std::vector<std::uint8_t> taken(static_cast<std::size_t>(w) * h, 0);
    for (const Entity& e : entities.all()) {
        if (e.kind != EntityKind::Vehicle) continue;
        if (static_cast<int>(e.fine_col) < w && static_cast<int>(e.fine_row) < h)
            taken[static_cast<std::size_t>(e.fine_row) * w + e.fine_col] = 1;
    }

    // Random start + linear probe keeps the spawn COUNT deterministic
    // (min(target, free lanes)) whatever the RNG says — the save loader
    // validates its entity count against a fresh World::load. REDUCTION:
    // a lane cell, where retail starts from a random door point (0x606AF0 ->
    // 0x6071E0 -> 0x607B10).
    std::size_t spawned = 0;
    for (std::size_t n = 0; n < target; ++n) {
        const std::size_t start =
            rng.below(static_cast<std::uint32_t>(lanes.size()));
        std::size_t pick = lanes.size();
        for (std::size_t k = 0; k < lanes.size(); ++k) {
            const std::size_t j =
                (start + k) % lanes.size();
            const int cc = static_cast<int>(lanes[j] & 0xFFFF);
            const int cr = static_cast<int>(lanes[j] >> 16);
            if (!taken[static_cast<std::size_t>(cr) * w + cc]) {
                pick = j;
                break;
            }
        }
        if (pick == lanes.size()) break;   // road net saturated
        const int cc = static_cast<int>(lanes[pick] & 0xFFFF);
        const int cr = static_cast<int>(lanes[pick] >> 16);
        taken[static_cast<std::size_t>(cr) * w + cc] = 1;

        int dx = 0, dy = 0;
        lane_direction(grid.at(cc, cr)->shape, dx, dy);

        Entity e;
        e.kind = EntityKind::Vehicle;
        e.source_section = kAmbientSource;
        e.gang = -1;
        // 0x53B0A0: rand(0x124) % 2. 0 = the van 0x605EB0 (rand(0x21F) % 4
        // picks sprite word 8/16/17/18), else the car 0x5FA0D0 with its type
        // 1 on rand(0x180) % 10 == 0 (0x5FA280; furniture sprite 14, else 9).
        if (rng.next_u32() % 2u == 0) {
            static constexpr std::uint16_t kVan[4] = {8, 16, 17, 18};
            e.raw_tag = 12;
            e.sprite_row = kVan[rng.next_u32() % 4u];
        } else {
            e.raw_tag = 13;
            e.type_index = rng.next_u32() % 10u == 0 ? 1 : 0;
            e.sprite_row = e.type_index == 1 ? 14 : 9;
        }
        e.fine_col = static_cast<std::uint16_t>(cc);
        e.fine_row = static_cast<std::uint16_t>(cr);
        const int lane = lane_point(dx, dy);
        e.sub_x = static_cast<std::int8_t>(dx != 0 ? 48 : lane);
        e.sub_y = static_cast<std::int8_t>(dx != 0 ? lane : 48);
        e.facing = heading_of(dx, dy);
        // The placement roll, 0x610F50 @0x6111F1 (rand tag 0x2EC).
        e.pcore_suppressed = (rng.next_u32() % 7u) == 0;
        entities.add(e);
        ++spawned;
    }
    return spawned;
}

void TrafficSystem::seat_stopped(Car& car, Entity& e) {
    if (in_bounds(car.col, car.row) &&
        occ_at(car.col, car.row) == car.entity_index + 1)
        occ_ref(car.col, car.row) = 0;
    const Cell* c = grid_ ? grid_->at(car.col, car.row) : nullptr;
    if (!c) return;
    switch (c->shape) {   // 0x615B90's switch on cell +41
        case 0: case 8:  e.sub_x = 52; e.sub_y = 48; break;
        case 1: case 9:  e.sub_x = 44; e.sub_y = 48; break;
        case 2: case 10: e.sub_x = 48; e.sub_y = 52; break;
        case 3: case 11: e.sub_x = 48; e.sub_y = 44; break;
        default: break;   // keeps its sub point
    }
}

void TrafficSystem::weekly_stop_reroll(EntityStore& entities, IRng& rng) {
    if (index_dirty_) rebuild_index();
    auto& all = entities.all_mutable();
    for (Car& car : cars_) {
        const bool stop = (rng.next_u32() % 7u) == 0;
        if (car.entity_index >= all.size()) continue;
        Entity& e = all[car.entity_index];
        const bool was = car.stop_bit;
        car.stop_bit = stop;
        if (car.parked) continue;
        if (stop) {
            seat_stopped(car, e);
        } else if (was) {
            // Back on the lane; a taken cell is shared until the car moves off.
            anchor(car, e);
            if (!car.parked && occ_at(car.col, car.row) == 0)
                occ_ref(car.col, car.row) = car.entity_index + 1;
        }
    }
}

bool TrafficSystem::pick_destination(const int* from_col, const int* from_row,
                                     IRng& rng, int& dest_col,
                                     int& dest_row) const {
    if (!grid_) return false;
    const int W5 = static_cast<int>(grid_->fine_width());
    const int H5 = static_cast<int>(grid_->fine_height());
    if (W5 <= 10 || H5 <= 10) return false;
    const auto draw = [&]() { return static_cast<int>(rng.next_u32() & 0x7FFFFFFF); };
    // rng(0x11) % 10 -> the land value threshold; 1 also waives the river.
    static constexpr int kThreshold[10] = {10, 30, 140, 140, 110, 90, 70, 50, 30, 20};
    const int roll = draw() % 10;
    const int threshold = kThreshold[roll];
    const bool any_side = roll == 1;
    bool accepted = false;
    for (int tries = 0; tries < 400; ++tries) {
        if (tries >= 100 && accepted) break;
        int x = 0, y = 0;
        for (int again = 0; again < 64; ++again) {
            x = draw() % (W5 - 10) + 5;   // rng(0x12)
            y = draw() % (H5 - 10) + 5;   // rng(0x12)
            if (!from_col || !from_row || std::abs(x - *from_col) >= 10 ||
                std::abs(y - *from_row) >= 10)
                break;
        }
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                  static_cast<std::uint32_t>(y));
        if (!c) continue;
        const int t = static_cast<std::int8_t>(c->type);
        if (t < 1 || t > 11) continue;
        const Cell* m = c;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
            if (const Cell* mm = grid_->at(c->master_col, c->master_row)) m = mm;
        if (m->works_state != 0 || m->pending_disposal() == 1) continue;
        // 0x60C0D0: from a random side, the first side with a door whose
        // neighbour is on the road net. Sides 0 west, 1 south, 2 north, 3 east.
        const TemplateExits doors = stock_template_exits(c->word_0c);
        static constexpr int kSx[4] = {-1, 0, 0, 1};
        static constexpr int kSy[4] = {0, 1, -1, 0};
        int side = draw() % 4;   // rng(0x13)
        bool found = false;
        for (int k = 0; k < 4 && !found; ++k) {
            const Cell* out = doors[static_cast<std::size_t>(side)] != 0xFF
                                  ? grid_->at(static_cast<std::uint32_t>(x + kSx[side]),
                                              static_cast<std::uint32_t>(y + kSy[side]))
                                  : nullptr;
            if (out && out->type == 0 && (out->attr & 2u) != 0)   // cell +0x28 bit 1
                found = true;
            else
                side = (side + 1) & 3;
        }
        if (!found) continue;
        (void)draw();   // rng(0x13) % 12: the sub point across the door
        const int dc = x + kSx[side], dr = y + kSy[side];
        // 0x606540: the same bank of the river, unless either is on it.
        if (!any_side && from_col && from_row) {
            const int a = river_.side(*from_col, *from_row);
            const int b = river_.side(dc, dr);
            if (a != 0 && b != 0 && a != b) continue;
        }
        accepted = true;
        dest_col = dc;
        dest_row = dr;
        const int lv = c->land_value;
        if (threshold < lv && (draw() & 0xFF) < lv) return true;   // rng(0x11)
    }
    return accepted;
}

void TrafficSystem::trip_target_claims(std::vector<std::uint32_t>& out) const {
    for (const Car& car : cars_)
        if (!car.route.empty()) out.push_back(pack_cell(car.dest_col, car.dest_row));
}

bool TrafficSystem::plan_trip(Car& car, int c, int r, int dx, int dy, IRng& rng) {
    if (!grid_) return false;
    const int fc = car.col, fr = car.row;
    // +0x2C 0x80 / 0x40 / 0x20: a vehicle on the cell, the driven cars'
    // targets and the other ambient cars' trip targets.
    std::vector<std::uint32_t> claims;
    if (tick_entities_)
        for (const Entity& e : tick_entities_->all())
            if (e.kind == EntityKind::Vehicle) claims.push_back(pack_cell(e.fine_col, e.fine_row));
    if (hold_probe_) hold_probe_->target_claims(claims);
    for (const Car& o : cars_)
        if (&o != &car && !o.route.empty()) claims.push_back(pack_cell(o.dest_col, o.dest_row));
    const auto claimed = [&](int x, int y) {
        const std::uint32_t key = pack_cell(x, y);
        return std::find(claims.begin(), claims.end(), key) != claims.end();
    };
    const Cell* car_cell = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    const std::uint8_t facing = heading_of(dx, dy);
    // 0x6121F0's resolve loop: the door (0x606AF0 + 0x60C0D0), its
    // lane point (0x607B10), the parking spiral from it (0x6161E0, a5 = 1, the
    // car's route empty: LABEL_109), until the cell differs from the car's in
    // both column and row and carries no claim.
    CarPos target;
    bool got = false;
    for (int k = 0; k < 8 && !got; ++k) {
        int dc = 0, dr = 0;
        if (!pick_destination(&fc, &fr, rng, dc, dr)) return false;
        CarPos door;
        door.x = dc;
        door.y = dr;
        lane_point_607b10(*grid_, door, rng);
        int sdx = 0, sdy = 0;
        spiral_first_step(facing, car_cell, rng, sdx, sdy);
        int oc = door.x, orow = door.y, lc = door.x, lr = door.y;
        const bool found =
            parking_spiral(*grid_, door.x, door.y, sdx, sdy, claimed, oc, orow, lc, lr);
        target = CarPos{};
        target.x = found ? oc : lc;
        target.y = found ? orow : lr;
        if (found) {   // 0x6161E0's tail: the subs by the found code
            const Cell* t = grid_->at(static_cast<std::uint32_t>(oc), static_cast<std::uint32_t>(orow));
            switch (t ? t->shape : 0xFF) {
                case 0: case 8: target.sub_x = 72; target.sub_y = 24; break;
                case 1: case 9: target.sub_x = 24; target.sub_y = 72; break;
                case 2: case 0xA: target.sub_x = 72; target.sub_y = 72; break;
                case 3: case 0xB: target.sub_x = 24; target.sub_y = 24; break;
                default: break;
            }
        }
        got = target.x != fc && target.y != fr && !claimed(target.x, target.y);
    }
    if (!got) return false;
    // 0x618360 -> 0x5F2F60 from (c, r): the start heading by the cell's code,
    // else the facing; a4 = 0.
    CarPos from;
    from.x = c;
    from.y = r;
    if (c == fc && r == fr && tick_entities_ && car.entity_index < tick_entities_->size()) {
        const Entity& e = tick_entities_->all()[car.entity_index];
        from.sub_x = static_cast<std::uint8_t>(e.sub_x);
        from.sub_y = static_cast<std::uint8_t>(e.sub_y);
    }
    int hdx = 0, hdy = 0;
    route_start_heading(grid_->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r)),
                        facing, from, hdx, hdy);
    CarPlanner planner(*grid_, river_);
    std::vector<CarRouteNode> nodes;
    (void)planner.plan_segment(from, target, 0, hdx, hdy, nodes);
    if (nodes.empty()) return false;
    std::vector<std::pair<int, int>> cells;
    CarPlanner::expand_cells(c, r, nodes, cells);
    car.route.clear();
    car.dest_col = static_cast<std::uint16_t>(target.x);
    car.dest_row = static_cast<std::uint16_t>(target.y);
    // The cells where the path leaves the lane's own flow, next one last.
    for (std::size_t i = cells.size(); i-- > 1;) {
        const int cc = cells[i - 1].first, cr = cells[i - 1].second;
        const int ex = cells[i].first - cc, ey = cells[i].second - cr;
        int fx = 0, fy = 0;
        if (!flow_dir(flow_at(cc, cr), fx, fy) || fx != ex || fy != ey) {
            Car::Waypoint w;
            w.cell = pack_cell(cc, cr);
            w.dx = static_cast<std::int8_t>(ex);
            w.dy = static_cast<std::int8_t>(ey);
            car.route.push_back(w);
        }
    }
    ++plans_made_;
    return true;
}

bool TrafficSystem::choose_exit(Car& car, int c, int r, int& dx, int& dy,
                                IRng& rng, std::uint32_t self) {
    if (car.route.empty() && plan_budget_ > 0) {
        --plan_budget_;
        (void)plan_trip(car, c, r, dx, dy, rng);
    }
    const std::uint32_t here = pack_cell(c, r);
    const std::size_t n = car.route.size();
    for (std::size_t back = 0; back < n && back < 12; ++back) {
        const Car::Waypoint w = car.route[n - 1 - back];
        if (w.cell != here) continue;
        if (flow_at(c + w.dx, r + w.dy) & dir_bit(w.dx, w.dy)) {
            const std::uint32_t occ = occ_at(c + w.dx, r + w.dy);
            if (occ != 0 && occ != self) return false;   // waits for its exit
            car.route.resize(n - 1 - back);
            dx = w.dx;
            dy = w.dy;
            return true;
        }
        break;   // the net changed under the trip
    }
    // Off the trip's cells: it no longer applies.
    car.route.clear();
    return pick_direction(c, r, dx, dy, rng, self);
}

bool TrafficSystem::debug_plan(std::size_t car_index, IRng& rng) {
    if (index_dirty_) rebuild_index();
    if (car_index >= cars_.size()) return false;
    Car& car = cars_[car_index];
    return plan_trip(car, car.col, car.row, car.dx, car.dy, rng);
}

std::size_t TrafficSystem::routed_count() const {
    std::size_t n = 0;
    for (const Car& car : cars_)
        if (!car.route.empty()) ++n;
    return n;
}

std::size_t TrafficSystem::stopped_count() const {
    std::size_t n = 0;
    for (const Car& car : cars_)
        if (car.stop_bit) ++n;
    return n;
}

void TrafficSystem::rebuild_index() {
    index_dirty_ = false;
    road_.clear();
    flow_.clear();
    respawn_.clear();
    road_w_ = road_h_ = 0;
    if (!grid_) {
        occ_.clear();
        return;
    }
    river_ = RiverCourse::from_grid(*grid_);
    road_w_ = static_cast<int>(grid_->fine_width());
    road_h_ = static_cast<int>(grid_->fine_height());
    road_.assign(static_cast<std::size_t>(road_w_) * road_h_, 0);
    flow_.assign(road_.size(), 0);

    // Avenue-band membership from the median shapes themselves (38 = N-S
    // median column of a vertical band, 37 = E-W median row of a horizontal
    // one) — no dependency on the section-2 header records.
    vband_.assign(static_cast<std::size_t>(road_w_ + 4) / 5, 0);
    hband_.assign(static_cast<std::size_t>(road_h_ + 4) / 5, 0);
    std::vector<std::uint8_t>& vband = vband_;
    std::vector<std::uint8_t>& hband = hband_;
    for (const Cell& c : grid_->cells()) {
        if (c.type != 0) continue;
        if (c.shape == 38) vband[c.fine_col / 5] = 1;
        else if (c.shape == 37) hband[c.fine_row / 5] = 1;
    }

    for (const Cell& c : grid_->cells()) {
        if (!drivable(&c)) continue;
        const std::size_t i =
            static_cast<std::size_t>(c.fine_row) * road_w_ + c.fine_col;
        road_[i] = static_cast<std::uint8_t>(0x80u | c.shape);
        std::uint8_t f = shape_entry_dirs(c.shape);
        if (c.shape == 54) {
            // Band-half one-way flow (spec §2.3 merge rules): west half
            // southbound / east half northbound, north half westbound /
            // south half eastbound. Crossing quadrants (in BOTH bands)
            // carry the pair of their quadrant's flows.
            const bool v = vband[c.fine_col / 5] != 0;
            const bool h = hband[c.fine_row / 5] != 0;
            if (v) f |= (c.fine_col % 5 < 2) ? kDirS : kDirN;
            if (h) f |= (c.fine_row % 5 < 2) ? kDirW : kDirE;
            if (!v && !h)   // bandless data (custom maps): stay permissive
                f = kDirE | kDirW | kDirS | kDirN;
        }
        flow_[i] = f;
        int dx = 0, dy = 0;
        if (!flow_dir(f, dx, dy)) continue;   // corners/quadrants: no respawn
        const bool inbound = (c.fine_col == 0 && dx > 0) ||
                             (static_cast<int>(c.fine_col) == road_w_ - 1 && dx < 0) ||
                             (c.fine_row == 0 && dy > 0) ||
                             (static_cast<int>(c.fine_row) == road_h_ - 1 && dy < 0);
        if (inbound) respawn_.push_back(pack_cell(c.fine_col, c.fine_row));
    }
    // The street crossings of the avenue bands. The car router's ray
    // flood 0x5F6880 refuses only a building cell and shapes 20, 41 and
    // >= 0x38 (005F6880.txt:277-283), so a ray runs straight over 54 and the
    // median 37 / 38; it turns only at the merge rows (:289-375: a vertical
    // ray outside the row bands turns west at y%5 == 4 and east at
    // y%5 == 0, a horizontal ray inside a column band turns south on x%5
    // 0..1 and north on 3..4, never on the median). So an east-west street
    // crosses a north-south band on its two lane rows, westbound on
    // y%5 == 4 and eastbound on y%5 == 0 (and a north-south street a row
    // band, southbound on x%5 == 4, northbound on x%5 == 0). Retail's moving
    // cars: 2.0% of samples on the median shapes, all of them across
    // (vehicles_retail_scene1.txt). The recode's net had the median fenced out
    // and 54 one-way along its band only, so every street ended at a band:
    // 37% of trip plans found no lane nearer their door and 52% stopped short
    // of it, and moving cars spent 66-76% of their samples on the bands
    // (retail 23-24%), which held the band kerbs (0x5DC8C0) for thousands of
    // ticks. A crossing starts where the street's lane meets
    // the band's entry edge; the band's own flow is kept, so its cells become
    // two-flow junction cells and the trip planner and choose_exit run there.
    // Reduction: the flood's first-cell gate (a ray's first cell turns right
    // only: `v52`, :198 / :377) is not modelled; the recode's planner is a
    // cell BFS.
    {
        const auto cross = [&](int x, int y, int ex, int ey, int dx, int dy,
                               std::uint8_t median) {
            // (ex, ey): the street's cell on the band's entry edge.
            if (!in_bounds(ex, ey) ||
                road_[static_cast<std::size_t>(ey) * road_w_ + ex] == 0)
                return;
            for (int k = 0; k < 3; ++k, x += dx, y += dy) {
                const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                          static_cast<std::uint32_t>(y));
                // A median takes the crossing on its refuge cells (attr bit 0,
                // the 0x0B rows), the cells DrivingSystem pairs a driver on.
                if (!c || c->type != 0 ||
                    (c->shape != 54 && !(c->shape == median && (c->attr & 1u) != 0)))
                    return;
                const std::size_t i = static_cast<std::size_t>(y) * road_w_ + x;
                if (road_[i] == 0)
                    road_[i] = static_cast<std::uint8_t>(0x80u | c->shape);
                flow_[i] |= dir_bit(dx, dy);
            }
        };
        for (std::size_t b = 0; b < vband.size(); ++b) {
            if (!vband[b]) continue;
            const int x0 = static_cast<int>(b) * 5;
            if (x0 + 4 >= road_w_) continue;
            for (int y = 0; y < road_h_; ++y) {
                if (hband[static_cast<std::size_t>(y / 5)]) continue;
                if (y % 5 == 4) cross(x0 + 3, y, x0 + 4, y, -1, 0, 38);
                else if (y % 5 == 0) cross(x0 + 1, y, x0, y, 1, 0, 38);
            }
        }
        for (std::size_t b = 0; b < hband.size(); ++b) {
            if (!hband[b]) continue;
            const int y0 = static_cast<int>(b) * 5;
            if (y0 + 4 >= road_h_) continue;
            for (int x = 0; x < road_w_; ++x) {
                if (vband[static_cast<std::size_t>(x / 5)]) continue;
                if (x % 5 == 4) cross(x, y0 + 1, x, y0, 0, 1, 37);
                else if (x % 5 == 0) cross(x, y0 + 3, x, y0 + 4, 0, -1, 37);
            }
        }
        // A border cell that gained a crossing flow is no single-flow
        // respawn lane any more.
        respawn_.erase(std::remove_if(respawn_.begin(), respawn_.end(),
                                      [&](std::uint32_t cell) {
                                          int dx = 0, dy = 0;
                                          return !flow_dir(
                                              flow_at(static_cast<int>(cell & 0xFFFF),
                                                      static_cast<int>(cell >> 16)),
                                              dx, dy);
                                      }),
                       respawn_.end());
    }
    // Re-mark occupancy from the bound agents (grid re-anchor keeps cars_).
    occ_.assign(road_.size(), 0);
    for (const Car& car : cars_)
        if (!car.parked && !car.stop_bit && in_bounds(car.col, car.row))
            occ_ref(car.col, car.row) = car.entity_index + 1;
}

void TrafficSystem::anchor(Car& car, Entity& e) {
    car.col = e.fine_col;
    car.row = e.fine_row;
    car.blocked_ticks = 0;
    car.lane = 0;
    const std::uint8_t code = road_at(car.col, car.row);
    car.parked = (code == 0);   // off-roadway vehicles stay parked scenery
    if (!code) return;
    const std::uint8_t flow = flow_at(car.col, car.row);
    int dx = 0, dy = 0;
    if (!flow_dir(flow, dx, dy)) {
        // Corner / crossing-quadrant adoption: keep the current heading when
        // it is one of the cell's legal pair, else the first legal direction
        // (fixed S,N,W,E order keeps loads deterministic).
        if (flow & dir_bit(car.dx, car.dy)) {
            dx = car.dx;
            dy = car.dy;
        } else {
            static const int kD[4][2] = {{0, 1}, {0, -1}, {-1, 0}, {1, 0}};
            dx = 0; dy = 1;
            for (const auto& d : kD)
                if (flow & dir_bit(d[0], d[1])) { dx = d[0]; dy = d[1]; break; }
        }
    }
    car.dx = dx;
    car.dy = dy;
    car.pend_dx = dx;
    car.pend_dy = dy;
    // Adopting onto the roadway: reset stray sub offsets (parked/kerb baked
    // positions) so the car starts centred in its lane band, and face along
    // the lane immediately (baked facings can point anywhere).
    const std::int8_t lane = static_cast<std::int8_t>(lane_point_for(code, dx, dy));
    if (dx != 0) e.sub_y = lane;
    else e.sub_x = lane;
    if (e.sub_x < 0 || e.sub_x > 95) e.sub_x = 48;
    if (e.sub_y < 0 || e.sub_y > 95) e.sub_y = 48;
    e.facing = heading_of(dx, dy);
}

void TrafficSystem::bind(EntityStore& entities, const CityGrid& grid) {
    grid_ = &grid;
    cars_.clear();
    rebuild_index();
    auto& all = entities.all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        // Tag 13 cars and the tag-12 vans (section 14) share the lanes.
        if (e.kind != EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12)) continue;
        if (e.gang >= 0) continue;   // gang vehicles belong to orders/AI
        if (e.source_section == kPoliceSource) continue;  // raid-squad fleet
        Car car;
        car.entity_index = static_cast<std::uint32_t>(i);
        car.speed = car_speed(e.type_index);
        anchor(car, e);
        if (e.pcore_suppressed && !car.parked) {
            car.stop_bit = true;
            seat_stopped(car, e);
        } else if (!car.parked && occ_at(car.col, car.row) == 0) {
            occ_ref(car.col, car.row) = car.entity_index + 1;
        }
        cars_.push_back(car);
    }
}

bool TrafficSystem::pick_direction(int c, int r, int& dx, int& dy, IRng& rng,
                                   std::uint32_t self) const {
    if (perf_enabled()) ++tperf_.pick_calls;
    // Candidate order: straight, right turn, left turn, reverse (right-hand
    // traffic preference at crossings; U-turns only at dead ends). The target
    // cell must be enterable ALONG the candidate direction (flow_ legality:
    // one-way lanes/54 halves only with their flow, corners only along their
    // direction pair) and free of other cars (simple headway at junctions).
    const int sdx = dx, sdy = dy;
    const int cand[4][2] = {
        {sdx, sdy},           // straight
        {-sdy, sdx},          // right (screen axes: rotate cw)
        {sdy, -sdx},          // left
        {-sdx, -sdy},         // reverse
    };
    // Randomize straight-vs-right occasionally so the car explores the net.
    const bool wander = (rng.next_u32() & 7u) == 0;
    for (int k = 0; k < 4; ++k) {
        int i = k;
        if (wander && k == 0) i = 1;
        else if (wander && k == 1) i = 0;
        const int ndx = cand[i][0], ndy = cand[i][1];
        const std::uint8_t flow = flow_at(c + ndx, r + ndy);
        if (!(flow & dir_bit(ndx, ndy))) continue;   // off-road or illegal
        const std::uint32_t occ = occ_at(c + ndx, r + ndy);
        if (occ != 0 && occ != self) continue;
        dx = ndx;
        dy = ndy;
        return true;
    }
    return false;
}

bool TrafficSystem::respawn_at_edge(Car& car, Entity& e, IRng& rng) {
    if (respawn_.empty()) return false;
    for (int t = 0; t < 8; ++t) {
        const std::uint32_t cell =
            respawn_[rng.below(static_cast<std::uint32_t>(respawn_.size()))];
        const int c = static_cast<int>(cell & 0xFFFF);
        const int r = static_cast<int>(cell >> 16);
        if (occ_at(c, r) != 0) continue;
        // Never materialize on top of a pedestrian (border cells are almost
        // always empty; a person there just costs one retry).
        if (!pedhead_.empty() &&
            pedhead_[static_cast<std::size_t>(r) * road_w_ + c] >= 0)
            continue;
        if (in_bounds(car.col, car.row) &&
            occ_ref(car.col, car.row) == car.entity_index + 1)
            occ_ref(car.col, car.row) = 0;
        int dx = 0, dy = 0;
        flow_dir(flow_at(c, r), dx, dy);   // respawn_ holds single-flow cells
        car.lane = 0;
        car.dx = dx;
        car.dy = dy;
        car.pend_dx = dx;
        car.pend_dy = dy;
        car.col = static_cast<std::uint16_t>(c);
        car.row = static_cast<std::uint16_t>(r);
        car.blocked_ticks = 0;
        occ_ref(c, r) = car.entity_index + 1;
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        const int lane = lane_point_for(road_at(c, r), dx, dy);
        e.sub_x = static_cast<std::int8_t>(dx != 0 ? 48 : lane);
        e.sub_y = static_cast<std::int8_t>(dx != 0 ? lane : 48);
        e.facing = heading_of(dx, dy);
        if (perf_enabled()) ++tperf_.edge_respawns;
        return true;
    }
    return false;
}

void TrafficSystem::tick(EntityStore& entities, IRng& rng, int tick_scale) {
    if (!grid_) return;
    if (index_dirty_) rebuild_index();
    if (road_.empty()) return;
    // plan_trip's vehicle claims read this tick's store.
    struct TickStore {
        const EntityStore*& slot;
        ~TickStore() { slot = nullptr; }
    } tick_store{tick_entities_};
    tick_entities_ = &entities;
    // Car-side last-metre hold: index the persons standing on roadway cells
    // once, then no car advances a pixel that would sweep its footprint box
    // over one of them (recode extension — see set_ped_yield; the kerb-wait
    // in movement.cpp is the retail-faithful half of the interaction).
    if (ped_yield_) rebuild_road_peds(entities);
    const bool tp = perf_enabled();
    const auto tick_t0 = std::chrono::steady_clock::now();
    plan_budget_ = 2;   // A queue of new trips spreads over ticks
    // [tperf] blocked-cause classes (counted once per held car-tick).
    enum : int { kBlkNone = 0, kBlkPed, kBlkHeadway, kBlkFlow };
    auto& all = entities.all_mutable();
    for (Car& car : cars_) {
        if (car.entity_index >= all.size()) continue;
        Entity& e = all[car.entity_index];
        const std::uint32_t self = car.entity_index + 1;
        int blk_cause = kBlkNone;

        // External re-position (save restore, debug teleport): re-anchor the
        // agent to the entity — direction from the lane under it.
        if (e.fine_col != car.col || e.fine_row != car.row) {
            if (!car.parked && in_bounds(car.col, car.row) &&
                occ_ref(car.col, car.row) == self)
                occ_ref(car.col, car.row) = 0;
            anchor(car, e);
            if (!car.parked && !car.stop_bit && occ_at(car.col, car.row) == 0)
                occ_ref(car.col, car.row) = self;
        }
        if (car.parked) continue;
        if (car.stop_bit) continue;   // K21 (0x611300 @0x6113B6)

        // Jam breaker: after ~2 s stuck behind a car, try to turn off the
        // queue (keeps junction cycles from deadlocking forever). Mid-cell
        // unstick: the turn applies immediately (no corner elbow here).
        // Pose pivots are gated like moves — swinging the footprint onto a
        // bystander is an overlap even with zero translation.
        // SG9-01: the counter resets ONLY when the pick APPLIES. The old
        // unconditional reset re-armed the stationary-sweep window
        // (kStationarySweepUnits) every failed cycle, so a permanently
        // jammed car sawtoothed blocked_ticks through {0..70} and kept
        // ~25% approach-sweep duty forever — six out-of-phase sawtooths
        // held the (125,119) crossing for six weeks against a kerb-waiting
        // walker (the SG8-01 capture). A car whose pick fails (boxed in)
        // or is ped-vetoed now stays "long-blocked": it retries the pick
        // every tick and projects no sweeps until it actually moves.
        if (car.blocked_ticks > 64) {
            int ndx = car.dx, ndy = car.dy;
            car.route.clear();   // A jammed car drops its trip
            if (pick_direction(car.col, car.row, ndx, ndy, rng, self) &&
                !(ped_yield_ &&
                  ped_in_path(e.fine_col * 96 + e.sub_x,
                              e.fine_row * 96 + e.sub_y, ndx, ndy))) {
                if (ndx != car.dx || ndy != car.dy)
                    car.lane = static_cast<std::int8_t>(
                        turn_lane(car.col, car.row, ndx, ndy, rng));
                // A perpendicular unstick still ahead of the exit leg's lane
                // point takes the corner elbow below (the L geometry of the
                // inserted turn nodes, Route_insertTurnNodes 0x5F31E0): a
                // swing right here tapered the new cross axis diagonally
                // through the corner's kerb quadrant (north at sub y 70 ->
                // east on lane 24 clips quadrant (1,1) of shape 5). Past the
                // lane point, or on a reversal, it swings at once: the taper
                // then stays on that side of the cell.
                const std::uint8_t jc = road_at(e.fine_col, e.fine_row);
                const int jelbow = ((jc & 0x7F) == 54 && car.lane != 0)
                                       ? car.lane
                                       : lane_point_for(jc, ndx, ndy);
                const int jt = car.dx != 0 ? e.sub_x : e.sub_y;
                const int jdir = car.dx != 0 ? car.dx : car.dy;
                const bool perpendicular = (ndx != 0) != (car.dx != 0);
                if (perpendicular && (jdir > 0 ? jt < jelbow : jt > jelbow)) {
                    car.pend_dx = ndx;
                    car.pend_dy = ndy;
                } else {
                    car.dx = ndx;
                    car.dy = ndy;
                    car.pend_dx = ndx;
                    car.pend_dy = ndy;
                }
                car.blocked_ticks = 0;
            } else if (fossil_recycle_ &&
                       car.blocked_ticks > kFossilRecycleUnits &&
                       respawn_at_edge(car, e, rng)) {
                // SG9-02: the pick failed and the car has been boxed in far
                // past any draining-queue timescale — it is a dead-end
                // fossil (its lane's only continuation is illegal, the
                // SG8-01 soil). Retail recycles such a car onto a fresh
                // lane (replaceOnRoute, "traffic is fungible"). respawn_at_edge
                // clears the old occupancy, reseeds the agent on a free
                // inbound border lane and zeroes blocked_ticks; the budget
                // loop below then drives it from there. Population is
                // recycle-in-place (no add/remove — save round-trips hold).
                continue;
            }
        }

        int budget = car.speed * tick_scale;
        bool blocked = false;
        while (budget > 0) {
            // Corner elbow: while a junction exit is pending, hold the entry
            // heading until the travel axis reaches the exit leg's lane
            // point, then swing onto the exit heading — the L geometry of
            // the original's inserted turn nodes (Route_insertTurnNodes
            // 0x5F31E0 corner splice). Right turns stay tight, left turns
            // run wide, and the path never clips the corner cell's kerb
            // quadrant. The elbow is an interior lane point (24/48/72), so a
            // boundary entry always reaches it before the far edge.
            if (car.pend_dx != car.dx || car.pend_dy != car.dy) {
                const std::uint8_t ec = road_at(e.fine_col, e.fine_row);
                const int elbow = ((ec & 0x7F) == 54 && car.lane != 0)
                                      ? car.lane
                                      : lane_point_for(ec, car.pend_dx, car.pend_dy);
                if ((car.dx != 0 ? e.sub_x : e.sub_y) == elbow) {
                    // The swing pivots the footprint: gate it like a move
                    // (a bystander inside the NEW orientation's box would
                    // be swept by the pose flip alone). Hold at the elbow
                    // and retry next tick when blocked.
                    if (ped_yield_ &&
                        ped_in_path(e.fine_col * 96 + e.sub_x,
                                    e.fine_row * 96 + e.sub_y, car.pend_dx,
                                    car.pend_dy)) {
                        blocked = true;
                        blk_cause = kBlkPed;
                        break;
                    }
                    car.dx = car.pend_dx;
                    car.dy = car.pend_dy;
                }
            }
            int x = e.sub_x + car.dx;
            int y = e.sub_y + car.dy;
            int col = e.fine_col, row = e.fine_row;
            bool crossed = false;
            if (x < 0) { x += 96; --col; crossed = true; }
            if (x >= 96) { x -= 96; ++col; crossed = true; }
            if (y < 0) { y += 96; --row; crossed = true; }
            if (y >= 96) { y -= 96; ++row; crossed = true; }
            // Last-metre hold: never advance the footprint over a person on
            // the roadway (queues exactly like a car ahead; the jam breaker
            // above bounds the wait).
            if (ped_yield_ && in_bounds(col, row) &&
                ped_in_path(col * 96 + x, row * 96 + y, car.dx, car.dy)) {
                blocked = true;
                blk_cause = kBlkPed;
                break;
            }
            if (crossed) {
                // Off the map edge: the flow model recycles the car onto a
                // fresh inbound border lane (traffic is fungible — spec §2.7.4).
                if (!in_bounds(col, row) && respawn_at_edge(car, e, rng))
                    break;
                // Entry legality: the next cell must be roadway AND enterable
                // along our heading (one-way lanes/band 54s with the flow,
                // corners along their pair only — medians/pavements have no
                // flow at all). Illegal straight-ahead cells (e.g. the median
                // strip at an avenue crossing, or a cross-flow through lane)
                // force a turn choice at the current cell — at the boundary,
                // so it applies immediately (no room for an elbow leg).
                const std::uint8_t flow = flow_at(col, row);
                if (!(flow & dir_bit(car.dx, car.dy))) {
                    int ndx = car.dx, ndy = car.dy;
                    if (!choose_exit(car, e.fine_col, e.fine_row, ndx, ndy, rng,
                                     self)) {
                        blocked = true;   // boxed in: stay put this tick
                        blk_cause = kBlkFlow;
                        break;
                    }
                    if (ndx != car.dx || ndy != car.dy)
                        car.lane = static_cast<std::int8_t>(
                            turn_lane(e.fine_col, e.fine_row, ndx, ndy, rng));
                    car.dx = ndx;
                    car.dy = ndy;
                    car.pend_dx = ndx;
                    car.pend_dy = ndy;
                    continue;    // retry along the new direction
                }
                // Headway: one car per cell — wait behind the car ahead.
                const std::uint32_t occ = occ_at(col, row);
                if (occ != 0 && occ != self) {
                    blocked = true;
                    blk_cause = kBlkHeadway;
                    break;
                }
                // Entering a new cell: keep to the lane net.
                int ldx = 0, ldy = 0;
                if (flow_dir(flow, ldx, ldy)) {
                    car.dx = ldx;   // adopt the one-way flow (== heading:
                    car.dy = ldy;   //  entry legality already required it)
                    car.pend_dx = ldx;
                    car.pend_dy = ldy;
                } else {
                    // Corner/crossing-quadrant cell: commit to an exit
                    // BEFORE entering; every exit blocked queues the car at
                    // the entry boundary instead (the junction-gated claim
                    // window of the original's reserve step). A car that
                    // sails in exitless ends up swerving at the far kerb
                    // with its cross axis on the pavement half — the one
                    // residual sidewalk-driving path the elbow can't cover.
                    int ndx = car.dx, ndy = car.dy;
                    if (!choose_exit(car, col, row, ndx, ndy, rng, self)) {
                        blocked = true;
                        blk_cause = kBlkFlow;
                        break;
                    }
                    if (ndx != car.dx || ndy != car.dy)   // a turn node
                        car.lane = static_cast<std::int8_t>(
                            turn_lane(col, row, ndx, ndy, rng));
                    car.pend_dx = ndx;
                    car.pend_dy = ndy;
                }
                // Move the occupancy claim to the new cell.
                if (occ_ref(e.fine_col, e.fine_row) == self)
                    occ_ref(e.fine_col, e.fine_row) = 0;
                occ_ref(col, row) = self;
                car.col = static_cast<std::uint16_t>(col);
                car.row = static_cast<std::uint16_t>(row);
                car.blocked_ticks = 0;
                if (tp) ++tperf_.cells_crossed;
            }
            e.sub_x = static_cast<std::int8_t>(x);
            e.sub_y = static_cast<std::int8_t>(y);
            e.fine_col = static_cast<std::uint16_t>(col);
            e.fine_row = static_cast<std::uint16_t>(row);
            // Lane keeping: converge the cross axis onto the lane point
            // (through-lane 54 mid-band 48, kerb/minor lanes 24/72 — the
            // planNextStep/assignLaneOffsets driving offsets) at 1 px per px
            // of travel. Scaling with the movement budget keeps the merge a
            // 45-degree taper at EVERY speed — the old 1 px per TICK nudge
            // left a car that turned at 10X riding the pavement half of the
            // lane for a dozen cells ("cars drive on the sidewalk"). The
            // lane point is interior, so this never crosses a cell edge.
            if (car.pend_dx == car.dx && car.pend_dy == car.dy) {
                const std::uint8_t rc = road_at(col, row);
                const int lane = ((rc & 0x7F) == 54 && car.lane != 0)
                                     ? car.lane
                                     : lane_point_for(rc, car.dx, car.dy);
                int nx2 = e.sub_x, ny2 = e.sub_y;
                if (car.dx != 0) {
                    if (ny2 < lane) ++ny2;
                    else if (ny2 > lane) --ny2;
                } else {
                    if (nx2 < lane) ++nx2;
                    else if (nx2 > lane) --nx2;
                }
                // The merge taper is a SIDEWAYS move the travel-axis ped
                // check above never sees — gate it too, or a car converging
                // onto its lane point can creep into a crossing pedestrian
                // (the 10X footprint-assert leak: ~40 px of cumulative
                // cross drift per master tick).
                if ((nx2 != e.sub_x || ny2 != e.sub_y) &&
                    (!ped_yield_ ||
                     !ped_in_path(col * 96 + nx2, row * 96 + ny2, car.dx,
                                  car.dy))) {
                    e.sub_x = static_cast<std::int8_t>(nx2);
                    e.sub_y = static_cast<std::int8_t>(ny2);
                }
            }
            --budget;
        }
        if (blocked)
            // Saturate (SG9-01): with the reset gated on the pick applying,
            // a permanently boxed-in car accumulates indefinitely; a u16
            // wrap ~2.7 weeks in would pass back through the <=16 window
            // and pulse approach sweeps for a tick. Cap keeps "stopped cars
            // stop sweeping" literal at any horizon; serialization is raw
            // u16 either way (GOCS v13 unchanged).
            car.blocked_ticks = static_cast<std::uint16_t>(
                std::min<int>(car.blocked_ticks + tick_scale, 0xFFFF));
        e.facing = heading_of(car.dx, car.dy);
        if (tp) {
            tperf_.px_applied += car.speed * tick_scale - budget;
            if (blk_cause == kBlkPed) ++tperf_.blk_ped;
            else if (blk_cause == kBlkHeadway) ++tperf_.blk_headway;
            else if (blk_cause == kBlkFlow) ++tperf_.blk_flow;
        }

        const TrafficDebugWindow& dbg = traffic_debug_window();
        if (dbg.on &&
            std::abs(static_cast<int>(e.fine_col) - dbg.col) <= dbg.radius &&
            std::abs(static_cast<int>(e.fine_row) - dbg.row) <= dbg.radius)
            std::fprintf(stderr,
                         "[traffic] id=%08X cell=(%u,%u) shape=%u "
                         "sub=(%d,%d) dir=(%d,%d) pend=(%d,%d) face=%u%s\n",
                         e.id, e.fine_col, e.fine_row,
                         road_at(e.fine_col, e.fine_row) & 0x7F, e.sub_x,
                         e.sub_y, car.dx, car.dy, car.pend_dx, car.pend_dy,
                         e.facing, blocked ? " BLOCKED" : "");
    }
    if (tp) {
        tperf_.t_cars += tperf_secs(tick_t0);
        ++tperf_.ticks;
    }
}

}  // namespace goc::core
