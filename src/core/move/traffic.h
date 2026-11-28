// Vehicle traffic over the directed road lanes (System B lane model + road
// placement):
//   cell shape byte (type-0 cells): 0/8 south, 1/9 north, 2/10 west, 3/11 east
//   (spec axes; ours are the transpose), corners 4..19, boulevard through
//   lane 54. NOT drivable for ambient cars: kerb bulbs 20, medians 37/38,
//   alleys 41, pavements/forecourts >= 0x38.
// WIDE ROADS (the 4+4 avenue bands, section-2 header boulevardCol/Row):
// 5-cell one-way half bands, probed cell-by-cell on Scene1
//   vertical band x%5:   [0]=kerb 8 (south) [1]=54 south [2]=median 38
//                        [3]=54 north       [4]=kerb 9 (north)
//   horizontal band y%5: [0]=kerb 10 (west) [1]=54 west  [2]=median 37
//                        [3]=54 east        [4]=kerb 11 (east)
// matching the 0x5F6880 BFS merge rules (turn south only at x%5<=1, north at
// x%5>=3; west at y%5<=1, east at y%5>=3 — spec §2.3). At avenue crossings
// the quadrant cells are 54s carrying BOTH halves' flows and the medians run
// straight through (39 at the centre), so ambient cars right-turn-merge at
// avenue junctions rather than crossing the grass/lamp median strips.
// Corner shapes carry a two-direction ENTRY PAIR independent of position
// (Route_scanForTurn 0x5F46C0 per-direction sets, verified on both crossing
// orientations): 4/12/16 = S|E, 5/13/17 = N|E, 6/14/18 = N|W, 7/15/19 = S|W.
// Every cell entry (turns AND straight-ahead) is gated on that legality mask,
// which keeps cars off pavements, medians and oncoming lanes on all road
// classes; through-lane 54 cars centre at sub 48 (assignLaneOffsets mid-lane),
// kerb/minor lanes keep the 24/72 terminal-table points.
// Faithful parts: the lane codes, the 24/72 lane points (planSegment terminal
// table transposed to our axes), the typeRec walk speeds (car A/C 3 px/tick,
// car B 4), instant facing from the heading, and the
// "traffic is fungible" edge recycling (replaceOnRoute). Facing indices are
// pinned EMPIRICALLY from the furniture
// bank (16 facings rotate clockwise from f0 = screen-NW; see heading_of).
// Staged reductions: no RouteList planner (cars cruise the net like System
// C's destination-less arm picks: straight preferred, then right, then left,
// reverse only at dead ends), one-car-per-cell occupancy instead of the
// claim-nibble system, no traffic lights yet, and a ROADWAY-whitelist
// drivable set (lanes/corners/boulevard-54 only — the raw BFS predicate also
// admits the lamp-lined median strips 37/38, which looks wrong for cars).
// Population: stock scenarios ship ~one tag-13 car;
// the original's street traffic was seeded by the SANDBOX generator only
// (§7.1: CityGen_SpawnCivilians, ~up to 75 cars). spawn_ambient() is the
// scenario-path equivalent: it tops the map up to a road-length-scaled target
// with source_section-0xFD cars. Trains (tags 8/9) are runtime-spawned by the
// original (no stock entities); they land with the station spawners.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"

