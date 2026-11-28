// Driver-based vehicle model — no car moves without a person at the wheel.
//
// RE basis (Phase-A verdict):
// * Boarding is the person-side Vehicle goal (type 10): the person WALKS to
//   the car (ai_Person_CreateVehicleBoardGoal 0x4BFEE0 builds walk legs to
//   the door), then rides HIDDEN — Person_Update 0x460AE0 phase 1 detaches
//   the rider from the cell chain ("invisible while riding", sub_712810),
//   riders live in the vehicle's occupant bank (vehicle+0x28), and phase 3
//   setPos(vehicle->pos) restores the person at the parked car
//   (01_sim_entities §4.5/§6). Door dwell = the seat-slot door timers
//   (step 7).
// * Travel decision (ai_Person_BeginTravel 0x4BFE00 — the five BeginTravel
//   variants 0x4BFE00/0x4C5810/0x5821A0/0x744A70/0x75EC00 share the gate;
//   ): with a car, the person DRIVES when (a) the
//   destination is not a built cell (0x6064C0: type 1..11) or lies > 1800
//   fine units from him on an axis, AND the car is > 1800 fine units from
//   the destination on an axis; or (b) he and the destination stand on
//   opposite river banks (0x606670 over the 0x606540 river course);
//   otherwise he walks. The walk resumes from the parked car.
// * Week start: gang crews take garage cars — gang list +0x19C; scheduling
//   errors −3/−2 pop a car and attach while team vehicles < 4; an empty
//   garage sets need-vehicles gang+0x58C and task 46 buys a car and parks
//   it at the HQ, flags84|=4 (03_gang_ai §6.1/§9-46, strategic_ai §3.2).
//   The recode stages the garage as gang-owned tag-13 cars parked at the
//   HQ (seed count = the sections 6-9 stock vehicle list, min 2 = the
//   staged task-46 top-up).
// * Civilians own NO cars (schedule-less walk-only
//   wander; the only civilian vehicle interaction is hailing trams,
//   0x5DCDF0). Ambient traffic is the section-14 baked stock; in the
//   ORIGINAL those small-family cars are self-driving sprites with no sim
//   driver (seeder 0x53B0A0 creates no person). AMBIENT-DRIVERS (GOCS v96):
//   so are the recode's; the "no driverless moving car" rule
//   covers the cars that need a person (the gang fleets, the police fleet).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/car_planner.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/traffic.h"
#include "core/move/vehicle_aux.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"

namespace goc::core {

class DrivingSystem : public ICarHoldProbe {
public:
    // 0x4BFE00 per-axis distance gate (`cmp eax, 708h`): 1800 fine units
    // (96 per cell + the sub offsets, sub_60AC90/sub_60ACC0) = 18.75 cells.
    static constexpr int kDriveDistUnits = 1800;
    // The staged "person's car" (retail person+0xAC / +0x154 — the team car
    // the weekly schedule attaches; the recode keeps no per-person car):
    // the nearest free gang car whose kerb ring the person can reach on
    // foot, within this radius. The original attaches garage cars to teams
    // at the weekly schedule with no distance test — the crew stands AT the
    // HQ then (weekly reset teleports gang members to the HQ tile,
    // 0x460300), and a driver parks where his trip ended, so his car is
    // normally close by; the radius bounds the stand-in.
    static constexpr int kFetchDistCells = 45;
    // source_section for seeded drivers/garage cars: same deterministic
    // load-time cohort as the ambient traffic top-up (0xFD < the save
    // loader's runtime floor 0xFE, so positional round-trip holds).
    static constexpr std::uint8_t kSeedSource = 0xFD;
    // Door dwell ticks (board/alight pause — the +332 seat door timers).
    static constexpr int kDoorDwellTicks = 16;
    // ---- journey watchdogs (scaled units; px-per-unit is speed-
    // invariant). QA rounds 2-4 measured a flat ~11% abort rate on stock
    // Scene1, 100% of it the old flat walk watchdog (6000) killing fetch
    // walks — mostly interloper-cancelled legs deadlocked in the idle
    // goto state (see the goto_active poll), plus long around-the-river
    // detours a distance-based cutoff misreads (cheb-to-car stalls for
    // thousands of units on a legitimate detour). The watchdog is now a
    // POSITION-stall detector: the walk aborts only after kWalkStallUnits
    // pinned inside a ±1-cell neighbourhood (plan starvation, pocket
    // oscillation, blocked gates) — a detouring walker keeps traversing
    // cells and never trips it — plus generous hard caps as backstops.
    static constexpr int kWalkStallUnits = 2400;    // stuck-in-place abort
    static constexpr int kWalkHardUnits = 12000;    // walk-stage backstop
    static constexpr int kJourneyHardUnits = 24000; // one scaled week

