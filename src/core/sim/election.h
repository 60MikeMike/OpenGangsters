// The retail election race record helpers (race object 0x4BBD30 at
// city+0x2554; ): the shared
// pieces the World's weekly tick, the AI task 50 and the player's Run for
// Office executor all use, so the three entry paths stay one behaviour.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/map/city_grid.h"
#include "core/orders/order_system.h"

namespace goc::core::election {

// 0x40840E: the gang's 1-based slot in the race (3..6 = extras), 0 = not
// standing.
inline int slot_of(const PoliticsState& p, int gang) {
    for (int i = 0; i < 4; ++i)
        if (p.race_extras[static_cast<std::size_t>(i)] == gang) return i + 3;
    return 0;
}

// The record's +8 candidate count: principals present + extras.
inline int candidate_count(const PoliticsState& p) {
    int n = (p.principal_a_index1 != 0 || p.principal_a_is_mayor) ? 1 : 0;
    if (p.principal_b_index1 != 0) ++n;
    for (const std::int8_t e : p.race_extras)
        if (e >= 0) ++n;
    return n;
}

// ElectionRace_AddParticipant 0x4BC040: append the gang unless it already
// stands (dedupe by the gang byte +248) or the four extra slots are full.
inline bool add_participant(PoliticsState& p, int gang) {
    if (gang < 0 || gang > 3 || slot_of(p, gang) != 0) return false;
    for (auto& e : p.race_extras)
        if (e < 0) {
            e = static_cast<std::int8_t>(gang);
            return true;
        }
    return false;
}

// 0x4BC0A0: remove the gang's extra slot and compact the rest down.
inline void remove_participant(PoliticsState& p, int gang) {
    std::size_t w = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        const std::int8_t e = p.race_extras[i];
        if (e < 0 || e == gang) continue;
        p.race_extras[w++] = e;
    }
    while (w < 4) p.race_extras[w++] = -1;
}

// Gang_TerritoryLandValueSum 0x6DD210 (thunk 0x407D01): the land-value sum
// over the gang's claimed blocks (each cell carries its block's +0x68 LV;
// cells are block-major, 25 per block).
inline long long territory_lv_sum(const CityGrid& grid, std::size_t g) {
    if (g > 3) return 0;
    long long sum = 0;
    for (std::uint32_t br = 0; br < grid.height(); ++br)
        for (std::uint32_t bc = 0; bc < grid.width(); ++bc) {
            const auto* cl = grid.block_claims(bc, br);
            if (!cl || (*cl)[g] == 0) continue;
            const std::size_t blk =
                static_cast<std::size_t>(br) * grid.width() + bc;
            sum += grid.cells()[blk * 25].land_value;
        }
    return sum;
}

// The lawyer's Run for Office order gate, 0x760880 case 0x28 ('('):
// no race running (city+0x2555 phase byte 0) -> -9; a gang NOT yet standing
// also needs phase <= 4 (-1), the Constants min-blocks territory (-8,
// dword_902894) and cash >= the weekly campaign cost LVsum / divisor (-7,
// dword_902814 — no entry fee exists); a standing gang passes (1).
inline int office_gate(const PoliticsState& p, const CityGrid* grid, int gang,
                       std::int64_t cash, int min_blocks, int divisor) {
    if (p.race_phase == 0) return -9;
    if (slot_of(p, gang) == 0) {
        if (p.race_phase > 4) return -1;
        if (!grid || grid->claimed_blocks(gang) < min_blocks) return -8;
        const long long cost = territory_lv_sum(*grid, static_cast<std::size_t>(gang)) /
                               (divisor > 0 ? divisor : 1);
        if (cost > cash) return -7;
    }
    return 1;
}

}  // namespace goc::core::election