namespace goc::core {

// Hold-age probe for driven (non-ambient) vehicles — implemented by
// DrivingSystem over its serialized journeys. The sweep rebuild uses it to
// stop projecting approach marks for a car that has been ped-blocked for a
// while (SG5-01): a STATIONARY car is not "approaching" any crossing, so
// the pedestrians it was gating are released, finish crossing, and clear
// the car's corridor — breaking the mutual kerb-hold/last-metre-hold
// deadlock the round-5 soak caught at HQ muster kerbs. Reading the probe
// instead of keeping a position-memory here keeps the suppression a pure
// function of SERIALIZED state (journey held_ticks rides GOCS v17), so a
// loaded game re-derives identical sweeps.
class ICarHoldProbe {
public:
    virtual ~ICarHoldProbe() = default;
    // Scaled units the journey car bound to `entity_index` has been held by
    // the ped-yield without advancing a pixel; 0 = moving / not a journey.
    virtual int car_hold_age(std::uint32_t entity_index) const = 0;
    // The driven cars' targets (+0x12C, claim bit 0x40) the ambient
    // resolve's spiral (0x6161E0) must skip, packed row<<16|col.
    virtual void target_claims(std::vector<std::uint32_t>& out) const { (void)out; }
};

class TrafficSystem {
public:
    // (sec. 8): a generated city's ambient vehicles, 0x53B0A0:
    // min(blocks of the built contents / 5, 150), a coin flip tag 12 / tag 13.
    // A stock scene ships its own in section 14 and spawns none.
    static constexpr std::size_t kMaxCars = 150;
    // source_section tag for spawned ambient cars: below the save loader's
    // runtime-cohort floor (0xFE), so they round-trip as ordinary positional
    // entities. The spawn COUNT is a pure function of the grid, so a fresh
    // World::load always recreates the same store size a save expects.
    static constexpr std::uint8_t kAmbientSource = 0xFD;
    // source_section tag for the raid-squad police-car fleet (ride,
    // ledger2 row 5). Below the save loader's runtime floor (0xFE) like the
    // ambient/garage cohorts, so it round-trips as an ordinary POSITIONAL
    // entity recreated by World::load (a pure function of the precinct set).
    // Distinct from kAmbientSource so the ambient traffic + driver systems
    // never adopt these cars: they are DRIVEN by the raid-squad ride
    // (DrivingSystem::start_squad_ride), and sit as precinct scenery when
    // idle.
    static constexpr std::uint8_t kPoliceSource = 0xFC;

    // Top up ambient road traffic to the map-size target: reuses (counts) the
    // scenario's neutral road-net tag-13 vehicles, then spawns cars A/B/C
    // (sprites 9/14/13) on free straight-lane cells. Returns spawn count.
    // Must run BEFORE the sim systems bind (World::load wiring).
    static std::size_t spawn_ambient(EntityStore& entities, const CityGrid& grid,
                                     IRng& rng);

    void bind(EntityStore& entities, const CityGrid& grid);
    void set_grid(const CityGrid* grid) {   // re-anchor after World moves
        if (grid != grid_) index_dirty_ = true;
        grid_ = grid;
    }
    void tick(EntityStore& entities, IRng& rng, int tick_scale = 1);
    // The weekly rollover's vt+0x34 walk (0x65FA00 @0x66043D ->
    // 0x615B90): rand(0x2F4) % 7 == 0 sets the stop bit, else clears it, on
    // every car. Only the bit and the stopped car's kerb seat are ported:
    // 0x615B90 also re-seats every other car (route, lists, lane) with draws
    // the recode's car model has no use for. Ambient cars never have the
    // mounted bit that would exempt them.
    void weekly_stop_reroll(EntityStore& entities, IRng& rng);
    // 0x606AF0 + 0x60C0D0, the ambient car's next destination: a
    // land-value-weighted random building door, written as the road cell outside
    // it. `from` null = no source. False when no cell qualified (retail loops).
    // Reductions: flag window bit 0x400 is unread (bits 0x40/0x80 are the works
    // and shut-booked states), and the +0x2C flag check of the caller is absent.
    bool pick_destination(const int* from_col, const int* from_row, IRng& rng,
                          int& dest_col, int& dest_row) const;
    // The cars' trip targets (+0x12C after 0x618360, claim bit 0x40)
    // for the journey spiral (DrivingSystem::retail_car_target), packed
    // row<<16|col: every car with a trip.
    void trip_target_claims(std::vector<std::uint32_t>& out) const;
    // Trips planned / waypoints followed, for the tests.
    int plans_made() const { return plans_made_; }
    std::size_t routed_count() const;
    bool debug_plan(std::size_t car_index, IRng& rng);
    std::size_t stopped_count() const;

