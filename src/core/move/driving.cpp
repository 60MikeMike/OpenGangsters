#include "core/move/driving.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>

#include "core/move/traffic.h"
#include "core/sim/sim_log.h"

namespace goc::core {
namespace {

// Per-abort "[sim] journey abort:" lines (cause/stage/geometry) on
// top of the always-on cause counters. Opt-in like GOC_SND_DEBUG so the
// weekly digest row stays the default soak surface.
bool drive_debug_enabled() {
    static const bool on = []() {
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_DRIVE_DEBUG");
        return len != 0;
#else
        return std::getenv("GOC_DRIVE_DEBUG") != nullptr;
#endif
    }();
    return on;
}

// Directed lane shape -> unit direction (traffic.cpp lane model; duplicated
// file-locally so the ambient system's file stays untouched — the two copies
// pin the SAME spec table).
bool lane_direction(std::uint8_t shape, int& dx, int& dy) {
    switch (shape & 0x7F) {
        case 0: case 8: dx = 0; dy = 1; return true;    // south = +row
        case 1: case 9: dx = 0; dy = -1; return true;   // north = -row
        case 2: case 10: dx = -1; dy = 0; return true;  // west  = -col
        case 3: case 11: dx = 1; dy = 0; return true;   // east  = +col
        default: return false;
    }
}

// Vehicle facing from the unit direction (empirical furniture facing order,
// traffic.cpp: f0 = screen-NW, clockwise; +col = NE, +row = SE).
std::uint8_t heading_of(int dx, int dy) {
    if (dx > 0) return 4;
    if (dx < 0) return 12;
    if (dy > 0) return 8;
    if (dy < 0) return 0;
    return 8;
}

// Right-hand lane band on the cross axis while DRIVING (24/72 mid-asphalt
// points — planNextStep 0x618360 / Route_assignLaneOffsets 0x5F3560).
int lane_point(int dx, int dy) { return (dy > 0 || dx < 0) ? 72 : 24; }

// THE parking pattern of the authored stock (every section-14/15 tag-13
// record on all stock scenes): a STRAIGHT
// lane cell, travel axis 48, cross axis 44/52 — the sub_610F50 road-
// placement table ("0/8 -> lane 52, 1/9 -> 44, 2/A -> 52,
// 3/B -> 44", spec axes transposed). The walk-quadrant plane (section 11)
// puts the kerb line at 48, so 44/52 is 4 px inside the carriageway,
// hugging the kerb — a PARKED car sits at the road edge, while the 24/72
// points are the mid-lane DRIVING offsets (parking there was the "car
// parked in the middle of the road" QA report). Facing along the lane.
// Never junction corners, never boulevard/tram-track 54 cells.
bool lane_park_pose(std::uint8_t shape, int& sub_x, int& sub_y,
                    std::uint8_t& facing) {
    int dx = 0, dy = 0;
    if (!lane_direction(shape, dx, dy)) return false;
    const int band = (dy > 0 || dx < 0) ? 52 : 44;
    sub_x = (dx != 0) ? 48 : band;
    sub_y = (dx != 0) ? band : 48;
    facing = heading_of(dx, dy);
    return true;
}

inline std::uint32_t pack_cell(int c, int r) {
    return (static_cast<std::uint32_t>(r) << 16) |
           static_cast<std::uint32_t>(c & 0xFFFF);
}

int cheb(int ac, int ar, int bc, int br) {
    return std::max(std::abs(ac - bc), std::abs(ar - br));
}

// typeRec+4 walk speed (cars A/C = 3 px/tick, B = 4).
int car_speed(std::uint16_t type_index) { return type_index == 1 ? 4 : 3; }

bool is_car(const Entity& e) {
    return e.kind == EntityKind::Vehicle && e.raw_tag == 13;
}

// The police classes (tags 17..20, World::is_police): the riders World puts
// aboard a squad car and sets down itself.
bool is_police_person(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag >= 17 && e.raw_tag <= 20;
}

// A cell of the ambient lane net, the median refuges (37 / 38 with attr
// bit 0) a street crosses included (TrafficSystem::rebuild_index; 0x5F6880
// drives straight over them). A car caught on one by a save keeps its driver,
// so the load pairs drivers with the same cars as the running game.
bool on_lane_net(const Cell* c) {
    if (TrafficSystem::drivable(c)) return true;
    return c != nullptr && c->type == 0 && (c->shape == 37 || c->shape == 38) &&
           (c->attr & 1u) != 0;
}

}  // namespace

// ---------------------------------------------------------------------------
// Load-time seeding
// ---------------------------------------------------------------------------

std::vector<std::uint32_t> DrivingSystem::legacy_driver_cars(const EntityStore& entities,
                                                            const CityGrid& grid) {
    // The pre-v96 seeding's walk (seed_ambient_drivers): every neutral tag-13 car with no
    // driver link standing on the lane net, in store order; parked scenery had none.
    std::vector<std::uint32_t> cars;
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_car(e) || e.gang >= 0) continue;   // gang cars: garage model
        if (e.driver_index1 != 0) continue;
        if (!on_lane_net(grid.at(e.fine_col, e.fine_row))) continue;
        cars.push_back(static_cast<std::uint32_t>(i));
    }
    return cars;
}

Entity DrivingSystem::legacy_driver(std::uint32_t car_idx, const Entity& car) {
    // The pre-v96 synthetic driver (the buy-vehicle executors' driver pattern, a tag-12
    // walker riding hidden for the car's whole life). Retail has no such person (W4.3).
    Entity d;
    d.id = 0xFDC00000u + car_idx;
    d.kind = EntityKind::Person;
    d.raw_tag = 12;
    d.source_section = kSeedSource;
    d.gang = -1;
    d.fine_col = car.fine_col;
    d.fine_row = car.fine_row;
    d.sub_x = car.sub_x;
    d.sub_y = car.sub_y;
    d.sprite_row = 8;   // walker sprite family {8,16,17,18}; never drawn
    d.aboard = true;
    d.vehicle_index1 = car_idx + 1;
    return d;
}

bool DrivingSystem::ambient_traffic(const Entity& e, const CityGrid& grid) {
    // TrafficSystem::bind's adoption (neutral tag 12 / 13, not the police fleet) less the
    // parked scenery anchor() leaves off the roadway.
    if (e.kind != EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12)) return false;
    if (e.gang >= 0 || e.source_section == TrafficSystem::kPoliceSource) return false;
    return on_lane_net(grid.at(e.fine_col, e.fine_row));
}


bool DrivingSystem::hq_parking_cell(const EntityStore& entities, const CityGrid& grid,
                                    int col, int row, int& out_col, int& out_row) {
    // The +0x2C bits 0x80 / 0x40 / 0x20 (parked / reserved-next / carry claims): the
    // recode's vehicle on the cell.
    std::vector<std::uint32_t> veh_cells;
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Vehicle) veh_cells.push_back(pack_cell(e.fine_col, e.fine_row));
    auto claimed = [&](int c, int r) {
        const std::uint32_t key = pack_cell(c, r);
        return std::find(veh_cells.begin(), veh_cells.end(), key) != veh_cells.end();
    };
    // 0x6161E0 LABEL_109: +0x4A (0 on a new car, 0x60FCA0) -> v55 = 0, v57 = -1.
    int last_c = col, last_r = row;
    return parking_spiral(grid, col, row, 0, -1, claimed, out_col, out_row, last_c, last_r);
}

