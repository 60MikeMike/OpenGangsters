// The booking-time order-cost refusal producers.
//
// Retail validates every order the player books in the planning book before
// it keeps it (0x5B9C00, the book's order confirm): a TEAM order (book mode
// 1) runs 0x4917D0 "GroupTime" over the team's whole order list with the new
// order in it; a negative return removes the order again (0x48FAE0) and
// voices the reason through PlayOrderRefusedSpeech 0x5BBEE0. The lawyer's
// orders (book mode 3) run 0x760880 instead (World::lawyer_order_refusal).
//
// 0x4917D0 (decoded 2026-11-04; disassembly return sites):
//   pass 1 over the team list (sorted by order+0x68 — the recode keeps the
//   booking order):
//     crew byte +0x11 == 0                          -> -2 @0x491CF1
//     kinds 6/8/9/0x11 (money): Σ order+0x20 over the gang's OTHER teams'
//       lists plus this team's so far > gang cash +0x514 -> -7 @0x491DC7
//     kinds 0x17/0x1A (Ambush/Kill): a non-AI gang (0x46C4B0 byte clear)
//       and crew > Σ team guns +0x184..+0x194        -> -12 @0x491E91
//     kind 0x19 (Bomb): ++team+0x19C > team bombs +0x198 -> -6 @0x491F8A
//     then every kind but 5 with no assignee (+0x58 == 0): the order time
//       t = 0x499C90 -> 0x5679E0; t < 0 -> t; t > city+0x86E8 (12000)
//       -> -1 @0x492160; t == 12000 -> Σwhole-week crew += crew
//   pass 2 per assignee group (+0x58): the assignee not in the team
//       (0x48FD00) -> -4 @0x4924AE; Σ group time > 12000 -> -1 @0x4926EE
//   pass 3: free = team people +0x1AC - Σwhole-week crew - Σgroup max
//       crew + 1; free < 0 -> -2 (loc_491CA6); else the bin-packer (below),
//       and the return team+0x174 (>= 0).
//   The recode's plan entries carry no per-order assignee (+0x58), so pass 2
//   never runs (its -4 / group -1 have no recode input).
//
// The pass-3 bin-packer (0x4917D0 L908-1205, 0x493230 via thunk
// 0x4016C7; decoded 2026-11-05):
//   * Pass 1 sorts the team list with the random-pivot list quicksort
//     0x4A1FB0 / 0x4A3BF0 (pivot rand(0x272) / rand(0x271) % n, 3-way,
//     equal and lesser nodes prepended; greater ++ equal ++ lesser) under
//     0x493D10: order +0x68 descending, +0x68 = the global booking counter
//     dword_79BE28++ (0x48F860 / 0x493D40) - the newest booking first.
//   * Each binned order (not kind 5, no assignee, time < 12000) goes to one
//     of four lists by order +0x0C (@0x491B41): bit 2 & !bit 8 (var_BC),
//     bit 2 & bit 8 (var_DC), !bit 2 & !bit 8 (var_FC), !bit 2 & bit 8
//     (var_11C), packed in that order onto one grid: `free` person rows
//     (+0x240) x dword_7C4750 slots (= weekLen 720000 / (60 * (12000/24))
//     = 24) of dword_7C4754 = 12000/24 = 500 sim-ms (0x450F80 L702-704).
//   * 0x493230, per list: re-sort by +0x68; then for each slot s, each row
//     r whose cell is free: every row k of the rest gets a position (s 0 or
//     1: the team position +0x250; else the 0x5674D0 location of row
//     r+k's slot-(s-1) occupant, the team position when none / invalid);
//     every order gets +0x250 := its start (0x499B80: the crew rows'
//     position farthest from its location, the team position when the
//     location is invalid or free <= crew), +0x64 = 0x60ACF0 distance from
//     there, +0x5C = 0x499C90 time / 500 + 1 slots; the list is sorted by
//     0x493A30 (fits the rows left first, crew desc, slots desc, distance
//     asc); the first order whose crew fits from r and whose placement
//     leaves every other order a free top-left cell with room (0x493730)
//     fills crew x slots cells (a cell past slot 23 -> -1, the packer's
//     whole return) and leaves the list. No order placed at a cell with
//     r == 0 -> -1. Return 0 when the list empties, else -2.
//   * team +0x174 = (24·(Σwhole-week crew + Σgroup crew) + the filled
//     cells) · 12000 / (24·(people + 1)) (L1158-1189) — the book card's
//     time dial input (0x5FF5E0 L320-324) and GroupTime's return.
//
// 0x5B9C00's area fixup 0x492E80: a -1/-2 on an area order (kinds 7, 12,
// 15, 18, 19) binary-searches the largest nearest-first trim of its area
// (0x413A50 on the 40x32 block set; a 200x160 cell area is trimmed by
// blocks and re-masked, 0x402932/0x402D06) that GroupTime accepts: found ->
// -10 "Only this much" with the trimmed area handed back to the picker,
// else -2.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"