    std::size_t vehicle_count() const { return cars_.size(); }
    // Test hooks: car k's turn-assigned lane offset (Car::lane) and
    // the 0x5F3560 offset for a turn at (c, r) onto (ndx, ndy).
    std::int8_t car_lane(std::size_t k) const {
        return k < cars_.size() ? cars_[k].lane : 0;
    }
    // Test hook: car k's last trip target (dest_col / dest_row).
    bool car_trip_target(std::size_t k, int& col, int& row) const {
        if (k >= cars_.size()) return false;
        col = cars_[k].dest_col;
        row = cars_[k].dest_row;
        return true;
    }
    void debug_set_car_lane(std::size_t k, std::int8_t lane) {
        if (k < cars_.size()) cars_[k].lane = lane;
    }
    int debug_turn_lane(int c, int r, int ndx, int ndy, IRng& rng) {
        if (index_dirty_) rebuild_index();
        return turn_lane(c, r, ndx, ndy, rng);
    }
    // (PLANNER-5F2F60 (a)): the river course and band bytes the
    // ambient planner (part (b): 0x618360 -> 0x5F2F60 for plan_trip) reads.
    const RiverCourse& river_course() {
        if (index_dirty_) rebuild_index();
        return river_;
    }
    std::size_t driving_count() const;   // agents on the road net (not parked)
    static bool drivable(const Cell* c);

    // ---- pedestrian/vehicle crossing interaction (USER-PED) --------------
    // Retail model (0x5D2740 goal-2 + 0x5DC8C0, movement.cpp for the ped
    // side): PEDESTRIANS WAIT AT THE KERB FOR CARS; cars do not brake for
    // people. Every driving small-family vehicle maintains per-cell
    // "approach" marks over the next cells of its path — the recode
    // equivalent of the cell+44 bits 8..23 per-direction claim counters
    // (sub_6144D0 increments them over the 12-entry lookahead window,
    // sub_614400 removes them on rebuild). The window is 5 cells, raised
    // to 9 around junction-gated cells (sub_6145C0 writes +324 = 5 then 9).
    static constexpr int kSweepStraight = 5;
    static constexpr int kSweepJunction = 9;
    // Vehicle footprint half-extents in world px, from the draw box: the
    // 16-facing car sprites cover ~48 px along the travel axis and ~28
    // across it on the ground (the retail spacing extents typeRec+8/+9 =
    // 24/48 half-width/length bound the same body). Shared by the ped-side
    // backstop, the car-side last-metre hold and the overlap tests.
    static constexpr int kBoxAlongHalf = 24;
    static constexpr int kBoxAcrossHalf = 14;
    // SG5-01: a car that has not advanced for this many SCALED units stops
    // projecting forward approach marks (its body box stays — that is
    // physical). Retail's claim counters are written by MOVING vehicles
    // along their waypoint window; a stopped car threatens no crossing, and
    // pedestrians visibly cross in front of stopped traffic. The debounce
    // keeps ordinary single-tick headway stops from flickering the kerb
    // gates. Both hold ages involved are serialized (ambient blocked_ticks
    // since v13, journey held_ticks in the v17 tail) so loads re-derive
    // identical sweeps.
    static constexpr int kStationarySweepUnits = 16;
    // SG9-02: a permanently boxed-in ambient car (a dead-end fossil — its
    // only lane continuation is illegal, so the jam-breaker's pick_direction
    // fails every cycle and, post-SG9-01, blocked_ticks now climbs without
    // bound) is RECYCLED onto a fresh inbound border lane once it has been
    // stuck this many SCALED units. This is the retail replaceOnRoute
    // model (point 4: hard route failure ->
    // *_replaceOnRoute 0x6060B0/0x614E10 despawn/reseed the ambient entity
    // on a fresh lane — "traffic is fungible"; the recode's respawn_at_edge
    // is the same recycle already used for off-map cars). The threshold sits
    // well above the 64-unit jam-break trigger so a car in a DRAINING queue
    // (its pick eventually succeeds, or it advances when the leader clears —
    // either resets blocked_ticks) never recycles; only a genuine fossil
    // that never moves reaches it. blocked_ticks rides GOCS v13, so a load
    // re-derives the same recycle schedule.
    static constexpr int kFossilRecycleUnits = 2400;

