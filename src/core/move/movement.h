// Big-family person movement — port of the movement core recovered in
// Stride-byte locked walking (§5.2: the anim
// bank's per-frame rate bytes ARE px distances), frame advance/wrap (§5.3),
// instant 8-facing quantization via the ctor tables (§5.4), 96-px cell
// crossing with re-registration (§5.5), and the Actions.xtx
// (animSet, action) -> animId remap (§8).
//
// This increment drives AMBIENT behavior (outdoor persons wander between
// adjacent walkable cells and idle); the order/goal executors (tactical AI)
// will drive the same primitives with real destinations.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"
#include "data/xtx/actions_table.h"

namespace goc::core {

class TrafficSystem;

// Shape of one anim row facing (from PeopleSprites.dat): frame count + the
// per-frame stride bytes ("rates"). Injected by the app so the core stays
// asset-free; when absent the mover falls back to 12-frame/2px walking.
struct AnimFacingShape {
    std::uint8_t n_frames = 0;
    std::vector<std::int8_t> strides;
};
using AnimBankShape = std::vector<std::vector<AnimFacingShape>>;  // [animId][facing]

class MovementSystem {
public:
    MovementSystem();   // seeds quad_rows_ with the stock section-11 plane

    // t8 facing table (city+0x94C, spec §5.4): index (sx+1)*3 + (sy+1).
    static std::uint8_t facing_from_delta(int dx, int dy);
    static std::uint8_t flip_from_delta(int dx, int dy);   // t8f (city+0x955)
    // The face-a-position quantizer 0x5D7FA0 (thunk 0x407356;
    //). (dx, dy) = target - me in WORLD px (96 per fine
    // cell + the sub bytes); `facings` = the current anim row's facing count
    // (anim table +4: 8, or 16 for the 16-facing rows). 8: the 2:1 octant
    // rule (|dy|/2 > |dx| zeroes dx, then |dx|/2 > |dy| zeroes dy) into
    // t8 / t8f; otherwise the quarter-band quantizer into t16 (city+0x969),
    // flip = (facing + 8) & 15.
    static void face_toward(int dx, int dy, int facings, std::uint8_t& facing,
                            std::uint8_t& flip);