bool DrivingSystem::retail_car_target(const EntityStore& entities, std::size_t car_index,
                                      int dest_col, int dest_row, IRng& rng,
                                      CarTarget& out) const {
    out = CarTarget{};
    if (!grid_) return false;
    const auto& all = entities.all();
    if (car_index >= all.size()) return false;
    const Entity& car = all[car_index];
    // 0x617090: the car's current cell (+292) code. Off the lane codes the car
    // is off-road (+96 |= 0x40) and retail sets no target (+348 stays pending).
    const Cell* cur = grid_->at(car.fine_col, car.fine_row);
    if (!cur) return false;
    switch (cur->shape) {
        case 0: case 1: case 2: case 3: case 8: case 9: case 0xA: case 0xB: case 0x36:
            break;
        default:
            return false;
    }
    // 0x6161E0 LABEL_109: the first step from +0x4A (the recode's 16-facing
    // car pose: 0 north, n/4 = 4 east, n/2 = 8 south, 3n/4 = 12 west); another
    // facing takes the current cell's code; a code without a direction (0x36)
    // draws rand(0x2F5) & 1 for the axis, then rand(0x2F6) / rand(0x2F7) & 1
    // for the sign (0 -> -1).
    int dx = 0, dy = 0;
    spiral_first_step(car.facing, cur, rng, dx, dy);
    // Claims (+0x2C 0x80 / 0x40 / 0x20): a vehicle on the cell, the other
    // journeys' targets (their cars' +300: 0x618360 / 0x617090 set 0x40, and
    // 0x20 on a mounted car) and, the ambient cars' trip targets
    // (0x618360 from 0x6121F0 sets 0x40 on them too). This car's own old
    // target is cleared first (0x617090), so its journey's is not a claim.
    std::vector<std::uint32_t> claims;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle) claims.push_back(pack_cell(e.fine_col, e.fine_row));
    const auto car1 = static_cast<std::uint32_t>(car_index) + 1;
    for (const Journey& j : journeys_)
        if (j.car1 != car1 &&
            (j.stage == Journey::Stage::Drive || j.stage == Journey::Stage::Alight))
            claims.push_back(pack_cell(j.park_col, j.park_row));
    if (traffic_) traffic_->trip_target_claims(claims);
    auto claimed = [&](int c, int r) {
        const std::uint32_t key = pack_cell(c, r);
        return std::find(claims.begin(), claims.end(), key) != claims.end();
    };
    int fc = dest_col, fr = dest_row, lc = dest_col, lr = dest_row;
    out.found = parking_spiral(*grid_, dest_col, dest_row, dx, dy, claimed, fc, fr, lc, lr);
    if (!out.found) {
        // Retail keeps the last spiral position as the target and runs the
        // door / lane fix-ups 0x60C0D0 / 0x607B10 on it (not ported: a
        // 10,000-step miss).
        out.col = lc;
        out.row = lr;
        return true;
    }
    out.col = fc;
    out.row = fr;
    // 0x6161E0's tail sets the subs from the found cell's code; 0x617090 then
    // runs 0x60C0D0 (a no-op on a type-0 cell) and 0x607B10, which draws
    // rand(0x275) and rand(0x276) for random subs, then (the cell is not code
    // 20) sets the same subs from the code again.
    const Cell* t = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    (void)rng.next_u32();   // rand(0x275)
    (void)rng.next_u32();   // rand(0x276)
    switch (t ? t->shape : 0xFF) {
        case 0: case 8: out.sub_x = 72; out.sub_y = 24; break;
        case 1: case 9: out.sub_x = 24; out.sub_y = 72; break;
        case 2: case 0xA: out.sub_x = 72; out.sub_y = 72; break;
        case 3: case 0xB: out.sub_x = 24; out.sub_y = 24; break;
        default: break;
    }
    return true;
}

std::size_t DrivingSystem::seed_gang_garages(
    EntityStore& entities, const CityGrid& grid,
    const std::vector<GangDef>& gangs, const std::vector<int>& stock_counts,
    int min_garage, bool model_zero, bool hq_spiral) {
    std::size_t spawned = 0;
    // Cells already carrying a vehicle are not parking candidates.
    std::vector<std::uint32_t> veh_cells;
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Vehicle)
            veh_cells.push_back(pack_cell(e.fine_col, e.fine_row));
    auto occupied = [&](int c, int r) {
        const std::uint32_t key = pack_cell(c, r);
        for (std::uint32_t v : veh_cells)
            if (v == key) return true;
        return false;
    };
    for (std::size_t g = 0; g < gangs.size(); ++g) {
        const GangDef& gd = gangs[g];
        if (!gd.active || gd.hq_col < 0 || gd.hq_row < 0) continue;
        // Already-authored gang cars count toward the garage.
        int have = 0;
        for (const Entity& e : entities.all())
            if (is_car(e) && e.gang == static_cast<int>(g)) ++have;
        int want = (g < stock_counts.size()) ? stock_counts[g] : 0;
        if (want < min_garage) want = min_garage;   // staged task-46 top-up (min garage)
        if (want > 10) want = 10;    // sections 6-9 authored ceiling
        int need = want - have;
        auto place = [&](int c, int r, int sx, int sy, std::uint8_t face) {
            Entity e;
            e.id = 0xFDA00000u + static_cast<std::uint32_t>(g * 16 + spawned);
            e.kind = EntityKind::Vehicle;
            e.raw_tag = 13;
            e.source_section = kSeedSource;
            e.gang = static_cast<int>(g);
            e.type_index = static_cast<std::uint16_t>(model_zero ? 0 : need % 3);
            e.sprite_row = (e.type_index == 0) ? 9 : (e.type_index == 1) ? 14 : 13;
            e.fine_col = static_cast<std::uint16_t>(c);
            e.fine_row = static_cast<std::uint16_t>(r);
            e.sub_x = static_cast<std::int8_t>(sx);
            e.sub_y = static_cast<std::int8_t>(sy);
            e.facing = face;
            entities.add(e);
            veh_cells.push_back(pack_cell(c, r));
            ++spawned;
            --need;
        };
        // Y4 (GEN-ROSTER-B (3)): a generated city's starting cars, as 0x6CC190's first loop
        // parks each new 0x168 car: vt+0x3C (0x5FA380 -> 0x614E10) with the command's +0x2D0,
        // the HQ position (0x6566A0 L890), whose 0x6161E0 spiral picks the cell; 0x614E10
        // then sets the subs and +0x4A by the lane code (0/8 (52, 48) n/2, 1/9 (44, 48) 0,
        // 2/A (48, 52) 3n/4, 3/B (48, 44) n/4: lane_park_pose's pose) and the cell's bit 0x80.
        // No cell in 10,000 steps (retail parks off the walk's end): the lane berth (CHOICE).
        while (hq_spiral && need > 0) {
            int c = 0, r = 0;
            if (!hq_parking_cell(entities, grid, gd.hq_col, gd.hq_row, c, r)) break;
            const Cell* cell = grid.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
            int sx = 0, sy = 0;
            std::uint8_t face = 0;
            lane_park_pose(cell->shape, sx, sy, face);
            place(c, r, sx, sy, face);
        }
        // Berths: deterministic spiral around the HQ over STRAIGHT lane
        // cells, parked at the kerb-side band facing along the lane — the
        // authored stock's exact pattern (every section-14/15 tag-13
        // record: lane cell, subs {48, 44|52}, facing = lane heading; the
        // original parks bought cars at the HQ road node, task 46
        // §9-46). Kerb bulbs, medians and boulevard 54 cells are NOT berths.
        for (int rad = 1; rad <= 12 && need > 0; ++rad) {
            for (int dy = -rad; dy <= rad && need > 0; ++dy) {
                for (int dx = -rad; dx <= rad && need > 0; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad)
                        continue;
                    const int c = gd.hq_col + dx, r = gd.hq_row + dy;
                    const Cell* cell =
                        (c >= 0 && r >= 0)
                            ? grid.at(static_cast<std::uint32_t>(c),
                                      static_cast<std::uint32_t>(r))
                            : nullptr;
                    if (!TrafficSystem::drivable(cell)) continue;
                    int sx = 0, sy = 0;
                    std::uint8_t face = 0;
                    if (!lane_park_pose(cell->shape, sx, sy, face))
                        continue;   // corners / boulevard 54: no berth
                    if (occupied(c, r)) continue;
                    place(c, r, sx, sy, face);
                }
            }
        }
    }
    return spawned;
}

// ---------------------------------------------------------------------------
// Binding (transient state rebuild — load + save-restore)
// ---------------------------------------------------------------------------

const char* DrivingSystem::abort_cause_name(int cause) {
    static const char* kNames[kAbortCauseCount] = {
        "rider-lost", "car-lost",         "walk-overdue",
        "trip-overdue", "walk-unroutable", "stale-ids"};
    return (cause >= 0 && cause < kAbortCauseCount) ? kNames[cause] : "?";
}

