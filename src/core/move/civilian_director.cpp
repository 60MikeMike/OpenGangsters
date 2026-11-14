#include "core/move/civilian_director.h"

#include <algorithm>

namespace goc::core {
namespace {

inline std::uint32_t pack_cell(int col, int row) {
    return (static_cast<std::uint32_t>(row) << 16) |
           static_cast<std::uint32_t>(col & 0xFFFF);
}

// Destination filter (sub_606840): building-class cells, dispatch type 2..11.
inline bool building_class(const Cell& c) {
    return c.type >= 2 && c.type <= 11 && !c.levels.empty();
}

// The 0x6071E0 / 0x609CF0 side table (switch cases 0..3): the step and
// which sub the door byte overrides (x for the N/S sides, y for W/E).
struct DoorSide {
    int dx, dy;
    bool sets_x;
};
constexpr DoorSide kSides[4] = {
    {-1, 0, false},   // 0 west:  v20 (sub_y) = door
    {0, 1, true},     // 1 south: v19 (sub_x) = door
    {0, -1, true},    // 2 north
    {1, 0, false},    // 3 east
};

// 0x606840 thresholds by rand%10 (disasm 0x60688C: case 2/3 = 30 then the
// fall-through +20 +20 +20 +20 +10 +10 +10; case 1 = 30 + any bank).
constexpr int kPickThreshold[10] = {10, 30, 140, 140, 110, 90, 70, 50, 30, 20};

}  // namespace

// The pre- anchor: the nearest walkable cell around the building
// (radius 1, then radius 2). Kept only as the doorless-building fallback.
bool CivilianDirector::find_anchor(int bcol, int brow, const MovementSystem& movement,
                                   int& acol, int& arow) const {
    for (int radius = 1; radius <= 2; ++radius) {
        for (int dy = -radius; dy <= radius; ++dy) {
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != radius) continue;
                const int nc = bcol + dx, nr = brow + dy;
                if (movement.walkable(nc, nr)) {
                    acol = nc;
                    arow = nr;
                    return true;
                }
            }
        }
    }
    return false;
}

// 0x6071E0 head: the scan cell. Built positions only (`GetType() > 0 &&
// < 11`); at a block centre a type-2 office jumps through its link words
// (+86/+88 = the premises front tile) and any other type steps one column
// west, then parts forward to their master (0x5C4610). A Lot (type 1) is
// first relocated by retail's 200x160 0x60AD60 spiral (predicate thunk
// 0x4088D7 -> 0x60DB10, whose body the static export lacks) — treated as
// doorless here.
bool CivilianDirector::door_cell(int fc, int fr, int& col, int& row,
                                 const Cell*& cell) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    cell = grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    if (!cell || cell->type < 2 || cell->type > 10) return false;
    col = fc;
    row = fr;
    if (col % 5 == 2 && row % 5 == 2) {
        if (cell->type == 2) {
            if (!cell->premises || cell->premises->tile_col == 0xFFFF) return false;
            col = cell->premises->tile_col;
            row = cell->premises->tile_row;
        } else {
            col -= 1;
        }
        cell = grid_->at(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!cell) return false;
        if (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF) {
            col = cell->master_col;
            row = cell->master_row;
            cell = grid_->at(static_cast<std::uint32_t>(col),
                             static_cast<std::uint32_t>(row));
            if (!cell) return false;
        }
    }
    return true;
}

// One side of the door scan: a door on that side (byte != 0xFF) opening
// onto a pavement road cell — GetType() == 0, cell+0x28 bit0, and a
// nonzero city+0x1220 quadrant row for its shape.
bool CivilianDirector::door_side_ok(int col, int row, int side, const Cell& cell,
                                    const MovementSystem& movement) const {
    const TemplateExits ex = cell.word_0c < exits_.size()
                                 ? exits_[cell.word_0c]
                                 : TemplateExits{0xFF, 0xFF, 0xFF, 0xFF};
    if (ex[static_cast<std::size_t>(side)] == 0xFF) return false;
    const DoorSide& s = kSides[side];
    const int nc = col + s.dx, nr = row + s.dy;
    if (nc < 0 || nr < 0) return false;
    const Cell* n = grid_->at(static_cast<std::uint32_t>(nc), static_cast<std::uint32_t>(nr));
    if (!n || n->type != 0 || !(n->attr & 1u)) return false;
    const auto& quads = movement.walk_quad_rows();
    return n->shape < quads.size() && quads[n->shape] != 0;
}

