// Runtime building-appearance synthesis — ports of the locations.dat level-
// stack generators:
//   0x726C40 Appearance_GenerateLevelStack  (initial build roll)
//   0x726670 Appearance_RegenLevelStack     (state-3 completion re-roll)
//   0x7265D0 Appearance_SetUnderWorksMask   (works slab mask writer)
// operating directly on the recode's Cell appearance fields (levels /
// level_lifts / word_0c templateIdx / def_tile_lo / def_tile_hi /
// tile_skip_mask — the 1:1 embedded-object mapping in city_grid.h).
//
// The generators read the locations.dat registry (rec20 Template records,
// rec24 TileChoiceGroups, cut-away LUTs A/B — 17 §1.4). Two sources:
//   * parse_locations(bytes)  — the exact on-disk tables (cursor-exact walk,
//     same grammar as assets/locations_dat.cpp; core stays assets-free).
//   * derive_from_grid(grid)  — a fallback synthesized from the city's own
//     baked stacks (per-template middle/roof pools + observed def words),
//     used until the app wires the real file through set_appearance_registry.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/rng/rng.h"

namespace goc::core {

// rec24 TileChoiceGroup (24 B on disk): tab0 = middle-floor grids, tab1 =
// attic grids (optional), tab2 = roof grids.
struct AppearanceGroup {
    std::vector<std::uint16_t> tab0;
    std::vector<std::uint16_t> tab1;
    std::vector<std::uint16_t> tab2;
};

// rec20 Template record (20 B on disk): base ground grid (identity with the
// record index in stock data — probe 308/308) + the variant group ids.
struct AppearanceTemplate {
    std::uint16_t base = 0;
    std::vector<std::uint8_t> variants;
};

struct AppearanceRegistry {
    std::vector<AppearanceTemplate> templates;   // rec20
    std::vector<AppearanceGroup> groups;         // rec24
    // Cut-away stub pools (17 §1.4): index 0 is UNREACHABLE by design —
    // the pick is lut[1 + rng % (n-1)] (stock A=[541..544], B=[545..548]).
    std::vector<std::uint16_t> lut_a;            // defLo pool
    std::vector<std::uint16_t> lut_b;            // defHi pool
    // (1.2): the three 32-byte record banks, game[509..514] =
    // registry +0x3C..+0x50. Each record is a 16-word ruin table indexed by
    // the 0x528170 neighbour mask: A = ground (stock 489..504), B = middle
    // (505..520), C = second from top on a roofed stack (521..536). Empty on
    // the derive_from_grid fallback.
    using RuinBank = std::vector<std::array<std::uint16_t, 16>>;
    RuinBank bank_a, bank_b, bank_c;
    // +0x0E after a re-skin: LUT D[0] (1.3). Stock value until parsed.
    std::uint16_t ruin_def_lo = 541;
    // categoryBase[14] (map+0x834): template = type_starts[structuralType] +
    // kind. Stock values; structuralType 3 = business masters (95 + kind).
    std::array<std::int32_t, 14> type_starts{0,   95,  95,  95,  245, 245, 245,
                                             246, 249, 263, 267, 270, 306, 307};

    bool valid() const { return !templates.empty(); }

    // Exact registry from raw Graphics/Map Graphics/locations.dat bytes
    // (rec20/rec24/LUT walk per 10_loaders §4 + probe_rec20_rec24.py).
    static std::optional<AppearanceRegistry> parse_locations(
        const std::vector<std::uint8_t>& bytes);

    // Fallback: synthesize per-template middle/roof pools + def-word LUTs
    // from the loaded city's baked appearance stacks. Approximates the rec24
    // groups (union over variants actually placed in this scene).
    static AppearanceRegistry derive_from_grid(const CityGrid& grid);
};

// 0x7265D0 (faithful writer): mask = all level bits when `rebuild` (state 3)
// else bit0 only. W19-6: the renderer now draws the retail closing-plane
// back-fill caps for masked levels (grids 537/538/539) instead
// of hiding the stack, so BOTH arms are live — rebuilds cap every level,
// state-4 new builds carry the ground-only construction slab.
void set_under_works_mask(Cell& c, bool rebuild);

// 0x726670 (byte-exact port): ALWAYS clears the mask; when works_state == 3
// re-rolls defLo/defHi + the whole level body reusing the existing level
// count (guard 3 <= n <= 5; the roof stays in the SAME variant group; attic
// half-steps are lost — lifts become 2i / 2n-2). RNG spend when state==3:
// 2 defs + 1 variant + (n-2) middles + 1 roof; otherwise zero.
// Returns true when the stack body was re-rolled.
bool regen_level_stack(Cell& c, int works_state, const AppearanceRegistry& reg,
                       IRng& rng);

// 0x726C40 (port): fresh build roll. `structural_type` indexes type_starts
// (3 = business master, 11 = footprint part), `kind` = economics row,
// `middles` = middle-floor count (develop init passes 2), `attic` = 0 no /
// 1 yes / 2 coin-flip, `master` = copy-middles source for footprint parts.
// Returns false when the registry cannot resolve the template.
bool generate_level_stack(Cell& c, int structural_type, int kind, int middles,
                          int attic, const Cell* master,
                          const AppearanceRegistry& reg, IRng& rng);

}  // namespace goc::core
