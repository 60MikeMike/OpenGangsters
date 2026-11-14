// Person chips — the street-view name label for player-gang
// members (register-B surface; ui_PersonNameLabel_Build 0x70E340 +
// Person_activityGlyph 0x68EA80, RESOLVED).
//
// Retail model: a two-line chip (fill palette 253, rule 213, ink 134 —
// the plan-view tooltip chip family) over the person's head; line 1 =
// the forename (vt+0x70), line 2 = the surname (vt+0x74) with the ACTIVITY
// GLYPH appended as "%s %c" for player-gang persons (tags 28/29/31, player
// colour) when the glyph is not the space. The glyph codes are FONT
// glyphs — TextFont.spr frames 23..29 are authored icon glyphs (the
// U1 table): 0xA Vehicle->23, 3 Shoot->24, 1 Stop->25, 2 Walk->26,
// 9 Fire->27, 4 Die->28, 0xB CloseCombat->29, default->32 (space).
//
// The recode's goal ladder is a reduction (movement core owns paths;
// no per-person goal byte) — the glyph projects the OBSERVABLE state:
// in a vehicle -> Vehicle, an active order -> Walk (working the order),
// else Stop. Dead members draw no chip at all.
//
// LIFE ("Street person labels"): a label is not a standing
// overlay. The street view keeps a list of them (view +0x1D0, one 16-byte
// record per labelled person) that only three triggers fill - a press on a
// drawn person (0x708470), the 1-8 team keys (0x709380) and the release of
// a drag box (0x70DC10) - and one deadline empties: every trigger writes
// view +0x174 = GetTickCount() + 4000 and the update drops the whole list
// once it has passed (0x709380 L119). 0x70E160 paints the list.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace goc::game::ui {

// One entry of the street view's label list (the retail 16-byte record:
// +0 the built surface, +4/+6 the painted x/y, +8/+9 w/h, +0xC the person).
struct PersonLabel {
    std::size_t ent = 0;        // the person's entity index (+0xC)
    std::uint32_t id = 0;       // his id when labelled (a reused slot drops out)
    // The two lines, built once like the retail surface (0x70E340 runs at the
    // trigger; nothing re-reads the names or the glyph while it shows).
    std::string line1, line2;
    // The rect it was last painted at, framebuffer px (0x70E160 stores it
    // back for the press test of 0x708470 L104-L128); w == 0 = not painted.
    int x = 0, y = 0, w = 0, h = 0;
};

// view +0x174: every trigger arms GetTickCount() + 4000.
inline constexpr double kLabelSeconds = 4.0;
// 0x70DC10 L200: the drag box stops after 30 hits.
inline constexpr int kLabelBoxCap = 30;
// 0x70E160 L48-L49: left = x - (w >> 1), top = y - h - 40, (x, y) the
// person's map point through 0x7380D0.
inline constexpr int kLabelLift = 40;
// 0x7380D0 puts a map point 38 px above the compose's plot line for the
// same person: the view's y is (wy - wx) / 2 - 48 - scrollY, the compose
// plots 32 * (e6 - 2) + ((subY - subX) >> 1) + 0x35 against scrollY - 1
// (0x5C5400 step 3), i.e. (wy - wx) / 2 - 11 - scrollY + 1.
inline constexpr int kPlotToMapPoint = 38;

inline constexpr unsigned char kGlyphVehicle = 23;
inline constexpr unsigned char kGlyphShoot = 24;
inline constexpr unsigned char kGlyphStop = 25;
inline constexpr unsigned char kGlyphWalk = 26;
inline constexpr unsigned char kGlyphFire = 27;
inline constexpr unsigned char kGlyphDie = 28;
inline constexpr unsigned char kGlyphCloseCombat = 29;
inline constexpr unsigned char kGlyphNone = 32;

// The retail 0x68EA80 switch over the goal-kind byte (kept for the day a
// per-person goal lands; the exact table).
inline constexpr unsigned char activity_glyph_for_goal(int goal_kind) {
    switch (goal_kind) {
        case 1: return kGlyphStop;
        case 2: return kGlyphWalk;
        case 3: return kGlyphShoot;
        case 4: return kGlyphDie;
        case 9: return kGlyphFire;
        case 10: return kGlyphVehicle;
        case 11: return kGlyphCloseCombat;
        default: return kGlyphNone;
    }
}

// The recode's observable projection.
inline constexpr unsigned char activity_glyph(bool alive, bool in_vehicle,
                                              bool has_order) {
    if (!alive) return kGlyphDie;
    if (in_vehicle) return kGlyphVehicle;
    if (has_order) return kGlyphWalk;
    return kGlyphStop;
}

// Chip metrics (0x70E340): w = max(line widths)+6, h = 2*lineH+6, text
// inset (3,3) / (3, lineH+3), the wider line centred.
inline constexpr int chip_w(int w1, int w2) {
    return (w1 > w2 ? w1 : w2) + 6;
}
inline constexpr int chip_h(int line_h) { return 2 * line_h + 6; }

}  // namespace goc::game::ui
