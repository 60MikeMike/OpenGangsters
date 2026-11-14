// T17 medium-map POI/icon frame semantics (bank inventory + the
// wave-6 art lane's IDA adjudication of the three retail draw sites
// 0x4EE5B0 city-plan / 0x756FE0 rooftop / 0x4A9F60 squad-watch).
//
// Banks (probed, frame counts verified against the install):
//   Graphics/Dots.spr          23 fr — fr 0-6 = 6x6 FACTION RINGS, fr 7-22 =
//                              4x4 id-hashed civilian crowd dots.
//   Graphics/Headquarters.spr  39 fr — fr 4-7 incident badge glyphs,
//                              fr 8 legend gauge, fr 9-12 / 13-16 HQ circles
//                              (hot(0,0) / hot(6,6) sets), fr 17-20 / 34-37
//                              gang stars (hot(6,6) / hot(0,0) sets),
//                              fr 21-33 civic POI icons, fr 38 22x22 query.
//
// Frame picks recovered from the decompiled draw sites (all three agree):
//   * units: known gang person -> ring fr game+0x214[gang] (0-3); police
//     kinds 0x11/0x12/0x21 -> ring fr 4; FBI kinds 0x13/0x14/0x22 -> ring
//     fr 6; spotted-but-unidentified gang -> ring fr 5; anonymous persons ->
//     dot fr 7 + (entityId & 15) (0x4A9F60 L484-601 / 0x756FE0 L943-1062).
//     NOTE this corrects the older "16 team colours" reading: the
//     shipped fr 7-22 art is 4 warm tones x4 repeats keyed off the entity ID
//     (crowd variety), NOT a per-team ramp — teams are the RINGS.
//   * buildings (block-centre masters only, cell %5 == 2 both axes):
//     business kind 10 (= the HQ office) -> CIRCLE fr 9+row (0x756FE0
//     @0x757E00 v20[84]==10; the strategic panel uses the hot(6,6) twin set
//     13+row), other gang-owned site -> STAR fr 34+row (strategic twin
//     17+row), municipal type-8 -> civic icon by grp6 sub-kind (switch
//     below; the spec table's shorthand "stars = HQs" is refined by the
//     binary: circles mark HQs, stars mark the other gang assets).
//
// Colour rows: the bank's row order is red, green, blue, orange (rings fr
// 0-3, circles fr 9-12, stars fr 34-37 — pixel-probed). The original
// indirection is colourIdx = game+0x214[gang] (a per-gang binding assigned
// at session setup; identity 0,1,2,3 in stock sessions). The recode's
// established per-gang binding (hud_gang_colour: markers, wash, book,
// minimap) is red, BLUE, GREEN, yellow — so the port of the +0x214
// indirection maps each gang to the bank row matching its recode colour,
// keeping one gang = one colour across every surface.
#pragma once

#include <cstdint>

namespace goc::present::poi {

// Gang index -> Dots/Headquarters colour ROW (bank order red/green/blue/
// orange). Recode binding red/blue/green/yellow -> rows {0, 2, 1, 3}.
// The art authors four colour rows; a session with more gangs
// (gang count) reuses them in slot order (gang & 3) — the gang
// colour lookups (dots, HQ rings, text, roofs) go through here.
constexpr int gang_colour_row(int gang) {
    constexpr int kRow[4] = {0, 2, 1, 3};
    return kRow[gang & 3];
}

// --- Dots.spr ------------------------------------------------------------
constexpr int kDotsRingPolice = 4;    // light-blue ring (kinds 0x11/0x12/0x21)
constexpr int kDotsRingUnknown = 5;   // grey ring (seen, gang unidentified)
constexpr int kDotsRingFbi = 6;       // white ring (kinds 0x13/0x14/0x22)
constexpr int dots_ring_gang(int gang) { return gang_colour_row(gang); }
// Anonymous-person crowd dot: 7 + (entity id & 15).
constexpr int dots_crowd(std::uint32_t entity_id) {
    return 7 + static_cast<int>(entity_id & 15u);
}

// --- Headquarters.spr ----------------------------------------------------
// Gang HQ circle. hot66 selects the strategic-panel twin set (fr 13-16,
// hotspot (6,6)); default = the rooftop/squad-watch set (fr 9-12, hot(0,0)).
constexpr int hq_circle(int gang, bool hot66 = false) {
    return (hot66 ? 13 : 9) + gang_colour_row(gang);
}
// Other gang-owned site star (fr 34-37 hot(0,0) / strategic twin 17-20).
constexpr int gang_star(int gang, bool hot66 = false) {
    return (hot66 ? 17 : 34) + gang_colour_row(gang);
}
// Municipal POI icon by grp6 sub-kind (CellType8 +0x44; file
// order). Exact switch from 0x756FE0 @0x7581xx / 0x4A9F60 (cases 0..0xC):
//   0 City Hall->21 flag   1 Courthouse->28 scales  2 Empl. Exchange->24
//   3 F.B.I. HQ->31        4 Fire Dept->25 helmet   5 Hospital->22 cross
//   6 Museum->27 bust      7 Police HQ->23 badge    8 Power Plant->33 bolt
//   9 Public Baths->29 tub 10 Railroad Terminal->NONE  11 School->32 gown
//   12 US Post->26         13 Water Plant->NONE (both absent in the switch).
constexpr int civic_icon(int subkind) {
    constexpr int kIcon[14] = {21, 28, 24, 31, 25, 22, 27, 23,
                               33, 29, -1, 32, 26, -1};
    return (subkind >= 0 && subkind < 14) ? kIcon[subkind] : -1;
}

// --- MEDMAP_VEHICLES.spr ---------------------------------------------------
// Medium-map vehicle blips (part c). Frame picks decompiled from
// the TWO agreeing retail mobile passes (rooftop 0x756FE0 @0x75821B/0x7582B2/
// 0x758356 and squad-watch 0x4A9F60 @0x4AA7A6/0x4AA837/0x4AA8D5):
//   * thing type 12 (car family A): base by the furniture type-record index
//     (object word +0xC = the recode's Entity::sprite_row): 8 -> 80,
//     16 -> 64, 17 -> 48, 18 -> 32, every other rec 80; frame = base +
//     ((facing + 8) & 15) — 16-facing rows authored a half-turn off the
//     entity facing byte.
//   * thing type 13 (car family B): rec 9 -> 0, 13 -> 96, 14 -> 16, else 0;
//     same facing formula.
//   * thing type 8 (boulevard tram): frame = 112 + ((facing + 1) & 1) — the
//     first long pair only (fr 112 = 7x20 N-S axis, fr 113 = 21x7 E-W; the
//     recode tram facings are the 2-row axis records, 0 = E-W, 1 = N-S).
//   * thing types 9/10 (el-train cars): jump-table DEFAULT — the elevated
//     line has NO medium-map representation; frames 114-119 (three more
//     long pairs) are dead art neither site ever picks.
constexpr int medmap_vehicle_frame(int tag, int type_rec, int facing) {
    if (tag == 8) return 112 + ((facing + 1) & 1);
    if (tag == 12) {
        const int base = (type_rec == 16)   ? 64
                         : (type_rec == 17) ? 48
                         : (type_rec == 18) ? 32
                                            : 80;
        return base + ((facing + 8) & 15);
    }
    if (tag == 13) {
        const int base = (type_rec == 13)   ? 96
                         : (type_rec == 14) ? 16
                                            : 0;
        return base + ((facing + 8) & 15);
    }
    return -1;   // el-train cars (9/10) and non-vehicle tags: no blip
}

}  // namespace goc::present::poi
