// The tag-36 HQ-patrol spies — see spy_patrol.h.
#include "core/move/spy_patrol.h"

namespace goc::core {

namespace {

// 0x631190's 32 x 4 slot table (stack init L7-130): row r gives the
// waypoint slot of gangs 0..3 (24 permutations, then rows 0..7 again).
constexpr std::uint8_t kPerm[32][4] = {
    {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,2,3,1},{0,3,1,2},{0,3,2,1},{1,0,2,3},{1,0,3,2},
    {1,2,0,3},{1,2,3,0},{1,3,0,2},{1,3,2,0},{2,0,1,3},{2,0,3,1},{2,1,0,3},{2,1,3,0},
    {2,3,0,1},{2,3,1,0},{3,0,1,2},{3,0,2,1},{3,1,0,2},{3,1,2,0},{3,2,0,1},{3,2,1,0},
    {0,1,2,3},{0,1,3,2},{0,2,1,3},{0,2,3,1},{0,3,1,2},{0,3,2,1},{1,0,2,3},{1,0,3,2}};

// 0x630C50 fear rows by slot (after vt+0x68(g, 64) for every gang).
constexpr std::uint8_t kSlotFear[3][4] = {
    {96, 160, 128, 160}, {128, 96, 160, 128}, {160, 128, 96, 96}};

}  // namespace

void SpyPatrol::build_waypoints(Spy& s, const std::vector<GangDef>& gangs,
                                const CityGrid& grid, IRng& rng) {
    // The four fronts first (gang +0x24 destroyed state / +0x2D0 == -1 /
    // front +0x56 == 0xFFFF -> none), then the one draw.
    std::array<Waypoint, 4> front{};
    std::array<bool, 4> have{};
    for (std::size_t g = 0; g < 4; ++g) {
        if (g >= gangs.size() || !gangs[g].active || gangs[g].hq_col < 0) continue;
        const Cell* c = grid.at(static_cast<std::uint32_t>(gangs[g].hq_col),
                                static_cast<std::uint32_t>(gangs[g].hq_row));
        if (!c || !c->premises || c->premises->tile_col == 0xFFFF) continue;
        // The recode keeps the front tile's col/row only; the pos6 sub
        // bytes (+0x5A) read as the cell centre.
        front[g] = Waypoint{c->premises->tile_col, c->premises->tile_row, 48, 48};
        have[g] = true;
    }
    const std::uint32_t row = rng.next_u32() & 0x1Fu;   // rand(0x1C2) & 0x1F
    for (std::size_t g = 0; g < 4; ++g) {
        const std::size_t k = kPerm[row][g];
        s.wp[k] = have[g] ? front[g] : Waypoint{};
    }
}

int SpyPatrol::live_count(const EntityStore& entities) const {
    int n = 0;
    const auto& all = entities.all();
    for (const Spy& s : spies_)
        if (s.entity_index < all.size() && all[s.entity_index].alive) ++n;
    return n;
}

void SpyPatrol::tick(EntityStore& entities, MovementSystem& movement,
                     const CivilianDirector& civ, const OrderSystem* orders,
                     IRng& rng, int tick_scale) {
    auto& all = entities.all_mutable();
    for (Spy& s : spies_) {
        if (s.entity_index >= all.size()) continue;
        Entity& e = all[s.entity_index];
        // +0x24 state 0x10000000 (removed) / not alive: no update.
        if (!e.alive || !e.on_map() || e.custody) continue;
        // A higher goal (an explicit order / reaction) runs first (0x4033EB).
        if (orders) {
            const OrderQueue* q = orders->queue(s.entity_index);
            if (q && q->has_current()) continue;
        }
        // The class-36 update owns the walker: no ambient idle shuffle
        // between its legs (the 32-tick Stop stands still).
        movement.set_controlled(s.entity_index, true);
        if (s.phase == 1) {                       // walking (0x568870)
            if (!movement.goto_done(s.entity_index)) continue;
            movement.cancel_goto(s.entity_index);
            s.phase = 2;
            s.wait = 32;                          // 0x40124E(0, 32)
            continue;
        }
        if (s.phase == 2) {                       // the Stop goal
            s.wait -= tick_scale;
            if (s.wait > 0) continue;
            s.phase = 0;
        }
        // Phase 0: the next set waypoint (L52-74).
        Waypoint dest;
        int tries = 0;
        for (;;) {
            s.wp_index = static_cast<std::uint16_t>((s.wp_index + 1) & 3);
            ++tries;
            dest = s.wp[s.wp_index];
            if (dest.set()) break;
            if (tries >= 4) {
                dest = Waypoint{e.home_col, e.home_row, 48, 48};   // +0x3E/+0x3F
                break;
            }
        }
        int dcol = dest.col, drow = dest.row;
        if (tries == 4) {                         // 0x4056E1 -> 0x606840
            int rc = 0, rr = 0;
            if (civ.pick_destination(e.fine_col, e.fine_row, movement, rng, rc, rr)) {
                dcol = rc;
                drow = rr;
            }
        }
        CivilianDirector::DoorPoint door;         // 0x6071E0 on the dest
        if (!civ.door_exit(dcol, drow, movement, rng, door)) continue;   // phase 0 again
        // Indoors (a spy standing on a building cell) leaves through a door
        // of it first, as the civilian walker does.
        if (!movement.walkable(e.fine_col, e.fine_row)) {
            CivilianDirector::DoorPoint out;
            if (!civ.door_exit(e.fine_col, e.fine_row, movement, rng, out)) continue;
            e.fine_col = static_cast<std::uint16_t>(out.col);
            e.fine_row = static_cast<std::uint16_t>(out.row);
            e.sub_x = static_cast<std::int8_t>(out.sub_x);
            e.sub_y = static_cast<std::int8_t>(out.sub_y);
        }
        movement.order_goto(s.entity_index, door.col, door.row);
        s.phase = 1;
    }
}

void SpyPatrol::weekly(EntityStore& entities, MovementSystem& movement,
                       const CivilianDirector& civ, const std::vector<GangDef>& gangs,
                       const CityGrid& grid, IRng& rng) {
    auto& all = entities.all_mutable();
    for (Spy& s : spies_) {
        if (s.entity_index >= all.size()) continue;
        Entity& e = all[s.entity_index];
        if (!e.alive || !e.on_map()) continue;
        s.b98 = 0;                                 // 0x631130
        s.b9a = 0;
        build_waypoints(s, gangs, grid, rng);      // 0x631190
        // 0x5D1EC0: the goal reset (kind 36 keeps its phase word: the mode-3
        // stamp is kind 16 only), then home sub 48/48 through the 0x609CF0
        // gate and vt+4.
        s.phase = 0;
        s.wait = 0;
        (void)civ.weekly_home(e, s.entity_index, movement, rng);   // + 0x606FF0(9)
    }
}

void SpyPatrol::spawn(EntityStore& entities, const std::vector<GangDef>& gangs,
                      const CityGrid& grid, IRng& rng) {
    // 0x663480: the first slot 0..2 no listed spy holds.
    // The list holds live spies only (the tick purge 0x6635D0 compacts the
    // destroyed ones out), so a dead spy's slot is free again.
    std::array<bool, 3> used{};
    const auto& all = entities.all();
    for (const Spy& s : spies_)
        if (s.slot < 3 && s.entity_index < all.size() && all[s.entity_index].alive)
            used[s.slot] = true;
    std::uint32_t slot = 0;
    while (slot < 3 && used[slot]) ++slot;
    Spy s;
    s.slot = slot;
    build_waypoints(s, gangs, grid, rng);          // 0x630C50 -> 0x631190
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 36;
    e.source_section = 0xFE;                       // runtime spawn
    e.gang = -1;
    for (std::size_t g = 0; g < 4; ++g) {
        e.attitude_hostility[g] = 64;              // vt+0x68(g, 64)
        e.attitude_fear[g] = slot < 3 ? kSlotFear[slot][g] : 128;
    }
    // Reduction: 0x663480 never places the object; stand it on its first
    // set waypoint (none -> it stays off the map, the keeper's count only).
    for (const Waypoint& w : s.wp)
        if (w.set()) {
            e.fine_col = w.col;
            e.fine_row = w.row;
            e.sub_x = 48;
            e.sub_y = 48;
            e.home_col = static_cast<std::uint8_t>(w.col & 0xFF);
            e.home_row = static_cast<std::uint8_t>(w.row & 0xFF);
            break;
        }
    s.b99 = static_cast<std::uint8_t>(rng.next_u32() % 3 + 1);   // +0x99
    s.entity_index = static_cast<std::uint32_t>(entities.size());
    entities.add(e);
    spies_.push_back(s);
}

int SpyPatrol::keeper(EntityStore& entities, const std::vector<GangDef>& gangs,
                      const CityGrid& grid, IRng& rng, std::uint32_t week) {
    const int n = live_count(entities);
    if (n == 3) return 0;
    int spawned = 0;
    if (week != 0) {
        if (owed_ >= 3 - n) {
            ++counter_;
            if (counter_ == 2 || counter_ == 4 || counter_ == 8) {
                --owed_;
                spawn(entities, gangs, grid, rng);
                ++spawned;
            }
        } else {
            owed_ = 3 - n;
            counter_ = 0;
        }
    } else {
        for (int k = 3 - n; k > 0; --k) {
            spawn(entities, gangs, grid, rng);
            ++spawned;
        }
    }
    return spawned;
}

}  // namespace goc::core