bool DrivingSystem::debug_enabled() { return drive_debug_enabled(); }

void DrivingSystem::count_abort(int cause, const Journey& j,
                                const EntityStore& entities) {
    ++journeys_aborted;
    if (cause >= 0 && cause < kAbortCauseCount) ++abort_causes[cause];
    if (!drive_debug_enabled()) return;
    const auto& all = entities.all();
    const Entity* p =
        (j.person1 > 0 && j.person1 <= all.size()) ? &all[j.person1 - 1] : nullptr;
    const Entity* car =
        (j.car1 > 0 && j.car1 <= all.size()) ? &all[j.car1 - 1] : nullptr;
    sim_log("journey abort: %s stage %d age %d person (%d,%d) car (%d,%d) "
            "dest (%u,%u) route-left %zu",
            abort_cause_name(cause), static_cast<int>(j.stage), j.ticks,
            p ? p->fine_col : -1, p ? p->fine_row : -1,
            car ? car->fine_col : -1, car ? car->fine_row : -1, j.dest_col,
            j.dest_row, j.route.size());
}

void DrivingSystem::bind(EntityStore& entities, const CityGrid& grid) {
    grid_ = &grid;
    route_dirty_ = true;
    journeys_.clear();
    journeys_started = journeys_completed = journeys_aborted = 0;
    journeys_recalled = 0;
    for (int c = 0; c < kAbortCauseCount; ++c) abort_causes[c] = 0;
    driverless_moves = 0;
    rebuild_road_index();

    auto& all = entities.all_mutable();
    // Bindings are transient: reset (the v13 overlay restores the journeys' riders).
    // AMBIENT-DRIVERS (GOCS v96): no driver is paired with the ambient traffic;
    // retail's 0x53B0A0 cars carry no person and move themselves (0x7125C0).
    for (Entity& e : all) {
        if (e.kind == EntityKind::Person) {
            e.aboard = false;
            e.vehicle_index1 = 0;
        } else if (e.kind == EntityKind::Vehicle) {
            e.driver_index1 = 0;
        }
    }
    // The cars a person drives: the gang fleets and the parked neutral cars. The
    // raid-squad police fleet is driven by the squad ride and never sampled for driverless
    // moves (it only ever moves under its ride journey's driver); the ambient traffic
    // moves itself and is not ours either.
    veh_indices_.clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_car(e) || e.source_section == TrafficSystem::kPoliceSource) continue;
        if (ambient_traffic(e, grid)) continue;
        veh_indices_.push_back(static_cast<std::uint32_t>(i));
    }
    veh_prev_pos_.assign(veh_indices_.size(), 0xFFFFFFFFu);
}

void DrivingSystem::heal_parked_gang_cars(EntityStore& entities) {
    // Self-heal parked GANG cars (garage berths + journey endings restored
    // from a save, incl. pre-fix saves that left cars on junction corners
    // or the boulevard tram cells): enforce the kerb pose, snapping the
    // stranded ones to the nearest free lane berth. SG5-02 root cause #1:
    // this used to run INSIDE bind(), where every driver binding had just
    // been reset — a mid-journey gang car (driving pose, driver restored
    // only by the v13 overlay a few lines later) read as "parked" and was
    // force-kerbed ~20 px off its true position on EVERY load, so the
    // replay diverged from the continuous timeline on the first tick.
    // Callers now run it AFTER the journey overlay (loader) / after the
    // garage seeding (fresh boot), when driver_index1 is authoritative.
    auto& all = entities.all_mutable();
    for (std::uint32_t vi : veh_indices_) {
        Entity& car = all[vi];
        if (car.gang < 0 || !car.alive || car.driver_index1 != 0) continue;
        if (!finalize_park(car)) (void)snap_car_legal(entities, car);
    }
    // Ride (ledger2 row 5): the raid-squad police fleet + the
    // riders' aboard flags round-trip through the v13 (journey/entity) and
    // v20 (squad registry) layers, so a mid-ride load RESUMES the ride
    // coherently — nothing to heal here. (Police cars are excluded from
    // veh_indices_ above by construction, so the gang-car kerb pass never
    // touches them either.)
}

void DrivingSystem::rebuild_road_index() {
    route_dirty_ = false;
    road_.clear();
    road_w_ = road_h_ = 0;
    if (!grid_) return;
    road_w_ = static_cast<int>(grid_->fine_width());
    road_h_ = static_cast<int>(grid_->fine_height());
    road_.assign(static_cast<std::size_t>(road_w_) * road_h_, 0);
    // The car route BFS 0x5F6880 (L266-273) refuses only a building cell and
    // shapes 20, 41 and >= 0x38, so retail's cars cross a boulevard through
    // its median (shapes 37..39) where the road runs over it. The ambient
    // whitelist (TrafficSystem::drivable) fences the medians out, which cut
    // every east-west road at the boulevard columns (Scene1: 157 and 177), so a
    // journey could not reach the city's east. The router takes the median
    // cells that carry the road-net bit (attr bit 1, the crossings) as
    // drive-through cells, never park spots (lane_direction refuses them).
    // Reduction: retail's other admitted shapes stay out (no recode car route
    // needs them, and the one-way merge rules of 0x5F6880 are not ported).
    for (const Cell& c : grid_->cells()) {
        const bool crossing = c.type == 0 && c.shape >= 37 && c.shape <= 39 &&
                              (c.attr & 2u) != 0;
        if (TrafficSystem::drivable(&c) || crossing)
            road_[static_cast<std::size_t>(c.fine_row) * road_w_ +
                  c.fine_col] = static_cast<std::uint8_t>(0x80u | c.shape);
    }
    river_ = RiverCourse::from_grid(*grid_);   // (0x606540 table)
}

// ---------------------------------------------------------------------------
// Route planning (retail's planner 0x5F2F60, at boarding)
// ---------------------------------------------------------------------------

void DrivingSystem::target_claims(std::vector<std::uint32_t>& out) const {
    for (const Journey& j : journeys_)
        if (j.stage == Journey::Stage::Drive || j.stage == Journey::Stage::Alight)
            out.push_back(pack_cell(j.park_col, j.park_row));
}

void DrivingSystem::plan_route(Journey& j, EntityStore& entities, IRng& rng) {
    if (TrafficSystem::perf_enabled()) ++dperf_.plan_calls;
    auto& all = entities.all_mutable();
    const Entity& car = all[j.car1 - 1];
    const int cc = car.fine_col, cr = car.fine_row;
    j.route.clear();
    j.park_col = static_cast<std::uint16_t>(cc);
    j.park_row = static_cast<std::uint16_t>(cr);
    // 0x617010 / 0x617090: the target +0x12C (the parking spiral from the
    // order's destination). The off-road arm sets none: the car stays.
    CarTarget t;
    const bool has_target =
        retail_car_target(entities, j.car1 - 1, j.dest_col, j.dest_row, rng, t);
    std::vector<std::pair<int, int>> cells;
    if (has_target && grid_) {
        // 0x618360 (from 0x6121F0, route exhausted with the target not
        // reached): the start heading from the car's cell code (else its
        // facing), then 0x5F2F60 from the car's Pos6 to +0x12C, a4 = 0.
        CarPos from;
        from.x = cc;
        from.y = cr;
        from.sub_x = static_cast<std::uint8_t>(car.sub_x);
        from.sub_y = static_cast<std::uint8_t>(car.sub_y);
        int dx = 0, dy = 0;
        route_start_heading(grid_->at(static_cast<std::uint32_t>(cc), static_cast<std::uint32_t>(cr)),
                            car.facing, from, dx, dy);
        CarPos to;
        to.x = t.col;
        to.y = t.row;
        to.sub_x = t.sub_x;
        to.sub_y = t.sub_y;
        if (from.x != to.x || from.y != to.y) {
            CarPlanner planner(*grid_, river_);
            std::vector<CarRouteNode> nodes;
            (void)planner.plan_segment(from, to, 0, dx, dy, nodes);
            if (TrafficSystem::perf_enabled()) dperf_.plan_pops += planner.last_flood_pops;
            if (!nodes.empty()) {
                CarPlanner::expand_cells(cc, cr, nodes, cells);
                j.park_col = static_cast<std::uint16_t>(to.x);
                j.park_row = static_cast<std::uint16_t>(to.y);
            }
        }
    }
    if (cells.empty()) cells.emplace_back(cc, cr);
    // j.route runs reversed: back() = the first target (the car's own cell).
    for (auto it = cells.rbegin(); it != cells.rend(); ++it)
        j.route.push_back(pack_cell(it->first, it->second));
}

