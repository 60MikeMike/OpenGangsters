// Civilian population director — port of the recovered wander loop
// Tag-16 civilians run an endless 4-state
// machine with NO schedules — pick a random building-class cell anywhere,
// walk there (door dwell on arrival), rest rand%32+16 ticks inside, repeat.
// At t=0 all stock civilians sit inside buildings and every one departs
// immediately once the sim runs (steady state ~99% walking).
//
// Review 2026-11 (retail doors): a civilian leaves a building and
// heads for one through Pos6_wanderStepPavement 0x6071E0 — the template's
// rec20 DOOR table (locations.dat stage 3, core/move/template_exits.h):
// from a random side, the first side with a door whose neighbour is a
// pavement road cell (type 0, cell+0x28 bit0, a walkable section-11
// quadrant row) — the person lands just outside the door (the door byte on
// the cross axis, 4..15 / 80..91 off the shared edge on the travel axis).
// The destination is the 0x606840 roll: a threshold by rand%10, uniform
// fine-cell samples, building types 2..11 that are not booked for
// shut-down/sale and not closed, whose door test passes and that lie on
// the walker's river bank (0x606540; the 1-in-10 roll waives it), keeping
// the last accepted and stopping early with probability LV/256 on blocks
// whose land value beats the threshold; >= 100 samples once one was
// accepted. The walk runs to the destination's door point (0x5D25A0's
// second door snap on a copy).
//
// Reductions (documented): exits/entries still TELEPORT between the cell
// and its door point (the route builder's own exit leg is not modelled);
// a building with no usable door falls back to the nearest walkable cell
// (the stand-in for the vt+0x30 place-into-world fallback 0x5DB940); a Lot
// (type 1) position, which retail first relocates by a 200x160 0x60AD60
// spiral whose predicate (thunk 0x4088D7 -> 0x60DB10, resolved from the exe;
// its body is not in the static export) is untraced, counts as
// doorless; the flag-window bit10 (0x400, cleared weekly) and the works
// bit7 of the 0x4C0 test are not modelled (shut/sale bookings are); the
// picker's unbounded loop is capped (a map with no acceptable building).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/appearance.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/template_exits.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"

namespace goc::core {

class CivilianDirector {
public:
    void bind(EntityStore& entities, const CityGrid& grid, MovementSystem& movement);
    // Re-anchor after a World move (the grid lives in a std::optional whose
    // address changes when the World is moved) — same treatment as the
    // movement/traffic systems.
    void set_grid(const CityGrid* grid) { grid_ = grid; }
    // The 0x666CC0 appearance tables (null / not ready = the
    // legacy rand%400 row; the app hands them in from Heads.dat +
    // PeopleSprites.dat).
    void set_appearance(const PersonLookTables* t) { appearance_ = t; }
    // The rec20 door table (4 bytes per template). Defaults to the compiled
    // stock table; the parsed install file can be handed in instead.
    void set_template_exits(std::vector<TemplateExits> exits) {
        exits_ = std::move(exits);
    }
    // `orders` may be null; civilians with an ACTIVE explicit order yield to
    // the order executor and resume wandering when the queue empties. The
    // yield drops the errand walk this director issued and no other: a walk
    // the order's executor has issued by then, the 0x5DBF30
    // flee's above all, is the order's.
    // Called on the master update's HEAVY phase only (every other base tick,
    // city+0x86F8): the wander brain lives in the person Update vt+0x4C in
    // the original, so its dwell/rest counters count heavy ticks.
    void tick(EntityStore& entities, MovementSystem& movement,
              const OrderSystem* orders, IRng& rng, int tick_scale = 1);

    std::size_t civilian_count() const { return civs_.size(); }
    std::size_t walking_count() const {
        std::size_t n = 0;
        for (const Civ& c : civs_)
            if (c.mode == Mode::Walking) ++n;
        return n;
    }

