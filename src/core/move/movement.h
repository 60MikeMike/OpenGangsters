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
#include <cstdlib>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/river_course.h"
#include "core/rng/rng.h"
#include "data/xtx/actions_table.h"

namespace goc::core {

class TrafficSystem;
class CivilianDirector;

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
    // S39 (C18.2): the door scan 0x6071E0 a walk inside a building starts from (0x564060).
    void set_door_finder(const CivilianDirector* d) { door_finder_ = d; }
    // S39: a walk from (fc, fr), inside a building, starts at a door the scan finds (the
    // plan sets the walker down there; see pick_directed_step).
    bool door_start(int fc, int fr) const;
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
    const EntityStore* seed_store() const { return seed_store_; }   // test read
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
    // A man set down somewhere else by a register (the AI hire's
    // 0x6D8D10 puts him at the HQ and deletes his order; the site supply moves a
    // reserve man onto its site) loses his walk: an agent he holds becomes the
    // fresh one ensure_agent makes (Stand, no walk, no hold), in the same slot.
    // Nobody else's state moves. No agent: nothing to do.
    void reset_agent(std::size_t entity_index);
    // The spot ring a squad's setPos 0x74A5B0 deals its
    // men from. 0x60BE90 seeds it at a position (col, row, sub bytes) with a
    // side length (rand & 1) + 2 * a3 and a random start on the square;
    // 0x60BAB0 steps it 16 sub units at a time, one axis then the other, and
    // returns the first spot whose cell is a street (GetType 0) with that
    // quadrant walkable (game+0x1220), shape <= 54 and attr bit 0, jittered
    // by -4..3 per axis when the jittered cell passes too. The ring keeps its
    // position between calls; the step counter is a local of 0x60BAB0 (ebp,
    // bumped twice a step), so every call starts its run along the axis anew.
    // The sub bytes are signed chars: the seed's `sub + 16 * k` wraps as one.
    struct SpotRing {
        int col = 0, row = 0;
        std::int8_t sx = 0, sy = 0;
        int count = 0;   // +8 (written by the seed, never read by the step)
        int side = 0;    // +0xC
        int axis = 0;    // +0x10: 1 steps sub x, 0 sub y
        int dir = 1;     // +0x14 (written by the seed, never read by the step)
    };
    static void spot_ring_seed(SpotRing& ring, int col, int row, int sub_x, int sub_y, int a3,
                               IRng& rng);
    // `ring_point`, when given, receives the un-jittered ring point the spot was
    // taken from (the cell and sub bytes 0x60BAB0's tail tests the quadrant at).
    struct RingPoint {
        int col = -1, row = -1, sub_x = 0, sub_y = 0;
    };
    void spot_ring_next(SpotRing& ring, IRng& rng, int& col, int& row, int& sub_x,
                        int& sub_y, RingPoint* ring_point = nullptr) const;
    // 0x6064C0: the cell at (col, row) is a building (GetType 1..11).
    bool building_cell(int col, int row) const;
    // 0x609AC0, the cell at (col, row) is a street (GetType 0) whose
    // quadrant under the sub bytes is walkable (game+0x1220[shape][sx/48][sy/48]).
    bool street_quadrant(int col, int row, int sub_x, int sub_y) const;
    // Controlled agents skip the ambient wander; they move only when a
    // controller (orders / civilian director) issues gotos.
    // set_controlled(false) is what every release path calls. It
    // ends a hold() and gives the man back the state he had under it; with no
    // hold on record he goes uncontrolled, as before.
    void set_controlled(std::size_t entity_index, bool controlled);
    // A holder takes the man over (the arrest's cuffs, the
    // kidnap's grab, the intimidation hold): controlled, and the state he
    // had before the first hold is remembered for the release.
    void hold(std::size_t entity_index);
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
    // (PLANNER-5F2F60 (a)): the river course and band bytes (derived
    // with the walk cache), shared with the car planners' dispatch.
    const RiverCourse& river_course() const {
        if (!cache_valid_) rebuild_walk_cache();
        return river_;
    }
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
    // LANE-CHAIN (.4): one Walk goal inside a cell, its end sub bytes
    // (+14 / +15) and its sign bytes (+8 / +9: -1, 0, +1 each; both set = a diagonal goal).
    struct LaneGoal {
        std::int8_t sx = 48, sy = 48;
        std::int8_t gx = 0, gy = 0;
        bool cut = false;   // +4 bit 1 (0x563670's goals; the merge and the cut skip them)
        // W4 (.1, GOCS v87): a goal of a walk across cells (lane_far) ends in the cell
        // (dc, dr) from the one the goal before it ended in (-1..1 each), and a pass goal only
        // crosses that cell (its centre band ends it; no stop byte).
        std::int8_t dc = 0, dr = 0;
        bool pass = false;
    };
    // W4: a Walk goal in one frame of int coordinates (world px = cell * 96 + sub, or a cell's
    // sub bytes): its end and its sign bytes.
    struct WorldGoal {
        int x = 0, y = 0;
        int gx = 0, gy = 0;
        bool cut = false;
        // M4 (.1): +4 bit 0, 0x565120's a5. 0x564060's connector legs and 0x5642C0's
        // same-cell leg carry 1; 0x562990 does not roll such a goal and 0x565F00 re-makes it.
        bool flag = false;
    };
    // 0x565120 inside one cell (start and end on the same cell, not in a building): the
    // goals in run order. |dy| <= |dx| walks y then x, else x then y; an axis with no
    // distance gets no goal.
    static std::vector<LaneGoal> lane_route(int ax, int ay, int bx, int by);
    // A post man's copy of the squad's goals, re-rooted at his sub position (mx, my): the
    // 0x565E40 prefix (0x564060 = 0x565120 to the first goal's end), then per goal 0x562990
    // (the end byte along its axis rolled +/- 8 * (rand % 4), sign draw first, until
    // quad(sx, sy) holds, at most 25 in-range rolls; the cross byte from the point before),
    // then 0x563670: 0x563B40 drops the goals with no sign, 0x5633F0 merges, the corner cut.
    template <class Quad>
    static std::vector<LaneGoal> lane_copy(int mx, int my, const std::vector<LaneGoal>& squad,
                                           IRng& rng, Quad&& quad);
    // 0x565F00's 0x562990 loop and 0x563670 over the goals `l` copied for a man at (mx, my), in
    // one frame; quad(x, y) is 0x609AC0 at that point of the frame. M4: leg(px, py, x, y) is
    // 0x565120(that point, that end, flag 1) in the frame, its goals in walk order (flagged),
    // which 0x565F00 splices in for a flagged goal that is first or follows an unflagged one.
    template <class Quad, class Leg>
    static std::vector<WorldGoal> lane_chain(int mx, int my, std::vector<WorldGoal> l, IRng& rng,
                                             Quad&& quad, Leg&& leg);
    template <class Quad>
    static std::vector<WorldGoal> lane_chain(int mx, int my, std::vector<WorldGoal> l, IRng& rng,
                                             Quad&& quad) {
        return lane_chain(mx, my, std::move(l), rng, quad,
                          [](int, int, int, int) { return std::vector<WorldGoal>{}; });
    }
    // W4 (.1): a post man's copy when he is not on the squad's first goal's cell. The
    // 0x565E40 prefix is 0x564060 from his Pos6 to that goal's (PedRouter: 0x5642C0's same-bank
    // arm 0x563DB0 -> 0x564850, the bridge arm 0x5643A0), the squad's goals follow (world px),
    // and lane_chain rolls and cuts them all; the result is cut into the mover's per-cell lane
    // goals. False when the router finds no route (the caller keeps its old walk).
    bool lane_far(std::size_t entity_index, int col, int row, int sx, int sy,
                  const std::vector<WorldGoal>& squad, IRng& rng,
                  std::vector<LaneGoal>& out) const;
    // W4: the walk-order goals of 0x564060 between two Pos6 on street cells (PedRouter, a6 0)
    // in world px, with the path roll's salt of `entity_index` at re-plan count `repath`.
    bool route_goals(std::size_t entity_index, int fc, int fr, int fsx, int fsy, int tc, int tr,
                     int tsx, int tsy, std::uint8_t repath,
                     std::vector<WorldGoal>& out) const;
    // The goals the walk just issued runs inside its destination cell (order_goto clears
    // them); the walk ends on the last goal's bytes.
    void set_lane(std::size_t entity_index, const std::vector<LaneGoal>& goals);
    // Test read: the agent's lane goals (empty when none / no agent).
    std::vector<LaneGoal> lane_of(std::size_t entity_index) const;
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
        // Heavy ticks the agent has waited on the plan
        // budget in a row (0 = planned, or needed none). Derived, not saved.
        std::uint32_t plan_wait = 0;
        // Paths this agent has dropped at the walk step's off-plan drift
        // rule.
        // Derived, not saved.
        std::uint32_t drift_replans = 0;
    };
    WalkProbe walk_probe(std::size_t entity_index) const;
    // True while a directed walk is actually LIVE (issued, not yet done).
    // An interloper (reactive combat's chase legs, escort holds)
    // can cancel_goto() the agent mid-walk — the walk is then neither
    // done nor active, and a waiter polling goto_done alone deadlocks
    // until its watchdog. Waiters poll BOTH and re-issue when idle.
    bool goto_active(std::size_t entity_index) const;
    void cancel_goto(std::size_t entity_index);
    // The walk goals go and he stands where he is. Retail's order
    // install empties the goal stack (0x407FD1 = 0x5631B0) and the person's step is the
    // walk goal's own (0x5D2740 L605-L610), so nothing finishes the step he was on.
    // cancel_goto alone leaves an undirected walker finishing his leg to the next cell's
    // centre (the wander arm of tick). No-op unless he is walking with no directed walk.
    void halt_walk(Entity& e, std::size_t entity_index, IRng& rng);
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
        // A hold on record and what `controlled` was before it:
        // 0 none, 1 he was uncontrolled, 2 he was controlled. Saved in bits
        // 4-5 of the v13 state flags byte (GOCS v62; earlier files have 0).
        std::uint8_t hold_restore = 0;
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
        std::uint16_t plan_wait = 0;   // WalkProbe::plan_wait (derived, not saved)
        std::uint32_t drift_replans = 0;   // WalkProbe::drift_replans (derived, not saved)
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
        // LANE-CHAIN (GOCS v82 tail): the in-cell goals (set_lane), the next one to run, and
        // the one in hand's end bytes (-1 = no axis / no lane goal in hand).
        std::vector<LaneGoal> lane;
        std::uint8_t lane_at = 0;
        std::int8_t lane_stop_x = -1, lane_stop_y = -1;
    };

    void start_stand(Entity& e, State& s, IRng& rng) const;
    // FLEE-SPEED: the walk row a directed leg plays. The flee goal 5 (0x5DBF30, the
    // recode's auto GoTo while Entity::flee_from1 is set) plays action 3 (Flee: 0x5D7110
    // case 5, +17 = 3); otherwise the Walk goal's speed byte, Run or Walk.
    static std::uint8_t walk_action(const Entity& e, const State& s);
    static bool fleeing(const Entity& e, const State& s) {
        return s.directed && e.flee_from1 != 0;
    }
    // 0x5D2740 case 5 (L2350-L2352): the flee steps 4 px a person update on its heading
    // (0x60AC10 / 0x60AC50 with a2 = 4), the speed class, not the anim's stride bytes.
    static constexpr int kFleeStepPx = 4;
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
    // LANE-CHAIN / W4: start the next lane goal, or end the walk after the last.
    void run_lane_goal(Entity& e, State& s) const;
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
    const CivilianDirector* door_finder_ = nullptr;   // S39: 0x564060's 0x6071E0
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