// ---------------------------------------------------------------------------
// The order-travel hook (0x4BFE00)
// ---------------------------------------------------------------------------

bool DrivingSystem::riding(std::size_t person_index) const {
    const std::uint32_t p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (const Journey& j : journeys_)
        if (j.person1 == p1) return true;
    return false;
}

void DrivingSystem::end_ride(EntityStore& entities, std::size_t person_index,
                             MovementSystem& movement) {
    const auto p1 = static_cast<std::uint32_t>(person_index) + 1;
    auto& all = entities.all_mutable();
    for (std::size_t k = 0; k < journeys_.size(); ++k) {
        const Journey& j = journeys_[k];
        if (j.person1 != p1) continue;
        if (j.car1 > 0 && j.car1 <= all.size() && all[j.car1 - 1].driver_index1 == p1)
            all[j.car1 - 1].driver_index1 = 0;
        all[person_index].vehicle_index1 = 0;
        all[person_index].aboard = false;
        movement.cancel_goto(person_index);
        journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
        return;
    }
}

bool DrivingSystem::cancel_stale_fetch(std::size_t person_index,
                                       std::uint16_t dest_col,
                                       std::uint16_t dest_row,
                                       EntityStore& entities,
                                       MovementSystem& movement) {
    const auto p1 = static_cast<std::uint32_t>(person_index) + 1;
    for (std::size_t k = 0; k < journeys_.size(); ++k) {
        Journey& j = journeys_[k];
        if (j.person1 != p1) continue;
        if (j.stage != Journey::Stage::WalkToCar) return false;  // committed
        if (j.dest_col == dest_col && j.dest_row == dest_row)
            return false;   // this order's own fetch: keep walking to it
        auto& all = entities.all_mutable();
        if (j.person1 <= all.size()) all[j.person1 - 1].vehicle_index1 = 0;
        if (j.car1 > 0 && j.car1 <= all.size() &&
            all[j.car1 - 1].driver_index1 == p1)
            all[j.car1 - 1].driver_index1 = 0;   // release the reservation
        movement.cancel_goto(person_index);
        ++journeys_recalled;
        if (drive_debug_enabled())
            sim_log("journey recall: #%zu fetch for (%u,%u) dropped "
                    "(re-tasked to (%u,%u))",
                    person_index, j.dest_col, j.dest_row, dest_col, dest_row);
        journeys_.erase(journeys_.begin() + static_cast<std::ptrdiff_t>(k));
        return true;
    }
    return false;
}

bool DrivingSystem::maybe_start_journey(EntityStore& entities,
                                        std::size_t person_index,
                                        std::uint16_t dest_col,
                                        std::uint16_t dest_row,
                                        MovementSystem& movement) {
    if (!grid_) return false;
    if (route_dirty_) rebuild_road_index();
    auto& all = entities.all_mutable();
    if (person_index >= all.size()) return false;
    Entity& p = all[person_index];
    // RAID-RECLASS stage 3: a command held standing keeps his goals, his rides
    // with them (0x4616D0 skips class 30); the escorted man does not drive.
    if (p.kind != EntityKind::Person || !p.on_map() || (p.arrested && !p.held_standing))
        return false;
    if (p.gang < 0) return false;   // civilians own no cars
    if (riding(person_index)) return false;
    if (dest_col == 0xFFFF) return false;

    // The person's car (retail person+0xAC / +0x154), staged: the nearest
    // free gang car within kFetchDistCells (the schedule's team-car attach
    // as a proximity pick — no destination-dependent filter: retail tests
    // ITS car against the destination, below).
    // Candidates must be REACHABLE on foot — a car whose kerb ring
    // sits in another walk component (bridge-cut riverbank, fenced yard)
    // used to start a journey whose walk leg could only give-up/re-issue
    // until the watchdog killed it. The component check is O(1); the
    // boarding spot the walk leg targets is resolved per candidate the
    // same way the walk leg does below.
    const auto board_spot = [&](const Entity& c, int& wc, int& wr) {
        wc = c.fine_col;
        wr = c.fine_row;
        if (movement.walkable(wc, wr)) return true;
        for (int rad = 1; rad <= 2; ++rad)
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(c.fine_col + dx, c.fine_row + dy)) {
                        wc = c.fine_col + dx;
                        wr = c.fine_row + dy;
                        return true;
                    }
                }
        return false;
    };
    // The walk leg starts from the person's own (possibly stepped-out)
    // walkable anchor; off-pavement starts resolve like the pocket exit.
    int pc = p.fine_col, pr = p.fine_row;
    if (!movement.walkable(pc, pr)) {
        bool out = false;
        for (int rad = 1; rad <= 2 && !out; ++rad)
            for (int dy = -rad; dy <= rad && !out; ++dy)
                for (int dx = -rad; dx <= rad && !out; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(p.fine_col + dx, p.fine_row + dy)) {
                        pc = p.fine_col + dx;
                        pr = p.fine_row + dy;
                        out = true;
                    }
                }
        if (!out) return false;   // sealed building: the executor handles it
    }
    std::size_t best_car = SIZE_MAX;
    int best_d = kFetchDistCells + 1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& c = all[i];
        if (!is_car(c) || !c.alive) continue;
        if (c.gang != p.gang) continue;
        if (c.driver_index1 != 0) continue;   // taken / reserved
        const int fetch = cheb(p.fine_col, p.fine_row, c.fine_col, c.fine_row);
        if (fetch >= best_d) continue;
        int wc = 0, wr = 0;
        if (!board_spot(c, wc, wr)) continue;         // no kerb to stand on
        if (!movement.reachable(pc, pr, wc, wr)) continue;
        best_car = i;
        best_d = fetch;
    }
    if (best_car == SIZE_MAX) return false;   // no car: walk (0x4BFE00 :+0)
    Entity& car = all[best_car];

    // The 0x4BFE00 gate (disasm 0x4BFE14..0x4BFE9C). Fine-unit deltas from
    // the destination (sub_60AC90 / sub_60ACC0: 96*dcell - sub + sub'); the
    // destination is taken at its cell centre (sub 48). The order executors
    // hand in the walk anchor beside a built target — retail's execs do the
    // same: 21 of the 26 0x4C5810 callers turn a built target into its
    // street door (0x607530 / 0x6071E0) before BeginTravel, so the
    // built-cell short-circuit only applies to unconverted targets.
    if (!vehicle_wanted(p, car, dest_col, dest_row)) return false;   // walk

    Journey j;
    j.person1 = static_cast<std::uint32_t>(person_index) + 1;
    j.car1 = static_cast<std::uint32_t>(best_car) + 1;
    j.dest_col = dest_col;
    j.dest_row = dest_row;
    // No route here. Retail sets the car's target when the driver
    // boards (0x4C3DD0 @0x4C457D -> 0x617010) and plans to it (0x618360 ->
    // 0x5F2F60): plan_route at the Board stage's end.

    // Step out of a building first (the executors' pocket-ring exit) — onto
    // the walkable anchor the candidate scan validated reachability from.
    if (!movement.walkable(p.fine_col, p.fine_row)) {
        p.fine_col = static_cast<std::uint16_t>(pc);
        p.fine_row = static_cast<std::uint16_t>(pr);
        p.sub_x = 48;
        p.sub_y = 48;
    }
    // Walk leg to the car (0x4BFEE0's walk-to-door) — the boarding spot the
    // candidate scan resolved (car cell, or its kerb ring).
    int wc = 0, wr = 0;
    if (!board_spot(car, wc, wr)) return false;
    movement.ensure_agent(person_index);
    if (!movement.order_goto(person_index, wc, wr)) return false;

    // Reservation = the schedule's car-to-team attach (flags84|=4 on buy):
    // the car is assigned before anyone sits in it.
    car.driver_index1 = j.person1;
    p.vehicle_index1 = j.car1;
    journeys_.push_back(std::move(j));
    ++journeys_started;
    return true;
}

