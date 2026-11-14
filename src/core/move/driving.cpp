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

}  // namespace

// ---------------------------------------------------------------------------
// Load-time seeding
// ---------------------------------------------------------------------------

std::size_t DrivingSystem::seed_ambient_drivers(EntityStore& entities,
                                                const CityGrid& grid) {
    // Collect first (appending invalidates iteration).
    std::vector<std::size_t> cars;
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (!is_car(e) || e.gang >= 0) continue;   // gang cars: garage model
        if (e.driver_index1 != 0) continue;
        if (!TrafficSystem::drivable(grid.at(e.fine_col, e.fine_row)))
            continue;   // parked scenery keeps no driver
        cars.push_back(i);
    }
    std::size_t spawned = 0;
    for (std::size_t car_idx : cars) {
        Entity d;
        // The buy-vehicle executors' driver pattern (0x684660: tag-12 walker
        // created WITH the car, flags84 bit2 mounted): an ambient walker
        // riding hidden for the car's whole life.
        d.id = 0xFDC00000u + static_cast<std::uint32_t>(car_idx);
        d.kind = EntityKind::Person;
        d.raw_tag = 12;
        d.source_section = kSeedSource;
        d.gang = -1;
        {
            const Entity& car = entities.all()[car_idx];
            d.fine_col = car.fine_col;
            d.fine_row = car.fine_row;
            d.sub_x = car.sub_x;
            d.sub_y = car.sub_y;
        }
        d.sprite_row = 8;   // walker sprite family {8,16,17,18}; never drawn
        d.aboard = true;
        d.vehicle_index1 = static_cast<std::uint32_t>(car_idx) + 1;
        const std::uint32_t driver1 =
            static_cast<std::uint32_t>(entities.size()) + 1;
        entities.add(d);
        entities.all_mutable()[car_idx].driver_index1 = driver1;
        ++spawned;
    }
    return spawned;
}

std::size_t DrivingSystem::seed_gang_garages(
    EntityStore& entities, const CityGrid& grid,
    const std::vector<GangDef>& gangs, const std::vector<int>& stock_counts) {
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
        if (want < 2) want = 2;      // staged task-46 top-up (min garage)
        if (want > 10) want = 10;    // sections 6-9 authored ceiling
        int need = want - have;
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
                    Entity e;
                    e.id = 0xFDA00000u +
                           static_cast<std::uint32_t>(g * 16 + spawned);
                    e.kind = EntityKind::Vehicle;
                    e.raw_tag = 13;
                    e.source_section = kSeedSource;
                    e.gang = static_cast<int>(g);
                    e.type_index = static_cast<std::uint16_t>(need % 3);
                    e.sprite_row = (e.type_index == 0)   ? 9
                                   : (e.type_index == 1) ? 14
                                                         : 13;
                    e.fine_col = static_cast<std::uint16_t>(c);
                    e.fine_row = static_cast<std::uint16_t>(r);
                    e.sub_x = static_cast<std::int8_t>(sx);
                    e.sub_y = static_cast<std::int8_t>(sy);
                    e.facing = face;
                    entities.add(e);
                    veh_cells.push_back(pack_cell(c, r));
                    ++spawned;
                    --need;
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
    ambient_drivers_ = 0;
    rebuild_road_index();

    auto& all = entities.all_mutable();
    // Bindings are transient: reset, then re-pair drivers with cars.
    for (Entity& e : all) {
        if (e.kind == EntityKind::Person) {
            e.aboard = false;
            e.vehicle_index1 = 0;
        } else if (e.kind == EntityKind::Vehicle) {
            e.driver_index1 = 0;
        }
    }
    // K-th seeded driver <-> k-th driving car: both cohorts are recreated in
    // the same deterministic order on every load, so index-order pairing is
    // stable across save round-trips.
    std::vector<std::size_t> cars, drivers;
    veh_indices_.clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (is_car(e)) {
            // The raid-squad police fleet is driven by the squad ride, never
            // adopted as ambient traffic and never sampled for driverless
            // moves (it only ever moves under its ride journey's driver).
            if (e.source_section == TrafficSystem::kPoliceSource) continue;
            veh_indices_.push_back(static_cast<std::uint32_t>(i));
            if (e.gang < 0 && e.alive &&
                TrafficSystem::drivable(grid.at(e.fine_col, e.fine_row)))
                cars.push_back(i);
        } else if (e.kind == EntityKind::Person && e.raw_tag == 12 &&
                   e.source_section == kSeedSource && e.alive) {
            drivers.push_back(i);
        }
    }
    const std::size_t n = std::min(cars.size(), drivers.size());
    for (std::size_t k = 0; k < n; ++k) {
        Entity& car = all[cars[k]];
        Entity& d = all[drivers[k]];
        d.aboard = true;
        d.vehicle_index1 = static_cast<std::uint32_t>(cars[k]) + 1;
        d.fine_col = car.fine_col;
        d.fine_row = car.fine_row;
        d.sub_x = car.sub_x;
        d.sub_y = car.sub_y;
        car.driver_index1 = static_cast<std::uint32_t>(drivers[k]) + 1;
        ++ambient_drivers_;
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
    for (const Cell& c : grid_->cells())
        if (TrafficSystem::drivable(&c))
            road_[static_cast<std::size_t>(c.fine_row) * road_w_ +
                  c.fine_col] = static_cast<std::uint8_t>(0x80u | c.shape);
    river_ = RiverCourse::from_grid(*grid_);   // (0x606540 table)
}