// LANE-CHAIN: MovementSystem::lane_copy, 0x565F00 for a man in the squad's cell.
template <class Quad>
std::vector<MovementSystem::LaneGoal> MovementSystem::lane_copy(
    int mx, int my, const std::vector<LaneGoal>& squad, IRng& rng, Quad&& quad) {
    std::vector<LaneGoal> out;
    if (squad.empty()) return out;
    // 0x565E40: the route from the man to the first Walk goal's Pos, pushed at the head.
    std::vector<WorldGoal> l;
    for (const LaneGoal& g : lane_route(mx, my, squad.front().sx, squad.front().sy))
        l.push_back({g.sx, g.sy, g.gx, g.gy, g.cut});
    for (const LaneGoal& g : squad) l.push_back({g.sx, g.sy, g.gx, g.gy, g.cut});
    for (const WorldGoal& g : lane_chain(mx, my, std::move(l), rng, quad)) {
        LaneGoal k;
        k.sx = static_cast<std::int8_t>(g.x);
        k.sy = static_cast<std::int8_t>(g.y);
        k.gx = static_cast<std::int8_t>(g.gx);
        k.gy = static_cast<std::int8_t>(g.gy);
        k.cut = g.cut;
        out.push_back(k);
    }
    return out;
}

// W4 (.1): 0x565F00's passes over a copied goal list in one coordinate frame (world
// px for a man off the post cell, the post cell's sub bytes for one on it): 0x562990 on every
// goal, then 0x563670.
template <class Quad, class Leg>
std::vector<MovementSystem::WorldGoal> MovementSystem::lane_chain(int mx, int my,
                                                                  std::vector<WorldGoal> l,
                                                                  IRng& rng, Quad&& quad,
                                                                  Leg&& leg) {
    // 0x562990 on every unflagged goal (0x564060 passes flag 0 inside a cell, and the crawler
    // 0x564850's goals carry +4 = 0), the point before it the previous goal's end. The roll
    // moves the end byte inside the goal's own cell (+14 / +15). M4 (.1, 0x565F00
    // 00565F00.txt): a flagged goal (0x564060's connector legs, 0x5642C0's same-cell leg) that
    // is first, or follows an unflagged goal, is replaced by 0x565120 from the point before it
    // to its end (flag 1; none pushed: the goal stays and the point does not move); a flagged
    // goal after a flagged one goes to 0x562990, which returns at once on +4 bit 0.
    const auto sgn = [](int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); };
    const auto cell_of = [](int v) { return v >= 0 ? v / 96 : -1 - (-1 - v) / 96; };
    int px = mx, py = my;
    std::vector<WorldGoal> spliced;
    spliced.reserve(l.size());
    bool first = true, prev_flag = false;
    for (WorldGoal& g : l) {
        if (g.flag) {
            const bool remake = first || !prev_flag;
            first = false;
            prev_flag = true;
            if (remake) {
                std::vector<WorldGoal> s = leg(px, py, g.x, g.y);
                if (s.empty()) {
                    spliced.push_back(g);
                    continue;
                }
                for (WorldGoal& q : s) {
                    q.flag = true;
                    spliced.push_back(q);
                }
                px = spliced.back().x;
                py = spliced.back().y;
                continue;
            }
            spliced.push_back(g);
            px = g.x;
            py = g.y;
            continue;
        }
        first = false;
        prev_flag = false;
        const bool x_goal = g.gy == 0;   // 0x562990 tests +9 first, then +8
        const int whole = x_goal ? g.x : g.y;
        const int base_cell = cell_of(whole) * 96;
        const int base = whole - base_cell;
        int v = base;
        for (int tries = 0; tries < 25;) {
            const bool up = (rng.next_u32() % 2u) != 0;
            const int k = 8 * static_cast<int>(rng.next_u32() % 4u);
            const int nv = up ? base + k : base - k;
            if (nv < 0 || nv > 0x5F) continue;   // <= 0x5F on the unsigned word
            ++tries;
            v = nv;
            if (x_goal ? quad(base_cell + nv, py) : quad(px, base_cell + nv)) break;
        }
        if (x_goal) {
            g.x = base_cell + v;
            g.y = py;
            g.gx = sgn(g.x - px);
        } else {
            g.x = px;
            g.y = base_cell + v;
            g.gy = sgn(g.y - py);
        }
        px = g.x;
        py = g.y;
        spliced.push_back(g);
    }
    // 0x563670 opens with 0x563B40: a goal with neither sign goes.
    std::vector<WorldGoal> k;
    for (const WorldGoal& g : spliced)
        if (g.gx != 0 || g.gy != 0) k.push_back(g);
    if (k.size() < 2) return k;
    // 0x5633F0: a goal followed by one of the same signs at the same Pos goes; two goals
    // on one axis the same way become the second's end, and one turning back drops the
    // first.
    for (std::size_t i = 1; i < k.size();) {
        WorldGoal& a = k[i - 1];
        const WorldGoal& b = k[i];
        if (a.cut || b.cut) {
            ++i;
            continue;
        }
        if (a.gx == b.gx && a.gy == b.gy && a.x == b.x && a.y == b.y) {
            k.erase(k.begin() + static_cast<std::ptrdiff_t>(i - 1));
            continue;
        }
        const bool on_x = a.gx != 0 && a.gy == 0 && b.gx == a.gx && b.gy == 0;
        const bool on_y = a.gy != 0 && a.gx == 0 && b.gy == a.gy && b.gx == 0;
        if (on_x || on_y) {
            const int d = on_x ? (b.x - a.x) / a.gx : (b.y - a.y) / a.gy;
            if (d <= 0) {
                k.erase(k.begin() + static_cast<std::ptrdiff_t>(i - 1));
            } else {
                a.x = b.x;
                a.y = b.y;
                k.erase(k.begin() + static_cast<std::ptrdiff_t>(i));
            }
            continue;
        }
        ++i;
    }
    // 0x563670's corner cut over each x-then-y / y-then-x pair with neither goal cut yet;
    // the point before a goal is the goal before it, or his start.
    for (std::size_t i = 1; i < k.size(); ++i) {
        WorldGoal& a = k[i - 1];
        WorldGoal& b = k[i];
        if (a.cut || b.cut) continue;
        const int ppx = i >= 2 ? k[i - 2].x : mx;
        const int ppy = i >= 2 ? k[i - 2].y : my;
        if (a.gx != 0 && a.gy == 0 && b.gx == 0 && b.gy != 0) {
            const int l1 = std::abs(a.x - ppx), l2 = std::abs(b.y - a.y);
            if (l1 > 8 && l2 > 8) {
                WorldGoal d;
                d.x = a.x;
                d.y = a.y + 8 * b.gy;
                d.gx = a.gx;
                d.gy = b.gy;
                d.cut = true;
                a.x = a.x - 8 * a.gx;
                k.insert(k.begin() + static_cast<std::ptrdiff_t>(i), d);
                ++i;   // the next pair is (b, the goal after it)
            } else if (l1 > 8) {
                b.gx = a.gx;
                b.cut = true;
                a.x = a.x - l2 * a.gx;
            } else if (l2 > 8) {
                a.gy = b.gy;
                a.cut = true;
                a.y = a.y + l1 * b.gy;
            }
        } else if (a.gy != 0 && a.gx == 0 && b.gy == 0 && b.gx != 0) {
            const int l1 = std::abs(a.y - ppy), l2 = std::abs(b.x - a.x);
            if (l1 > 8 && l2 > 8) {
                WorldGoal d;
                d.x = a.x + 8 * b.gx;
                d.y = a.y;
                d.gx = b.gx;
                d.gy = a.gy;
                d.cut = true;
                a.y = a.y - 8 * a.gy;
                k.insert(k.begin() + static_cast<std::ptrdiff_t>(i), d);
                ++i;
            } else if (l1 > 8) {
                b.gy = a.gy;
                b.cut = true;
                a.y = a.y - l2 * a.gy;
            } else if (l2 > 8) {
                a.gx = b.gx;
                a.cut = true;
                a.x = a.x + l1 * b.gx;
            }
        }
    }
    return k;
}

}  // namespace goc::core