bool CivilianDirector::has_door(int fc, int fr, const MovementSystem& movement) const {
    int col = 0, row = 0;
    const Cell* cell = nullptr;
    if (!door_cell(fc, fr, col, row, cell)) return false;
    for (int side = 0; side < 4; ++side)
        if (door_side_ok(col, row, side, *cell, movement)) return true;
    return false;
}

// 0x609CF0 (thunk 0x408C33) — the recruiting-site road-exit gate of the
// weekly supply 0x661160. The 0x6071E0 door scan's twin with two
// differences read off the body: GetType 1..10 passes the front gate, and a
// block-centre position (x%5 == 2, y%5 == 2) must be a type-2 premises
// (redirected to its tile, +0x56/+0x58) — any other centre cell fails
// outright (0x6071E0 steps one cell west instead). One rand(0x13) % 4 start
// side is drawn once the front gate passes; the result is whether ANY side
// has a door onto pavement (the start side only orders the scan).
// Reduction (as door_cell): the vt+0x88 & 0x480 flag window and vt+0xC8
// are not modelled.
bool CivilianDirector::site_gate(int fc, int fr, const MovementSystem& movement,
                                 IRng* rng) const {
    if (!grid_ || fc < 0 || fr < 0) return false;
    const Cell* cell =
        grid_->at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr));
    if (!cell || cell->type < 1 || cell->type > 10) return false;
    int col = fc, row = fr;
    if (col % 5 == 2 && row % 5 == 2) {
        if (cell->type != 2 || !cell->premises ||
            cell->premises->tile_col == 0xFFFF)
            return false;
        col = cell->premises->tile_col;
        row = cell->premises->tile_row;
        cell = grid_->at(static_cast<std::uint32_t>(col),
                         static_cast<std::uint32_t>(row));
        if (!cell || cell->type < 1 || cell->type > 10) return false;
    }
    // rand(0x13) % 4 (no draw for the null-rng probe: same result).
    int side = rng ? static_cast<int>(rng->next_u32() % 4u) : 0;
    for (int k = 0; k < 4; ++k) {
        if (door_side_ok(col, row, side, *cell, movement)) return true;
        side = (side + 1) & 3;
    }
    return false;
}

// 0x6071E0 Pos6_wanderStepPavement on (fc, fr, 48, 48).
bool CivilianDirector::door_exit(int fc, int fr, const MovementSystem& movement,
                                 IRng& rng, DoorPoint& out) const {
    int col = 0, row = 0;
    const Cell* cell = nullptr;
    if (!door_cell(fc, fr, col, row, cell)) return false;
    int side = static_cast<int>(rng.next_u32() % 4u);   // rand(0x13) % 4
    bool found = false;
    for (int k = 0; k < 4 && !found; ++k) {
        if (door_side_ok(col, row, side, *cell, movement)) found = true;
        else side = (side + 1) & 3;
    }
    if (!found) return false;
    const DoorSide& s = kSides[side];
    const TemplateExits ex = exits_[cell->word_0c];
    out.col = col + s.dx;
    out.row = row + s.dy;
    out.sub_x = 48;
    out.sub_y = 48;
    // The travel-axis sub: just inside the shared edge (one draw).
    const int jitter = static_cast<int>(rng.next_u32() % 12u);
    if (s.dx < 0) out.sub_x = 92 - jitter;
    else if (s.dx > 0) out.sub_x = jitter + 4;
    if (s.dy < 0) out.sub_y = 92 - jitter;
    else if (s.dy > 0) out.sub_y = jitter + 4;
    // The cross-axis sub = the door byte.
    if (s.sets_x) out.sub_x = ex[static_cast<std::size_t>(side)];
    else out.sub_y = ex[static_cast<std::size_t>(side)];
    return true;
}