    // Weekly civilian replenish (top the population
    // up to `target` = Constants CIVILIANS_IN_CITY, 2000 stock). Fresh
    // civilians spawn inside a random building and join the wander loop.
    // Returns the number spawned (0 on an intact city).
    int weekly_replenish(EntityStore& entities, MovementSystem& movement,
                         IRng& rng, int target);

    // (I9-I11, the mode-3 redistribute): the weekly civ16 reset
    // 0x5D1EC0 (the 0x660B70 bank walk's vt+0x50) sets order+0x0C bits
    // 10-14 := 3; the next 0x5D2740 update's mode-3 arm (L494-498) rolls
    // 0x606DC0 and teleports the civilian there (vt+4, sub 48/48), mode 0.
    // 0x606DC0: a threshold by rand%10 {10,160,160,130,110,90,70,50,30,20};
    // uniform fine-cell samples of a building type 2..11 whose 0x6071E0
    // door scan passes, keeping the last; a sample on a block whose land
    // value beats the threshold stops with probability LV/256; >= 100
    // samples once one was accepted. Applied at the rollover (retail: the
    // first update after it). Returns the civilians moved.
    int weekly_redistribute(EntityStore& entities, MovementSystem& movement, IRng& rng);
    // 0x606DC0 alone (public for the pin).
    bool pick_redistribute(const MovementSystem& movement, IRng& rng, int& col,
                           int& row) const;
    // (I9 home cells): 0x606FF0(type) (thunk 0x40427D), the home
    // re-pick of the civ16 weekly 0x5D1EC0 when the 0x609CF0 gate rejects
    // the home +0x3E/+0x3F: the 0x606DC0 threshold / land-value stop / 100-
    // sample rule over uniform fine cells whose GetType() == type (0x5D1EC0
    // passes 9) and whose 0x6071E0 door scan passes, keeping the last.
    bool pick_home(const MovementSystem& movement, IRng& rng, int type, int& col,
                   int& row) const;
    // The 0x5D1EC0 home step on one person: the 0x609CF0 gate on the home,
    // the 0x606FF0(9) re-pick on a failure (home := it), then vt+4 SetPos
    // onto the home at sub 48/48. Returns false (no move) when no home
    // could be found.
    bool weekly_home(Entity& e, std::size_t index, MovementSystem& movement, IRng& rng) const;