    // ---- load-time seeding (deterministic, RNG-free; run AFTER
    // TrafficSystem::spawn_ambient and BEFORE the sim systems bind) --------
    // AMBIENT-DRIVERS (GOCS v96.3 / V3.4 / M2): retail's traffic
    // spawn 0x53B0A0 makes each car with no person (the 0x164 / 0x168 constructors
    // allocate nothing; no tag 11 / 12 / 8 / 9 person in any stock scene) and the car
    // moves itself (vt+4 0x615E80 -> 0x7125C0). The recode's synthetic tag-12 driver per
    // ambient car is gone. A pre-v96 save's store still holds them: these two helpers
    // rebuild that block so the loader can line the positional records up and then drop
    // the drivers (save_state.cpp, the v96 arm).
    // The cars that had a driver: each neutral tag-13 car on the lane net with no driver
    // link, in store order (the old seeding's walk).
    static std::vector<std::uint32_t> legacy_driver_cars(const EntityStore& entities,
                                                         const CityGrid& grid);
    // The old driver of the car at store index `car_idx` (tag 12, source 0xFD, id
    // 0xFDC00000 + car_idx, at the car).
    static Entity legacy_driver(std::uint32_t car_idx, const Entity& car);
    // An ambient traffic vehicle that runs on its own (the cars and vans TrafficSystem
    // drives: neutral, not the police fleet, on the lane net). Retail reads such a car's
    // own state (0x6A89D0's class 0xC / 0xD rows: +79, +88), never a person.
    static bool ambient_traffic(const Entity& e, const CityGrid& grid);
    // The staged gang garage (+0x19C): park tag-13 gang cars around each
    // active gang's HQ. stock_counts[g] = the sections 6-9 vehicle-list
    // size (pass empty when unknown); a minimum of 2 per gang stands in
    // for the task-46 buy-vehicles top-up. Returns spawn count.
    // G2B: min_garage 0 and model_zero (a v88 generated city's starting cars, Constants[6]
    // model-0 0x168 cars: 0x6CC190's first loop) seed exactly stock_counts[g].
    static std::size_t seed_gang_garages(EntityStore& entities,
                                         const CityGrid& grid,
                                         const std::vector<GangDef>& gangs,
                                         const std::vector<int>& stock_counts,
                                         int min_garage = 2, bool model_zero = false,
                                         bool hq_spiral = false);
    // Y4 (GEN-ROSTER-B (3)): 0x6161E0's parking spiral from (col, row) for a car built
    // with no route and +0x4A 0 (0x614E10 via vt+0x3C, from 0x6CC190): first step north,
    // then east, south, west, runs 1, 1, 2, 2, ..., at most 10,000 steps; the first cell
    // inside the 5-cell margin, not the start, of type 0 with no vehicle, of lane code
    // 0/8, 1/9, 2/A or 3/B, with no vertex gate, whose partner lane (x + 1, x - 1, y + 1,
    // y - 1) is a type-0 cell with no vehicle. False when none (retail then parks off it).
    static bool hq_parking_cell(const EntityStore& entities, const CityGrid& grid, int col,
                                int row, int& out_col, int& out_row);

