// Weekly lot churn: develop idle Lots into businesses, demolish broke
// gang-run businesses back to Lots.
//
// Ported pieces: the §4 kind picker (zone windows, CC>NP+32 demand test, LV
// band gate, double-step + duplicate quirks, Empty-Land fallback), §5 Size-1
// and Size-3 builds (sim data: NP += 64, rolled till/scale; with an
// AppearanceRegistry the develop rolls the full level stack via the
// 0x726C40 port — masters fresh-roll middles+roof, parts copy the master),
// §5 Size-8/9 family builders (W20-2: landmark 3x3 estates 31/67/68 with
// zone rewrites 49/50/55, the 0x552170 industrial ring incl. the Radio
// special + kind zones 4/9/7/rand 11..14, the 9-subcell warehouse stamp
// with NP -= 512 + zone 10, the residential tenement re-stamp:
// the 0x552170/0x551600 7-part pattern tables TRANSCRIBED and landed —
// ring stamper with per-position looks, 9/9 cells incl. the centre part,
//),
// §7 demolition (footprint -> Lots with inherited timer, NP -= 64 floor
// guard; the ground-stump ruins look), and the §3.4 land-value rescale
// (data-dead in stock content, kept for parity).
//
// Fidelity notes (fix wave):
//  - The weekly MONEY tick runs INSIDE the block walk via ChurnMoneyHooks
//    (0x5511A0 step 3 interleaves money + develop + demolish PER BLOCK,
//    x fastest — block N's demolitions are visible to block N+1's ticks;
//    05_economy D5). The demolition test only reads the till when the
//    master's money tick reports it RAN (0x626DC0 returns 0 while the
//    closure/works timer counts down).
//  - The process mask is {non-center Lots, premises cells, unlinked type-3/9
//    masters} — type-5 (HQ-family) cells are NEVER money-ticked or demolished
//    by the churn (§3.1 mask; 17_lot_dev §6-5).
//  - After the first build in a block the mask is rebuilt WITHOUT the
//    center-Lot exception, so the center Lot can develop the same week
//    (§3.3 rebuild quirk; 17_lot_dev §6-6).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "core/fire/appearance_gen.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "data/scenario/econ_state.h"