    void set_grid(const CityGrid* grid) {
        if (grid != grid_) cache_valid_ = false;   // scene reload / re-anchor
        grid_ = grid;
    }
    void set_actions(const data::ActionsTable* actions) { actions_ = actions; }
    const data::ActionsTable* actions() const { return actions_; }
    // The current anim row's frame count at the entity's facing (8 with no shapes loaded).
    int anim_frames(const Entity& e) const {
        const AnimFacingShape* sh = shape(e);
        return sh && sh->n_frames > 0 ? sh->n_frames : 8;
    }
    // The press walkers' own generator, so their rolls and their walk's jitter
    // leave the main stream alone. Saved in GOCS v59.
    IRng& press_rng() { return press_rng_; }
    const Msvc1998Rng& press_rng_state() const { return press_rng_; }
    void set_private_stream(std::size_t entity_index, bool on);
    void set_seed_store(const EntityStore* store) { seed_store_ = store; }
    void set_anim_shapes(AnimBankShape shapes) { shapes_ = std::move(shapes); }
    // Road-crossing interaction (USER-PED): pedestrians hold at the kerb
    // while a vehicle occupies/approaches the lane cells they would cross —
    // the retail model (0x5D2740 goal-2 quadrant-boundary checks calling the
    // 0x5DC8C0 approach scan; cars never brake for big-family persons).
    // World wires the traffic system in; null = checks off (unit tests
    // without traffic keep their exact behaviour).
    void set_traffic(const TrafficSystem* t) { traffic_ = t; }
    // Test/diagnostic switch: disable the kerb-wait + footprint backstop
    // (the pre-fix behaviour, for before/after overlap counts).
    void set_crossing_checks(bool on) { crossing_checks_ = on; }
    // Car-mover seam for systems that drive vehicles OUTSIDE TrafficSystem
    // (DrivingSystem journey legs already hold a MovementSystem&): true when
    // advancing a car footprint to world-px (wx,wy) along (ddx,ddy) would
    // sweep a person. Honours TrafficSystem::set_ped_yield.
    bool car_step_blocked(int wx, int wy, int ddx, int ddy) const;
    const TrafficSystem* traffic_debug() const { return traffic_; }
    // Section-11 walk-quadrant plane (city+0x1220, u8[94][2][2] — 1 = walkable
    // pavement quadrant; walk_IsQuadrantWalkable
    // 0x606450). The table is byte-identical across every shipped scenario
    // (probe_quad_model.py: one sha1 over all 30 .dats), so the stock plane is
    // compiled in as the default; pass the scenario capture
    // (ScenarioExtras::quadrants) to honor custom maps. n must be 376.
    void set_walk_quadrants(const std::uint8_t* table, std::size_t n);
    // The reduced per-shape quadrant masks (bit 2*qx+qy, qx = subX>=48,
    // qy = subY>=48) — the render's kerb-drop test reads them (retail
    // 0x5C8F80 @0x5C9342 draws actor kinds 0x10..0x24 three px
    // lower unless walk_IsQuadrantWalkable 0x606450 passes).
    const std::array<std::uint8_t, 94>& walk_quad_rows() const {
        return quad_rows_;
    }
    // Regression/diagnostic switch: revert to the pre-v0.13.24 cell rule
    // (type==0 && shape<68, no fence edges) so tests can measure the
    // fence-violation counts the old model produced. Default off.
    void set_legacy_walkability(bool on) {
        if (legacy_walk_ != on) cache_valid_ = false;
        legacy_walk_ = on;
    }

    // Persons on walkable (type-0 land) cells are outdoors and may wander;
    // persons registered inside built cells stand until a controller (orders /
    // civilian director) walks them out. Rebuilds the per-entity ambient state.
    void bind(EntityStore& entities);
    // Create (or fetch) an agent for an entity that starts indoors — used by
    // the civilian director when a person steps out of a building.
    void ensure_agent(std::size_t entity_index);
    // Controlled agents skip the ambient wander; they move only when a
    // controller (orders / civilian director) issues gotos.
    void set_controlled(std::size_t entity_index, bool controlled);
    // Goal 13 owns his position and animation. A pinned agent's walk,
    // if any, waits; not saved (the order system re-pins from its records).
    void set_pinned(std::size_t entity_index, bool pinned);
    bool pinned(std::size_t entity_index) const;
    const AnimBankShape& anim_shapes() const { return shapes_; }
    // (I7): the order's run bit (order+12 bit 4 → the Walk goals'
    // speed byte +0x10 = 1 Run, 0x568870 L60-63) for the CURRENT directed
    // walk; order_goto clears it. The civilian errand roll sets it for the
    // 1-in-64 runners (0x5D25A0: rand(0x281) & 0x3F == 0).
    void set_run(std::size_t entity_index, bool run);
    bool running(std::size_t entity_index) const;
    // The agent's +0x6C zone byte (0xFF before its first cell
    // entry) and whether the zone forced its walk to a run.
    std::uint8_t zone_of_agent(std::size_t entity_index) const;
    bool zone_running(std::size_t entity_index) const;

    // One HEAVY sim step (tickScale = city+0x16D8; 1 at speed x1). Big-family
    // persons update on the master update's heavy phase only — every OTHER
    // 30 ms base tick via the city+0x86F8 alternator (sub_663EF0
    // §3.3/§5) — so World::advance calls this at ~16.7 Hz: a 2 px walk stride
    // covers one 96-px cell in ~96 base ticks = ~2.88 s at 1X. Frame advance
    // rides the same call (spec §5.3), keeping walk cycles distance-locked.
    // Fast-forward multiplies px per step (tick_scale), never the call rate.
    void tick(EntityStore& entities, IRng& rng, int tick_scale = 1);