// The 0x4BFE00 gate above, and the police squad's move 0x744A70 (disasm
// 0x744A84..0x744B0C), which is the same test: a vehicle goal when the car is
// more than 1800 fine units (0x708) from the destination on an axis (unless the
// destination is a building the walker already stands within 1800 of), or when
// walker and destination are on opposite river banks (0x606670); else a walk.
bool DrivingSystem::vehicle_wanted(const Entity& p, const Entity& car, int dest_col,
                                   int dest_row) const {
    if (!grid_) return false;
    const auto dx_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_col) - dest_col) -
                        48 + e.sub_x);
    };
    const auto dy_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_row) - dest_row) -
                        48 + e.sub_y);
    };
    const Cell* dcell = grid_->at(static_cast<std::uint32_t>(dest_col),
                                   static_cast<std::uint32_t>(dest_row));
    const bool dest_built = dcell && dcell->type >= 1 && dcell->type <= 11;
    const bool near_target = dest_built && dx_from_dest(p) <= kDriveDistUnits &&
                             dy_from_dest(p) <= kDriveDistUnits;
    bool drive = false;
    if (!near_target && (dx_from_dest(car) > kDriveDistUnits ||
                         dy_from_dest(car) > kDriveDistUnits))
        drive = true;   // the car is far from the destination: vehicle goal
    // 0x606670 (sub_408A3F): opposite river banks -> vehicle goal.
    if (!drive && river_.opposite_banks(p.fine_col, p.fine_row, dest_col,
                                        dest_row))
        drive = true;
    return drive;
}

bool DrivingSystem::start_squad_ride(EntityStore& entities,
                                     std::size_t person_index,
                                     std::size_t car_index,
                                     std::uint16_t dest_col,
                                     std::uint16_t dest_row,
                                     MovementSystem& movement) {
    if (!grid_) return false;
    if (route_dirty_) rebuild_road_index();
    auto& all = entities.all_mutable();
    if (person_index >= all.size() || car_index >= all.size()) return false;
    Entity& p = all[person_index];
    Entity& car = all[car_index];
    if (p.kind != EntityKind::Person || !p.on_map()) return false;
    if (!is_car(car) || !car.alive) return false;
    if (car.driver_index1 != 0) return false;   // already reserved/driven
    if (riding(person_index)) return false;
    if (dest_col == 0xFFFF) return false;

    Journey j;
    j.person1 = static_cast<std::uint32_t>(person_index) + 1;
    j.car1 = static_cast<std::uint32_t>(car_index) + 1;
    j.dest_col = dest_col;
    j.dest_row = dest_row;
    // No gang/distance gate - retail spawns + rides the police car
    // UNCONDITIONALLY (0x4F73D0). The route is planned when the
    // leader boards (plan_route: retail's target spiral from the site, then
    // 0x5F2F60), as for every journey; the BFS park-cell search within
    // Chebyshev 40 and its "park = the car's own cell -> no ride" guard are
    // gone with it.

    // The leader walks to the car's kerb ring (0x4BFEE0 walk-to-door) — the
    // precinct fleet car is parked a few cells from the muster anchor, so
    // this is the short "boards visibly" beat. Off-pavement / stepped-out
    // starts resolve like the gang fetch's pocket exit.
    int pc = p.fine_col, pr = p.fine_row;
    if (!movement.walkable(pc, pr)) {
        bool out = false;
        for (int rad = 1; rad <= 2 && !out; ++rad)
            for (int dy = -rad; dy <= rad && !out; ++dy)
                for (int dx = -rad; dx <= rad && !out; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(p.fine_col + dx, p.fine_row + dy)) {
                        pc = p.fine_col + dx;
                        pr = p.fine_row + dy;
                        out = true;
                    }
                }
        if (!out) return false;
        p.fine_col = static_cast<std::uint16_t>(pc);
        p.fine_row = static_cast<std::uint16_t>(pr);
        p.sub_x = 48;
        p.sub_y = 48;
    }
    int wc = car.fine_col, wr = car.fine_row;
    if (!movement.walkable(wc, wr)) {
        bool found = false;
        for (int rad = 1; rad <= 2 && !found; ++rad)
            for (int dy = -rad; dy <= rad && !found; ++dy)
                for (int dx = -rad; dx <= rad && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (movement.walkable(car.fine_col + dx,
                                          car.fine_row + dy)) {
                        wc = car.fine_col + dx;
                        wr = car.fine_row + dy;
                        found = true;
                    }
                }
        if (!found) return false;
    }
    movement.ensure_agent(person_index);
    if (!movement.order_goto(person_index, wc, wr)) return false;

    car.driver_index1 = j.person1;   // reserve the fleet car for this ride
    p.vehicle_index1 = j.car1;
    journeys_.push_back(std::move(j));
    ++journeys_started;
    return true;
}

// ---------------------------------------------------------------------------
// Journey machine
// ---------------------------------------------------------------------------

bool DrivingSystem::finalize_park(Entity& car) const {
    // Kerb-side settle (the authored stock's pose): straight lane cell,
    // travel axis 48, cross axis at the right-hand 24/72 band, facing along
    // the lane. Junction corners / boulevard 54 cells are not park spots.
    const std::uint8_t code = road_at(car.fine_col, car.fine_row);
    if (code == 0) return false;
    int sx = 0, sy = 0;
    std::uint8_t face = 0;
    if (!lane_park_pose(code & 0x7F, sx, sy, face)) return false;
    car.sub_x = static_cast<std::int8_t>(sx);
    car.sub_y = static_cast<std::int8_t>(sy);
    car.facing = face;
    return true;
}

bool DrivingSystem::snap_car_legal(EntityStore& entities, Entity& car) const {
    // Stranded car (aborted/overdue journey ended off the lane net): pull it
    // to the nearest FREE straight-lane cell so it never blocks a junction
    // or sits on the boulevard tram tracks.
    for (int rad = 0; rad <= 6; ++rad) {
        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int c = car.fine_col + dx, r = car.fine_row + dy;
                const std::uint8_t code = road_at(c, r);
                if (code == 0) continue;
                int sx = 0, sy = 0;
                std::uint8_t face = 0;
                if (!lane_park_pose(code & 0x7F, sx, sy, face)) continue;
                bool taken = false;
                for (const Entity& v : entities.all()) {
                    if (&v == &car) continue;
                    if (v.kind != EntityKind::Vehicle) continue;
                    if (v.fine_col == c && v.fine_row == r) {
                        taken = true;
                        break;
                    }
                }
                if (taken) continue;
                car.fine_col = static_cast<std::uint16_t>(c);
                car.fine_row = static_cast<std::uint16_t>(r);
                car.sub_x = static_cast<std::int8_t>(sx);
                car.sub_y = static_cast<std::int8_t>(sy);
                car.facing = face;
                return true;
            }
        }
    }
    return false;
}

void DrivingSystem::stamp_prev_pos(std::uint32_t entity_index,
                                   const Entity& car) {
    for (std::size_t k = 0; k < veh_indices_.size(); ++k) {
        if (veh_indices_[k] != entity_index) continue;
        if (k < veh_prev_pos_.size())
            veh_prev_pos_[k] =
                (static_cast<std::uint32_t>(car.fine_col * 96 + car.sub_x)
                 << 16) |
                static_cast<std::uint32_t>((car.fine_row * 96 + car.sub_y) &
                                           0xFFFF);
        return;
    }
}

