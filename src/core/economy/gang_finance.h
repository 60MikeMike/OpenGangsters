// The weekly gang-money machine: the finance core (remits, the wage-bill
// ladder, the 20% boss levy with the accountant skim/launder pool), the
// construction-works countdown that drains works pools out of gang
// treasuries, and the supply-depot distribution + liquidation market.
// Free functions over the sim state so the World's weekly rollover stays a
// thin sequence (and this module is unit-testable without a World).
#pragma once

#include <cstdint>
#include <vector>

#include "core/economy/economy.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/order_system.h"   // PoliticsState
#include "core/sim/gang.h"
#include "data/scenario/econ_state.h"

namespace goc::core {

// Weekly construction-works pass — the works part of the per-cell weekly
// ticks (0x527640 §5 / 0x6272B0 works stanza): for every master cell with
// works weeks remaining, the first week flushes the cell's goods stocks into
// the owning gang's depot inbox, funded works pay pool/weeksLeft out of the
// gang treasury into the setup (state 4) or repair (+0x504) ledger, and the
// countdown completes back to state 0. (The appearance re-roll at state-3
// completion — 0x726670 — runs right after this pass in
// FireSystem::weekly_post_works, fire_system.cpp, over the recorded footprints.)
// `gang_net` (optional, 4 slots min) tracks treasury deltas for the report.
void weekly_works_pass(CityGrid& grid, std::vector<GangDef>& gangs,
                       std::vector<long>* gang_net);
// One cell's step of that pass: the settle's first tick (0x4CD2E0 case 3
// vt+0x18 = 0x6272B0, case 7 0x55F270) runs it on the cell it built.
void works_tick_cell(Cell& c, std::vector<GangDef>& gangs, std::vector<long>* gang_net);

// Weekly warehouse update (Warehouse_WeeklyUpdate 0x52D330):
// type-6 warehouse cells run their OWN weekly slot instead of the legal
// works stanza (class-dispatch fidelity — weekly_works_pass skips type 6).
// Gang-run warehouses only (tag 30/28 occupier; civilian warehouses fall
// to the 0x527640 base weekly — its standing-decay family is a tracked
// gap). Per gang-run warehouse:
//  1. INCOME (anchor subcell): the warehouse "goes through the model"
//     (Economics.xtx grp4 note) — the kind-152 legal result books i16 into
//     the +0x4F0 legal lane + treasury (the vt+0x108 read). A stationed
//     tag-28 runner drives the skill pct and the $2/$10 fence/launder
//     conversion of the stored stolen/counterfeit; a tag-30 (gang-direct)
//     host takes the 0x627A20 early-out — income 0, stocks untouched, the
//     gang eats -runningCost (warehouse upkeep).
//  2. COUNTING (works_weeks != 0 — the shared +0x35 count slot): the three
//     stock words flush ONCE (works_marked latch) into the owning gang's
//     depot inbox (the city+0x84F0 pools), then the pool/count installment
//     inst = works_pool/works_weeks books by the CRATE CONTENT (W20-3,
//     -Q2 settled-static: the content byte rides the cell's
//     +0x38&7 state slot — content 4 GUNS -> the +0x508 setup ledger,
//     anything else -> +0x504; the 0x52D330 "vt+0xC8(pool%count)" arg is
//     decompiler noise over the no-arg state getter) — and count 0 goes
//     operational (works fields clear). The crate-pool producer (the
//     retail import surface) is an unbuilt UI — register note.
void weekly_warehouse_pass(CityGrid& grid, std::vector<GangDef>& gangs,
                           EntityStore& entities, const Economy* economy,
                           std::vector<long>* gang_net);
// One cell's step of that pass: the settle's first tick (0x4CD2E0 case 6,
// vt+0x18 = 0x52D330) runs it on the handed-back cell.
void warehouse_tick_cell(Cell& c, std::vector<GangDef>& gangs, EntityStore& entities,
                         const Economy* economy, std::vector<long>* gang_net);

// Weekly finance core per gang (0x6CFB30 money tail + payroll 0x6D3B20/
// 0x6D3D20 + accountant skim 0x4BF180), in the original's order:
//  1. remit: every member's carried till banks into the treasury
//     (lieutenant remit 0x48E140 / HQ banking 0x4C3AA0 lane) — minus the
//     UNDERPAID-GREED SKIM: when last week's pay level was short (half/no
//     pay) a member whose confidence channel clears the >64 gate pockets
//     f·till>>8 (f = the (favor−fear+256)>>1 u8; the recode proxies the
//     favor−fear channel with loyalty−128 until person favor/fear lands).
//  1b. the retained accountant's weekly (0x4BEF30): his 16-slot evasion
//     ring advances (slot = (slot+1)&15, zeroed).
//  2. the wage bill: full pay, else HALF pay (crew loyalty -16), else NO pay
//     (loyalty -48); wages post to the +0x4FC ledger.
//  3. net = income lanes − expense lanes; boss levy base = 20% of positive
//     net; the RETAINED accountant (+0x488) skims base·skill/256 into the
//     LAUNDER POOL (+0x830) and his ring slot — only while evading for a
//     human gang, always for an AI gang, never while arrested (0x4BF180;
//     ). The rest is paid every week (no arrears).
//  4. treasury -= levy; AI budget (+0x518) refills from the
//     free treasury by the opponents byte (city+0x25BD): active AI
//     difficulties bank 4·(cash − wages − purchases)/5, Passive (0) the
//     cautious half. The budget is the AI planner's weekly spend cap —
//     recruiting/weapons/vehicles debit it (solvency brake).
//  5. every premises of the gang heats by (launderPool − 1000)/1000 — the
//     dirty-money suspicion loop (§8.4 tail).
// The levy rows are mirrored into PoliticsState (tax_paid = levy actually
// taken). EvadeTax is the human accountant's skim toggle; the levy is never
// deferred (the old "evading accrues the levy into tax_due" loop is
// gone; tax_due only carries a pre- save's balance).
// The ledgers are NOT reset here (the caller zeroes them after the
// whole rollover, as 0x6D6860 / 0x6D6070 do); `report_ledgers` (optional)
// receives the at-levy snapshots.
void weekly_finance_pass(std::vector<GangDef>& gangs, EntityStore& entities,
                         CityGrid* grid, PoliticsState* politics,
                         std::vector<long>* gang_net,
                         std::vector<GangLedger>* report_ledgers,
                         int opponents_ai = 0);

// Weekly depot pass (GangDepot_WeeklyDistribute 0x41E260, §7): stage
// promotions (inbox -> carry, aged -> for-sale), CONTRACT deliveries (the
// cart loads queued on the depot — validator 0x41E140 + the per-commodity
// deliver steps 0x41F3D0/0x41F5D0/0x41F7D0; failures refund the cases to the
// pool and every node dies at the tail), distribution of fresh+carry to the
// gang's OWN outlets in the original's lane order — liquor -> operational
// speakeasies (0x6EDAB0), stolen -> fence-flag legal fronts (0x6288A0),
// counterfeit -> launder-flag premises AND legal fronts (0x6EE090/0x628B80)
// — with the greedy/proportional two-pass split, then the WAREHOUSE SPILL
// (leftovers greedily fill gang-run warehouses, 0x52CB90/0x52CD20/0x52CEA0),
// the stage shift (fresh leftover -> inbox, carry leftover -> aged), and the
// liquidation market: the for-sale pools sell at the volume-banded prices
//   P(v): <=700→90, <=1500→85, <=2300→80, <=3100→75, <=3900→70,
//         <=4700→65, <=5500→60, else 50
//   cash = P(liq)·liq/100 + P(stl)·stl/50 + P(cft)·cft/10
// into the sales ledger (+0x4F8) + treasury. Sold pools are cleared (the
// original's promotion site is unpinned — 05_economy §14-Q3; clearing avoids
// re-selling the same goods and keeps the front-vs-dump price asymmetry).
//
// Units: depot pools count stock-word UNITS; capacities/grants count CASES
// (1 case = 100 units — the lane adders write 100·cases into the target
// stock words). The original mixes the denominations at its flush/refund
// sites; the recode keeps the conserving units reading (grants debit
// 100·cases from the pool). Negative capacities (over-stocked targets) are
// skipped rather than granted (the original would "grant" them — a latent
// stock-draining quirk stock data never reaches).
void weekly_depot_pass(std::vector<GangDef>& gangs, CityGrid* grid,
                       const data::EconState* econ,
                       std::vector<long>* gang_net);

// The liquidation price band for a pool volume (§7.3, Export Ratio table
// compiled into 0x41E260). Exposed for tests.
int depot_sale_price_band(std::int32_t volume);

// ---- exact per-lane crate capacities (getters return CASES; <= 0 = not an
// eligible sink). All formulas byte-derived from the corpus exports. --------
// Speakeasy liquor (0x6EDAB0): gate rec.Liquor && rec.Consumer;
//   10·Cap − ceil(liquor/100) − (rec.Stolen ? ceil(stolen/100) : 0).
int speakeasy_liquor_capacity(const CellPremises& pr,
                              const data::EconState& econ);
// Premises counterfeit (0x6EE090): gate rec.Cfeit && rec.Consumer;
//   Cap − ceil(cfeit/100)  (note: NO x10 on the counterfeit lanes).
int premises_cfeit_capacity(const CellPremises& pr,
                            const data::EconState& econ);
// Legal-front stolen (0x6288A0): gate rec.Stolen;
//   10·Cap − (rec.Liquor ? ceil(liquor/100) : 0) − ceil(stolen/100).
int legal_stolen_capacity(const Cell& c, const data::EconState& econ);
// Legal-front counterfeit (0x628B80): gate rec.Cfeit; Cap − ceil(cfeit/100).
int legal_cfeit_capacity(const Cell& c, const data::EconState& econ);
// Warehouse (type-6 cells; keyed on the grp4 Warehouse record, no flag
// gates): liquor/stolen (0x52CB90/0x52CD20, identical bodies) =
//   10·Cap − ceil(liquor/100) − ceil(stolen/100);
// counterfeit (0x52CEA0) = Cap − ceil(cfeit/100). commodity: 0/1/2.
int warehouse_capacity(const Cell& c, int commodity,
                       const data::EconState& econ);

// A legal front's contraband stock in UNITS, as the FBI laundering
// raid 0x4F6220 reads it (each getter gated by the Economics record flags
// +78 liquor / +79 stolen / +80 counterfeit, +76 = Cap):
//   held  = liquor(0x628580) + stolen(0x628840) + counterfeit(0x628B10)
//   room  = 100·(10·Cap − ceil(liq/100) − [stl] ceil(stl/100))  (0x628650)
//         + 1000·Cap − ([liq] 100·ceil(liq/100) + stl)          (0x628910)
//         + 100·Cap − cft                                        (0x628BD0)
//   cfeit_crates = ceil(cft/100) (0x628A90), stolen_crates = ceil(stl/100)
//   (0x6287C0). Zero for a kind outside the record table.
struct FrontStock {
    int held = 0;
    int room = 0;
    int cfeit_crates = 0;
    int stolen_crates = 0;
};
FrontStock legal_front_stock(const Cell& c, const data::EconState& econ);

}  // namespace goc::core