    // Pedestrian walkability ("Pedestrian walkability"):
    // type-0 land cells whose body says a pedestrian may stand there — attr
    // bit0 (pavement) / bit1 (road net, crossable) or a nonzero section-11
    // walk-quadrant row. Built cells (types 1..13), park/yard greens
    // (shapes 56..63, attr 0, quadrant row zero) and river water block.
    // See cell_walkable() in movement.cpp for the model + spec cites.
    bool walkable(int fine_col, int fine_row) const;
    // Walkable AND clear of the vehicle roadway (not a drivable lane/
    // corner/boulevard cell) — a spot where a person can STAND for a long
    // stretch without meeting traffic. SG5-01: crew musters anchor here.
    // Retail crews cluster "on a sidewalk spot" (0x60BAB0
    // re-rolls the rendezvous perturbation until walkable), and retail
    // could not deadlock either way because its cars never brake for
    // big-family persons; with the recode's car-side hold, an 80-man
    // muster standing ON the carriageway walls off the lane instead of
    // being driven through, so the recode must place the crowd where
    // retail's LOOKED like it stood: off the asphalt.
    bool stand_clear_of_traffic(int fine_col, int fine_row) const;
    // A pedestrian-safe position: any cell vehicles cannot drive, or a
    // walk-quadrant of a road cell the section-11 plane marks pavement
    // (lane kerb halves, the corner pavement quadrant, bulbs, alleys).
    // Public since wave-10: the SG10-01 go-idle re-berth places idle
    // gang standers on pavement-quadrant corners (street cells have no
    // stand-clear CELL to step to — pavement is a quadrant).
    bool ped_safe_at(int col, int row, int sub_x, int sub_y) const;

    // Exact pedestrian reachability via the connected-component map (same
    // adjacency rule as find_path: 4-connected, fully-fenced edges pruned),
    // O(1) after the per-tick cache rebuild. The driving system's
    // fetch pre-check — a walk leg toward a car in another component can
    // only ping-pong give-up/re-issue until the journey watchdog, so the
    // journey must not start.
    bool reachable(int from_col, int from_row, int to_col, int to_row) const;

    // Fence-edge blocking (street-furniture walls/railings/fences — bank
    // types 5/28/37, hug cell edges; the
    // authored yard/park/compound fence lines). Returns the blocked-half
    // bits for stepping from (col,row) one cell along (dx,dy):
    // bit0 = cross-axis sub < 48 half fenced, bit1 = sub >= 48 half fenced.
    // 3 = edge fully fenced (BFS prunes it); a single open half is the GATE
    // the per-tick mover funnels through. 0 when unenforced (legacy mode).
    std::uint8_t edge_blocked_bits(int col, int row, int dx, int dy) const;