    // (PLANNER-5F2F60 (a)): retail's car target, the Pos6 the car
    // planner 0x5F2F60 routes to (the car's +0x12C), for a journey's parked car.
    // The chain: the driver's vehicle goal (pushed by 0x4BFEE0 with goal+0x10 =
    // the order's destination +0x14) boards in phase 1, and 0x4C3DD0 (@0x4C457D)
    // hands goal+0x10 to the car's 0x617010 (thunk 0x4036BB): +348 := dest,
    // then 0x617090 resolves +0x12C := 0x6161E0(+348, a5 = 1) - with no route,
    // the parking spiral from the destination, its first step taken from the
    // car's facing +0x4A - and runs 0x60C0D0 / 0x607B10 on it. 0x618360 then
    // plans to +0x12C (plan_route, at boarding). (0x60DCC0 /
    // 0x60DD60 are not in this chain: their only callers are the AI planners
    // 0x49CA80 / 0x4B4500 / 0x73D500.)
    // False when retail sets no target: the car's cell code is not a lane (0-3,
    // 8-B) or 0x36 (0x617090's off-road arm). `found` false = the spiral's
    // 10,000 steps found no cell (col / row = the last spiral position). Draws
    // the RNG as retail does (0x2F5..0x2F7 for an off-quartet facing on code
    // 0x36; 0x275 / 0x276 in 0x607B10 when a cell is found).
    struct CarTarget {
        int col = 0, row = 0;
        std::uint8_t sub_x = 48, sub_y = 48;
        bool found = false;
    };
    bool retail_car_target(const EntityStore& entities, std::size_t car_index,
                           int dest_col, int dest_row, IRng& rng, CarTarget& out) const;

    // Re-pair ambient drivers with their cars and rebuild the local indices
    // (bindings are transient across save/load, like meeting mode bits).
    void bind(EntityStore& entities, const CityGrid& grid);
    // Enforce the kerb pose on parked gang cars (stranded ones snap to the
    // nearest free lane berth). MUST run when driver bindings are
    // authoritative — after the garage seeding on a fresh boot, after the
    // v13 journey overlay on a load. Running inside bind() (pre-overlay,
    // all bindings reset) mis-kerbed every mid-journey gang car ~20 px off
    // its true pose on each load — SG5-02's first-tick divergence.
    void heal_parked_gang_cars(EntityStore& entities);
    void set_grid(const CityGrid* g) {
        if (g != grid_) route_dirty_ = true;
        grid_ = g;
    }
    // The ambient cars' trip targets (their +0x12C claims, 0x40) for
    // retail_car_target's spiral.
    void set_traffic(const TrafficSystem* t) { traffic_ = t; }
    // (PLANNER-5F2F60 (a)): the river course and band bytes the
    // journey planner (part (b): 0x5F2F60 for plan_route) reads.
    const RiverCourse& river_course() {
        if (route_dirty_) rebuild_road_index();
        return river_;
    }

