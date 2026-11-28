// The combat goal choreography (see choreo.h).
#include "core/combat/choreo.h"

#include <algorithm>
#include <cstdlib>

#include "core/move/civilian_director.h"
#include "core/move/movement.h"

namespace goc::core {

namespace {

int sign(int v) { return v > 0 ? 1 : (v < 0 ? -1 : 0); }

bool in_building(const CityGrid* grid, const Entity& e) {   // 0x6064C0
    if (!grid) return false;
    const Cell* c = grid->at(e.fine_col, e.fine_row);
    return c && c->type >= 1 && c->type <= 11;
}

void burn_death(Entity& e) {
    e.burning = false;
    e.action = 13;   // the death column (vt+0x30 Die)
}

}  // namespace

bool set_on_fire(Entity& e, const BurnEnv& env, IRng& rng) {
    if (e.kind != EntityKind::Person || !e.alive) return false;
    e.alive = false;   // life state 4 (| 0x20000000): no longer alive
    e.burning = true;
    int dx = 0, dy = 0;
    if (in_building(env.grid, e)) {
        CivilianDirector::DoorPoint door;
        if (!env.civilians || !env.movement ||
            !env.civilians->door_exit(e.fine_col, e.fine_row, *env.movement, rng, door)) {
            burn_death(e);   // no escape: vt+0x30 at once
            return true;
        }
        dx = sign(door.col - static_cast<int>(e.fine_col));
        dy = sign(door.row - static_cast<int>(e.fine_row));
        e.sub_x = static_cast<std::int8_t>(rng.next_u32() % 96);   // rng(0x2A4)
        e.sub_y = static_cast<std::int8_t>(rng.next_u32() % 96);   // rng(0x2A5)
    } else {
        dx = static_cast<int>(rng.next_u32() % 3) - 1;   // rng(0x1D7)
        dy = static_cast<int>(rng.next_u32() % 3) - 1;   // rng(0x1D8)
    }
    if (dx == 0) dx = dy == 0 ? 1 : 0;
    e.burn_dx = static_cast<std::int8_t>(dx);
    e.burn_dy = static_cast<std::int8_t>(dy);
    e.burn_timer = static_cast<std::uint8_t>(rng.next_u32() % 100);   // rng(0x2A6)
    return true;
}

bool person_die_drift(Entity& e, const CityGrid* grid, int walk_dx, int walk_dy,
                      IRng& rng) {
    if (e.kind != EntityKind::Person) return false;
    if (!e.alive && !e.burning) return false;   // state bits neither 0 nor 4
    int dx = walk_dx, dy = walk_dy;
    if (dx == 0 && dy == 0) {
        dx = static_cast<int>(rng.next_u32() % 3) - 1;
        dy = static_cast<int>(rng.next_u32() % 3) - 1;
    }
    // city+0x94C -> an octant, rotated by -1..+1 (0x5DBBC6..).
    const int oct = (static_cast<int>(rng.next_u32() % 3) +   // rng(0x1CE)
                     MovementSystem::facing_from_delta(dx, dy) - 1 + 8) & 7;
    static constexpr int kOx[8] = {-1, -1, -1, 0, 1, 1, 1, 0};
    static constexpr int kOy[8] = {1, 0, -1, -1, -1, 0, 1, 1};
    dx = kOx[oct];
    dy = kOy[oct];
    // On a road cell the shape keeps him off the kerb side.
    const Cell* c = grid ? grid->at(e.fine_col, e.fine_row) : nullptr;
    if (c && c->type == 0) {
        const auto coin = [&]() { return static_cast<int>(rng.next_u32() % 2); };
        const auto bit = [&]() { return (rng.next_u32() & 1u) != 0; };
        switch (c->shape) {
            case 0: if (dx == -1) dx = coin(); break;       // rng(0x1CF)
            case 1: if (dx == 1) dx = coin() - 1; break;    // rng(0x1D0)
            case 2: if (dy == -1) dy = coin(); break;       // rng(0x1D1)
            case 3: if (dy == 1) dy = coin() - 1; break;    // rng(0x1D2)
            case 4:
                if (dx == -1 && dy == -1) {                 // rng(0x1D3)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 5:
                if (dx == 1 && dy == -1) {                  // rng(0x1D4)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 6:
                if (dx == 1 && dy == 1) {                   // rng(0x1D5)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            case 7:
                if (dx == -1 && dy == 1) {                  // rng(0x1D6)
                    if (bit()) dy = 0; else dx = 0;
                }
                break;
            default: break;
        }
    }
    e.alive = false;
    e.burning = false;
    e.flee_from1 = 0;
    (void)rng.next_u32();   // vt+0x80 head: rng(0x296) & 7, a flag bit the recode does not keep
    if (e.anim_set == 12) {
        e.action = 23;
    } else {
        static constexpr std::uint8_t kRow[8] = {23, 24, 25, 26, 28, 29, 30, 31};
        e.action = kRow[rng.next_u32() % 8];                // rng(0x1C9)
    }
    e.frame = 0;
    e.falling = true;
    e.facing = MovementSystem::facing_from_delta(dx, dy);   // 0x401938
    return true;
}

int tick_falling(std::vector<Entity>& all, int tick_scale,
                 std::vector<std::size_t>* ended_at) {
    const int ts = tick_scale > 0 ? tick_scale : 1;
    int ended = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!e.falling) continue;
        const int f = e.frame + ts;
        if (f >= kFallFrames) {
            e.falling = false;
            e.frame = 0;
            e.action = 13;
            ++ended;
            if (ended_at) ended_at->push_back(i);
        } else {
            e.frame = static_cast<std::uint8_t>(f);
        }
    }
    return ended;
}

int tick_burning(std::vector<Entity>& all, const CityGrid* grid, int tick_scale,
                 std::vector<std::size_t>* died) {
    const int ts = tick_scale > 0 ? tick_scale : 1;
    int deaths = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (!e.burning) continue;
        if (e.burn_timer >= 100) {
            burn_death(e);
            ++deaths;
            if (died) died->push_back(i);
            continue;
        }
        e.burn_timer = static_cast<std::uint8_t>(
            std::min(255, static_cast<int>(e.burn_timer) + ts));
        int sx = static_cast<int>(e.sub_x) + ts * kBurnStride * e.burn_dx;
        int sy = static_cast<int>(e.sub_y) + ts * kBurnStride * e.burn_dy;
        int col = e.fine_col, row = e.fine_row;
        while (sx < 0) { sx += 96; --col; }
        while (sx > 95) { sx -= 96; ++col; }
        while (sy < 0) { sy += 96; --row; }
        while (sy > 95) { sy -= 96; ++row; }
        if (col != e.fine_col || row != e.fine_row) {
            const Cell* next = (grid && col >= 0 && row >= 0)
                                   ? grid->at(static_cast<std::uint32_t>(col),
                                              static_cast<std::uint32_t>(row))
                                   : nullptr;
            // vt+0x20 class != 0 (built) or the off-map zone (> 0x36; the
            // recode grid edge) -> Die in place.
            if (!next || next->type != 0) {
                burn_death(e);
                ++deaths;
                if (died) died->push_back(i);
                continue;
            }
            e.fine_col = static_cast<std::uint16_t>(col);
            e.fine_row = static_cast<std::uint16_t>(row);
        }
        e.sub_x = static_cast<std::int8_t>(sx);
        e.sub_y = static_cast<std::int8_t>(sy);
    }
    return deaths;
}

ImpactPuff spawn_impact_puff(const Entity& target, IRng& rng) {
    ImpactPuff p;
    p.col = target.fine_col;
    p.row = target.fine_row;
    p.variant = static_cast<std::uint8_t>(rng.next_u32() % 3);   // ctor rng(0x2E6)
    int x = static_cast<int>(rng.next_u32() % 48) + target.sub_x - 24;   // rng(0x273)
    int y = static_cast<int>(rng.next_u32() % 48) + target.sub_y - 24;   // rng(0x274)
    p.sub_x = static_cast<std::int8_t>(x < 0 ? 0 : (x > 95 ? 95 : x));
    p.sub_y = static_cast<std::int8_t>(y < 0 ? 0 : (y > 95 ? 95 : y));
    p.life = 32;
    return p;
}

bool flee_far_enough(const Entity& e, const Entity& threat) {
    const int dx = (static_cast<int>(e.fine_col) - threat.fine_col) * 96 + e.sub_x - threat.sub_x;
    const int dy = (static_cast<int>(e.fine_row) - threat.fine_row) * 96 + e.sub_y - threat.sub_y;
    return std::abs(dx) > 960 || std::abs(dy) > 960;
}

}  // namespace goc::core