// 0x606840 Pos6_pickRandomRoadSpot_weighted (the errand roll).
bool CivilianDirector::pick_destination(int cur_col, int cur_row,
                                        const MovementSystem& movement,
                                        IRng& rng, int& dest_col,
                                        int& dest_row) const {
    if (!grid_) return false;
    const int roll = static_cast<int>(rng.next_u32() % 10u);
    const int threshold = kPickThreshold[roll];
    const bool any_bank = (roll == 1);
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    // Retail runs until an accepted sample stops early or >= 100 samples
    // hold one; its sample counter v15 is a BYTE (the >= 100 exit waits for
    // the wrap back into 100..255 after a long empty search). It never gives
    // up. GUARD: a map without one acceptable building would spin forever
    // (its do/while(!v18) never exits) — cap the EMPTY search.
    constexpr int kEmptySearchCap = 100 * 64;
    std::uint8_t samples = 0;
    for (int total = 0; !stop; ++total, ++samples) {
        if (samples >= 100 && accepted) break;
        if (!accepted && total >= kEmptySearchCap) break;
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x),
                                  static_cast<std::uint32_t>(y));
        if (!c || c->type < 2 || c->type > 11) continue;
        // (vt+0x88 & 0x4C0): the shut-down / sale bookings set bit6 (+7);
        // vt+0xC8 (closed): the closure countdown.
        if (c->pending_disposal != 0 || c->closed_weeks != 0) continue;
        DoorPoint probe;
        if (!door_exit(x, y, movement, rng, probe)) continue;   // on a copy
        if (!any_bank) {
            const int a = river_.side(x, y), b = river_.side(cur_col, cur_row);
            if (a != 0 && b != 0 && a != b) continue;   // the other bank
        }
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv)
            stop = true;
        accepted = true;
        dest_col = x;
        dest_row = y;
    }
    return accepted;
}

void CivilianDirector::bind(EntityStore& entities, const CityGrid& grid,
                            MovementSystem& movement) {
    grid_ = &grid;
    civs_.clear();
    buildings_.clear();
    river_ = RiverCourse::from_grid(grid);
    for (const Cell& c : grid.cells()) {
        if (!building_class(c)) continue;
        // Replenish spawn cells: buildings a civilian can leave (a door onto
        // pavement — or, doorless, the fallback anchor).
        int ac = 0, ar = 0;
        if (!has_door(c.fine_col, c.fine_row, movement) &&
            !find_anchor(c.fine_col, c.fine_row, movement, ac, ar))
            continue;
        buildings_.push_back(pack_cell(c.fine_col, c.fine_row));
    }

    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16) continue;
        Civ c;
        c.entity_index = static_cast<std::uint32_t>(i);
        c.mode = Mode::Inside;
        // All stock civilians depart in slot 0; stagger within ~1000 ticks
        // (1 slot) so 2,000 walkers don't pop out on the same tick.
        c.rest_ticks = static_cast<int>((e.id * 61u) % 1000u);
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        civs_.push_back(c);
        movement.ensure_agent(i);
        movement.set_controlled(i, true);
    }
}