namespace goc::core {

// city+0x86E8 (12000 sim-ms) — the per-team order-time budget
// GroupTime and 0x5679E0 compare against; a GoTo takes all of it.
inline constexpr int kGroupTimeBudget = 12000;
// dword_7C4750 / dword_7C4754 (0x450F80 L702-704): the bin grid's slots per
// person row and the slot length in sim-ms.
inline constexpr int kGroupTimeSlots = 24;
inline constexpr int kGroupTimeSlotMs = kGroupTimeBudget / kGroupTimeSlots;

// The read-only world the order-time calculator consults.
struct OrderTimeEnv {
    const CityGrid* grid = nullptr;
    const EntityStore* entities = nullptr;
    const data::CrimeTable* crimes = nullptr;
    // The shared LCG the 0x4A1FB0 list sorts draw their pivots from; null =
    // pivot 0 every time (one of the outcomes retail's draws can give).
    IRng* rng = nullptr;
    // 0x609060 (thunk 0x4058A3): the 0x608B00 nearest-cell snap's test —
    // a type-0 cell with +0x28 bit 0, shape != 54 and a walkable city+0x1220
    // quadrant row. Unset = no cell passes (the snap keeps its input).
    std::function<bool(int, int)> walkable;
};

// One team as 0x4917D0 sees it.
struct GroupTimeTeam {
    std::vector<const Order*> orders;   // the team list, new order included
    long long others_money = 0;   // Σ +0x20 of kinds 6/8/9/0x11, other teams
    long long cash = 0;           // gang +0x514
    bool ai_gang = false;         // 0x46C4B0 (city+1532+g) byte
    int guns = 0;                 // Σ team +0x184..+0x194
    int bombs = 0;                // team +0x198
    int people = 0;               // team +0x1AC (member-list count)
    bool car = false;             // team +0x278 (vehicle list +0x22C > 0)
    int from_col = 0, from_row = 0;   // team +0x250 (fine cell)
    int from_sub_x = 48, from_sub_y = 48;   // team +0x254 / +0x255
};

// 0x5679E0: one order's time cost from (from_col, from_row); -1 when a GoTo
// cannot reach its destination inside the budget.
int order_time_cost(const Order& o, int from_col, int from_row, bool car,
                    const OrderTimeEnv& env);

// 0x4917D0: when the team list fits, team +0x174 (>= 0, the share of the
// team's person-time the week grid uses, scaled to 12000); else the retail
// reason (-1 / -2 / -6 / -7 / -12, or a negative order time). `team.orders`
// is in booking order (the +0x68 counter).
int group_time_check(const GroupTimeTeam& team, const OrderTimeEnv& env);

// 0x608B00: the nearest cell to (col, row) passing env.walkable, in the
// ring order centre / 4 axis / edge pairs / 4 corners; false (unchanged)
// once the ring passes every map edge (200 x 160).
bool snap_walkable(int& col, int& row, const OrderTimeEnv& env);

// 0x413A50: trim a bitmap to `n` set bits by peeling the bounding-box edge
// farthest from (x, y) (first max of top / bottom / left / right), clearing
// the first set bit found along it, until n remain.
void trim_area_nearest(OrderArea& a, int n, int x, int y);

// 0x6756F0: moves blocks from `work` into `o.area` while the order's tour from
// (from_col, from_row) stays inside the budget, each block the nearest left to
// the last. The ring starts at the FINE from-cell read as a block (retail hands
// the office's position to the 40x32 walk). The block that overflows stays in
// `work`. o.dest is the 0x5674D0 location: the area's mean block, cell 2,2.
void collect_tour_fill(Order& o, OrderArea& work, int from_col, int from_row,
                       const OrderTimeEnv& env);

// 0x492E80: the area fixup. `team.orders` must hold `*order` (the refused
// area order, mutated in place to the accepted trim); returns -10 when a
// trim fits, else -2 (and -1 for a non-area kind).
int only_this_much(GroupTimeTeam& team, Order* order, const OrderTimeEnv& env);

}  // namespace goc::core