    // ---- the order-travel hook (ai_Person_BeginTravel 0x4BFE00) ----------
    // Called by the order executor BEFORE it issues a walk leg. True = a
    // journey was staged (walk to the car -> board -> drive -> park ->
    // alight); the executor waits while riding() and re-issues the walk leg
    // from the parked position afterwards.
    bool maybe_start_journey(EntityStore& entities, std::size_t person_index,
                             std::uint16_t dest_col, std::uint16_t dest_row,
                             MovementSystem& movement);
    // The vehicle-or-walk gate of 0x4BFE00 and of the police squad's move
    // 0x744A70: true when `p` should take `car` to (dest_col, dest_row).
    bool vehicle_wanted(const Entity& p, const Entity& car, int dest_col,
                        int dest_row) const;
    // Police raid-squad ride (ledger2 row 5): start a journey
    // for `person_index` in an EXPLICIT car (the precinct police car), with
    // NO gang gate and NO distance gate (retail 0x4F73D0 spawns + rides
    // unconditionally). The rider walks to the car, boards visibly, drives
    // the shared lane route to the site kerb and alights — the same journey
    // machine the gang/Export truck legs use (travel_leg shape). The squad's
    // other members ride hidden in the occupant bank (world.cpp seam sets
    // their aboard flags) and disembark when the leader's ride completes.
    // Returns false (caller walks) when the car is unusable / no route.
    bool start_squad_ride(EntityStore& entities, std::size_t person_index,
                          std::size_t car_index, std::uint16_t dest_col,
                          std::uint16_t dest_row, MovementSystem& movement);
    bool riding(std::size_t person_index) const;
    // The rollover ends a backup squad's ride wherever it is.
    void end_ride(EntityStore& entities, std::size_t person_index, MovementSystem& movement);
    // (0x460AE0 goal 10; 3.7): crew squads
    // ride their leader's car. When the leader-driver boards (the Board
    // stage's door dwell ends), every on-map member of his squad
    // (squad_leader1 == driver) standing within kBoardReachCells of the car
    // and bound to no car of his own boards too: goal-10 phase 1 (aboard,
    // hidden, vehicle_index1 = the car). The driver's alight (and an
    // aborted ride's) setPos's them at the parked car (phase 3), spread over
    // the kerb point's ring: every person riding that car, whether or not
    // he is still in the driver's squad (D1; retail's arrival code 6
    // goes down the car's occupant list, 0x6121F0 @0x612600), the police
    // squads' riders apart. Reductions: retail's per-member door index /
    // seat timers and the "wait until all aboard" handshake are not modeled
    // (no seat cap — the occupant bank count is not settled); a member out
    // of reach keeps walking (the pre- model); the police squads
    // (the raid squad, the backup squad: tags 17..20) keep their
    // World-side hidden riders and World's own set-down.
    static constexpr int kBoardReachCells = 2;
    int board_passengers(std::uint32_t car1, std::uint32_t driver1,
                         EntityStore& entities, MovementSystem& movement);
    void alight_passengers(std::uint32_t car1, std::uint32_t driver1, int col,
                           int row, EntityStore& entities,
                           MovementSystem& movement);
    // Order recall (SG4-02): a person re-tasked while his journey was still
    // in the WALK-TO-CAR stage abandons the fetch — the journey serves an
    // order that no longer exists (the weekly recall/muster re-targeted
    // him), and a live fetch pins riding() (every new order breaks on it)
    // until the stall watchdog fires HALF A WEEK later. True = a stale
    // fetch was dropped (caller proceeds with its own travel decision);
    // false = no journey, a fetch for this same destination, or a
    // committed (boarded) ride the caller must keep waiting on.
    bool cancel_stale_fetch(std::size_t person_index, std::uint16_t dest_col,
                            std::uint16_t dest_row, EntityStore& entities,
                            MovementSystem& movement);

    // `aux`: the Furniture.dat part table for the door wait;
    // null keeps the fixed door dwell. `rng`: the sim stream the boarding
    // target draws from (0x617090 -> 0x6161E0 / 0x607B10); null = a
    // zero-draw stand-in (headless rigs without a World).
    void tick(EntityStore& entities, MovementSystem& movement,
              int tick_scale = 1, const VehicleAuxTable* aux = nullptr,
              IRng* rng = nullptr);

    // ICarHoldProbe (SG5-01): scaled units the journey bound to this
    // vehicle entity has been ped-blocked without advancing (0 = moving /
    // no journey). TrafficSystem's sweep rebuild reads it so a held car
    // stops projecting approach marks — see traffic.h.
    int car_hold_age(std::uint32_t entity_index) const override {
        for (const Journey& j : journeys_)
            if (j.car1 == entity_index + 1) return j.held_ticks;
        return 0;
    }
    // The journeys' car targets (+0x12C, claim bit 0x40 set by
    // 0x618360 / 0x617090) for the ambient resolve's spiral; a journey has one
    // from its boarding on (packed row<<16|col).
    void target_claims(std::vector<std::uint32_t>& out) const override;