int CivilianDirector::weekly_replenish(EntityStore& entities,
                                       MovementSystem& movement, IRng& rng,
                                       int target) {
    if (!grid_ || buildings_.empty()) return 0;
    int alive = 0;
    for (const Entity& e : entities.all())
        if (e.kind == EntityKind::Person && e.raw_tag == 16 && e.alive) ++alive;
    int spawned = 0;
    while (alive + spawned < target && spawned < 64) {   // bounded per week
        const std::uint32_t pick = buildings_[rng.next_u32() % buildings_.size()];
        Entity e;
        e.id = 0xFFE00000u + static_cast<std::uint32_t>(entities.id_size());
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.source_section = 0xFE;   // runtime replenish (not scenario data)
        e.gang = -1;
        e.fine_col = static_cast<std::uint16_t>(pick & 0xFFFF);
        e.fine_row = static_cast<std::uint16_t>(pick >> 16);
        e.sub_x = 48;
        e.sub_y = 48;
        // Mobile_init2's +0x24 roll (0x5D1FB0 -> 0x4A4380 ->
        // 0x5A2CD0) runs ahead of the class init's own picks.
        if (appearance_) roll_mobile_face(e, *appearance_, rng);
        if (appearance_ && appearance_->ready()) {
            // The AO2 init roll 0x460640 — gender bit0 = rand(0x18C)
            // % 10 < 1 (female), then the 0x666CC0 pick.
            e.gender = static_cast<std::uint8_t>((rng.next_u32() % 10u) >= 1u ? 1 : 2);
            if (!pick_appearance(e, *appearance_, rng))
                e.sprite_row = static_cast<std::uint16_t>(rng.next_u32() % 400u * 4u);
        } else {
            e.sprite_row = static_cast<std::uint16_t>(rng.next_u32() % 400u * 4u);
        }
        entities.add(e);
        const std::size_t idx = entities.size() - 1;
        Civ c;
        c.entity_index = static_cast<std::uint32_t>(idx);
        c.mode = Mode::Inside;
        c.rest_ticks = 16 + static_cast<int>(rng.next_u32() % 32u);
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        civs_.push_back(c);
        movement.ensure_agent(idx);
        movement.set_controlled(idx, true);
        ++spawned;
    }
    return spawned;
}

// 0x606DC0 (thunk 0x4013F7), the mode-3 redistribute pick.
bool CivilianDirector::pick_redistribute(const MovementSystem& movement, IRng& rng,
                                         int& col, int& row) const {
    if (!grid_) return false;
    static constexpr int kThreshold[10] = {10, 160, 160, 130, 110, 90, 70, 50, 30, 20};
    const int threshold = kThreshold[rng.next_u32() % 10u];   // rand(0x12) % 10
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    // The sample counter v11 is a byte; the unbounded empty search is capped
    // as pick_destination's (a map with no acceptable building).
    constexpr int kEmptySearchCap = 100 * 64;
    std::uint8_t samples = 0;
    for (int total = 0; !stop; ++total) {
        if (samples >= 100 && accepted) break;
        if (!accepted && total >= kEmptySearchCap) break;
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        ++samples;
        // vt+0x20 GetType in 1..11, then (the same cell again) not a Lot.
        if (!c || c->type < 2 || c->type > 11) continue;
        DoorPoint probe;   // 0x6071E0 on a copy
        if (!door_exit(x, y, movement, rng, probe)) continue;
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv) stop = true;
        accepted = true;
        col = x;
        row = y;
    }
    return accepted;
}

bool CivilianDirector::pick_home(const MovementSystem& movement, IRng& rng, int type,
                                 int& col, int& row) const {
    if (!grid_) return false;
    static constexpr int kThreshold[10] = {10, 160, 160, 130, 110, 90, 70, 50, 30, 20};
    const int threshold = kThreshold[rng.next_u32() % 10u];   // rand(0x12) % 10
    const std::uint32_t fw = grid_->fine_width(), fh = grid_->fine_height();
    if (fw == 0 || fh == 0) return false;
    bool accepted = false, stop = false;
    constexpr int kEmptySearchCap = 100 * 64;   // as pick_redistribute
    int samples = 0;
    for (int total = 0; !stop; ++total) {
        if (samples >= 100 && accepted) break;
        if (!accepted && total >= kEmptySearchCap) break;
        const int x = static_cast<int>(rng.next_u32() % fw);
        const int y = static_cast<int>(rng.next_u32() % fh);
        const Cell* c = grid_->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        ++samples;
        if (!c || c->type != type) continue;
        DoorPoint probe;   // 0x4065F0 = 0x6071E0 on the sample
        if (!door_exit(x, y, movement, rng, probe)) continue;
        const int lv = c->land_value;   // block+0x68
        if (threshold < lv && static_cast<int>(rng.next_u32() & 0xFFu) < lv) stop = true;
        accepted = true;
        col = x;
        row = y;
    }
    return accepted;
}

