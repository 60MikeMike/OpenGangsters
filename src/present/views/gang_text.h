// T22 gang TEXT-colour LUT (wave-7 graduation): retail
// byte_7AF9FC = u8[4] palette indices {188, 8, 227, 209}, indexed by the
// gang's colour row (game+0x214[gang] — the same row that picks Dots.spr
// art). Every retail surface that prints a gang-coloured name/number
// resolves its text colour through this LUT (corpus xrefs, the closed
// consumer set: seen-rival colour-name slot 0x481000, week-ended 0x43E730,
// objectives 0x704E30, newspaper/HUD 0x5FD8A0/0x503880/0x750750/0x6C7390,
// popup panels 0x6B4D60/0x6B4F20, shared helper 0x6C9560).
//
// game.pal resolution (JASC text palette, install-stable — pinned by
// test_poi_icons' bake-equivalence test):
//   row 0: pal 188 = (215,  37,  77)  red
//   row 1: pal   8 = (  0, 206,   0)  green
//   row 2: pal 227 = (107, 156, 211)  blue
//   row 3: pal 209 = (242, 144,  25)  orange
//
// The recode's per-gang colour binding is red/BLUE/GREEN/yellow
// (hud_gang_colour markers/washes) — gang_text_colour maps each gang to
// the bank row of its established colour via poi::gang_colour_row (rows
// {0,2,1,3}), keeping one gang = one colour family across every surface
// while the TEXT tone is the retail palette entry. The marker/wash/graph
// palette stays hud_gang_colour (ring/dot ART colours, not the text LUT).
#pragma once

#include <cstdint>

#include "assets/pal/palette.h"
#include "present/views/poi_icons.h"

namespace goc::present {

// byte_7AF9FC, bank-row order (red/green/blue/orange).
constexpr std::uint8_t kGangTextPalIndex[4] = {188, 8, 227, 209};

// game.pal-resolved RGBA per bank row (bake-equivalence pinned in tests).
constexpr goc::assets::Rgba kGangTextRowRgba[4] = {
    {215, 37, 77, 255},    // pal 188
    {0, 206, 0, 255},      // pal 8
    {107, 156, 211, 255},  // pal 227
    {242, 144, 25, 255},   // pal 209
};

// Gang index -> retail text colour (through the recode's row binding).
constexpr goc::assets::Rgba gang_text_colour(std::size_t gang) {
    return kGangTextRowRgba[poi::gang_colour_row(static_cast<int>(gang & 3))];
}

}  // namespace goc::present