    // ---- telemetry / invariants (tests + the live assert-count log) ------
    int journeys_started = 0;
    int journeys_completed = 0;   // parked, driver stepped out
    int journeys_aborted = 0;     // watchdog / no route / rider lost
    int journeys_recalled = 0;    // fetch dropped with its recalled order
                                  // (not an abort: the order is gone too)
    // (QA round 4): abort-cause breakdown, counted at the abort site.
    // The weekly sim digest prints the row (world.cpp); GOC_DRIVE_DEBUG=1
    // additionally logs one "[sim] journey abort:" line per event.
    enum AbortCause : int {
        kAbortRiderLost = 0,     // rider died / custody / arrested mid-trip
        kAbortCarLost = 1,       // car destroyed under the journey
        kAbortWalkOverdue = 2,   // walk-to-car leg watchdog (stalled fetch)
        kAbortTripOverdue = 3,   // whole-journey watchdog (route too slow)
        kAbortWalkUnroutable = 4,   // walk re-issue failed (car unreachable)
        kAbortStaleIds = 5,      // entity indices out of range (defensive)
        kAbortCauseCount = 6,
    };
    static const char* abort_cause_name(int cause);
    // True when GOC_DRIVE_DEBUG is set — gates the per-abort lines AND the
    // weekly digest journeys row. The counters are CUMULATIVE and not
    // serialized (bind() resets them), so an ungated digest row would
    // print lower counts on the loaded leg of an A/B replay compare and
    // re-open the zero-divergence contract (save-lane cross note,
    // v0.13.37): abort-rate soaks opt in; fidelity runs never see it.
    static bool debug_enabled();
    int abort_causes[kAbortCauseCount] = {};
    // Ticks where a tag-13 car that needs a driver moved with nobody at the
    // wheel (sampled every tick over the gang fleets and the parked neutral
    // cars; the ambient traffic moves itself, 0x7125C0; 0 = the driver
    // invariant holds).
    long long driverless_moves = 0;
    std::size_t active_journeys() const { return journeys_.size(); }
    // AMBIENT-DRIVERS (GOCS v96): there are no ambient drivers; always 0.
    // Kept for the driving pins' reads until main retires them.
    std::size_t ambient_driver_count() const { return 0; }

    // ---- QA7-01 [tperf] instrumentation (GOC_TPERF=1; print-only) --------
    // The journey half of the traffic pass: World dumps + resets these with
    // the TrafficSystem counters at each week rollover.
    struct PerfCounters {
        double t_tick = 0;           // whole DrivingSystem::tick seconds
        long long plan_calls = 0;    // 0x5F2F60 plans (journey boardings)
        long long plan_pops = 0;     // 0x5F6880 entries popped, summed
        long long drive_px = 0;      // journey-car pixels applied
        long long ped_blocks = 0;    // drive_step last-metre holds
        void reset() { *this = PerfCounters{}; }
    };
    const PerfCounters& perf_counters() const { return dperf_; }
    void reset_perf_counters() const { dperf_.reset(); }

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): live
    // journeys (stage/route/dwell) + the entity aboard/vehicle/driver triple
    // round-trip so a mid-drive order resumes instead of re-deriving a
    // different fetch (bind()'s ambient re-pair still runs first; the loader
    // overlays the saved bindings on top).
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Journey {
        std::uint32_t person1 = 0;    // rider (entity index + 1)
        std::uint32_t car1 = 0;       // vehicle (entity index + 1)
        std::uint16_t dest_col = 0, dest_row = 0;   // the order destination
        // The car's +0x12C after 0x618360 (the planned route's tail),
        // set at boarding; 0 / 0 before.
        std::uint16_t park_col = 0, park_row = 0;
        enum class Stage : std::uint8_t {
            WalkToCar,   // 0x4BFEE0 walk legs to the boarding point
            Board,       // door dwell, then hide the rider (goal-10 ph 1)
            Drive,       // follow the lane route (small-family mover)
            Alight,      // door dwell, then setPos(vehicle->pos) (ph 3)
        } stage = Stage::WalkToCar;
        std::vector<std::uint32_t> route;   // packed row<<16|col, reversed
        int dwell = 0;
        // Goal +0x16: the door this rider uses (0x615410, 0xFF = not picked).
        std::uint8_t door = 0xFF;
        int ticks = 0;                      // watchdog age
        // Walk-stage stall watchdog: the pinned cell and the age when
        // the walker last left its ±1-cell neighbourhood. Serialized in the
        // GOCS v17 tail (SG5-02): the old "transient — a loaded journey
        // just re-measures" contract silently re-armed every in-flight
        // stall on load, handing the loaded world up to kWalkStallUnits of
        // extra walk budget — stalled fetches survived where the continuous
        // timeline aborted them, and the replay re-paced its collect/
        // movement work (the round-5 expansion-window divergence class).
        // Pre-v17 files keep the re-arm as the documented legacy default.
        int pin_col = -1, pin_row = -1;
        int pin_since = 0;
        // SG5-01: scaled units this journey's car has been ped-blocked in
        // drive_step without advancing a pixel; reset on any advance.
        // Gates the stationary-sweep suppression (see car_hold_age) — and
        // rides the same v17 tail (the suppression is sim-visible, so the
        // age must survive a save exactly like pin_since).
        int held_ticks = 0;
    };

