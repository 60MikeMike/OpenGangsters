#include "core/combat/combat.h"

#include <cmath>
#include <utility>

#include "core/map/city_grid.h"

namespace goc::core {

// sub_5A80A0 @0x5A80CA..0x5A80EA: id 1->2 rifle, 2->3 shotgun, 3->1 tommy,
// 4/5->5 bat/crowbar, 9/10->0 pistol, 11->6 knife; everything else -> none.
int fire_weapon_row(int weapon_id) {
    switch (weapon_id) {
        case 1: return 2;
        case 2: return 3;
        case 3: return 1;
        case 4: case 5: return 5;
        case 9: case 10: return 0;
        case 11: return 6;
        default: return -1;
    }
}

// sub_465150 @0x465221..0x465248: same map plus weapon-in-hand 0 -> Fist row 4.
int cc_weapon_row(int weapon_id) {
    if (weapon_id == 0) return 4;
    return fire_weapon_row(weapon_id);
}

// sub_60ACF0: dist = floor(sqrt((96*dCol + dSubX)^2 + (96*dRow + dSubY)^2));
// combat divides by 96 (idiv 60h @0x51688B).
int range_cells(int col_a, int row_a, int sub_ax, int sub_ay,
                int col_b, int row_b, int sub_bx, int sub_by) {
    const double dx = 96.0 * (col_b - col_a) + (sub_bx - sub_ax);
    const double dy = 96.0 * (row_b - row_a) + (sub_by - sub_ay);
    const int fine = static_cast<int>(std::sqrt(dx * dx + dy * dy));
    return fine / 96;
}

// chance = atk * wobble * base / (100 * def)  (@0x516911..0x516925).
int hit_chance(const data::HitDamageTables& t, int atk_class, int def_class,
               int weapon_row, int range, int wobble) {
    if (def_class <= 0) def_class = 1;
    const int base = t.hit(weapon_row, range);
    return atk_class * wobble * base / (100 * def_class);
}

ShotResult fire_shot(const data::HitDamageTables& t, int atk_class, int def_class,
                     int weapon_id, int range, IRng& rng) {
    const int row = fire_weapon_row(weapon_id);
    const int wobble = static_cast<int>(rng.next_u32() % 40u) + 80;   // 80..119
    const int chance = hit_chance(t, atk_class, def_class, row, range, wobble);
    const int roll = static_cast<int>(rng.next_u32() % 100u) + 1;     // 1..100
    if (roll >= chance) return ShotResult::MissOrGraze;
    const int dmg = t.damage(row, range, static_cast<int>(rng.next_u32() & 7u));
    return (dmg >= 3) ? ShotResult::Killed : ShotResult::MissOrGraze;  // 3/4 kill
}

bool cc_swing(const data::HitDamageTables& t, int atk_class, int def_class,
              int weapon_in_hand, int range, IRng& rng) {
    const int row = cc_weapon_row(weapon_in_hand);
    const int wobble = static_cast<int>(rng.next_u32() % 40u) + 80;
    const int chance = hit_chance(t, atk_class, def_class, row, range, wobble);
    const int roll = static_cast<int>(rng.next_u32() % 100u) + 1;
    return roll < chance;
}

namespace {

// Blocked test shared by the two line-walkers: the cell must exist and be
// open ground (cell vtbl+0x20 GetType() <= 0 @0x609333 — type 0 = land;
// every built cell blocks). Coordinates are eighth-cell units.
inline bool los_cell_open(const CityGrid& grid, int ex, int ey) {
    if (ex < 0 || ey < 0) return false;
    const Cell* c = grid.at(static_cast<std::uint32_t>(ex >> 3),
                            static_cast<std::uint32_t>(ey >> 3));
    return c != nullptr && c->type == 0;
}

// sub_6092D0 (X-major Bresenham over eighth-cells): steps adx times along
// x (xstep = +/-1), y follows the error term; re-tests the crossed cell
// whenever the walk is outside the START cell (the original compares
// against the entry cell, not the previous step's — kept exact).
bool los_walk_xmajor(const CityGrid& grid, int x, int y, int adx, int dy,
                     int xstep) {
    int err = 2 * dy - adx;                       // v7 @0x6092D7
    const int cx0 = x >> 3, cy0 = y >> 3;
    if (!los_cell_open(grid, x, y)) return false;
    if (adx == 0) return true;
    for (int remaining = adx; remaining > 0; --remaining) {
        if (err < 0) {
            err += 2 * dy;
        } else {
            err += 2 * dy - 2 * adx;
            ++y;
        }
        x += xstep;
        if ((x >> 3) != cx0 || (y >> 3) != cy0) {
            if (!los_cell_open(grid, x, y)) return false;
        }
    }
    return true;
}

// sub_609410 (Y-major twin): steps dy times along +y, x follows the error.
bool los_walk_ymajor(const CityGrid& grid, int x, int y, int adx, int dy,
                     int xstep) {
    int err = 2 * adx - dy;                       // v7 @0x609414
    const int cx0 = x >> 3, cy0 = y >> 3;
    if (!los_cell_open(grid, x, y)) return false;
    if (dy == 0) return true;
    for (int remaining = dy; remaining > 0; --remaining) {
        if (err < 0) {
            err += 2 * adx;
        } else {
            err += 2 * adx - 2 * dy;
            x += xstep;
        }
        ++y;
        if ((x >> 3) != cx0 || (y >> 3) != cy0) {
            if (!los_cell_open(grid, x, y)) return false;
        }
    }
    return true;
}

}  // namespace

// los_ClearLine 0x609200: endpoints in the same cell are trivially clear;
// otherwise positions convert to eighth-cell units (sub / 12 + 8 * cell),
// the walk is normalised to ascending y, and the major axis picks the
// runner. The a3 pavement-refinement flag is the walkers' extra test on
// cell bytes +0x28/+0x29 — every combat caller passes 0, so it is not
// modeled here.
bool los_clear(const CityGrid& grid, int col_a, int row_a, int sub_ax,
               int sub_ay, int col_b, int row_b, int sub_bx,
               [[maybe_unused]] int sub_by) {
    if (col_a == col_b && row_a == row_b) return true;   // @0x609211
    int ax = sub_ax / 12 + 8 * col_a;
    int bx = sub_bx / 12 + 8 * col_b;
    int ay = sub_ay / 12 + 8 * row_a;
    // Original quirk @0x60925E: ebp still holds B's sub_x/12 when B's
    // eighth-row is formed — B's sub_y never participates.
    int by = sub_bx / 12 + 8 * row_b;
    if (by < ay) {                                       // ascending-y walk
        std::swap(ax, bx);
        std::swap(ay, by);
    }
    const int dy = by - ay;
    const int dx = bx - ax;
    const int xstep = dx > 0 ? 1 : -1;
    const int adx = dx > 0 ? dx : -dx;
    if (dy < adx) return los_walk_xmajor(grid, ax, ay, adx, dy, xstep);
    return los_walk_ymajor(grid, ax, ay, adx, dy, xstep);
}

}  // namespace goc::core