bool CivilianDirector::weekly_home(Entity& e, std::size_t index, MovementSystem& movement,
                                   IRng& rng) const {
    int hc = e.home_col, hr = e.home_row;
    if (!site_gate(hc, hr, movement, &rng)) {   // 0x408C33 = 0x609CF0
        if (!pick_home(movement, rng, 9, hc, hr)) return false;   // 0x40427D(9)
        e.home_col = static_cast<std::uint8_t>(hc);
        e.home_row = static_cast<std::uint8_t>(hr);
    }
    movement.cancel_goto(index);
    e.fine_col = static_cast<std::uint16_t>(hc);   // vt+4 SetPos, sub 0x3030
    e.fine_row = static_cast<std::uint16_t>(hr);
    e.sub_x = 48;
    e.sub_y = 48;
    return true;
}

int CivilianDirector::weekly_redistribute(EntityStore& entities, MovementSystem& movement,
                                          IRng& rng) {
    if (!grid_ || buildings_.empty()) return 0;
    auto& all = entities.all_mutable();
    // (I9): the 0x660B70 walk's civ16 weekly 0x5D1EC0 for every
    // civilian first (the home gate / re-pick / home SetPos), then the
    // next update's mode-3 arm below (the 0x606DC0 pick).
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size() || c.yielded) continue;
        Entity& e = all[c.entity_index];
        if (!e.alive || !e.on_map()) continue;
        (void)weekly_home(e, c.entity_index, movement, rng);
    }
    int moved = 0;
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size() || c.yielded) continue;
        Entity& e = all[c.entity_index];
        if (!e.alive || !e.on_map()) continue;
        int x = 0, y = 0;
        if (!pick_redistribute(movement, rng, x, y)) continue;
        movement.cancel_goto(c.entity_index);
        e.fine_col = static_cast<std::uint16_t>(x);   // vt+4 SetPos, sub 0x3030
        e.fine_row = static_cast<std::uint16_t>(y);
        e.sub_x = 48;
        e.sub_y = 48;
        c.mode = Mode::Inside;   // mode 0: the next update rolls an errand
        c.rest_ticks = 0;
        c.building_col = e.fine_col;
        c.building_row = e.fine_row;
        ++moved;
    }
    return moved;
}
void CivilianDirector::tick(EntityStore& entities, MovementSystem& movement,
                            const OrderSystem* orders, IRng& rng, int tick_scale) {
    if (!grid_ || buildings_.empty()) return;
    auto& all = entities.all_mutable();
    // Is the directed walk the agent holds (in flight, or finished
    // and not yet read below) the errand this director issued? An errand runs
    // to a door point of c.building (door_exit's point, one cell off the
    // door cell on the door's side) and none is issued while an order is
    // current, so a walk to anywhere else was issued after it, by the order's
    // executor. Read off saved state only (the mode, the building, the
    // walk's destination): a loaded game decides as the running one did.
    const auto errand_walk_in_hand = [&](const Civ& c) {
        if (c.mode != Mode::Walking) return false;
        const MovementSystem::WalkProbe p = movement.walk_probe(c.entity_index);
        if (!p.has_agent || (!p.directed && !p.done)) return false;
        int col = 0, row = 0;
        const Cell* cell = nullptr;
        if (!door_cell(c.building_col, c.building_row, col, row, cell)) return false;
        for (const DoorSide& s : kSides)
            if (p.dest_col == col + s.dx && p.dest_row == row + s.dy) return true;
        return false;
    };
    for (Civ& c : civs_) {
        if (c.entity_index >= all.size()) continue;
        Entity& e = all[c.entity_index];
        if (!e.on_map()) continue;

        // Explicit orders take precedence over the wander loop.
        if (orders) {
            const OrderQueue* q = orders->queue(c.entity_index);
            if (q && q->has_current()) {
                if (!c.yielded) {
                    // The yield drops the errand walk and no other.
                    // Retail's flee (0x5DBF30) empties the goal stack itself
                    // (0x5631B0: the errand's walk goals), zeroes the errand
                    // machine's mode (order +0xC &= 0xFFFF83FF) and pushes the
                    // flee goal; nothing takes that goal off but its own end.
                    // This yield runs a tick after an order that started
                    // inside OrderSystem::tick (the flee) had its walk issued,
                    // and cancelling whatever was live left the executor
                    // waiting on a walk that was neither done nor active: the
                    // shot-at civilian stood where he was.
                    if (errand_walk_in_hand(c)) movement.cancel_goto(c.entity_index);
                    c.yielded = true;
                }
                continue;
            }
            if (c.yielded) {   // order finished: resume from wherever we are
                c.yielded = false;
                c.mode = Mode::Inside;
                c.building_col = e.fine_col;
                c.building_row = e.fine_row;
                c.rest_ticks = 16 + static_cast<int>(rng.next_u32() % 32u);
            }
        }

        if (c.mode == Mode::Inside) {
            c.rest_ticks -= tick_scale;
            if (c.rest_ticks > 0) continue;
            // The errand roll (0x606840) from where the civilian is.
            int dbx = -1, dby = -1;
            if (!pick_destination(c.building_col, c.building_row, movement,
                                  rng, dbx, dby)) {
                c.rest_ticks = 64;
                continue;
            }
            // (I7): 0x5D25A0 rolls the run bit right after the
            // destination (order+12 bit 4 = (rand(0x281) & 0x3F) == 0 —
            // the 1-in-64 runners), ahead of the door snap.
            const bool run = (rng.next_u32() & 0x3Fu) == 0;
            // 0x5D25A0: the route runs to the destination's door point.
            DoorPoint dest;
            if (!door_exit(dbx, dby, movement, rng, dest)) {
                c.rest_ticks = 64;
                continue;
            }
            // Leave: through a door of the current building (0x6071E0); a
            // civilian already outdoors (a finished order, an unreachable
            // errand) walks on from where he stands; a doorless building
            // falls back to its nearest walkable cell.
            DoorPoint out;
            const bool outdoors =
                movement.walkable(c.building_col, c.building_row);
            if (outdoors) {
                out.col = e.fine_col;
                out.row = e.fine_row;
                out.sub_x = e.sub_x;
                out.sub_y = e.sub_y;
            } else if (!door_exit(c.building_col, c.building_row, movement,
                                  rng, out)) {
                int ac = 0, ar = 0;
                if (!find_anchor(c.building_col, c.building_row, movement, ac,
                                 ar)) {
                    c.rest_ticks = 64;   // boxed-in building: try again later
                    continue;
                }
                out = DoorPoint{ac, ar, 48, 48};
            }
            e.fine_col = static_cast<std::uint16_t>(out.col);
            e.fine_row = static_cast<std::uint16_t>(out.row);
            e.sub_x = static_cast<std::int8_t>(out.sub_x);
            e.sub_y = static_cast<std::int8_t>(out.sub_y);
            c.building_col = static_cast<std::uint16_t>(dbx);
            c.building_row = static_cast<std::uint16_t>(dby);
            movement.order_goto(c.entity_index, dest.col, dest.row);
            movement.set_dest_sub(c.entity_index, dest.sub_x, dest.sub_y);
            movement.set_run(c.entity_index, run);
            c.mode = Mode::Walking;
            continue;
        }

        // Walking: on arrival (or give-up) enter the target building.
        if (!movement.goto_done(c.entity_index)) continue;
        if (movement.goto_arrived(c.entity_index)) {
            e.fine_col = c.building_col;
            e.fine_row = c.building_row;
            e.sub_x = 48;
            e.sub_y = 48;
            e.action = static_cast<std::uint8_t>(data::PersonAction::Stand);
            e.frame = 0;
        } else {
            // Unreachable destination: rest where we are (stays outdoors).
            c.building_col = e.fine_col;
            c.building_row = e.fine_row;
        }
        movement.cancel_goto(c.entity_index);
        // Door dwell (64 + rand&0x7F) + inside rest (rand%32 + 16).
        c.rest_ticks = 64 + static_cast<int>(rng.next_u32() & 0x7Fu) +
                       static_cast<int>(rng.next_u32() % 32u) + 16;
        c.mode = Mode::Inside;
    }
}

}  // namespace goc::core