// ---------------------------------------------------------------------------
// Route planning (one-way-legal BFS over the lane net)
// ---------------------------------------------------------------------------

bool DrivingSystem::plan_route(int from_col, int from_row, int dest_col,
                               int dest_row, Journey& j, int max_park_cheb) {
    if (road_.empty()) return false;
    if (TrafficSystem::perf_enabled()) ++dperf_.plan_calls;
    // Start = the car's roadway cell, or the on-ramp next to its kerb spot.
    int sc = from_col, sr = from_row;
    if (road_at(sc, sr) == 0) {
        bool found = false;
        for (int rad = 1; rad <= 2 && !found; ++rad)
            for (int dy = -rad; dy <= rad && !found; ++dy)
                for (int dx = -rad; dx <= rad && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (road_at(from_col + dx, from_row + dy)) {
                        sc = from_col + dx;
                        sr = from_row + dy;
                        found = true;
                    }
                }
        if (!found) return false;
    }
    const std::size_t total = road_.size();
    if (bfs_seen_.size() != total) {
        bfs_seen_.assign(total, 0);
        bfs_parent_.assign(total, 0);
        bfs_epoch_ = 0;
    }
    ++bfs_epoch_;
    if (bfs_epoch_ == 0) {   // stamp wrap: hard reset
        bfs_seen_.assign(total, 0);
        bfs_epoch_ = 1;
    }
    auto idx = [&](int c, int r) {
        return static_cast<std::size_t>(r) * road_w_ + c;
    };
    bfs_queue_.clear();
    bfs_queue_.push_back(pack_cell(sc, sr));
    bfs_seen_[idx(sc, sr)] = bfs_epoch_;
    bfs_parent_[idx(sc, sr)] = pack_cell(sc, sr);
    // Park candidates are STRAIGHT-LANE cells only (the authored stock's
    // parking class): junction corners and the boulevard/tram-track 54
    // cells are drive-through, never park spots.
    int ldx = 0, ldy = 0;
    std::uint32_t best = 0xFFFFFFFFu;
    int best_d = 1 << 20;
    if (lane_direction(road_at(sc, sr) & 0x7F, ldx, ldy)) {
        best = pack_cell(sc, sr);
        best_d = cheb(sc, sr, dest_col, dest_row);
    }
    static const int kDx[4] = {1, -1, 0, 0};
    static const int kDy[4] = {0, 0, 1, -1};
    for (std::size_t head = 0; head < bfs_queue_.size() && best_d > 2;
         ++head) {
        const std::uint32_t cur = bfs_queue_[head];
        const int cc = static_cast<int>(cur & 0xFFFF);
        const int cr = static_cast<int>(cur >> 16);
        for (int k = 0; k < 4; ++k) {
            const int nc = cc + kDx[k], nr = cr + kDy[k];
            const std::uint8_t code = road_at(nc, nr);
            if (code == 0) continue;
            const bool is_lane = lane_direction(code & 0x7F, ldx, ldy);
            // One-way rule (traffic pick_direction): never enter a directed
            // lane against its flow.
            if (is_lane && ldx == -kDx[k] && ldy == -kDy[k]) continue;
            if (bfs_seen_[idx(nc, nr)] == bfs_epoch_) continue;
            bfs_seen_[idx(nc, nr)] = bfs_epoch_;
            bfs_parent_[idx(nc, nr)] = cur;
            bfs_queue_.push_back(pack_cell(nc, nr));
            if (!is_lane) continue;   // corners/54: not parkable
            const int d = cheb(nc, nr, dest_col, dest_row);
            if (d < best_d) {
                best_d = d;
                best = pack_cell(nc, nr);
                if (best_d <= 2) break;
            }
        }
    }
    // The park spot must actually be NEAR the destination — else the trip
    // is not worth the car (0x4BFE00's give-up-walking is the inverse).
    if (TrafficSystem::perf_enabled())
        dperf_.plan_pops += static_cast<long long>(bfs_queue_.size());
    if (best == 0xFFFFFFFFu || best_d > max_park_cheb) return false;
    j.park_col = static_cast<std::uint16_t>(best & 0xFFFF);
    j.park_row = static_cast<std::uint16_t>(best >> 16);
    j.route.clear();
    std::uint32_t cur = best;
    const std::uint32_t start = pack_cell(sc, sr);
    while (cur != start) {
        j.route.push_back(cur);
        cur = bfs_parent_[idx(static_cast<int>(cur & 0xFFFF),
                              static_cast<int>(cur >> 16))];
        if (j.route.size() > total) return false;   // corrupt parent chain
    }
    j.route.push_back(start);   // back() = the on-ramp cell (first target)
    return true;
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
    if (p.kind != EntityKind::Person || !p.on_map() || p.arrested) return false;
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
    const auto dx_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_col) - dest_col) -
                        48 + e.sub_x);
    };
    const auto dy_from_dest = [&](const Entity& e) {
        return std::abs(96 * (static_cast<int>(e.fine_row) - dest_row) -
                        48 + e.sub_y);
    };
    const Cell* dcell = grid_->at(dest_col, dest_row);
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
    if (!drive) return false;   // walk

    Journey j;
    j.person1 = static_cast<std::uint32_t>(person_index) + 1;
    j.car1 = static_cast<std::uint32_t>(best_car) + 1;
    j.dest_col = dest_col;
    j.dest_row = dest_row;
    if (!plan_route(car.fine_col, car.fine_row, dest_col, dest_row, j))
        return false;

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
    // The site is a built cell: aim the drive at the nearest STRAIGHT-lane
    // park cell (plan_route's own park-spot search). No gang/distance gate —
    // retail spawns + rides the police car UNCONDITIONALLY (0x4F73D0), so the
    // park tolerance is generous: the car drives as close as the one-way lane
    // net allows and the squad walks the last stretch on disembark (a raid
    // site is often interior to its block, 10-20 lane cells from the nearest
    // returnable one-way lane).
    if (!plan_route(car.fine_col, car.fine_row, dest_col, dest_row, j,
                    /*max_park_cheb=*/40))
        return false;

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
        if (v.driver_index1 != 0) continue;   // moving traffic: not a berth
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
                         int tick_scale, const VehicleAuxTable* aux) {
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
            const bool rider_lost = !p.alive || p.custody || p.arrested;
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
                            j.stage = Journey::Stage::Drive;
                        }
                        break;
                    case Journey::Stage::Drive:
                        if (drive_step(j, car, movement, tick_scale)) {
                            j.stage = Journey::Stage::Alight;
                            j.dwell = kDoorDwellTicks;
                        }
                        // The hidden rider follows the wheel.
                        p.fine_col = car.fine_col;
                        p.fine_row = car.fine_row;
                        p.sub_x = car.sub_x;
                        p.sub_y = car.sub_y;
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

    // Ambient riders follow their car (traffic moves it, incl. edge
    // recycling teleports).
    for (std::uint32_t vi : veh_indices_) {
        if (vi >= all.size()) continue;
        const Entity& car = all[vi];
        if (car.driver_index1 == 0 || car.driver_index1 > all.size())
            continue;
        Entity& d = all[car.driver_index1 - 1];
        if (!d.aboard) continue;
        d.fine_col = car.fine_col;
        d.fine_row = car.fine_row;
        d.sub_x = car.sub_x;
        d.sub_y = car.sub_y;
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