    // ---- the retail primitives (public for the pins) ---------------
    struct DoorPoint {
        int col = 0, row = 0, sub_x = 48, sub_y = 48;
    };
    // 0x6071E0 on the position (fc, fr, 48, 48): true = a door opened onto
    // pavement; `out` = the point just outside it. Draws rand%4 (start
    // side) always and one travel-axis sub draw on success.
    bool door_exit(int fc, int fr, const MovementSystem& movement, IRng& rng,
                   DoorPoint& out) const;
    // / S17: 0x607530, the gang AI's door point (Consolidate's GoTos) for gang
    // `gang` on (fc, fr): 0x6071E0's scan behind a block-centre arm that searches the
    // block's ring for a cell the gang runs or protects (0x609CF0 draws on each).
    bool gang_door(int fc, int fr, int gang, const MovementSystem& movement, IRng& rng,
                   DoorPoint& out) const;
    // The same predicate without the draws (does ANY side work?).
    bool has_door(int fc, int fr, const MovementSystem& movement) const;
    // 0x609CF0, the weekly recruiting-site road-exit gate (one
    // rand % 4 draw once the front gate passes; null rng = a no-draw probe). The front gate
    // and an office's link cell: GetType 1..10, flags & 0x480 clear, works state 0
    // (SITE-GATE-FLAG-WINDOW), a part answering with its master.
    bool site_gate(int fc, int fr, const MovementSystem& movement,
                   IRng* rng) const;
    // VACANT-B (2): 0x60DB50 (thunk 0x4041AB), the cell's own door test: a type 1..10
    // cell at (fc, fr) whose template opens a door onto a pavement cell, sides 0..3 in
    // order (no draw, no block-centre arm, no flag window).
    bool own_door(int fc, int fr, const MovementSystem& movement) const;
    // RING-MASTER-FORWARD: vt+0x58(gang) || vt+0x60(gang), the "runs or protects" test of
    // the 0x609F40 / 0x607530 rings and the AI planners; a part forwards both to its master
    // (0x6B7AB0 / 0x6B7AD0), whose +0x07 must be 1..10 (0x61FBE0 / 0x61FCA0).
    bool gang_holds(const Cell& c, int gang) const;
    // RING-PART-TYPE-FORWARD: the cell that answers c's GetType (vt+0x20) and vacant flag
    // (vt+0xDC). A part (class 0x781260) forwards both to its master (0x6B79A0 / 0x6B7990);
    // every other cell answers for itself. Null for a part whose master is missing.
    const Cell* type_cell(const Cell& c) const;
    // VACANT-B (2): 0x609F40 (thunk 0x4046A6), the Buy exec's phase-1 site test
    // (0x4CC470 phase 1) for gang `gang` on (fc, fr): 0x609CF0's front gate, then a vacant
    // Lot without its own door takes the block's inner cell the gang runs or protects with
    // one (0x60DB50), a block centre the office link or the ring (0x609CF0 on each held
    // cell), and the door scan on the cell found (one rand(0x13) % 4).
    bool buy_site_gate(int fc, int fr, int gang, const MovementSystem& movement,
                       IRng& rng) const;
    // 0x606840 from the walker's position: the destination BUILDING cell.
    bool pick_destination(int cur_col, int cur_row,
                          const MovementSystem& movement, IRng& rng,
                          int& dest_col, int& dest_row) const;
    // S27: 0x5D25A0, the person's errand (vt+0x84 of the civilian and the hood classes),
    // for a walker the director does not keep (city+0x64's hoods): 0x606840 from where he
    // stands, the run bit rand(0x281) & 0x3F == 0, 0x6071E0 on a copy of the destination,
    // and the walk to that door point. A man on a building cell leaves through one of its
    // doors first (the civilian walker's reduction: the route's exit leg teleports; no door
    // falls back to the nearest walkable cell). False, and no walk, when no destination or
    // exit is found (retail's vt+0x30 place-into-world fallback is not modelled).
    bool person_errand(Entity& e, std::size_t entity_index, MovementSystem& movement,
                       IRng& rng) const;

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): civ
    // wander records (mode/rest/target) round-trip in live vector order —
    // the wander loop's RNG draws follow civs_ iteration order.
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    enum class Mode : std::uint8_t { Inside, Walking };
    struct Civ {
        std::uint32_t entity_index = 0;
        Mode mode = Mode::Inside;
        bool yielded = false;   // an explicit order took control
        int rest_ticks = 0;
        std::uint16_t building_col = 0, building_row = 0;   // current/target building
    };

    const CityGrid* grid_ = nullptr;
    const PersonLookTables* appearance_ = nullptr;
    std::vector<Civ> civs_;
    std::vector<std::uint32_t> buildings_;   // replenish spawn cells (row<<16|col)
    std::vector<TemplateExits> exits_ = stock_template_exit_table();
    RiverCourse river_;

    // The door scan shared by door_exit / has_door: resolves the scan cell
    // (block-centre redirect + master), returns false when none.
    bool door_cell(int fc, int fr, int& col, int& row, const Cell*& cell) const;
    bool door_side_ok(int col, int row, int side, const Cell& cell,
                      const MovementSystem& movement) const;
    // The door scan proper (start side, the first door onto pavement, the point).
    bool door_scan(int col, int row, const Cell& cell, const MovementSystem& movement,
                   IRng& rng, DoorPoint& out) const;
    // The pre- anchor (nearest walkable cell, radius 1 then 2): the
    // doorless-building fallback.
    bool find_anchor(int bcol, int brow, const MovementSystem& movement,
                     int& acol, int& arow) const;
};

}  // namespace goc::core
