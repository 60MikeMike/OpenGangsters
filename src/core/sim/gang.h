// Per-gang definition loaded from scenario sections 6-9 (+ the scenario-setup tail).
// The count is data-driven (no hard cap of 4 in the recode); AI/treasury logic is P3/P4.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/sim/sim_log.h"

namespace goc::core {

// Diplomacy stances (gang+0x4BB byte per rival; names 0x6CAA90).
enum : std::uint8_t {
    kStanceAlliance = 0, kStancePeace = 1, kStanceCeaseFire = 2,
    kStanceAggression = 3, kStanceWar = 4,
};

// The gang money-ledger block (gang+0x4F0..+0x51C / +0x830 — the weekly
// income/expense counters Gang_WeeklyFinanceCore 0x6CFB30 nets out;
//). The three income and four expense
// lanes accumulate during the week; the finance pass computes
//   net  = (legal + illegal + sales) − (setup + protection + wages + purchases)
//   levy = 20% of positive net (the BOSS'S cut — it leaves the gang economy),
// reduced by the accountant skim (skim = levy·skill/256 → launder_pool, which
// raises every premises' suspicion weekly — the risk/reward loop §8.5), then
// resets for the next week.
struct GangLedger {
    std::int64_t legal_income = 0;     // +0x4F0 legal business + racket takings
    std::int64_t illegal_income = 0;   // +0x4F4 illegal premises profits
    std::int64_t sales_income = 0;     // +0x4F8 depot liquidation sales
    std::int64_t wages_paid = 0;       // +0x4FC payroll bill (+ lawyer retainer)
    std::int64_t purchases_paid = 0;   // +0x500 equipment/vehicle/bribe buys
    std::int64_t protection_paid = 0;  // +0x504 repair installments + election week
    std::int64_t setup_paid = 0;       // +0x508 setup installments + new builds
    std::int64_t levy_base = 0;        // +0x50C 20% of weekly net
    std::int64_t levy_taken = 0;       // +0x510 levy after the accountant skim
    std::int64_t ai_budget = 0;        // +0x518 AI planner spend cap
    std::uint8_t pay_level = 2;        // +0x51C 2 full / 1 half / 0 unpaid
    std::int64_t launder_pool = 0;     // +0x830 accountant skim accumulator