void DrivingSystem::alight(Journey& j, EntityStore& entities,
                           MovementSystem& movement) {
    auto& all = entities.all_mutable();
    Entity& car = all[j.car1 - 1];
    Entity& p = all[j.person1 - 1];
    // Park the CAR first: settle onto the kerb-side lane band; a car left
    // off the straight lanes (aborted mid-corner / watchdog) or on a berth
    // another car already claimed snaps to the nearest free lane berth.
    bool stacked = false;
    for (const Entity& v : all) {
        if (&v == &car || v.kind != EntityKind::Vehicle) continue;
        // Moving traffic is not a berth: a driven car, or the ambient traffic, which
        // holds no parked claim (0x6121F0 case 2 tests and sets the cell's +0x2C bit
        // 0x80 only when a car parks). AMBIENT-DRIVERS: the ambient cars have
        // no driver to test.
        if (v.driver_index1 != 0 || (grid_ && ambient_traffic(v, *grid_))) continue;
        if (v.fine_col == car.fine_col && v.fine_row == car.fine_row) {
            stacked = true;
            break;
        }
    }
    if (!finalize_park(car) || stacked) (void)snap_car_legal(entities, car);
    stamp_prev_pos(j.car1 - 1, car);
    // Goal-10 phase 3: setPos(vehicle->pos) — restore at the parked car,
    // stepping to the kerb when the car stands on the roadway.
    int pc = car.fine_col, pr = car.fine_row;
    bool kerb = false;
    for (int rad = 1; rad <= 2 && !kerb; ++rad)
        for (int dy = -rad; dy <= rad && !kerb; ++dy)
            for (int dx = -rad; dx <= rad && !kerb; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int c = car.fine_col + dx, r = car.fine_row + dy;
                if (!movement.walkable(c, r)) continue;
                if (grid_ && TrafficSystem::drivable(
                                 grid_->at(static_cast<std::uint32_t>(c),
                                           static_cast<std::uint32_t>(r))))
                    continue;   // prefer the pavement over the road
                pc = c;
                pr = r;
                kerb = true;
            }
    p.fine_col = static_cast<std::uint16_t>(pc);
    p.fine_row = static_cast<std::uint16_t>(pr);
    p.sub_x = 48;
    p.sub_y = 48;
    // No pavement within two cells: he stands in the car's own cell, as retail
    // sets him at the vehicle, but 16 px off its anchor on both axes, which is
    // outside the car's box whichever way it faces (TrafficSystem::
    // point_in_box_any: 24 along, 14 across). The recode's cars keep that box
    // clear of walkers while they move, and the car's last step is this same
    // tick; a garage-pose car (48, 44 | 52) had him 4 px from its anchor
    // (crossing_no_ped_inside_moving_car_footprint_scene1). Moving him to a
    // neighbouring walkable cell instead left collectors standing where they
    // could not route from: Scene1 g2's week-4 collection fell from 398 to
    // 311 rackets.
    if (!kerb) {
        p.sub_x = static_cast<std::int8_t>(car.sub_x + (car.sub_x <= 48 ? 16 : -16));
        p.sub_y = static_cast<std::int8_t>(car.sub_y + (car.sub_y <= 48 ? 16 : -16));
    }
    p.aboard = false;
    p.action = 2;   // stand
    p.vehicle_index1 = 0;
    car.driver_index1 = 0;   // the car stays parked where the trip ended
    movement.cancel_goto(j.person1 - 1);
    movement.ensure_agent(j.person1 - 1);
    // The passengers' goal-10 phase 3 — every hidden rider of this
    // car (vehicle_index1 == car, not the driver) is setPos'd at the parked
    // car too: the driver's kerb point, else the nearest free walkable
    // neighbour of it.
    alight_passengers(j.car1, j.person1, pc, pr, entities, movement);
}

int DrivingSystem::board_passengers(std::uint32_t car1, std::uint32_t driver1,
                                    EntityStore& entities,
                                    MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (car1 == 0 || car1 > all.size() || driver1 == 0 || driver1 > all.size())
        return 0;
    const Entity& car = all[car1 - 1];
    int n = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& m = all[i];
        if (m.kind != EntityKind::Person || !m.on_map()) continue;
        if (m.squad_leader1 != driver1 || i + 1 == driver1) continue;
        if (m.vehicle_index1 != 0) continue;   // bound to a car of his own
        if (std::max(std::abs(static_cast<int>(m.fine_col) - car.fine_col),
                     std::abs(static_cast<int>(m.fine_row) - car.fine_row)) >
            kBoardReachCells)
            continue;
        m.aboard = true;   // goal-10 ph 1: detached, invisible while riding
        m.vehicle_index1 = car1;
        movement.cancel_goto(i);
        ++n;
    }
    return n;
}

void DrivingSystem::alight_passengers(std::uint32_t car1, std::uint32_t driver1,
                                      int col, int row, EntityStore& entities,
                                      MovementSystem& movement) {
    auto& all = entities.all_mutable();
    int k = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& m = all[i];
        if (i + 1 == driver1 || m.vehicle_index1 != car1 || !m.aboard) continue;
        if (m.kind != EntityKind::Person) continue;
        // Every rider bound to this car steps out with it, whatever
        // his squad link says by now. Retail releases by the car, not by the
        // squad: the arrival (0x6121F0 case 2 @0x612600) sends code 6 down the
        // car's own occupant list +0x28, the lieutenant passes it to his
        // followers (0x4C9A60 case 6 @0x4C9D74), each receiver's goal 10 goes
        // to phase 3 (0x4C0610 / 0x75F7D0) and he sets himself at the car
        // (0x460AE0 / 0x6F22D0 case 0xA). A retail follower stays on his
        // leader's list while he lives, so none is left out; the recode's
        // member can leave the squad aboard (OrderSystem::run_squad_member,
        // when the leader's queue runs dry or he falls), and a test on
        // squad_leader1 here left him in the car for good.
        // The police squads' hidden riders (the raid squad, the backup
        // squad) keep World's own set-down (disembark_raid_squad,
        // pump_police_backup).
        if (is_police_person(m)) continue;
        // Spread the riders over the ring around the kerb point (the door
        // slots); fall back to the kerb point itself.
        int pc = col, pr = row;
        static const int kRing[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1},
                                        {1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
        for (int t = 0; t < 8; ++t) {
            const int* d = kRing[(k + t) % 8];
            if (movement.walkable(col + d[0], row + d[1])) {
                pc = col + d[0];
                pr = row + d[1];
                break;
            }
        }
        ++k;
        m.fine_col = static_cast<std::uint16_t>(pc);
        m.fine_row = static_cast<std::uint16_t>(pr);
        m.sub_x = 48;
        m.sub_y = 48;
        m.aboard = false;
        m.action = 2;
        m.vehicle_index1 = 0;
        movement.cancel_goto(i);
        movement.ensure_agent(i);
    }
}

void DrivingSystem::abort_journey(Journey& j, EntityStore& entities,
                                  MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (j.person1 == 0 || j.person1 > all.size()) return;
    Entity& p = all[j.person1 - 1];
    if (p.aboard && j.car1 > 0 && j.car1 <= all.size()) {
        alight(j, entities, movement);   // emerge wherever the car stands
        return;
    }
    // Not yet aboard: release the reservation and the walk leg.
    p.vehicle_index1 = 0;
    if (j.car1 > 0 && j.car1 <= all.size() &&
        all[j.car1 - 1].driver_index1 == j.person1)
        all[j.car1 - 1].driver_index1 = 0;
    movement.cancel_goto(j.person1 - 1);
}