    // Rebuild the approach-sweep map + active footprint boxes from the
    // CURRENT vehicle state (ambient agents + any driven tag-13 on a
    // driving lane). Called by MovementSystem::tick before pedestrians
    // step; everything derives from serialized state (entity positions +
    // car agents), so a loaded game re-derives identical sweeps — nothing
    // here is saved (GOCS v15 stays untouched).
    void rebuild_sweep(const EntityStore& entities) const;
    // Approach mask for one cell: quadrant bits (bit 2*qx+qy like the
    // movement walk-quadrant rows). 0 = no vehicle sweeps this cell soon.
    std::uint8_t sweep_at(int c, int r) const {
        return in_bounds(c, r) && !sweep_.empty()
                   ? sweep_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    // True when the world-px point sits inside an active vehicle's
    // footprint box (the movement backstop: a pedestrian sub-step may
    // never land inside a car). The blocking box's centre comes back via
    // the optional out params — the movement-side sidestep (the retail
    // detour builders' "sidestep within the lane", move_ChooseDetourSide
    // 0x5DB620) slides AWAY from it.
    bool box_blocked(int wx, int wy, int* box_wx = nullptr,
                     int* box_wy = nullptr) const;
    // True when the point sits inside an active vehicle's ORIENTED
    // footprint expanded by `margin` px — the corridor a creeping car is
    // about to sweep. Movement shoos waiting/standing persons out of it
    // sideways (a person parked one pixel outside the box otherwise
    // deadlocks the car-side hold: the car cannot advance, and the
    // person — held by that same car's approach sweeps — never moves).
    bool box_near(int wx, int wy, int margin, int* box_wx, int* box_wy,
                  int* box_dx) const;
    // STRICTLY inside (a point on the border touches, it does not overlap):
    // the movers hold exactly ON the border, so the shared strictness is
    // what makes "held at the last metre" and "zero overlap frames"
    // simultaneously true.
    static bool point_in_box(int wx, int wy, int car_wx, int car_wy, int dx,
                             int dy) {
        (void)dy;   // the travel axis is fully determined by dx
        const int ax = wx - car_wx, ay = wy - car_wy;
        const int along = (dx != 0) ? ax : ay;
        const int across = (dx != 0) ? ay : ax;
        return along > -kBoxAlongHalf && along < kBoxAlongHalf &&
               across > -kBoxAcrossHalf && across < kBoxAcrossHalf;
    }
    // Orientation-independent box (union of both axes) — the sim-side
    // occupancy tests use this so a car mid-TURN (heading flipping inside a
    // corner cell) still bounds whichever way its sprite is about to face.
    static bool point_in_box_any(int wx, int wy, int car_wx, int car_wy) {
        return point_in_box(wx, wy, car_wx, car_wy, 1, 0) ||
               point_in_box(wx, wy, car_wx, car_wy, 0, 1);
    }
    // Test/diagnostic switch: disable the car-side last-metre hold (the
    // pre-fix behaviour, for the before/after overlap counts). The retail
    // vehicle mover never brakes for big-family persons (its braking keys
    // exclusively on small-family claim nibbles: 0x611300 lookahead tests +
    // 0x617540 follow; the leader search accepts kinds 8/12/13 only) — the
    // last-metre hold is a recode robustness extension so a car never
    // sweeps over a pedestrian the kerb check could not save.
    void set_ped_yield(bool on) { ped_yield_ = on; }
    // Test/diagnostic switch: disable the SG9-02 dead-end fossil recycle
    // (the pre-fix behaviour, for the before/after fossil census). Default
    // ON — a boxed-in ambient car recycles onto a fresh lane like retail's
    // replaceOnRoute instead of fossilizing at a lane-graph dead-end.
    void set_fossil_recycle(bool on) { fossil_recycle_ = on; }
    // The last-metre hold for OTHER vehicle movers (DrivingSystem journey
    // legs): true when advancing a car footprint to the world-px centre
    // (wx,wy) along (dx,dy) would sweep a person. Uses the person index
    // rebuilt at this tick's TrafficSystem::tick (the frame runs traffic
    // before driving); honours the same set_ped_yield switch.
    bool ped_blocks_car_at(int wx, int wy, int dx, int dy) const {
        return ped_yield_ && !pedhead_.empty() && ped_in_path(wx, wy, dx, dy);
    }
    // Journey-car hold ages for the stationary-sweep suppression (World
    // wires the DrivingSystem in beside set_traffic; null = journey cars
    // always project, the pre-SG5-01 behaviour).
    void set_hold_probe(const ICarHoldProbe* p) { hold_probe_ = p; }

    // ---- QA7-01 [tperf] instrumentation (GOC_TPERF=1) ---------------------
    // Env-gated sub-phase timers + volume counters over the traffic pass —
    // the /RA3-01 measure-before-code discipline applied to the sim
    // side. Print-only: nothing here feeds sim logic, RNG or saves; when the
    // env is unset the counters cost one cached-bool branch per site. World
    // dumps + resets them at each week rollover ([tperf] rows on stdout).
    struct PerfCounters {
        double t_peds = 0;    // rebuild_road_peds seconds
        double t_cars = 0;    // ambient car stepping seconds
        double t_sweep = 0;   // rebuild_sweep seconds (movement cadence)
        long long ticks = 0;           // traffic ticks
        long long peds_indexed = 0;    // road_peds_ entries, summed per tick
        long long pip_calls = 0;       // ped_in_path invocations
        long long pip_scans = 0;       // 3x3 prune passed -> person scan
        long long pip_tests = 0;       // point-in-box tests inside scans
        long long px_applied = 0;      // applied ambient car pixel steps
        long long cells_crossed = 0;   // cell-boundary crossings
        long long pick_calls = 0;      // junction/jam direction choices
        long long edge_respawns = 0;   // off-map edge recycles
        long long blk_ped = 0;         // car-ticks held: person in path
        long long blk_headway = 0;     // car-ticks held: car ahead
        long long blk_flow = 0;        // car-ticks held: boxed in / no exit
        long long sweep_calls = 0;     // rebuild_sweep invocations
        long long sweep_marks = 0;     // approach-mark cell writes
        long long sweep_boxes = 0;     // footprint boxes cast
        void reset() { *this = PerfCounters{}; }
    };
    static bool perf_enabled();   // GOC_TPERF=1 (cached) or force_perf(true)
    // Test hook: turn the counters on without the env (the GOC_SOAK
    // tutorial-map workload pin reads deterministic volumes; env statics
    // cannot be flipped after another test's first traffic tick).
    static void force_perf(bool on);
    const PerfCounters& perf_counters() const { return tperf_; }
    void reset_perf_counters() const { tperf_.reset(); }
    // [tperf] state snapshots for the weekly dump (queue depth = cars in a
    // headway/hold wait right now; age in scaled units).
    std::size_t blocked_count() const {
        std::size_t n = 0;
        for (const Car& c : cars_)
            if (!c.parked && c.blocked_ticks > 0) ++n;
        return n;
    }
    int max_blocked_age() const {
        int m = 0;
        for (const Car& c : cars_)
            if (!c.parked && c.blocked_ticks > m) m = c.blocked_ticks;
        return m;
    }
    std::size_t road_ped_count() const { return road_peds_.size(); }

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): the
    // ambient car agents (headings/pending turns/jam counters) round-trip in
    // live vector order — anchor()'s shape-derived heading cannot recover a
    // junction turn the RNG already chose, and the per-tick draw sequence
    // follows cars_ iteration order.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    struct Car {
        std::uint32_t entity_index = 0;
        std::uint16_t col = 0, row = 0;  // cached cell (detects external moves)
        int dx = 0, dy = 1;              // unit step (heading direction)
        // Chosen junction exit (differs from dx/dy while rounding a corner):
        // the car holds its entry heading until the travel axis reaches the
        // exit leg's lane point — the L-elbow of the original's inserted
        // turn nodes (Route_insertTurnNodes 0x5F31E0) — so turns hug the
        // OUTSIDE of the corner cell's kerb quadrant instead of cutting it.
        int pend_dx = 0, pend_dy = 1;
        int speed = 3;                   // px/tick (typeRec+4 walk speed)
        std::uint16_t blocked_ticks = 0; // headway-wait ticks (jam breaker)
        bool parked = false;             // no road under the spawn point
        // flags96 bit 7. The car does not move (0x611300
        // @0x6113B6) until the next weekly re-roll (2). It stands on the
        // cell's kerb band, 44/52 (0x615B90's switch on cell +41), so like a
        // parked car it holds no lane: retail cells carry several objects, the
        // recode's occupancy index only one.
        bool stop_bit = false;
        // The trip. `route` holds the cells where
        // the path leaves the lane's own flow, next one last; empty = no trip.
        struct Waypoint {
            std::uint32_t cell = 0;   // pack_cell
            std::int8_t dx = 0, dy = 0;
        };
        std::vector<Waypoint> route;
        std::uint16_t dest_col = 0, dest_row = 0;
        // (J.8): the cross-axis lane offset the last turn assigned
        // (Route_assignLaneOffsets 0x5F3560's node +6/+7: 24 or 72; 0 =
        // none yet). Lane keeping on boulevard-54 cells holds it.
        std::int8_t lane = 0;
    };

