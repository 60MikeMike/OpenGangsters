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