bool DrivingSystem::drive_step(Journey& j, Entity& car,
                               const MovementSystem& movement,
                               int tick_scale) {
    int budget = car_speed(car.type_index) * tick_scale;
    const int full_budget = budget;
    const bool tp = TrafficSystem::perf_enabled();
    // [tperf] px applied = budget consumed, whatever exit path is taken.
    struct PxTally {
        const bool on;
        const int& full;
        const int& left;
        PerfCounters& c;
        ~PxTally() {
            if (on) c.drive_px += full - left;
        }
    } tally{tp, full_budget, budget, dperf_};
    while (budget > 0) {
        if (j.route.empty()) return true;   // parked
        const std::uint32_t node = j.route.back();
        const int tc = static_cast<int>(node & 0xFFFF);
        const int tr = static_cast<int>(node >> 16);
        // Anchor point inside the target cell: travel axis centred, cross
        // axis on the right-hand lane band (the 24/72 lane points).
        const int dc = tc - static_cast<int>(car.fine_col);
        const int dr = tr - static_cast<int>(car.fine_row);
        int ax = 48, ay = 48;
        if (dc != 0) ay = lane_point(dc, 0);
        else if (dr != 0) ax = lane_point(0, dr);
        else if (j.route.size() == 1) {
            // Standing in the journey's final cell: pull over to the kerb
            // pose (44/52 park band) so the trip ENDS at the road edge —
            // finalize_park then confirms the same position (no snap).
            int sx = 0, sy = 0;
            std::uint8_t face = 0;
            if (lane_park_pose(road_at(tc, tr) & 0x7F, sx, sy, face)) {
                ax = sx;
                ay = sy;
            }
        } else {
            // Standing in an intermediate cell: settle onto its lane band —
            // or, on a CORNER cell, onto the turn ELBOW: keep the entry
            // band and align the cross axis onto the NEXT leg's lane point
            // (Route_insertTurnNodes 0x5F31E0 geometry). The old (48,48)
            // centre settle dragged the footprint over the corner's
            // pavement quadrant — across the pedestrian crossing — and
            // knotted junctions against the USER-PED last-metre hold.
            int ldx = 0, ldy = 0;
            if (lane_direction(road_at(tc, tr) & 0x7F, ldx, ldy)) {
                if (ldx != 0) ay = lane_point(ldx, 0);
                else ax = lane_point(0, ldy);
            } else if (j.route.size() >= 2) {
                const std::uint32_t nxt = j.route[j.route.size() - 2];
                const int nc = static_cast<int>(nxt & 0xFFFF);
                const int nr = static_cast<int>(nxt >> 16);
                const int ndx = nc - tc, ndy = nr - tr;
                if (ndx != 0) {          // exiting horizontally
                    ay = lane_point(ndx, 0);
                    ax = car.sub_x;      // hold the entry band
                } else if (ndy != 0) {   // exiting vertically
                    ax = lane_point(0, ndy);
                    ay = car.sub_y;
                }
            }
        }
        const long wx = static_cast<long>(car.fine_col) * 96 + car.sub_x;
        const long wy = static_cast<long>(car.fine_row) * 96 + car.sub_y;
        const long txp = static_cast<long>(tc) * 96 + ax;
        const long typ = static_cast<long>(tr) * 96 + ay;
        if (wx == txp && wy == typ) {
            j.route.pop_back();
            continue;
        }
        // One px per budget unit — CROSS AXIS FIRST when heading to an
        // adjacent cell: reach the exit leg's lane band, THEN travel, the
        // ambient mover's corner-elbow geometry (Route_insertTurnNodes
        // 0x5F31E0). The old dominant-axis order cut turns through the
        // corner cell's centre — over the pavement quadrant — which parks
        // the car's footprint across the pedestrian crossing and (with the
        // USER-PED last-metre hold) knotted junctions against the crowd.
        long nx = wx, ny = wy;
        const long adx = std::labs(txp - wx), ady = std::labs(typ - wy);
        int sdx = 0, sdy = 0;
        if (dr != 0) {          // vertical leg: align x onto the band first
            if (adx > 0) sdx = (txp > wx) ? 1 : -1;
            else sdy = (typ > wy) ? 1 : -1;
        } else if (dc != 0) {   // horizontal leg: align y first
            if (ady > 0) sdy = (typ > wy) ? 1 : -1;
            else sdx = (txp > wx) ? 1 : -1;
        } else if (adx >= ady) {   // in-cell settle: dominant axis
            sdx = (txp > wx) ? 1 : -1;
        } else {
            sdy = (typ > wy) ? 1 : -1;
        }
        nx += sdx;
        ny += sdy;
        // Crossing interaction (USER-PED): a journey car never advances or
        // pivots its footprint over a person on the road — it waits exactly
        // like the ambient mover's last-metre hold (crossers clear in well
        // under the journey watchdogs).
        if (movement.car_step_blocked(static_cast<int>(nx),
                                      static_cast<int>(ny), sdx, sdy)) {
            if (tp) ++dperf_.ped_blocks;
            // SG5-01: age the hold in scaled units when the whole tick
            // passed without one applied pixel; any progress below resets
            // it. Past kStationarySweepUnits the sweep rebuild stops
            // projecting this car's approach marks (traffic.h) so the
            // pedestrians it was kerb-gating clear its corridor.
            if (budget == full_budget) j.held_ticks += tick_scale;
            if (debug_enabled() && movement.traffic_debug())
                std::fprintf(stderr,
                             "[drive] ped-block car at (%u,%u sub %d,%d) "
                             "step (%d,%d) ped w(%d,%d)\n",
                             car.fine_col, car.fine_row, car.sub_x, car.sub_y,
                             sdx, sdy,
                             movement.traffic_debug()->last_block_ped_wx(),
                             movement.traffic_debug()->last_block_ped_wy());
            return false;
        }
        car.fine_col = static_cast<std::uint16_t>(nx / 96);
        car.fine_row = static_cast<std::uint16_t>(ny / 96);
        car.sub_x = static_cast<std::int8_t>(nx % 96);
        car.sub_y = static_cast<std::int8_t>(ny % 96);
        j.held_ticks = 0;   // advanced a pixel: the hold is over
        if (sdx != 0 || sdy != 0) {
            const std::uint8_t nf = heading_of(sdx, sdy);
            // Pose pivots are gated too (the box orientation follows the
            // facing): hold the old pose while a bystander sits inside the
            // NEW orientation's box.
            if (nf != car.facing &&
                movement.car_step_blocked(static_cast<int>(nx),
                                          static_cast<int>(ny),
                                          (nf == 4)    ? 1
                                          : (nf == 12) ? -1
                                                       : 0,
                                          (nf == 8)   ? 1
                                          : (nf == 0) ? -1
                                                      : 0)) {
                // keep the previous facing this px
            } else {
                car.facing = nf;
            }
        }
        --budget;
    }
    return j.route.empty();
}

// Goal-10 phases 1 (boarding) and 3 (alighting). With the
// Furniture.dat part table: wait for the door (vehicle_aux.h). 0x4BF5D0 /
// 0x75E0E0 (tags 26 / 27) open every tick and close on the fully-open tick;
// 0x4C3DD0 / 0x6F22D0 (tags 28 / 29) open until fully open and leave it.
// Phase 3 is the same open-until-open test in every class. Without a table
// (headless fixtures) the fixed dwell stands.
bool DrivingSystem::door_wait(Journey& j, const Entity& p, Entity& car,
                              const VehicleAuxTable* aux, int tick_scale,
                              bool boarding) {
    if (!aux || !aux->ready() || !aux_vehicle(car)) {
        j.dwell -= tick_scale;
        return j.dwell <= 0;
    }
    if (j.door == 0xFF) j.door = aux_pick_door(car, p, *aux);
    const bool open = aux_fully_open(car, j.door, *aux);
    if (!open) {
        aux_open(car, j.door);
        return false;
    }
    if (boarding && (p.raw_tag == 26 || p.raw_tag == 27))
        aux_close(car, j.door);
    return true;
}