    // --- directed movement (order executors) ---
    // Walk the agent bound to entity `entity_index` toward the destination
    // cell, greedy step-by-step (the recovered route planners replace the
    // greedy picker with the traffic port). Returns false when the entity has
    // no agent (indoors). The ambient wander pauses while directed.
    bool order_goto(std::size_t entity_index, int dest_col, int dest_row);
    // The sub bytes of the destination Pos6 (a door point), for the
    // walk just issued (order_goto clears them). Without them the router's
    // goal ends on a roll onto the destination cell's walkable half.
    void set_dest_sub(std::size_t entity_index, int sub_x, int sub_y);
    // diagnostic: false = router chains without the lane
    // subs, the pre- walker.
    void set_ped_lanes(bool on) { ped_lanes_ = on; }
    // True when the agent finished (arrived OR gave up); cleared by order_goto.
    bool goto_done(std::size_t entity_index) const;
    bool goto_arrived(std::size_t entity_index) const;
    // State::plan_src of the agent (0 when none).
    std::uint8_t plan_source(std::size_t entity_index) const;
    // The agent's walk state for the police-standing probe.
    struct WalkProbe {
        bool has_agent = false, walking = false, directed = false, done = false;
        bool arrived = false, controlled = false, stop_bit = false, held = false;
        std::uint8_t zone = 0xFF, plan_src = 0;
        std::uint16_t dest_col = 0, dest_row = 0;
        std::uint32_t path_len = 0;
        int idle_ticks = 0;
    };
    WalkProbe walk_probe(std::size_t entity_index) const;
    // True while a directed walk is actually LIVE (issued, not yet done).
    // An interloper (reactive combat's chase legs, escort holds)
    // can cancel_goto() the agent mid-walk — the walk is then neither
    // done nor active, and a waiter polling goto_done alone deadlocks
    // until its watchdog. Waiters poll BOTH and re-issue when idle.
    bool goto_active(std::size_t entity_index) const;
    void cancel_goto(std::size_t entity_index);
    // True while the agent's LAST heavy tick ended in a crossing hold
    // (kerb wait / footprint hold). The journey walk watchdog treats a
    // held walker as waiting, not stalled — a busy-junction kerb wait
    // otherwise ate the whole motion-stall budget and aborted the fetch
    // (the abort-rate regression the USER-PED soak caught).
    bool crossing_held(std::size_t entity_index) const;
    // The agent is in its Walk mode (retail goal 2 — the street
    // look's look-ahead reads the walk direction goal+8/+9); dx/dy = the
    // unit step. False for Stand, or no agent.
    bool walk_dir(std::size_t entity_index, int& dx, int& dy) const;
    // K21: the rollover's vt+0x34 walk over the
    // tag-12 street walkers (0x65FA00 @0x66043D -> 0x606100 -> 0x615B90):
    // rand(0x2F4) % 7 == 0 and not mounted (aboard) stops him until the next
    // re-roll. A draw per live walker, like retail's list walk.
    void weekly_stop_reroll(EntityStore& entities, IRng& rng);
    std::size_t stopped_count() const;

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): the
    // per-agent ambient/directed state (modes, counters, paths) round-trips
    // in live vector ORDER — the per-tick RNG draw sequence follows states_
    // iteration, so a loaded game only replays the continuous timeline when
    // both the records and their order are exact.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    enum class Mode : std::uint8_t { Stand, Walk };
    struct State {
        std::uint32_t entity_index = 0;
        Mode mode = Mode::Stand;
        int idle_ticks = 0;          // Stand: countdown to the next wander
        int dx = 0, dy = 0;          // unit step direction (goal.dx/dy)
        std::uint16_t target_col = 0, target_row = 0;
        int frame_accum = 0;         // fractional frame progress (tickScale sums)
        // Directed destination (order executors). done => arrived/gave-up.
        bool directed = false;
        bool done = false;
        bool arrived = false;
        bool controlled = false;   // no ambient wander (controller-driven)
        bool pinned = false;       // In close combat, the mover keeps off
        bool private_stream = false;   // Rolls on press_rng_
        bool stop_bit = false;     // flags96 bit 7 (tag-12 only)
        // Crossing-held THIS tick (kerb wait / footprint hold). Derived
        // every heavy tick — and serialized in the GOCS v17 tail (SG5-02):
        // the driving watchdog's pin re-stamp reads it on the LIGHT ticks
        // between heavy movement passes, so the "consumers tolerate one
        // frame of staleness" contract was sim-visible across a load (a
        // held walker read false right after loading where the continuous
        // twin read true, and the stall pin aged differently).
        bool held_now = false;
        std::uint16_t dest_col = 0, dest_row = 0;
        std::vector<std::uint32_t> path;   // BFS cell chain (packed row<<16|col), reversed
        std::uint8_t repath = 0;
        bool run = false;   // Directed walk at Run (GOCS v46 tail)
        // The person zone byte +0x6C (0x5D1E50: 54 off the map,
        // 41 on a built cell, else the cell's +0x29 shape), re-derived on
        // every cell entry (0xFF = not yet), and +0x64 bit 1 — the walk
        // goal's speed byte forced to Run across a boulevard (54) or a
        // median (37/38), 0x5D2740 L776-L790 (GOCS v46 tail).
        std::uint8_t zone = 0xFF;
        bool zone_run = false;
        // Who planned the walk in hand: 0 none / unknown
        // (a wander leg, or a loaded game), 1 the System A router, 2 the BFS
        // fallback, 3 the ring hop + BFS. Diagnostic; not serialized.
        std::uint8_t plan_src = 0;
        // (GOCS v57 tail): the stop byte of the leg in hand + 1
        // (ped_node_sub; 0 = the cell centre 48), and the destination's sub
        // bytes (-1 = none, set_dest_sub).
        std::uint8_t leg_stop = 0;
        std::int8_t dest_sx = -1, dest_sy = -1;
        // The last goal bytes on each axis (-1 = none yet): the lane the leg
        // in hand keeps on its cross axis, after a sidestep too (the Walk
        // goal holds the walker on its byte, 0x5D2740 L619-627).
        std::int8_t lane_x = -1, lane_y = -1;
    };

