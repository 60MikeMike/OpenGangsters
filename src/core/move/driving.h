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
//   driver (seeder 0x53B0A0 creates no person). The recode binds a hidden
//   driver person to every moving ambient car so the "no driverless moving
//   car" rule holds everywhere — the one staged extension, kept invisible
//   (drivers ride aboard for the car's whole life).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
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
    // One hidden driver person (tag 12, source 0xFD, aboard) per neutral
    // tag-13 car standing on a drivable roadway cell. Returns spawn count.
    static std::size_t seed_ambient_drivers(EntityStore& entities,
                                            const CityGrid& grid);
    // The staged gang garage (+0x19C): park tag-13 gang cars around each
    // active gang's HQ. stock_counts[g] = the sections 6-9 vehicle-list
    // size (pass empty when unknown); a minimum of 2 per gang stands in
    // for the task-46 buy-vehicles top-up. Returns spawn count.
    static std::size_t seed_gang_garages(EntityStore& entities,
                                         const CityGrid& grid,
                                         const std::vector<GangDef>& gangs,
                                         const std::vector<int>& stock_counts);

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

    // ---- the order-travel hook (ai_Person_BeginTravel 0x4BFE00) ----------
    // Called by the order executor BEFORE it issues a walk leg. True = a
    // journey was staged (walk to the car -> board -> drive -> park ->
    // alight); the executor waits while riding() and re-issues the walk leg
    // from the parked position afterwards.
    bool maybe_start_journey(EntityStore& entities, std::size_t person_index,
                             std::uint16_t dest_col, std::uint16_t dest_row,
                             MovementSystem& movement);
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
    // null keeps the fixed door dwell.
    void tick(EntityStore& entities, MovementSystem& movement,
              int tick_scale = 1, const VehicleAuxTable* aux = nullptr);

    // ICarHoldProbe (SG5-01): scaled units the journey bound to this
    // vehicle entity has been ped-blocked without advancing (0 = moving /
    // no journey). TrafficSystem's sweep rebuild reads it so a held car
    // stops projecting approach marks — see traffic.h.
    int car_hold_age(std::uint32_t entity_index) const override {
        for (const Journey& j : journeys_)
            if (j.car1 == entity_index + 1) return j.held_ticks;
        return 0;
    }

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
    // Ticks where a tag-13 car moved with nobody at the wheel (sampled every
    // tick over all tag-13 vehicles; 0 = the driver invariant holds).
    long long driverless_moves = 0;
    std::size_t active_journeys() const { return journeys_.size(); }
    std::size_t ambient_driver_count() const { return ambient_drivers_; }

    // ---- QA7-01 [tperf] instrumentation (GOC_TPERF=1; print-only) --------
    // The journey half of the traffic pass: World dumps + resets these with
    // the TrafficSystem counters at each week rollover.
    struct PerfCounters {
        double t_tick = 0;           // whole DrivingSystem::tick seconds
        long long plan_calls = 0;    // BFS route plans (journey starts)
        long long plan_pops = 0;     // BFS queue nodes expanded, summed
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
        std::uint16_t park_col = 0, park_row = 0;   // straight-lane park cell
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
    std::vector<Journey> journeys_;
    std::size_t ambient_drivers_ = 0;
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
    // BFS scratch (parent per road cell, epoch-stamped).
    std::vector<std::uint32_t> bfs_parent_;
    std::vector<std::uint32_t> bfs_seen_;
    std::vector<std::uint32_t> bfs_queue_;
    std::uint32_t bfs_epoch_ = 0;
    // [tperf] counters (mutable: read-side accessors stay const).
    mutable PerfCounters dperf_;

    void rebuild_road_index();
    std::uint8_t road_at(int c, int r) const {
        return (c >= 0 && r >= 0 && c < road_w_ && r < road_h_)
                   ? road_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    // One-way-legal route over the lane net from the car's roadway cell to
    // the STRAIGHT-LANE cell nearest the destination (the only legal park
    // class — the authored stock's pattern). False = no useful route.
    bool plan_route(int from_col, int from_row, int dest_col, int dest_row,
                    Journey& j, int max_park_cheb = 8);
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