void DrivingSystem::tick(EntityStore& entities, MovementSystem& movement,
                         int tick_scale, const VehicleAuxTable* aux, IRng* rng) {
    // A rig without a World passes no stream: a zero-draw stand-in.
    struct ZeroRng final : IRng {
        std::uint32_t next_u32() override { return 0; }
        void seed(std::uint32_t) override {}
    } zero_rng;
    IRng& plan_rng = rng ? *rng : static_cast<IRng&>(zero_rng);
    if (route_dirty_) rebuild_road_index();
    const bool tp = TrafficSystem::perf_enabled();
    const auto tick_t0 = std::chrono::steady_clock::now();
    auto& all = entities.all_mutable();

    for (std::size_t ji = 0; ji < journeys_.size();) {
        Journey& j = journeys_[ji];
        const bool bad_ids = j.person1 == 0 || j.person1 > all.size() ||
                             j.car1 == 0 || j.car1 > all.size();
        bool done = false;
        if (bad_ids) {
            done = true;
            count_abort(kAbortStaleIds, j, entities);
        } else {
            Entity& p = all[j.person1 - 1];
            Entity& car = all[j.car1 - 1];
            j.ticks += tick_scale;
            // Watchdogs in SCALED units (px-per-unit is speed-
            // invariant). The walk leg is judged on MOTION, not a flat
            // budget: round-3's flat 6000 killed ~11% of journeys, and a
            // distance-to-car cutoff misreads legitimate around-the-river
            // detours (cheb stalls for thousands of units while the walker
            // traverses the bridge leg). A walk now aborts only when the
            // walker sits PINNED in a ±1-cell neighbourhood for
            // kWalkStallUnits (plan starvation, oscillation, blocked
            // gates); the hard caps stay as backstops (a drive cannot
            // stall — drive_step is open-loop along the planned route).
            if (j.stage == Journey::Stage::WalkToCar) {
                if (std::abs(static_cast<int>(p.fine_col) - j.pin_col) > 1 ||
                    std::abs(static_cast<int>(p.fine_row) - j.pin_row) > 1 ||
                    // A crossing-held walker is WAITING at a kerb for
                    // traffic (USER-PED), not plan-starved/oscillating —
                    // holds re-stamp the pin so a busy junction never eats
                    // the stall budget (kWalkHardUnits stays the bound).
                    movement.crossing_held(j.person1 - 1)) {
                    j.pin_col = p.fine_col;
                    j.pin_row = p.fine_row;
                    j.pin_since = j.ticks;
                }
            }
            const bool rider_lost =
                !p.alive || p.custody || (p.arrested && !p.held_standing);
            const bool walk_stalled =
                j.stage == Journey::Stage::WalkToCar &&
                (j.ticks - j.pin_since > kWalkStallUnits ||
                 j.ticks > kWalkHardUnits);
            const bool overdue =
                j.ticks > kJourneyHardUnits || walk_stalled;
            if (rider_lost || overdue || !car.alive) {
                abort_journey(j, entities, movement);
                count_abort(rider_lost ? kAbortRiderLost
                            : !car.alive
                                ? kAbortCarLost
                                : (walk_stalled ? kAbortWalkOverdue
                                                : kAbortTripOverdue),
                            j, entities);
                done = true;
            } else {
                switch (j.stage) {
                    case Journey::Stage::WalkToCar: {
                        const int d = cheb(p.fine_col, p.fine_row,
                                           car.fine_col, car.fine_row);
                        // Board adjacent — or from a completed walk to a
                        // ring-2 kerb spot (a car whose whole ring-1 is
                        // unwalkable boards over the bonnet).
                        if (d <= 1 ||
                            (d <= 2 && movement.goto_arrived(j.person1 - 1))) {
                            movement.cancel_goto(j.person1 - 1);
                            // DRIVE-BOARD-STEP: the car goal's boarding phase (goal
                            // 10, +12 == 1: 0x4C3DD0 case 10, 0x4BF5D0's arm) runs once the walk
                            // goals that brought him are popped; it opens the door (0x4050FB),
                            // tests it (0x4077DE) and waits for the squad with no position
                            // write, and the step is the walk goal's own (0x5D2740 L605-L610).
                            // He stands where he is through the door wait, not at his leg's end.
                            movement.halt_walk(p, j.person1 - 1, plan_rng);
                            j.stage = Journey::Stage::Board;
                            j.dwell = kDoorDwellTicks;
                        } else if (!movement.goto_active(j.person1 - 1)) {
                            // Walk leg not live: gave up (blocked/drift) OR
                            // an interloper cancelled it — reactive-combat
                            // chase legs and escort holds cancel_goto the
                            // agent, which left the old goto_done poll in
                            // limbo (neither done nor directed) until the
                            // watchdog killed the journey; this idle-state
                            // poll was the round-2..4 ~11% abort rate.
                            // Re-issue at the car or its kerb ring; the
                            // progress watchdog bounds real ping-pongs.
                            int wc = car.fine_col, wr = car.fine_row;
                            if (!movement.walkable(wc, wr)) {
                                bool found = false;
                                for (int rad = 1; rad <= 2 && !found; ++rad)
                                    for (int dy = -rad; dy <= rad && !found;
                                         ++dy)
                                        for (int dx = -rad;
                                             dx <= rad && !found; ++dx) {
                                            if (std::max(std::abs(dx),
                                                         std::abs(dy)) != rad)
                                                continue;
                                            if (movement.walkable(
                                                    car.fine_col + dx,
                                                    car.fine_row + dy)) {
                                                wc = car.fine_col + dx;
                                                wr = car.fine_row + dy;
                                                found = true;
                                            }
                                        }
                                if (!found) {
                                    abort_journey(j, entities, movement);
                                    count_abort(kAbortWalkUnroutable, j,
                                                entities);
                                    done = true;
                                    break;
                                }
                            }
                            if (!movement.order_goto(j.person1 - 1, wc, wr)) {
                                abort_journey(j, entities, movement);
                                count_abort(kAbortWalkUnroutable, j,
                                            entities);
                                done = true;
                            }
                        }
                        break;
                    }
                    case Journey::Stage::Board:
                        if (door_wait(j, p, car, aux, tick_scale, true)) {
                            p.aboard = true;   // goal-10 ph 1: hidden rider
                            // His gathered squad rides along.
                            (void)board_passengers(j.car1, j.person1, entities,
                                                   movement);
                            // 0x4C3DD0 @0x4C457D -> 0x617010: the
                            // car's target, then 0x618360 plans to it.
                            plan_route(j, entities, plan_rng);
                            j.stage = Journey::Stage::Drive;
                        }
                        break;
                    case Journey::Stage::Drive:
                        if (drive_step(j, car, movement, tick_scale)) {
                            j.stage = Journey::Stage::Alight;
                            j.dwell = kDoorDwellTicks;
                        }
                        // KILL-RIDER-CELL: the hidden rider keeps the Pos he boarded
                        // at. Goal 10's phase 2 (0x460AE0) only counts and delivers, phase 3
                        // setPos's him at the car (alight); the car's own setPos 0x615E80 ->
                        // 0x7125C0 moves the car alone, 0x611300's walk of its occupant list
                        // +0x28 only drops the dead / held, and 0x6121F0's four walks of it
                        // send code 6 (vt+0x5C). So a Kill's hunter works from his boarding
                        // cell (fix39). The recode moved him with the wheel.
                        break;
                    case Journey::Stage::Alight:
                        if (door_wait(j, p, car, aux, tick_scale, false)) {
                            alight(j, entities, movement);
                            ++journeys_completed;
                            done = true;
                        }
                        break;
                }
            }
        }
        if (done)
            journeys_.erase(journeys_.begin() +
                            static_cast<std::ptrdiff_t>(ji));
        else
            ++ji;
    }

    sample_driverless_moves(entities);
    if (tp)
        dperf_.t_tick += std::chrono::duration<double>(
                             std::chrono::steady_clock::now() - tick_t0)
                             .count();
}

void DrivingSystem::sample_driverless_moves(EntityStore& entities) {
    const auto& all = entities.all();
    if (veh_prev_pos_.size() != veh_indices_.size())
        veh_prev_pos_.assign(veh_indices_.size(), 0xFFFFFFFFu);
    for (std::size_t k = 0; k < veh_indices_.size(); ++k) {
        const std::uint32_t vi = veh_indices_[k];
        if (vi >= all.size()) continue;
        const Entity& e = all[vi];
        const std::uint32_t cur = (static_cast<std::uint32_t>(
                                       e.fine_col * 96 + e.sub_x)
                                   << 16) |
                                  static_cast<std::uint32_t>(
                                      (e.fine_row * 96 + e.sub_y) & 0xFFFF);
        if (veh_prev_pos_[k] != 0xFFFFFFFFu && veh_prev_pos_[k] != cur &&
            e.driver_index1 == 0)
            ++driverless_moves;
        veh_prev_pos_[k] = cur;
    }
}

}  // namespace goc::core