    void start_stand(Entity& e, State& s, IRng& rng) const;
    void start_walk(Entity& e, State& s, int dx, int dy) const;
    // The retail crossing scan (0x5DC8C0 port): from the position being
    // entered, walk up to 7 more cells along the crossing axis; blocked
    // when any scanned cell's approach mask covers the pedestrian's
    // row/column half; the scan ends early at the destination cell, off
    // the road grid, or at a cell whose quadrant row marks that half
    // walkable (the far kerb).
    bool crossing_blocked(int col, int row, int sub_x, int sub_y, int ddx,
                          int ddy, const State& s) const;
    // Substep gate: kerb-wait scan on pavement->roadway transitions plus
    // the footprint backstop (never step inside a vehicle box). Returns
    // Clear, Hold (kerb wait: stand), or Box (blocked by a vehicle body:
    // sidestep around it).
    enum class StepGate : std::uint8_t { Clear, Hold, Box };
    StepGate substep_gate(int from_col, int from_row, int from_sx,
                          int from_sy, int to_col, int to_row, int to_sx,
                          int to_sy, int ddx, int ddy, const State& s,
                          int& box_wx, int& box_wy) const;
    const AnimFacingShape* shape(const Entity& e) const;
    State* state_for(std::size_t entity_index);
    const State* state_for(std::size_t entity_index) const;
    // Consume/replan the BFS path toward the directed destination.
    void pick_directed_step(Entity& e, State& s, IRng& rng) const;
    // Uniform-FIFO BFS over walkable cells (planner-class match: System B).
    std::vector<std::uint32_t> find_path(int src_col, int src_row,
                                         int dest_col, int dest_row) const;
    // The System A route (core/move/ped_router.h: 0x564060 →
    // 0x5642C0 → 0x563DB0 / 0x564850) as a cell chain in find_path's
    // format; empty when the router fails or the chain leaves the recode's
    // walk model (the caller then keeps the BFS — REDUCTION).
    std::vector<std::uint32_t> ped_path(const Entity& e, const State& s,
                                        std::uint32_t salt) const;