    std::int64_t income_total() const {
        return legal_income + illegal_income + sales_income;
    }
    std::int64_t expense_total() const {
        return setup_paid + protection_paid + wages_paid + purchases_paid;
    }
    std::int64_t net() const { return income_total() - expense_total(); }
    void reset_week() {
        legal_income = illegal_income = sales_income = 0;
        wages_paid = purchases_paid = protection_paid = setup_paid = 0;
        levy_base = levy_taken = 0;
        // launder_pool, pay_level, ai_budget persist across weeks.
    }
};

// Supply-contract node (the depot's cart deliveries — the list at depot+0x00
// walked by the weekly validator 0x41E140, delivered by the per-commodity
// steps 0x41F3D0/0x41F5D0/0x41F7D0). One node = one cart load: `cases` cases
// of one commodity bound for a target tile; 1 case fills 100 stock-word
// units at the target (the lane adders write 100·cases). A delivery that
// finds the target ineligible refunds the cases to the depot pool (fresh, or
// carry when the sale flag is set) and every node dies at the pass tail —
// contracts live at most one weekly pass.
struct SupplyContract {
    std::uint8_t commodity = 0;      // flags&3: 0 liquor / 1 stolen / 2 cfeit
    bool to_sale = false;            // flags bit2: route to the sale pool
    std::uint8_t cases = 0;          // +8 case count (1 case = 100 units)
    std::uint16_t col = 0xFFFF;      // +11/+12 target tile (fine coords)
    std::uint16_t row = 0xFFFF;
};

// Per-gang supply depot (the 0x8C record at city+0x84A4+0x8C·g;
// GangDepot_WeeklyDistribute 0x41E260 — 05_economy §7). Three commodities
// age through the stage chain; whatever the weekly distribution can't place
// with the gang's fronts ages out and is dumped on the liquidation market at
// the volume-banded prices (§7.3) — always worse than routing through fronts.
// Pools are denominated in stock-word UNITS; the distribution/contract lanes
// grant whole CASES (100 units) through the exact capacity getters + adders
// (the original mixes the two denominations across its flush/refund sites —
// the recode keeps the conserving units reading; see gang_finance.cpp).
struct GangDepot {
    std::uint16_t col = 0xFFFF, row = 0xFFFF;  // anchor (section-5 L4 tag-35)
    // Stage rows: [0] liquor, [1] stolen goods, [2] counterfeit.
    std::array<std::int32_t, 3> fresh{};    // +0x40/44/48 distributable pool A
    std::array<std::int32_t, 3> carry{};    // +0x64/68/6C distributable pool B
    std::array<std::int32_t, 3> inbox{};    // +0x4C/50/54 flushes land here
    std::array<std::int32_t, 3> aged{};     // +0x70/74/78 undistributed carry
    std::array<std::int32_t, 3> for_sale{}; // +0x7C/80/84 liquidated this week
    std::int64_t delivered = 0;             // +0x58 contract delivery counter
    // Queued cart deliveries (transient: created and resolved inside the
    // same weekly rollover, so never serialized).
    std::vector<SupplyContract> contracts;
};

// One per-rival intel block (gang+0x5A4 +
// 0x94·i, element ctor 0x6DEC60), rebuilt by 0x6DEED0(me, rival) every
// WeeklyAIThink (0x6D6070 L80-88, after the stop-winner and stance passes).
// Cells are packed (fine row << 16) | fine col; people are entity indices.
// Transient: rebuilt before every read, never serialized.
struct RivalIntel {
    // +0x00 the rival's income-attack task id (54..57). The ctor writes 56
    // (0x6DEC60 tail `*this = 56`); the weekly writer is the income
    // classifier 0x6DF4C0 (World::run_weekly_income_classifier
    //). Survives the rebuild; GOCS v51 tail.
    std::int32_t income_task = 56;
    std::vector<std::uint8_t> blocks;        // +0x04 known-territory bitmap (bleed applied)
    std::vector<std::uint32_t> illegal;      // +0x14 rival-OWNED known type-2 cells
    std::vector<std::uint32_t> legal;        // +0x34 rival-OWNED known type-3/9 masters
    std::vector<std::uint32_t> people;       // +0x54 rival people known to me
    std::vector<std::uint32_t> protection;   // +0x74 rival-PROTECTED known 3/9 masters
    std::uint32_t block_w = 0;               // the bitmap's block columns
    bool block_set(std::uint32_t bx, std::uint32_t by) const {
        const std::size_t k = static_cast<std::size_t>(by) * block_w + bx;
        return bx < block_w && k < blocks.size() && blocks[k] != 0;
    }
};

struct GangDef {
    std::string name;
    std::int64_t cash = 0;      // starting treasury
    int hq_col = -1;            // HQ fine coords (or -1 if unplaced)
    int hq_row = -1;
    // NEW-HQ: the command's second tile record +0x2D6 / +0x2D8, the hideaway
    // (section 15's second Pos6, part A #5; Scene1 g0 (87,37)). A generated city
    // (0x6566A0 @0x657790) and a successor (0x6D1410 @0x6D23C5) set it to the HQ cell.
    // Task 41's 0x4B5DA0 tests it (its second arm) and moves it (0x6DBC40). GOCS v103 with
    // the HQ. -1 = unplaced.
    int hideaway_col = -1;
    int hideaway_row = -1;
    int colour_index = 0;       // palette/team colour
    bool human = false;         // human-controlled gang
    bool active = false;        // participates in this scenario
    // ---- strategic-AI diplomacy state --------
    // hostility toward gang i (gang+0x18+i, floor 106 for rivals), the
    // last-week snapshot (+0x81E), and the current stance (+0x4BB).
    std::array<std::uint8_t, 4> hostility{128, 128, 128, 128};
    std::array<std::uint8_t, 4> hostility_snapshot{128, 128, 128, 128};
    std::array<std::uint8_t, 4> stance{kStanceCeaseFire, kStanceCeaseFire,
                                       kStanceCeaseFire, kStanceCeaseFire};
    // The PENDING stance row (+0x4BF) — what 0x6DDE60 commits into
    // the live row (+0x4BB <- +0x4BF, aggr from the stance). Written only by
    // the setup (the scenario's authored war[1] word / citygen's 0x6CBE10
    // stances) and, for the LOCAL gang, by the cmd-45 setter 0x74EF40 —
    // which the recode applies to the live byte directly so an AI
    // gang's pending row never changes after setup. NOT serialized: every
    // load path re-derives it (scenario re-parse / generated re-roll).
    std::array<std::uint8_t, 4> pending_stance{
        kStanceCeaseFire, kStanceCeaseFire, kStanceCeaseFire, kStanceCeaseFire};
    // Rolling hostility-EVENT window (gang+0x52C u8[4 weeks][4 rivals];
    // ): the weekly AI think
    // re-adds ALL FOUR window weeks into the live hostility (floor 106
    // after each add) then ages the window (weeks shift down, head zeroed).
    // Retail NEVER writes a nonzero byte here (the only writer
    // 0x462530 is unreachable — see the gang_fold_hostility_window note),
    // so the window is vestigial: zeroed by the ctor 0x6CAB20, carried by
    // the save walk, folded + aged over zeros. The recode keeps the array
    // (and its fold, whose per-add floor 106 is live) with no in-week
    // writer; the old +16 echo was invented and is gone. Serialized
    // in GOCS v14 (a v14..v51 save may still carry echo bytes from the
    // retired feed — they fold out within 4 weeks).
    std::array<std::array<std::uint8_t, 4>, 4> hostility_window{};
    // Week the gang was eliminated (0 = still standing) — the
    // digest tombstone row. Serialized with `active` in the GOCS v15
    // tombstone tail (SG4-01: scene-rebuilding load topologies otherwise
    // resurrect eliminated gangs with a restamped week).
    std::uint16_t elim_week = 0;
    // Personality profile (+0x4B4 u8[7], §6.3): [0] calm damper, [1]
    // aggression, [2] personality row, [3] open, [4] hostility drift,
    // [5] noise, [6] band. Stock default = the most-shipped vector
    // [5,0,0,63,126,63,0] until the section 6-9 PART A #23 parse lands.
    std::array<std::uint8_t, 7> profile{5, 0, 0, 63, 126, 63, 0};
    // Perceived rival power (+0x594; stop-them-winning inputs). Serialized
    // in GOCS v14 with the window (recomputed by each weekly think anyway —
    // carried so the whole strategic-AI input block rides the save).
    std::array<std::int64_t, 4> perceived_power{};
    // Per-stance aggression value (+0x4C7+i): the tactical
    // layer's crew-size input, {0:2, 1:7, 2:12, 3:17, 4:22} by stance.
    std::array<std::uint8_t, 4> stance_aggr{2, 2, 2, 2};
    // Failed-order-kind bitmask (+0x828): set when a planned
    // order could not be staffed (meeting crew prune); consumed by the
    // weekly recruiting skill-target pass, then cleared.
    std::uint32_t failed_kinds = 0;
    // Retained special members (gang+0x488 accountant / +0x48C attorney):
    // entity index + 1, 0 = none. The verdict's defence skill reads the
    // attorney; the FBI accountant-flag pass reads the accountant.
    std::uint32_t accountant_index1 = 0;
    std::uint32_t attorney_index1 = 0;
    // The strategy object's "no specialist known"
    // latches — bit 0 = byte +0x49 (task 39 Recruit Lawyer 0x676D60
    // L279-283), bit 1 = byte +0x4A (task 53 Recruit Accountant 0x6768D0).
    // A turn in which the gang knows no candidate batches the kind-15
    // Recruiting orders and sets the latch; the next turn's root walk
    // 0x677DE0 clears both before the tree runs (@0x677DF1 / @0x677DF5, lane
    // P6), as does SetRoot (a fresh strategy at succession, 0x6D1410). GOCS v41.
    std::uint8_t ai_recruit_latch = 0;
    // The GangCommand's FBI suspicion word (gang +0x7C i16 — the 0x844
    // GangCommand is a person-class object, so this is its notoriety word;
    //). Rises weekly by the 0x4F5860 income-mix term (clamped 0..255,
    // the word capped at 255 — JusticeSystem::fbi_gang_suspicion_weekly),
    // decays a tenth in the GangCommand weekly (0x6CFB30 L675-678 —
    // weekly_finance_pass); above 200 it arms the FBI op record
    // {18 extortion, Crime[18].suspicion}. The recode keeps the GangCommand
    // as this record + the designated-boss entity, whose own
    // Entity::suspicion carries his personal filings (retail folds those
    // into this same word — a documented reduction; the boss rarely acts).
    std::int16_t fbi_suspicion = 0;
    // The week's takings accumulators (gang +0x838 / +0x83C)
    // read by the rivals' income classifier 0x6DF4C0. +0x838 = the
    // protection take: the Collect / Extort report moves (0x4CDDA0 /
    // 0x4D0F90 / 0x49B0F0 / 0x49AE90 add the moved till) plus the kind 7/18
    // handback 0x495770 (adds the head's own till); +0x83C = the kind-21
    // handback's. Zeroed at the top of every gang's weekly AI process
    // (0x6D6070 / 0x6D6860 L4-6), which runs after the finance cores; the
    // in-week handbacks accumulate until the next rollover. GOCS v51 tail.
    std::int32_t week_protection_take = 0;
    std::int32_t week_raid_take = 0;
    // Scheduling-error plumbing: need_vehicles (gang+0x58C)
    // set by error -3 when the garage is empty, read by task 46 Buy
    // Vehicles, cleared at the top of each plan; garage_vehicles counts the
    // +0x19C garage list. armory_budget: S28 has no writer;
    // the -6 bump's +0x340 word is the bomb stock World::kArmoryBomb
    // (0x6D4690 L669-L670). Kept for the save layout.
    bool need_vehicles = false;
    std::int32_t armory_budget = 0;
    std::int32_t garage_vehicles = 0;
    // The gang's live witness counters — +0x520 the
    // rival makers this gang's business keepers hold in their witness
    // slots (0x462720 vt+0x98 ++ on a record, 0x462620 vt+0x94 -- on a
    // prune drop), +0x524 the subset standing on this gang's own turf (the
    // person's +0x98 territory byte; 0x462820 moves them as he crosses a
    // block border). No reader in the static corpus (only the ++/--, the
    // 0x4FE990 stats-block zero and the savegame walk) - kept as the
    // retail record. GOCS v47.
    std::int32_t witness_count = 0;
    std::int32_t witness_on_turf = 0;
    // Weekly money ledgers + the supply depot (commerce fidelity pass).
    GangLedger ledger;
    GangDepot depot;
};

// Scenario victory objective (section-25 40-byte blob → city+0x25A8;
//). +24/+28/+32 feed only the sandbox
// new-game path; economy_strength is applied only there too (the scenario
// boot never writes city+0xA04 — original behavior, [fix] note).
struct VictoryInfo {
    int type = 0;              // 0 standard / 1 territory / 2 assets / 3 power-at-week
    int target_blocks = 0;
    std::int64_t target_assets = 0;
    int target_weeks = 0;
    int economy_strength = 0;  // 0/1/2 -> 80/100/120 % (sandbox path only)
    int opponents_ai = 0;      // 0..3 GangAI difficulty
    int starting_cash = 0;     // sandbox gang setup defaults
    int starting_hoods = 0;    // (clamped 2..50 by sub_654C50)
    int starting_blocks = 0;   // (clamped 1..50 by sub_6566A0)
    // G2B (W5.4 (c), GOCS v88): a generated city's starting cars per gang, Constants[6]
    // (dword_9028F0, 1): 0x6CC190's first loop builds that many class-13 0x168 cars
    // (0x5FA0D0, model 0 by 0x5FA220(0)) on the command's garage +0x19C at the HQ. -1 = the
    // staged garage (a scenario; a pre-v88 generated city). Not saved: the generator sets it.
    int starting_vehicles = -1;
    // Y4 (GEN-ROSTER-B (3), GOCS v93): each starting car is parked as 0x6CC190 parks it:
    // vt+0x3C (0x5FA380 -> 0x614E10) with the command's +0x2D0, the HQ position, whose
    // 0x6161E0 spiral takes the first free two-lane cell (DrivingSystem::seed_gang_garages).
    // Off: the recode's lane berth (a pre-v93 generated city). Not saved: the generator sets it.
    bool starting_cars_at_hq = false;
    std::string briefing;      // optional embedded string -> city[8630]
};

// Weekly outcome byte (city+0x16D0; evaluator sub_666F40 + lose checks).
// 0 = game continues. WIN: 2 eliminate competition, 3 become mayor,
// 4 go straight, 5 money, 6 territory, 7 power. LOSE: 8 killed, 9 bankrupt,
// 10 prison, 11 chair, 12 election, 13 money, 14 territory, 15 power.
enum class Outcome : std::uint8_t {
    None = 0, Aborted = 1,
    WinEliminate = 2, WinMayor = 3, WinStraight = 4, WinMoney = 5,
    WinTerritory = 6, WinPower = 7,
    LoseKilled = 8, LoseBankrupt = 9, LosePrison = 10, LoseChair = 11,
    LoseElection = 12, LoseMoney = 13, LoseTerritory = 14, LosePower = 15,
};

inline bool outcome_is_win(Outcome o) {
    return o >= Outcome::WinEliminate && o <= Outcome::WinPower;
}
inline bool outcome_is_lose(Outcome o) { return o >= Outcome::LoseKilled; }

// The GangCommand ctor's 24x7 personality-profile band table (city+0x1628,
// written at level init by 0x650EE0; rows recovered
// §6.3). Band by the opponents/difficulty byte: 0 Passive ->
// rows 0-7, 1 Aggressive -> rows 8-15, 2 Random -> rows 16-23. Every NEW
// gang rolls a row (mid-game successors, generated-city gangs); scenario
// files override the roll with authored profiles afterwards.
inline constexpr std::uint8_t kGangCtorProfiles[24][7] = {
    {10, 2, 0, 191, 63, 63, 0},   {10, 4, 2, 191, 126, 127, 0},
    {10, 0, 1, 127, 80, 63, 0},   {10, 12, 3, 191, 50, 127, 0},
    {5, 2, 1, 63, 80, 191, 0},    {5, 4, 3, 63, 126, 127, 0},
    {5, 0, 0, 63, 126, 63, 0},    {0, 12, 1, 63, 100, 255, 0},
    {10, 0, 2, 191, 63, 127, 1},  {10, 12, 1, 191, 192, 63, 1},
    {5, 4, 0, 191, 126, 191, 1},  {5, 8, 2, 63, 191, 63, 1},
    {5, 0, 3, 127, 126, 63, 1},   {5, 4, 2, 63, 63, 191, 1},
    {0, 0, 0, 127, 192, 127, 1},  {0, 8, 3, 63, 191, 127, 1},
    {5, 2, 1, 127, 126, 127, 2},  {5, 0, 1, 63, 192, 127, 2},
    {0, 4, 1, 63, 192, 191, 2},   {0, 8, 1, 0, 255, 0, 2},
    {0, 12, 1, 127, 192, 127, 2}, {0, 8, 1, 63, 192, 63, 2},
    {0, 4, 1, 0, 255, 191, 2},    {0, 0, 1, 63, 192, 127, 2}};

// ---- The in-week hostility feed ----------------------
// Combat deaths and order violence against a gang's assets raise the VICTIM
// gang's hostility book toward the perpetrator gang through the add-then-
// floor-106 primitive 0x6DF6E0 (thunk 0x40524A) — gang_hostility_direct.
// The KILL of a made man posts +33 on the shoot executor's kill path
// (phase 3; case 3
// "shooter kills my member -> addHostility(theirGang, 33)"
// the victim's book toward the killer).
// (settled 2026-11-05): the book bumps are the WHOLE retail feed. The
// rolling event window (gang+0x52C) has NO live writer: the sole writer
// Gang_BumpHostilityEventWindow 0x462530 (+16/255) has no code reference
// (its thunk 0x408DC3 appears only in 7 .rdata vtable slots, +0x124 of
// person/GangCommand-family vtables), and the one [reg+0x124] dispatch in
// the image (0x4B5B90, the business-guard pass 0x4B5AF0) runs on gang+0x1DC
// LEGAL-BUSINESS items whose vt+0x124 is Business_SetTradingFlag 0x627F70
// (it also pushes no argument while the bump is retn 4) — none of the 303
// other `mov reg,[reg+124h]` loads feeds a `call reg`. Every other 0x52C
// displacement on the gang object is the ctor zero (0x6CAB20), the save
// walk (0x6CCD60 / 0x6CE920 / 0x6BC400 / 0x4474A0) or a reader (0x6D6070,
// the fold 0x6D6860). The recode's former "+16 window echo" per
// incident (kills, asset violence, racket flips) was therefore invented,
// and with the executor constants it double-booked every asset strike —
// it is removed; the asset-violence and racket-flip sites that booked ONLY
// the echo book nothing (the extort exec 0x4DD9C0 and the detonation make
// no 0x40524A call).
// Asset violence DOES carry retail direct
// constants, posted by the order EXECUTORS through 0x40524A -> 0x6DF6E0
// with ecx = the struck cell occupier's gang — `[occ+74h]` for a tag-28
// front, the tag-30 gang host itself — and NOTHING for a civilian (tag-15)
// keeper: bomb +100 (0x4D2950 @0x4D2C73/0x4D310C, struck cell type 3/9),
// torch +66 (0x4D3AB0 @0x4D3E34, type 3/9), smash +33 (0x4D3290
// @0x4D3637, any cell), raid +12 (0x4D2250 @0x4D2712, tag-28 fronts only;
// a tag-30 host takes its own vt+0x6C raw add +16 instead — 0x5A2B10, no
// floor), assault +16 (0x4D6060 ph5 @0x4D6DE1, a gang-rank target
// 0x712D30), the kidnap debrief +16 (0x4D7AA0, a finished kidnap of a
// gang member) and the prisoner record's weekly +16 for its first four
// weeks (0x4A79C0, the captive's gang toward the captor). Those sites, and
// the +33 kill paths, call gang_hostility_direct (book only); a HUMAN
// victim's book takes them exactly like an AI's (the diplomacy page reads
// it).
// The WeeklyAIThink step-4 hostility-window fold (Q2): ALL FOUR window weeks
// re-add into the live hostility — saturating
// adds, floor 106 AFTER EACH add (vmethod+0x68), in the fixed order
// w = 0..3 outer, rival i = 0..3 inner — then the window ages (a proper
// shift: head row copied down, head zeroed; the retail overlapped memcpy
// takes the backward path = memmove). Free function so the fold is
// unit-testable and so the v14 save lane's mid-week window serialization
// can pin it directly: the fold is a PURE function of the two serialized
// arrays (book + window) — no RNG, no tick input, no world state — so a
// mid-week reload that restores those bytes replays the next fold
// byte-identically regardless of where in the week the save was taken
// (QA round 4 item: fold position-independence, coordination).
// NOTE the per-add floor makes the fold NON-linear when the book starts
// below 106 (a zero add still lifts to 106 before later adds pile on); the
// fixed w/i order above is therefore part of the contract.
inline void gang_fold_hostility_window(GangDef& me, std::size_t g) {
    for (int w = 0; w < 4; ++w) {
        for (std::size_t i = 0; i < 4; ++i) {
            if (i == g) continue;
            const int add = me.hostility_window[static_cast<std::size_t>(w)][i];
            int h = static_cast<int>(me.hostility[i]) + add;
            if (h > 255) h = 255;
            if (h < 106) h = 106;   // floor after each add (§3.4)
            me.hostility[i] = static_cast<std::uint8_t>(h);
        }
    }
    for (int w = 3; w > 0; --w)
        me.hostility_window[static_cast<std::size_t>(w)] =
            me.hostility_window[static_cast<std::size_t>(w - 1)];
    me.hostility_window[0] = {};
}

// Task 25 Become Sole Gang Leader's per-rival bump (0x6AF840), the
// retail integer arithmetic literally: k = calm/5 + 1 (profile[0]); a rival
// at least as strong (theirs*k >= mine) books only when theirs/k > mine AND
// theirs/(2k) > mine — then 10*(band+1) if theirs/(3k) <= mine, else
// 20*(band+1); a weaker one (theirs*k < mine) books when 2*theirs*k < mine
// — 20*(band+1) if 3*theirs*k < mine, else 10*(band+1). floor(t/(2k)) > m
// means t >= 2k(m+1): the old `t > 2k*m` port fired from t = 2k*m + 1 (and
// on ANY positive rival when mine == 0).
inline int task25_power_bump(std::int64_t theirs, std::int64_t mine,
                             int calm, int band) {
    const std::int64_t k = calm / 5 + 1;
    const int small = 2 * (5 * band + 5);   // 10/20/30
    const int big = 5 * (4 * band + 4);     // 20/40/60
    if (theirs * k >= mine) {
        if (theirs / k > mine && theirs / (2 * k) > mine)
            return theirs / (3 * k) <= mine ? small : big;
        return 0;
    }
    if (2 * theirs * k < mine) return 3 * theirs * k < mine ? big : small;
    return 0;
}

// The in-week direct book bump — 0x40524A -> 0x6DF6E0 (raw
// add 0x5A2B10 clamped 0..255, then floor 106). Lands on a human victim's
// book exactly like an AI's (no WeeklyAIThink involved).
inline void gang_hostility_direct(std::vector<GangDef>& gangs, int victim_gang,
                                  int perp_gang, int delta,
                                  const char* cause) {
    if (victim_gang < 0 || victim_gang > 3 || perp_gang < 0 || perp_gang > 3)
        return;
    if (victim_gang == perp_gang || delta <= 0) return;
    const auto v = static_cast<std::size_t>(victim_gang);
    const auto p = static_cast<std::size_t>(perp_gang);
    if (v >= gangs.size() || p >= gangs.size()) return;
    GangDef& victim = gangs[v];
    if (!victim.active || !gangs[p].active) return;
    int h = static_cast<int>(victim.hostility[p]) + delta;
    if (h > 255) h = 255;
    if (h < 106) h = 106;   // 0x6DF6E0 add-then-floor
    victim.hostility[p] = static_cast<std::uint8_t>(h);
    sim_log("hostility: g%d +%d toward g%d (%s) -> %u", victim_gang, delta,
            perp_gang, cause ? cause : "event", victim.hostility[p]);
}

// The gang object's OWN vt+0x6C (GangCommand vtable off_781428
// +0x6C = 0x401942 -> 0x5A2B10): a raw add clamped 0..255 with NO 106
// floor — the raid exec's tag-30 arm (0x4D2250 @0x4D2728, +16) books
// through it instead of 0x40524A.
inline void gang_hostility_raw_add(std::vector<GangDef>& gangs,
                                   int victim_gang, int perp_gang, int delta,
                                   const char* cause) {
    if (victim_gang < 0 || victim_gang > 3 || perp_gang < 0 || perp_gang > 3)
        return;
    if (victim_gang == perp_gang) return;
    const auto v = static_cast<std::size_t>(victim_gang);
    const auto p = static_cast<std::size_t>(perp_gang);
    if (v >= gangs.size() || p >= gangs.size()) return;
    GangDef& victim = gangs[v];
    if (!victim.active || !gangs[p].active) return;
    int h = static_cast<int>(victim.hostility[p]) + delta;
    if (h > 255) h = 255;
    if (h < 0) h = 0;
    victim.hostility[p] = static_cast<std::uint8_t>(h);
    sim_log("hostility: g%d raw %+d toward g%d (%s) -> %u", victim_gang, delta,
            perp_gang, cause ? cause : "event", victim.hostility[p]);
}

}  // namespace goc::core