    bool door_wait(Journey& j, const Entity& p, Entity& car,
                   const VehicleAuxTable* aux, int tick_scale, bool boarding);

    const CityGrid* grid_ = nullptr;
    const TrafficSystem* traffic_ = nullptr;
    std::vector<Journey> journeys_;
    // The river course (0x606540's city[1254+2x] table), re-derived with the
    // road index whenever the grid changes (river_course.h).
    RiverCourse river_;
    // Flat one-way roadway index (traffic.cpp lane model): 0 = not
    // drivable, else 0x80 | shape. Rebuilt lazily after set_grid.
    std::vector<std::uint8_t> road_;
    int road_w_ = 0, road_h_ = 0;
    bool route_dirty_ = true;
    // Previous tick's packed positions per tag-13 vehicle entity index —
    // the driverless-move sampler's memory. Park settles/snaps move a car
    // in the same tick its driver unbinds; they re-stamp the slot so the
    // sampler never reads the parking pull as a driverless move.
    std::vector<std::uint32_t> veh_prev_pos_;
    std::vector<std::uint32_t> veh_indices_;
    void stamp_prev_pos(std::uint32_t entity_index, const Entity& car);
    // [tperf] counters (mutable: read-side accessors stay const).
    mutable PerfCounters dperf_;

    void rebuild_road_index();
    std::uint8_t road_at(int c, int r) const {
        return (c >= 0 && r >= 0 && c < road_w_ && r < road_h_)
                   ? road_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    // (PLANNER-5F2F60 (b)): at boarding (0x4C3DD0 @0x4C457D ->
    // 0x617010 -> 0x617090), the car's target +0x12C = retail_car_target, then
    // 0x618360 -> 0x5F2F60 (CarPlanner) from the car's cell to it; the node
    // list expanded into j.route's cells, j.park = the route's tail (0x618360
    // stores the tail Pos6 back into +0x12C). No target (0x617090's off-road
    // arm) or no node: the route is the car's own cell (the ride ends there).
    void plan_route(Journey& j, EntityStore& entities, IRng& rng);
    // Settle a car standing on a straight lane onto the kerb-side PARK band
    // (44/52 cross-axis — the authored stock's road-edge pose, 48 travel-
    // axis) facing along the lane. False when the cell is not a straight
    // lane. The 24/72 points stay the mid-lane DRIVING offsets.
    bool finalize_park(Entity& car) const;
    // Teleport-snap a stranded car (dead rider / failed settle) to the
    // nearest free straight-lane cell within a small radius; band + facing.
    bool snap_car_legal(EntityStore& entities, Entity& car) const;
    void alight(Journey& j, EntityStore& entities, MovementSystem& movement);
    void abort_journey(Journey& j, EntityStore& entities,
                       MovementSystem& movement);
    // Count + (GOC_DRIVE_DEBUG) log one abort with its cause.
    void count_abort(int cause, const Journey& j, const EntityStore& entities);
    // Advance the car along the route by speed*tick_scale px. True = parked.
    // The movement reference carries the crossing-interaction seam
    // (car_step_blocked): a journey car never sweeps/pivots over a person.
    bool drive_step(Journey& j, Entity& car, const MovementSystem& movement,
                    int tick_scale);
    void sample_driverless_moves(EntityStore& entities);
};

}  // namespace goc::core