    const CityGrid* grid_ = nullptr;
    const data::ActionsTable* actions_ = nullptr;
    AnimBankShape shapes_;
    Msvc1998Rng press_rng_{0x2E3u};
    const EntityStore* seed_store_ = nullptr;   // the path roll's index
    std::vector<State> states_;
    std::vector<std::int32_t> agent_of_;   // entity index -> states_ index (-1)
    // Per-tick path-plan budget: at fast-forward, agents cross cells
    // tick_scale x faster, so replans (full-map BFS floods) would fire
    // tick_scale x more often per tick and the sim tick cost would scale
    // with the speed level (QA: 10X went 36-75 ms/tick). Deferred agents
    // simply retry next tick (the original's planner was an incremental
    // waypoint stepper, i.e. plans also took multiple ticks under load).
    // 24 is ~3x the steady-state demand at 10X (~17 plans/tick), so the
    // backlog cannot grow unboundedly, while worst-case planning stays
    // ~7 ms/tick.
    static constexpr int kPlanBudgetPerTick = 24;
    mutable int plan_budget_ = kPlanBudgetPerTick;
    // Flat BFS workspace (epoch-stamped; avoids per-search allocation).
    bool ped_lanes_ = true;   // Diagnostic switch
    mutable std::vector<std::uint32_t> bfs_seen_;
    mutable std::vector<std::uint32_t> bfs_parent_;
    mutable std::vector<std::uint32_t> bfs_queue_;
    mutable std::uint32_t bfs_epoch_ = 0;
    // Walkability + connectivity cache, rebuilt once per tick (perf: BFS
    // floods through CityGrid::at() pointer-chasing dominated the tick at
    // ~15 ms; worse, UNREACHABLE destinations flooded the whole walkable map
    // per replan. comp_[] gives O(1) reachability so those fail instantly,
    // and walk_[] makes real searches ~5x cheaper. Rebuilt per tick so lot
    // churn / demolition stay reflected.)
    void rebuild_walk_cache() const;
    bool walk_fast(int c, int r) const {
        return c >= 0 && r >= 0 && c < walk_w_ && r < walk_h_ &&
               walk_[static_cast<std::size_t>(r) * walk_w_ + c] != 0;
    }
    // Cell-level reduction of the pedestrian model (movement.cpp for cites).
    bool cell_walkable(const Cell& c) const;
    // edge_blocked_bits without the cache-validity dance (rebuild internals).
    std::uint8_t edge_bits_raw(int col, int row, int dx, int dy) const;
    // Uncombined per-cell fence bits (2 half bits per edge, W/N/E/S nibbles);
    // combined per-crossing view is edge_blocked_bits().
    std::uint8_t fence_at(int c, int r) const {
        return c >= 0 && r >= 0 && c < walk_w_ && r < walk_h_
                   ? fence_[static_cast<std::size_t>(r) * walk_w_ + c]
                   : 0;
    }
    mutable std::vector<std::uint8_t> walk_;
    // The river-course table the router's side test reads, derived
    // with the walk cache (river_course.h).
    mutable RiverCourse river_;
    // Per-cell fence-edge half bits, from the cell's wall/fence props:
    // bits0-1 W edge (y<48 / y>=48), bits2-3 N edge (x<48 / x>=48),
    // bits4-5 E edge, bits6-7 S edge. Built with walk_ each rebuild.
    mutable std::vector<std::uint8_t> fence_;
    mutable std::vector<std::uint16_t> comp_;   // 0 = unwalkable
    mutable int walk_w_ = 0, walk_h_ = 0;
    mutable bool cache_valid_ = false;
    // Section-11 walk-quadrant rows as 4-bit masks (bit 2*qx+qy, qx = subX>=48,
    // qy = subY>=48); seeded with the stock plane (identical in all shipped
    // scenes), replaced by set_walk_quadrants().
    std::array<std::uint8_t, 94> quad_rows_;
    bool legacy_walk_ = false;
    // Crossing interaction (transient wiring; the hold PREDICATE re-derives
    // from vehicle positions every heavy tick — only the resulting
    // held_now flag is serialized, v17, because the driving watchdog reads
    // it between heavy passes; the sweep/box maps themselves stay
    // rebuild-per-tick with no GOCS fields).
    const TrafficSystem* traffic_ = nullptr;
    bool crossing_checks_ = true;
};

}  // namespace goc::core