namespace goc::core {

struct ChurnStats {
    int lots_ticked = 0;      // Lot timers decremented
    int develops = 0;         // businesses built (any size)
    int no_candidate = 0;     // picker returned Empty Land
    int demolitions = 0;      // masters torn back to Lots
    int skipped_large = 0;    // size-8/9 pick with an unclearable inner ring
    int large_builds = 0;     // W20-2: size-8/9 family builds landed
};

// Per-cell weekly money callbacks threaded into the block walk (World owns
// the actual formulas/routing; null hooks = pure develop/demolish churn, the
// citygen warm-up mode — the original's warm-up money is treasury-restored
// anyway, lotchurn §2).
struct ChurnMoneyHooks {
    // Weekly money tick for an unlinked type-3/9 master (0x626DC0). Must
    // handle the closure-timer countdown itself and return false while the
    // timer runs (income/costs skipped) — the demolition till-test is gated
    // on a true return, exactly like the original.
    std::function<bool(Cell&)> master_money;
    // Weekly tick for a premises-bearing cell (0x6EC580 money + the daily
    // installment/production family folded weekly — 1.6 equivalence).
    std::function<void(Cell&)> premises_money;
};

// The §4 kind picker for one block. Returns the economics kind, or
// state.empty_land_index() when no candidate qualifies.
int pick_business_kind(const CityGrid& grid, const data::EconState& st,
                       std::size_t blk, int max_size, IRng& rng);

// Demolish the master business at grid cell index `ci` (§7): every linked
// cell in its block plus the master become Lots carrying the master's
// remaining timer; NumberPresent -= 64 (floor guard). Returns false if the
// cell is not a master business, or carries an illegal premises (the churn
// never razes a premises host).
bool demolish_master(CityGrid& grid, data::EconState& st, std::size_t ci);

// Shut Down settlement — the retail destroyed-cell weekly pass arm
// (Block_WeeklyCellPass 0x557A40 catches flag-window bit7 on any type-1..10
// master -> Block_ReplaceDestroyedCell 0x557AF0): the
// footprint + master become Lots, the OWNER GANG KEEPS THE LAND (0x557AF0
// common tail SetOwner(gang) @0x558B1B) with the 4-week churn cooldown
// (SetTimer(4) @0x558C1F), the occupier is evicted (vt+0xF0). Handles the
// type-3/9 business masters (NP -= 64 like demolish_master) and the type-6/7
// warehouse/charity compounds (their retail arm masks the whole type; the
// recode carries no NP rows for them — documented reduction). Returns false
// when the cell is not a standalone master of those families.
bool demolish_for_shutdown(CityGrid& grid, data::EconState& st, std::size_t ci,
                           int keep_gang);

// Build a legal business on the Lot at cell index `ci` (the §5.1 master init:
// NP += 64, rolled till/scale, timer = the record's construction weeks).
// With a registry the build also rolls the visual level stack (0x726C40:
// middles=2, attic coin — the 0x6268D0 init's vt+0x1C(3, kind, 2, 2) call).
// Returns false when the cell is not an idle Lot or the kind is invalid.
bool build_business_on_lot(CityGrid& grid, data::EconState& st, std::size_t ci,
                           int kind, IRng& rng,
                           const AppearanceRegistry* reg = nullptr);

// UI-SETUP-B (2): a type-2 premises cell razed at the weekly pass
// becomes a Lot the gang keeps, on the 4-week cooldown (0x557AF0's common tail:
// SetOwner @0x558B1B, SetTimer(4) @0x558C1F, the crime
// rubble). RAID-RAZE-LINK (.2): a raid reaches 0x557AF0
// through 0x584940's window bit 0x80 and the per-block pass 0x557A40
// (World::weekly_raze_pass calls this after remove_premises). Only a
// cell on the churn log (one the settle converted); false otherwise or when
// the cell is not an empty type-2.
bool raze_premises_cell(CityGrid& grid, std::size_t ci, int keep_gang);

// UI-SETUP-B (3) (.2): the Set Up order's legal build,
// 0x556110 case 3 on the Lot at cell index `ci`: an industrial kind (>=
// grp1start) takes the inner 3x3 (the 0x552170 / 0x551600 ring, every inner cell
// destroyed); otherwise by the record's size: 1 the business on the Lot, 3 the
// line along the anchor's ring side (0x552910), 8 / 9 the landmark of the inner
// ring (0x5534A0 / 0x5532D0 / 0x553670); each built cell gets the works stanza,
// and the block's zone follows (49 / 50 / 55, else commercial 15..18). Returns
// false when retail would build nothing it can hand back (not a Lot, a bad kind,
// a size or row the book never offers). `anchor_master` = the master of the
// anchor cell when that cell ends type 3 (0x4CD2E0 case 3 installs the builder
// there), else SIZE_MAX.
bool build_legal_order(CityGrid& grid, data::EconState& st, std::size_t ci, int kind,
                       IRng& rng, const AppearanceRegistry* reg, std::size_t* anchor_master);

// S40 (.3): 0x556110 case 6, the warehouse Set Up on the Lot at `ci`: the
// block's inner 3x3 become nine fresh type-6 cells, zone 10, NP[grp4start] += 64, each
// with the first warehouse row's works stanza; `anchor` = the (1, 1) cell 0x4CD2E0
// case 6 installs the builder on. False when `ci` is not a Lot.
bool build_warehouse_order(CityGrid& grid, data::EconState& st, std::size_t ci, IRng& rng,
                           const AppearanceRegistry* reg, std::size_t* anchor);
// S40 (.7): the churn's size-3 build, 0x54FA60 case 3, from the corner Lot
// (col, row) of block `blk` (col, row in {1, 3}): the clockwise line of the ring, else
// the counter-clockwise one, when all three cells are Lots on the anchor's timer; then
// 0x552910 (place_line) and the commercial zone step. False when no line qualifies or
// the kind has no 0x552910 look.
bool churn_line_build(CityGrid& grid, data::EconState& st, std::size_t blk, int col, int row,
                      int kind, IRng& rng, const AppearanceRegistry* reg);
// S40: 0x556110 case 7, the charity Set Up: the Lot at `ci` becomes a type-7 cell of
// sub-kind `sub` (0 soup kitchen / 1 church / 2 orphanage) with the charity row's works
// stanza; zone 15..18 when outside. False when `ci` is not a Lot.
bool build_charity_order(CityGrid& grid, data::EconState& st, std::size_t ci, int sub,
                         IRng& rng, const AppearanceRegistry* reg);

// One weekly churn pass over every block (§3): Lot timer decrements, then
// the per-cell switch in engine order — Lots develop, premises cells run
// their money hook, type-3/9 masters run their money hook and demolish when
// the till survives negative — then the §3.4 LV rescale branch. `reg`
// (optional) enables the develop-time appearance synthesis; `hooks`
// (optional) interleaves the weekly money tick per block (05_economy D5).
ChurnStats weekly_lot_churn(CityGrid& grid, data::EconState& st, IRng& rng,
                            const AppearanceRegistry* reg = nullptr,
                            const ChurnMoneyHooks* hooks = nullptr);

}  // namespace goc::core