    // / (PLANNER-5F2F60 (b)): 0x6121F0's route-empty step for
    // an ambient car. The resolve loop 0x606AF0 -> 0x60C0D0 (pick_destination)
    // -> 0x607B10 -> 0x6161E0 (the parking spiral from the door's lane point)
    // until the target differs from the car's cell in both column and row and
    // is unclaimed (+0x2C & 0xE0), then 0x618360 -> 0x5F2F60 (CarPlanner) from
    // (c, r) with the start heading. The node list is expanded into cells and
    // kept as the cells where the path leaves the lane's own flow. Named
    // reductions: the recode's car follows cells with one car per cell (not
    // retail's node follower 0x6121F0 / the VehicleScript player); the resolve
    // gives up after 8 rounds (retail loops); a step the recode's flow net
    // forbids drops the trip at that cell (choose_exit).
    bool plan_trip(Car& car, int c, int r, int dx, int dy, IRng& rng);
    // The exit at (c,r): the trip's when it has one here, else pick_direction.
    bool choose_exit(Car& car, int c, int r, int& dx, int& dy, IRng& rng,
                     std::uint32_t self);

    // Seat a stopped car on its kerb band and free its cell.
    void seat_stopped(Car& car, Entity& e);

    const CityGrid* grid_ = nullptr;
    std::vector<Car> cars_;
    bool ped_yield_ = true;
    bool fossil_recycle_ = true;   // SG9-02 dead-end recycle (replaceOnRoute)
    const ICarHoldProbe* hold_probe_ = nullptr;   // journey hold ages (SG5-01)
    // ---- crossing-interaction scratch (transient; rebuilt per tick from
    // serialized state — never saved) ----
    // Per-cell approach mask (quadrant bits) + active footprint boxes.
    mutable std::vector<std::uint8_t> sweep_;
    struct SweepBox {
        int wx = 0, wy = 0;   // world px centre
        int dx = 0, dy = 1;   // travel axis
    };
    mutable std::vector<SweepBox> boxes_;
    // Cells overlapped by any active box (prune for box_blocked).
    mutable std::vector<std::uint8_t> boxcell_;
    // Persons on the map this tick (car-side last-metre hold), bucketed BY
    // CELL: pedhead_[cell] = first index into road_peds_ (-1 empty),
    // pednext_[i] = next person in the same cell. Rebuilt at every traffic
    // tick; the frame order (traffic before driving) keeps DrivingSystem's
    // ped_blocks_car_at queries on this tick's positions. QA7-01: the old
    // shape (per-cell 0/1 flag + ONE flat person list) made every
    // prune-passing ped_in_path walk the WHOLE map's street population —
    // ~2,700 point-in-box tests per probed pixel, ~20M/tick at 10X on the
    // stock scenes = the entire traffic-pass cliff. A footprint box
    // (±kBoxAlongHalf = 24 px < one 96-px cell) can only reach persons in
    // the 3x3 cell neighbourhood, so the buckets answer the identical
    // query over the identical candidate superset — same booleans, same
    // sim — in O(neighbourhood occupancy). This is also the retail SHAPE:
    // its braking keys on PER-CELL claim nibbles (cell+44 counters,
    // sub_614100/0x611300), never a global person scan.
    std::vector<std::int32_t> pedhead_;   // per road cell; -1 = empty
    std::vector<std::int32_t> pednext_;   // per road_peds_ entry; -1 = end
    struct PedPoint {
        int wx = 0, wy = 0;
    };
    std::vector<PedPoint> road_peds_;
    void rebuild_road_peds(const EntityStore& entities);
    bool ped_in_path(int wx, int wy, int dx, int dy) const;
    // Diagnostic breadcrumb: the ped that satisfied the last ped_in_path
    // hit (GOC_DRIVE_DEBUG tracing only; no sim consumer).
    mutable int last_block_ped_wx_ = 0;
    mutable int last_block_ped_wy_ = 0;
    // [tperf] counters (mutable: hot paths are const; print-only state).
    mutable PerfCounters tperf_;

public:
    int last_block_ped_wx() const { return last_block_ped_wx_; }
    int last_block_ped_wy() const { return last_block_ped_wy_; }

private:
    // Project one vehicle's sweep marks along its travel direction.
    void project_sweep(int col, int row, int sub_x, int sub_y, int dx, int dy,
                       int pend_dx, int pend_dy) const;
    void mark_box(int wx, int wy, int dx, int dy) const;
    // Own flat road index (movement's walk cache belongs to that system):
    // 0 = not drivable, else 0x80 | shape. Rebuilt lazily on set_grid change.
    std::vector<std::uint8_t> road_;
    // Legal ENTRY directions per drivable cell (bits: 1 E, 2 W, 4 S, 8 N —
    // the Route_scanForTurn shape sets + avenue-band flow for 54s). 0 = not
    // drivable. Built alongside road_.
    std::vector<std::uint8_t> flow_;
    // Inbound border lane cells (packed row<<16|col): edge respawn points.
    std::vector<std::uint32_t> respawn_;
    RiverCourse river_;                  // 0x606540's sides
    // The store the running tick() moves (vehicle claims for
    // plan_trip's spiral); null outside a tick.
    const EntityStore* tick_entities_ = nullptr;
    int plan_budget_ = 0;                // trips planned per tick
    int plans_made_ = 0;
    // One-car-per-cell occupancy: entity_index + 1 of the claimant (0 free).
    std::vector<std::uint32_t> occ_;
    int road_w_ = 0, road_h_ = 0;
    bool index_dirty_ = true;
    // Avenue-band membership per block column / row (the city+800 /
    // city+1072 avenue records' blocks), rebuilt with road_.
    std::vector<std::uint8_t> vband_, hband_;
    // (J.8): 0x5F3560's lane offset for a turn at (c, r) onto the
    // unit heading (ndx, ndy) — see traffic.cpp.
    int turn_lane(int c, int r, int ndx, int ndy, IRng& rng) const;

