// The river-course table city[1254+2x] (city+0x1398, section 0 on authored
// cities; written by the 0x5330C0 river march on generated ones) and its
// side query 0x606540 / the opposite-banks test 0x606670 (The 0x4BFE00
// walk-vs-drive gate, the 0x606840 errand picker).
// Record per block column x: dword bit0 = the river BENDS in this column,
// bits 1-7 = the river's block row on reaching it (the pre-turn row on a
// bend), byte +4 = the signed bend delta (the cap row - the record row).
// No-river maps store (0, H, 0) everywhere.
// The move systems receive the CityGrid but not the section-0 capture, so
// the table is RE-DERIVED from the block content ids the march built (the
// grid's block zones): bend pieces 21 (down, cap 23 below) / 22 (up, cap 24
// above) give (1, row, cap - row); else the first straight piece 20, the
// avenue bridge 37 or the rail bridge 40 gives (0, row, 0); else (0, H, 0).
// Census: identical to section 0 on all 24 shipped .dat files (960/960
// columns — Scenarios, Tutorials, Multiplayer Scenarios) and to the
// generator's own records (test_driving pins both).
#pragma once

#include <cstdint>
#include <vector>

#include "core/map/city_grid.h"

namespace goc::core {

struct RiverCourse {
    std::vector<std::uint8_t> bend;   // record bit0
    std::vector<int> row;             // record bits 1-7 (block row)
    std::vector<int> delta;           // record +4 (signed)
    // (PLANNER-5F2F60 (a)): the river band bytes city+5336 / +5337
    // (fine rows; CityGrid::river_band_top / river_band_bottom), carried to the
    // move systems with the course table.
    int band_top = 0;
    int band_bottom = 0;

    static RiverCourse from_grid(const CityGrid& g) {
        RiverCourse rc;
        rc.band_top = g.river_band_top();
        rc.band_bottom = g.river_band_bottom();
        const int W = static_cast<int>(g.width());
        const int H = static_cast<int>(g.height());
        rc.bend.assign(static_cast<std::size_t>(W), 0);
        rc.row.assign(static_cast<std::size_t>(W), H);
        rc.delta.assign(static_cast<std::size_t>(W), 0);
        const auto zone = [&](int x, int y) {
            return static_cast<int>(
                g.block_zone(static_cast<std::size_t>(y) * W + x));
        };
        for (int x = 0; x < W; ++x) {
            int bend_y = -1, straight_y = -1;
            for (int y = 0; y < H && bend_y < 0; ++y) {
                const int z = zone(x, y);
                if (z == 21 || z == 22) bend_y = y;
                else if (straight_y < 0 && (z == 20 || z == 37 || z == 40))
                    straight_y = y;
            }
            const auto xi = static_cast<std::size_t>(x);
            if (bend_y >= 0) {
                const int cap = zone(x, bend_y) == 21 ? 23 : 24;
                int cap_y = bend_y;
                for (int y = 0; y < H; ++y)
                    if (zone(x, y) == cap) {
                        cap_y = y;
                        break;
                    }
                rc.bend[xi] = 1;
                rc.row[xi] = bend_y;
                rc.delta[xi] = cap_y - bend_y;
            } else if (straight_y >= 0) {
                rc.row[xi] = straight_y;
            }
        }
        return rc;
    }

    // 0x606540 on a fine position: -1 north of the river, +1 south, 0 on it
    // (rows 5r+1..5r+3; inside a bend's vertical run, cells 1..3 of the
    // block column are "on", cell 0 / 4 take the side the arm leaves them).
    // Off the table's columns: 0 (no side).
    int side(int fine_col, int fine_row) const {
        if (fine_col < 0) return 0;
        const int bx = fine_col / 5;
        if (bx >= static_cast<int>(row.size())) return 0;
        const auto xi = static_cast<std::size_t>(bx);
        const int r = row[xi];
        const int m = fine_col % 5;
        if (bend[xi]) {
            const int d = delta[xi];
            if (d >= 0) {
                if (5 * r + 1 > fine_row) return -1;
                if (5 * (r + d) + 3 < fine_row) return 1;
                if (m) return m == 4 ? -1 : 0;
                return 1;
            }
            if (5 * (r + d) + 1 > fine_row) return -1;
            if (5 * r + 3 < fine_row) return 1;
            if (m) return m == 4 ? 1 : 0;
            return -1;
        }
        if (5 * r + 1 > fine_row) return -1;
        return (5 * r + 3 < fine_row) ? 1 : 0;
    }

    // 0x5F2F60's band test (0x5F3040-0x5F306A): a fine row strictly inside
    // (top - 5, bottom + 5), the bytes zero-extended before the -5 / +5
    // (`cmp eax, edx; jge` / `cmp ecx, edx; jg`).
    bool near_band(int fine_row) const {
        return band_top - 5 < fine_row && fine_row < band_bottom + 5;
    }
    // 0x5F2F60's dispatch for ends on the same bank (0x606670 false): the
    // flood 0x5F6880 (a6 = 0) when either end's row is near the band, else the
    // greedy tracer 0x5F4E70. The to-end is tested first (no effect on the
    // result).
    bool same_bank_floods(int from_row, int to_row) const {
        return near_band(to_row) || near_band(from_row);
    }

    // 0x606670: both positions on a bank, and not the same one.
    bool opposite_banks(int c1, int r1, int c2, int r2) const {
        const int a = side(c1, r1), b = side(c2, r2);
        return a != 0 && b != 0 && a != b;
    }
};

}  // namespace goc::core
