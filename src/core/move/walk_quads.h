// The STOCK section-11 walk-quadrant plane (city+0x1220, g_styleQuadrantPlane
// [94][2][2]) as per-shape 4-bit masks (bit 2*qx+qy). Byte-identical across
// every shipped scenario .dat (one sha1 over 30
// files), so it doubles as engine data for generated cities. Read: lanes
// 0..3/8..11 = the kerb half (e.g. shape 0 southbound = subX<48 pavement);
// corners 4..7/12..15 = the single pavement corner quadrant; corner exits
// 16..19 = 3 quadrants; kerb bulb 20 + alley 41 = all four; medians 37..39,
// through lane 54, ground/park family 56..63 and river 68+ = none.
//
// Shared by the movement system (pedestrian walkability, 0x606450) and the
// city generator's street-door test (0x609CF0 — a
// door opens onto a type-0 cell whose quadrant row is nonzero).
#pragma once

#include <cstddef>
#include <cstdint>

namespace goc::core {

inline constexpr std::size_t kWalkQuadShapes = 94;

inline constexpr std::uint8_t kStockQuadRows[kWalkQuadShapes] = {
    3, 12, 5, 10, 2, 8,  4,  1, 3, 12, 5, 10, 2, 8, 4, 1,   // 0..15
    11, 14, 13, 7, 15, 5, 10, 3, 12, 1, 2, 4,  8, 2, 8, 1,  // 16..31
    4, 0, 0, 0, 0, 0, 0, 0, 0, 15, 0, 0, 0, 0, 0, 0,        // 32..47
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,         // 48..63
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,         // 64..79
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};              // 80..93

// Any walkable quadrant on a type-0 cell of this shape (the 0x6071E0 /
// 0x609CF0 test `plane[4*shape+0..3]` has a nonzero byte).
inline bool stock_quad_walkable(std::uint8_t shape) {
    return shape < kWalkQuadShapes && kStockQuadRows[shape] != 0;
}

}  // namespace goc::core
