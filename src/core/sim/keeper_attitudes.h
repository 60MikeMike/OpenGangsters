// (b.1, S36): the weekly writers of a shopkeeper's attitude bytes
// (the class-15 occupier's +0x18 hostility[4] / +0x1C fear[4]; the recode keeps them on
// the business master as Cell::occ_hostility / occ_fear) that retail runs at the rollover.
#pragma once

#include "core/entity/entity.h"
#include "core/map/city_grid.h"

namespace goc::core {

// The cell's vt+0xA8 occupier is a class-15 shopkeeper: the cell is occupied and no gang
// hosts it (no tag-28 front / tag-30 GangCommand, the order system's cell_occupier
// classification: a gang-held premises slot hosts its owner gang).
bool keeper_is_class15(const Cell& m);

// 0x4692D0 (vt+0x50 of the class-24 priests, the 0x660B70 walk @0x660BD1, rollover step
// 22): for x = +0x70 - 50 .. +0x70 + 50 (outer) and y = +0x72 - 50 .. +0x72 + 50 (inner),
// the cell 0x664D50(x, y) (none off the map) of type 1..10 (signed vt+0x20) that is its own
// master (0x5C4610 hands back its own +4 / +5) with a class-15 occupier (vt+0xA8, +0x0A ==
// 15) takes, for g = 0..3, vt+0x6C(g, (priest +0x18[g] - keeper +0x18[g]) / 10) - C
// division toward zero (cdq / idiv @0x4693B5), the 0x5A2B10 saturating add (0..255).
void priest_opinion_spread(const Entity& priest, CityGrid& grid);

// 0x527640's racket stanza (the business-master weekly 0x6272B0 calls it first on its
// civilian branch, the 0x557A40 block walk of rollover L433, ahead of the 0x663A00 flag
// clear @L760): a class-15 keeper (0x712D30: occupier class outside 26..31) whose cell has
// a racket owner (vt+0xB0) and order flags (vt+0x88) with neither bit 0 (collected) nor
// bit 3 (short / refused) set loses 5 fear of the owner (0x5A2BB0(owner +0xF8, -5), floored
// at 0). Over every master cell of the grid.
void keeper_fear_decay(CityGrid& grid);

// 0x6272B0's civilian branch after 0x527640 (W19-8, the same weekly cell tick - once a week:
// 0x6272B0 is the business master's vt+0x18, reached only from the rollover's 0x557A40 block
// walk): a keeper whose cell has a racket owner takes vt+0x6C(owner +0xF8, d) with d by the
// block's protection tier toward the owner (block +0x79 + owner): 0 -> -16, 1 -> -8, 3 -> +2,
// 4 -> +10, any other -> nothing. The recode reads the tier off the cell's racket_level, the
// copy Adjust Protection (0x4C9820) and the racket install stamp from the block byte.
void keeper_racket_tier_drift(CityGrid& grid);

}  // namespace goc::core