    void rebuild_index();
    bool in_bounds(int c, int r) const {
        return c >= 0 && r >= 0 && c < road_w_ && r < road_h_;
    }
    std::uint8_t road_at(int c, int r) const {
        return in_bounds(c, r)
                   ? road_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    std::uint8_t flow_at(int c, int r) const {
        return in_bounds(c, r)
                   ? flow_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    std::uint32_t occ_at(int c, int r) const {
        return in_bounds(c, r)
                   ? occ_[static_cast<std::size_t>(r) * road_w_ + c]
                   : 0;
    }
    std::uint32_t& occ_ref(int c, int r) {
        return occ_[static_cast<std::size_t>(r) * road_w_ + c];
    }
    // Derive direction/parked state from the cell under the entity; adopting
    // onto a lane also re-centres stray sub offsets into the lane band.
    void anchor(Car& car, Entity& e);
    // Choose the direction leaving cell (c,r): straight, then right turn, then
    // left, then reverse (dead ends only). A candidate must enter its target
    // cell along one of the target's legal entry directions (flow_ mask) and
    // the target must be free of other cars. False when boxed in.
    bool pick_direction(int c, int r, int& dx, int& dy, IRng& rng,
                        std::uint32_t self) const;
    // Recycle a car that drove off the map onto a fresh inbound border lane.
    bool respawn_at_edge(Car& car, Entity& e, IRng& rng);
};

}  // namespace goc::core
