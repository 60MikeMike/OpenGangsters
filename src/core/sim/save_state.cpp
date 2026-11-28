#include "core/sim/save_state.h"

#include <functional>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <tuple>
#include <vector>

#include "core/sim/sim_log.h"
#include "core/sim/world.h"

namespace goc::core {
namespace {

constexpr char kMagic[4] = {'G', 'O', 'C', 'S'};
// v2 adds: hired-member records, per-entity alive+wage, hire pool, weekly
// stat history, gang relations, armories. v3 adds: illegal-premises slots,
// per-master racket/runner state, churn patches, entity carry. v4 adds:
// justice (per-entity heat/wanted/custody + the crime-event list). v5 adds:
// grid dims/cell-count validation in the header, mid-week tick progress,
// gang display names, and a trailing camera snapshot. v6 adds: the week
// length the mid-week progress was measured against, so loads remap the
// progress to the live week length fraction-exactly (the v0.12.1 week fix
// changed the default from 12000 to 24000 ticks). v7 adds the commerce
// layer: per-master construction-works state (weeks/state/funded/pool),
// per-premises suspicion, and a per-gang tail with the money-ledger block
// (launder pool, pay level, mid-week lanes) + the depot stage arrays.
// v8 adds the FIRE SYSTEM tail: per-cell runtime appearance records (the
// re-rolled/synthesized level stacks + def words + works mask + fire flags
// for churned/burning cells) and the live projectile list (bomb fuses).
// v9 adds the DEEP JUSTICE tail (04_police_justice parity): per-crime
// case-phase fields (docket owner, case value favor, investigator, judge/
// attorney/juror links) keyed by serial, the court-case records
// (city+0x6F20), the police dept favor channel, the FBI op/pressure
// tables, the per-entity justice flags (convicted/cop-kills/arrest-on-
// sight/official favor), the per-gang retained specials + planner masks,
// and the crime serial counter.
// v10 adds the law-enforcement stat quartet (+0x70..+0x73) to the
// runtime-cohort entity record (reactive-combat wave; scenario entities
// reload theirs from the section-15 walk).
// v11 (scenario/victory lane): NO new fields — the version stamp marks that
// the scenario base now includes the authored sections 6-9 roster cohort
// (source_section 6..9, spawned by World::load after the section-14/15
// cohorts). Pre-v11 files describe a world without it: the loader erases
// that cohort before the positional entity read so the records line up.
// v12 adds the PRE-WEEK PLANNING tail: the game phase byte (Working /
// Planning — the city+0x16E8 week-complete latch) and the held per-gang
// week plans (booked orders awaiting the begin-week commit). Pre-v12
// files load into the Working phase with empty plans.
// v13 (QA round-2) adds the SIM-CONTINUITY tail — everything a loaded
// game needs to REPLAY the continuous timeline instead of idling for the
// rest of the loaded week and reseeding the dice:
//   A. the world RNG stream state (the single sim stream; presentation
//      streams — music shuffle, bark variation — stay unserialized) and the
//      heavy-phase tick alternator (city+0x86F8);
//   B. sim telemetry counters (the weekly digest's kills/rackets row);
//   C. politics state (tax ledger, campaigns, mayor, go-straight) + the
//      straight-week counter and the boss/chair/election latches;
//   D. the last-week report block (newspaper/accountant page source);
//   E. per-entity: raw_tag (promotions/demotions/succession mutate it),
//      escort links, the vehicle aboard/driver triple, patrol-area bitmaps;
//   F. grid runtime planes: per-cell land value (fire/sabotage/churn drift),
//      per-block claims (extort spiral-claim) / protection tiers / zones,
//      and the per-business occupier-attitude + backlog + occupied bytes;
//   G. the police department: station registry, duty map, pulled list;
//   H. the ACTIVE ORDER BOOK: per-slot queues (current + pending) with the
//      executor scratch (phase/waits/served mask/chase/leg latch) + the
//      abduction list;
//   I. live crew meetings (en-route/arrived rosters + captured week orders)
//      + the meeting id counter;
//   J. the ambient agent layers, in live vector order (their RNG draw order
//      is part of the stream): movement agents (modes/counters/paths), the
//      civilian wander records, traffic car agents, driver journeys.
// Pre-v13 files load with the old re-derivation defaults (meetings reset,
// stranded meeting modes cleared, police beats re-issued).
// v14 (QA round-3 save lane) adds, in one format bump:
//   1. a BODY CHECKSUM in the header: u32 FNV-1a-32 over every byte
//      after the checksum field, written right after the version dword. The
//      loader hashes the body before parsing and refuses mismatches — a
//      zeroed/flipped mid-file byte run can no longer load silently. peek
//      stays a cheap header probe (rows still list; the loader's refusal
//      rides the "LOAD FAILED" feedback path). Pre-v14: no checksum.
//   2. the HOSTILITY-WINDOW tail: per-gang gang+0x52C rolling event
//      window (u8[4 weeks][4 rivals]) + perceived rival power (+0x594
//      i64[4]). A mid-combat save now replays the weekly echo folds
//      exactly; the v0.13.27 "one echo-step delta" load caveat is retired.
//   3. the skim_kept rider: person+0x13C pocketed skim
//      (week-scoped per), per entity (positional, store order).
//   4. the week-scoped digest counters the v13 tail missed: the justice
//      filed/witnessed pair and the defection counters (lifetime + week).
//      A mid-week load restarted them at zero, so the loaded run's next
//      weekly digest printed "filed 0"/"defections 0" against the
//      continuous run's counts (the QA4 A/B residue).
// Pre-v14 files reset all four to the fresh-world zeros (the documented
// pre-v14 defaults — makes in-session F9 and fresh-process loads agree).
// Older files still load (absent fields keep their live values).
// v15 (QA round-4 soak SG4-01) adds the ELIMINATION TOMBSTONE per gang:
// the `active` enable byte + `elim_week`. Neither rode any earlier
// version, so every load topology that rebuilds the scene first (fresh
// boot, menu load, Continue, and the QA4- in-session reroute — the
// scenario parse re-actives all authored gangs) RESURRECTED eliminated
// gangs as one-rollover zombies: a spurious second `elimination:` event,
// the tombstone week restamped to the reload week, WinEliminate blocked
// for the window, and ghost hostility/power reads against the shell
// (soak r4b evidence). The rest of the collapse state already rode the
// save (orphaned roster, cleared claims/rackets/premises/armory/ledger,
// boss latch 0), so the tombstone pair is the complete missing set.
// Pre-v15 files keep the BASE world's flags (all authored gangs active —
// the documented legacy semantics; elim_week 0): a v14 file of a world
// with an eliminated gang still resurrects it, by design — only v15+
// carries the fact.
// v16 (QA round-5 baseline cert) completes the week-scoped digest counters
// with the SG4-02 remit row (v0.13.48 added wk_collect_serves/refusals/
// take + wk_shakedown_take to SimTelemetry without a save tail): an
// in-session F9 mid-week reset the four to zero, so the replayed week's
// `remit:` digest row under-counted the pre-save span — the ONLY digest
// delta in an otherwise byte-exact replay (cert smoke j: serves 74 vs 99).
// Same shape as the v14 counters-completion; pre-v16 files reset the four
// to the fresh-world zeros so in-session and fresh-process loads agree.
// v17 (QA round-6 movement/save lane, SG5-02) serializes the LIVE
// movement transients the wave-5 stack made sim-visible: the per-journey
// walk-stall watchdog pin (pin_col/pin_row/pin_since — the documented
// "loaded journey just re-measures" re-arm handed every in-flight stall up
// to kWalkStallUnits of extra budget, so replays of busy-world mid-week
// saves re-paced their collect/movement work and diverged from the
// continuous timeline: wk-15 39/60 digest lines, wk-2/3 expansion window
// 44-101 lines in every load topology), the per-journey ped-block hold age
// (held_ticks — gates the SG5-01 stationary-sweep suppression, equally
// sim-visible), and the per-agent kerb-hold flag (held_now — the journey
// watchdog's pin re-stamp reads it on the light ticks between heavy
// movement passes, where a load otherwise sees a stale false). None can be
// re-derived at load: the pins are MEMORY of past positions, and the hold
// flag's exact value depends on the RNG-jittered substep the last heavy
// tick evaluated. Pre-v17 files keep the documented legacy defaults (pins
// re-arm, hold ages zero) — in-session and fresh loads agree either way.
// v18 (wave-6 world-state lane) serializes the KNOWNNESS masks — the
// reserved slot (v0.13.57 sequenced v17 to movement alone and
// booked the masks for v18): a sparse {cellIdx u32, mask u8} list of every
// cell with a non-zero per-gang known nibble (retail precedent: the cell
// +0x28 nibble packs into the business-cell state byte, 0x5243B0 — retail
// saves persist knownness, so a GOCS round-trip must too or every load
// would re-show week-0 "Unknown" popups). Pre-v18 default ADJUDICATED
// all-known-to-HUMAN: files written before the model existed described
// sessions whose panels showed full intel everywhere, so the human bit
// sets on every building/business master (types 1..11) — the
// least-surprising continuation of what those saves showed; rival-gang
// bits keep the scene-rebuild seeds (own assets + civic know-alls; no AI
// consumer reads them, documented). The retail-faithful alternative
// (leave the seeds = week-0 Unknown city) would HIDE intel a v17 session
// had already shown its player — rejected.
// v19 (wave-7 save/planning-determinism lane) serializes the
// SCHEDULER SPEED LEVEL (one byte, level index 0..4 = 1/2/4/8/10X). Retail
// precedent: the speed byte lives at city+0x16D8 INSIDE the serialized
// city block, so every retail load restores it (and the weekly rollover
// re-slams it to 1 — 0x65FA00 @0x65FA62, which the recode's enter_planning
// mirrors). The recode never carried it: a loaded game INHERITED THE
// PRE-LOAD SESSION'S LIVE SPEED — unserialized session state feeding the
// committed week's per-tick deltas (tick_count advances by the multiplier
// per tick), i.e. the same file continued DIFFERENTLY depending on which
// session/boot flags loaded it (in-session F9 at 10X vs a menu boot at 1X
// — the QA4- agreement class, masked to date by every harness
// comparing same-speed legs only). the planning fixtures now carry
// the halt's own 1X slam, so the committed week's speed is a pure function
// of serialized state + explicit (parked or later) player edits at every
// load topology. Pre-v19 files keep the legacy semantics (live session
// speed persists across the load), documented here.
// v20 (wave-9 knownness/orders lane — ledger2 rows 7 + 6 SHARING the bump,
// the one-bump lesson's fourth application) carries TWO tails:
// (a) PERSON IDENTITY KNOWNNESS — sparse {index1 u32, mask u8} over
// entities with a non-zero identity_known_mask (the retail person +0x84
// bits 8-11, serialized inside retail's person records; the v18 cell-mask
// pattern — saved list authoritative, seeds zeroed first so a session's
// state never resurrects); pre-v20 default = ALL-KNOWN-TO-HUMAN (the v18
// precedent: files written before the model described sessions whose
// picks/panels treated every rival as identifiable, so the human bit sets
// on every gang person; rival-gang bits keep the scene-rebuild seeds — no
// AI consumer reads them, the AI issues without player staging).
// (b) the POLICE RAID-SQUAD REGISTRY (the retail city+0x2A8 CList — the
// v0.13.85 "squads are session state" staging retired): next_id +
// pump_tick (the stagger-gate clock) + per squad {id, stagger, phase,
// target cell, station cell, target_gang, watchdog age, member list
// (index1 + arrived)}. The members' travel/hold orders already ride the
// v13 order book, so a v20 load RESUMES a mid-raid squad exactly; pre-v20
// files keep the documented self-heal semantics (weekly upkeep sweeps the
// orphaned holds, the raid re-arms at the next heat check — the round-9
// fr4c behavior, bounded to one week).
// v21 (wave-9 traffic lane — the police-car ride, ledger2 row
// 5): the squad registry record grows the RIDE pair {car_index1 u32,
// riding u8} between the watchdog age and the member list, so a mid-ride
// load RESUMES the ride (the leader's ride journey + the riders' aboard
// flags already round-trip in the v13 journey/entity layers; the fleet
// car itself is a POSITIONAL entity recreated by World::load). A version
// bump — not an in-place v20 edit — because v0.13.96-98 binaries shipped
// v20 files whose squad records carry NO ride pair; reading it
// unconditionally would corrupt every such save. Pre-v21 defaults
// car_index1=0/riding=false are exact: no pre-v21 binary can write a
// mid-ride save (the ride feature does not exist there), and a
// dismounted squad's car re-binds on the next boarding.
// v22 (wave-12 external-audit gap build-out..16): ONE bump for the
// wave's whole new-state family (the one-bump lesson):
//   (a) mayor-org sentiment channels (hostility+counter u8[4] each);
//   (b) election race block {race_active|race_by_death byte,
//       principal A/B index1, seated mayor person index1};
//   (c) tails appended as the wave lands (specialist
//       hire tags, snitch week stamps, abduction actions, the 10-slot
//       armory, WeekStat series, the lagged diplomacy snapshot) — see the
//       tail comments below. Pre-v22 defaults: zeros/calm channels, no
//       race, 6-slot armory widened with empty new slots.
// v23 (wave-13 Q3, the retail snitch person settled from the corpus): the
//       per-gang snitch identity {quality u8 (retail +0x99, rand%3+1),
//       hostility i16, fear i16 (the civilian-rolled price-band channels)}.
//       The per-buy COUNT fields (+0x9C[5]) stay transient — retail's own
//       stream-read carries +0x99 but not the counts (recomputed at page
//       open by 0x6317B0). Pre-v23: the fresh scene-build rolls stand
//       (deterministic per scene from the boot RNG; identical across load
//       topologies, so cold/menu/F9 loads of the same file agree).
// v24 (the wave-13 v0.13.132 filed candidate): the GENERATION IDENTITY
//       rides the peekable header — {leaderLen u8 + leader chars (the human
//       gang's display name), garage u8[4] (per-gang count of the boot-
//       seeded kSeedSource garage cars in the store)} between ticksPerWeek
//       and the gang block — so the "New City #<seed>" regeneration chain
//       (cold menu-load / Continue / in-session F9) can replay the SAVE'S
//       generation inputs instead of the live session's. The wave-13 soak
//       refusal (`entity count saved 3796 vs live 3775`) was filed as
//       leader-name sensitivity; the store-shifting half measured out as
//       the GARAGE SEED VECTOR: finalize_load seeds each gang's garage
//       from extras_.gang_detail, which for a generated city is the
//       PREVIOUS scene's leftover (a menu session boots Scene1 first ->
//       stock counts 8/9/10/2 = 29 cars; a CLI --new-game session has none
//       -> min-2 = 8 cars; delta 21 = the soak's exact drift). The leader
//       name is serialized per the filing (display identity + any future
//       name-keyed draw); the garage vector is what pins the store. Loads
//       of v24 files pass both back through World::load_generated's
//       garage-seed override. Pre-v24: NO identity — the regeneration
//       chain keeps the live-session knobs (the documented caveat; soak-
//       era fixtures still need their writing topology).
// v26 (wave 19 / W19-1 rail movers): the rail agents' mid-route state —
//       per tag-8 tram {entity_index, authored +388 line byte, shuttle
//       direction} and the viaduct train's 0x52B940 state machine {master
//       index1, state, speed word, direction, dwell, ramp cadence}. The
//       geometry (median runs, the rail line, the terminal stop) re-derives
//       from the grid at bind; entity positions ride the positional block
//       as always. Pre-v26 files: the fresh-bind derivation stands (dir
//       from the rail side, train cruising at max) AND the loader's rail
//       deficit arm erases the runtime rail cohort (the stock carriages /
//       the generated fleet) when the saved count lacks it — the police-
//       fleet precedent, so every pre-v26 save keeps loading.
// v27 (wave 21 / kidnap custody): one held byte per abduction —
//       REGISTERED custody (the retail 0x4D45B0 ph6/7 gang+0x17C prisoner
//       record; the kidnap order is COMPLETE and the captive persists
//       until the prisoner-choice layer resolves it). The IDA settlement
//       retired the staged 800-tick hold: retail has no tick timer — the
//       "+0x11C := +0x114 ransomTimer" reading was the captor's
//       followers head/iterator reset (squad go-home loop). Pre-v27
//       files: held=false exact (their model released at completion, so
//       no on-disk custody exists).
// v28 (the 2026-11 review fixes; ONE bump for the lane's new
//       state family — the lesson): (a) racket state OFF
//       the business masters — the section-12 stock links
//       bind cell+0x30 on each gang's type-2 HQ premises and the odd type-1
//       Lot, cells the v3 biz block never covered: sparse {cell index,
//       gang, level}, authoritative. Pre-v28 files: the writing binary
//       bound no stock link, so the loader UNDOES the scene rebuild's
//       non-business stock bindings (exact — extortion only ever targets
//       business masters, so no pre-v28 session held such a racket).
//       (b) the HoF fields +1232..+1248 per gang (4 x 5 i32): the
//       four weekly high-water marks are runtime state now. Pre-v28: the
//       scene rebuild's authored seeds stand (exact — never raised before).
//       (c) the paper's gang+1260 milestone latches (4 x u32), the
//       stats manager's mgr[201] city-block count (u32) and the week's lead
//       {u16+headline, u16+sub-line, u32 subject index1, u32 week}.
//       Pre-v28: the authored latches stand, no lead (exact — the
//       generators did not exist).
// v29 (the 2026-11 police/FBI/tax review fixes; ONE bump for the
//       lane's new state family): (a) the four GangCommand FBI
//       suspicion words (gang +0x7C, 4 x i16 — the 0x4F5860 engine's
//       accumulator). Pre-v29: 0 (exact — no earlier binary kept the word).
//       (b) / the accountants' 16-week evasion rings (person
//       +0xB0 i32[16] + the +0xF0 slot), sparse {u32 index, u8 slot,
//       16 x i32}. Pre-v29: empty rings (exact — none existed).
//       (c) the FBI zeal byte (fbi+0x04, u8). Pre-v29: the scene
//       rebuild's authored section-10 byte (exact — nothing re-rolled it).
// v30 (retail rail): the v26 rail words now carry
//       the retail meanings (train state 0 dwell/1 accel/2 run/3 brake/
//       4 crawl, speed 0..8, a count-DOWN ramp, tram dir from the rail it
//       is on) and a tail adds what the edge-to-edge model cannot
//       re-derive: per tram its queue-entry seq + the counter, the train
//       run's arrived flag / consist size / brake + stop words, and the
//       private run-start LCG. Pre-v30 files: their train words are mapped
//       from the shuttle model (0 cruise -> run, 4 stop -> dwell, ramp
//       60-up, 4 carriages, arrived from the head's side of the stop),
//       tram directions re-derive from the rail and queues from the store
//       order, and the LCG reseeds from the scene — deterministic, so both
//       load topologies agree.
// v31: the premises FRONT TILE (+0x56/+0x58 —
//       CellPremises::tile_col/tile_row) per v3 premises record, in the v3
//       record order. The v3 block never carried it and the loader rebuilds
//       every premises slot from the save, so EVERY load dropped it to
//       0xFFFF — the stock HQ offices included — while the 0x6071E0 door
//       step (a block-centre office jumps to its front tile), the orders'
//       kind-2 master redirect and the HQ front bindings read it. Pre-v31
//       files: a record restored onto a cell that hosts premises in the
//       fresh scene keeps that scene's front tile (exact for the authored
//       slots); runtime installs keep 0xFFFF as those binaries did.
// v32: the projectiles' 0x721DD0 flight state, parallel
//       over the fire block's records — t (+0x24), facing / frame / flip
//       facing / model row (+0x0E..+0x11), velocity (+0x1A/+0x1C), arc byte
//       (+0x1E); the fire block's i32 slot now carries T (+0x20). Pre-v32:
//       the slot's remaining countdown becomes T with t = 0, at rest on
//       frame 0 (exact — no pre-v32 producer threw anything).
// v33: the retail
//       election race record — the phase byte (+1), the begin-week repeat
//       (+4), principal A = the mayor org, the four gang extras in entry
//       order, City Hall's org-present flag and its 22-week counter
//       (record +0x70), and the officials' drafted (+0x80) set {u8 phase,
//       u8 flags, 4 x i8 extras, i32 counter, u32 n, n x u32 index1}. The
//       tallies are derived (every tally call recomputes them). Pre-v33
//       files: a live race maps onto the phase the old week%26 cadence had
//       reached, its campaigners stand in index order, its two officials
//       count as drafted, and the org restarts its counter at 4.
// v34 (the payroll / police / economy rows left blocked;
//       ONE bump for the lane's state family — its tail follows
//       v33's): (a) the runtime
//       persons' and hire candidates' Business (+0xAF) / Organisation
//       (+0xB5) bytes. Pre-v34: the scene's authored bytes, 128 on runtime
//       hires (no earlier binary rolled them). (b) the legal records'
//       per-gang owned words (+0x70 u16[4], the weekly census output).
//       Pre-v34: the scene's authored section-1 words. (c) the person
//       attitude pairs (+0x18 / +0x1C) + police flag-A bytes, sparse. (d)
//       / the lawyers' payroll lists, sparse. Pre-v34: neutral
//       128s, no flags, no lists (exact — none existed). (e) the FBI
//       payroll crackdown latch fbi+0x16C (u8). Pre-v34: disarmed.
// v35: the hire candidates' per-gang attitude pairs (the
//       0x5D1FB0 hostility[4] / fear[4] rolls, carried onto the hire).
//       Pre-v35: the neutral 128s (no earlier binary rolled them). Plus
//       the persons' +0x20 crime channel (Entity::attitude_crime), sparse.
//       Pre-v35: the scene rebuild's authored bytes, 0 on runtime persons.
// v36: the paper's event book — (a) this week's type-6
//       death book (telemetry wk_death_book: u32 n + {u32 index1, u8
//       cause}), (b) the late lead (VICTIMS OF HATE! / the era fallback:
//       headline, sub-line, subject, week, u8 n + u32 photo index1s).
//       Pre-v36: an empty book (the loaded week's deaths before the save
//       reach the next paper's count but no story) and no late lead.
// v37: the person-stream bytes — (a) sparse
//       {u32 index, u8 weapon +0xC4, u16 wage demand +0x9A, u16 baked
//       wage, u8 Intelligence +0x80, u8 ethnic, u8 first, u8 surname, u8
//       home col, u8 home row, u8 has-home, u32 joined week }
//       over the persons off the
//       defaults; (b) the hire candidates' {u8 intelligence, ethnic,
//       first, surname}; (c) the city power share (4 x i32); (d)
//       (1) the newspaper orgs' attitude pairs. Pre-v37:
//       the scene rebuild's authored bytes (the runtime arming / ratchet /
//       hires since the scene start are lost) and a recomputed share.
// v38: (a) sparse crew-head armories
//       {u32 index, 6 x i32 +0x184..+0x198} over the persons with any
//       non-zero dword; (b) sparse {u32 index, 5 x u8} the unnamed
//       HOODREC skills off 128; (c) the hire candidates' 5 x u8; (d)
//       sparse {u32 index, u32 face word +0x24, u8 gender}. Pre-v38:
//       every armory empty (the scene authors none), the scene's skills.
// v39: (cmds 31-34) — sparse {u32 index,
//       3 x i32} Entity::lt_vehicles over the persons holding any vehicle.
//       Pre-v39: every person list empty.
// v40: (a)  the squads — sparse {u32 index,
//       u8 released, u32 n, n x u32 member index1} over the leaders with a
//       non-empty Entity::squad (the members' squad_leader1 backrefs are
//       rebuilt from the lists). Pre-v40: no squads (every crew order
//       runs single-executor, the pre- model).
// v41: 4 x u8 GangDef::ai_recruit_latch,
//       the strategy's task-39/53 once-only latches (+0x49/+0x4A). Pre-v41:
//       0 (the next think re-batches the Recruiting orders once).
// v42: the closed week's
//       newspaper Deaths lines (u32 n + n x {u16 len, bytes}). Pre-v42: none.
// v43: sparse {u32 index, u8 look_tick, 4 x
//       u8 seen_cooldown, 4 x u32 threat, u8 threat_count}, the street-look
//       state (+0x44, +0x5C..+0x5F, +0x2C..+0x38, +0x28 bits 5-6). Pre-v43:
//       all zero. (v40 / v42 are.)
// v44:  the
//       combat choreography — sparse {u32 index, u8 burning, u8 timer, i8
//       dx, i8 dy, u32 flee_from1} over the persons on the burning (goal 9)
//       or flee (goal 5) goal. Pre-v44: nobody burning or fleeing.
// v45: the week's order-result log (u32 n + n x {u32
//       reporter index1, i8 gang, u8 kind, u8 code, u16 col, u16 row, u32
//       m + m x u32 person index1}). Pre-v45: an empty log (the loaded
//       week's reports page starts blank).
// v46: (I7) — sparse {u32 k} over the movement agents
//       (v13 vector order) whose directed walk carries the run bit (order+12
//       bit 4, the 1-in-64 civilian runners of 0x5D25A0). Pre-v46: walking.
//       Adds a second sparse {u32 k} list: the agents whose walk
//       the zone byte forced to a run (+0x64 bit 1). (v44 is.)
// v47: the tag-15 keepers' witness machinery — u64
//       heavy serial, sparse keepers {u32 cell, 4 x u32 slots, u8 count,
//       u8 +0x51 codes, u32 pending, u8 code}, sparse gangster cell latches
//       {u32 index, u32 key}, sparse persons {u32 index, u8 +0x98
//       territory} (the +0x5C bytes ride the v43), 4 x {i32 +0x520,
//       i32 +0x524}.
//       Pre-v47: all empty / zero (the transient-latch model).
// v48: (J.8) — sparse {u32 k, i8 lane} over the traffic
//       cars (v13 car order) holding a turn-assigned lane offset
//       (Route_assignLaneOffsets 0x5F3560: 24 / 72). Pre-v48: none (cars on
//       boulevard-54 cells keep the mid-lane 48 until their next turn).
//       (v47 is the.)
// v50: the weekly top-6 most-wanted table city+0x1E4
//       (u32 count + 6 x u32 entity index1, rank order; retail's save
//       0x432780 carries count + ids too). Pre-v50: empty until the next
//       rollover rebuilds it. (v47 is; v48 / v49 unused.)
// v51: sparse {u32 index, i32 +0x180 team box}
//       persons, 4 x {i32 +0x838, i32 +0x83C} gang takings, 4 x 4 i32 the
//       0x6DF4C0 income task ids (intel_[me][rival].income_task). Pre-v51:
//       boxes / takings zero, every income task the ctor's 56.
//       (same tail): i32 city[8487], i32 city[8488], u32 n spies x
//       {u32 entity index, u8 phase, i32 wait, u16 +0x90, u32 +0x94 slot,
//       u8 +0x98, u8 +0x99, u8 +0x9A, 4 x {u16 col, u16 row, u8, u8}}.
//       Pre-v51: the authored spy cohort is withdrawn (the spy-cohort arm).
// v53: the cell event byte cell+0x08 (sparse {u32 cell
//       index, u8 event_flags}) + the block event counters (sparse {u32
//       block, i16 +0x76, u8 +0x74}). Pre-v53: all zero (the byte clears
//       at every rollover anyway; the next normalise rebuilds +0x74);
//       then the lead photo subject name (u16 len + bytes; the
//       LUCKY'S IN TOWN! pool candidate). Pre-v53: empty.
//       (v51 is the; v52 unused.)
// v54: the pending FireVisual flag timers (u32 n, then {u16
//       col, u16 row, u8 frame, u8 flag_frame, u8 calls}) and the placed 0x529140
//       rubble (u32 n, then {u16 col, u16 row, u8 side}; re-placed on load, the
//       grid's props are rebuilt from the scene). Pre-v54: none of either.
//       falls: sparse u32 entity index with Entity::falling. Pre-v54: none.
//       walkers: sparse u32 k over movement states with the stop
//       bit. Pre-v54: none until the next rollover.
//       u32 n + {u16 col, u16 row, u8 kind, i32 target, i32 countdown}
//       per police allocator record. Pre-v54: rebuilt at the next former pass.
//       u32 n trips, each {u32 k, u16 dest col, u16 dest row, u32 m,
//       m x {u32 cell, i8 dx, i8 dy}}. Pre-v54: none (next junction plans one).
//       Sparse u32 k over the traffic cars with the stop bit set.
//       Pre-v54: none until the next rollover.
// v55: the rollover's frozen front-page selection (the
//       printed headline: u16 + headline, u16 + sub-line, u16 + name, u32
//       subject index1, u32 week, u8 + u32 photo index1s). Pre-v55: empty
//       (the paper composes from the digest).
// v56: each journey's door (u8), then the road vehicles'
//       part state {u32 index, u8 n, u8 cursor, n x {i8 phase, i8 dir}}.
//       Pre-v56: doors unpicked, parts closed.
//       Per gang {u32 n, n x {u8 commodity, u8 to_sale, u8 cases,
//       u16 col, u16 row}} (the contracts now wait for the next rollover).
//       Pre-v56: none in flight.
//       4 x {u32 serial counter, 61 x u8 active, u8 has root,
//       the task tree pre-order: {u8 type, i32 +8, i32 +0xC, u32 serial, i32
//       +0x40, u8 +0x44, u8 +0x46, u8 children}}. Pre-v56: a fresh root 49
//       (the first weekly turn plants it).
//       {u32 n, n x {u32 state index, u8 zone}} (0xFF omitted).
// v57: the walkers' lane state: u32 n, then n x {u32 k over
//       the movement agents, u8 leg stop, i8 dest sub x, y, i8 lane x, y}, sparse.
//       The stop bytes inside the chain nodes ride the path words as they are.
//       Pre-v57: none (a walk in hand finishes on cell centres).
// v58: retail report state. {u32 n, n x {u32 entity index, u8
//       case witness mark, u8 case juror mark, i8 deserted gang}}, sparse (the D.A.
//       bribe's fields 0x75F940; the walk-out's gang 0x460300). {u32 n, n x {u32
//       looker, u32 seen, u16 col, u16 row}}: the type-2 event nodes (0x4386E0). {u32 n, parallel over the abductions: u8 status, u8 talked,
//       i32 progress, u8 read, i32 cursor, u32 k + k x u32 person, u32 m + m x
//       {u16 col, u16 row}}. Pre-v58: an open record that has not talked.
// v59. 2 x {u16 ethnic, u16 first, u16 second, u8 female, u8 bribed}: the
//       embedded mayor and F.B.I. head. {u32 n, parallel over the result log: u32 target}.
//       {u32 n, n x {u32 entity index, u8 age_base}}, sparse (+0x9D as authored).
//       The press walkers: u32 next crime serial, u32 pass, u64 their generator,
//       {u32 n, n x walker {u32 k, u8 mode, u16 counter, u8 shot, u8 stepping, i8 step x, y,
//       u16 crime col, row}}, sparse, and per org {u8 gone, u32 n, n x {u16 col, u16 row}}.
//       {u32 n, parallel over the v58 sightings: u8 has order, u8 kind, u16 col, u16 row,
//       u32 target, i32 money}.
//       Pre-v59: the persons from the scene, no targets, ages 0, and the store has no
//       walkers: the loader withdraws the cohort (source 0xF9).
// v60: goal 13. u8 the person-update alternator; {u32 n, n x record {u32 self, u32 opp1, u8 phase, u8 move,
//       u8 trigger, u8 cart row, u32 word, i16 step x, y, u16 age, u8 prior anim set, u8 flip,
//       u16 cue}}; {u32 n, n x {u32 entity index, u8 beaten}}, sparse (p+0x64 bits 20-21).
//       Pre-v60: nobody is fighting and nobody is beaten.
// v61: person +0xB8 bit 1. {u32 n, n x u32 entity index}, sparse: the
//       persons whose order has ended (Entity::order_ended). Pre-v61: nobody.
// v62, state the save never carried. Tail: (a) C3 {u32 n,
//       parallel over the hire pool: i8 Hoods.xtx index, -1 = generated}.
//       Pre-v62: -1 on every candidate (a named hood on offer loads as a
//       generated man, as before). (b) C4 {u32 n, n x {u32 victim, u32
//       shooter}}: the flees queued by this tick's shots (OrderSystem::
//       flee_requests_, entity indices). Pre-v62: none. The v60 tail's
//       alternator byte is applied on every v60+ load now, not only with a
//       fight on record (no layout change). (c) F4c the victory block {u8
//       type, i32 target blocks, i64 target assets, i32 target weeks, i32
//       starting blocks}: the win and lose conditions are the save's, not
//       the scene rebuild's (a generated city's come from the settings
//       store at build time). Pre-v62: the rebuild's. (d) C6 the news
//       digest's election snapshot as of the last rollover {i32 gang mayor,
//       u8 race, u8 campaigners' mask, u32 seated NPC mayor index1}
//       (NewsDigestFeed::Snapshot), restored after the loader's rebase: a
//       mayor seated or a gang entered between that rollover and the save
//       is still next week's story. Pre-v62: the rebase's (the world as it
//       stands at the load). (e) block +0x6E {u32 blocks, blocks x u8}: the
//       business count the weekly churn last rescaled each block's land
//       value by (CityGrid::block_last_biz; 0x5511A0's tail writes it). The
//       scene rebuild restores the file's header byte, so a save taken after
//       a churn rescaled every such block a second time on the first
//       rollover after the load. Live only where a stock file carries the
//       byte (SP Scene10, MP Scene3/4/10, Tutorial3); a generated city's is
//       0 and never written. Pre-v62: the rebuild's.
//       Header, 9 bytes after the v24 garage vector, peekable like it:
//       {u16 economy strength %, u8 opponents AI, u8 the generator's economy
//       band, i32 starting cash, u8 starting hoods} - the session's two
//       knobs and the generator's inputs, which the "New City #<seed>"
//       regeneration needs before a world exists (peek_generation_identity).
//       The loader applies the two knobs and restores the victory block's
//       copies of the other three. Pre-v62: no block; a load keeps the
//       knobs its caller set, as it did.
//       D12: bits 4-5 of the v13 movement-state flags byte carry the hold
//       record (MovementSystem::State::hold_restore: 0 none, 1 he was
//       uncontrolled, 2 controlled). Earlier writers left the bits clear,
//       which reads as no hold: a man held across such a load is released
//       uncontrolled, as those binaries released him.
// v63, the police chief (city+0x29C + 0x48). Tail:
//       {u8 A[4], u8 B[4], u8 C[4], u8 bribed}: his per-gang bytes +0x18 / +0x1C /
//       +0x20 and +0x24 bits 16-19, which the mayor's weekly pull and the lawyers'
//       bribes move in play. Pre-v63: the scene rebuild's (the scenario's bytes, or a
//       generated city's roll), as if nothing had moved them.
// v64: gang +0x27C, the people up for recruitment. Tail:
//       4 x {u32 n, n x u32 entity index + 1}, in list order: the men an AI gang's
//       Recruit orders talked round since its last turn, which the weekly hire 0x6D7080
//       culls and hires from. Pre-v64: empty lists (a pre-v64 binary joined them at once).
// v65: no new field. A scenario load now builds section 5's free men (L6, the
//       city+0x124 reserve, and L5's hoods, city+0x64; C11) as persons
//       (source World::kFreeMenSource). A pre-v65 store has none: the load withdraws them
//       when the saved count falls short (the cohort arms below).
// v66: the city's reserve city+0x124 (World::reserve_list).
//       Tail: {u32 n, n x u32 entity index + 1}, in list order: the free men the site
//       supply 0x661160 may move (section 5's L6 and the men it mints, less those a Recruit
//       sweep took, plus those 0x6D7080's cull and 0x6D6070's turn gave back). Pre-v66
//       (CHOICE): the scene's L6 men and every supply-minted free man (source 0xFE, tags
//       26 / 27 / 29), alive, free and on no gang's +0x27C, in store order. Then
//       {u32 n, n x u32 index + 1}: the persons the J9 decay 0x660E60 destroyed
//       (World::destroy_person's tombstones; pre-v66 none).
// v67: two person +0x84 bits. Tail: {u32 n, n x
//       u32 entity index}, the settled persons (0x200000: has had a reset with his
//       employer, Entity::settled); {u32 n, n x u32 entity index}, the leaving ones
//       (0x100000: an accepted Recruit offer, Entity::leaving). Pre-v67 (CHOICE): a save
//       at week 0 keeps the scene rebuild's bits (the authored +0x84); a later one reads
//       every employed person (a wage over 0 in a gang) as settled, since each has had
//       a reset, and nobody as leaving (an offer accepted that week is lost).
// v68, a person's class byte +0x0A. Tail: {u32 n, n x
//       {u32 entity index, u16 type_index}} over the persons whose type_index is not 0:
//       the recode ranks a class-31 lieutenant 28 and keeps 31 on type_index, which the
//       promotion (0x67DC90), the meeting seat (0x5226D0, 28) and the generated city
//       write in play. Pre-v68: the scene rebuild's (a man promoted in play reads his
//       class from the rebuild, as before).
// v69: +0x9D, a person's weeks of service, kept live. No new
//       bytes: the v59 tail's {entity index, u8 age_base} list now carries the live byte,
//       which the reset 0x460300 L97-L99 steps (not for a posted man or the command), the
//       hire register sets to 100 and a minted man starts at 0. Pre-v69: the field held
//       the authored / hire byte and the week was added on read; the load turns it into
//       the live byte with that derivation (Entity::legacy_age at the saved week).
// v70: UI-TEAMNAME, a team record's name +352 (.4). Tail: {u32 n, n x
//       {u32 entity index, u8 len, len bytes}} over the persons whose team_name is not
//       empty (at most 50 bytes, the card's commit 0x687030). Pre-v70 (CHOICE): the scene
//       rebuild's authored names stay, and a tag-28 lieutenant without one takes the
//       promotion default (0x499F80, World::default_team_name).
// v75 (v71-v74 are the): the nickname index +0x70, the byte
//       retail's 0x461AF0 reads (nicks[+0x70]). Tail: {u32 n, n x {u32 entity index, u8
//       nick}} over the persons with a nickname (Entity::kNoNick = none), then {u32 n = the
//       hire pool's size, n x u8 nick}. Pre-v75: the scene rebuild's authored bytes stay
//       (the AO2 persons of the scenario); everyone else has none (kNoNick), and the name
//       surfaces show no nickname for a person with identity bytes, the id-keyed lane for
//       one without.
// v76: a class-24 record's +0x70/+0x72 cell (Entity::anchor_col / anchor_row;
//       retail's class-24 save 0x468C30 writes it, 0x6062F0's twin), the centre of the
//       weekly 0x4692D0 opinion spread. Tail: {u32 n, n x {u32 entity index, i16 col, i16
//       row}} over the entities whose anchor is not -1 / -1. Pre-v76: the scenario load's
//       cells stay (Scene1's four section-5 L1 priests; -1 / -1, the 0x606340 Pos6 ctor
//       default, everywhere else).
// v77 (v76 is the): UI-SETUP-B (2), an order's front +70 / +72
//       (Order::front_col / front_row; 0x6937D0, 0x69DAB0 -> 0x4CD2E0 case 2). Tail: the
//       orders with a front set, sparse in three parts (week plans, the order book,
//       the meetings' captured orders), each {u32, u32, u16 col, u16 row}. Pre-v77:
//       no front (0xFFFF).
// v78 (v76 / v77 are the), the hood list city+0x64's
//       minted members (World::hood_mints_). Tail: {u32 n, n x u32 entity index} in mint
//       order; each is a runtime person (source 0xFE) the store already carries. The load
//       rebuilds the list from the L5 records, then these. Pre-v78: none (the top-up was
//       not ported, so no save holds a minted hood).
// v79 (v78 is another lane's): the tip marks, person / tag-15 occupier
//       +0x24 bits 20..23 (0x5A4720 / 0x5A4780; Entity::tip_marks, Cell::occ_tip_marks).
//       Tail: {u32 n, n x {u32 entity index, u8 marks}} over the marked persons, then
//       {u32 n, n x {u32 cell index, u8 marks}} over the marked cells. Pre-v79: none.
// v80: ROSTER-B3, no new field. The city generator builds a generated gang's
//       roster as 0x654C50 / 0x6CC190 do: the 0x844 command is the boss
//       (tag 31, class 30), the 0x284 v74 the tag-28 / class-31 lieutenant and the 0xCC v73
//       a hood under him, one person more per gang. A "New City #<seed>" save replays
//       generation positionally, so a pre-v80 one regenerates the merged roster
//       (regen_merged_roster -> CityGenParams::merged_roster_pre_v80) and loads as before.
// v81 (v80 is another lane's): WATCH-SCATTER, person +0x84 bit 0x800000
//       (Entity::watch_scatter; SetTarget 0x4A91C0 sets it, 0x4A8C90 / 0x460300 clear it).
//       Tail: {u32 n, n x u32 entity index} over the persons holding it. Pre-v81: none.
// v82: LANE-CHAIN, a walker's in-cell goals (MovementSystem::State::lane,
//       lane_at, lane_stop_x / lane_stop_y; a post man's 0x565F00 copy, his head's
//       0x565120 route). Tail: {u32 n, n x {u32 agent, u8 lane_at, i8 stop_x, i8 stop_y,
//       u8 count, count x {i8 sx, i8 sy, i8 gx, i8 gy, u8 cut}}}. Pre-v82: none.
// v83: DOOR-ANCHOR-B, a GoTo's
//       0x607530 door point (Order::door_col / door_row / door_sx / door_sy). Tail: the
//       order book's orders with door_col != 0xFFFF, {u32 entity, u32 slot (0 current,
//       k+1 pending k), u16 col, u16 row, i8 sx, i8 sy}. Pre-v83: none (0xFFFF).
// v84 (v80-v83 are other wave-36 lanes', chained by main at the merge): -B,
//       the gang +0x15C list's members (Entity::parked: a lieutenant held at his weekly
//       0x48E140, re-made as a hood and parked until freed). Tail: {u32 n, n x u32 entity
//       index}. Pre-v84: none (the list had no recode state).
// v86 (FLAG-100; v80..v85 are other lanes'): the cell order flag word is
//       retail's 11 bits (Cell::order_flags, u16). The v40 tail keeps the low byte; this
//       tail carries the high bits (0x100 operational / 0x200 / 0x400): {u32 n, n x {u32
//       cell index, u8 flags >> 8}} over the cells that have any. Pre-v86: 0x100 from the
//       recode's old fold (a premises at status 0; any other type 1..10 cell at works
//       state 0, or a business under its state-4 build, which 0x6268D0 marks).
// v87: no new tail. The v82 lane goal's last byte packs the goal's cell facts
//       (MovementSystem::LaneGoal, a post man's walk across cells): bit 0 cut, bit 1 pass,
//       bits 2-3 dc and bits 4-5 dr (2-bit two's complement: 0, 1, 3 = -1), so an in-cell
//       goal writes the v82 byte (0 / 1). Pre-v87: bit 0 is the cut flag (dc, dr, pass 0).
// v88 (B; v87 is another lane's): W5.4, the generator's command and garage model.
//       The generator now gives each command 0x460640's per-gang draws, each roster man the
//       known bits 0x4615A0, the human command the New Game blob's identity and each gang
//       0x6CC190's starting cars (Constants[6]) instead of the staged garage, so a pre-v88
//       "New City #<seed>" save regenerates the old model (regen_pre_v88 ->
//       CityGenParams::generator_pre_v88). Tail: {u32 n, n x {u32 entity index, u8 len,
//       forename, u8 len, nickname, u8 len, surname}} over the persons with name strings
//       (Entity::name_first / name_nick / name_last, a command's +2036 / +2064 / +2050).
//       Pre-v88: none.
// v89 (SHOP-VACATE; v87 / v88 are other lanes'): the vacant flag, retail's cell
//       +0x28 bit 4 (Cell::vacant; vt+0xD8 0x5274F0 / vt+0xDC 0x527520). Tail: {u32 n, n x
//       u32 cell index} over the cells that carry it. Pre-v89: every type-1 Lot (the flag is
//       forced on a Lot) and every type 2..10 master with no occupier at all (0x525710's
//       null arm) take it; the rest keep the scenario's bit (the money tick's negative-till
//       mark on a keeper's shop is not recoverable).
// v91 (GEN-ROSTER-B; v90 is another lane's): no new tail. The generator now gives
//       each roster man (v74, v73, the crew) his own 0x460640 draws and their +0x20 byte
//       (vt+0x78: 0x49B4A0 / 0x6F9720), and the human command the New Game blob's face word
//       (+0x24 bits 0..14), so a pre-v91 "New City #<seed>" save regenerates the old model
//       (regen_pre_v91 -> CityGenParams::generator_pre_v91). The face word rides the v38
//       tail (d) like any other.
// v92 (NIBBLES-40): the per-gang +0x40 nibbles (Cell::gang_nibbles; vt+0xA4 0x527980
//       / vt+0xA0 0x527920). Tail: {u32 n, n x {u32 cell index, u16 nibbles}} over the cells
//       with any non-zero nibble. Pre-v92: the scenario's pack bytes 3..4 (the cells keep what
//       the scene load gave them; the writers' marks since are not recoverable).
// v93 (GEN-ROSTER-B (3); v92 is another lane's): no new tail. The generator now
//       parks each starting car as 0x6CC190 does (vt+0x3C with the command's +0x2D0, the HQ
//       position: 0x614E10 -> 0x6161E0's spiral; the junction patches' vertex gate from
//       0x5382B0 pass 3), not on the recode's lane berth, so a pre-v93 "New City #<seed>"
//       save regenerates the old placement (regen_pre_v93 ->
//       CityGenParams::generator_pre_v93).
// v95 (AI-BUY-SETTLE; v94 is another lane's): the AI Buy's +0x258 book (the done
//       vacant-site records the rollover's 0x49B700 case 6 settles; OrderSystem::buy_book).
//       Tail: {u32 n, n x {u32 settler index1, u32 buyer index1, order}}. Pre-v95: empty (an
//       AI vacant-site Buy settled on arrival). An AI buyer posted at an occupied shop rides
//       the order book's own record (phase 4 and the done bit).
// v96 (AMBIENT-DRIVERS): no new tail. Retail's traffic spawn 0x53B0A0 makes each
//       ambient car with no person, and the recode no longer seeds its synthetic tag-12
//       driver per ambient car (DrivingSystem's old seed_ambient_drivers, a block of store
//       slots right after the garage cars). A pre-v96 store holds that block: the loader
//       rebuilds it in place for the positional read (World::legacy_driver_slot_ / the cars
//       DrivingSystem::legacy_driver_cars walks) and drops the drivers at the end of the
//       load as tombstones (World::destroy_person, carried by the v66 tail). A v96 file of
//       such a session holds exactly the block over the live store and takes the same arm.
// v97 (ROSTER-LINKS; v96 is another lane's): the person's +0xBC crew head
//       (Entity::head_index1) apart from his +0xC0 team (crew_leader_index1, which kept both
//       writes before). Tail: {u32 n, n x {u32 entity index, u32 head index1}} over the
//       persons with a head. Pre-v97: derived from crew_leader_index1 when that names a
//       class-28 head record (raw 28, type 28: never a +0xC0 team), else 0 (the team join and
//       the class-28 copy write +0xBC := 0); the team behind such a man is not in the save.
// v98 (RAID-RECLASS stage 2): the run-time +0x11C mark (Entity::second_list): a raided
//       pool hood re-made a class-31 lieutenant by 0x6F8F90 is appended to his gang's second
//       list (0x68BE60 @0x6F9239), not the +0xFC page tabs. Tail: {u32 n, n x u32 entity index}
//       over the marked persons. Pre-v98: none marked (the re-class did not exist).
// v100 (RAID-RECLASS stage 3; v99 is another lane's): the raid's held commands and
//       the F.B.I.'s custody list. Tail: {u32 n, n x {u32 entity index, u8 held standing,
//       u32 holder index1}} over the persons with a holder (Entity::held_by1, +0xA4) or the
//       held-standing mark, then {u32 m, m x u32 entity index1} = JusticeSystem::fbi_custody
//       (+0xB0) in list order. Pre-v100: nobody held so, the list empty (the arm did not exist).
// v102 (ESCORT-CAPTIVE-FBI-LIST; v101 is another lane's): each live raid squad's
//       case, the detail's +0xBC (RaidSquad::case_serial, the F.B.I. docket crime its raid
//       answers). Tail: {u32 n = the registry's squad count, n x u32 crime serial} in registry
//       order. Pre-v102: 0 (no case: 0x580360's no-case arm). The escort order's F.B.I. mark
//       and case ride the order book's existing flags / money words.
// v103 (NEW-HQ): each gang's HQ +0x2D0 / +0x2D2 and hideaway +0x2D6 / +0x2D8, which
//       task 41's 0x4B5DA0 now moves at run time (0x6DBC70 / 0x6DBC40; a successor's
//       0x6D1410 wrote both before and its HQ was not carried). Tail: {u32 n = gangs, n x
//       {i32 hq col, i32 hq row, i32 hideaway col, i32 hideaway row}}. Pre-v103: what the
//       scene load gave (the scenario's records; a generated city's HQ point for both).
constexpr std::uint32_t kVersion = 103;

// FNV-1a-32 over the save body (everything after the header's
// checksum field). Cheap (one pass over ~1 MB), byte-order independent,
// and detects the QA corruption classes (zeroed runs, bit flips, splices).
std::uint32_t fnv1a32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

// Every v5 writer shipped with the (wrong) 12000-tick default week; v5
// files carry no week length, so loads assume it when remapping.
constexpr std::uint32_t kV5TicksPerWeek = 12000;

// The v3 biz block's cell set (master business cells): racket state on
// every OTHER cell rides the v28 tail.
bool is_biz_master(const Cell& c) {
    return c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF;
}

// v14: the writer builds the whole image in memory (so the body checksum
// can be patched into the header before anything hits disk), then a single
// file write lands it. `ok` still reports the final IO outcome.
struct Writer {
    std::vector<std::uint8_t> buf;
    bool ok = true;
    void raw(const void* p, std::size_t n) {
        const auto* b = static_cast<const std::uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    }
    template <typename T>
    void put(T v) { raw(&v, sizeof(T)); }
};

// Streaming reader — the cheap header probe (peek) only; the load path
// uses BufReader so the v14 checksum can hash the body up front.
struct Reader {
    std::ifstream f;
    bool ok = true;
    void raw(void* p, std::size_t n) {
        f.read(static_cast<char*>(p), static_cast<std::streamsize>(n));
        ok = ok && static_cast<bool>(f);
    }
    template <typename T>
    T get() {
        T v{};
        raw(&v, sizeof(T));
        return v;
    }
};

// Whole-file reader for load_world_state: same get/raw/ok contract as
// Reader, over an in-memory image (short reads poison `ok`, never UB).
struct BufReader {
    std::vector<std::uint8_t> buf;
    std::size_t pos = 0;
    bool ok = true;
    bool open(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        buf.assign(std::istreambuf_iterator<char>(f),
                   std::istreambuf_iterator<char>());
        return true;
    }
    void raw(void* p, std::size_t n) {
        if (!ok || n > buf.size() - pos) {
            ok = false;
            std::memset(p, 0, n);
            return;
        }
        std::memcpy(p, buf.data() + pos, n);
        pos += n;
    }
    template <typename T>
    T get() {
        T v{};
        raw(&v, sizeof(T));
        return v;
    }
};

// One serialized order record (shared by the v12 plan tail and the v13
// order-book/meeting tails — 13 fields, fixed layout).
void put_order(Writer& o, const Order& od) {
    o.put<std::uint8_t>(static_cast<std::uint8_t>(od.kind));
    o.put<std::uint16_t>(od.flags);
    o.put<std::uint16_t>(od.dest_col);
    o.put<std::uint16_t>(od.dest_row);
    o.put<std::int8_t>(od.dest_sub_x);
    o.put<std::int8_t>(od.dest_sub_y);
    o.put<std::uint32_t>(od.target_id);
    o.put<std::uint32_t>(od.target_index1);
    o.put<std::int32_t>(od.money);
    o.put<std::uint8_t>(od.crew);
    o.put<std::uint8_t>(od.patrol_radius);
    o.put<std::uint8_t>(od.setup_mode);
    o.put<std::uint8_t>(od.bkind);
}

Order get_order(BufReader& in) {
    Order od;
    od.kind = static_cast<OrderKind>(in.get<std::uint8_t>());
    od.flags = in.get<std::uint16_t>();
    od.dest_col = in.get<std::uint16_t>();
    od.dest_row = in.get<std::uint16_t>();
    od.dest_sub_x = in.get<std::int8_t>();
    od.dest_sub_y = in.get<std::int8_t>();
    od.target_id = in.get<std::uint32_t>();
    od.target_index1 = in.get<std::uint32_t>();
    od.money = in.get<std::int32_t>();
    od.crew = in.get<std::uint8_t>();
    od.patrol_radius = in.get<std::uint8_t>();
    od.setup_mode = in.get<std::uint8_t>();
    od.bkind = in.get<std::uint8_t>();
    return od;
}

// ---- QA state-hash instrument (SG5-02 diff-driven method) -----------------
// debug_save_section_hashes() re-runs the WRITER against a live world and
// hashes each layer's byte span — per-subsystem hashes derived from the SAME
// bytes a save would write, so the instrument can never drift from the
// format. Thread-local hooks keep save_world_state's friendship intact
// (a separate builder function would need its own friend rows in ten
// system headers): hash mode records layer marks and captures the image
// instead of writing a file.
thread_local std::vector<std::pair<const char*, std::size_t>>* g_hash_marks =
    nullptr;
thread_local std::vector<std::uint8_t>* g_hash_image = nullptr;
thread_local bool g_hash_mode = false;

}  // namespace

bool save_world_state(const World& w, const std::string& scene, const std::string& path,
                      const SaveView* view) {
    Writer o;
    const auto mk = [&](const char* name) {
        if (g_hash_marks) g_hash_marks->emplace_back(name, o.buf.size());
    };
    o.raw(kMagic, 4);
    o.put<std::uint32_t>(kVersion);
    // v14 body checksum — placeholder now, patched over the finished image
    // (bytes 8..11; the hash covers everything AFTER this field).
    constexpr std::size_t kChecksumOfs = 8;
    o.put<std::uint32_t>(0);
    o.put<std::uint8_t>(static_cast<std::uint8_t>(scene.size()));
    o.raw(scene.data(), scene.size());
    o.put<std::uint32_t>(w.week_);
    o.put<std::uint64_t>(w.scheduler_.tick_count());
    o.put<std::uint8_t>(static_cast<std::uint8_t>(w.outcome_));

    // v5: grid dims in BLOCKS + total cell count, written straight from the
    // live grid (belt-and-braces against loading a save onto the wrong map),
    // and the mid-week tick progress so a reload resumes at the same point of
    // the week instead of restarting the weekly countdown. v6: the week
    // length that progress was measured against (loads remap by fraction).
    o.put<std::uint32_t>(w.grid_ ? w.grid_->width() : 0u);
    o.put<std::uint32_t>(w.grid_ ? w.grid_->height() : 0u);
    o.put<std::uint32_t>(w.grid_ ? static_cast<std::uint32_t>(w.grid_->cell_count()) : 0u);
    o.put<std::uint32_t>(static_cast<std::uint32_t>(
        w.scheduler_.tick_count() - w.week_tick_base_));
    o.put<std::uint32_t>(w.ticks_per_week_);

    // v24: the GENERATION IDENTITY (see the kVersion ledger) — the human
    // gang's display name + the per-gang boot-seeded garage-car counts,
    // header-resident so peek_generation_identity can hand them to the
    // "New City #<seed>" regeneration chain BEFORE the body parses.
    {
        std::string leader;
        for (const GangDef& g : w.gangs_)
            if (g.human) { leader = g.name; break; }
        const std::uint8_t llen = static_cast<std::uint8_t>(
            std::min<std::size_t>(leader.size(), 255));
        o.put<std::uint8_t>(llen);
        o.raw(leader.data(), llen);
        // The count is by the gang each car was SEEDED for, read
        // off its id (DrivingSystem::seed_gang_garages: 0xFDA00000 + 16 *
        // gang + the running count of garage cars seeded before it, in
        // store order), not by Entity::gang. The elimination sweep sets
        // gang = -1 on every entity of a fallen gang, its cars included:
        // counted by gang the vector then read 0, the rebuild seeded the
        // floor of 2, and every save written after an elimination was
        // refused. (The ambient cars share the tag and the source; they
        // carry no id of the pattern and no gang, and count for nobody.)
        std::array<std::uint8_t, 4> garage{};
        std::uint32_t seeded = 0;   // the garage cars met so far
        for (const Entity& e : w.entities_.all()) {
            if (e.kind != EntityKind::Vehicle || e.raw_tag != 13 ||
                e.source_section != DrivingSystem::kSeedSource)
                continue;
            const std::uint32_t low = e.id - 0xFDA00000u;
            int g = e.gang;   // an id off the seeder's pattern: as before
            if (e.id >= 0xFDA00000u && low < 0x100u) {
                if (low >= seeded && (low - seeded) % 16u == 0)
                    g = static_cast<int>((low - seeded) / 16u);
                ++seeded;
            }
            if (g >= 0 && g < 4 && garage[static_cast<std::size_t>(g)] < 255)
                ++garage[static_cast<std::size_t>(g)];
        }
        for (int g = 0; g < 4; ++g)
            o.put<std::uint8_t>(garage[static_cast<std::size_t>(g)]);
        // v62: the session's two knobs and the generator's
        // inputs, header-resident for the same reason. No save carried them:
        // a load ran on whatever the menu showed at the time, and a
        // generated city was rebuilt from that menu too.
        const auto byte_of = [](int v) {
            return static_cast<std::uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v);
        };
        const int pct = w.economy_strength_;
        o.put<std::uint16_t>(static_cast<std::uint16_t>(pct < 0 ? 0 : pct > 0xFFFF ? 0xFFFF : pct));
        o.put<std::uint8_t>(byte_of(w.victory_.opponents_ai));
        o.put<std::uint8_t>(byte_of(w.victory_.economy_strength));
        o.put<std::int32_t>(static_cast<std::int32_t>(w.victory_.starting_cash));
        o.put<std::uint8_t>(byte_of(w.victory_.starting_hoods));
    }
    // v88 (B): the human command's New Game blob identity (W5.4 (a)), header-resident
    // for the regeneration: {u8 len, forename, u8 len, nickname, u8 len, surname, u8 female,
    // u8 ethnic} off the human's designated boss (empty strings: an unnamed blob).
    {
        const Entity* hc = nullptr;
        for (std::size_t g = 0; g < w.gangs_.size() && g < 4; ++g)
            if (w.gangs_[g].human) {
                const std::uint32_t b1 = w.gang_boss_index1_[g];
                if (b1 > 0 && b1 <= w.entities_.all().size()) hc = &w.entities_.all()[b1 - 1];
                break;
            }
        const bool named = hc && (!hc->name_first.empty() || !hc->name_last.empty());
        const auto put_s = [&o](const std::string& v) {
            const std::uint8_t n = static_cast<std::uint8_t>(std::min<std::size_t>(v.size(), 255));
            o.put<std::uint8_t>(n);
            o.raw(v.data(), n);
        };
        put_s(named ? hc->name_first : std::string());
        put_s(named ? hc->name_nick : std::string());
        put_s(named ? hc->name_last : std::string());
        o.put<std::uint8_t>(named && hc->gender == 2 ? 1 : 0);
        o.put<std::uint8_t>(named ? hc->ethnic : 0);
    }

    mk("hdr_meta");
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.gangs_.size()));
    for (const GangDef& g : w.gangs_) o.put<std::int64_t>(g.cash);
    // v5: gang display names (the human one carries the player's chosen
    // leader name — previously lost on load, leaking the scenario default).
    for (const GangDef& g : w.gangs_) {
        const std::uint8_t len =
            static_cast<std::uint8_t>(std::min<std::size_t>(g.name.size(), 255));
        o.put<std::uint8_t>(len);
        o.raw(g.name.data(), len);
    }

    mk("hdr");
    // Runtime-appended entities: hires (source_section 0xFF) AND weekly
    // population spawns (0xFE judges/attorneys/staff). Their full identity is
    // serialized in STORE ORDER so the loader can drop the live cohort and
    // recreate the saved one exactly — the per-entity motion records that
    // follow are positional (index order), so the store must match the save
    // even when weeks rolled between save and load (v5; v2..4 only carried
    // the 0xFF hires and failed count validation after a population pass).
    const auto& ents = w.entities_.all();
    std::uint32_t rt_n = 0;
    for (const Entity& e : ents)
        if (e.source_section >= 0xFE) ++rt_n;
    o.put<std::uint32_t>(rt_n);
    for (const Entity& e : ents) {
        if (e.source_section < 0xFE) continue;
        o.put<std::uint8_t>(e.source_section);   // v5 (v2..4 had no tag here)
        o.put<std::uint8_t>(e.raw_tag);          // v5
        o.put<std::uint32_t>(e.id);
        o.put<std::int32_t>(e.gang);
        o.put<std::uint16_t>(e.sprite_row);
        o.put<std::uint8_t>(e.stealth);
        o.put<std::uint8_t>(e.intimidation);
        o.put<std::uint8_t>(e.firearms);
        o.put<std::uint16_t>(e.wage);
        for (int i = 0; i < 4; ++i)              // v10: police stat quartet
            o.put<std::uint8_t>(e.police_stats[static_cast<std::size_t>(i)]);
    }

    o.put<std::uint32_t>(static_cast<std::uint32_t>(ents.size()));
    for (const Entity& e : ents) {
        o.put<std::uint16_t>(e.fine_col);
        o.put<std::uint16_t>(e.fine_row);
        o.put<std::int8_t>(e.sub_x);
        o.put<std::int8_t>(e.sub_y);
        o.put<std::uint8_t>(e.facing);
        o.put<std::uint8_t>(e.frame);
        o.put<std::uint8_t>(e.anim_id);
        o.put<std::uint8_t>(e.anim_set);
        o.put<std::uint8_t>(e.action);
        o.put<std::uint8_t>(e.alive ? 1 : 0);
        o.put<std::uint16_t>(e.wage);
        o.put<std::int32_t>(e.gang);
        o.put<std::int32_t>(e.till);   // v3
        // v4: justice state.
        o.put<std::int16_t>(e.suspicion);
        o.put<std::uint8_t>(e.loyalty);
        o.put<std::uint8_t>(static_cast<std::uint8_t>((e.wanted ? 1 : 0) |
                                                      (e.arrested ? 2 : 0) |
                                                      (e.custody ? 4 : 0)));
        o.put<std::uint8_t>(e.jail_weeks);
    }

    mk("entities");
    // Master business cells' runtime money state.
    std::vector<std::pair<std::uint32_t, const Cell*>> biz;
    if (w.grid_) {
        const auto& cells = w.grid_->cells();
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const Cell& c = cells[i];
            if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF)
                biz.push_back({static_cast<std::uint32_t>(i), &c});
        }
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(biz.size()));
    for (const auto& [idx, c] : biz) {
        o.put<std::uint32_t>(idx);
        o.put<std::int32_t>(c->biz_till);
        o.put<std::int16_t>(c->biz_profit);
        o.put<std::uint8_t>(c->biz_trend);
        o.put<std::uint8_t>(c->closed_weeks);
        // v3: racket + runner + contraband runtime state.
        o.put<std::int8_t>(c->racket_gang);
        o.put<std::uint8_t>(c->racket_level);
        o.put<std::uint32_t>(c->biz_prot_demand);
        o.put<std::int8_t>(c->runner_gang);
        o.put<std::uint32_t>(c->runner_entity);
        o.put<std::uint16_t>(c->biz_weeks_owned);
        o.put<std::uint16_t>(c->biz_stock_liquor);
        o.put<std::uint16_t>(c->biz_stock_stolen);
        o.put<std::uint16_t>(c->biz_stock_cfeit);
        // v7: construction-works machine state (17_lot_development).
        o.put<std::uint8_t>(c->works_weeks);
        o.put<std::uint8_t>(c->works_state);
        o.put<std::uint8_t>(static_cast<std::uint8_t>((c->works_funded ? 1 : 0) |
                                                      (c->works_marked ? 2 : 0)));
        o.put<std::uint32_t>(c->works_pool);
    }

    mk("biz");
    const std::uint32_t econ_n =
        w.econ_state_ ? static_cast<std::uint32_t>(w.econ_state_->records.size()) : 0;
    o.put<std::uint32_t>(econ_n);
    if (w.econ_state_) {
        for (const auto& r : w.econ_state_->records) {
            o.put<std::int32_t>(r.city_capacity);
            o.put<std::int32_t>(r.number_present);
            o.put<std::int8_t>(r.cc_trend_state);
            o.put<std::int8_t>(r.cc_last_delta);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.econ_state_->illegal_records.size()));
        for (const auto& r : w.econ_state_->illegal_records)
            o.put<std::int32_t>(r.number_present);
    } else {
        o.put<std::uint32_t>(0);
    }

    mk("econ");
    // ---- v2 tail: hire pool, history, relations, armories ------------------
    // The rolled hire pool is retired. Its fields stay in the format (no
    // bump): every site writes World::legacy_hire_pool_n_ placeholder records, 0 in play (a
    // test sets it to write a pre- image), and the loader reads and drops them.
    o.put<std::uint32_t>(w.legacy_hire_pool_n_);
    for (std::uint32_t k = 0; k < w.legacy_hire_pool_n_; ++k) {
        static constexpr char kName[] = "Legacy";
        o.put<std::uint8_t>(static_cast<std::uint8_t>(sizeof(kName) - 1));
        o.raw(kName, sizeof(kName) - 1);
        o.put<std::uint8_t>(0);    // rank
        o.put<std::uint16_t>(0);   // wage
        o.put<std::uint16_t>(0);   // price
        o.put<std::uint8_t>(0);    // stealth
        o.put<std::uint8_t>(0);    // intimidation
        o.put<std::uint8_t>(0);    // firearms
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.history_.size()));
    for (const WeekStat& s : w.history_) {
        o.put<std::uint32_t>(s.week);
        o.put<std::int64_t>(s.gross);
        o.put<std::int64_t>(s.costs);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(s.gang_cash.size()));
        for (long long v : s.gang_cash) o.put<std::int64_t>(v);
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.relations_.size()));
    for (std::int8_t r : w.relations_) o.put<std::int8_t>(r);
    // The interior armory block stays the LEGACY 6-slot layout (interior
    // blocks are version-invariant for the restamped-legacy load
    // contract); the rows 6..9 ride the v22 tail.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.gangs_.size() * 6));
    for (std::size_t g = 0; g < w.gangs_.size(); ++g)
        for (std::size_t s = 0; s < 6; ++s)
            o.put<std::int32_t>(
                (g + 1) * static_cast<std::size_t>(World::kArmorySlots) <=
                        w.armories_.size()
                    ? w.armories_[g * static_cast<std::size_t>(
                                          World::kArmorySlots) +
                                  s]
                    : 0);

    mk("pool_hist");
    // ---- v3 tail: illegal-premises slots ------------------------------------
    std::vector<std::pair<std::uint32_t, const CellPremises*>> prem;
    if (w.grid_) {
        const auto& cells = w.grid_->cells();
        for (std::size_t i = 0; i < cells.size(); ++i)
            if (cells[i].premises)
                prem.push_back({static_cast<std::uint32_t>(i), &*cells[i].premises});
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(prem.size()));
    for (const auto& [idx, p] : prem) {
        o.put<std::uint32_t>(idx);
        o.put<std::uint8_t>(p->ill_type);
        o.put<std::uint8_t>(p->size);
        o.put<std::uint8_t>(p->trend);
        o.put<std::uint8_t>(p->status);
        o.put<std::uint8_t>(p->count);
        o.put<std::int16_t>(p->profit);
        o.put<std::int16_t>(p->last_profit);
        o.put<std::int16_t>(p->income);
        o.put<std::int16_t>(p->costs);
        o.put<std::uint16_t>(p->liquor);
        o.put<std::uint16_t>(p->stolen);
        o.put<std::uint16_t>(p->cfeit);
        o.put<std::uint32_t>(p->pool);
        o.put<std::int8_t>(p->owner_gang);
        o.put<std::uint8_t>(p->suspicion);   // v7
    }

    mk("premises");
    // v3: churn patch list — cells whose CLASS changed at runtime (develop/
    // demolition). The fresh grid comes from the scenario, so these must be
    // replayed structurally; money fields ride the master records above.
    const auto& churn = w.grid_ ? w.grid_->churn_log()
                                : std::vector<std::uint32_t>{};
    o.put<std::uint32_t>(static_cast<std::uint32_t>(churn.size()));
    if (w.grid_) {
        const auto& cells = w.grid_->cells();
        for (std::uint32_t idx : churn) {
            const Cell& c = cells[idx];
            o.put<std::uint32_t>(idx);
            o.put<std::uint8_t>(c.type);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(c.cls));
            o.put<std::uint8_t>(c.kind_code);
            o.put<std::uint8_t>(c.biz_kind);
            o.put<std::uint8_t>(c.biz_size);
            o.put<std::uint8_t>(c.closed_weeks);
            o.put<std::uint16_t>(c.master_col);
            o.put<std::uint16_t>(c.master_row);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(
                c.levels.size() > 255 ? 255 : c.levels.size()));
        }
    }

    mk("churn");
    // ---- v4 tail: gang diplomacy + crime events ------------------------------
    for (const GangDef& g : w.gangs_) {
        for (int i = 0; i < 4; ++i) o.put<std::uint8_t>(g.hostility[i]);
        for (int i = 0; i < 4; ++i) o.put<std::uint8_t>(g.hostility_snapshot[i]);
        for (int i = 0; i < 4; ++i) o.put<std::uint8_t>(g.stance[i]);
        for (int i = 0; i < 7; ++i) o.put<std::uint8_t>(g.profile[i]);
    }
    mk("diplo");
    const auto& crimes = w.justice_.crimes();
    o.put<std::uint32_t>(static_cast<std::uint32_t>(crimes.size()));
    for (const CrimeEvent& c : crimes) {
        o.put<std::uint32_t>(c.serial);
        o.put<std::uint8_t>(c.order_type);
        o.put<std::uint8_t>(static_cast<std::uint8_t>(c.state));
        o.put<std::int32_t>(c.suspicion);
        o.put<std::int32_t>(c.grace);
        o.put<std::int32_t>(c.gang);
        o.put<std::uint16_t>(c.col);
        o.put<std::uint16_t>(c.row);
        o.put<std::int32_t>(c.court_weeks);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(c.suspects.size()));
        for (std::uint32_t s : c.suspects) o.put<std::uint32_t>(s);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(c.witnesses.size()));
        for (std::uint32_t s : c.witnesses) o.put<std::uint32_t>(s);
    }
    o.put<std::uint8_t>(w.boss_convicted_ ? 1 : 0);

    mk("crimes");
    // ---- v5 tail: camera snapshot -------------------------------------------
    o.put<std::uint8_t>(view && view->present ? 1 : 0);
    if (view && view->present) {
        o.put<float>(view->x);
        o.put<float>(view->y);
        o.put<float>(view->zoom);
    }

    mk("camera");
    // ---- v7 tail: gang money ledgers + depot stage arrays -------------------
    for (const GangDef& g : w.gangs_) {
        const GangLedger& l = g.ledger;
        o.put<std::int64_t>(l.legal_income);
        o.put<std::int64_t>(l.illegal_income);
        o.put<std::int64_t>(l.sales_income);
        o.put<std::int64_t>(l.wages_paid);
        o.put<std::int64_t>(l.purchases_paid);
        o.put<std::int64_t>(l.protection_paid);
        o.put<std::int64_t>(l.setup_paid);
        o.put<std::int64_t>(l.launder_pool);
        o.put<std::int64_t>(l.ai_budget);
        o.put<std::uint8_t>(l.pay_level);
        const GangDepot& d = g.depot;
        o.put<std::uint16_t>(d.col);
        o.put<std::uint16_t>(d.row);
        for (int k = 0; k < 3; ++k) o.put<std::int32_t>(d.fresh[k]);
        for (int k = 0; k < 3; ++k) o.put<std::int32_t>(d.carry[k]);
        for (int k = 0; k < 3; ++k) o.put<std::int32_t>(d.inbox[k]);
        for (int k = 0; k < 3; ++k) o.put<std::int32_t>(d.aged[k]);
        for (int k = 0; k < 3; ++k) o.put<std::int32_t>(d.for_sale[k]);
        o.put<std::int64_t>(d.delivered);
    }

    mk("ledgers");
    // ---- v8 tail: fire system ------------------------------------------------
    // Runtime appearance records: the exact level stacks for every cell whose
    // look/fire state changed at runtime (churned develops, state-3 re-rolls,
    // burning cells). The v3 churn loader only restores level COUNTS; these
    // records rewrite the arrays byte-exactly (applied after it on load).
    {
        std::vector<std::uint32_t> fire_cells;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            fire_cells = w.grid_->churn_log();
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const Cell& c = cells[i];
                if (c.fire_flags == 0 && c.tile_skip_mask == 0) continue;
                const auto idx = static_cast<std::uint32_t>(i);
                bool logged = false;
                for (std::uint32_t x : fire_cells)
                    if (x == idx) { logged = true; break; }
                if (!logged) fire_cells.push_back(idx);
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(fire_cells.size()));
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::uint32_t idx : fire_cells) {
                const Cell& c = cells[idx];
                o.put<std::uint32_t>(idx);
                o.put<std::uint8_t>(c.fire_flags);
                o.put<std::uint8_t>(c.tile_skip_mask);
                o.put<std::uint16_t>(c.word_0c);
                o.put<std::uint16_t>(c.def_tile_lo);
                o.put<std::uint16_t>(c.def_tile_hi);
                const auto n = static_cast<std::uint8_t>(
                    c.levels.size() > 255 ? 255 : c.levels.size());
                o.put<std::uint8_t>(n);
                for (std::uint8_t k = 0; k < n; ++k) {
                    o.put<std::uint16_t>(c.levels[k]);
                    o.put<std::uint8_t>(
                        k < c.level_lifts.size() ? c.level_lifts[k] : 0);
                }
            }
        }
        // Live projectiles (planted bombs keep ticking across a reload).
        // The i32 is T (+0x20) since v32 (the countdown before); the flight
        // state rides the v32 tail.
        const auto& projs = w.fire_.projectiles();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(projs.size()));
        for (const Projectile& p : projs) {
            o.put<std::uint8_t>(p.kind);
            o.put<std::uint16_t>(p.col);
            o.put<std::uint16_t>(p.row);
            o.put<std::int8_t>(p.sub_x);
            o.put<std::int8_t>(p.sub_y);
            o.put<std::int32_t>(p.fuse);
            o.put<std::uint32_t>(p.owner_index1);
            o.put<std::uint8_t>(p.sprite);
            o.put<std::uint8_t>(p.armed ? 1 : 0);
        }
    }

    mk("fire");
    // ---- v9 tail: deep justice (04 parity) -----------------------------------
    {
        // Per-crime case-phase fields, parallel to the v4 crime list (keyed
        // by serial for safety against count drift).
        const auto& crimes9 = w.justice_.crimes();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(crimes9.size()));
        for (const CrimeEvent& c : crimes9) {
            o.put<std::uint32_t>(c.serial);
            o.put<std::uint8_t>(c.owner);
            o.put<std::uint8_t>(c.cop_victim ? 1 : 0);
            o.put<std::int32_t>(c.investigator_skill);
            o.put<std::int32_t>(c.investigation_weeks);
            o.put<std::uint32_t>(c.judge_index1);
            o.put<std::uint32_t>(c.attorney_index1);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(c.jurors.size()));
            for (std::uint32_t j : c.jurors) o.put<std::uint32_t>(j);
            for (int g = 0; g < 4; ++g) o.put<std::int16_t>(c.favor[g]);
        }
        // Court-case records (city+0x6F20).
        const auto& cases9 = w.justice_.court_cases();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(cases9.size()));
        for (const CourtCase& cc : cases9) {
            o.put<std::uint8_t>(cc.state);
            o.put<std::uint8_t>(cc.timer);
            o.put<std::uint8_t>(cc.docket);
            o.put<std::uint8_t>(cc.verdict);
            o.put<std::uint32_t>(cc.crime_serial);
        }
        // Dept favor + FBI op/pressure tables + serial counter.
        for (int g = 0; g < 4; ++g) o.put<std::int16_t>(w.justice_.dept_favor()[g]);
        for (int g = 0; g < 4; ++g) {
            o.put<std::uint8_t>(w.justice_.fbi().ops[g].kind);
            o.put<std::int32_t>(w.justice_.fbi().ops[g].value);
            o.put<std::int32_t>(w.justice_.fbi().pressure[g]);
        }
        o.put<std::uint32_t>(w.justice_.next_serial());
        // Per-entity justice flags (positional, matches the entity count
        // already validated by the main pass).
        for (const Entity& e : ents) {
            o.put<std::uint8_t>(static_cast<std::uint8_t>(
                (e.convicted ? 1 : 0) | (e.arrest_on_sight ? 2 : 0)));
            o.put<std::uint8_t>(e.cop_kills);
            for (int g = 0; g < 4; ++g) o.put<std::uint8_t>(e.official_favor[g]);
            o.put<std::uint8_t>(e.week_order_mode);
            o.put<std::uint32_t>(e.crew_leader_index1);
        }
        // Per-gang retained specials + planner masks.
        for (const GangDef& g : w.gangs_) {
            o.put<std::uint32_t>(g.accountant_index1);
            o.put<std::uint32_t>(g.attorney_index1);
            o.put<std::uint32_t>(g.failed_kinds);
            o.put<std::uint8_t>(g.need_vehicles ? 1 : 0);
            o.put<std::int32_t>(g.armory_budget);
            o.put<std::int32_t>(g.garage_vehicles);
            for (int i = 0; i < 4; ++i) o.put<std::uint8_t>(g.stance_aggr[i]);
        }
    }

    mk("justice9");
    // ---- v12 tail: pre-week planning phase + held plans ----------------------
    // The phase byte (Working/Planning) and each gang's booked week orders.
    // A save taken inside the planning window reloads INTO that window with
    // the plan intact (the begin-week commit still pending).
    o.put<std::uint8_t>(static_cast<std::uint8_t>(w.phase_));
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.gangs_.size()));
    static const WeekPlan kEmptyPlan;
    for (std::size_t g = 0; g < w.gangs_.size(); ++g) {
        const WeekPlan& p =
            g < w.week_plans_.size() ? w.week_plans_[g] : kEmptyPlan;
        o.put<std::uint32_t>(static_cast<std::uint32_t>(p.entries.size()));
        for (const CapturedOrder& c : p.entries) {
            o.put<std::uint32_t>(c.unit_index1);
            put_order(o, c.order);
        }
    }

    mk("plans");
    // ---- v13 tail: sim continuity ------------------------------------
    // A. RNG stream + heavy-phase alternator.
    {
        std::uint64_t rs = 0;
        const bool has_rng = w.rng_ && w.rng_->capture_state(rs);
        o.put<std::uint8_t>(has_rng ? 1 : 0);
        if (has_rng) o.put<std::uint64_t>(rs);
    }
    o.put<std::uint8_t>(w.heavy_phase_ ? 1 : 0);

    mk("rng");
    // B. Sim telemetry (the weekly digest row + lifetime counters).
    {
        const SimTelemetry& t = w.telemetry_;
        o.put<std::int64_t>(t.kills);
        o.put<std::int64_t>(t.arrests);
        o.put<std::int64_t>(t.convictions);
        o.put<std::int64_t>(t.fires);
        o.put<std::int64_t>(t.rackets_won);
        o.put<std::int32_t>(t.wk_kills);
        o.put<std::int32_t>(t.wk_arrests);
        o.put<std::int32_t>(t.wk_convictions);
        o.put<std::int32_t>(t.wk_fires);
        o.put<std::int32_t>(t.wk_rackets);
        o.put<std::int32_t>(t.wk_drafts);
        o.put<std::int32_t>(t.wk_crew_drops);
    }

    mk("telemetry");
    // C. Politics + the go-straight/boss latches.
    for (int g = 0; g < 4; ++g) {
        o.put<std::int64_t>(w.politics_.tax_due[g]);
        o.put<std::int64_t>(w.politics_.tax_paid[g]);
        o.put<std::uint8_t>(w.politics_.tax_evading[g] ? 1 : 0);
        o.put<std::uint8_t>(w.politics_.campaigning[g] ? 1 : 0);
        o.put<std::int64_t>(w.politics_.campaign_spend[g]);
        o.put<std::uint8_t>(w.politics_.straight[g] ? 1 : 0);
    }
    o.put<std::int32_t>(w.politics_.mayor_gang);
    o.put<std::int32_t>(w.straight_weeks_);
    o.put<std::uint32_t>(w.prev_human_crimes_);
    o.put<std::uint8_t>(static_cast<std::uint8_t>((w.boss_chair_ ? 1 : 0) |
                                                  (w.lost_election_ ? 2 : 0)));
    o.put<std::uint32_t>(w.human_boss_index1_);
    for (int g = 0; g < 4; ++g) o.put<std::uint32_t>(w.gang_boss_index1_[g]);

    mk("politics");
    // D. Last-week report block (newspaper/accountant page data source).
    {
        const WeeklyReport& r = w.last_week_;
        o.put<std::uint32_t>(r.week);
        o.put<std::int32_t>(r.businesses);
        o.put<std::int64_t>(r.gross_income);
        o.put<std::int64_t>(r.running_costs);
        o.put<std::int64_t>(r.net);
        o.put<std::int32_t>(r.premises);
        o.put<std::int64_t>(r.illegal_income);
        o.put<std::int64_t>(r.illegal_costs);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(r.gang_net.size()));
        for (long v : r.gang_net) o.put<std::int64_t>(v);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(r.gang_ledgers.size()));
        for (const GangLedger& l : r.gang_ledgers) {
            o.put<std::int64_t>(l.legal_income);
            o.put<std::int64_t>(l.illegal_income);
            o.put<std::int64_t>(l.sales_income);
            o.put<std::int64_t>(l.wages_paid);
            o.put<std::int64_t>(l.purchases_paid);
            o.put<std::int64_t>(l.protection_paid);
            o.put<std::int64_t>(l.setup_paid);
            o.put<std::int64_t>(l.levy_base);
            o.put<std::int64_t>(l.levy_taken);
            o.put<std::int64_t>(l.ai_budget);
            o.put<std::int64_t>(l.launder_pool);
            o.put<std::uint8_t>(l.pay_level);
        }
    }

    mk("report");
    // E. Per-entity v13 fields (positional over the SAME store order as the
    // main pass): raw_tag (meetings promote/demote, succession crowns),
    // escort links, the vehicle triple, and the patrol-area bitmap (weekly
    // formers hand out synthetic beats).
    for (const Entity& e : ents) {
        o.put<std::uint8_t>(e.raw_tag);
        o.put<std::uint32_t>(e.escort_officer);
        o.put<std::uint8_t>(e.aboard ? 1 : 0);
        o.put<std::uint32_t>(e.vehicle_index1);
        o.put<std::uint32_t>(e.driver_index1);
        const Entity::PatrolArea* pa = e.patrol_area.get();
        o.put<std::uint8_t>(pa && !pa->bits.empty() ? 1 : 0);
        if (pa && !pa->bits.empty()) {
            o.put<std::uint32_t>(pa->w);
            o.put<std::uint32_t>(pa->h);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(pa->bits.size()));
            o.raw(pa->bits.data(), pa->bits.size());
        }
    }

    mk("ent_v13");
    // F. Grid runtime planes: land value (fire burn-out, sabotage, churn
    // rescale), block claims (extort spiral-claim), protection tiers,
    // develop zones, and the per-business occupier-attitude records.
    if (w.grid_) {
        const auto& cells = w.grid_->cells();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(cells.size()));
        for (const Cell& c : cells) o.put<std::uint8_t>(c.land_value);
        mk("plane_lv");
        const std::uint32_t blocks = w.grid_->width() * w.grid_->height();
        o.put<std::uint32_t>(blocks);
        for (std::uint32_t br = 0; br < w.grid_->height(); ++br)
            for (std::uint32_t bc = 0; bc < w.grid_->width(); ++bc) {
                const auto* cl = w.grid_->block_claims(bc, br);
                const auto* pr = w.grid_->block_prot_levels(bc, br);
                for (int g = 0; g < 4; ++g)
                    o.put<std::uint8_t>(cl ? (*cl)[static_cast<std::size_t>(g)] : 0);
                for (int g = 0; g < 4; ++g)
                    o.put<std::uint8_t>(pr ? (*pr)[static_cast<std::size_t>(g)] : 2);
                o.put<std::uint32_t>(w.grid_->block_zone(
                    static_cast<std::size_t>(br) * w.grid_->width() + bc));
            }
        mk("plane_blocks");
        // Occupier attitudes / backlog / occupied — every cell the executors
        // can drift lives in the master-business list (same enumeration as
        // the money records above).
        o.put<std::uint32_t>(static_cast<std::uint32_t>(biz.size()));
        for (const auto& [idx, c] : biz) {
            o.put<std::uint32_t>(idx);
            for (int g = 0; g < 4; ++g) o.put<std::uint8_t>(c->occ_hostility[g]);
            for (int g = 0; g < 4; ++g) o.put<std::uint8_t>(c->occ_fear[g]);
            o.put<std::uint16_t>(c->biz_backlog);
            o.put<std::uint8_t>(c->occupied);
        }
    } else {
        o.put<std::uint32_t>(0);
        o.put<std::uint32_t>(0);
        o.put<std::uint32_t>(0);
    }

    mk("planes");
    // G. Police department: station registry, duty map (sorted by entity
    // index — the map itself is only ever key-looked-up or summed), pulled
    // shepherd list (verbatim order).
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.police_stations_.size()));
    for (const auto& st : w.police_stations_) {
        o.put<std::uint16_t>(st.col);
        o.put<std::uint16_t>(st.row);
        o.put<std::int32_t>(st.baseline);
    }
    {
        std::vector<std::pair<std::uint32_t, World::PoliceDuty>> duty(
            w.police_duty_.begin(), w.police_duty_.end());
        std::sort(duty.begin(), duty.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        o.put<std::uint32_t>(static_cast<std::uint32_t>(duty.size()));
        for (const auto& [idx, d] : duty) {
            o.put<std::uint32_t>(idx);
            o.put<std::int8_t>(d.role);
            o.put<std::int16_t>(d.station);
            o.put<std::uint8_t>(d.authored ? 1 : 0);
        }
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.police_pulled_.size()));
    for (std::uint32_t p : w.police_pulled_) o.put<std::uint32_t>(p);

    mk("police");
    // H. The active order book: per-slot queue + executor scratch. Slots are
    // written in live vector order (== entity order — bind() builds them
    // that way and runtime growth only appends).
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.slots_.size()));
    for (const auto& s : w.orders_.slots_) {
        o.put<std::uint32_t>(s.entity_index);
        o.put<std::uint16_t>(s.anchor_col);
        o.put<std::uint16_t>(s.anchor_row);
        o.put<std::uint8_t>(s.leg_active ? 1 : 0);
        o.put<std::uint8_t>(s.fire_cooldown);
        o.put<std::uint16_t>(s.chase_col);
        o.put<std::uint16_t>(s.chase_row);
        o.put<std::uint8_t>(s.phase);
        o.put<std::uint16_t>(s.wait_ticks);
        o.put<std::uint16_t>(s.hold_ticks);
        o.put<std::uint32_t>(s.served_mask);
        o.put<std::uint8_t>(s.scan_count);
        const Order* cur = s.q.current();
        o.put<std::uint8_t>(cur ? 1 : 0);
        if (cur) put_order(o, *cur);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(s.q.pending().size()));
        for (const Order& od : s.q.pending()) put_order(o, od);
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.abductions_.size()));
    for (const Abduction& a : w.orders_.abductions_) {
        o.put<std::uint32_t>(a.captor_index1);
        o.put<std::uint32_t>(a.captive_index1);
        // (the action/weeks pair rides the v22 TAIL — see above)
    }

    mk("orders");
    // I. Live crew meetings (mid-muster saves resume with their captured
    // week orders instead of losing them).
    o.put<std::uint32_t>(w.meetings_.next_id_);
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.meetings_.meetings_.size()));
    for (const Meeting& m : w.meetings_.meetings_) {
        o.put<std::uint32_t>(m.id);
        o.put<std::int32_t>(m.gang);
        o.put<std::uint16_t>(m.anchor_col);
        o.put<std::uint16_t>(m.anchor_row);
        o.put<std::uint32_t>(m.host_index1);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(m.en_route.size()));
        for (std::uint32_t v : m.en_route) o.put<std::uint32_t>(v);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(m.arrived.size()));
        for (std::uint32_t v : m.arrived) o.put<std::uint32_t>(v);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(m.captured.size()));
        for (const CapturedOrder& c : m.captured) {
            o.put<std::uint32_t>(c.unit_index1);
            put_order(o, c.order);
        }
        o.put<std::uint8_t>(m.max_crew);
        o.put<std::uint8_t>(m.done ? 1 : 0);
        o.put<std::int32_t>(m.ticks);
    }

    mk("meetings");
    // J. Ambient agent layers, in live vector order (the per-tick RNG draw
    // sequence follows these vectors; runtime growth only appends, so the
    // live order is the entity order both sides of a round-trip).
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.movement_.states_.size()));
    for (const auto& s : w.movement_.states_) {
        o.put<std::uint32_t>(s.entity_index);
        o.put<std::uint8_t>(static_cast<std::uint8_t>(s.mode));
        o.put<std::int32_t>(s.idle_ticks);
        o.put<std::int8_t>(static_cast<std::int8_t>(s.dx));
        o.put<std::int8_t>(static_cast<std::int8_t>(s.dy));
        o.put<std::uint16_t>(s.target_col);
        o.put<std::uint16_t>(s.target_row);
        o.put<std::int32_t>(s.frame_accum);
        o.put<std::uint8_t>(static_cast<std::uint8_t>(
            (s.directed ? 1 : 0) | (s.done ? 2 : 0) | (s.arrived ? 4 : 0) |
            (s.controlled ? 8 : 0) | ((s.hold_restore & 3) << 4)));
        o.put<std::uint16_t>(s.dest_col);
        o.put<std::uint16_t>(s.dest_row);
        o.put<std::uint8_t>(s.repath);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(s.path.size()));
        for (std::uint32_t v : s.path) o.put<std::uint32_t>(v);
    }
    mk("move_states");
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.civilians_.civs_.size()));
    for (const auto& c : w.civilians_.civs_) {
        o.put<std::uint32_t>(c.entity_index);
        o.put<std::uint8_t>(static_cast<std::uint8_t>(c.mode));
        o.put<std::uint8_t>(c.yielded ? 1 : 0);
        o.put<std::int32_t>(c.rest_ticks);
        o.put<std::uint16_t>(c.building_col);
        o.put<std::uint16_t>(c.building_row);
    }
    mk("civs");
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.traffic_.cars_.size()));
    for (const auto& car : w.traffic_.cars_) {
        o.put<std::uint32_t>(car.entity_index);
        o.put<std::uint16_t>(car.col);
        o.put<std::uint16_t>(car.row);
        o.put<std::int8_t>(static_cast<std::int8_t>(car.dx));
        o.put<std::int8_t>(static_cast<std::int8_t>(car.dy));
        o.put<std::int8_t>(static_cast<std::int8_t>(car.pend_dx));
        o.put<std::int8_t>(static_cast<std::int8_t>(car.pend_dy));
        o.put<std::int32_t>(car.speed);
        o.put<std::uint16_t>(car.blocked_ticks);
        o.put<std::uint8_t>(car.parked ? 1 : 0);
    }
    mk("cars");
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.driving_.journeys_.size()));
    for (const auto& j : w.driving_.journeys_) {
        o.put<std::uint32_t>(j.person1);
        o.put<std::uint32_t>(j.car1);
        o.put<std::uint16_t>(j.dest_col);
        o.put<std::uint16_t>(j.dest_row);
        o.put<std::uint16_t>(j.park_col);
        o.put<std::uint16_t>(j.park_row);
        o.put<std::uint8_t>(static_cast<std::uint8_t>(j.stage));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(j.route.size()));
        for (std::uint32_t v : j.route) o.put<std::uint32_t>(v);
        o.put<std::int32_t>(j.dwell);
        o.put<std::int32_t>(j.ticks);
    }

    mk("journeys");
    // ---- v14 tail: hostility window + perceived power + skim_kept ------------
    // The rolling hostility EVENT window (gang+0x52C) — the in-flight
    // echo a mid-combat save was dropping (66/104 divergent digest lines
    // over 3 weeks, -01) — plus the perceived-power block
    // (+0x594) so every strategic-AI input rides the save. Per gang, in
    // gang order (count already validated by the header).
    for (const GangDef& g : w.gangs_) {
        for (int wk = 0; wk < 4; ++wk)
            for (int r = 0; r < 4; ++r)
                o.put<std::uint8_t>(
                    g.hostility_window[static_cast<std::size_t>(wk)]
                                      [static_cast<std::size_t>(r)]);
        for (int r = 0; r < 4; ++r) o.put<std::int64_t>(g.perceived_power[r]);
    }
    // rider: person+0x13C pocketed skim (week-scoped;
    // positional over the same store order as the main entity pass).
    for (const Entity& e : ents) o.put<std::int32_t>(e.skim_kept);
    // Week-scoped digest counters the v13 tail missed (QA4 A/B residue —
    // a mid-week load restarted them at zero and the next weekly digest
    // printed "filed 0"/"defections 0" against the continuous run's
    // counts): the justice filings pair and the defection counters.
    o.put<std::int32_t>(w.justice_.filed_since_weekly());
    o.put<std::int32_t>(w.justice_.witnessed_since_weekly());
    o.put<std::int64_t>(w.telemetry_.defections);
    o.put<std::int32_t>(w.telemetry_.wk_defections);

    mk("v14");
    // ---- v15 tail: elimination tombstones (SG4-01) ---------------------------
    // The `active` enable byte + elim_week, per gang in gang order. Every
    // other piece of the collapse already rides earlier tails; without
    // these two the scene-rebuild load topologies resurrect dead gangs.
    for (const GangDef& g : w.gangs_) {
        o.put<std::uint8_t>(g.active ? 1 : 0);
        o.put<std::uint16_t>(g.elim_week);
    }

    mk("v15");
    // ---- v16 tail: the week-scoped remit digest counters ----------------------
    // (SG4-02 observability row, v0.13.48) — the same counters-completion
    // shape as the v14 justice/defection tail: without these an in-session
    // F9 zeroed the row and the replayed week's `remit:` digest
    // under-counted the pre-save span.
    o.put<std::int32_t>(w.telemetry_.wk_collect_serves);
    o.put<std::int32_t>(w.telemetry_.wk_collect_refusals);
    o.put<std::int64_t>(w.telemetry_.wk_collect_take);
    o.put<std::int64_t>(w.telemetry_.wk_shakedown_take);

    mk("v16");
    // ---- v17 tail: live movement transients (SG5-02) --------------------
    // Same vector ORDER as the v13 journey/agent layers (counts re-written
    // for validation): the per-journey stall-watchdog pin + ped-block hold
    // age, and the per-agent kerb-hold flag. See the kVersion ledger above.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.driving_.journeys_.size()));
    for (const auto& j : w.driving_.journeys_) {
        o.put<std::int32_t>(j.pin_col);
        o.put<std::int32_t>(j.pin_row);
        o.put<std::int32_t>(j.pin_since);
        o.put<std::int32_t>(j.held_ticks);
    }
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.movement_.states_.size()));
    for (const auto& s : w.movement_.states_)
        o.put<std::uint8_t>(s.held_now ? 1 : 0);
    // v17b: the works/burn machine on NON-business cells. The v7 works
    // quintet rides the master-BUSINESS records only, so a mid-week save
    // during a residential/municipal burn (arson on homes, civic fires)
    // dropped the countdown: the reloaded world's burn ended on a
    // different week, the state-3 completion re-rolls drew a different
    // RNG count, and the whole post-rollover week forked (the round-5
    // wk-9 fire signature this lane's hash instrument isolated).
    {
        std::vector<std::pair<std::uint32_t, const Cell*>> wx;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const Cell& c = cells[i];
                if (c.is_business() && c.master_col == 0xFFFF &&
                    c.master_row == 0xFFFF)
                    continue;   // the v7 business records already carry it
                if (c.works_weeks == 0 && c.works_state == 0 &&
                    c.works_pool == 0 && !c.works_funded && !c.works_marked)
                    continue;
                wx.push_back({static_cast<std::uint32_t>(i), &c});
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(wx.size()));
        for (const auto& [idx, c] : wx) {
            o.put<std::uint32_t>(idx);
            o.put<std::uint8_t>(c->works_weeks);
            o.put<std::uint8_t>(c->works_state);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(
                (c->works_funded ? 1 : 0) | (c->works_marked ? 2 : 0)));
            o.put<std::uint32_t>(c->works_pool);
        }
    }

    mk("v17");
    // ---- v18 tail: knownness masks (slot) ---------
    // Sparse: only cells with a non-zero mask (fresh Scene1 seeds ~hundreds;
    // played sessions grow with arrivals/scouts). Master + civic cells are
    // the writers' only targets, but the dump is unconditional on the mask
    // so the image can never drop a bit the sim somehow planted.
    {
        std::vector<std::pair<std::uint32_t, std::uint8_t>> km;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].known_mask != 0)
                    km.push_back({static_cast<std::uint32_t>(i),
                                  cells[i].known_mask});
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(km.size()));
        for (const auto& [idx, mask] : km) {
            o.put<std::uint32_t>(idx);
            o.put<std::uint8_t>(mask);
        }
    }

    mk("v18");
    // ---- v19 tail: scheduler speed level (the retail city+0x16D8 byte) -------
    // planning-moment purity: the committed week's per-tick deltas
    // scale by this byte, so it must ride the save like every other input
    // the released week reads (retail serializes the whole city block).
    o.put<std::uint8_t>(
        static_cast<std::uint8_t>(w.scheduler_.speed_level()));

    mk("v19");
    // ---- v20 tail (a): person identity knownness --------------------------------
    // Sparse over the whole store (the v18 cell-mask pattern): only
    // persons a writer actually named carry bits — own-gang knowledge is
    // implied by Entity::identity_known_to, never stored.
    {
        std::vector<std::pair<std::uint32_t, std::uint8_t>> im;
        const auto& all = w.entities_.all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].identity_known_mask != 0)
                im.push_back({static_cast<std::uint32_t>(i) + 1,
                              all[i].identity_known_mask});
        o.put<std::uint32_t>(static_cast<std::uint32_t>(im.size()));
        for (const auto& [idx1, mask] : im) {
            o.put<std::uint32_t>(idx1);
            o.put<std::uint8_t>(mask);
        }
    }
    // ---- v20 tail (b): the police raid-squad registry (city+0x2A8) -------------
    // The id fountain + the stagger-gate clock ride along so a loaded
    // registry pumps on the exact saved phase.
    {
        const auto& squads = w.raid_squads_.squads();
        o.put<std::uint32_t>(w.raid_squads_.next_id());
        o.put<std::uint64_t>(w.raid_squads_.pump_tick());
        o.put<std::uint32_t>(static_cast<std::uint32_t>(squads.size()));
        for (const RaidSquad& sq : squads) {
            o.put<std::uint32_t>(sq.id);
            o.put<std::uint8_t>(sq.stagger);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(sq.phase));
            o.put<std::uint16_t>(sq.target_col);
            o.put<std::uint16_t>(sq.target_row);
            o.put<std::uint16_t>(sq.station_col);
            o.put<std::uint16_t>(sq.station_row);
            o.put<std::int32_t>(sq.target_gang);
            o.put<std::int32_t>(sq.ticks);
            // v21 ride pair (ledger2 row 5): the fleet car + the
            // riding flag ride the registry too, so a mid-ride load RESUMES
            // the ride (the leader's ride journey + the members' aboard
            // flags already round-trip in the v13 order/entity layers).
            o.put<std::uint32_t>(sq.car_index1);
            o.put<std::uint8_t>(sq.riding ? 1 : 0);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(sq.members.size()));
            for (const RaidSquadMember& m : sq.members) {
                o.put<std::uint32_t>(m.index1);
                o.put<std::uint8_t>(m.arrived ? 1 : 0);
            }
        }
    }

    mk("v20");
    // ---- v22 tail (wave 12): mayor channels + race -------------
    for (int g = 0; g < 4; ++g) o.put<std::uint8_t>(w.mayor_.hostility[
        static_cast<std::size_t>(g)]);
    for (int g = 0; g < 4; ++g) o.put<std::uint8_t>(w.mayor_.counter[
        static_cast<std::size_t>(g)]);
    o.put<std::uint8_t>(static_cast<std::uint8_t>(
        (w.politics_.race_active ? 1 : 0) |
        (w.politics_.race_by_death ? 2 : 0)));
    o.put<std::uint32_t>(w.politics_.principal_a_index1);
    o.put<std::uint32_t>(w.politics_.principal_b_index1);
    o.put<std::uint32_t>(w.politics_.mayor_person_index1);
    // Once-a-week stamps + the employed-police books.
    for (int g = 0; g < 4; ++g)
        o.put<std::uint32_t>(w.audit_week1_[static_cast<std::size_t>(g)]);
    for (int g = 0; g < 4; ++g)
        o.put<std::uint32_t>(w.snitch_week1_[static_cast<std::size_t>(g)]);
    for (int g = 0; g < 4; ++g)
        o.put<std::int32_t>(
            w.politics_.employed_police[static_cast<std::size_t>(g)]);
    // Specialist market tags — a parallel array over the v2 hire
    // pool (interior blocks stay byte-stable for restamped-legacy loads).
    o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's tags
    for (std::uint32_t k = 0; k < w.legacy_hire_pool_n_; ++k) o.put<std::uint8_t>(29);
    // Prisoner choices — parallel over the v13 abduction list.
    o.put<std::uint32_t>(
        static_cast<std::uint32_t>(w.orders_.abductions_.size()));
    for (const Abduction& a : w.orders_.abductions_) {
        o.put<std::uint8_t>(a.action);
        o.put<std::uint16_t>(a.weeks_held);
    }
    // The armory rows 6..9 (the interior v2 block keeps the
    // 6-slot legacy layout).
    for (std::size_t g = 0; g < w.gangs_.size(); ++g)
        for (std::size_t s = 6;
             s < static_cast<std::size_t>(World::kArmorySlots); ++s)
            o.put<std::int32_t>(
                (g + 1) * static_cast<std::size_t>(World::kArmorySlots) <=
                        w.armories_.size()
                    ? w.armories_[g * static_cast<std::size_t>(
                                          World::kArmorySlots) +
                                  s]
                    : 0);
    // The lagged stance snapshot (the diplomacy rival arrow).
    for (int g = 0; g < 4; ++g)
        for (int r = 0; r < 4; ++r)
            o.put<std::uint8_t>(w.stance_lagged_[static_cast<std::size_t>(g)]
                                                [static_cast<std::size_t>(r)]);
    // Graph series — parallel over the v2 history ring. Ragged
    // per-entry gang counts (scenario-seeded rows may differ from the
    // sampled rows), so every entry re-writes its own count.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.history_.size()));
    for (const WeekStat& s : w.history_) {
        const auto gn = static_cast<std::uint32_t>(s.gang_power.size());
        o.put<std::uint32_t>(gn);
        for (std::uint32_t g = 0; g < gn; ++g) {
            o.put<std::int64_t>(s.gang_power[g]);
            o.put<std::int64_t>(s.gang_assets[g]);
            o.put<std::int32_t>(s.gang_territory[g]);
            o.put<std::int32_t>(s.gang_manpower[g]);
            o.put<std::int32_t>(s.gang_loyalty[g]);
            o.put<std::int32_t>(s.gang_crimes[g]);
            o.put<std::int32_t>(s.gang_suspicion[g]);
        }
    }

    mk("v22");
    // ---- v23 tail (wave 13): the snitch person identity -------------------
    for (int g = 0; g < 4; ++g) {
        o.put<std::uint8_t>(w.snitch_[static_cast<std::size_t>(g)].quality);
        o.put<std::int16_t>(w.snitch_[static_cast<std::size_t>(g)].hostility);
        o.put<std::int16_t>(w.snitch_[static_cast<std::size_t>(g)].fear);
    }
    mk("v23");
    // ---- v25 tail (wave 16): booked disposals + non-master ownership ------
    // Sparse over all cells (the v18 pattern): an entry for every cell
    // carrying a booked Shut Down / Sell (Cell::pending_disposal — the
    // retail flag-window bits 7/9, settled at the weekly rollover) OR gang
    // ownership the v3 biz section does not ride (the v3 collection is
    // business MASTERS only: type-6 warehouses / type-7 soup kitchens
    // bought through the Buy arms, and the shut-razed gang-owned Lots,
    // all previously lost their runner binding across a save/load).
    {
        std::vector<std::uint32_t> dx;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::size_t i = 0; i < cells.size(); ++i) {
                const Cell& c = cells[i];
                const bool in_biz = c.is_business() &&
                                    c.master_col == 0xFFFF &&
                                    c.master_row == 0xFFFF;
                if (c.pending_disposal() != 0 ||
                    (!in_biz && (c.runner_gang >= 0 || c.runner_entity != 0)))
                    dx.push_back(static_cast<std::uint32_t>(i));
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(dx.size()));
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (const std::uint32_t i : dx) {
                const Cell& c = cells[i];
                o.put<std::uint32_t>(i);
                o.put<std::uint8_t>(c.pending_disposal());   // FLAG-100: the bits
                o.put<std::int8_t>(c.runner_gang);
                o.put<std::uint32_t>(c.runner_entity);
            }
        }
    }
    mk("v25");
    // ---- v26 tail (wave 19): rail mover mid-route state --------------------
    // What a snapshot cannot re-derive: each tram's chosen shuttle direction
    // (the end-flips are history) + its authored line byte, and the viaduct
    // train's state machine (accel/brake ramps + terminal dwell). Geometry
    // rebinds from the grid; carriage lists rebind from the store.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.rail_.trams_.size()));
    for (const auto& t : w.rail_.trams_) {
        o.put<std::uint32_t>(t.entity_index);
        o.put<std::uint8_t>(t.line);
        o.put<std::int8_t>(t.dir);
    }
    o.put<std::uint32_t>(w.rail_.train_.entity_index1);
    o.put<std::uint8_t>(w.rail_.train_.state);
    o.put<std::int16_t>(w.rail_.train_.speed);
    o.put<std::int8_t>(w.rail_.train_.dir);
    o.put<std::uint16_t>(w.rail_.train_.dwell);
    o.put<std::uint16_t>(w.rail_.train_.ramp);
    // W19-2 rider on the same wave-19 bump (the one-bump
    // lesson): the 40 predefined-hood used flags (Hoods.xtx +0x00 — the
    // retail save's section-4 hood_used bytes). Scenario loads re-seed
    // from s4; this tail carries the SESSION's hires on top.
    for (const std::uint8_t f : w.hoods_used_) o.put<std::uint8_t>(f);
    // W19-3 rider (same v26 dialect): the HoF scorer's runtime feeds —
    // per gang two retired i64 words (they carried "lifetime" +1264/+1268
    // sums: retail resets those lanes weekly, so the crime
    // composite now reads the live ledger; written as the dead fields'
    // zeros, ignored on load) + the old attributed kill counter (+1232's
    // session delta; KILL-CREDIT: retail never credits a kill, so it
    // is written as a zero and ignored on load; the authored baselines
    // re-derive from s15 at load) — and the career stamp (retail cmd+2084 GetTickCount id, serialized
    // verbatim row 34; 0 in core-only boots).
    for (std::size_t g = 0; g < 4; ++g) {
        o.put<std::int64_t>(w.hof_lifetime_legal_[g]);
        o.put<std::int64_t>(w.hof_lifetime_illegal_[g]);
        o.put<std::int32_t>(0);   // the retired kill credit (KILL-CREDIT)
    }
    o.put<std::uint32_t>(w.career_stamp_);
    mk("v26");
    // ---- v27 tail (wave 21): abduction custody flags ---------------
    // Parallel over the v13 abduction list (the v22 action/weeks pattern):
    // held=1 marks REGISTERED custody — the kidnap order completed at the
    // hideout (the retail gang+0x17C prisoner record) and the captive
    // persists until the prisoner-choice layer resolves it. Pre-v27 files
    // can only carry in-flight grabs (their model released at completion),
    // so the legacy default held=false is exact.
    o.put<std::uint32_t>(
        static_cast<std::uint32_t>(w.orders_.abductions_.size()));
    for (const Abduction& a : w.orders_.abductions_)
        o.put<std::uint8_t>(a.held ? 1 : 0);
    mk("v27");
    // ---- v28 tail: racket state OFF the business masters ---------
    // (a) the biz block carries racket_gang/level for business
    // MASTERS only; the section-12 stock links also bind
    // cell+0x30 on every gang's HQ premises (type 2) and the odd authored
    // Lot (type 1). Sparse {cell index u32, gang i8, level u8} over every
    // other cell holding a racket — authoritative on load.
    {
        std::vector<std::uint32_t> rk;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::size_t i = 0; i < cells.size(); ++i)
                if (cells[i].racket_gang >= 0 && !is_biz_master(cells[i]))
                    rk.push_back(static_cast<std::uint32_t>(i));
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(rk.size()));
        for (const std::uint32_t idx : rk) {
            const Cell& c = w.grid_->cells()[idx];
            o.put<std::uint32_t>(idx);
            o.put<std::int8_t>(c.racket_gang);
            o.put<std::uint8_t>(c.racket_level);
        }
    }
    // (b) the four gangs' HoF fields +1232..+1248 (the kills base +
    // the four weekly HIGH-WATER marks the finance core now raises) — 4 x 5
    // i32, authoritative on load.
    for (std::size_t g = 0; g < 4; ++g)
        for (std::size_t b = 0; b < 5; ++b)
            o.put<std::int32_t>(w.hof_base_[g][b]);
    // (c) the paper's gang+1260 milestone latches (4 x u32), the
    // stats manager's city-block count mgr[201] (u32), and this week's lead
    // {u16 len + headline, u16 len + sub-line, u32 subject index1, u32 week}.
    for (std::size_t g = 0; g < 4; ++g) o.put<std::uint32_t>(w.news_latch_[g]);
    o.put<std::uint32_t>(w.news_city_blocks_);
    for (const std::string* s :
         {&w.news_lead_.headline, &w.news_lead_.subline}) {
        const auto len = static_cast<std::uint16_t>(
            s->size() < 0xFFFF ? s->size() : 0xFFFF);
        o.put<std::uint16_t>(len);
        o.raw(s->data(), len);
    }
    o.put<std::uint32_t>(w.news_lead_.subject_index1);
    o.put<std::uint32_t>(w.news_lead_.week);
    mk("v28");
    // ---- v29 tail: police / FBI / tax state ------------------------
    // (a) the GangCommand FBI suspicion words (gang +0x7C), 4 x i16,
    // authoritative on load.
    for (std::size_t g = 0; g < 4; ++g)
        o.put<std::int16_t>(g < w.gangs_.size() ? w.gangs_[g].fbi_suspicion
                                                : std::int16_t{0});
    // (b) the accountants' evasion rings (person +0xB0 i32[16]
    // + the +0xF0 slot byte) — sparse {u32 entity index, u8 slot, 16 x i32}
    // over the persons carrying any ring state, authoritative on load.
    {
        const auto& rall = w.entities_.all();
        std::vector<std::uint32_t> ring_idx;
        for (std::size_t i = 0; i < rall.size(); ++i) {
            bool any = rall[i].evasion_slot != 0;
            for (const std::int32_t v : rall[i].evasion_ring)
                if (v != 0) any = true;
            if (any) ring_idx.push_back(static_cast<std::uint32_t>(i));
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ring_idx.size()));
        for (const std::uint32_t i : ring_idx) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(rall[i].evasion_slot);
            for (const std::int32_t v : rall[i].evasion_ring)
                o.put<std::int32_t>(v);
        }
    }
    // (c) the FBI department's zeal byte (fbi+0x04).
    o.put<std::uint8_t>(w.justice_.fbi().zeal);
    mk("v29");
    // ---- v30 tail: retail rail run state -------
    // Tram queue order (parallel to the v26 tram list) + the counter; the
    // train run words; the private run-start LCG.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.rail_.trams_.size()));
    for (const auto& t : w.rail_.trams_) o.put<std::uint32_t>(t.seq);
    o.put<std::uint32_t>(w.rail_.tram_seq_);
    o.put<std::uint8_t>(w.rail_.train_.arrived);
    o.put<std::uint8_t>(w.rail_.train_.n_carriages);
    o.put<std::int32_t>(w.rail_.train_.brake_v);
    o.put<std::int32_t>(w.rail_.train_.stop_v);
    o.put<std::uint32_t>(w.rail_.rng_);
    mk("v30");
    // ---- v31 tail: the premises front tiles ---------
    // One u16 pair per v3 premises record (same cell-index order).
    o.put<std::uint32_t>(static_cast<std::uint32_t>(prem.size()));
    for (const auto& [idx, p] : prem) {
        (void)idx;
        o.put<std::uint16_t>(p->tile_col);
        o.put<std::uint16_t>(p->tile_row);
    }
    mk("v31");
    // ---- v32 tail: the projectiles' flight state ----------
    // Parallel over the fire block's projectile records (same count, same
    // order): t (+0x24), the model bytes facing/frame/flip-facing/row
    // (+0x0E/+0x0F/+0x10/+0x11), the velocity (+0x1A/+0x1C) and the arc
    // byte (+0x1E). The fire block's i32 slot carries T (+0x20).
    {
        const auto& projs = w.fire_.projectiles();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(projs.size()));
        for (const Projectile& p : projs) {
            o.put<std::int32_t>(p.elapsed);
            o.put<std::uint8_t>(p.facing);
            o.put<std::uint8_t>(p.frame);
            o.put<std::uint8_t>(p.facing_flip);
            o.put<std::uint8_t>(p.landed);
            o.put<std::int16_t>(p.vel_x);
            o.put<std::int16_t>(p.vel_y);
            o.put<std::uint8_t>(p.altitude);
        }
    }
    mk("v32");
    // ---- v33 tail: the retail race record ---
    o.put<std::uint8_t>(w.politics_.race_phase);
    o.put<std::uint8_t>(static_cast<std::uint8_t>(
        (w.politics_.race_repeat ? 1 : 0) |
        (w.politics_.principal_a_is_mayor ? 2 : 0) |
        (w.politics_.mayor_org ? 4 : 0)));
    for (const std::int8_t e : w.politics_.race_extras) o.put<std::int8_t>(e);
    o.put<std::int32_t>(w.politics_.mayor_counter);
    o.put<std::uint32_t>(
        static_cast<std::uint32_t>(w.politics_.drafted.size()));
    for (const std::uint32_t d : w.politics_.drafted) o.put<std::uint32_t>(d);
    mk("v33");
    // ---- v34 tail: payroll / police / economy leftovers ----------
    // (Ladder: v31 -> v32 -> v33 -> v34.)
    // (a) the Business / Organisation bytes of the runtime-appended
    // persons (source_section >= 0xFE, store order — the scene's own come
    // back from the rebuild) and of each hire-pool candidate (pool order).
    {
        std::vector<const Entity*> rt;
        for (const Entity& e : w.entities_.all())
            if (e.source_section >= 0xFE) rt.push_back(&e);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(rt.size()));
        for (const Entity* e : rt) {
            o.put<std::uint8_t>(e->business);
            o.put<std::uint8_t>(e->organisation);
        }
        o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's pair
        for (std::uint32_t k = 0; k < w.legacy_hire_pool_n_; ++k) {
            o.put<std::uint8_t>(0);
            o.put<std::uint8_t>(0);
        }
    }
    // (b) every legal record's per-gang owned words (+0x70, u16[4] —
    // the weekly 0x669390 census's output, the 0x627C50 Market Share index),
    // in record order.
    {
        const std::uint32_t nrec =
            w.econ_state_
                ? static_cast<std::uint32_t>(w.econ_state_->records.size())
                : 0;
        o.put<std::uint32_t>(nrec);
        for (std::uint32_t k = 0; k < nrec; ++k)
            for (const std::uint16_t v : w.econ_state_->records[k].owned_per_gang)
                o.put<std::uint16_t>(v);
    }
    // (c) the person attitude pair (+0x18 / +0x1C, 4 + 4 u8) and the
    // police flag-A byte (+0x90 bits 0-3) — sparse over the persons whose
    // state left the neutral defaults {u32 index, 4 x u8 h, 4 x u8 f, u8}.
    // (d) the lawyers' payroll lists (+0xCC) — sparse
    // {u32 index, u32 n, n x {u32 officer index1, i32 fee, u8 half}}.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> att, pay;
        for (std::size_t i = 0; i < pall.size(); ++i) {
            const Entity& e = pall[i];
            bool moved = e.payroll_flags != 0;
            for (std::size_t g = 0; g < 4; ++g)
                if (e.attitude_hostility[g] != 128 || e.attitude_fear[g] != 128)
                    moved = true;
            if (moved) att.push_back(static_cast<std::uint32_t>(i));
            if (!e.payroll.empty()) pay.push_back(static_cast<std::uint32_t>(i));
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(att.size()));
        for (const std::uint32_t i : att) {
            o.put<std::uint32_t>(i);
            for (const std::uint8_t v : pall[i].attitude_hostility) o.put<std::uint8_t>(v);
            for (const std::uint8_t v : pall[i].attitude_fear) o.put<std::uint8_t>(v);
            o.put<std::uint8_t>(pall[i].payroll_flags);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(pay.size()));
        for (const std::uint32_t i : pay) {
            o.put<std::uint32_t>(i);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(pall[i].payroll.size()));
            for (const Entity::PayrollNode& n : pall[i].payroll) {
                o.put<std::uint32_t>(n.officer_index1);
                o.put<std::int32_t>(n.fee);
                o.put<std::uint8_t>(n.half_paid ? 1 : 0);
            }
        }
    }
    // (e) the FBI payroll crackdown latch (fbi+0x16C, u8).
    o.put<std::uint8_t>(w.justice_.fbi().payroll_crackdown ? 1 : 0);
    mk("v34");
    // ---- v35 tail: the hire candidates' attitude pairs ----
    o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's attitudes
    for (std::uint32_t k = 0; k < 8 * w.legacy_hire_pool_n_; ++k) o.put<std::uint8_t>(128);
    {   // the +0x20 channel, sparse {u32 index, 4 x u8} over nonzero persons
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> cr;
        for (std::size_t i = 0; i < pall.size(); ++i)
            for (const std::uint8_t v : pall[i].attitude_crime)
                if (v != 0) { cr.push_back(static_cast<std::uint32_t>(i)); break; }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(cr.size()));
        for (const std::uint32_t i : cr) {
            o.put<std::uint32_t>(i);
            for (const std::uint8_t v : pall[i].attitude_crime) o.put<std::uint8_t>(v);
        }
    }
    mk("v35");
    // ---- v36 tail: the paper's event book ----------------
    o.put<std::uint32_t>(
        static_cast<std::uint32_t>(w.telemetry_.wk_death_book.size()));
    for (const DeathNote& n : w.telemetry_.wk_death_book) {
        o.put<std::uint32_t>(n.index1);
        o.put<std::uint8_t>(n.cause);
    }
    for (const std::string* s :
         {&w.news_late_lead_.headline, &w.news_late_lead_.subline}) {
        const auto len = static_cast<std::uint16_t>(
            s->size() < 0xFFFF ? s->size() : 0xFFFF);
        o.put<std::uint16_t>(len);
        o.raw(s->data(), len);
    }
    o.put<std::uint32_t>(w.news_late_lead_.subject_index1);
    o.put<std::uint32_t>(w.news_late_lead_.week);
    {
        const std::size_t np = w.news_late_lead_.photos.size() < 8
                                   ? w.news_late_lead_.photos.size()
                                   : 8;
        o.put<std::uint8_t>(static_cast<std::uint8_t>(np));
        for (std::size_t i = 0; i < np; ++i)
            o.put<std::uint32_t>(w.news_late_lead_.photos[i]);
    }
    mk("v36");
    // ---- v37 tail: the person-stream bytes ----------
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> ps;
        for (std::size_t i = 0; i < pall.size(); ++i) {
            const Entity& e = pall[i];
            if (e.weapon != 0 || e.wage_demand != 0 || e.baked_wage != 0 ||
                e.intelligence != 128 || e.ethnic != 0 || e.first_name != 0 ||
                e.second_name != 0 || e.has_home || e.joined_week != 0 ||
                e.home_col != 0 || e.home_row != 0)   // civ/spy homes
                ps.push_back(static_cast<std::uint32_t>(i));
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ps.size()));
        for (const std::uint32_t i : ps) {
            const Entity& e = pall[i];
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(e.weapon);
            o.put<std::uint16_t>(e.wage_demand);
            o.put<std::uint16_t>(e.baked_wage);
            o.put<std::uint8_t>(e.intelligence);
            o.put<std::uint8_t>(e.ethnic);
            o.put<std::uint8_t>(e.first_name);
            o.put<std::uint8_t>(e.second_name);
            o.put<std::uint8_t>(e.home_col);
            o.put<std::uint8_t>(e.home_row);
            o.put<std::uint8_t>(e.has_home ? 1 : 0);
            o.put<std::uint32_t>(e.joined_week);
        }
        o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's identity
        for (std::uint32_t k = 0; k < 4 * w.legacy_hire_pool_n_; ++k) o.put<std::uint8_t>(0);
        // (c) the city power share (city+0x2598.., 4 x i32) — last
        // week's step-38 percentages this week's AI reads.
        for (const std::int32_t v : w.power_share_) o.put<std::int32_t>(v);
        // (d) (1): the newspaper orgs' attitude pairs (u32 n + n x
        // {4 x u8 h, 4 x u8 f}; the offices are scene data).
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.newspaper_orgs_.size()));
        for (const NewspaperOrg& org : w.newspaper_orgs_) {
            for (const std::uint8_t v : org.hostility) o.put<std::uint8_t>(v);
            for (const std::uint8_t v : org.fear) o.put<std::uint8_t>(v);
        }
    }
    mk("v37");
    // ---- v38 tail: ------------------------------
    {
        const auto& pall = w.entities_.all();
        // (a) the crew-head armories (+0x184..+0x198), sparse.
        std::vector<std::uint32_t> heads;
        for (std::size_t i = 0; i < pall.size(); ++i)
            for (const std::int32_t v : pall[i].lt_armory)
                if (v != 0) { heads.push_back(static_cast<std::uint32_t>(i)); break; }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(heads.size()));
        for (const std::uint32_t i : heads) {
            o.put<std::uint32_t>(i);
            for (const std::int32_t v : pall[i].lt_armory) o.put<std::int32_t>(v);
        }
        // (b) the five unnamed HOODREC skills, sparse (off 128).
        std::vector<std::uint32_t> sk;
        for (std::size_t i = 0; i < pall.size(); ++i)
            for (const std::uint8_t v : pall[i].skills_aux)
                if (v != 128) { sk.push_back(static_cast<std::uint32_t>(i)); break; }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sk.size()));
        for (const std::uint32_t i : sk) {
            o.put<std::uint32_t>(i);
            for (const std::uint8_t v : pall[i].skills_aux) o.put<std::uint8_t>(v);
        }
        // (c) the hire candidates' five (u32 n + n x 5 x u8).
        o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's five skills
        for (std::uint32_t k = 0; k < 5 * w.legacy_hire_pool_n_; ++k) o.put<std::uint8_t>(0);
        // (d) the rolled face words + gender, sparse {u32 index,
        // u32 face_bits, u8 gender} over the persons with face_bits != 0.
        std::vector<std::uint32_t> fb;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].face_bits != 0) fb.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(fb.size()));
        for (const std::uint32_t i : fb) {
            o.put<std::uint32_t>(i);
            o.put<std::uint32_t>(pall[i].face_bits);
            o.put<std::uint8_t>(pall[i].gender);
        }
    }
    mk("v38");
    // ---- v39 tail: lt_vehicles, sparse -----------------
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> vh;
        for (std::size_t i = 0; i < pall.size(); ++i)
            for (const std::int32_t v : pall[i].lt_vehicles)
                if (v != 0) { vh.push_back(static_cast<std::uint32_t>(i)); break; }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(vh.size()));
        for (const std::uint32_t i : vh) {
            o.put<std::uint32_t>(i);
            for (const std::int32_t v : pall[i].lt_vehicles) o.put<std::int32_t>(v);
        }
    }
    mk("v39");
    // ---- v40 tail: (a) squads, sparse ------------------
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> lead;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (!pall[i].squad.empty()) lead.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(lead.size()));
        for (const std::uint32_t i : lead) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pall[i].squad_released ? 1 : 0);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(pall[i].squad.size()));
            for (const std::uint32_t m1 : pall[i].squad) o.put<std::uint32_t>(m1);
        }
    }
    // (b) the order areas (blob A), sparse per container, then
    // the cell order-flag words + the week they were last cleared.
    {
        const auto put_area = [&](const OrderArea& a) {
            o.put<std::uint16_t>(a.w);
            o.put<std::uint16_t>(a.h);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(a.bits.size()));
            for (const std::uint8_t b : a.bits) o.put<std::uint8_t>(b);
        };
        // b1: week plans {u32 gang, u32 entry, area}.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> pk;
        for (std::size_t g = 0; g < w.week_plans_.size(); ++g)
            for (std::size_t k = 0; k < w.week_plans_[g].entries.size(); ++k)
                if (!w.week_plans_[g].entries[k].order.area.empty())
                    pk.emplace_back(static_cast<std::uint32_t>(g),
                                    static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(pk.size()));
        for (const auto& [g, k] : pk) {
            o.put<std::uint32_t>(g);
            o.put<std::uint32_t>(k);
            put_area(w.week_plans_[g].entries[k].order.area);
        }
        // b2: the order book {u32 entity, u32 slot (0 current, k+1 pending k), area}.
        std::vector<std::tuple<std::uint32_t, std::uint32_t, const OrderArea*>> sk;
        for (const auto& s : w.orders_.slots_) {
            if (const Order* cur = s.q.current(); cur && !cur->area.empty())
                sk.emplace_back(s.entity_index, 0u, &cur->area);
            std::uint32_t k = 1;
            for (const Order& od : s.q.pending()) {
                if (!od.area.empty()) sk.emplace_back(s.entity_index, k, &od.area);
                ++k;
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sk.size()));
        for (const auto& [ei, k, a] : sk) {
            o.put<std::uint32_t>(ei);
            o.put<std::uint32_t>(k);
            put_area(*a);
        }
        // b3: the meetings' captured orders {u32 meeting, u32 entry, area}.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> mkp;
        for (std::size_t mi = 0; mi < w.meetings_.meetings_.size(); ++mi)
            for (std::size_t k = 0; k < w.meetings_.meetings_[mi].captured.size(); ++k)
                if (!w.meetings_.meetings_[mi].captured[k].order.area.empty())
                    mkp.emplace_back(static_cast<std::uint32_t>(mi),
                                     static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(mkp.size()));
        for (const auto& [mi, k] : mkp) {
            o.put<std::uint32_t>(mi);
            o.put<std::uint32_t>(k);
            put_area(w.meetings_.meetings_[mi].captured[k].order.area);
        }
        // b4: u32 flags week + sparse {u32 cell index, u8 order_flags}.
        o.put<std::uint32_t>(w.orders_.flags_week_);
        std::vector<std::uint32_t> fc;
        if (w.grid_) {
            const auto& cells = w.grid_->cells();
            for (std::size_t i = 0; i < cells.size(); ++i)
                if ((cells[i].order_flags & 0xFF) != 0) fc.push_back(static_cast<std::uint32_t>(i));
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(fc.size()));
        for (const std::uint32_t i : fc) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(w.grid_->cells()[i].order_flags & 0xFF));
        }
    }
    mk("v40");
    // ---- v41 tail: specialist-recruit latches ----------
    for (std::size_t g = 0; g < 4; ++g)
        o.put<std::uint8_t>(g < w.gangs_.size() ? w.gangs_[g].ai_recruit_latch
                                                : std::uint8_t{0});
    mk("v41");
    // ---- v42 tail: the paper's Deaths section ----------
    // (u32 n + n x {u16 len, bytes}) — the closed week's lines; a save taken
    // in the planning halt must reprint them (the death book they were built
    // from is already reset).
    {
        o.put<std::uint32_t>(
            static_cast<std::uint32_t>(w.news_death_lines_.size()));
        for (const std::string& s : w.news_death_lines_) {
            const std::size_t len = s.size() < 0xFFFF ? s.size() : 0xFFFF;
            o.put<std::uint16_t>(static_cast<std::uint16_t>(len));
            o.raw(s.data(), len);
        }
    }
    mk("v42");
    // ---- v43 tail: street-look state, sparse --------------
    // {u32 index, u8 look_tick, 4 x u8 seen_cooldown, 4 x u32 threat, u8
    // threat_count} over the entities with any of them non-zero.
    {
        const auto& pall = w.entities_.all();
        const auto live = [](const Entity& e) {
            if (e.look_tick != 0 || e.threat_count != 0) return true;
            for (const std::uint8_t c : e.seen_cooldown) if (c) return true;
            for (const std::uint32_t t : e.threat) if (t) return true;
            return false;
        };
        std::vector<std::uint32_t> sl;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (live(pall[i])) sl.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sl.size()));
        for (const std::uint32_t i : sl) {
            const Entity& e = pall[i];
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(e.look_tick);
            for (const std::uint8_t c : e.seen_cooldown) o.put<std::uint8_t>(c);
            for (const std::uint32_t t : e.threat) o.put<std::uint32_t>(t);
            o.put<std::uint8_t>(e.threat_count);
        }
    }
    mk("v43");
    // ---- v44 tail: burning / flee goals, sparse ------
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> ch;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].burning || pall[i].flee_from1 != 0)
                ch.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ch.size()));
        for (const std::uint32_t i : ch) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pall[i].burning ? 1 : 0);
            o.put<std::uint8_t>(pall[i].burn_timer);
            o.put<std::int8_t>(pall[i].burn_dx);
            o.put<std::int8_t>(pall[i].burn_dy);
            o.put<std::uint32_t>(pall[i].flee_from1);
        }
    }
    mk("v44");
    // ---- v45 tail: the order-result log -------------
    {
        const auto& log = w.orders_.result_log_;
        o.put<std::uint32_t>(static_cast<std::uint32_t>(log.size()));
        for (const OrderResult& r : log) {
            o.put<std::uint32_t>(r.reporter_index1);
            o.put<std::int8_t>(r.gang);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(r.kind));
            o.put<std::uint8_t>(r.code);
            o.put<std::uint16_t>(r.dest_col);
            o.put<std::uint16_t>(r.dest_row);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(r.names_index1.size()));
            for (const std::uint32_t p : r.names_index1) o.put<std::uint32_t>(p);
        }
    }
    mk("v45");
    // ---- v46 tail: run bits, sparse -------------------
    {
        std::vector<std::uint32_t> rk;
        const auto& ms = w.movement_.states_;
        for (std::size_t k = 0; k < ms.size(); ++k)
            if (ms[k].run) rk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(rk.size()));
        for (const std::uint32_t k : rk) o.put<std::uint32_t>(k);
        // The agents whose walk the zone forced to a run (+0x64
        // bit 1); the zone byte itself re-derives on the next cell entry.
        std::vector<std::uint32_t> zk;
        for (std::size_t k = 0; k < ms.size(); ++k)
            if (ms[k].zone_run) zk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(zk.size()));
        for (const std::uint32_t k : zk) o.put<std::uint32_t>(k);
    }
    mk("v46");
    // ---- v47 tail: the keepers' witness machinery ----
    // (after the v46; the +0x5C bytes ride B10's v43.)
    // u64 heavy serial; sparse keepers {u32 cell, 4 x u32 slot, u8 count,
    // u8 codes, u32 pending, u8 code}; sparse cell latches {u32 index, u32
    // key}; sparse persons {u32 index, u8 territory};
    // 4 x {i32 +0x520, i32 +0x524}.
    {
        const WitnessSystem& ws = w.witnesses_;
        o.put<std::uint64_t>(ws.serial());
        std::vector<std::uint32_t> ks;
        for (std::size_t i = 0; i < ws.keepers().size(); ++i)
            if (!ws.keepers()[i].idle()) ks.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ks.size()));
        for (const std::uint32_t i : ks) {
            const MarkerWitness& m = ws.keepers()[i];
            o.put<std::uint32_t>(i);
            for (const std::uint32_t s1 : m.slot) o.put<std::uint32_t>(s1);
            o.put<std::uint8_t>(m.count);
            o.put<std::uint8_t>(m.gang_bits);
            o.put<std::uint32_t>(m.pending1);
            o.put<std::uint8_t>(m.pending_code);
        }
        std::vector<std::uint32_t> ls;
        for (std::size_t i = 0; i < ws.prev_cell().size(); ++i)
            if (ws.prev_cell()[i] != 0xFFFFFFFFu) ls.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ls.size()));
        for (const std::uint32_t i : ls) {
            o.put<std::uint32_t>(i);
            o.put<std::uint32_t>(ws.prev_cell()[i]);
        }
        const auto& all = w.entities_.all();
        std::vector<std::uint32_t> ps;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].territory_gang != 0xFF)
                ps.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ps.size()));
        for (const std::uint32_t i : ps) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(all[i].territory_gang);
        }
        for (std::size_t g = 0; g < 4; ++g) {
            const bool have = g < w.gangs_.size();
            o.put<std::int32_t>(have ? w.gangs_[g].witness_count : 0);
            o.put<std::int32_t>(have ? w.gangs_[g].witness_on_turf : 0);
        }
    }
    mk("v47");
    // ---- v48 tail: turn lane offsets, sparse ----------
    {
        std::vector<std::uint32_t> lk;
        const auto& cs = w.traffic_.cars_;
        for (std::size_t k = 0; k < cs.size(); ++k)
            if (cs[k].lane != 0) lk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(lk.size()));
        for (const std::uint32_t k : lk) {
            o.put<std::uint32_t>(k);
            o.put<std::int8_t>(cs[k].lane);
        }
    }
    mk("v48");
    // ---- v50 tail: the top-6 table -------------------
    {
        const TopSix& t = w.top_six_;
        o.put<std::uint32_t>(t.count);
        for (const std::uint32_t i1 : t.slot) o.put<std::uint32_t>(i1);
    }
    mk("v50");
    // ---- v51 tail:  team boxes + takings + tasks --
    {
        const auto& all = w.entities_.all();
        std::vector<std::uint32_t> bs;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].team_box != 0) bs.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(bs.size()));
        for (const std::uint32_t i : bs) {
            o.put<std::uint32_t>(i);
            o.put<std::int32_t>(all[i].team_box);
        }
        for (std::size_t g = 0; g < 4; ++g) {
            const bool have = g < w.gangs_.size();
            o.put<std::int32_t>(have ? w.gangs_[g].week_protection_take : 0);
            o.put<std::int32_t>(have ? w.gangs_[g].week_raid_take : 0);
        }
        for (std::size_t g = 0; g < 4; ++g)
            for (std::size_t r = 0; r < 4; ++r)
                o.put<std::int32_t>(w.intel_[g][r].income_task);
        // The keeper counters + the spy registry.
        o.put<std::int32_t>(w.spies_.counter());
        o.put<std::int32_t>(w.spies_.owed());
        const auto& sp = w.spies_.spies();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sp.size()));
        for (const SpyPatrol::Spy& s : sp) {
            o.put<std::uint32_t>(s.entity_index);
            o.put<std::uint8_t>(s.phase);
            o.put<std::int32_t>(s.wait);
            o.put<std::uint16_t>(s.wp_index);
            o.put<std::uint32_t>(s.slot);
            o.put<std::uint8_t>(s.b98);
            o.put<std::uint8_t>(s.b99);
            o.put<std::uint8_t>(s.b9a);
            for (const SpyPatrol::Waypoint& wp : s.wp) {
                o.put<std::uint16_t>(wp.col);
                o.put<std::uint16_t>(wp.row);
                o.put<std::uint8_t>(wp.sub_x);
                o.put<std::uint8_t>(wp.sub_y);
            }
        }
    }
    mk("v51");
    // ---- v53 tail: the cell event byte + block counters
    {
        const CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        std::vector<std::uint32_t> ev;
        std::vector<std::uint32_t> bk;
        if (g) {
            for (std::size_t i = 0; i < g->cells().size(); ++i)
                if (g->cells()[i].event_flags != 0)
                    ev.push_back(static_cast<std::uint32_t>(i));
            for (std::uint32_t br = 0; br < g->height(); ++br)
                for (std::uint32_t bc = 0; bc < g->width(); ++bc) {
                    const auto b = g->block_events(bc, br);
                    if (b.count != 0 || b.heat != 0)
                        bk.push_back(br * g->width() + bc);
                }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ev.size()));
        for (const std::uint32_t i : ev) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(g->cells()[i].event_flags);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(bk.size()));
        for (const std::uint32_t k : bk) {
            const auto b = g->block_events(k % g->width(), k / g->width());
            o.put<std::uint32_t>(k);
            o.put<std::int16_t>(b.count);
            o.put<std::uint8_t>(b.heat);
        }
        // The lead's pool-candidate photo subject (u16 len + name).
        const std::string& sn = w.news_lead_.subject_name;
        const auto len = static_cast<std::uint16_t>(
            sn.size() < 0xFFFF ? sn.size() : 0xFFFF);
        o.put<std::uint16_t>(len);
        o.raw(sn.data(), len);
        // The live + closed press event lists.
        for (const auto* list :
             {&w.orders_.news_events_, &w.orders_.news_closed_events_}) {
            o.put<std::uint32_t>(static_cast<std::uint32_t>(list->size()));
            for (const auto& nev : *list) {
                o.put<std::uint8_t>(nev.type);
                o.put<std::uint16_t>(nev.col);
                o.put<std::uint16_t>(nev.row);
                o.put<std::uint8_t>(nev.gang);
                o.put<std::int32_t>(nev.amount);
                o.put<std::uint8_t>(nev.flag);
            }
        }
    }
    mk("v53");
    // ---- v54 tail: flame timers + rubble ------------------
    {
        const auto& fv = w.fire_.fire_visuals();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(fv.size()));
        for (const FireVisualTimer& t : fv) {
            o.put<std::uint16_t>(t.col);
            o.put<std::uint16_t>(t.row);
            o.put<std::uint8_t>(t.frame);
            o.put<std::uint8_t>(t.flag_frame);
            o.put<std::uint8_t>(t.calls);
        }
        const auto& rb = w.fire_.rubble();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(rb.size()));
        for (const RubbleRecord& r : rb) {
            o.put<std::uint16_t>(r.col);
            o.put<std::uint16_t>(r.row);
            o.put<std::uint8_t>(r.side);
        }
        std::vector<std::uint32_t> falls;
        const auto& fall_all = w.entities_.all();
        for (std::size_t i = 0; i < fall_all.size(); ++i)
            if (fall_all[i].falling) falls.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(falls.size()));
        for (const std::uint32_t i : falls) o.put<std::uint32_t>(i);
        std::vector<std::uint32_t> stopped;
        const auto& cs = w.traffic_.cars_;
        for (std::size_t k = 0; k < cs.size(); ++k)
            if (cs[k].stop_bit) stopped.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(stopped.size()));
        for (const std::uint32_t k : stopped) o.put<std::uint32_t>(k);
        std::vector<std::uint32_t> stopped_w;
        const auto& ms54 = w.movement_.states_;
        for (std::size_t k = 0; k < ms54.size(); ++k)
            if (ms54[k].stop_bit) stopped_w.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(stopped_w.size()));
        for (const std::uint32_t k : stopped_w) o.put<std::uint32_t>(k);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.police_details_.size()));
        for (const auto& r : w.police_details_) {
            o.put<std::uint16_t>(r.col);
            o.put<std::uint16_t>(r.row);
            o.put<std::uint8_t>(r.kind);
            o.put<std::int32_t>(r.target);
            o.put<std::int32_t>(r.countdown);
        }
        std::vector<std::uint32_t> trips;
        for (std::size_t k = 0; k < cs.size(); ++k)
            if (!cs[k].route.empty()) trips.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(trips.size()));
        for (const std::uint32_t k : trips) {
            const auto& car = cs[k];
            o.put<std::uint32_t>(k);
            o.put<std::uint16_t>(car.dest_col);
            o.put<std::uint16_t>(car.dest_row);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(car.route.size()));
            for (const auto& wp : car.route) {
                o.put<std::uint32_t>(wp.cell);
                o.put<std::int8_t>(wp.dx);
                o.put<std::int8_t>(wp.dy);
            }
        }
    }
    mk("v54");
    // ---- v55 tail: the frozen front-page selection
    {
        const World::NewsLead& fp = w.news_front_page_;
        for (const std::string* str : {&fp.headline, &fp.subline, &fp.subject_name}) {
            const auto len = static_cast<std::uint16_t>(
                str->size() < 0xFFFF ? str->size() : 0xFFFF);
            o.put<std::uint16_t>(len);
            o.raw(str->data(), len);
        }
        o.put<std::uint32_t>(fp.subject_index1);
        o.put<std::uint32_t>(fp.week);
        const std::size_t np = fp.photos.size() < 8 ? fp.photos.size() : 8;
        o.put<std::uint8_t>(static_cast<std::uint8_t>(np));
        for (std::size_t i = 0; i < np; ++i) o.put<std::uint32_t>(fp.photos[i]);
        // The justice lead + the composed rows.
        const World::NewsLead& jl = w.news_justice_lead_;
        for (const std::string* str : {&jl.headline, &jl.subline}) {
            const auto len = static_cast<std::uint16_t>(
                str->size() < 0xFFFF ? str->size() : 0xFFFF);
            o.put<std::uint16_t>(len);
            o.raw(str->data(), len);
        }
        o.put<std::uint32_t>(jl.subject_index1);
        for (const auto* lines : {&w.news_law_lines_, &w.news_crime_lines_}) {
            o.put<std::uint32_t>(static_cast<std::uint32_t>(lines->size()));
            for (const std::string& str : *lines) {
                const auto len = static_cast<std::uint16_t>(
                    str.size() < 0xFFFF ? str.size() : 0xFFFF);
                o.put<std::uint16_t>(len);
                o.raw(str.data(), len);
            }
        }
        // The crime extras, the docket order, + the arrest book.
        const auto& crimes55 = w.justice_.crimes();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(crimes55.size()));
        for (const CrimeEvent& c : crimes55) {
            o.put<std::uint8_t>(c.decay);
            o.put<std::uint32_t>(c.victim_index1);
            o.put<std::uint8_t>(c.tip_age);
        }
        const auto& arrests = w.justice_.news_arrests();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(arrests.size()));
        for (const auto& a : arrests) {
            o.put<std::uint32_t>(a.person_index1);
            o.put<std::uint32_t>(a.crime_serial);
        }
        // The lieutenant areas (index1, count, block indices).
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.lieutenant_areas_.size()));
        for (const auto& [i1, cells] : w.lieutenant_areas_) {
            o.put<std::uint32_t>(i1);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(cells.size()));
            std::uint32_t set = 0;
            for (const std::uint8_t b : cells) set += b ? 1u : 0u;
            o.put<std::uint32_t>(set);
            for (std::size_t q = 0; q < cells.size(); ++q)
                if (cells[q]) o.put<std::uint32_t>(static_cast<std::uint32_t>(q));
        }
    }
    mk("v55");
    // ---- v56 tail ------------------------------------------------
    {
        // Each journey's door, then the road vehicles whose part
        // state left the init (sparse).
        for (const auto& j : w.driving_.journeys_) o.put<std::uint8_t>(j.door);
        const auto& es56 = w.entities_.all();
        std::vector<std::uint32_t> parts56;
        for (std::uint32_t i = 0; i < es56.size(); ++i) {
            if (es56[i].kind != EntityKind::Vehicle || es56[i].aux_n == 0xFF) continue;
            bool live = es56[i].aux_cursor != 0;
            for (std::size_t k = 0; k < es56[i].aux_n && k < kAuxParts; ++k)
                if (es56[i].aux_phase[k] != -1 || es56[i].aux_dir[k] != 0) live = true;
            if (live) parts56.push_back(i);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(parts56.size()));
        for (const std::uint32_t i : parts56) {
            const Entity& v = es56[i];
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(v.aux_n);
            o.put<std::uint8_t>(v.aux_cursor);
            for (std::size_t k = 0; k < v.aux_n && k < kAuxParts; ++k) {
                o.put<std::int8_t>(v.aux_phase[k]);
                o.put<std::int8_t>(v.aux_dir[k]);
            }
        }
        // The depot supply contracts now live for the week.
        for (const GangDef& gd : w.gangs_) {
            o.put<std::uint32_t>(static_cast<std::uint32_t>(gd.depot.contracts.size()));
            for (const SupplyContract& sc : gd.depot.contracts) {
                o.put<std::uint8_t>(sc.commodity);
                o.put<std::uint8_t>(sc.to_sale ? 1 : 0);
                o.put<std::uint8_t>(sc.cases);
                o.put<std::uint16_t>(sc.col);
                o.put<std::uint16_t>(sc.row);
            }
        }
        // The task trees, pre-order.
        for (const GangStrategy& st : w.strategies_) {
            o.put<std::uint32_t>(st.serial_ctr);
            for (const std::uint8_t f : st.active) o.put<std::uint8_t>(f);
            o.put<std::uint8_t>(st.root ? 1 : 0);
            const std::function<void(const GangTask&)> put_task =
                [&](const GangTask& t) {
                    o.put<std::uint8_t>(t.type);
                    o.put<std::int32_t>(t.p8);
                    o.put<std::int32_t>(t.pC);
                    o.put<std::uint32_t>(t.serial);
                    o.put<std::int32_t>(t.prio40);
                    o.put<std::uint8_t>(t.planned ? 1 : 0);
                    o.put<std::uint8_t>(t.force ? 1 : 0);
                    o.put<std::uint8_t>(static_cast<std::uint8_t>(t.children.size()));
                    for (const auto& ch : t.children) put_task(*ch);
                };
            if (st.root) put_task(*st.root);
        }
    }
    // the zone byte: a loaded walker must not re-derive it before his
    // next cell entry, or the forced run flips and restarts his stride.
    {
        const auto& zs = w.movement_.states_;
        std::vector<std::uint32_t> zk;
        for (std::size_t k = 0; k < zs.size(); ++k)
            if (zs[k].zone != 0xFF) zk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(zk.size()));
        for (const std::uint32_t k : zk) {
            o.put<std::uint32_t>(k);
            o.put<std::uint8_t>(zs[k].zone);
        }
    }
    mk("v56");
    // ---- v57 tail: the walkers' lane state.
    {
        std::vector<std::uint32_t> lk;
        const auto& ms = w.movement_.states_;
        for (std::size_t k = 0; k < ms.size(); ++k)
            if (ms[k].leg_stop != 0 || ms[k].dest_sx >= 0 || ms[k].dest_sy >= 0 ||
                ms[k].lane_x >= 0 || ms[k].lane_y >= 0)
                lk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(lk.size()));
        for (const std::uint32_t k : lk) {
            o.put<std::uint32_t>(k);
            o.put<std::uint8_t>(ms[k].leg_stop);
            o.put<std::int8_t>(ms[k].dest_sx);
            o.put<std::int8_t>(ms[k].dest_sy);
            o.put<std::int8_t>(ms[k].lane_x);
            o.put<std::int8_t>(ms[k].lane_y);
        }
    }
    mk("v57");
    // ---- v58 tail: retail report state.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> marked;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].case_witness_mark != 0 || pall[i].case_juror_mark != 0 ||
                pall[i].deserted_gang >= 0)
                marked.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(marked.size()));
        for (const std::uint32_t i : marked) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pall[i].case_witness_mark);
            o.put<std::uint8_t>(pall[i].case_juror_mark);
            o.put<std::int8_t>(pall[i].deserted_gang);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.seen_rival_log_.size()));
        for (const SeenRival& r : w.orders_.seen_rival_log_) {
            o.put<std::uint32_t>(r.looker_index1);
            o.put<std::uint32_t>(r.seen_index1);
            o.put<std::uint16_t>(r.col);
            o.put<std::uint16_t>(r.row);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.abductions_.size()));
        for (const Abduction& a : w.orders_.abductions_) {
            o.put<std::uint8_t>(a.status);
            o.put<std::uint8_t>(a.talked ? 1 : 0);
            o.put<std::int32_t>(a.progress);
            o.put<std::uint8_t>(a.read ? 1 : 0);
            o.put<std::int32_t>(a.read_cursor);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(a.told_persons.size()));
            for (const std::uint32_t p : a.told_persons) o.put<std::uint32_t>(p);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(a.told_cells.size()));
            for (const auto& c : a.told_cells) {
                o.put<std::uint16_t>(c.first);
                o.put<std::uint16_t>(c.second);
            }
        }
    }
    mk("v58");
    // ---- v59 tail.
    {
        for (const World::OfficialPerson& p : w.official_persons_) {
            o.put<std::uint16_t>(p.ethnic);
            o.put<std::uint16_t>(p.first);
            o.put<std::uint16_t>(p.second);
            o.put<std::uint8_t>(p.female);
            o.put<std::uint8_t>(p.bribed);
        }
        const auto& log = w.orders_.result_log_;
        o.put<std::uint32_t>(static_cast<std::uint32_t>(log.size()));
        for (const OrderResult& r : log) o.put<std::uint32_t>(r.target_index1);
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> aged;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].age_base != 0) aged.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(aged.size()));
        for (const std::uint32_t i : aged) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pall[i].age_base);
        }
        o.put<std::uint32_t>(w.reporters_.next_serial);
        o.put<std::uint32_t>(w.reporters_.pass);
        std::uint64_t press = 0;
        w.movement_.press_rng_state().capture_state(press);
        o.put<std::uint64_t>(press);
        const auto& rw = w.reporters_.walkers();
        std::vector<std::uint32_t> busy;
        for (std::size_t k = 0; k < rw.size(); ++k)
            if (rw[k].mode != 0) busy.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(busy.size()));
        for (const std::uint32_t k : busy) {
            const ReporterPatrol::Walker& r = rw[k];
            o.put<std::uint32_t>(k);
            o.put<std::uint8_t>(r.mode);
            o.put<std::uint16_t>(r.counter);
            o.put<std::uint8_t>(r.shot ? 1 : 0);
            o.put<std::uint8_t>(r.stepping ? 1 : 0);
            o.put<std::int8_t>(r.step_x);
            o.put<std::int8_t>(r.step_y);
            o.put<std::uint16_t>(r.crime_col);
            o.put<std::uint16_t>(r.crime_row);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.seen_rival_log_.size()));
        for (const SeenRival& r : w.orders_.seen_rival_log_) {
            o.put<std::uint8_t>(r.has_order ? 1 : 0);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(r.kind));
            o.put<std::uint16_t>(r.dest_col);
            o.put<std::uint16_t>(r.dest_row);
            o.put<std::uint32_t>(r.target_index1);
            o.put<std::int32_t>(r.money);
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.reporters_.orgs().size()));
        for (const ReporterPatrol::Org& org : w.reporters_.orgs()) {
            o.put<std::uint8_t>(org.gone ? 1 : 0);
            o.put<std::uint32_t>(static_cast<std::uint32_t>(org.queue.size()));
            for (const auto& q : org.queue) {
                o.put<std::uint16_t>(q.first);
                o.put<std::uint16_t>(q.second);
            }
        }
    }
    mk("v59");
    // ---- v60 tail: goal 13.
    {
        o.put<std::uint8_t>(w.orders_.choreo_heavy_ ? 1 : 0);
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.bouts_.size()));
        for (const BoutRecord& r : w.orders_.bouts_) {
            o.put<std::uint32_t>(r.self);
            o.put<std::uint32_t>(r.opp1);
            o.put<std::uint8_t>(r.phase);
            o.put<std::uint8_t>(r.move);
            o.put<std::uint8_t>(r.trigger);
            o.put<std::uint8_t>(r.cart_row);
            o.put<std::uint32_t>(r.word);
            o.put<std::int16_t>(r.step_x);
            o.put<std::int16_t>(r.step_y);
            o.put<std::uint16_t>(r.age);
            o.put<std::uint8_t>(r.prior_anim_set);
            o.put<std::uint8_t>(r.flip);
            o.put<std::uint16_t>(r.cued);
        }
        const auto& beat = w.entities_.all();
        std::uint32_t nb = 0;
        for (const Entity& e : beat)
            if (e.beaten != 0) ++nb;
        o.put<std::uint32_t>(nb);
        for (std::size_t i = 0; i < beat.size(); ++i)
            if (beat[i].beaten != 0) {
                o.put<std::uint32_t>(static_cast<std::uint32_t>(i));
                o.put<std::uint8_t>(beat[i].beaten);
            }
    }
    mk("v60");
    // ---- v61 tail: person +0xB8 bit 1.
    {
        const auto& ended = w.entities_.all();
        std::uint32_t ne = 0;
        for (const Entity& e : ended)
            if (e.order_ended) ++ne;
        o.put<std::uint32_t>(ne);
        for (std::size_t i = 0; i < ended.size(); ++i)
            if (ended[i].order_ended) o.put<std::uint32_t>(static_cast<std::uint32_t>(i));
    }
    mk("v61");
    // ---- v62 tail, state the save never carried.
    {
        // C3: the hire candidates' Hoods.xtx index (-1 = a generated man),
        // parallel over the pool.
        o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's indices
        for (std::uint32_t k = 0; k < w.legacy_hire_pool_n_; ++k) o.put<std::int8_t>(-1);
        // C4: the flees a shot queued on this tick, which the next tick's
        // choreography pass starts (victim, shooter: entity indices).
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.orders_.flee_requests_.size()));
        for (const auto& [victim, shooter] : w.orders_.flee_requests_) {
            o.put<std::uint32_t>(static_cast<std::uint32_t>(victim));
            o.put<std::uint32_t>(static_cast<std::uint32_t>(shooter));
        }
        // F4c: the victory block (the header holds its economy band,
        // opponents AI, starting cash and starting hoods).
        const VictoryInfo& vi = w.victory_;
        o.put<std::uint8_t>(static_cast<std::uint8_t>(vi.type < 0 ? 0 : vi.type > 255 ? 255 : vi.type));
        o.put<std::int32_t>(static_cast<std::int32_t>(vi.target_blocks));
        o.put<std::int64_t>(vi.target_assets);
        o.put<std::int32_t>(static_cast<std::int32_t>(vi.target_weeks));
        o.put<std::int32_t>(static_cast<std::int32_t>(vi.starting_blocks));
        // C6: the news digest's election snapshot (the last rollover's).
        const NewsDigestFeed::Snapshot ns = w.news_digest_.snapshot();
        o.put<std::int32_t>(ns.mayor);
        o.put<std::uint8_t>(ns.race ? 1 : 0);
        o.put<std::uint8_t>(ns.camp);
        o.put<std::uint32_t>(ns.mayor_person);
        // Block +0x6E: the churn's last business count per block.
        const std::uint32_t nblk = w.grid_ ? w.grid_->width() * w.grid_->height() : 0u;
        o.put<std::uint32_t>(nblk);
        for (std::uint32_t b = 0; b < nblk; ++b) o.put<std::uint8_t>(w.grid_->block_last_biz(b));
    }
    mk("v62");
    // ---- v63 tail, the police chief's bytes.
    {
        const PoliceChief& c = w.chief_;
        for (const std::uint8_t v : c.a) o.put<std::uint8_t>(v);
        for (const std::uint8_t v : c.b) o.put<std::uint8_t>(v);
        for (const std::uint8_t v : c.c) o.put<std::uint8_t>(v);
        o.put<std::uint8_t>(c.bribed);
    }
    mk("v63");
    // ---- v64 tail: gang +0x27C, the people up for recruitment.
    for (const auto& l : w.recruit_lists_) {
        o.put<std::uint32_t>(static_cast<std::uint32_t>(l.size()));
        for (const std::uint32_t v : l) o.put<std::uint32_t>(v);
    }
    mk("v64");
    // ---- v66 tail: the city's reserve city+0x124.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.reserve_list_.size()));
    for (const std::uint32_t v : w.reserve_list_) o.put<std::uint32_t>(v);
    // S26: the tombstones World::destroy_person left, {u32 n, n x u32 index + 1}.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.destroyed_.size()));
    for (const std::uint32_t v : w.destroyed_) o.put<std::uint32_t>(v);
    mk("v66");
    // ---- v67 tail: the +0x84 bits 0x200000 / 0x100000.
    {
        const auto& pe = w.entities_.all();
        for (int bit = 0; bit < 2; ++bit) {
            std::vector<std::uint32_t> on;
            for (std::size_t i = 0; i < pe.size(); ++i)
                if (bit == 0 ? pe[i].settled : pe[i].leaving)
                    on.push_back(static_cast<std::uint32_t>(i));
            o.put<std::uint32_t>(static_cast<std::uint32_t>(on.size()));
            for (const std::uint32_t i : on) o.put<std::uint32_t>(i);
        }
    }
    mk("v67");
    // ---- v68 tail, the persons' class byte (type_index).
    {
        const auto& pe = w.entities_.all();
        std::vector<std::uint32_t> cls;
        for (std::size_t i = 0; i < pe.size(); ++i)
            if (pe[i].kind == EntityKind::Person && pe[i].type_index != 0)
                cls.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(cls.size()));
        for (const std::uint32_t i : cls) {
            o.put<std::uint32_t>(i);
            o.put<std::uint16_t>(pe[i].type_index);
        }
    }
    mk("v68");
    // ---- v70 tail: UI-TEAMNAME, the team records' names.
    {
        const auto& pe = w.entities_.all();
        std::vector<std::uint32_t> named;
        for (std::size_t i = 0; i < pe.size(); ++i)
            if (pe[i].kind == EntityKind::Person && !pe[i].team_name.empty())
                named.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(named.size()));
        for (const std::uint32_t i : named) {
            const std::string& nm = pe[i].team_name;
            const std::size_t len = std::min<std::size_t>(nm.size(), World::kTeamNameMax);
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(len));
            o.raw(nm.data(), len);
        }
    }
    mk("v70");
    // ---- v75 tail: the nickname index +0x70.
    {
        const auto& pe = w.entities_.all();
        std::vector<std::uint32_t> nicked;
        for (std::size_t i = 0; i < pe.size(); ++i)
            if (pe[i].kind == EntityKind::Person && pe[i].nick_name != Entity::kNoNick)
                nicked.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(nicked.size()));
        for (const std::uint32_t i : nicked) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pe[i].nick_name);
        }
        o.put<std::uint32_t>(w.legacy_hire_pool_n_);   // The retired pool's nicknames
        for (std::uint32_t k = 0; k < w.legacy_hire_pool_n_; ++k) o.put<std::uint8_t>(0xFF);
    }
    mk("v75");
    // ---- v76 tail: the class-24 +0x70/+0x72 cells.
    {
        const auto& pe = w.entities_.all();
        std::vector<std::uint32_t> anchored;
        for (std::size_t i = 0; i < pe.size(); ++i)
            if (pe[i].anchor_col != -1 || pe[i].anchor_row != -1)
                anchored.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(anchored.size()));
        for (const std::uint32_t i : anchored) {
            o.put<std::uint32_t>(i);
            o.put<std::int16_t>(pe[i].anchor_col);
            o.put<std::int16_t>(pe[i].anchor_row);
        }
    }
    mk("v76");
    // ---- v77 tail: UI-SETUP-B (2), the orders' fronts (+70 / +72).
    // Sparse over the orders whose front is set, in three parts like the v40 (b)
    // areas: {u32 gang, u32 entry} of the week plans, {u32 entity, u32 slot (0
    // current, k+1 pending k)} of the order book, {u32 meeting, u32 entry} of the
    // meetings' captured orders; each followed by u16 col, u16 row.
    {
        const auto put_front = [&](const Order& od) {
            o.put<std::uint16_t>(od.front_col);
            o.put<std::uint16_t>(od.front_row);
        };
        const auto has_front = [](const Order& od) {
            return od.front_col != 0xFFFF || od.front_row != 0xFFFF;
        };
        std::vector<std::pair<std::uint32_t, std::uint32_t>> pk;
        for (std::size_t g = 0; g < w.week_plans_.size(); ++g)
            for (std::size_t k = 0; k < w.week_plans_[g].entries.size(); ++k)
                if (has_front(w.week_plans_[g].entries[k].order))
                    pk.emplace_back(static_cast<std::uint32_t>(g), static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(pk.size()));
        for (const auto& [g, k] : pk) {
            o.put<std::uint32_t>(g);
            o.put<std::uint32_t>(k);
            put_front(w.week_plans_[g].entries[k].order);
        }
        std::vector<std::tuple<std::uint32_t, std::uint32_t, const Order*>> sk;
        for (const auto& sl : w.orders_.slots_) {
            if (const Order* cur = sl.q.current(); cur && has_front(*cur))
                sk.emplace_back(sl.entity_index, 0u, cur);
            std::uint32_t k = 1;
            for (const Order& od : sl.q.pending()) {
                if (has_front(od)) sk.emplace_back(sl.entity_index, k, &od);
                ++k;
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sk.size()));
        for (const auto& [ei, k, od] : sk) {
            o.put<std::uint32_t>(ei);
            o.put<std::uint32_t>(k);
            put_front(*od);
        }
        std::vector<std::pair<std::uint32_t, std::uint32_t>> mkp;
        for (std::size_t mi = 0; mi < w.meetings_.meetings_.size(); ++mi)
            for (std::size_t k = 0; k < w.meetings_.meetings_[mi].captured.size(); ++k)
                if (has_front(w.meetings_.meetings_[mi].captured[k].order))
                    mkp.emplace_back(static_cast<std::uint32_t>(mi), static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(mkp.size()));
        for (const auto& [mi, k] : mkp) {
            o.put<std::uint32_t>(mi);
            o.put<std::uint32_t>(k);
            put_front(w.meetings_.meetings_[mi].captured[k].order);
        }
    }
    mk("v77");
    // ---- v78 tail, the hood list's minted members.
    o.put<std::uint32_t>(static_cast<std::uint32_t>(w.hood_mints_.size()));
    for (const std::uint32_t i1 : w.hood_mints_) o.put<std::uint32_t>(i1 - 1);
    mk("v78");
    // ---- v79 tail: the tip marks (person +0x24 bits 20..23 and the
    // tag-15 keeper's, kept on its cell), sparse.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> pm;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].tip_marks != 0) pm.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(pm.size()));
        for (const std::uint32_t i : pm) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(pall[i].tip_marks);
        }
        const CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        std::vector<std::uint32_t> cm;
        if (g)
            for (std::size_t i = 0; i < g->cells().size(); ++i)
                if (g->cells()[i].occ_tip_marks != 0) cm.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(cm.size()));
        for (const std::uint32_t i : cm) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(g->cells()[i].occ_tip_marks);
        }
    }
    mk("v79");
    // ---- v81 tail: WATCH-SCATTER, the watched persons' +0x84 0x800000, sparse.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> ws;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].watch_scatter) ws.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(ws.size()));
        for (const std::uint32_t i : ws) o.put<std::uint32_t>(i);
    }
    mk("v81");
    // ---- v82 tail: LANE-CHAIN, the walkers' in-cell goals, sparse.
    {
        std::vector<std::uint32_t> lk;
        const auto& ms = w.movement_.states_;
        for (std::size_t k = 0; k < ms.size(); ++k)
            if (!ms[k].lane.empty() || ms[k].lane_stop_x >= 0 || ms[k].lane_stop_y >= 0)
                lk.push_back(static_cast<std::uint32_t>(k));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(lk.size()));
        for (const std::uint32_t k : lk) {
            o.put<std::uint32_t>(k);
            o.put<std::uint8_t>(ms[k].lane_at);
            o.put<std::int8_t>(ms[k].lane_stop_x);
            o.put<std::int8_t>(ms[k].lane_stop_y);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(std::min<std::size_t>(ms[k].lane.size(), 255)));
            for (std::size_t g = 0; g < ms[k].lane.size() && g < 255; ++g) {
                o.put<std::int8_t>(ms[k].lane[g].sx);
                o.put<std::int8_t>(ms[k].lane[g].sy);
                o.put<std::int8_t>(ms[k].lane[g].gx);
                o.put<std::int8_t>(ms[k].lane[g].gy);
                // v87: the cell facts ride the cut byte (W4).
                const auto& lg = ms[k].lane[g];
                o.put<std::uint8_t>(static_cast<std::uint8_t>(
                    (lg.cut ? 1 : 0) | (lg.pass ? 2 : 0) | ((lg.dc & 3) << 2) |
                    ((lg.dr & 3) << 4)));
            }
        }
    }
    mk("v82");
    // ---- v83 tail: DOOR-ANCHOR-B, the GoTos' converted door points, sparse.
    {
        std::vector<std::tuple<std::uint32_t, std::uint32_t, const Order*>> dk;
        for (const auto& sl : w.orders_.slots_) {
            if (const Order* cur = sl.q.current(); cur && cur->door_col != 0xFFFF)
                dk.emplace_back(sl.entity_index, 0u, cur);
            std::uint32_t k = 1;
            for (const Order& od : sl.q.pending()) {
                if (od.door_col != 0xFFFF) dk.emplace_back(sl.entity_index, k, &od);
                ++k;
            }
        }
        o.put<std::uint32_t>(static_cast<std::uint32_t>(dk.size()));
        for (const auto& [ei, k, od] : dk) {
            o.put<std::uint32_t>(ei);
            o.put<std::uint32_t>(k);
            o.put<std::uint16_t>(od->door_col);
            o.put<std::uint16_t>(od->door_row);
            o.put<std::int8_t>(od->door_sx);
            o.put<std::int8_t>(od->door_sy);
        }
    }
    mk("v83");
    // ---- v84 tail: -B, the +0x15C members, sparse.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> pk;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (pall[i].parked) pk.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(pk.size()));
        for (const std::uint32_t i : pk) o.put<std::uint32_t>(i);
    }
    mk("v84");
    // ---- v86 tail: FLAG-100, the order flag word's high bits, sparse.
    {
        const CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        std::vector<std::uint32_t> hc;
        if (g)
            for (std::size_t i = 0; i < g->cells().size(); ++i)
                if ((g->cells()[i].order_flags >> 8) != 0) hc.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(hc.size()));
        for (const std::uint32_t i : hc) {
            o.put<std::uint32_t>(i);
            o.put<std::uint8_t>(static_cast<std::uint8_t>(g->cells()[i].order_flags >> 8));
        }
    }
    mk("v86");
    // ---- v88 tail (B): W5.4 (a), the commands' name strings, sparse.
    {
        const auto& pall = w.entities_.all();
        std::vector<std::uint32_t> nm;
        for (std::size_t i = 0; i < pall.size(); ++i)
            if (!pall[i].name_first.empty() || !pall[i].name_nick.empty() ||
                !pall[i].name_last.empty())
                nm.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(nm.size()));
        const auto put_str = [&o](const std::string& v) {
            const std::uint8_t n = static_cast<std::uint8_t>(std::min<std::size_t>(v.size(), 255));
            o.put<std::uint8_t>(n);
            o.raw(v.data(), n);
        };
        for (const std::uint32_t i : nm) {
            o.put<std::uint32_t>(i);
            put_str(pall[i].name_first);
            put_str(pall[i].name_nick);
            put_str(pall[i].name_last);
        }
    }
    mk("v88");
    // ---- v89 tail: the vacant flag (+0x28 bit 4), sparse.
    {
        const CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        std::vector<std::uint32_t> vc;
        if (g)
            for (std::size_t i = 0; i < g->cells().size(); ++i)
                if (g->cells()[i].vacant) vc.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(vc.size()));
        for (const std::uint32_t i : vc) o.put<std::uint32_t>(i);
    }
    mk("v89");
    // ---- v92 tail: the +0x40 nibbles, sparse.
    {
        const CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        std::vector<std::uint32_t> nc;
        if (g)
            for (std::size_t i = 0; i < g->cells().size(); ++i)
                if (g->cells()[i].gang_nibbles != 0) nc.push_back(static_cast<std::uint32_t>(i));
        o.put<std::uint32_t>(static_cast<std::uint32_t>(nc.size()));
        for (const std::uint32_t i : nc) {
            o.put<std::uint32_t>(i);
            o.put<std::uint16_t>(g->cells()[i].gang_nibbles);
        }
    }
    mk("v92");
    // ---- v95 tail: the AI Buy's +0x258 book.
    {
        const auto& bb = w.orders_.buy_book_;
        o.put<std::uint32_t>(static_cast<std::uint32_t>(bb.size()));
        for (const OrderSystem::BuyBookEntry& b : bb) {
            o.put<std::uint32_t>(b.settler_index1);
            o.put<std::uint32_t>(b.buyer_index1);
            put_order(o, b.order);
        }
    }
    mk("v95");
    // ---- v97 tail: the +0xBC crew head, sparse.
    {
        const auto& all = w.entities_.all();
        std::uint32_t n = 0;
        for (const Entity& e : all)
            if (e.head_index1 != 0) ++n;
        o.put<std::uint32_t>(n);
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].head_index1 != 0) {
                o.put<std::uint32_t>(static_cast<std::uint32_t>(i));
                o.put<std::uint32_t>(all[i].head_index1);
            }
    }
    mk("v97");
    // ---- v98 tail: the run-time +0x11C mark, sparse.
    {
        const auto& all = w.entities_.all();
        std::uint32_t n = 0;
        for (const Entity& e : all)
            if (e.second_list) ++n;
        o.put<std::uint32_t>(n);
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].second_list) o.put<std::uint32_t>(static_cast<std::uint32_t>(i));
    }
    mk("v98");
    // ---- v100 tail: the held commands and the F.B.I.'s custody list.
    {
        const auto& all = w.entities_.all();
        std::uint32_t n = 0;
        for (const Entity& e : all)
            if (e.held_by1 != 0 || e.held_standing) ++n;
        o.put<std::uint32_t>(n);
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].held_by1 != 0 || all[i].held_standing) {
                o.put<std::uint32_t>(static_cast<std::uint32_t>(i));
                o.put<std::uint8_t>(all[i].held_standing ? 1 : 0);
                o.put<std::uint32_t>(all[i].held_by1);
            }
        const std::vector<std::uint32_t>& list = w.justice_.fbi_custody();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(list.size()));
        for (const std::uint32_t i1 : list) o.put<std::uint32_t>(i1);
    }
    mk("v100");
    // ---- v102 tail: each live raid squad's case (the detail's +0xBC).
    {
        const std::vector<RaidSquad>& sqs = w.raid_squads_.squads();
        o.put<std::uint32_t>(static_cast<std::uint32_t>(sqs.size()));
        for (const RaidSquad& sq : sqs) o.put<std::uint32_t>(sq.case_serial);
    }
    mk("v102");
    // ---- v103 tail: each gang's HQ and hideaway (gang +0x2D0 / +0x2D6).
    {
        o.put<std::uint32_t>(static_cast<std::uint32_t>(w.gangs_.size()));
        for (const GangDef& gd : w.gangs_) {
            o.put<std::int32_t>(gd.hq_col);
            o.put<std::int32_t>(gd.hq_row);
            o.put<std::int32_t>(gd.hideaway_col);
            o.put<std::int32_t>(gd.hideaway_row);
        }
    }
    mk("v103");
    // Hash mode (debug_save_section_hashes): the marks are recorded off the
    // finished image; hand the bytes out and skip checksum + file IO.
    if (g_hash_mode) {
        if (g_hash_image) *g_hash_image = std::move(o.buf);
        return o.ok;
    }
    // Patch the body checksum over the finished image, then one file write.
    if (o.buf.size() < kChecksumOfs + 4) return false;
    const std::uint32_t fnv = fnv1a32(o.buf.data() + kChecksumOfs + 4,
                                      o.buf.size() - kChecksumOfs - 4);
    std::memcpy(o.buf.data() + kChecksumOfs, &fnv, 4);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(o.buf.data()),
            static_cast<std::streamsize>(o.buf.size()));
    return o.ok && static_cast<bool>(f);
}

std::vector<std::pair<std::string, std::uint64_t>> debug_save_section_hashes(
    const World& w, const std::string& dump_path) {
    std::vector<std::pair<const char*, std::size_t>> marks;
    std::vector<std::uint8_t> image;
    g_hash_marks = &marks;
    g_hash_image = &image;
    g_hash_mode = true;
    (void)save_world_state(w, "hash", std::string());
    g_hash_marks = nullptr;
    g_hash_image = nullptr;
    g_hash_mode = false;
    std::vector<std::pair<std::string, std::uint64_t>> out;
    out.reserve(marks.size());
    std::size_t prev = 0;
    for (const auto& [name, ofs] : marks) {
        const std::size_t end = ofs <= image.size() ? ofs : image.size();
        // FNV-1a-64 over the span (the 32-bit body hash stays the save's).
        std::uint64_t h = 1469598103934665603ull;
        for (std::size_t i = prev; i < end; ++i) {
            h ^= image[i];
            h *= 1099511628211ull;
        }
        out.emplace_back(name, h);
        prev = end;
    }
    // Dump mode (GOC_STATE_HASH=2 legs): the raw image + a sidecar with the
    // section offsets so an offline byte-diff maps straight to a section.
    if (!dump_path.empty()) {
        std::ofstream f(dump_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(image.data()),
                static_cast<std::streamsize>(image.size()));
        std::ofstream s(dump_path + ".marks.txt");
        prev = 0;
        for (const auto& [name, ofs] : marks) {
            s << name << ' ' << prev << ' ' << ofs << '\n';
            prev = ofs;
        }
    }
    return out;
}

std::vector<std::pair<std::string, std::size_t>> debug_save_section_ends(
    const World& w, std::size_t* image_size) {
    std::vector<std::pair<const char*, std::size_t>> marks;
    std::vector<std::uint8_t> image;
    g_hash_marks = &marks;
    g_hash_image = &image;
    g_hash_mode = true;
    (void)save_world_state(w, "hash", std::string());
    g_hash_marks = nullptr;
    g_hash_image = nullptr;
    g_hash_mode = false;
    if (image_size) *image_size = image.size();
    std::vector<std::pair<std::string, std::size_t>> out;
    out.reserve(marks.size());
    for (const auto& [name, ofs] : marks)
        out.emplace_back(name, ofs <= image.size() ? ofs : image.size());
    return out;
}

std::string entity_count_refusal_message(const std::string& scene,
                                         std::uint32_t saved_count,
                                         std::size_t live_count) {
    const std::string counts = "entity count saved " +
                               std::to_string(saved_count) + " vs live " +
                               std::to_string(live_count);
    // "New City #<seed>" is the generated-scene title the app mints at New
    // Game (and the regeneration chain parses back, prefix at position 0).
    // A census mismatch on one of these is an older/newer city GENERATOR,
    // not a corrupt file — name the cause (QA round-12 F-1); every other
    // scene keeps the wave-13 diagnostic byte-identical.
    if (scene.rfind("New City #", 0) == 0)
        return "REFUSED - save from an older city generator (" + counts +
               ")";
    return "REFUSED - " + counts;
}

bool load_world_state(World& w, const std::string& scene, const std::string& path,
                      SaveView* view_out) {
    if (view_out) *view_out = SaveView{};
    // The dropped pool's count serves the parallel tails of this load
    // only; it is 0 again however the load ends.
    w.legacy_hire_pool_n_ = 0;
    struct PoolCountReset {
        std::uint32_t& n;
        ~PoolCountReset() { n = 0; }
    } pool_count_reset{w.legacy_hire_pool_n_};
    BufReader in;
    if (!in.open(path)) return false;
    char magic[4];
    in.raw(magic, 4);
    if (!in.ok || std::memcmp(magic, kMagic, 4) != 0) return false;
    const std::uint32_t version = in.get<std::uint32_t>();
    if (version < 1 || version > kVersion) return false;
    if (version >= 14) {
        // Body checksum — hash everything after the checksum field
        // BEFORE parsing a byte of it. A mismatch (zeroed/flipped/spliced
        // body) refuses the load; the caller's failure feedback
        // (plate/banner) is the graceful surface. Pre-v14 files carry no
        // checksum — legacy loads are unchanged.
        const std::uint32_t want = in.get<std::uint32_t>();
        if (!in.ok) return false;
        if (fnv1a32(in.buf.data() + in.pos, in.buf.size() - in.pos) != want)
            return false;
    }
    const std::uint8_t slen = in.get<std::uint8_t>();
    std::string sname(slen, '\0');
    in.raw(sname.data(), slen);
    if (!in.ok || sname != scene) return false;

    const std::uint32_t week = in.get<std::uint32_t>();
    const std::uint64_t ticks = in.get<std::uint64_t>();
    const std::uint8_t outcome = in.get<std::uint8_t>();

    // v5: dims/cell-count guard — the save must describe THIS grid exactly.
    // v6: the week length the progress ticks were measured against.
    std::uint32_t week_progress = 0;
    std::uint32_t saved_tpw = 0;
    if (version >= 5) {
        const std::uint32_t gw = in.get<std::uint32_t>();
        const std::uint32_t gh = in.get<std::uint32_t>();
        const std::uint32_t gc = in.get<std::uint32_t>();
        week_progress = in.get<std::uint32_t>();
        saved_tpw = (version >= 6) ? in.get<std::uint32_t>() : kV5TicksPerWeek;
        if (!in.ok || !w.grid_) return false;
        if (gw != w.grid_->width() || gh != w.grid_->height() ||
            gc != static_cast<std::uint32_t>(w.grid_->cell_count()))
            return false;
    }
    // v24: the generation identity — consumed by the CALLER's regeneration
    // chain via peek_generation_identity (a "New City #" scene is already
    // rebuilt by the time this loader runs); here it just walks the bytes.
    // The display truth stays the v5 gang-name block below.
    if (version >= 24) {
        const std::uint8_t llen = in.get<std::uint8_t>();
        std::string leader(llen, '\0');
        in.raw(leader.data(), llen);
        for (int g = 0; g < 4; ++g) (void)in.get<std::uint8_t>();
        if (!in.ok) return false;
    }
    // v62: the session's two knobs and the generator's inputs.
    // The regeneration read the inputs through peek_generation_identity
    // before this world existed; the knobs and the victory block's copies
    // are applied with the header state at the end.
    int v62_economy_pct = 0, v62_opponents = 0, v62_gen_economy = 0;
    std::int32_t v62_cash = 0;
    int v62_hoods = 0;
    if (version >= 62) {
        v62_economy_pct = in.get<std::uint16_t>();
        v62_opponents = in.get<std::uint8_t>();
        v62_gen_economy = in.get<std::uint8_t>();
        v62_cash = in.get<std::int32_t>();
        v62_hoods = in.get<std::uint8_t>();
        if (!in.ok || v62_opponents > 3) return false;
    }
    // v88 (B): the blob identity; read by peek_generation_identity, walked here.
    if (version >= 88) {
        for (int k = 0; k < 3; ++k) {
            const std::uint8_t n = in.get<std::uint8_t>();
            std::string skip(n, '\0');
            in.raw(skip.data(), n);
        }
        (void)in.get<std::uint8_t>();
        (void)in.get<std::uint8_t>();
        if (!in.ok) return false;
    }

    const std::uint32_t gang_n = in.get<std::uint32_t>();
    if (!in.ok || gang_n != w.gangs_.size()) return false;
    std::vector<std::int64_t> cash(gang_n);
    for (auto& c : cash) c = in.get<std::int64_t>();
    std::vector<std::string> names;
    if (version >= 5) {
        names.resize(gang_n);
        for (auto& nm : names) {
            const std::uint8_t nl = in.get<std::uint8_t>();
            nm.assign(nl, '\0');
            in.raw(nm.data(), nl);
        }
        if (!in.ok) return false;
    }

    // v2+: drop the live runtime-appended cohort, then recreate the saved one
    // so the store matches the saved entity count exactly. v5 covers ALL
    // runtime entities (0xFF hires + 0xFE weekly population spawns, tagged);
    // v2..4 files only carried the 0xFF hires (untagged records).
    auto& ents_vec = w.entities_.all_mutable();
    // ---- scenario/victory lane ----------------------------------------------
    // Pre-v11 files were written before World::load spawned the authored
    // sections 6-9 roster cohort (source_section 6..9): erase it so the
    // positional records line up with the saved store, re-latch the
    // designated bosses onto what remains (the old first-tag-31 rule), and
    // drop the specialist links that pointed into the cohort (v9+ files
    // overwrite them from their own tail). The roster sits after every other
    // scenario cohort in store order, so nothing BEFORE it shifts; the
    // ambient car/driver cohorts behind it are re-bound at the loader tail.
    // S26: a generated city's roster carries sources 6..9 too (city_gen, the gang lists
    // 0x6CC190 builds), but it was always in the store: the generator (fcc2930c, GOCS v8)
    // predates v11, and its v8..v10 files hold the roster. A "New City #" load erases nothing.
    bool rosters_erased = false;
    std::size_t rosters_erased_n = 0;   // AMBIENT-DRIVERS: they sat before the driver slot
    if (version < 11 && scene.rfind("New City #", 0) != 0) {
        const std::size_t before = ents_vec.size();
        ents_vec.erase(std::remove_if(ents_vec.begin(), ents_vec.end(),
                                      [](const Entity& e) {
                                          return e.source_section >= 6 &&
                                                 e.source_section <= 9;
                                      }),
                       ents_vec.end());
        rosters_erased = ents_vec.size() != before;
        rosters_erased_n = before - ents_vec.size();
        if (rosters_erased) {
            w.rebind_boss_latches();
            for (GangDef& g : w.gangs_) {
                g.accountant_index1 = 0;
                g.attorney_index1 = 0;
            }
        }
    }
    // ---- end scenario/victory lane -------------------------------------------
    if (version >= 2) {
        const std::uint8_t drop_floor = version >= 5 ? 0xFE : 0xFF;
        ents_vec.erase(std::remove_if(ents_vec.begin(), ents_vec.end(),
                                      [drop_floor](const Entity& e) {
                                          return e.source_section >= drop_floor;
                                      }),
                       ents_vec.end());
        const std::uint32_t rt_n = in.get<std::uint32_t>();
        if (!in.ok || rt_n > 100000) return false;
        for (std::uint32_t i = 0; i < rt_n; ++i) {
            Entity e;
            e.kind = EntityKind::Person;
            if (version >= 5) {
                e.source_section = in.get<std::uint8_t>();
                e.raw_tag = in.get<std::uint8_t>();
            } else {
                e.source_section = 0xFF;
                e.raw_tag = 29;
            }
            e.id = in.get<std::uint32_t>();
            e.gang = in.get<std::int32_t>();
            e.sprite_row = in.get<std::uint16_t>();
            e.stealth = in.get<std::uint8_t>();
            e.intimidation = in.get<std::uint8_t>();
            e.firearms = in.get<std::uint8_t>();
            e.wage = in.get<std::uint16_t>();
            if (version >= 10) {           // v10: police stat quartet
                for (std::size_t k = 0; k < 4; ++k)
                    e.police_stats[k] = in.get<std::uint8_t>();
            }
            w.entities_.add(e);
        }
    }

    const std::uint32_t ent_n = in.get<std::uint32_t>();
    // AMBIENT-DRIVERS (GOCS v96): a pre-v96 writer seeded one
    // synthetic tag-12 driver per ambient car (retail's 0x53B0A0 makes none), a block of
    // store slots right after the garage cars. Its records are positional, so the block is
    // rebuilt in place for the read and the drivers are dropped at the end of the load
    // (tombstones, World::destroy_person: the store is positional and only grows, so every
    // saved index keeps its meaning). The test is exact: the saved count is the live store
    // plus the block (any other surplus, e.g. a generated city of another generator model,
    // is refused below as before). A v96 session that loaded such a file keeps the
    // tombstones, and its own saves come back through the same arm. A pre-v96 image
    // written without the block (a restamped fixture) loads as it is.
    std::size_t drv_at = 0, drv_n = 0;
    const auto insert_driver_block = [&]() {
        if (w.legacy_driver_slot_ < rosters_erased_n) return;
        drv_at = w.legacy_driver_slot_ - rosters_erased_n;
        drv_n = w.insert_legacy_driver_block(drv_at);
    };
    if (ent_n == w.entities_.size() + w.legacy_driver_cars_.size()) insert_driver_block();
    // S24 (v65): a pre-v65 store has no section-5 free men; withdraw them first, so the
    // arms below see the store they know (a restamped fixture written WITH them keeps them).
    if (version < 65 && ent_n != w.entities_.size()) {
        auto& ev = w.entities_.all_mutable();
        ev.erase(std::remove_if(ev.begin(), ev.end(),
                                [](const Entity& e) {
                                    return e.source_section == World::kFreeMenSource;
                                }),
                 ev.end());
    }
    // A pre-v59 store has no press walkers. Withdraw them first, so the arms
    // below see the store they know. (A restamped legacy fixture written WITH the cohort
    // holds exactly the live count, and keeps it.)
    if (version < 59 && ent_n != w.entities_.size()) {
        auto& ev = w.entities_.all_mutable();
        ev.erase(std::remove_if(ev.begin(), ev.end(),
                                [](const Entity& e) {
                                    return e.source_section == ReporterPatrol::kReporterSource;
                                }),
                 ev.end());
        w.reporters_.clear();
    }
    // Spy-cohort arm (v51): the authored tag-36 spies (source 0xFA)
    // are the last load-time cohort; a pre-v51 writer's store has none, so
    // withdraw them (the session keeps its writer's spy-less semantics).
    // The deficit contract of the arms below: the saved count falls short
    // by exactly this cohort, alone or with any of the officials / rail /
    // police cohorts the next arms withdraw (a restamped legacy fixture
    // written WITH the cohort keeps it).
    {
        // A writer older than the backup squads' cars has none: any pre-v59
        // store short of the live count, or a v59 store short by exactly the cars.
        auto& ev = w.entities_.all_mutable();
        const std::size_t cars_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return World::is_police_backup_car(e);
            }));
        if (cars_n > 0 && ent_n != ev.size() && (version < 59 || ent_n + cars_n == ev.size()))
            ev.erase(std::remove_if(ev.begin(), ev.end(),
                                    [](const Entity& e) { return World::is_police_backup_car(e); }),
                     ev.end());
    }
    {
        auto& ev = w.entities_.all_mutable();
        const auto cnt = [&](std::uint8_t src) {
            return static_cast<std::size_t>(std::count_if(
                ev.begin(), ev.end(),
                [src](const Entity& e) { return e.source_section == src; }));
        };
        const std::size_t spy_n = cnt(SpyPatrol::kSpySource);
        const std::size_t others[3] = {cnt(22), cnt(RailSystem::kRailSource),
                                       cnt(TrafficSystem::kPoliceSource)};
        bool deficit = false;
        for (int mask = 0; mask < 8 && spy_n > 0; ++mask) {
            std::size_t gone = spy_n;
            for (int k = 0; k < 3; ++k)
                if (mask & (1 << k)) gone += others[k];
            if (gone <= ev.size() && ent_n == ev.size() - gone) deficit = true;
        }
        if (deficit) {
            ev.erase(std::remove_if(ev.begin(), ev.end(),
                                    [](const Entity& e) {
                                        return e.source_section == SpyPatrol::kSpySource;
                                    }),
                     ev.end());
            sim_log("spies: cohort-less save (pre-v51 writer): %d authored spy(s) "
                    "withdrawn for this session",
                    static_cast<int>(spy_n));
            w.spies_.clear();
        }
    }
    // Police-fleet compat (ride, v21): the precinct fleet is a
    // POSITIONAL cohort seeded by World::load — the LAST load-time cohort,
    // appended by finalize_load after every other scenario/ambient append —
    // but files written by FLEET-LESS sessions (any pre-v21 binary, or a
    // session that itself loaded such a file) describe a store without it.
    // When the saved count falls short by EXACTLY the fleet, erase the
    // fleet and load fleet-less: the tail position means nothing before it
    // shifts, so every serialized index1 stays valid, and the session keeps
    // the exact semantics its writer had (raid squads walk — the documented
    // pre-ride staging). Its own saves then chain through this same arm.
    // The v14 body checksum covers ent_n, so the deficit test can never be
    // reached by corruption (bit flips refuse at the checksum gate); any
    // other count mismatch refuses below as always.
    // W20 officials-cohort arm (the same contract, one cohort later): the
    // authored s22 OFFICIALS pool (12 judges + 12 attorneys, source 22 —
    // world.cpp finalize_load) joins the base store at W20; files written
    // before it describe a store without the cohort. When the deficit
    // includes exactly this cohort — alone or with the rail/police cohorts
    // the next arms handle — withdraw it: the writer session's own
    // serialized synthetic officials (its weekly replenish) carry the bench
    // instead, exactly the semantics it saved.
    {
        auto& ev = w.entities_.all_mutable();
        const std::size_t off_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == 22;
            }));
        const std::size_t rail_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == RailSystem::kRailSource;
            }));
        const std::size_t police_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == TrafficSystem::kPoliceSource;
            }));
        const std::size_t sz = ev.size();
        if (off_n > 0 &&
            (ent_n == sz - off_n || ent_n == sz - off_n - rail_n ||
             ent_n == sz - off_n - police_n ||
             ent_n == sz - off_n - rail_n - police_n)) {
            ev.erase(std::remove_if(ev.begin(), ev.end(),
                                    [](const Entity& e) {
                                        return e.source_section == 22;
                                    }),
                     ev.end());
            sim_log("officials: cohort-less save (pre-W20 writer): %zu "
                    "authored official(s) withdrawn for this session",
                    off_n);
        }
    }
    // W19-1 rail-cohort arm (the same contract, one cohort earlier): pre-v26
    // writers describe a store without the runtime rail cohort (the stock
    // scenes' 4 spawned carriages / the generated fleet). When the deficit
    // is exactly that cohort — alone or together with the police fleet the
    // next arm handles — erase it and load rail-cohort-less: the movers
    // rebind over what remains (the master shuttles carriage-less, exactly
    // the writer's semantics plus the movement the session never had).
    {
        auto& ev = w.entities_.all_mutable();
        const std::size_t rail_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == RailSystem::kRailSource;
            }));
        const std::size_t police_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == TrafficSystem::kPoliceSource;
            }));
        if (rail_n > 0 &&
            (ent_n == ev.size() - rail_n ||
             (police_n > 0 && ent_n == ev.size() - rail_n - police_n))) {
            ev.erase(std::remove_if(ev.begin(), ev.end(),
                                    [](const Entity& e) {
                                        return e.source_section ==
                                               RailSystem::kRailSource;
                                    }),
                     ev.end());
            sim_log("rail: cohort-less save (pre-v26 writer): %zu rail "
                    "unit(s) withdrawn for this session",
                    rail_n);
        }
    }
    {
        auto& ev = w.entities_.all_mutable();
        const std::size_t fleet_n = static_cast<std::size_t>(
            std::count_if(ev.begin(), ev.end(), [](const Entity& e) {
                return e.source_section == TrafficSystem::kPoliceSource;
            }));
        if (fleet_n > 0 && ent_n == ev.size() - fleet_n) {
            ev.erase(std::remove_if(ev.begin(), ev.end(),
                                    [](const Entity& e) {
                                        return e.source_section ==
                                               TrafficSystem::kPoliceSource;
                                    }),
                     ev.end());
            sim_log("police-raid: fleet-less save (pre-ride writer): %zu "
                    "precinct car(s) withdrawn for this session",
                    fleet_n);
        }
    }
    // AMBIENT-DRIVERS: a pre-v96 file the free-men / press arms above (count inequality
    // tests) trimmed the live store for holds the block too.
    if (drv_n == 0 && version < 96 &&
        ent_n == w.entities_.size() + w.legacy_driver_cars_.size())
        insert_driver_block();
    if (!in.ok || ent_n != w.entities_.all().size()) {
        // Diagnostic (found the snitch-roll stream drift live): a
        // positional-store refusal names the counts under GOC_SIM_DEBUG.
        // W23 (QA round-12 F-1): a GENERATED city's refusal also names the
        // probable cause — a save from an older city generator whose census
        // diverged. Composed by entity_count_refusal_message (pure, test-
        // pinned); the gate and return path are byte-identical.
        sim_log("load: %s",
                entity_count_refusal_message(sname, ent_n,
                                             w.entities_.all().size())
                    .c_str());
        return false;
    }
    auto& ents = w.entities_.all_mutable();
    for (Entity& e : ents) {
        e.fine_col = in.get<std::uint16_t>();
        e.fine_row = in.get<std::uint16_t>();
        e.sub_x = in.get<std::int8_t>();
        e.sub_y = in.get<std::int8_t>();
        e.facing = in.get<std::uint8_t>();
        e.frame = in.get<std::uint8_t>();
        e.anim_id = in.get<std::uint8_t>();
        e.anim_set = in.get<std::uint8_t>();
        e.action = in.get<std::uint8_t>();
        if (version >= 2) {
            e.alive = in.get<std::uint8_t>() != 0;
            e.wage = in.get<std::uint16_t>();
            e.gang = in.get<std::int32_t>();
        }
        if (version >= 3) e.till = in.get<std::int32_t>();
        if (version >= 4) {
            e.suspicion = in.get<std::int16_t>();
            e.loyalty = in.get<std::uint8_t>();
            const std::uint8_t jf = in.get<std::uint8_t>();
            e.wanted = (jf & 1) != 0;
            e.arrested = (jf & 2) != 0;
            e.custody = (jf & 4) != 0;
            e.jail_weeks = in.get<std::uint8_t>();
            e.escort_officer = 0;   // escorts do not survive a reload
        }
    }

    const std::uint32_t biz_n = in.get<std::uint32_t>();
    if (!in.ok || !w.grid_) return false;
    auto& cells = w.grid_->cells_mutable();
    for (std::uint32_t i = 0; i < biz_n; ++i) {
        const std::uint32_t idx = in.get<std::uint32_t>();
        const std::int32_t till = in.get<std::int32_t>();
        const std::int16_t profit = in.get<std::int16_t>();
        const std::uint8_t trend = in.get<std::uint8_t>();
        const std::uint8_t closed = in.get<std::uint8_t>();
        if (idx >= cells.size()) return false;
        cells[idx].biz_till = till;
        cells[idx].biz_profit = profit;
        cells[idx].biz_trend = trend;
        cells[idx].closed_weeks = closed;
        if (version >= 3) {
            cells[idx].racket_gang = in.get<std::int8_t>();
            cells[idx].racket_level = in.get<std::uint8_t>();
            cells[idx].biz_prot_demand = in.get<std::uint32_t>();
            cells[idx].runner_gang = in.get<std::int8_t>();
            cells[idx].runner_entity = in.get<std::uint32_t>();
            cells[idx].biz_weeks_owned = in.get<std::uint16_t>();
            cells[idx].biz_stock_liquor = in.get<std::uint16_t>();
            cells[idx].biz_stock_stolen = in.get<std::uint16_t>();
            cells[idx].biz_stock_cfeit = in.get<std::uint16_t>();
        }
        if (version >= 7) {
            cells[idx].works_weeks = in.get<std::uint8_t>();
            cells[idx].works_state = in.get<std::uint8_t>();
            const std::uint8_t wf = in.get<std::uint8_t>();
            cells[idx].works_funded = (wf & 1) != 0;
            cells[idx].works_marked = (wf & 2) != 0;
            cells[idx].works_pool = in.get<std::uint32_t>();
        }
    }

    const std::uint32_t econ_n = in.get<std::uint32_t>();
    if (w.econ_state_) {
        if (econ_n != w.econ_state_->records.size()) return false;
        for (auto& r : w.econ_state_->records) {
            r.city_capacity = in.get<std::int32_t>();
            r.number_present = in.get<std::int32_t>();
            r.cc_trend_state = in.get<std::int8_t>();
            r.cc_last_delta = in.get<std::int8_t>();
        }
        const std::uint32_t ill_n = in.get<std::uint32_t>();
        if (ill_n != w.econ_state_->illegal_records.size()) return false;
        for (auto& r : w.econ_state_->illegal_records)
            r.number_present = in.get<std::int32_t>();
    } else if (econ_n != 0) {
        return false;
    }
    if (!in.ok) return false;

    // ---- v2 tail ------------------------------------------------------------
    if (version >= 2) {
        // A pre-S35 save's hire pool records are read and dropped; the
        // count stays on legacy_hire_pool_n_ for the parallel tails below (cleared at the end).
        const std::uint32_t pool_n = in.get<std::uint32_t>();
        if (!in.ok || pool_n > 1000) return false;
        w.legacy_hire_pool_n_ = pool_n;
        for (std::uint32_t i = 0; i < pool_n; ++i) {
            const std::uint8_t nl = in.get<std::uint8_t>();
            std::string name(nl, '\0');
            in.raw(name.data(), nl);
            (void)in.get<std::uint8_t>();    // rank
            (void)in.get<std::uint16_t>();   // wage
            (void)in.get<std::uint16_t>();   // price
            (void)in.get<std::uint8_t>();    // stealth
            (void)in.get<std::uint8_t>();    // intimidation
            (void)in.get<std::uint8_t>();    // firearms
        }
        const std::uint32_t hist_n = in.get<std::uint32_t>();
        if (!in.ok || hist_n > 100000) return false;
        w.history_.clear();
        w.history_.reserve(hist_n);
        for (std::uint32_t i = 0; i < hist_n; ++i) {
            WeekStat s;
            s.week = in.get<std::uint32_t>();
            s.gross = in.get<std::int64_t>();
            s.costs = in.get<std::int64_t>();
            const std::uint32_t gc = in.get<std::uint32_t>();
            if (!in.ok || gc > 64) return false;
            s.gang_cash.reserve(gc);
            for (std::uint32_t k = 0; k < gc; ++k)
                s.gang_cash.push_back(in.get<std::int64_t>());
            w.history_.push_back(std::move(s));
        }
        const std::uint32_t rel_n = in.get<std::uint32_t>();
        if (!in.ok || rel_n != w.gangs_.size() * w.gangs_.size()) return false;
        w.relations_.assign(rel_n, 0);
        for (auto& r : w.relations_) r = in.get<std::int8_t>();
        const std::uint32_t arm_n = in.get<std::uint32_t>();
        // The interior block carries the legacy 6 slots per gang (layout
        // version-invariant); the rows 6..9 arrive in the v22 tail
        // (pre-v22 files leave them empty).
        if (!in.ok || arm_n != w.gangs_.size() * 6) return false;
        w.armories_.assign(
            w.gangs_.size() * static_cast<std::size_t>(World::kArmorySlots),
            0);
        for (std::size_t g = 0; g < w.gangs_.size(); ++g)
            for (std::size_t s2 = 0; s2 < 6; ++s2)
                w.armories_[g * static_cast<std::size_t>(
                                    World::kArmorySlots) +
                            s2] = in.get<std::int32_t>();
        if (!in.ok) return false;
    }

    // ---- v3 tail: illegal-premises slots ------------------------------------
    // v31: the restored records' cell indices in record order (the v31 tail
    // carries their front tiles in the same order).
    std::vector<std::uint32_t> v3_prem_idx;
    if (version >= 3) {
        // The fresh scene's front tiles (+0x56/+0x58) by cell: the pre-v31
        // derivation for records restored onto an authored premises slot.
        std::vector<std::pair<std::uint32_t, std::uint32_t>> scene_tile;
        for (std::size_t i = 0; i < cells.size(); ++i)
            if (cells[i].premises)
                scene_tile.push_back(
                    {static_cast<std::uint32_t>(i),
                     static_cast<std::uint32_t>(cells[i].premises->tile_col) |
                         (static_cast<std::uint32_t>(
                              cells[i].premises->tile_row)
                          << 16)});
        // Clear every live slot first: the save's record set is authoritative
        // (runtime installs/teardowns change which cells host premises).
        for (Cell& c : cells) c.premises.reset();
        const std::uint32_t prem_n = in.get<std::uint32_t>();
        if (!in.ok || prem_n > cells.size()) return false;
        for (std::uint32_t i = 0; i < prem_n; ++i) {
            const std::uint32_t idx = in.get<std::uint32_t>();
            CellPremises p;
            p.ill_type = in.get<std::uint8_t>();
            p.size = in.get<std::uint8_t>();
            p.trend = in.get<std::uint8_t>();
            p.status = in.get<std::uint8_t>();
            p.count = in.get<std::uint8_t>();
            p.profit = in.get<std::int16_t>();
            p.last_profit = in.get<std::int16_t>();
            p.income = in.get<std::int16_t>();
            p.costs = in.get<std::int16_t>();
            p.liquor = in.get<std::uint16_t>();
            p.stolen = in.get<std::uint16_t>();
            p.cfeit = in.get<std::uint16_t>();
            p.pool = in.get<std::uint32_t>();
            p.owner_gang = in.get<std::int8_t>();
            if (version >= 7) p.suspicion = in.get<std::uint8_t>();
            if (idx >= cells.size()) return false;
            for (const auto& [si, tile] : scene_tile)
                if (si == idx) {
                    p.tile_col = static_cast<std::uint16_t>(tile & 0xFFFFu);
                    p.tile_row = static_cast<std::uint16_t>(tile >> 16);
                    break;
                }
            cells[idx].premises = p;
            v3_prem_idx.push_back(idx);
        }
        if (!in.ok) return false;

        // Churn patch list: replay develop/demolition class changes.
        const std::uint32_t churn_n = in.get<std::uint32_t>();
        if (!in.ok || churn_n > cells.size()) return false;
        w.grid_->churn_log().clear();
        for (std::uint32_t i = 0; i < churn_n; ++i) {
            const std::uint32_t idx = in.get<std::uint32_t>();
            if (idx >= cells.size()) return false;
            Cell& c = cells[idx];
            c.type = in.get<std::uint8_t>();
            c.cls = static_cast<CellClass>(in.get<std::uint8_t>());
            c.kind_code = in.get<std::uint8_t>();
            c.biz_kind = in.get<std::uint8_t>();
            c.biz_size = in.get<std::uint8_t>();
            c.closed_weeks = in.get<std::uint8_t>();
            c.master_col = in.get<std::uint16_t>();
            c.master_row = in.get<std::uint16_t>();
            const std::uint8_t lv_n = in.get<std::uint8_t>();
            if (c.levels.size() > lv_n) {
                c.levels.resize(lv_n);
                c.level_lifts.resize(lv_n);
            }
            if (c.type == 1) {   // demolished back to a Lot: reset runtime
                c.biz_till = 0;
                c.biz_profit = 0;
                c.biz_trend = 8;
                c.racket_gang = -1;
                c.racket_level = 0;
                c.runner_gang = -1;
                c.runner_entity = 0;
                c.biz_prot_demand = 0;
                c.occupied = 0;
                c.works_weeks = 0;
                c.works_state = 0;
                c.works_funded = false;
                c.works_marked = false;
                c.works_pool = 0;
                // SG5-02: the occupier-attitude channels die with the
                // demolished shop's keeper (lot_churn to_lot does the same
                // live) — a baked-scenario lot otherwise resurrected its
                // ORIGINAL occupier bytes when a later develop reopened
                // it, while the continuous timeline's lot carried the
                // neutral reset — the silent busy-window replay fork.
                for (int g = 0; g < 4; ++g) {
                    c.occ_hostility[g] = 128;
                    c.occ_fear[g] = 128;
                }
                c.biz_backlog = 0;
            }
            w.grid_->churn_log().push_back(idx);
        }
        if (!in.ok) return false;
    }

    // ---- v4 tail: gang diplomacy + crime events ------------------------------
    if (version >= 4) {
        for (GangDef& g : w.gangs_) {
            for (int i = 0; i < 4; ++i) g.hostility[i] = in.get<std::uint8_t>();
            for (int i = 0; i < 4; ++i)
                g.hostility_snapshot[i] = in.get<std::uint8_t>();
            for (int i = 0; i < 4; ++i) g.stance[i] = in.get<std::uint8_t>();
            for (int i = 0; i < 7; ++i) g.profile[i] = in.get<std::uint8_t>();
        }
        const std::uint32_t crime_n = in.get<std::uint32_t>();
        if (!in.ok || crime_n > 100000) return false;
        auto& crimes = w.justice_.crimes_mutable();
        crimes.clear();
        crimes.reserve(crime_n);
        for (std::uint32_t i = 0; i < crime_n; ++i) {
            CrimeEvent c;
            c.serial = in.get<std::uint32_t>();
            c.order_type = in.get<std::uint8_t>();
            c.state = static_cast<CrimeState>(in.get<std::uint8_t>());
            c.suspicion = in.get<std::int32_t>();
            c.grace = in.get<std::int32_t>();
            c.gang = in.get<std::int32_t>();
            c.col = in.get<std::uint16_t>();
            c.row = in.get<std::uint16_t>();
            c.court_weeks = in.get<std::int32_t>();
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok || ns > 64) return false;
            for (std::uint32_t k = 0; k < ns; ++k)
                c.suspects.push_back(in.get<std::uint32_t>());
            const std::uint32_t nw = in.get<std::uint32_t>();
            if (!in.ok || nw > 64) return false;
            for (std::uint32_t k = 0; k < nw; ++k)
                c.witnesses.push_back(in.get<std::uint32_t>());
            crimes.push_back(std::move(c));
        }
        w.boss_convicted_ = in.get<std::uint8_t>() != 0;
        if (!in.ok) return false;
    }

    // ---- v5 tail: camera snapshot --------------------------------------------
    if (version >= 5) {
        const std::uint8_t has_view = in.get<std::uint8_t>();
        if (!in.ok) return false;
        if (has_view) {
            SaveView v;
            v.x = in.get<float>();
            v.y = in.get<float>();
            v.zoom = in.get<float>();
            v.present = true;
            if (!in.ok) return false;
            if (view_out) *view_out = v;
        }
    }

    // ---- v7 tail: gang money ledgers + depot stage arrays --------------------
    // (Older saves keep the load-time defaults: zeroed lanes/pools.)
    if (version >= 7) {
        for (GangDef& g : w.gangs_) {
            GangLedger& l = g.ledger;
            l.legal_income = in.get<std::int64_t>();
            l.illegal_income = in.get<std::int64_t>();
            l.sales_income = in.get<std::int64_t>();
            l.wages_paid = in.get<std::int64_t>();
            l.purchases_paid = in.get<std::int64_t>();
            l.protection_paid = in.get<std::int64_t>();
            l.setup_paid = in.get<std::int64_t>();
            l.launder_pool = in.get<std::int64_t>();
            l.ai_budget = in.get<std::int64_t>();
            l.pay_level = in.get<std::uint8_t>();
            GangDepot& d = g.depot;
            d.col = in.get<std::uint16_t>();
            d.row = in.get<std::uint16_t>();
            for (int k = 0; k < 3; ++k) d.fresh[k] = in.get<std::int32_t>();
            for (int k = 0; k < 3; ++k) d.carry[k] = in.get<std::int32_t>();
            for (int k = 0; k < 3; ++k) d.inbox[k] = in.get<std::int32_t>();
            for (int k = 0; k < 3; ++k) d.aged[k] = in.get<std::int32_t>();
            for (int k = 0; k < 3; ++k) d.for_sale[k] = in.get<std::int32_t>();
            d.delivered = in.get<std::int64_t>();
        }
        if (!in.ok) return false;
    }

    // ---- v8 tail: fire system (appearance records + projectiles) -------------
    if (version >= 8) {
        const std::uint32_t fc_n = in.get<std::uint32_t>();
        if (!in.ok || fc_n > cells.size()) return false;
        for (std::uint32_t i = 0; i < fc_n; ++i) {
            const std::uint32_t idx = in.get<std::uint32_t>();
            const std::uint8_t fire_flags = in.get<std::uint8_t>();
            const std::uint8_t mask = in.get<std::uint8_t>();
            const std::uint16_t w0c = in.get<std::uint16_t>();
            const std::uint16_t dlo = in.get<std::uint16_t>();
            const std::uint16_t dhi = in.get<std::uint16_t>();
            const std::uint8_t n = in.get<std::uint8_t>();
            if (!in.ok || idx >= cells.size()) return false;
            Cell& c = cells[idx];
            c.fire_flags = fire_flags;
            c.tile_skip_mask = mask;
            c.word_0c = w0c;
            c.def_tile_lo = dlo;
            c.def_tile_hi = dhi;
            c.levels.assign(n, 0);
            c.level_lifts.assign(n, 0);
            for (std::uint8_t k = 0; k < n; ++k) {
                c.levels[k] = in.get<std::uint16_t>();
                c.level_lifts[k] = in.get<std::uint8_t>();
            }
        }
        const std::uint32_t pr_n = in.get<std::uint32_t>();
        if (!in.ok || pr_n > 4096) return false;
        auto& projs = w.fire_.projectiles_mutable();
        projs.clear();
        projs.reserve(pr_n);
        for (std::uint32_t i = 0; i < pr_n; ++i) {
            Projectile p;
            p.kind = in.get<std::uint8_t>();
            p.col = in.get<std::uint16_t>();
            p.row = in.get<std::uint16_t>();
            p.sub_x = in.get<std::int8_t>();
            p.sub_y = in.get<std::int8_t>();
            p.fuse = in.get<std::int32_t>();
            p.owner_index1 = in.get<std::uint32_t>();
            p.sprite = in.get<std::uint8_t>();
            p.armed = in.get<std::uint8_t>() != 0;
            projs.push_back(p);
        }
        if (!in.ok) return false;
    }

    // ---- v9 tail: deep justice (04 parity) -----------------------------------
    if (version >= 9) {
        auto& crimes9 = w.justice_.crimes_mutable();
        const std::uint32_t cn = in.get<std::uint32_t>();
        if (!in.ok || cn > 100000) return false;
        for (std::uint32_t i = 0; i < cn; ++i) {
            const std::uint32_t serial = in.get<std::uint32_t>();
            CrimeEvent* c = nullptr;
            for (CrimeEvent& x : crimes9)
                if (x.serial == serial) { c = &x; break; }
            CrimeEvent scratch;
            CrimeEvent& t = c ? *c : scratch;   // unknown serial: discard
            t.owner = in.get<std::uint8_t>();
            t.cop_victim = in.get<std::uint8_t>() != 0;
            t.investigator_skill = in.get<std::int32_t>();
            t.investigation_weeks = in.get<std::int32_t>();
            t.judge_index1 = in.get<std::uint32_t>();
            t.attorney_index1 = in.get<std::uint32_t>();
            const std::uint32_t jn = in.get<std::uint32_t>();
            if (!in.ok || jn > 16) return false;
            t.jurors.clear();
            for (std::uint32_t k = 0; k < jn; ++k)
                t.jurors.push_back(in.get<std::uint32_t>());
            for (int g = 0; g < 4; ++g) t.favor[g] = in.get<std::int16_t>();
        }
        auto& cases9 = w.justice_.court_cases_mutable();
        cases9.clear();
        const std::uint32_t ccn = in.get<std::uint32_t>();
        if (!in.ok || ccn > 100000) return false;
        for (std::uint32_t i = 0; i < ccn; ++i) {
            CourtCase cc;
            cc.state = in.get<std::uint8_t>();
            cc.timer = in.get<std::uint8_t>();
            cc.docket = in.get<std::uint8_t>();
            cc.verdict = in.get<std::uint8_t>();
            cc.crime_serial = in.get<std::uint32_t>();
            cases9.push_back(cc);
        }
        for (int g = 0; g < 4; ++g)
            w.justice_.dept_favor_mutable()[g] = in.get<std::int16_t>();
        for (int g = 0; g < 4; ++g) {
            w.justice_.fbi().ops[g].kind = in.get<std::uint8_t>();
            w.justice_.fbi().ops[g].value = in.get<std::int32_t>();
            w.justice_.fbi().pressure[g] = in.get<std::int32_t>();
        }
        w.justice_.set_next_serial(in.get<std::uint32_t>());
        for (Entity& e : ents) {
            const std::uint8_t jf = in.get<std::uint8_t>();
            e.convicted = (jf & 1) != 0;
            e.arrest_on_sight = (jf & 2) != 0;
            e.cop_kills = in.get<std::uint8_t>();
            for (int g = 0; g < 4; ++g)
                e.official_favor[g] = in.get<std::uint8_t>();
            e.week_order_mode = in.get<std::uint8_t>();
            e.crew_leader_index1 = in.get<std::uint32_t>();
        }
        for (GangDef& g : w.gangs_) {
            g.accountant_index1 = in.get<std::uint32_t>();
            g.attorney_index1 = in.get<std::uint32_t>();
            g.failed_kinds = in.get<std::uint32_t>();
            g.need_vehicles = in.get<std::uint8_t>() != 0;
            g.armory_budget = in.get<std::int32_t>();
            g.garage_vehicles = in.get<std::int32_t>();
            for (int i = 0; i < 4; ++i) g.stance_aggr[i] = in.get<std::uint8_t>();
        }
        if (!in.ok) return false;
    }

    // ---- v12 tail: pre-week planning phase + held plans ----------------------
    // Pre-v12 files describe a world saved mid-week: Working phase, no plans
    // (finalize_load already reset both).
    w.phase_ = GamePhase::Working;
    w.week_plans_.assign(w.gangs_.size(), WeekPlan{});
    if (version >= 12) {
        const std::uint8_t phase = in.get<std::uint8_t>();
        const std::uint32_t pg = in.get<std::uint32_t>();
        if (!in.ok || pg > 1000) return false;
        for (std::uint32_t g = 0; g < pg; ++g) {
            const std::uint32_t en = in.get<std::uint32_t>();
            if (!in.ok || en > 100000) return false;
            for (std::uint32_t i = 0; i < en; ++i) {
                CapturedOrder c;
                c.unit_index1 = in.get<std::uint32_t>();
                c.order.kind = static_cast<OrderKind>(in.get<std::uint8_t>());
                c.order.flags = in.get<std::uint16_t>();
                c.order.dest_col = in.get<std::uint16_t>();
                c.order.dest_row = in.get<std::uint16_t>();
                c.order.dest_sub_x = in.get<std::int8_t>();
                c.order.dest_sub_y = in.get<std::int8_t>();
                c.order.target_id = in.get<std::uint32_t>();
                c.order.target_index1 = in.get<std::uint32_t>();
                c.order.money = in.get<std::int32_t>();
                c.order.crew = in.get<std::uint8_t>();
                c.order.patrol_radius = in.get<std::uint8_t>();
                c.order.setup_mode = in.get<std::uint8_t>();
                c.order.bkind = in.get<std::uint8_t>();
                if (g < w.week_plans_.size())
                    w.week_plans_[g].entries.push_back(std::move(c));
            }
        }
        if (!in.ok) return false;
        w.phase_ = phase == 1 ? GamePhase::Planning : GamePhase::Working;
    }

    // ---- v13 tail: sim continuity ------------------------------------
    // World-owned pieces (RNG, telemetry, politics, report, grid planes,
    // police dept, entity extras) apply as they are read — nothing in the
    // apply/rebind tail below touches them. The system-owned pieces (order
    // book, meetings, ambient agents, vehicle triple) are staged here and
    // overlaid AFTER the rebinds, which would otherwise reset them.
    std::vector<OrderSystem::Slot> v13_slots;
    std::vector<Abduction> v13_abductions;
    std::vector<Meeting> v13_meetings;
    std::uint32_t v13_next_meeting_id = 1;
    std::vector<MovementSystem::State> v13_mstates;
    std::vector<CivilianDirector::Civ> v13_civs;
    std::vector<TrafficSystem::Car> v13_cars;
    std::vector<DrivingSystem::Journey> v13_journeys;
    std::vector<std::uint8_t> v13_aboard;
    std::vector<std::uint32_t> v13_vehicle1, v13_driver1;
    if (version >= 13) {
        // A. RNG stream + heavy-phase alternator.
        if (in.get<std::uint8_t>() != 0) {
            const std::uint64_t rs = in.get<std::uint64_t>();
            if (!in.ok) return false;
            if (w.rng_) w.rng_->restore_state(rs);
        }
        w.heavy_phase_ = in.get<std::uint8_t>() != 0;

        // B. Sim telemetry.
        SimTelemetry& t = w.telemetry_;
        t.kills = in.get<std::int64_t>();
        t.arrests = in.get<std::int64_t>();
        t.convictions = in.get<std::int64_t>();
        t.fires = in.get<std::int64_t>();
        t.rackets_won = in.get<std::int64_t>();
        t.wk_kills = in.get<std::int32_t>();
        t.wk_arrests = in.get<std::int32_t>();
        t.wk_convictions = in.get<std::int32_t>();
        t.wk_fires = in.get<std::int32_t>();
        t.wk_rackets = in.get<std::int32_t>();
        t.wk_drafts = in.get<std::int32_t>();
        t.wk_crew_drops = in.get<std::int32_t>();

        // C. Politics + latches.
        for (int g = 0; g < 4; ++g) {
            w.politics_.tax_due[g] = in.get<std::int64_t>();
            w.politics_.tax_paid[g] = in.get<std::int64_t>();
            w.politics_.tax_evading[g] = in.get<std::uint8_t>() != 0;
            w.politics_.campaigning[g] = in.get<std::uint8_t>() != 0;
            w.politics_.campaign_spend[g] = in.get<std::int64_t>();
            w.politics_.straight[g] = in.get<std::uint8_t>() != 0;
        }
        w.politics_.mayor_gang = in.get<std::int32_t>();
        w.straight_weeks_ = in.get<std::int32_t>();
        w.prev_human_crimes_ = in.get<std::uint32_t>();
        {
            const std::uint8_t fl = in.get<std::uint8_t>();
            w.boss_chair_ = (fl & 1) != 0;
            w.lost_election_ = (fl & 2) != 0;
        }
        w.human_boss_index1_ = in.get<std::uint32_t>();
        for (int g = 0; g < 4; ++g)
            w.gang_boss_index1_[g] = in.get<std::uint32_t>();
        if (!in.ok) return false;

        // D. Last-week report block.
        {
            WeeklyReport& r = w.last_week_;
            r.week = in.get<std::uint32_t>();
            r.businesses = in.get<std::int32_t>();
            r.gross_income = static_cast<long>(in.get<std::int64_t>());
            r.running_costs = static_cast<long>(in.get<std::int64_t>());
            r.net = static_cast<long>(in.get<std::int64_t>());
            r.premises = in.get<std::int32_t>();
            r.illegal_income = static_cast<long>(in.get<std::int64_t>());
            r.illegal_costs = static_cast<long>(in.get<std::int64_t>());
            const std::uint32_t gn = in.get<std::uint32_t>();
            if (!in.ok || gn > 64) return false;
            r.gang_net.assign(gn, 0);
            for (auto& v : r.gang_net)
                v = static_cast<long>(in.get<std::int64_t>());
            const std::uint32_t gl = in.get<std::uint32_t>();
            if (!in.ok || gl > 64) return false;
            r.gang_ledgers.assign(gl, GangLedger{});
            for (GangLedger& l : r.gang_ledgers) {
                l.legal_income = in.get<std::int64_t>();
                l.illegal_income = in.get<std::int64_t>();
                l.sales_income = in.get<std::int64_t>();
                l.wages_paid = in.get<std::int64_t>();
                l.purchases_paid = in.get<std::int64_t>();
                l.protection_paid = in.get<std::int64_t>();
                l.setup_paid = in.get<std::int64_t>();
                l.levy_base = in.get<std::int64_t>();
                l.levy_taken = in.get<std::int64_t>();
                l.ai_budget = in.get<std::int64_t>();
                l.launder_pool = in.get<std::int64_t>();
                l.pay_level = in.get<std::uint8_t>();
            }
            if (!in.ok) return false;
        }

        // E. Per-entity v13 fields (positional; the vehicle triple is staged
        // until after driving_.bind's reset below).
        v13_aboard.assign(ents.size(), 0);
        v13_vehicle1.assign(ents.size(), 0);
        v13_driver1.assign(ents.size(), 0);
        for (std::size_t i = 0; i < ents.size(); ++i) {
            Entity& e = ents[i];
            e.raw_tag = in.get<std::uint8_t>();
            e.escort_officer = in.get<std::uint32_t>();
            v13_aboard[i] = in.get<std::uint8_t>();
            v13_vehicle1[i] = in.get<std::uint32_t>();
            v13_driver1[i] = in.get<std::uint32_t>();
            if (in.get<std::uint8_t>() != 0) {
                auto pa = std::make_shared<Entity::PatrolArea>();
                pa->w = in.get<std::uint32_t>();
                pa->h = in.get<std::uint32_t>();
                const std::uint32_t nb = in.get<std::uint32_t>();
                if (!in.ok || pa->w > 4096 || pa->h > 4096 || nb > (1u << 22))
                    return false;
                pa->bits.assign(nb, 0);
                in.raw(pa->bits.data(), nb);
                e.patrol_area = std::move(pa);
            } else {
                e.patrol_area.reset();
            }
        }
        if (!in.ok) return false;

        // F. Grid runtime planes.
        {
            const std::uint32_t nlv = in.get<std::uint32_t>();
            if (!in.ok || nlv != cells.size()) return false;
            for (Cell& c : cells) c.land_value = in.get<std::uint8_t>();
            const std::uint32_t nb = in.get<std::uint32_t>();
            if (!in.ok || nb != w.grid_->width() * w.grid_->height())
                return false;
            for (std::uint32_t br = 0; br < w.grid_->height(); ++br)
                for (std::uint32_t bc = 0; bc < w.grid_->width(); ++bc) {
                    auto* cl = w.grid_->block_claims_mutable(bc, br);
                    auto* pr = w.grid_->block_prot_levels_mutable(bc, br);
                    for (int g = 0; g < 4; ++g) {
                        const std::uint8_t v = in.get<std::uint8_t>();
                        if (cl) (*cl)[static_cast<std::size_t>(g)] = v;
                    }
                    for (int g = 0; g < 4; ++g) {
                        const std::uint8_t v = in.get<std::uint8_t>();
                        if (pr) (*pr)[static_cast<std::size_t>(g)] = v;
                    }
                    w.grid_->set_block_zone(
                        static_cast<std::size_t>(br) * w.grid_->width() + bc,
                        in.get<std::uint32_t>());
                }
            const std::uint32_t nocc = in.get<std::uint32_t>();
            if (!in.ok || nocc > cells.size()) return false;
            for (std::uint32_t i = 0; i < nocc; ++i) {
                const std::uint32_t idx = in.get<std::uint32_t>();
                if (!in.ok || idx >= cells.size()) return false;
                Cell& c = cells[idx];
                for (int g = 0; g < 4; ++g)
                    c.occ_hostility[g] = in.get<std::uint8_t>();
                for (int g = 0; g < 4; ++g)
                    c.occ_fear[g] = in.get<std::uint8_t>();
                c.biz_backlog = in.get<std::uint16_t>();
                c.occupied = in.get<std::uint8_t>();
            }
            if (!in.ok) return false;
        }

        // G. Police department.
        {
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok || ns > 4096) return false;
            w.police_stations_.clear();
            w.police_stations_.reserve(ns);
            for (std::uint32_t i = 0; i < ns; ++i) {
                World::PoliceStation st;
                st.col = in.get<std::uint16_t>();
                st.row = in.get<std::uint16_t>();
                st.baseline = in.get<std::int32_t>();
                w.police_stations_.push_back(st);
            }
            const std::uint32_t nd = in.get<std::uint32_t>();
            if (!in.ok || nd > ents.size()) return false;
            w.police_duty_.clear();
            w.police_scene_built_ = true;   // A loaded game has been built
            w.backup_dirty_ = true;
            for (std::uint32_t i = 0; i < nd; ++i) {
                const std::uint32_t idx = in.get<std::uint32_t>();
                World::PoliceDuty d;
                d.role = in.get<std::int8_t>();
                d.station = in.get<std::int16_t>();
                d.authored = in.get<std::uint8_t>() != 0;
                if (!in.ok || idx >= ents.size() ||
                    d.station >= static_cast<std::int16_t>(ns))
                    return false;
                w.police_duty_[idx] = d;
            }
            const std::uint32_t np = in.get<std::uint32_t>();
            if (!in.ok || np > ents.size()) return false;
            w.police_pulled_.assign(np, 0);
            for (auto& p : w.police_pulled_) p = in.get<std::uint32_t>();
            if (!in.ok) return false;
        }

        // H. The active order book (staged; orders_.bind below resets slots).
        {
            const std::uint32_t nslots = in.get<std::uint32_t>();
            if (!in.ok || nslots > ents.size()) return false;
            v13_slots.reserve(nslots);
            for (std::uint32_t i = 0; i < nslots; ++i) {
                OrderSystem::Slot s;
                s.entity_index = in.get<std::uint32_t>();
                s.anchor_col = in.get<std::uint16_t>();
                s.anchor_row = in.get<std::uint16_t>();
                s.leg_active = in.get<std::uint8_t>() != 0;
                s.fire_cooldown = in.get<std::uint8_t>();
                s.chase_col = in.get<std::uint16_t>();
                s.chase_row = in.get<std::uint16_t>();
                s.phase = in.get<std::uint8_t>();
                s.wait_ticks = in.get<std::uint16_t>();
                s.hold_ticks = in.get<std::uint16_t>();
                s.served_mask = in.get<std::uint32_t>();
                s.scan_count = in.get<std::uint8_t>();
                if (in.get<std::uint8_t>() != 0) s.q.assign(get_order(in));
                const std::uint32_t npend = in.get<std::uint32_t>();
                if (!in.ok || npend > 100000 || s.entity_index >= ents.size())
                    return false;
                for (std::uint32_t k = 0; k < npend; ++k)
                    s.q.assign(get_order(in));
                v13_slots.push_back(std::move(s));
            }
            const std::uint32_t nab = in.get<std::uint32_t>();
            if (!in.ok || nab > 4096) return false;
            for (std::uint32_t i = 0; i < nab; ++i) {
                Abduction a;
                a.captor_index1 = in.get<std::uint32_t>();
                a.captive_index1 = in.get<std::uint32_t>();
                v13_abductions.push_back(a);
            }
            if (!in.ok) return false;
        }

        // I. Live crew meetings (staged).
        {
            v13_next_meeting_id = in.get<std::uint32_t>();
            const std::uint32_t nm = in.get<std::uint32_t>();
            if (!in.ok || nm > 4096) return false;
            v13_meetings.reserve(nm);
            for (std::uint32_t i = 0; i < nm; ++i) {
                Meeting m;
                m.id = in.get<std::uint32_t>();
                m.gang = in.get<std::int32_t>();
                m.anchor_col = in.get<std::uint16_t>();
                m.anchor_row = in.get<std::uint16_t>();
                m.host_index1 = in.get<std::uint32_t>();
                // The meeting pump indexes the entity list with
                // these (meetings.cpp: all[host_index1 - 1], all[idx1 - 1]
                // over both lists), so a person past the store, or index 0
                // in a list, is refused here. 0 is a legal host: none yet.
                if (!in.ok || m.host_index1 > ents.size()) return false;
                const std::uint32_t ner = in.get<std::uint32_t>();
                if (!in.ok || ner > ents.size()) return false;
                for (std::uint32_t k = 0; k < ner; ++k) {
                    const std::uint32_t p1 = in.get<std::uint32_t>();
                    if (!in.ok || p1 == 0 || p1 > ents.size()) return false;
                    m.en_route.push_back(p1);
                }
                const std::uint32_t nar = in.get<std::uint32_t>();
                if (!in.ok || nar > ents.size()) return false;
                for (std::uint32_t k = 0; k < nar; ++k) {
                    const std::uint32_t p1 = in.get<std::uint32_t>();
                    if (!in.ok || p1 == 0 || p1 > ents.size()) return false;
                    m.arrived.push_back(p1);
                }
                const std::uint32_t nc = in.get<std::uint32_t>();
                if (!in.ok || nc > 100000) return false;
                for (std::uint32_t k = 0; k < nc; ++k) {
                    CapturedOrder c;
                    c.unit_index1 = in.get<std::uint32_t>();
                    c.order = get_order(in);
                    m.captured.push_back(std::move(c));
                }
                m.max_crew = in.get<std::uint8_t>();
                m.done = in.get<std::uint8_t>() != 0;
                m.ticks = in.get<std::int32_t>();
                v13_meetings.push_back(std::move(m));
            }
            if (!in.ok) return false;
        }

        // J. Ambient agent layers (staged; the binds below reset them).
        {
            const std::uint32_t nmv = in.get<std::uint32_t>();
            if (!in.ok || nmv > ents.size()) return false;
            v13_mstates.reserve(nmv);
            for (std::uint32_t i = 0; i < nmv; ++i) {
                MovementSystem::State s;
                s.entity_index = in.get<std::uint32_t>();
                s.mode = static_cast<decltype(s.mode)>(in.get<std::uint8_t>());
                s.idle_ticks = in.get<std::int32_t>();
                s.dx = in.get<std::int8_t>();
                s.dy = in.get<std::int8_t>();
                s.target_col = in.get<std::uint16_t>();
                s.target_row = in.get<std::uint16_t>();
                s.frame_accum = in.get<std::int32_t>();
                const std::uint8_t fl = in.get<std::uint8_t>();
                s.directed = (fl & 1) != 0;
                s.done = (fl & 2) != 0;
                s.arrived = (fl & 4) != 0;
                s.controlled = (fl & 8) != 0;
                s.hold_restore = static_cast<std::uint8_t>((fl >> 4) & 3);
                if (s.hold_restore == 3) return false;
                s.dest_col = in.get<std::uint16_t>();
                s.dest_row = in.get<std::uint16_t>();
                s.repath = in.get<std::uint8_t>();
                const std::uint32_t pn = in.get<std::uint32_t>();
                if (!in.ok || pn > cells.size() ||
                    s.entity_index >= ents.size())
                    return false;
                s.path.reserve(pn);
                for (std::uint32_t k = 0; k < pn; ++k)
                    s.path.push_back(in.get<std::uint32_t>());
                v13_mstates.push_back(std::move(s));
            }
            const std::uint32_t ncv = in.get<std::uint32_t>();
            if (!in.ok || ncv > ents.size()) return false;
            v13_civs.reserve(ncv);
            for (std::uint32_t i = 0; i < ncv; ++i) {
                CivilianDirector::Civ c;
                c.entity_index = in.get<std::uint32_t>();
                c.mode = static_cast<decltype(c.mode)>(in.get<std::uint8_t>());
                c.yielded = in.get<std::uint8_t>() != 0;
                c.rest_ticks = in.get<std::int32_t>();
                c.building_col = in.get<std::uint16_t>();
                c.building_row = in.get<std::uint16_t>();
                if (!in.ok || c.entity_index >= ents.size()) return false;
                v13_civs.push_back(c);
            }
            const std::uint32_t nca = in.get<std::uint32_t>();
            if (!in.ok || nca > ents.size()) return false;
            v13_cars.reserve(nca);
            for (std::uint32_t i = 0; i < nca; ++i) {
                TrafficSystem::Car car;
                car.entity_index = in.get<std::uint32_t>();
                car.col = in.get<std::uint16_t>();
                car.row = in.get<std::uint16_t>();
                car.dx = in.get<std::int8_t>();
                car.dy = in.get<std::int8_t>();
                car.pend_dx = in.get<std::int8_t>();
                car.pend_dy = in.get<std::int8_t>();
                car.speed = in.get<std::int32_t>();
                car.blocked_ticks = in.get<std::uint16_t>();
                car.parked = in.get<std::uint8_t>() != 0;
                if (!in.ok || car.entity_index >= ents.size()) return false;
                v13_cars.push_back(car);
            }
            const std::uint32_t nj = in.get<std::uint32_t>();
            if (!in.ok || nj > ents.size()) return false;
            v13_journeys.reserve(nj);
            for (std::uint32_t i = 0; i < nj; ++i) {
                DrivingSystem::Journey j;
                j.person1 = in.get<std::uint32_t>();
                j.car1 = in.get<std::uint32_t>();
                j.dest_col = in.get<std::uint16_t>();
                j.dest_row = in.get<std::uint16_t>();
                j.park_col = in.get<std::uint16_t>();
                j.park_row = in.get<std::uint16_t>();
                j.stage =
                    static_cast<decltype(j.stage)>(in.get<std::uint8_t>());
                const std::uint32_t rn = in.get<std::uint32_t>();
                if (!in.ok || rn > cells.size()) return false;
                j.route.reserve(rn);
                for (std::uint32_t k = 0; k < rn; ++k)
                    j.route.push_back(in.get<std::uint32_t>());
                j.dwell = in.get<std::int32_t>();
                j.ticks = in.get<std::int32_t>();
                v13_journeys.push_back(std::move(j));
            }
            if (!in.ok) return false;
        }
    }

    // ---- v14 tail: hostility window + perceived power + skim_kept ------------
    // World-owned, untouched by the rebinds below — applied as read. Pre-v14
    // files RESET all three to the fresh-world zeros (the documented pre-v14
    // load semantics: a load drops <=4 weeks of echo, power is recomputed by
    // the next weekly think) so an in-session F9 of an old file agrees with
    // a fresh-process load of the same bytes.
    if (version >= 14) {
        for (GangDef& g : w.gangs_) {
            for (int wk = 0; wk < 4; ++wk)
                for (int r = 0; r < 4; ++r)
                    g.hostility_window[static_cast<std::size_t>(wk)]
                                      [static_cast<std::size_t>(r)] =
                        in.get<std::uint8_t>();
            for (int r = 0; r < 4; ++r)
                g.perceived_power[r] = in.get<std::int64_t>();
        }
        for (Entity& e : ents) e.skim_kept = in.get<std::int32_t>();
        {
            const std::int32_t filed = in.get<std::int32_t>();
            const std::int32_t witnessed = in.get<std::int32_t>();
            w.justice_.set_filed_witnessed(filed, witnessed);
            w.telemetry_.defections = in.get<std::int64_t>();
            w.telemetry_.wk_defections = in.get<std::int32_t>();
        }
        if (!in.ok) return false;
    } else {
        for (GangDef& g : w.gangs_) {
            g.hostility_window = {};
            g.perceived_power = {};
        }
        for (Entity& e : ents) e.skim_kept = 0;
        w.justice_.set_filed_witnessed(0, 0);
        w.telemetry_.defections = 0;
        w.telemetry_.wk_defections = 0;
    }

    // ---- v15 tail: elimination tombstones (SG4-01) ---------------------------
    // Applied directly — nothing in the rebind tail below touches the gang
    // enable flags. Pre-v15 files carry no tombstones: the BASE world's
    // flags stand (a scene rebuild re-actives every authored gang — the
    // documented legacy resurrection semantics; a bare in-place apply
    // keeps the live flags, exactly as before this tail existed).
    if (version >= 15) {
        for (GangDef& g : w.gangs_) {
            g.active = in.get<std::uint8_t>() != 0;
            g.elim_week = in.get<std::uint16_t>();
        }
        if (!in.ok) return false;
    }

    // ---- v16 tail: week-scoped remit digest counters ---------------------------
    // Pre-v16 files reset the four to the fresh-world zeros (documented
    // default — in-session F9 and fresh-process loads agree either way).
    if (version >= 16) {
        w.telemetry_.wk_collect_serves = in.get<std::int32_t>();
        w.telemetry_.wk_collect_refusals = in.get<std::int32_t>();
        w.telemetry_.wk_collect_take = in.get<std::int64_t>();
        w.telemetry_.wk_shakedown_take = in.get<std::int64_t>();
        if (!in.ok) return false;
    } else {
        w.telemetry_.wk_collect_serves = 0;
        w.telemetry_.wk_collect_refusals = 0;
        w.telemetry_.wk_collect_take = 0;
        w.telemetry_.wk_shakedown_take = 0;
    }

    // ---- v17 tail: live movement transients (SG5-02) --------------------
    // Read into the STAGED v13 vectors (the overlay below moves them into
    // the world); counts must match the v13 layers exactly. Pre-v17 files
    // keep the staged defaults — pin re-arm + zero hold ages, the
    // documented legacy semantics (in-session and fresh loads agree).
    if (version >= 17) {
        const std::uint32_t nj17 = in.get<std::uint32_t>();
        if (!in.ok || nj17 != v13_journeys.size()) return false;
        for (std::uint32_t i = 0; i < nj17; ++i) {
            auto& j = v13_journeys[i];
            j.pin_col = in.get<std::int32_t>();
            j.pin_row = in.get<std::int32_t>();
            j.pin_since = in.get<std::int32_t>();
            j.held_ticks = in.get<std::int32_t>();
        }
        const std::uint32_t nm17 = in.get<std::uint32_t>();
        if (!in.ok || nm17 != v13_mstates.size()) return false;
        for (std::uint32_t i = 0; i < nm17; ++i)
            v13_mstates[i].held_now = in.get<std::uint8_t>() != 0;
        // v17b: works/burn machine on non-business cells (residential/
        // municipal burns) — applied straight onto the restored grid (the
        // v3/v8 cell passes ran above). Pre-v17 files keep the fresh-scene
        // zeros, the documented legacy default.
        {
            const std::uint32_t nw = in.get<std::uint32_t>();
            if (!in.ok || (w.grid_ && nw > w.grid_->cells().size()))
                return false;
            auto& wx_cells = w.grid_->cells_mutable();
            for (std::uint32_t i = 0; i < nw; ++i) {
                const std::uint32_t idx = in.get<std::uint32_t>();
                const std::uint8_t weeks = in.get<std::uint8_t>();
                const std::uint8_t state = in.get<std::uint8_t>();
                const std::uint8_t fl = in.get<std::uint8_t>();
                const std::uint32_t pool = in.get<std::uint32_t>();
                if (idx >= wx_cells.size()) return false;
                Cell& c = wx_cells[idx];
                c.works_weeks = weeks;
                c.works_state = state;
                c.works_funded = (fl & 1) != 0;
                c.works_marked = (fl & 2) != 0;
                c.works_pool = pool;
            }
        }
        if (!in.ok) return false;
    }

    // ---- v18 tail: knownness masks -----------------------------------------
    // The saved masks are AUTHORITATIVE: zero the scene rebuild's seeds and
    // apply the sparse list (the rebuild re-seeded civic/own-asset bits;
    // a session's teardown clears would otherwise resurrect on load).
    // Pre-v18 files: the adjudicated all-known-to-HUMAN default (see the
    // kVersion ledger) — those sessions' panels showed full intel
    // everywhere, so the human bit sets on every building/business master;
    // rival bits keep the rebuild seeds.
    if (version >= 18) {
        if (!w.grid_) return false;
        auto& kcells = w.grid_->cells_mutable();
        for (Cell& c : kcells) c.known_mask = 0;
        const std::uint32_t nk = in.get<std::uint32_t>();
        if (!in.ok || nk > kcells.size()) return false;
        for (std::uint32_t i = 0; i < nk; ++i) {
            const std::uint32_t idx = in.get<std::uint32_t>();
            const std::uint8_t mask = in.get<std::uint8_t>();
            if (idx >= kcells.size()) return false;
            kcells[idx].known_mask = mask & 0xF;
        }
        if (!in.ok) return false;
    } else if (w.grid_) {
        int human = -1;
        for (std::size_t g = 0; g < w.gangs_.size() && g < 4; ++g)
            if (w.gangs_[g].human) { human = static_cast<int>(g); break; }
        if (human >= 0) {
            const auto hb =
                static_cast<std::uint8_t>(1u << static_cast<unsigned>(human));
            for (Cell& c : w.grid_->cells_mutable())
                if (c.type >= 1 && c.type <= 11 && c.master_col == 0xFFFF &&
                    c.master_row == 0xFFFF)
                    c.known_mask |= hb;
        }
    }

    // ---- v19 tail: scheduler speed level ------------------------------------
    // The retail city+0x16D8 restore (purity: the loaded timeline's
    // speed comes from the FILE, never from the pre-load session's live
    // level). Planning saves carry the halt's 1X slam by construction.
    // Pre-v19 files keep the legacy live-speed-persists semantics.
    if (version >= 19) {
        const std::uint8_t lvl = in.get<std::uint8_t>();
        if (!in.ok || lvl > 4) return false;
        w.scheduler_.set_speed_level(static_cast<int>(lvl));
    }

    // ---- v20 tail (a): person identity knownness ------------------------------
    // Saved list authoritative (the v18 contract): zero the scene
    // rebuild's identity seeds first, then apply — a session's state can
    // never resurrect on load. Pre-v20 files: the adjudicated
    // ALL-KNOWN-TO-HUMAN default (those sessions' picks treated every
    // rival as identifiable; hiding them would deny orders the save's own
    // session allowed) — the human bit sets on every gang person, rival
    // bits keep the scene-rebuild seeds.
    {
        auto& all = w.entities_.all_mutable();
        if (version >= 20) {
            for (Entity& e : all) e.identity_known_mask = 0;
            const std::uint32_t ni = in.get<std::uint32_t>();
            if (!in.ok || ni > all.size()) return false;
            for (std::uint32_t i = 0; i < ni; ++i) {
                const std::uint32_t idx1 = in.get<std::uint32_t>();
                const std::uint8_t mask = in.get<std::uint8_t>();
                if (idx1 == 0 || idx1 > all.size()) return false;
                all[idx1 - 1].identity_known_mask = mask & 0xF;
            }
            if (!in.ok) return false;
        } else {
            int human = -1;
            for (std::size_t g = 0; g < w.gangs_.size() && g < 4; ++g)
                if (w.gangs_[g].human) { human = static_cast<int>(g); break; }
            if (human >= 0) {
                const auto hb = static_cast<std::uint8_t>(
                    1u << static_cast<unsigned>(human));
                for (Entity& e : all)
                    if (e.kind == EntityKind::Person && e.gang >= 0)
                        e.identity_known_mask |= hb;
            }
        }
    }
    // ---- v20 tail (b): the police raid-squad registry --------------------------
    // Rebind by validated index1 (the corrupt-fleet contract: bad
    // index / oversize count / truncation REFUSE — same convention as
    // every other tail). Members' travel/hold orders were restored by the
    // v13 order book above, so the squads resume mid-phase; pre-v20 files
    // keep the documented self-heal semantics (registry stays empty — the
    // scene rebuild cleared it).
    if (version >= 20) {
        const std::uint32_t next_id = in.get<std::uint32_t>();
        const std::uint64_t pump = in.get<std::uint64_t>();
        const std::uint32_t nsq = in.get<std::uint32_t>();
        const std::size_t nstore = w.entities_.all().size();
        if (!in.ok || nsq > 256) return false;
        std::vector<RaidSquad> squads;
        squads.reserve(nsq);
        for (std::uint32_t s = 0; s < nsq; ++s) {
            RaidSquad sq;
            sq.id = in.get<std::uint32_t>();
            sq.stagger = in.get<std::uint8_t>();
            const std::uint8_t phase = in.get<std::uint8_t>();
            if (phase > 2) return false;
            sq.phase = static_cast<RaidSquadPhase>(phase);
            sq.target_col = in.get<std::uint16_t>();
            sq.target_row = in.get<std::uint16_t>();
            sq.station_col = in.get<std::uint16_t>();
            sq.station_row = in.get<std::uint16_t>();
            sq.target_gang = in.get<std::int32_t>();
            sq.ticks = in.get<std::int32_t>();
            // v21 ride pair; v20 files carry none (the ride feature did not
            // exist — a v20 squad is always on foot, the exact semantics
            // its writer serialized). Validated like every index1.
            if (version >= 21) {
                sq.car_index1 = in.get<std::uint32_t>();
                sq.riding = in.get<std::uint8_t>() != 0;
                if (sq.car_index1 > nstore) return false;
                if (sq.riding && sq.car_index1 == 0) return false;
            }
            const std::uint32_t nm = in.get<std::uint32_t>();
            // 0x4F6ED0 drafts the leader + up to 7 more; more is corrupt.
            if (!in.ok || nm == 0 || nm > 8) return false;
            for (std::uint32_t k = 0; k < nm; ++k) {
                RaidSquadMember m;
                m.index1 = in.get<std::uint32_t>();
                m.arrived = in.get<std::uint8_t>() != 0;
                if (m.index1 == 0 || m.index1 > nstore) return false;
                sq.members.push_back(m);
            }
            if (!in.ok) return false;
            squads.push_back(std::move(sq));
        }
        if (!in.ok) return false;
        // Load-topology visibility (the fr4c upgrade's live marker): a
        // restored mid-raid registry logs itself so soak/QA readers can
        // separate a RESUME from the legacy self-heal re-arm.
        for (const RaidSquad& sq : squads)
            sim_log("police-raid: v20 restore: squad %u phase %u -> "
                    "(%u,%u), %zu officers",
                    sq.id, static_cast<unsigned>(sq.phase), sq.target_col,
                    sq.target_row, sq.members.size());
        w.raid_squads_.restore(std::move(squads), next_id, pump);
    }

    // ---- v22 tail (wave 12): mayor channels + race -------------
    // Pre-v22 defaults: calm channels + no live race (the load() reset
    // already zeroed both) — those binaries had neither model.
    if (version >= 22) {
        const std::size_t nstore = w.entities_.all().size();
        for (int g = 0; g < 4; ++g)
            w.mayor_.hostility[static_cast<std::size_t>(g)] =
                in.get<std::uint8_t>();
        for (int g = 0; g < 4; ++g)
            w.mayor_.counter[static_cast<std::size_t>(g)] =
                in.get<std::uint8_t>();
        const std::uint8_t race = in.get<std::uint8_t>();
        w.politics_.race_active = (race & 1) != 0;
        w.politics_.race_by_death = (race & 2) != 0;
        w.politics_.principal_a_index1 = in.get<std::uint32_t>();
        w.politics_.principal_b_index1 = in.get<std::uint32_t>();
        w.politics_.mayor_person_index1 = in.get<std::uint32_t>();
        if (!in.ok || w.politics_.principal_a_index1 > nstore ||
            w.politics_.principal_b_index1 > nstore ||
            w.politics_.mayor_person_index1 > nstore)
            return false;
        for (int g = 0; g < 4; ++g)
            w.audit_week1_[static_cast<std::size_t>(g)] =
                in.get<std::uint32_t>();
        for (int g = 0; g < 4; ++g)
            w.snitch_week1_[static_cast<std::size_t>(g)] =
                in.get<std::uint32_t>();
        for (int g = 0; g < 4; ++g)
            w.politics_.employed_police[static_cast<std::size_t>(g)] =
                in.get<std::int32_t>();
        // Specialist tags (parallel over the v2 hire pool).
        {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n != w.legacy_hire_pool_n_) return false;
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint8_t tag = in.get<std::uint8_t>();
                if (tag != 26 && tag != 27 && tag != 29) return false;
            }
        }
        // Prisoner choices — parallel over the STAGED v13 abduction
        // list (the system overlay below moves it into the order system).
        {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n != v13_abductions.size()) return false;
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint8_t act = in.get<std::uint8_t>();
                const std::uint16_t weeks = in.get<std::uint16_t>();
                if (act > 4) return false;
                v13_abductions[i].action = act;
                v13_abductions[i].weeks_held = weeks;
            }
        }
        // The armory rows 6..9.
        for (std::size_t g = 0; g < w.gangs_.size(); ++g)
            for (std::size_t s2 = 6;
                 s2 < static_cast<std::size_t>(World::kArmorySlots); ++s2) {
                const std::int32_t v = in.get<std::int32_t>();
                if ((g + 1) * static_cast<std::size_t>(
                                  World::kArmorySlots) <=
                    w.armories_.size())
                    w.armories_[g * static_cast<std::size_t>(
                                        World::kArmorySlots) +
                                s2] = v;
            }
        // The lagged stance snapshot.
        for (int g = 0; g < 4; ++g)
            for (int r = 0; r < 4; ++r)
                w.stance_lagged_[static_cast<std::size_t>(g)]
                                [static_cast<std::size_t>(r)] =
                    in.get<std::uint8_t>();
        // Graph series — parallel over the v2 history ring
        // (scenario-seeded rows carry no samples: gn == 0).
        {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n != w.history_.size()) return false;
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint32_t gn = in.get<std::uint32_t>();
                if (!in.ok || gn > 64) return false;
                WeekStat& s = w.history_[i];
                s.gang_power.assign(gn, 0);
                s.gang_assets.assign(gn, 0);
                s.gang_territory.assign(gn, 0);
                s.gang_manpower.assign(gn, 0);
                s.gang_loyalty.assign(gn, 0);
                s.gang_crimes.assign(gn, 0);
                s.gang_suspicion.assign(gn, 0);
                for (std::uint32_t g = 0; g < gn; ++g) {
                    s.gang_power[g] = in.get<std::int64_t>();
                    s.gang_assets[g] = in.get<std::int64_t>();
                    s.gang_territory[g] = in.get<std::int32_t>();
                    s.gang_manpower[g] = in.get<std::int32_t>();
                    s.gang_loyalty[g] = in.get<std::int32_t>();
                    s.gang_crimes[g] = in.get<std::int32_t>();
                    s.gang_suspicion[g] = in.get<std::int32_t>();
                }
            }
        }
        if (!in.ok) return false;
    } else {
        // Pre-v22 defaults, applied EXPLICITLY so both load topologies
        // agree (the v16 counter precedent): a fresh-process load gets
        // these from the scene rebuild, but an in-session load would
        // otherwise leak the live session's wave-12 state into a file
        // written by a binary that had none of it.
        w.mayor_ = CivicSentiment{};                    // calm City Hall
        w.politics_.race_active = false;                // no live race
        w.politics_.race_by_death = false;
        w.politics_.principal_a_index1 = 0;
        w.politics_.principal_b_index1 = 0;
        w.politics_.mayor_person_index1 = 0;
        w.audit_week1_.fill(0);                         // stamps re-armed
        w.snitch_week1_.fill(0);
        w.politics_.employed_police.fill(0);
        // The lagged diplomacy arrow seeds from the file's own stance
        // matrix (loaded above) — deterministic in both topologies, and
        // the page shows the loaded truth instead of a stale session's.
        for (std::size_t g = 0; g < 4; ++g)
            for (std::size_t r = 0; r < 4; ++r)
                w.stance_lagged_[g][r] =
                    g < w.gangs_.size() ? w.gangs_[g].stance[r] : 2;
        // (armory rows 6..9 and the graph-series vectors were already
        // reset by the v2 interior reads; hire tags default at parse.)
    }
    // ---- v23 tail (wave 13): the snitch person identity --------------------
    // Pre-v23: NO overwrite — the fresh scene-build rolls stand. They are
    // deterministic per scene (boot RNG), so cold/menu/F9 topologies agree;
    // an in-session load's live values are replaced by the scene rebuild
    // that precedes this apply (no leak — the v22-default lesson holds).
    if (version >= 23) {
        for (int g = 0; g < 4; ++g) {
            auto& sn = w.snitch_[static_cast<std::size_t>(g)];
            sn.quality = in.get<std::uint8_t>();
            // Out-of-range tail-field refusal (the v19 speed-gate
            // convention): the writer only emits 1..3 (rand%3+1); the
            // retail stream-read's own floor is the min-1 clamp.
            if (sn.quality < 1 || sn.quality > 3) return false;
            sn.hostility = in.get<std::int16_t>();
            sn.fear = in.get<std::int16_t>();
        }
        if (!in.ok) return false;
    }
    // ---- v25 tail (wave 16): booked disposals + non-master ownership ------
    // Pre-v25 defaults: no booked disposals (the surface did not exist) and
    // the type-6/7 / gang-lot runner bindings stay lost exactly as those
    // sessions' own binaries lost them (documented legacy default).
    std::vector<std::pair<std::uint32_t, std::uint8_t>> disposal_books;
    if (version >= 25) {
        const std::uint32_t nd = in.get<std::uint32_t>();
        if (!in.ok || !w.grid_ || nd > w.grid_->cells().size())
            return false;
        auto& cells25 = w.grid_->cells_mutable();
        for (std::uint32_t k = 0; k < nd; ++k) {
            const std::uint32_t idx = in.get<std::uint32_t>();
            const std::uint8_t pend = in.get<std::uint8_t>();
            const std::int8_t rg = in.get<std::int8_t>();
            const std::uint32_t re = in.get<std::uint32_t>();
            if (!in.ok || idx >= cells25.size()) return false;
            if (pend > 2 || rg > 3) return false;   // corrupt-field refusal
            // FLAG-100: the booking is the flag word's bits now; the word's
            // tails load later, so the booking's write is replayed after them.
            if (pend != 0) disposal_books.emplace_back(idx, pend);
            cells25[idx].runner_gang = rg;
            cells25[idx].runner_entity = re;
        }
        if (!in.ok) return false;
    }
    // ---- v26 tail (wave 19): rail mover mid-route state --------------------
    // Stream-read here (in order), applied after the rail rebind below.
    struct V26Tram {
        std::uint32_t idx;
        std::uint8_t line;
        std::int8_t dir;
    };
    std::vector<V26Tram> v26_trams;
    std::uint32_t v26_train_idx1 = 0;
    std::uint8_t v26_train_state = 0;
    std::int16_t v26_train_speed = 0;
    std::int8_t v26_train_dir = 1;
    std::uint16_t v26_train_dwell = 0, v26_train_ramp = 0;
    bool v26_present = false;
    if (version >= 26) {
        const std::uint32_t nt = in.get<std::uint32_t>();
        if (!in.ok || nt > w.entities_.all().size()) return false;
        v26_trams.reserve(nt);
        for (std::uint32_t k = 0; k < nt; ++k) {
            V26Tram t;
            t.idx = in.get<std::uint32_t>();
            t.line = in.get<std::uint8_t>();
            t.dir = in.get<std::int8_t>();
            if (!in.ok || t.idx >= w.entities_.all().size() ||
                (t.dir != -1 && t.dir != 0 && t.dir != 1))
                return false;
            v26_trams.push_back(t);
        }
        v26_train_idx1 = in.get<std::uint32_t>();
        v26_train_state = in.get<std::uint8_t>();
        v26_train_speed = in.get<std::int16_t>();
        v26_train_dir = in.get<std::int8_t>();
        v26_train_dwell = in.get<std::uint16_t>();
        v26_train_ramp = in.get<std::uint16_t>();
        if (!in.ok || v26_train_state > 4 ||
            v26_train_idx1 > w.entities_.all().size() ||
            (v26_train_dir != -1 && v26_train_dir != 1) ||
            v26_train_speed < 0 ||
            v26_train_speed > RailSystem::kTrainTopSpeed)
            return false;
        // W19-2 rider: the predefined-hood used flags override the scene
        // re-seed (the session's hires stay consumed across the load).
        for (std::size_t i = 0; i < w.hoods_used_.size(); ++i) {
            const std::uint8_t f = in.get<std::uint8_t>();
            if (!in.ok || f > 1) return false;
            w.hoods_used_[i] = f;
        }
        // W19-3 rider: the HoF runtime feeds + the career stamp override
        // the fresh zeros (the authored s15 baselines re-seeded already).
        // The two old "lifetime" words are skipped — the composite
        // reads the restored live ledger (the v7 ledgers tail) instead.
        for (std::size_t g = 0; g < 4; ++g) {
            (void)in.get<std::int64_t>();
            (void)in.get<std::int64_t>();
            // KILL-CREDIT: the old session kill credit is read and
            // dropped - retail's +0x4D0 holds the authored base all game.
            const std::int32_t k = in.get<std::int32_t>();
            if (!in.ok || k < 0) return false;   // writer never emits <0
        }
        w.career_stamp_ = in.get<std::uint32_t>();
        if (!in.ok) return false;
        v26_present = true;
    }
    // ---- v27 tail (wave 21): abduction custody flags ---------------
    // Parallel over the STAGED v13 abduction list (the v22 pattern); the
    // system overlay below moves it into the order system. Pre-v27 files:
    // held=false (exact — their model released every captive at order
    // completion, so no registered custody could exist on disk).
    if (version >= 27) {
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n != v13_abductions.size()) return false;
        for (std::uint32_t i = 0; i < n; ++i) {
            const std::uint8_t h = in.get<std::uint8_t>();
            if (!in.ok || h > 1) return false;
            v13_abductions[i].held = h != 0;
        }
    }
    // ---- v28 tail: racket state off the business masters ---------
    // (a) the saved list is authoritative over the scene rebuild's
    // stock bindings (zeroed first). Pre-v28 files were written by binaries
    // that bound no section-12 link, so the rebuild's non-business stock
    // bindings are undone (business masters already took the v3 block).
    // (The biz block above already refused a grid-less world.)
    {
        auto& rcells = w.grid_->cells_mutable();
        if (version >= 28) {
            for (Cell& c : rcells)
                if (!is_biz_master(c)) {
                    c.racket_gang = -1;
                    c.racket_level = 0;
                }
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n > rcells.size()) return false;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint32_t idx = in.get<std::uint32_t>();
                const std::int8_t g = in.get<std::int8_t>();
                const std::uint8_t lvl = in.get<std::uint8_t>();
                if (!in.ok || idx >= rcells.size() || g < 0 || g > 3 ||
                    is_biz_master(rcells[idx]))
                    return false;
                rcells[idx].racket_gang = g;
                rcells[idx].racket_level = lvl;
            }
            // (b) the HoF high-water fields override the scene
            // rebuild's authored seeds. Pre-v28: the seeds stand — exact,
            // no pre-v28 binary ever raised them.
            for (std::size_t g = 0; g < 4; ++g)
                for (std::size_t b = 0; b < 5; ++b)
                    w.hof_base_[g][b] = in.get<std::int32_t>();
            if (!in.ok) return false;
            // (c) the milestone latches + mgr[201] + the lead.
            // Pre-v28: the scene's authored latches stand and no lead (the
            // generators did not exist; the next rollover builds one).
            for (std::size_t g = 0; g < 4; ++g)
                w.news_latch_[g] = in.get<std::uint32_t>();
            w.news_city_blocks_ = in.get<std::uint32_t>();
            for (std::string* s :
                 {&w.news_lead_.headline, &w.news_lead_.subline}) {
                const std::uint16_t len = in.get<std::uint16_t>();
                if (!in.ok) return false;
                s->assign(len, '\0');
                in.raw(s->data(), len);
            }
            w.news_lead_.subject_index1 = in.get<std::uint32_t>();
            w.news_lead_.week = in.get<std::uint32_t>();
            if (!in.ok || w.news_lead_.subject_index1 > w.entities_.all().size())
                return false;
        } else if (w.extras_.cell_links.ok) {
            for (const auto& l : w.extras_.cell_links.links) {
                if (!l.has_racket) continue;
                Cell* c = w.grid_->at_mutable(l.fine_col, l.fine_row);
                if (c && !is_biz_master(*c)) {
                    c->racket_gang = -1;
                    c->racket_level = 0;
                }
            }
        }
    }
    // ---- v29 tail: police / FBI / tax state ------------------------
    // (a) the GangCommand FBI suspicion words. Pre-v29: the scene
    // rebuild's 0 stands (exact — no earlier binary kept the word).
    if (version >= 29) {
        for (std::size_t g = 0; g < 4; ++g) {
            const std::int16_t v = in.get<std::int16_t>();
            if (g < w.gangs_.size()) w.gangs_[g].fbi_suspicion = v;
        }
        if (!in.ok) return false;
        // (b) the evasion rings, sparse and authoritative.
        // Pre-v29: every ring stays zero (exact — no earlier binary kept
        // one, and the scene rebuild starts them empty).
        auto& rall = w.entities_.all_mutable();
        for (Entity& e : rall) {
            e.evasion_ring.fill(0);
            e.evasion_slot = 0;
        }
        const std::uint32_t nr = in.get<std::uint32_t>();
        if (!in.ok || nr > rall.size()) return false;
        for (std::uint32_t k = 0; k < nr; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t slot = in.get<std::uint8_t>();
            if (!in.ok || i >= rall.size() || slot > 15) return false;
            rall[i].evasion_slot = slot;
            for (std::int32_t& v : rall[i].evasion_ring)
                v = in.get<std::int32_t>();
        }
        if (!in.ok) return false;
        // (c) the FBI zeal byte. Pre-v29: the scene rebuild's
        // authored section-10 byte stands (exact — no binary ever changed
        // it: the chief-replacement re-roll 0x4F80D0 is unported).
        w.justice_.fbi().zeal = in.get<std::uint8_t>();
        if (!in.ok) return false;
    }

    // ---- v30 tail: retail rail run state -------
    // Stream-read here, applied with the v26 words after the rail rebind.
    std::vector<std::uint32_t> v30_tram_seq;
    std::uint32_t v30_tram_counter = 0, v30_rng = 0;
    std::uint8_t v30_arrived = 0, v30_carriages = 4;
    std::int32_t v30_brake = 0, v30_stop = 0;
    const bool v30_present = version >= 30;
    if (v30_present) {
        const std::uint32_t nt = in.get<std::uint32_t>();
        if (!in.ok || nt != v26_trams.size()) return false;
        v30_tram_seq.resize(nt);
        for (auto& s : v30_tram_seq) s = in.get<std::uint32_t>();
        v30_tram_counter = in.get<std::uint32_t>();
        v30_arrived = in.get<std::uint8_t>();
        v30_carriages = in.get<std::uint8_t>();
        v30_brake = in.get<std::int32_t>();
        v30_stop = in.get<std::int32_t>();
        v30_rng = in.get<std::uint32_t>();
        if (!in.ok || v30_arrived > 1 || v30_carriages < 2 ||
            v30_carriages > RailSystem::kUnits - 1)
            return false;
    }

    // ---- v31 tail: the premises front tiles ---------
    if (version >= 31) {
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok || np != v3_prem_idx.size()) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint16_t tc = in.get<std::uint16_t>();
            const std::uint16_t tr = in.get<std::uint16_t>();
            if (!in.ok) return false;
            // (a slot the churn replay cleared since keeps no premises)
            auto& pr = cells[v3_prem_idx[k]].premises;
            if (!pr) continue;
            pr->tile_col = tc;
            pr->tile_row = tr;
        }
    }

    // ---- v32 tail: projectile flight state ---------------
    // Parallel over the fire block's records. Pre-v32 files wrote the
    // remaining COUNTDOWN in the i32 slot the fire block now reads as T, and
    // no flight state: those load as t = 0 at rest on frame 0 (exact for
    // every pre-v32 producer — they only planted motionless projectiles; the
    // bomb's t >= T and the incendiary's t > T then run off the remaining
    // countdown, the old binaries' frame bytes were never kept).
    if (version >= 32) {
        auto& projs = w.fire_.projectiles_mutable();
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n != projs.size()) return false;
        for (Projectile& p : projs) {
            p.elapsed = in.get<std::int32_t>();
            p.facing = in.get<std::uint8_t>();
            p.frame = in.get<std::uint8_t>();
            p.facing_flip = in.get<std::uint8_t>();
            p.landed = in.get<std::uint8_t>();
            p.vel_x = in.get<std::int16_t>();
            p.vel_y = in.get<std::int16_t>();
            p.altitude = in.get<std::uint8_t>();
            if (!in.ok || p.landed > 1) return false;
        }
    }

    // ---- v33 tail: the retail race record ---
    {
        auto& pol = w.politics_;
        const std::size_t nstore = w.entities_.all().size();
        if (version >= 33) {
            pol.race_phase = in.get<std::uint8_t>();
            const std::uint8_t fl = in.get<std::uint8_t>();
            pol.race_repeat = (fl & 1) != 0;
            pol.principal_a_is_mayor = (fl & 2) != 0;
            pol.mayor_org = (fl & 4) != 0;
            for (auto& e : pol.race_extras) e = in.get<std::int8_t>();
            pol.mayor_counter = in.get<std::int32_t>();
            const std::uint32_t nd = in.get<std::uint32_t>();
            if (!in.ok || pol.race_phase > 7 || nd > nstore) return false;
            pol.drafted.assign(nd, 0);
            for (auto& d : pol.drafted) {
                d = in.get<std::uint32_t>();
                if (d == 0 || d > nstore) return false;
            }
            for (const std::int8_t e : pol.race_extras)
                if (e < -1 || e > 3) return false;
            if (!in.ok) return false;
        } else {
            // Pre-v33 (the old week%26 cadence: race at %26 == 20, day at
            // %26 == 0): a live race maps onto the phase it had reached,
            // its campaigning gangs stand in index order, the officials in
            // its slots count as drafted, and City Hall's org restarts its
            // counter at 4 — explicit, so both load topologies agree.
            pol.race_repeat = false;
            pol.principal_a_is_mayor = false;
            pol.race_extras.fill(-1);
            pol.drafted.clear();
            pol.mayor_org = true;
            pol.mayor_counter = 4;
            pol.race_phase = 0;
            if (pol.race_active) {
                const std::uint32_t into =
                    static_cast<std::uint32_t>(week) % 26;
                pol.race_phase = static_cast<std::uint8_t>(
                    into >= 20 ? std::min<std::uint32_t>(into - 19, 5) : 5);
                std::size_t k = 0;
                for (std::size_t g = 0; g < 4; ++g)
                    if (pol.campaigning[g])
                        pol.race_extras[k++] = static_cast<std::int8_t>(g);
                if (pol.principal_a_index1) pol.drafted.push_back(pol.principal_a_index1);
                if (pol.principal_b_index1) pol.drafted.push_back(pol.principal_b_index1);
            }
        }
        pol.tallies.fill(0);   // derived: every tally call recomputes it
    }

    // ---- v34 tail: payroll / police / economy leftovers ----------
    // (a) the runtime persons' Business and Organisation bytes (and the
    // retired hire pool's, dropped). Pre-v34: the scene rebuild's authored
    // bytes for the scene's persons; runtime hires keep the Entity default 128 (no
    // earlier binary rolled them).
    if (version >= 34) {
        auto& all = w.entities_.all_mutable();
        std::vector<Entity*> rt;
        for (Entity& e : all)
            if (e.source_section >= 0xFE) rt.push_back(&e);
        const std::uint32_t nrt = in.get<std::uint32_t>();
        if (!in.ok || nrt != rt.size()) return false;
        for (Entity* e : rt) {
            e->business = in.get<std::uint8_t>();
            e->organisation = in.get<std::uint8_t>();
        }
        const std::uint32_t nhp = in.get<std::uint32_t>();
        if (!in.ok || nhp != w.legacy_hire_pool_n_) return false;
        for (std::uint32_t k = 0; k < 2 * nhp; ++k) (void)in.get<std::uint8_t>();
        if (!in.ok) return false;
        // (b) the legal records' owned words. Pre-v34: the scene's
        // authored section-1 words (no earlier binary recounted them).
        const std::uint32_t nrec = in.get<std::uint32_t>();
        const std::size_t have =
            w.econ_state_ ? w.econ_state_->records.size() : 0;
        if (!in.ok || nrec != have) return false;
        for (std::uint32_t k = 0; k < nrec; ++k)
            for (std::uint16_t& v : w.econ_state_->records[k].owned_per_gang)
                v = in.get<std::uint16_t>();
        if (!in.ok) return false;
        // (c) the attitude pairs + flag-A bytes, sparse and
        // authoritative. Pre-v34: the neutral 128s, no flags (exact — no
        // earlier binary wrote them).
        for (Entity& e : all) {
            e.attitude_hostility.fill(128);
            e.attitude_fear.fill(128);
            e.payroll_flags = 0;
            e.payroll.clear();
        }
        const std::uint32_t na = in.get<std::uint32_t>();
        if (!in.ok || na > all.size()) return false;
        for (std::uint32_t k = 0; k < na; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= all.size()) return false;
            for (std::uint8_t& v : all[i].attitude_hostility) v = in.get<std::uint8_t>();
            for (std::uint8_t& v : all[i].attitude_fear) v = in.get<std::uint8_t>();
            all[i].payroll_flags = in.get<std::uint8_t>();
            if (!in.ok || all[i].payroll_flags > 0xF) return false;
        }
        // (d) the payroll lists. Pre-v34: empty (exact).
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok || np > all.size()) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || i >= all.size() || n > all.size()) return false;
            auto& list = all[i].payroll;
            list.resize(n);
            for (Entity::PayrollNode& node : list) {
                node.officer_index1 = in.get<std::uint32_t>();
                node.fee = in.get<std::int32_t>();
                node.half_paid = in.get<std::uint8_t>() != 0;
                if (!in.ok || node.officer_index1 == 0 ||
                    node.officer_index1 > all.size())
                    return false;
            }
        }
        // (e) the crackdown latch. Pre-v34: disarmed (exact).
        const std::uint8_t latch = in.get<std::uint8_t>();
        if (!in.ok || latch > 1) return false;
        w.justice_.fbi().payroll_crackdown = latch != 0;
    }

    // ---- v35 tail: the hire candidates' attitude pairs (dropped:
    // The pool is retired) and the persons' +0x20 crime channel.
    if (version >= 35) {
        const std::uint32_t nhp = in.get<std::uint32_t>();
        if (!in.ok || nhp != w.legacy_hire_pool_n_) return false;
        for (std::uint32_t k = 0; k < 8 * nhp; ++k) (void)in.get<std::uint8_t>();
        if (!in.ok) return false;
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) e.attitude_crime.fill(0);
        const std::uint32_t nc = in.get<std::uint32_t>();
        if (!in.ok || nc > all.size()) return false;
        for (std::uint32_t k = 0; k < nc; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= all.size()) return false;
            for (std::uint8_t& v : all[i].attitude_crime) v = in.get<std::uint8_t>();
        }
        if (!in.ok) return false;
    }

    // ---- v36 tail: the paper's event book. Pre-v36: an
    // empty death book and no late lead.
    w.telemetry_.wk_death_book.clear();
    w.news_late_lead_ = World::NewsLead{};
    if (version >= 36) {
        const std::size_t nents = w.entities_.all().size();
        const std::uint32_t nd = in.get<std::uint32_t>();
        if (!in.ok || nd > nents) return false;
        for (std::uint32_t k = 0; k < nd; ++k) {
            DeathNote n;
            n.index1 = in.get<std::uint32_t>();
            n.cause = in.get<std::uint8_t>();
            if (!in.ok || n.index1 == 0 || n.index1 > nents || n.cause > 2)
                return false;
            w.telemetry_.wk_death_book.push_back(n);
        }
        for (std::string* s :
             {&w.news_late_lead_.headline, &w.news_late_lead_.subline}) {
            const std::uint16_t len = in.get<std::uint16_t>();
            if (!in.ok) return false;
            s->assign(len, '\0');
            in.raw(s->data(), len);
        }
        w.news_late_lead_.subject_index1 = in.get<std::uint32_t>();
        w.news_late_lead_.week = in.get<std::uint32_t>();
        const std::uint8_t np = in.get<std::uint8_t>();
        if (!in.ok || np > 8 || w.news_late_lead_.subject_index1 > nents)
            return false;
        for (std::uint8_t k = 0; k < np; ++k) {
            const std::uint32_t p = in.get<std::uint32_t>();
            if (!in.ok || p > nents) return false;
            w.news_late_lead_.photos.push_back(p);
        }
    }

    // ---- v37 tail: the person-stream bytes, sparse
    // and authoritative. Pre-v37: the scene rebuild's authored bytes.
    if (version >= 37) {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) {
            e.weapon = 0;
            e.wage_demand = 0;
            e.baked_wage = 0;
            e.intelligence = 128;
            e.ethnic = e.first_name = e.second_name = 0;
            e.home_col = e.home_row = 0;
            e.has_home = false;
            e.joined_week = 0;
        }
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok || np > all.size()) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= all.size()) return false;
            Entity& e = all[i];
            e.weapon = in.get<std::uint8_t>();
            e.wage_demand = in.get<std::uint16_t>();
            e.baked_wage = in.get<std::uint16_t>();
            e.intelligence = in.get<std::uint8_t>();
            e.ethnic = in.get<std::uint8_t>();
            e.first_name = in.get<std::uint8_t>();
            e.second_name = in.get<std::uint8_t>();
            e.home_col = in.get<std::uint8_t>();
            e.home_row = in.get<std::uint8_t>();
            const std::uint8_t hh = in.get<std::uint8_t>();
            if (!in.ok || hh > 1) return false;
            e.has_home = hh != 0;
            e.joined_week = in.get<std::uint32_t>();
        }
        const std::uint32_t nhp = in.get<std::uint32_t>();
        if (!in.ok || nhp != w.legacy_hire_pool_n_) return false;
        for (std::uint32_t k = 0; k < 4 * nhp; ++k) (void)in.get<std::uint8_t>();
        for (std::int32_t& v : w.power_share_) v = in.get<std::int32_t>();
        const std::uint32_t norg = in.get<std::uint32_t>();
        if (!in.ok || norg != w.newspaper_orgs_.size()) return false;
        for (NewspaperOrg& org : w.newspaper_orgs_) {
            for (std::uint8_t& v : org.hostility) v = in.get<std::uint8_t>();
            for (std::uint8_t& v : org.fear) v = in.get<std::uint8_t>();
        }
        if (!in.ok) return false;
    } else {
        w.compute_power_share();   // pre-v37: recomputed off the loaded state
    }

    // ---- v38 tail: Pre-v38: empty armories.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) e.lt_armory.fill(0);
        if (version >= 38) {
            const std::uint32_t nh = in.get<std::uint32_t>();
            if (!in.ok || nh > all.size()) return false;
            for (std::uint32_t k = 0; k < nh; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                for (std::int32_t& v : all[i].lt_armory) v = in.get<std::int32_t>();
            }
            // (b) skills_aux (authoritative; pre-v38 the scene's).
            for (Entity& e : all) e.skills_aux.fill(128);
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok || ns > all.size()) return false;
            for (std::uint32_t k = 0; k < ns; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                for (std::uint8_t& v : all[i].skills_aux) v = in.get<std::uint8_t>();
            }
            const std::uint32_t nhp = in.get<std::uint32_t>();
            if (!in.ok || nhp != w.legacy_hire_pool_n_) return false;
            for (std::uint32_t k = 0; k < 5 * nhp; ++k) (void)in.get<std::uint8_t>();
            // (d) face words (+ the rolled gender).
            for (Entity& e : all) e.face_bits = 0;
            const std::uint32_t nf = in.get<std::uint32_t>();
            if (!in.ok || nf > all.size()) return false;
            for (std::uint32_t k = 0; k < nf; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                all[i].face_bits = in.get<std::uint32_t>();
                all[i].gender = in.get<std::uint8_t>();
            }
            if (!in.ok) return false;
        }
    }
    // ---- v39 tail: lt_vehicles. Pre-v39: empty lists.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) e.lt_vehicles.fill(0);
        if (version >= 39) {
            const std::uint32_t nv = in.get<std::uint32_t>();
            if (!in.ok || nv > all.size()) return false;
            for (std::uint32_t k = 0; k < nv; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                for (std::int32_t& v : all[i].lt_vehicles) v = in.get<std::int32_t>();
            }
            if (!in.ok) return false;
        }
    }
    // ---- v40 tail: (a) squads. Pre-v40: none.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) {
            e.squad.clear();
            e.squad_leader1 = 0;
            e.squad_released = false;
        }
        if (version >= 40) {
            const std::uint32_t nl = in.get<std::uint32_t>();
            if (!in.ok || nl > all.size()) return false;
            for (std::uint32_t k = 0; k < nl; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                all[i].squad_released = in.get<std::uint8_t>() != 0;
                const std::uint32_t nm = in.get<std::uint32_t>();
                if (!in.ok || nm > all.size()) return false;
                for (std::uint32_t j = 0; j < nm; ++j) {
                    const std::uint32_t m1 = in.get<std::uint32_t>();
                    if (!in.ok || m1 == 0 || m1 > all.size()) return false;
                    all[i].squad.push_back(m1);
                    all[m1 - 1].squad_leader1 = i + 1;
                }
            }
            if (!in.ok) return false;
        }
    }
    // ---- v40 tail (b): order areas + cell order flags. Pre-v40:
    // every order arrives without an area (seed_area records the
    // destination point on first use), no cell flags, flags week = now.
    {
        if (w.grid_)
            for (Cell& c : w.grid_->cells_mutable()) c.order_flags = 0;
        w.orders_.flags_week_ = week;
        if (version >= 40) {
            const auto get_area = [&](OrderArea& a) -> bool {
                const std::uint16_t aw = in.get<std::uint16_t>();
                const std::uint16_t ah = in.get<std::uint16_t>();
                const std::uint32_t nb = in.get<std::uint32_t>();
                if (!in.ok || nb > 65536u) return false;
                // The bitmap's byte count is checked against
                // (w, h) BEFORE it is sized from them (OrderArea::resize:
                // one bit a cell, rounded up). Sizing first asked for up to
                // 0xFFFF x 0xFFFF bits, 512 MiB, to refuse a file.
                const std::uint64_t cells = static_cast<std::uint64_t>(aw) * ah;
                if ((cells ? ((cells - 1) >> 3) + 1 : 0) != nb) return false;
                a.resize(aw, ah);
                if (a.bits.size() != nb) return false;
                for (std::uint8_t& b : a.bits) b = in.get<std::uint8_t>();
                return in.ok;
            };
            OrderArea scratch;
            const std::uint32_t np = in.get<std::uint32_t>();
            if (!in.ok) return false;
            for (std::uint32_t k = 0; k < np; ++k) {
                const std::uint32_t g = in.get<std::uint32_t>();
                const std::uint32_t e = in.get<std::uint32_t>();
                if (!get_area(scratch)) return false;
                if (g < w.week_plans_.size() && e < w.week_plans_[g].entries.size())
                    w.week_plans_[g].entries[e].order.area = scratch;
            }
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok) return false;
            for (std::uint32_t k = 0; k < ns; ++k) {
                const std::uint32_t ei = in.get<std::uint32_t>();
                const std::uint32_t pos = in.get<std::uint32_t>();
                if (!get_area(scratch)) return false;
                // The order book is still staged (v13_slots; applied after
                // the tails) — patch the staged queues.
                for (OrderSystem::Slot& slot : v13_slots) {
                    if (slot.entity_index != ei) continue;
                    if (pos == 0) {
                        if (Order* cur = slot.q.current_mutable()) cur->area = scratch;
                    } else if (pos - 1 < slot.q.pending().size()) {
                        slot.q.pending_mutable()[pos - 1].area = scratch;
                    }
                    break;
                }
            }
            const std::uint32_t nm = in.get<std::uint32_t>();
            if (!in.ok) return false;
            for (std::uint32_t k = 0; k < nm; ++k) {
                const std::uint32_t mi = in.get<std::uint32_t>();
                const std::uint32_t e = in.get<std::uint32_t>();
                if (!get_area(scratch)) return false;
                if (mi < v13_meetings.size() && e < v13_meetings[mi].captured.size())
                    v13_meetings[mi].captured[e].order.area = scratch;
            }
            w.orders_.flags_week_ = in.get<std::uint32_t>();
            const std::uint32_t nf = in.get<std::uint32_t>();
            if (!in.ok) return false;
            for (std::uint32_t k = 0; k < nf; ++k) {
                const std::uint32_t ci = in.get<std::uint32_t>();
                const std::uint8_t f = in.get<std::uint8_t>();
                if (!in.ok) return false;
                if (w.grid_ && ci < w.grid_->cells().size())
                    w.grid_->cells_mutable()[ci].order_flags = f;
            }
        }
    }
    // ---- v41 tail: latches. Pre-v41: 0.
    for (GangDef& gd : w.gangs_) gd.ai_recruit_latch = 0;
    if (version >= 41) {
        for (std::size_t g = 0; g < 4; ++g) {
            const std::uint8_t v = in.get<std::uint8_t>();
            if (g < w.gangs_.size()) w.gangs_[g].ai_recruit_latch = v;
        }
        if (!in.ok) return false;
    }
    // ---- v42 tail: the Deaths section lines. Pre-v42:
    // none (the loaded week's paper shows no Deaths stories).
    w.news_death_lines_.clear();
    if (version >= 42) {
        const std::uint32_t nl = in.get<std::uint32_t>();
        if (!in.ok || nl > 4096) return false;
        for (std::uint32_t k = 0; k < nl; ++k) {
            const std::uint16_t len = in.get<std::uint16_t>();
            if (!in.ok) return false;
            std::string s(len, '\0');
            in.raw(s.data(), len);
            if (!in.ok) return false;
            w.news_death_lines_.push_back(std::move(s));
        }
    }
    // ---- v43 tail: street-look state. Pre-v43: all zero
    // (the per-id phase still spreads the cadence; no slot, no cooldown).
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) {
            e.look_tick = 0;
            e.seen_cooldown.fill(0);
            e.threat.fill(0);
            e.threat_count = 0;
        }
        w.look_alive_prev_.clear();   // re-latched from the loaded flags
        if (version >= 43) {
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok || ns > all.size()) return false;
            for (std::uint32_t k = 0; k < ns; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                Entity& e = all[i];
                e.look_tick = in.get<std::uint8_t>();
                for (std::uint8_t& c : e.seen_cooldown) c = in.get<std::uint8_t>();
                for (std::uint32_t& t : e.threat) {
                    t = in.get<std::uint32_t>();
                    if (t > all.size()) t = 0;
                }
                e.threat_count = static_cast<std::uint8_t>(in.get<std::uint8_t>() & 3u);
            }
            if (!in.ok) return false;
        }
    }
    // ---- v44 tail: burning / flee goals. Pre-v44:
    // nobody burning or fleeing.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) {
            e.burning = false;
            e.burn_timer = 0;
            e.burn_dx = e.burn_dy = 0;
            e.flee_from1 = 0;
        }
        if (version >= 44) {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n > all.size()) return false;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                all[i].burning = in.get<std::uint8_t>() != 0;
                all[i].burn_timer = in.get<std::uint8_t>();
                all[i].burn_dx = in.get<std::int8_t>();
                all[i].burn_dy = in.get<std::int8_t>();
                all[i].flee_from1 = in.get<std::uint32_t>();
                if (all[i].flee_from1 > all.size()) return false;
            }
            if (!in.ok) return false;
        }
    }
    // ---- v45 tail: the order-result log. Pre-v45:
    // empty. Applied after the orders rebind below (a fresh bind clears it).
    std::vector<OrderResult> v45_results;
    if (version >= 45) {
        const std::uint32_t nr = in.get<std::uint32_t>();
        if (!in.ok || nr > 4096) return false;
        for (std::uint32_t k = 0; k < nr; ++k) {
            OrderResult r;
            r.reporter_index1 = in.get<std::uint32_t>();
            r.gang = in.get<std::int8_t>();
            r.kind = static_cast<OrderKind>(in.get<std::uint8_t>());
            r.code = in.get<std::uint8_t>();
            r.dest_col = in.get<std::uint16_t>();
            r.dest_row = in.get<std::uint16_t>();
            const std::uint32_t m = in.get<std::uint32_t>();
            if (!in.ok || m > 4096) return false;
            for (std::uint32_t j = 0; j < m; ++j)
                r.names_index1.push_back(in.get<std::uint32_t>());
            if (!in.ok) return false;
            v45_results.push_back(std::move(r));
        }
    }
    // ---- v46 tail: run bits onto the STAGED agents
    // (moved into the world below). Pre-v46: every walk at Walk.
    if (version >= 46) {
        const std::uint32_t nr = in.get<std::uint32_t>();
        if (!in.ok || nr > v13_mstates.size()) return false;
        for (std::uint32_t q = 0; q < nr; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            v13_mstates[k].run = true;
        }
        const std::uint32_t nz = in.get<std::uint32_t>();
        if (!in.ok || nz > v13_mstates.size()) return false;
        for (std::uint32_t q = 0; q < nz; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            v13_mstates[k].zone_run = true;
        }
    }
    // ---- v47 tail: witness machinery. Pre-v47: empty
    // keepers, no latches (since eeda8e83 the first tick seeds each man with
    // his own cell, so nobody broadcasts on it), zero counters.
    {
        WitnessSystem& ws = w.witnesses_;
        ws.clear();
        for (Entity& e : w.entities_.all_mutable()) e.territory_gang = 0xFF;
        for (GangDef& gd : w.gangs_) {
            gd.witness_count = 0;
            gd.witness_on_turf = 0;
        }
        if (version >= 47) {
            ws.set_serial(in.get<std::uint64_t>());
            const std::uint32_t nk = in.get<std::uint32_t>();
            const std::size_t ncell = w.grid_ ? w.grid_->cells().size() : 0;
            if (!in.ok || nk > ncell) return false;
            for (std::uint32_t k = 0; k < nk; ++k) {
                const std::uint32_t ci = in.get<std::uint32_t>();
                if (!in.ok || ci >= ncell) return false;
                MarkerWitness& m = ws.keeper(ci);
                for (std::uint32_t& s1 : m.slot) s1 = in.get<std::uint32_t>();
                m.count = static_cast<std::uint8_t>(in.get<std::uint8_t>() & 3);
                m.gang_bits = in.get<std::uint8_t>();
                m.pending1 = in.get<std::uint32_t>();
                m.pending_code = in.get<std::uint8_t>();
            }
            const std::size_t ne = w.entities_.size();
            const std::uint32_t nl = in.get<std::uint32_t>();
            if (!in.ok || nl > ne) return false;
            // S26: the latch is as long as the men it has seen, no longer. Since eeda8e83
            // the first tick seeds a man past its end with his own cell (no broadcast); a
            // man inside it at 0xFFFFFFFF ("none") broadcasts. The writer keeps only the
            // seen entries, so the loaded latch ends at the last of them: a file written
            // before any tick (a fresh "New City #" save) loads an empty latch, as the
            // world that wrote it held, where assign(ne, none) made every gangster
            // broadcast on the first tick (r4_a5_a_new_city_save_loads_into_a_world_that_
            // played_something_else, "differ at the rollover: v47"). Reduction: a trailing
            // entry the writer held at "none" (a man at 0xFFFF / 0xFFFF when seeded) is
            // seeded again at his cell.
            ws.prev_cell().clear();
            for (std::uint32_t k = 0; k < nl; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                const std::uint32_t key = in.get<std::uint32_t>();
                if (!in.ok || i >= ne) return false;
                if (ws.prev_cell().size() <= i) ws.prev_cell().resize(i + 1, 0xFFFFFFFFu);
                ws.prev_cell()[i] = key;
            }
            const std::uint32_t np = in.get<std::uint32_t>();
            if (!in.ok || np > ne) return false;
            auto& all = w.entities_.all_mutable();
            for (std::uint32_t k = 0; k < np; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                const std::uint8_t tg = in.get<std::uint8_t>();
                if (!in.ok || i >= ne) return false;
                all[i].territory_gang = tg;
            }
            for (std::size_t g = 0; g < 4; ++g) {
                const std::int32_t a = in.get<std::int32_t>();
                const std::int32_t b = in.get<std::int32_t>();
                if (g < w.gangs_.size()) {
                    w.gangs_[g].witness_count = a;
                    w.gangs_[g].witness_on_turf = b;
                }
            }
            if (!in.ok) return false;
        }
    }
    // ---- v48 tail: lane offsets onto the STAGED cars.
    if (version >= 48) {
        const std::uint32_t nl = in.get<std::uint32_t>();
        if (!in.ok || nl > v13_cars.size()) return false;
        for (std::uint32_t q = 0; q < nl; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::int8_t lane = in.get<std::int8_t>();
            if (!in.ok || k >= v13_cars.size() || (lane != 24 && lane != 72 && lane != 48))
                return false;
            v13_cars[k].lane = lane;
        }
    }

    // ---- v50 tail: the top-6 table. Pre-v50: empty
    // (the next rollover's 0x5C4C20 rebuild fills it).
    w.top_six_ = TopSix{};
    if (version >= 50) {
        TopSix t;
        t.count = in.get<std::uint32_t>();
        for (std::uint32_t& i1 : t.slot) i1 = in.get<std::uint32_t>();
        if (!in.ok || t.count > t.slot.size()) return false;
        w.top_six_ = t;
    }
    // ---- v51 tail: . Pre-v51: zero / 56.
    for (Entity& e : w.entities_.all_mutable()) e.team_box = 0;
    for (GangDef& gd : w.gangs_) {
        gd.week_protection_take = 0;
        gd.week_raid_take = 0;
    }
    for (auto& row : w.intel_)
        for (RivalIntel& in2 : row) in2.income_task = 56;
    if (version >= 51) {
        const std::size_t ne = w.entities_.size();
        const std::uint32_t nb = in.get<std::uint32_t>();
        if (!in.ok || nb > ne) return false;
        auto& all = w.entities_.all_mutable();
        for (std::uint32_t k = 0; k < nb; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::int32_t box = in.get<std::int32_t>();
            if (!in.ok || i >= ne) return false;
            all[i].team_box = box;
        }
        for (std::size_t g = 0; g < 4; ++g) {
            const std::int32_t a = in.get<std::int32_t>();
            const std::int32_t b = in.get<std::int32_t>();
            if (g < w.gangs_.size()) {
                w.gangs_[g].week_protection_take = a;
                w.gangs_[g].week_raid_take = b;
            }
        }
        for (std::size_t g = 0; g < 4; ++g)
            for (std::size_t r = 0; r < 4; ++r) {
                const std::int32_t t = in.get<std::int32_t>();
                if (!in.ok || t < 54 || t > 57) return false;
                w.intel_[g][r].income_task = t;
            }
        const std::int32_t ctr = in.get<std::int32_t>();
        const std::int32_t owed = in.get<std::int32_t>();
        const std::uint32_t ns = in.get<std::uint32_t>();
        if (!in.ok || ns > ne) return false;
        w.spies_.clear();
        w.spies_.set_counters(ctr, owed);
        for (std::uint32_t k = 0; k < ns; ++k) {
            SpyPatrol::Spy s;
            s.entity_index = in.get<std::uint32_t>();
            s.phase = in.get<std::uint8_t>();
            s.wait = in.get<std::int32_t>();
            s.wp_index = in.get<std::uint16_t>();
            s.slot = in.get<std::uint32_t>();
            s.b98 = in.get<std::uint8_t>();
            s.b99 = in.get<std::uint8_t>();
            s.b9a = in.get<std::uint8_t>();
            for (SpyPatrol::Waypoint& wp : s.wp) {
                wp.col = in.get<std::uint16_t>();
                wp.row = in.get<std::uint16_t>();
                wp.sub_x = in.get<std::uint8_t>();
                wp.sub_y = in.get<std::uint8_t>();
            }
            if (!in.ok || s.entity_index >= ne || s.phase > 2 ||
                all[s.entity_index].raw_tag != 36)
                return false;
            w.spies_.add(s);
        }
    }
    // ---- v53 tail: the cell event byte + the block
    // event counters. Pre-v53: all zero.
    if (version >= 53) {
        CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        const std::uint32_t ne = in.get<std::uint32_t>();
        if (!in.ok || (ne > 0 && (!g || ne > g->cells().size()))) return false;
        for (std::uint32_t q = 0; q < ne; ++q) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t v = in.get<std::uint8_t>();
            if (!in.ok || i >= g->cells().size()) return false;
            g->cells_mutable()[i].event_flags = v;
        }
        const std::uint32_t nb = in.get<std::uint32_t>();
        const std::size_t blocks =
            g ? static_cast<std::size_t>(g->width()) * g->height() : 0;
        if (!in.ok || nb > blocks) return false;
        for (std::uint32_t q = 0; q < nb; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::int16_t c = in.get<std::int16_t>();
            const std::uint8_t h = in.get<std::uint8_t>();
            if (!in.ok || k >= blocks) return false;
            CityGrid::BlockEvents* b = g->block_events_mutable(k);
            b->count = c;
            b->heat = h;
        }
        const std::uint16_t sl = in.get<std::uint16_t>();
        if (!in.ok) return false;
        w.news_lead_.subject_name.assign(sl, '\0');
        in.raw(w.news_lead_.subject_name.data(), sl);
        if (!in.ok) return false;
        for (auto* list :
             {&w.orders_.news_events_, &w.orders_.news_closed_events_}) {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n > 1000000u) return false;
            list->clear();
            for (std::uint32_t q = 0; q < n; ++q) {
                OrderSystem::NewsEvent ev;
                ev.type = in.get<std::uint8_t>();
                ev.col = in.get<std::uint16_t>();
                ev.row = in.get<std::uint16_t>();
                ev.gang = in.get<std::uint8_t>();
                ev.amount = in.get<std::int32_t>();
                ev.flag = in.get<std::uint8_t>();
                if (!in.ok) return false;
                list->push_back(ev);
            }
        }
    }
    // ---- v54 tail: flame timers + rubble. Pre-v54: none.
    w.fire_.fire_visuals_mutable().clear();
    w.fire_.rubble_mutable().clear();
    if (version >= 54) {
        const std::uint32_t fv_n = in.get<std::uint32_t>();
        if (!in.ok || fv_n > 4096) return false;
        for (std::uint32_t i = 0; i < fv_n; ++i) {
            FireVisualTimer t;
            t.col = in.get<std::uint16_t>();
            t.row = in.get<std::uint16_t>();
            t.frame = in.get<std::uint8_t>();
            t.flag_frame = in.get<std::uint8_t>();
            t.calls = in.get<std::uint8_t>();
            w.fire_.fire_visuals_mutable().push_back(t);
        }
        const std::uint32_t rb_n = in.get<std::uint32_t>();
        if (!in.ok || rb_n > (1u << 20)) return false;
        for (std::uint32_t i = 0; i < rb_n; ++i) {
            RubbleRecord r;
            r.col = in.get<std::uint16_t>();
            r.row = in.get<std::uint16_t>();
            r.side = in.get<std::uint8_t>();
            w.fire_.rubble_mutable().push_back(r);
            if (w.grid_) {
                if (Cell* c = w.grid_->at_mutable(r.col, r.row))
                    c->props.push_back(FireSystem::rubble_prop(r.side));
            }
        }
        const std::uint32_t fall_n = in.get<std::uint32_t>();
        auto& fall_all = w.entities_.all_mutable();
        if (!in.ok || fall_n > fall_all.size()) return false;
        for (std::uint32_t i = 0; i < fall_n; ++i) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= fall_all.size()) return false;
            fall_all[k].falling = true;
        }
        const std::uint32_t stop_n = in.get<std::uint32_t>();
        if (!in.ok || stop_n > v13_cars.size()) return false;
        for (std::uint32_t i = 0; i < stop_n; ++i) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= v13_cars.size()) return false;
            v13_cars[k].stop_bit = true;
        }
        const std::uint32_t stopw_n = in.get<std::uint32_t>();
        if (!in.ok || stopw_n > v13_mstates.size()) return false;
        for (std::uint32_t i = 0; i < stopw_n; ++i) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            v13_mstates[k].stop_bit = true;
        }
        const std::uint32_t pd_n = in.get<std::uint32_t>();
        if (!in.ok || pd_n > (1u << 20)) return false;
        w.police_details_.clear();
        for (std::uint32_t i = 0; i < pd_n; ++i) {
            World::PoliceDetailRecord r;
            r.col = in.get<std::uint16_t>();
            r.row = in.get<std::uint16_t>();
            r.kind = in.get<std::uint8_t>();
            r.target = in.get<std::int32_t>();
            r.countdown = in.get<std::int32_t>();
            w.police_details_.push_back(r);
        }
        const std::uint32_t trip_n = in.get<std::uint32_t>();
        if (!in.ok || trip_n > v13_cars.size()) return false;
        for (std::uint32_t i = 0; i < trip_n; ++i) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::uint16_t dc = in.get<std::uint16_t>();
            const std::uint16_t dr = in.get<std::uint16_t>();
            const std::uint32_t m = in.get<std::uint32_t>();
            if (!in.ok || k >= v13_cars.size() || m > (1u << 20)) return false;
            auto& car = v13_cars[k];
            car.dest_col = dc;
            car.dest_row = dr;
            car.route.resize(m);
            for (auto& wp : car.route) {
                wp.cell = in.get<std::uint32_t>();
                wp.dx = in.get<std::int8_t>();
                wp.dy = in.get<std::int8_t>();
            }
            if (!in.ok) return false;
        }
        if (!in.ok) return false;
    }
    // ---- v55 tail: the frozen front-page selection.
    // Pre-v55: empty (the paper composes from the digest).
    w.news_front_page_ = World::NewsLead{};
    if (version >= 55) {
        World::NewsLead& fp = w.news_front_page_;
        for (std::string* str : {&fp.headline, &fp.subline, &fp.subject_name}) {
            const std::uint16_t len = in.get<std::uint16_t>();
            if (!in.ok) return false;
            str->assign(len, '\0');
            in.raw(str->data(), len);
            if (!in.ok) return false;
        }
        fp.subject_index1 = in.get<std::uint32_t>();
        fp.week = in.get<std::uint32_t>();
        const std::uint8_t np = in.get<std::uint8_t>();
        if (!in.ok || np > 8) return false;
        for (std::uint8_t i = 0; i < np; ++i)
            fp.photos.push_back(in.get<std::uint32_t>());
        if (!in.ok) return false;
        World::NewsLead& jl = w.news_justice_lead_;
        for (std::string* str : {&jl.headline, &jl.subline}) {
            const std::uint16_t len = in.get<std::uint16_t>();
            if (!in.ok) return false;
            str->assign(len, '\0');
            in.raw(str->data(), len);
            if (!in.ok) return false;
        }
        jl.subject_index1 = in.get<std::uint32_t>();
        for (auto* lines : {&w.news_law_lines_, &w.news_crime_lines_}) {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n > 1000000u) return false;
            lines->clear();
            for (std::uint32_t q = 0; q < n; ++q) {
                const std::uint16_t len = in.get<std::uint16_t>();
                if (!in.ok) return false;
                std::string str(len, '\0');
                in.raw(str.data(), len);
                if (!in.ok) return false;
                lines->push_back(std::move(str));
            }
        }
        auto& crimes55 = w.justice_.crimes_mutable();
        const std::uint32_t nc = in.get<std::uint32_t>();
        if (!in.ok || nc != crimes55.size()) return false;
        for (CrimeEvent& c : crimes55) {
            c.decay = in.get<std::uint8_t>();
            c.victim_index1 = in.get<std::uint32_t>();
            c.tip_age = in.get<std::uint8_t>();
        }
        auto& arrests = w.justice_.news_arrests();
        arrests.clear();
        const std::uint32_t na = in.get<std::uint32_t>();
        if (!in.ok || na > 1000000u) return false;
        for (std::uint32_t q = 0; q < na; ++q) {
            JusticeSystem::NewsArrest a;
            a.person_index1 = in.get<std::uint32_t>();
            a.crime_serial = in.get<std::uint32_t>();
            arrests.push_back(a);
        }
        if (!in.ok) return false;
        w.lieutenant_areas_.clear();
        // An area belongs to a person in the store and is one
        // byte a city block (World::toggle_lieutenant_area sizes every entry
        // to width x height), so at most one entry a person and exactly the
        // grid's block count each. The old bounds (a million entries of up
        // to a million bytes, any index) trusted the file.
        const std::size_t lt_persons = w.entities_.all().size();
        const std::uint32_t lt_blocks =
            w.grid_ ? static_cast<std::uint32_t>(w.grid_->width() * w.grid_->height()) : 0u;
        const std::uint32_t nl = in.get<std::uint32_t>();
        if (!in.ok || nl > lt_persons) return false;
        for (std::uint32_t q = 0; q < nl; ++q) {
            const std::uint32_t i1 = in.get<std::uint32_t>();
            const std::uint32_t blocks = in.get<std::uint32_t>();
            const std::uint32_t set = in.get<std::uint32_t>();
            if (!in.ok || i1 == 0 || i1 > lt_persons || blocks != lt_blocks || set > blocks)
                return false;
            std::vector<std::uint8_t> grid(blocks, 0);
            for (std::uint32_t k = 0; k < set; ++k) {
                const std::uint32_t at = in.get<std::uint32_t>();
                if (!in.ok || at >= blocks) return false;
                grid[at] = 1;
            }
            w.lieutenant_areas_[i1] = std::move(grid);
        }
    } else {
        w.lieutenant_areas_.clear();
        for (CrimeEvent& c : w.justice_.crimes_mutable()) c.decay = 0;
        w.justice_.news_arrests().clear();
    }
    // ---- v56 tail. Pre-v56: doors unpicked, parts closed.
    if (version >= 56) {
        // The journeys' doors + the sparse part state.
        for (auto& j : v13_journeys) j.door = in.get<std::uint8_t>();
        const std::uint32_t np = in.get<std::uint32_t>();
        auto& es56 = w.entities_.all_mutable();
        if (!in.ok || np > es56.size()) return false;
        for (std::uint32_t q = 0; q < np; ++q) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t parts_n = in.get<std::uint8_t>();
            const std::uint8_t cur = in.get<std::uint8_t>();
            if (!in.ok || i >= es56.size() ||
                (parts_n != 0xFF && parts_n > kAuxParts))
                return false;
            Entity& v = es56[i];
            v.aux_n = parts_n;
            v.aux_cursor = cur;
            v.aux_phase.fill(-1);
            v.aux_dir.fill(0);
            for (std::size_t k = 0; k < parts_n && k < kAuxParts; ++k) {
                v.aux_phase[k] = in.get<std::int8_t>();
                v.aux_dir[k] = in.get<std::int8_t>();
            }
            if (!in.ok) return false;
        }
        // The depot supply contracts.
        for (GangDef& gd : w.gangs_) {
            const std::uint32_t nc = in.get<std::uint32_t>();
            if (!in.ok || nc > 100000u) return false;
            gd.depot.contracts.clear();
            for (std::uint32_t q = 0; q < nc; ++q) {
                SupplyContract sc;
                sc.commodity = in.get<std::uint8_t>();
                sc.to_sale = in.get<std::uint8_t>() != 0;
                sc.cases = in.get<std::uint8_t>();
                sc.col = in.get<std::uint16_t>();
                sc.row = in.get<std::uint16_t>();
                if (!in.ok) return false;
                gd.depot.contracts.push_back(sc);
            }
        }
        // The task trees.
        for (GangStrategy& st : w.strategies_) {
            st.serial_ctr = in.get<std::uint32_t>();
            for (std::uint8_t& f : st.active) f = in.get<std::uint8_t>();
            const bool has_root = in.get<std::uint8_t>() != 0;
            if (!in.ok) return false;
            st.root.reset();
            std::function<std::unique_ptr<GangTask>(int)> get_task =
                [&](int depth) -> std::unique_ptr<GangTask> {
                auto t = std::make_unique<GangTask>();
                t->type = in.get<std::uint8_t>();
                t->p8 = in.get<std::int32_t>();
                t->pC = in.get<std::int32_t>();
                t->serial = in.get<std::uint32_t>();
                t->prio40 = in.get<std::int32_t>();
                t->planned = in.get<std::uint8_t>() != 0;
                t->force = in.get<std::uint8_t>() != 0;
                const std::uint8_t kids = in.get<std::uint8_t>();
                if (!in.ok || depth > 64 || kids > GangStrategy::kMaxChildren ||
                    t->type > 60)
                    return nullptr;
                for (std::uint8_t k = 0; k < kids; ++k) {
                    auto ch = get_task(depth + 1);
                    if (!ch) return nullptr;
                    t->children.push_back(std::move(ch));
                }
                return t;
            };
            if (has_root) {
                st.root = get_task(0);
                if (!st.root) return false;
            }
        }
        // the zone byte (see the writer).
        const std::uint32_t nz56 = in.get<std::uint32_t>();
        if (!in.ok || nz56 > v13_mstates.size()) return false;
        for (std::uint32_t q = 0; q < nz56; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::uint8_t z = in.get<std::uint8_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            v13_mstates[k].zone = z;
        }
    }
    // ---- v57 tail: the walkers' lane state. Pre-v57: none.
    if (version >= 57) {
        const std::uint32_t nl57 = in.get<std::uint32_t>();
        if (!in.ok || nl57 > v13_mstates.size()) return false;
        for (std::uint32_t i = 0; i < nl57; ++i) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::uint8_t stop = in.get<std::uint8_t>();
            const std::int8_t sx = in.get<std::int8_t>();
            const std::int8_t sy = in.get<std::int8_t>();
            const std::int8_t lx = in.get<std::int8_t>();
            const std::int8_t ly = in.get<std::int8_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            v13_mstates[k].lane_x = lx;
            v13_mstates[k].lane_y = ly;
            v13_mstates[k].leg_stop = stop;
            v13_mstates[k].dest_sx = sx;
            v13_mstates[k].dest_sy = sy;
        }
    }
    // ---- v58 tail: retail report state. Pre-v58: none.
    for (Entity& e : w.entities_.all_mutable()) {
        e.case_witness_mark = 0;
        e.case_juror_mark = 0;
        e.deserted_gang = -1;
    }
    std::vector<SeenRival> v58_seen;
    if (version >= 58) {
        auto& pall = w.entities_.all_mutable();
        const std::uint32_t nm = in.get<std::uint32_t>();
        if (!in.ok || nm > pall.size()) return false;
        for (std::uint32_t k = 0; k < nm; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t wm = in.get<std::uint8_t>();
            const std::uint8_t jm = in.get<std::uint8_t>();
            const std::int8_t dg = in.get<std::int8_t>();
            if (!in.ok || i >= pall.size() || wm > 4 || jm > 4 || dg < -1 || dg > 3) return false;
            pall[i].case_witness_mark = wm;
            pall[i].case_juror_mark = jm;
            pall[i].deserted_gang = dg;
        }
        const std::uint32_t nseen = in.get<std::uint32_t>();
        if (!in.ok || nseen > 4096u) return false;
        for (std::uint32_t k = 0; k < nseen; ++k) {
            SeenRival r;
            r.looker_index1 = in.get<std::uint32_t>();
            r.seen_index1 = in.get<std::uint32_t>();
            r.col = in.get<std::uint16_t>();
            r.row = in.get<std::uint16_t>();
            if (!in.ok || r.seen_index1 > pall.size() || r.looker_index1 > pall.size()) return false;
            v58_seen.push_back(r);
        }
        const std::uint32_t na = in.get<std::uint32_t>();
        if (!in.ok || na != v13_abductions.size()) return false;
        for (std::uint32_t k = 0; k < na; ++k) {
            Abduction& a = v13_abductions[k];
            a.status = in.get<std::uint8_t>();
            a.talked = in.get<std::uint8_t>() != 0;
            a.progress = in.get<std::int32_t>();
            a.read = in.get<std::uint8_t>() != 0;
            a.read_cursor = in.get<std::int32_t>();
            const std::uint32_t np = in.get<std::uint32_t>();
            if (!in.ok || a.status > 2 || np > pall.size()) return false;
            a.told_persons.resize(np);
            for (std::uint32_t& p : a.told_persons) p = in.get<std::uint32_t>();
            const std::uint32_t nc = in.get<std::uint32_t>();
            if (!in.ok || nc > 65536u) return false;
            a.told_cells.resize(nc);
            for (auto& c : a.told_cells) {
                c.first = in.get<std::uint16_t>();
                c.second = in.get<std::uint16_t>();
            }
            if (!in.ok) return false;
        }
    }
    // Apply header state; rebase the week ticker against the live scheduler,
    // preserving the saved mid-week progress (v5; older saves restart the
    // week countdown as before). The progress was measured against the
    // SAVED week length (v6 stores it; v5 files were all written by builds
    // whose default was 12000): remap it to the live week length so the
    // point-in-week FRACTION survives a week-length change, and clamp so a
    // load can never instantly roll a phantom week.
    for (std::size_t g = 0; g < gang_n; ++g) w.gangs_[g].cash = cash[g];
    if (version >= 5) {
        for (std::size_t g = 0; g < gang_n; ++g)
            if (!names[g].empty()) w.gangs_[g].name = names[g];
    }
    w.week_ = week;
    w.outcome_ = static_cast<Outcome>(outcome);
    if (version >= 62) {
        // The save's own economy strength and opponents AI, and
        // the victory block's generator inputs as the writer had them.
        w.set_economy_strength(v62_economy_pct);
        w.set_opponents_ai(v62_opponents);
        w.victory_.economy_strength = v62_gen_economy;
        w.victory_.starting_cash = v62_cash;
        w.victory_.starting_hoods = v62_hoods;
    }
    std::uint64_t progress = week_progress;
    if (saved_tpw > 0 && w.ticks_per_week_ > 0 && saved_tpw != w.ticks_per_week_)
        progress = progress * w.ticks_per_week_ / saved_tpw;
    if (w.ticks_per_week_ > 0 && progress >= w.ticks_per_week_)
        progress = w.ticks_per_week_ - 1;
    const std::uint64_t now = w.scheduler_.tick_count();
    // Unsigned-modular rebase: a fresh process's scheduler may not have run
    // `progress` ticks yet (now < progress); the old `? now - progress : 0`
    // clamp silently RESTARTED the loaded week at progress 0 on every
    // fresh-boot load (corollary — the continuous and loaded runs
    // rolled their weeks at different ticks). Every consumer computes
    // `tick_count() - week_tick_base_`, so the wrapped base yields the exact
    // saved progress from tick 0 onward.
    w.week_tick_base_ = now - progress;
    (void)ticks;   // informational (lifetime tick count is scheduler-owned)

    // Movement/orders/civilians agents were bound at load; entity positions
    // (and the runtime cohort) changed, so rebind them all.
    w.movement_.set_grid(w.grid_ ? &*w.grid_ : nullptr);
    w.movement_.bind(w.entities_);
    w.orders_.bind(w.entities_);
    // ---- v59 tail. Pre-v59: as the scene built them.
    for (Entity& e : w.entities_.all_mutable()) e.age_base = 0;
    if (version >= 59) {
        for (World::OfficialPerson& p : w.official_persons_) {
            p.ethnic = in.get<std::uint16_t>();
            p.first = in.get<std::uint16_t>();
            p.second = in.get<std::uint16_t>();
            p.female = in.get<std::uint8_t>();
            p.bribed = in.get<std::uint8_t>();
        }
        const std::uint32_t nr = in.get<std::uint32_t>();
        if (!in.ok || nr != v45_results.size()) return false;
        for (OrderResult& r : v45_results) r.target_index1 = in.get<std::uint32_t>();
        const std::uint32_t na = in.get<std::uint32_t>();
        auto& pall = w.entities_.all_mutable();
        if (!in.ok || na > pall.size()) return false;
        for (std::uint32_t k = 0; k < na; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t a = in.get<std::uint8_t>();
            if (!in.ok || i >= pall.size()) return false;
            pall[i].age_base = a;
        }
        w.reporters_.next_serial = in.get<std::uint32_t>();
        w.reporters_.pass = in.get<std::uint32_t>();
        const std::uint64_t press = in.get<std::uint64_t>();
        w.movement_.press_rng().restore_state(press);
        const std::uint32_t nb = in.get<std::uint32_t>();
        auto& rw = w.reporters_.walkers_mutable();
        if (!in.ok || nb > rw.size()) return false;
        for (std::uint32_t q = 0; q < nb; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            if (!in.ok || k >= rw.size()) return false;
            ReporterPatrol::Walker& r = rw[k];
            r.mode = in.get<std::uint8_t>();
            r.counter = in.get<std::uint16_t>();
            r.shot = in.get<std::uint8_t>() != 0;
            r.stepping = in.get<std::uint8_t>() != 0;
            r.step_x = in.get<std::int8_t>();
            r.step_y = in.get<std::int8_t>();
            r.crime_col = in.get<std::uint16_t>();
            r.crime_row = in.get<std::uint16_t>();
        }
        const std::uint32_t nseen = in.get<std::uint32_t>();
        if (!in.ok || nseen != v58_seen.size()) return false;
        for (SeenRival& r : v58_seen) {
            r.has_order = in.get<std::uint8_t>() != 0;
            r.kind = static_cast<OrderKind>(in.get<std::uint8_t>());
            r.dest_col = in.get<std::uint16_t>();
            r.dest_row = in.get<std::uint16_t>();
            r.target_index1 = in.get<std::uint32_t>();
            r.money = in.get<std::int32_t>();
        }
        const std::uint32_t no = in.get<std::uint32_t>();
        auto& orgs = w.reporters_.orgs_mutable();
        if (!in.ok || no != orgs.size()) return false;
        for (ReporterPatrol::Org& org : orgs) {
            org.gone = in.get<std::uint8_t>() != 0;
            const std::uint32_t nq = in.get<std::uint32_t>();
            if (!in.ok || nq > 64) return false;
            org.queue.clear();
            for (std::uint32_t q = 0; q < nq; ++q) {
                const std::uint16_t c = in.get<std::uint16_t>();
                const std::uint16_t r = in.get<std::uint16_t>();
                org.queue.emplace_back(c, r);
            }
        }
    } else {
        // Nothing older than this tail files a crime the walkers haven't seen.
        for (const CrimeEvent& c : w.justice_.crimes())
            if (c.serial >= w.reporters_.next_serial) w.reporters_.next_serial = c.serial + 1;
    }
    // v69: before it, the +0x9D field was the authored / hire byte and the week
    // was added on read (pre-v59 files carry none: 0 and the week).
    if (version < 69)
        for (Entity& e : w.entities_.all_mutable())
            if (e.kind == EntityKind::Person)
                e.age_base = static_cast<std::uint8_t>(e.legacy_age(w.week_));
    // ---- v60 tail: goal 13. Pre-v60: nobody fighting or beaten.
    w.orders_.bouts_.clear();
    for (Entity& e : w.entities_.all_mutable()) e.beaten = 0;
    if (version >= 60) {
        const std::size_t ents_n = w.entities_.all().size();
        const bool heavy = in.get<std::uint8_t>() != 0;
        const std::uint32_t nb = in.get<std::uint32_t>();
        // The person-update alternator is the save's, fight or no
        // fight. It also gates the burning / falling / flee updates
        // (OrderSystem::tick_choreography), so applying it only with a bout
        // on record left every other load on the parity the bind above
        // starts (false): a save taken on the set parity resumed those
        // updates one tick off. Pre-v60 files carry none and start it clear.
        w.orders_.choreo_heavy_ = heavy;
        if (!in.ok || nb > ents_n) return false;
        for (std::uint32_t k = 0; k < nb; ++k) {
            BoutRecord r;
            r.self = in.get<std::uint32_t>();
            r.opp1 = in.get<std::uint32_t>();
            r.phase = in.get<std::uint8_t>();
            r.move = in.get<std::uint8_t>();
            r.trigger = in.get<std::uint8_t>();
            r.cart_row = in.get<std::uint8_t>();
            r.word = in.get<std::uint32_t>();
            r.step_x = in.get<std::int16_t>();
            r.step_y = in.get<std::int16_t>();
            r.age = in.get<std::uint16_t>();
            r.prior_anim_set = in.get<std::uint8_t>();
            r.flip = in.get<std::uint8_t>();
            r.cued = in.get<std::uint16_t>();
            if (!in.ok || r.self >= ents_n || r.opp1 > ents_n) return false;
            // bout_of searches the records sorted by owner, one a man: a save
            // that has them out of order or names a man twice is refused.
            if (!w.orders_.bouts_.empty() && r.self <= w.orders_.bouts_.back().self) return false;
            w.orders_.bouts_.push_back(r);
        }
        const std::uint32_t nbeat = in.get<std::uint32_t>();
        if (!in.ok || nbeat > ents_n) return false;
        auto& beat = w.entities_.all_mutable();
        for (std::uint32_t k = 0; k < nbeat; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t b = in.get<std::uint8_t>();
            if (!in.ok || i >= ents_n) return false;
            beat[i].beaten = b;
        }
    }
    // ---- v61 tail: person +0xB8 bit 1. Pre-v61: the
    // scenario's own bits stand (the hood record's byte, section 15).
    if (version >= 61) {
        auto& ended = w.entities_.all_mutable();
        for (Entity& e : ended) e.order_ended = false;
        const std::uint32_t ne = in.get<std::uint32_t>();
        if (!in.ok || ne > ended.size()) return false;
        for (std::uint32_t k = 0; k < ne; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= ended.size()) return false;
            ended[i].order_ended = true;
        }
    }
    NewsDigestFeed::Snapshot v62_news;   // tail (d), applied after the rebase
    // ---- v62 tail.
    if (version >= 62) {
        // C3: the hire candidates' Hoods.xtx index. the pool is retired;
        // a pre-S35 save's indices are checked and dropped.
        const std::uint32_t nh = in.get<std::uint32_t>();
        if (!in.ok || nh != w.legacy_hire_pool_n_) return false;
        for (std::uint32_t k = 0; k < nh; ++k) {
            const std::int8_t hi = in.get<std::int8_t>();
            if (!in.ok || hi < -1 ||
                (hi >= 0 && static_cast<std::size_t>(hi) >= w.hoods_used_.size()))
                return false;
        }
        // C4: the queued flees (the bind above emptied the queue; pre-v62
        // files have none, and a flee queued on their save tick is lost as
        // it was).
        const std::size_t flee_ents = w.entities_.all().size();
        const std::uint32_t nf = in.get<std::uint32_t>();
        if (!in.ok || nf > flee_ents) return false;
        for (std::uint32_t k = 0; k < nf; ++k) {
            const std::uint32_t victim = in.get<std::uint32_t>();
            const std::uint32_t shooter = in.get<std::uint32_t>();
            if (!in.ok || victim >= flee_ents || shooter >= flee_ents) return false;
            w.orders_.flee_requests_.emplace_back(victim, shooter);
        }
        // F4c: the victory block. Pre-v62 files keep the scene rebuild's
        // (the scenario's authored block; for a generated city whatever the
        // settings store held when it was rebuilt).
        const std::uint8_t vtype = in.get<std::uint8_t>();
        const std::int32_t vblocks = in.get<std::int32_t>();
        const std::int64_t vassets = in.get<std::int64_t>();
        const std::int32_t vweeks = in.get<std::int32_t>();
        const std::int32_t vstart = in.get<std::int32_t>();
        if (!in.ok || vtype > 3) return false;
        w.victory_.type = vtype;
        w.victory_.target_blocks = vblocks;
        w.victory_.target_assets = vassets;
        w.victory_.target_weeks = vweeks;
        w.victory_.starting_blocks = vstart;
        // C6: the news digest's election snapshot.
        v62_news.mayor = in.get<std::int32_t>();
        v62_news.race = in.get<std::uint8_t>() != 0;
        v62_news.camp = in.get<std::uint8_t>();
        v62_news.mayor_person = in.get<std::uint32_t>();
        if (!in.ok || v62_news.mayor < -1 || v62_news.mayor > 3 || v62_news.camp > 15 ||
            v62_news.mayor_person > w.entities_.all().size())
            return false;
        // Block +0x6E: the churn's last business count per block.
        const std::uint32_t nblk = in.get<std::uint32_t>();
        if (!in.ok || !w.grid_ || nblk != w.grid_->width() * w.grid_->height()) return false;
        for (std::uint32_t b = 0; b < nblk; ++b)
            w.grid_->set_block_last_biz(b, in.get<std::uint8_t>());
        if (!in.ok) return false;
    }
    // ---- v63 tail: the police chief. Pre-v63: the rebuild's seed.
    if (version >= 63) {
        PoliceChief c;
        for (std::uint8_t& v : c.a) v = in.get<std::uint8_t>();
        for (std::uint8_t& v : c.b) v = in.get<std::uint8_t>();
        for (std::uint8_t& v : c.c) v = in.get<std::uint8_t>();
        c.bribed = in.get<std::uint8_t>();
        if (!in.ok || c.bribed > 15) return false;
        w.chief_ = c;
    }
    // ---- v64 tail: gang +0x27C. Pre-v64: empty lists.
    for (auto& l : w.recruit_lists_) l.clear();
    if (version >= 64) {
        const std::size_t n_ent = w.entities_.all().size();
        for (auto& l : w.recruit_lists_) {
            const std::uint32_t n = in.get<std::uint32_t>();
            if (!in.ok || n > n_ent) return false;
            for (std::uint32_t k = 0; k < n; ++k) {
                const std::uint32_t v = in.get<std::uint32_t>();
                if (!in.ok || v == 0 || v > n_ent) return false;
                l.push_back(v);
            }
        }
    }
    // ---- v66 tail: the city's reserve city+0x124. Pre-v66: derived (the
    // CHOICE in the version note).
    w.reserve_list_.clear();
    w.destroyed_.clear();
    if (version >= 66) {
        const std::size_t n_ent = w.entities_.all().size();
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > n_ent) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t v = in.get<std::uint32_t>();
            if (!in.ok || v == 0 || v > n_ent) return false;
            w.reserve_list_.push_back(v);
        }
        // S26: the tombstones. The store's records rebuilt each as a person (the
        // runtime cohort comes back as persons, a scenario man from the scene): each goes
        // back to World::destroy_person's state.
        const std::uint32_t nd = in.get<std::uint32_t>();
        if (!in.ok || nd > n_ent) return false;
        std::vector<std::uint32_t> dead;
        for (std::uint32_t k = 0; k < nd; ++k) {
            const std::uint32_t v = in.get<std::uint32_t>();
            if (!in.ok || v == 0 || v > n_ent) return false;
            dead.push_back(v);
        }
        w.destroyed_.clear();
        for (const std::uint32_t v : dead) w.destroy_person(v - 1);
    } else {
        std::vector<std::uint32_t> l6;
        for (const goc::data::MobileRecord& m : w.free_men_records_)
            if (m.city_reserve) l6.push_back(m.id);
        const auto& all = w.entities_.all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0) continue;
            const bool from_l6 = e.source_section == World::kFreeMenSource &&
                                 std::find(l6.begin(), l6.end(), e.id) != l6.end();
            const bool minted = e.source_section == 0xFE &&
                                (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29);
            if (!from_l6 && !minted) continue;
            const auto i1 = static_cast<std::uint32_t>(i + 1);
            bool listed = false;
            for (const auto& l : w.recruit_lists_)
                if (std::find(l.begin(), l.end(), i1) != l.end()) listed = true;
            if (!listed) w.reserve_list_.push_back(i1);
        }
    }
    // ---- v67 tail: . Pre-v67: the CHOICE in the version note.
    {
        auto& pe = w.entities_.all_mutable();
        if (version >= 67) {
            for (Entity& e : pe) e.settled = e.leaving = false;
            for (int bit = 0; bit < 2; ++bit) {
                const std::uint32_t n = in.get<std::uint32_t>();
                if (!in.ok || n > pe.size()) return false;
                for (std::uint32_t k = 0; k < n; ++k) {
                    const std::uint32_t i = in.get<std::uint32_t>();
                    if (!in.ok || i >= pe.size()) return false;
                    (bit == 0 ? pe[i].settled : pe[i].leaving) = true;
                }
            }
        } else if (w.week_ > 0) {
            for (Entity& e : pe) {
                e.settled = e.kind == EntityKind::Person && e.gang >= 0 && e.wage > 0;
                e.leaving = false;
            }
        }
    }
    // ---- v68 tail, the persons' class byte. Pre-v68: the rebuild's.
    if (version >= 68) {
        auto& pe = w.entities_.all_mutable();
        for (Entity& e : pe)
            if (e.kind == EntityKind::Person) e.type_index = 0;
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > pe.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint16_t t = in.get<std::uint16_t>();
            if (!in.ok || i >= pe.size() || pe[i].kind != EntityKind::Person) return false;
            pe[i].type_index = t;
        }
    }
    // ---- v70 tail: UI-TEAMNAME. Pre-v70 (CHOICE): the rebuild's names, and the
    // promotion default on a tag-28 lieutenant without one.
    if (version >= 70) {
        auto& pe = w.entities_.all_mutable();
        for (Entity& e : pe) e.team_name.clear();
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > pe.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t len = in.get<std::uint8_t>();
            if (!in.ok || i >= pe.size() || pe[i].kind != EntityKind::Person ||
                len > World::kTeamNameMax)
                return false;
            std::string nm(len, '\0');
            if (len) in.raw(nm.data(), len);
            if (!in.ok) return false;
            pe[i].team_name = std::move(nm);
        }
    } else {
        for (Entity& e : w.entities_.all_mutable())
            if (e.kind == EntityKind::Person && e.raw_tag == 28 && e.team_name.empty())
                e.team_name = w.default_team_name(e);
    }
    // ---- v75 tail: the nickname index +0x70. Pre-v75: the scene rebuild's
    // authored bytes stay; everyone else keeps kNoNick (the entity default).
    if (version >= 75) {
        auto& pe = w.entities_.all_mutable();
        for (Entity& e : pe) e.nick_name = Entity::kNoNick;
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > pe.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t nk = in.get<std::uint8_t>();
            // Bounds only, as the v37 identity block: a store loaded into a session that
            // ran on can hold a non-person at a saved person's index.
            if (!in.ok || i >= pe.size()) return false;
            pe[i].nick_name = nk;
        }
        const std::uint32_t nh = in.get<std::uint32_t>();   // The retired pool's
        if (!in.ok || nh != w.legacy_hire_pool_n_) return false;
        for (std::uint32_t k = 0; k < nh; ++k) (void)in.get<std::uint8_t>();
        if (!in.ok) return false;
    }
    // ---- v76 tail: the class-24 +0x70/+0x72 cells, sparse and authoritative.
    // Pre-v76: the scenario load's cells stay.
    if (version >= 76) {
        auto& pe = w.entities_.all_mutable();
        for (Entity& e : pe) e.anchor_col = e.anchor_row = -1;
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > pe.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const auto col = in.get<std::int16_t>();
            const auto row = in.get<std::int16_t>();
            if (!in.ok || i >= pe.size()) return false;
            pe[i].anchor_col = col;
            pe[i].anchor_row = row;
        }
    }
    // ---- v77 tail: UI-SETUP-B (2), the orders' fronts. Pre-v77: none
    // (0xFFFF); a pre-v77 illegal set-up settles with no front tile.
    if (version >= 77) {
        const auto get_front = [&](std::uint16_t& c, std::uint16_t& r) {
            c = in.get<std::uint16_t>();
            r = in.get<std::uint16_t>();
            return in.ok;
        };
        std::uint16_t fc = 0, fr = 0;
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint32_t g = in.get<std::uint32_t>();
            const std::uint32_t e = in.get<std::uint32_t>();
            if (!get_front(fc, fr)) return false;
            if (g < w.week_plans_.size() && e < w.week_plans_[g].entries.size()) {
                w.week_plans_[g].entries[e].order.front_col = fc;
                w.week_plans_[g].entries[e].order.front_row = fr;
            }
        }
        const std::uint32_t ns = in.get<std::uint32_t>();
        if (!in.ok) return false;
        for (std::uint32_t k = 0; k < ns; ++k) {
            const std::uint32_t ei = in.get<std::uint32_t>();
            const std::uint32_t pos = in.get<std::uint32_t>();
            if (!get_front(fc, fr)) return false;
            // The order book is still staged (v13_slots), as for the v40 (b) areas.
            for (OrderSystem::Slot& slot : v13_slots) {
                if (slot.entity_index != ei) continue;
                Order* od = nullptr;
                if (pos == 0)
                    od = slot.q.current_mutable();
                else if (pos - 1 < slot.q.pending().size())
                    od = &slot.q.pending_mutable()[pos - 1];
                if (od) {
                    od->front_col = fc;
                    od->front_row = fr;
                }
                break;
            }
        }
        const std::uint32_t nm = in.get<std::uint32_t>();
        if (!in.ok) return false;
        for (std::uint32_t k = 0; k < nm; ++k) {
            const std::uint32_t mi = in.get<std::uint32_t>();
            const std::uint32_t e = in.get<std::uint32_t>();
            if (!get_front(fc, fr)) return false;
            if (mi < v13_meetings.size() && e < v13_meetings[mi].captured.size()) {
                v13_meetings[mi].captured[e].order.front_col = fc;
                v13_meetings[mi].captured[e].order.front_row = fr;
            }
        }
    }
    // ---- v78 tail, the hood list's minted members (mint order).
    w.hood_mints_.clear();
    if (version < 78) {
        // Pre-v78: the top-up was not ported, so no minted hood is on the list.
    } else {
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > w.entities_.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= w.entities_.size()) return false;
            w.hood_mints_.push_back(i + 1);
        }
    }
    // ---- v79 tail: the tip marks. Pre-v79: none.
    if (version < 79) {
        for (Entity& e : w.entities_.all_mutable()) e.tip_marks = 0;
        if (w.grid_)
            for (Cell& c : w.grid_->cells_mutable()) c.occ_tip_marks = 0;
    } else {
        for (Entity& e : w.entities_.all_mutable()) e.tip_marks = 0;
        if (w.grid_)
            for (Cell& c : w.grid_->cells_mutable()) c.occ_tip_marks = 0;
        auto& pall = w.entities_.all_mutable();
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok || np > pall.size()) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t m = in.get<std::uint8_t>();
            if (!in.ok || i >= pall.size() || m > 0xF) return false;
            pall[i].tip_marks = m;
        }
        CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        const std::uint32_t nc = in.get<std::uint32_t>();
        if (!in.ok || (nc > 0 && (!g || nc > g->cells().size()))) return false;
        for (std::uint32_t k = 0; k < nc; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t m = in.get<std::uint8_t>();
            if (!in.ok || i >= g->cells().size() || m > 0xF) return false;
            g->cells_mutable()[i].occ_tip_marks = m;
        }
    }
    // ---- v81 tail: WATCH-SCATTER. Pre-v81: nobody holds the bit.
    for (Entity& e : w.entities_.all_mutable()) e.watch_scatter = false;
    if (version >= 81) {
        auto& pall = w.entities_.all_mutable();
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > pall.size()) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= pall.size()) return false;
            pall[i].watch_scatter = true;
        }
    }
    // ---- v82 tail: LANE-CHAIN. Pre-v82: no walker holds in-cell goals (the
    // movement states are still staged).
    if (version >= 82) {
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n > v13_mstates.size()) return false;
        for (std::uint32_t q = 0; q < n; ++q) {
            const std::uint32_t k = in.get<std::uint32_t>();
            const std::uint8_t at = in.get<std::uint8_t>();
            const std::int8_t stx = in.get<std::int8_t>();
            const std::int8_t sty = in.get<std::int8_t>();
            const std::uint8_t cnt = in.get<std::uint8_t>();
            if (!in.ok || k >= v13_mstates.size()) return false;
            std::vector<MovementSystem::LaneGoal> lane(cnt);
            for (auto& g : lane) {
                g.sx = in.get<std::int8_t>();
                g.sy = in.get<std::int8_t>();
                g.gx = in.get<std::int8_t>();
                g.gy = in.get<std::int8_t>();
                const std::uint8_t bits = in.get<std::uint8_t>();
                if (version >= 87) {   // W4: the packed cell facts
                    g.cut = (bits & 1) != 0;
                    g.pass = (bits & 2) != 0;
                    const int dc = (bits >> 2) & 3, dr = (bits >> 4) & 3;
                    g.dc = static_cast<std::int8_t>(dc == 3 ? -1 : dc);
                    g.dr = static_cast<std::int8_t>(dr == 3 ? -1 : dr);
                } else {
                    g.cut = (bits & 1) != 0;   // v82..v86 wrote 0 / 1
                }
            }
            if (!in.ok || at > cnt) return false;
            v13_mstates[k].lane = std::move(lane);
            v13_mstates[k].lane_at = at;
            v13_mstates[k].lane_stop_x = stx;
            v13_mstates[k].lane_stop_y = sty;
        }
    }
    // ---- v83 tail: DOOR-ANCHOR-B. Pre-v83: no GoTo holds a converted point
    // (0xFFFF; the next dispatch converts it again). The order book is still staged.
    if (version >= 83) {
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok) return false;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t ei = in.get<std::uint32_t>();
            const std::uint32_t pos = in.get<std::uint32_t>();
            const std::uint16_t dc = in.get<std::uint16_t>();
            const std::uint16_t dr = in.get<std::uint16_t>();
            const std::int8_t sx = in.get<std::int8_t>();
            const std::int8_t sy = in.get<std::int8_t>();
            if (!in.ok) return false;
            for (OrderSystem::Slot& slot : v13_slots) {
                if (slot.entity_index != ei) continue;
                Order* od = nullptr;
                if (pos == 0)
                    od = slot.q.current_mutable();
                else if (pos - 1 < slot.q.pending().size())
                    od = &slot.q.pending_mutable()[pos - 1];
                if (od) {
                    od->door_col = dc;
                    od->door_row = dr;
                    od->door_sx = sx;
                    od->door_sy = sy;
                }
                break;
            }
        }
    }
    // ---- v84 tail: -B, the +0x15C members. Pre-v84: none.
    for (Entity& e : w.entities_.all_mutable()) e.parked = false;
    if (version >= 84) {
        auto& pall = w.entities_.all_mutable();
        const std::uint32_t np = in.get<std::uint32_t>();
        if (!in.ok || np > pall.size()) return false;
        for (std::uint32_t k = 0; k < np; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= pall.size()) return false;
            pall[i].parked = true;
        }
    }
    // ---- v86 tail: FLAG-100, the flag word's high bits. Pre-v86: the
    // operational bit from the recode's old fold.
    if (version < 86) {
        if (w.grid_)
            for (Cell& c : w.grid_->cells_mutable()) {
                if (c.type < 1 || c.type > 10) continue;
                const bool op = c.premises ? c.premises->status == 0
                                           : (c.works_state == 0 ||
                                              (c.is_business() && c.works_state == 4));
                if (op) c.order_flags = static_cast<std::uint16_t>(c.order_flags | 0x100);
            }
    } else {
        CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        const std::uint32_t nh = in.get<std::uint32_t>();
        if (!in.ok || (nh > 0 && (!g || nh > g->cells().size()))) return false;
        for (std::uint32_t k = 0; k < nh; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint8_t hi = in.get<std::uint8_t>();
            if (!in.ok || i >= g->cells().size() || hi > 0x7) return false;
            Cell& c = g->cells_mutable()[i];
            c.order_flags = static_cast<std::uint16_t>((c.order_flags & 0xFF) | (hi << 8));
        }
    }
    // ---- v88 tail (B): W5.4 (a), the commands' name strings. Pre-v88: none.
    for (Entity& e : w.entities_.all_mutable()) {
        e.name_first.clear();
        e.name_nick.clear();
        e.name_last.clear();
    }
    if (version >= 88) {
        auto& pall = w.entities_.all_mutable();
        const std::uint32_t nn = in.get<std::uint32_t>();
        if (!in.ok || nn > pall.size()) return false;
        const auto get_str = [&in](std::string& v) {
            const std::uint8_t n = in.get<std::uint8_t>();
            v.assign(n, '\0');
            in.raw(v.data(), n);
        };
        for (std::uint32_t k = 0; k < nn; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= pall.size()) return false;
            get_str(pall[i].name_first);
            get_str(pall[i].name_nick);
            get_str(pall[i].name_last);
            if (!in.ok) return false;
        }
    }
    // ---- v89 tail: the vacant flag. Pre-v89: Lots and occupier-less masters.
    if (version < 89) {
        if (w.grid_)
            for (Cell& c : w.grid_->cells_mutable()) {
                if (c.type < 1 || c.type > 10) continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                const bool empty = !c.occupied && c.runner_gang < 0 && c.runner_entity == 0 &&
                                   !(c.premises && c.premises->ill_type <= 14);
                if (c.type == 1 || empty) c.vacant = true;
            }
    } else {
        CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        if (g)
            for (Cell& c : g->cells_mutable()) c.vacant = false;
        const std::uint32_t nv = in.get<std::uint32_t>();
        if (!in.ok || (nv > 0 && (!g || nv > g->cells().size()))) return false;
        for (std::uint32_t k = 0; k < nv; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            if (!in.ok || i >= g->cells().size()) return false;
            g->cells_mutable()[i].vacant = true;
        }
    }
    // ---- v92 tail: the +0x40 nibbles. Pre-v92: the scene load's pack bytes.
    if (version >= 92) {
        CityGrid* g = w.grid_ ? &*w.grid_ : nullptr;
        if (g)
            for (Cell& c : g->cells_mutable()) c.gang_nibbles = 0;
        const std::uint32_t nn = in.get<std::uint32_t>();
        if (!in.ok || (nn > 0 && (!g || nn > g->cells().size()))) return false;
        for (std::uint32_t k = 0; k < nn; ++k) {
            const std::uint32_t i = in.get<std::uint32_t>();
            const std::uint16_t v = in.get<std::uint16_t>();
            if (!in.ok || i >= g->cells().size()) return false;
            g->cells_mutable()[i].gang_nibbles = v;
        }
    }
    // ---- v95 tail: the AI Buy's +0x258 book. Pre-v95: empty.
    w.orders_.buy_book_.clear();
    if (version >= 95) {
        const std::uint32_t nb = in.get<std::uint32_t>();
        if (!in.ok || nb > 1u << 16) return false;
        for (std::uint32_t k = 0; k < nb; ++k) {
            OrderSystem::BuyBookEntry b;
            b.settler_index1 = in.get<std::uint32_t>();
            b.buyer_index1 = in.get<std::uint32_t>();
            b.order = get_order(in);
            if (!in.ok) return false;
            w.orders_.buy_book_.push_back(b);
        }
    }
    // ---- v97 tail: the +0xBC crew head. Pre-v97: crew_leader_index1 carried
    // both links; it is the head when it names a class-28 head record, else none.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) e.head_index1 = 0;
        if (version >= 97) {
            const std::uint32_t nh = in.get<std::uint32_t>();
            if (!in.ok || nh > all.size()) return false;
            for (std::uint32_t k = 0; k < nh; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                const std::uint32_t h1 = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size() || h1 == 0 || h1 > all.size()) return false;
                all[i].head_index1 = h1;
            }
        } else {
            for (Entity& e : all) {
                const std::uint32_t l1 = e.crew_leader_index1;
                if (e.kind != EntityKind::Person || l1 == 0 || l1 > all.size()) continue;
                const Entity& l = all[l1 - 1];
                if (l.kind == EntityKind::Person && l.raw_tag == 28 && l.type_index == 28)
                    e.head_index1 = l1;
            }
        }
    }
    // ---- v98 tail: the run-time +0x11C mark. Pre-v98: none.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) e.second_list = false;
        if (version >= 98) {
            const std::uint32_t ns = in.get<std::uint32_t>();
            if (!in.ok || ns > all.size()) return false;
            for (std::uint32_t k = 0; k < ns; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size()) return false;
                all[i].second_list = true;
            }
        }
    }
    // ---- v100 tail: the held commands and the F.B.I.'s list. Pre-v100: none.
    {
        auto& all = w.entities_.all_mutable();
        for (Entity& e : all) {
            e.held_standing = false;
            e.held_by1 = 0;
        }
        std::vector<std::uint32_t>& list = w.justice_.fbi_custody();
        list.clear();
        if (version >= 100) {
            const std::uint32_t nh = in.get<std::uint32_t>();
            if (!in.ok || nh > all.size()) return false;
            for (std::uint32_t k = 0; k < nh; ++k) {
                const std::uint32_t i = in.get<std::uint32_t>();
                const std::uint8_t hs = in.get<std::uint8_t>();
                const std::uint32_t h1 = in.get<std::uint32_t>();
                if (!in.ok || i >= all.size() || h1 > all.size()) return false;
                all[i].held_standing = hs != 0;
                all[i].held_by1 = h1;
            }
            const std::uint32_t nl = in.get<std::uint32_t>();
            if (!in.ok || nl > all.size()) return false;
            for (std::uint32_t k = 0; k < nl; ++k) {
                const std::uint32_t i1 = in.get<std::uint32_t>();
                if (!in.ok || i1 == 0 || i1 > all.size()) return false;
                list.push_back(i1);
            }
        }
    }
    // ---- v102 tail: each live raid squad's case. Pre-v102: 0 (the squads' default).
    if (version >= 102) {
        std::vector<RaidSquad>& sqs = w.raid_squads_.squads_mutable();
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n != sqs.size()) return false;
        for (RaidSquad& sq : sqs) {
            sq.case_serial = in.get<std::uint32_t>();
            if (!in.ok) return false;
        }
    }
    // ---- v103 tail: each gang's HQ and hideaway. Pre-v103: the scene load's.
    if (version >= 103) {
        const std::uint32_t n = in.get<std::uint32_t>();
        if (!in.ok || n != w.gangs_.size()) return false;
        for (GangDef& gd : w.gangs_) {
            gd.hq_col = in.get<std::int32_t>();
            gd.hq_row = in.get<std::int32_t>();
            gd.hideaway_col = in.get<std::int32_t>();
            gd.hideaway_row = in.get<std::int32_t>();
            if (!in.ok) return false;
        }
    }
    // FLAG-100: the v25 tail's booked disposals as the bookings' own writes (the
    // Shut Down 0x686610 `& 0xFEFF | 0xC0`, the Sell 0x686740 `& 0xFCBF | 0x240`), on a
    // word that does not carry the bit yet (a save written before W2); a W2 save's word
    // already holds it and is kept as saved.
    if (w.grid_)
        for (const auto& [idx, pend] : disposal_books) {
            Cell& c = w.grid_->cells_mutable()[idx];
            if ((c.order_flags & (pend == 1 ? 0x80u : 0x200u)) != 0) continue;
            c.order_flags = pend == 1
                                ? static_cast<std::uint16_t>((c.order_flags & ~0x100u) | 0xC0u)
                                : static_cast<std::uint16_t>((c.order_flags & 0xFCBFu) | 0x240u);
        }
    w.entities_.set_press_cohort(
        w.reporters_.walkers().empty() ? 0 : w.reporters_.walkers().front().entity_index,
        w.reporters_.walkers().size());
    w.movement_.set_seed_store(&w.entities_);
    w.orders_.result_log_ = std::move(v45_results);   // (v45)
    w.orders_.seen_rival_log_ = std::move(v58_seen);  // B24 (v58)
    if (w.grid_) w.civilians_.bind(w.entities_, *w.grid_, w.movement_);
    w.rebuild_hood_list();   // S27: city+0x64, derived from the L5 records and the store
    // Re-pair the hidden drivers with their cars at the restored positions
    // (v13 overlays the saved bindings on top below).
    if (w.grid_) w.driving_.bind(w.entities_, *w.grid_);
    // [scenario/victory lane] A pre-v11 roster erase shifted the ambient-car
    // cohort's store indices — re-bind road traffic onto the surviving store
    // (routes are transient; cars re-plan on the next tick).
    if (rosters_erased && w.grid_) w.traffic_.bind(w.entities_, *w.grid_);
    // Rail movers: rebind over the restored store (a rail-cohort erase or a
    // roster erase shifted indices; positions moved either way), then apply
    // the v26 mid-route state on top of the fresh derivation.
    if (w.grid_) w.rebind_rail();
    // CLASS30-READERS: the class-30 readers' copies of the restored boss latches.
    w.justice_.set_gang_commands(w.gang_boss_index1_);
    w.meetings_.set_gang_commands(w.gang_boss_index1_);
    if (!v30_present) w.rail_.legacy_reset_trams();
    if (v26_present) {
        for (std::size_t k = 0; k < v26_trams.size(); ++k) {
            const V26Tram& t = v26_trams[k];
            for (auto& agent : w.rail_.trams_)
                if (agent.entity_index == t.idx) {
                    agent.line = t.line;
                    // Pre-v30 dirs belong to the shuttle model: the
                    // edge-to-edge fleet re-derives them from the rail.
                    if (v30_present && t.dir != 0) agent.dir = t.dir;
                    if (v30_present) agent.seq = v30_tram_seq[k];
                    break;
                }
        }
        if (v30_present) w.rail_.tram_seq_ = v30_tram_counter;
        if (v26_train_idx1 != 0 &&
            w.rail_.train_.entity_index1 == v26_train_idx1) {
            auto& tr = w.rail_.train_;
            tr.dir = v26_train_dir;
            tr.speed = v26_train_speed;
            tr.dwell = v26_train_dwell;
            if (v30_present) {
                tr.state = v26_train_state;
                tr.ramp = v26_train_ramp;
                tr.arrived = v30_arrived;
                tr.n_carriages = v30_carriages;
                tr.brake_v = v30_brake;
                tr.stop_v = v30_stop;
            } else {
                // Shuttle-model words: 0 cruise / 1 accel / 3 brake /
                // 4 stop, a 0..60 count-UP ramp, all 4 carriages; the run
                // counts as stopped once its head is past the stop word.
                static const std::uint8_t kLegacyState[5] = {
                    RailSystem::kRun, RailSystem::kAccel, RailSystem::kRun,
                    RailSystem::kBrake, RailSystem::kDwell};
                tr.state = kLegacyState[v26_train_state];
                tr.ramp = static_cast<std::uint16_t>(
                    std::max(1, 60 - static_cast<int>(v26_train_ramp)));
                tr.n_carriages = RailSystem::kUnits - 1;
                const bool south = tr.dir > 0;
                if (tr.station_row >= 0) {
                    const int base = 480 * tr.station_row;
                    tr.stop_v = south ? base : -66 * 4 + base + 744;
                    tr.brake_v = south ? tr.stop_v - RailSystem::kBrakeLead
                                       : tr.stop_v + RailSystem::kBrakeLead;
                    const auto& hd = w.entities_.all()[v26_train_idx1 - 1];
                    const int hv = 96 * static_cast<std::int16_t>(hd.fine_row) +
                                   hd.sub_y;
                    tr.arrived = (v26_train_state == 1 || v26_train_state == 4 ||
                                  (south ? hv > tr.stop_v : hv < tr.stop_v))
                                     ? 1 : 0;
                } else {
                    tr.stop_v = tr.brake_v = 0;
                    tr.arrived = 1;
                }
            }
        }
    }
    if (v30_present) {
        w.rail_.rng_ = v30_rng;
    } else if (w.grid_) {
        w.rail_.rng_ = 0x52B680u ^ w.grid_->rng_seed();   // the fresh seed
    }
    w.rail_.rng_seeded_ = true;

    if (version >= 13) {
        // ---- v13 overlays: the serialized system state replaces the binds'
        // re-derived defaults, restoring the continuous timeline exactly.
        const std::size_t store_n = w.entities_.all().size();
        // Vehicle triple + live journeys (driving_.bind reset both).
        {
            auto& all = w.entities_.all_mutable();
            for (std::size_t i = 0; i < all.size(); ++i) {
                all[i].aboard = v13_aboard[i] != 0;
                all[i].vehicle_index1 = v13_vehicle1[i];
                all[i].driver_index1 = v13_driver1[i];
            }
            w.driving_.journeys_ = std::move(v13_journeys);
        }
        // Movement agents, in the saved vector order (RNG draw order).
        w.movement_.states_ = std::move(v13_mstates);
        w.movement_.agent_of_.assign(store_n, -1);
        for (std::size_t k = 0; k < w.movement_.states_.size(); ++k)
            w.movement_.agent_of_[w.movement_.states_[k].entity_index] =
                static_cast<std::int32_t>(k);
        // The fighters of the v60 tail are pinned on the states just committed
        // (the pin is not saved; pinned while the tail was read, it landed on
        // the states this replaces).
        for (const BoutRecord& r : w.orders_.bouts_) w.movement_.set_pinned(r.self, true);
        // Civilian wander records.
        w.civilians_.civs_ = std::move(v13_civs);
        // Traffic car agents (occupancy re-stamps on the next index rebuild).
        w.traffic_.cars_ = std::move(v13_cars);
        w.traffic_.index_dirty_ = true;
        // The order book: saved slots (queues + executor scratch) replace
        // the bind's empty ones; index handles stay valid because the store
        // round-trips positionally (validated against ent_n above).
        w.orders_.slots_ = std::move(v13_slots);
        w.orders_.slot_of_.assign(store_n, -1);
        for (std::size_t k = 0; k < w.orders_.slots_.size(); ++k)
            w.orders_.slot_of_[w.orders_.slots_[k].entity_index] =
                static_cast<std::int32_t>(k);
        // The two generation watches are anchored on the queues
        // just committed, as bind() anchors them on its own. A queue's
        // generation is not saved (the staged queues above were rebuilt by
        // assign, so a slot with an order in flight stands at >= 1) and
        // bind() had anchored both on the empty slots: the first tick after
        // any load read every in-flight order as a new current one. The
        // order-report watch filed "I'm about to start the %s order." for
        // each, and hold_for_squad dropped the loaded squad_released latch
        // and cloned the leader's order over his members again.
        w.orders_.gen_shadow_.assign(w.orders_.slots_.size(), 0);
        for (std::size_t k = 0; k < w.orders_.slots_.size(); ++k) {
            const std::uint32_t gen = w.orders_.slots_[k].q.generation();
            w.orders_.gen_shadow_[k] = gen;
            w.orders_.slots_[k].squad_gen = gen;
        }
        w.orders_.abductions_ = std::move(v13_abductions);
        // Live crew meetings.
        w.meetings_.meetings_ = std::move(v13_meetings);
        w.meetings_.next_id_ = v13_next_meeting_id;
        // Kerb-pose self-heal AFTER the overlay, when driver bindings are
        // authoritative (SG5-02): inside driving_.bind every binding was
        // still reset, so a mid-journey gang car read as "parked" and was
        // force-kerbed off its true driving pose on every load — the
        // replay's first-tick divergence from the continuous timeline.
        w.driving_.heal_parked_gang_cars(w.entities_);
    } else {
        // ---- pre-v13 files: re-derive what the old format never carried.
        // Live meetings describe the PRE-load session's timeline — drop them
        // (fresh worlds carry none) and clear the stranded going-to-meeting /
        // at-meeting mode bits their members would otherwise keep for ever
        // (mode 1 self-heals through the weekly completion sweep).
        w.meetings_.meetings_.clear();
        w.meetings_.next_id_ = 1;
        for (Entity& e : w.entities_.all_mutable())
            if (e.week_order_mode >= kModeGoingToMeeting)
                e.week_order_mode = kModeNormal;
        // Reissue the police beats the empty order book lost.
        const auto& all = w.entities_.all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person) continue;
            if (e.raw_tag != 17 && e.raw_tag != 18) continue;
            Order patrol;
            patrol.kind = OrderKind::Patrol;
            patrol.flags = kOrderAutoIssued | kOrderWeeklyRepeat;
            patrol.patrol_radius = 6;
            w.orders_.assign(i, patrol);
        }
        // Pre-v13 files carry no journeys: every gang car is genuinely
        // parked, so the kerb self-heal is safe right after the binds.
        w.driving_.heal_parked_gang_cars(w.entities_);
    }
    // AMBIENT-DRIVERS (GOCS v96): drop a pre-v96 writer's synthetic drivers. No
    // car keeps one; each becomes a tombstone (no person, not alive, off the map, on no
    // list; the v66 tail carries it for this session's own saves).
    if (drv_n > 0) {
        auto& all = w.entities_.all_mutable();
        for (Entity& v : all)
            if (v.kind == EntityKind::Vehicle && v.driver_index1 > drv_at &&
                v.driver_index1 <= drv_at + drv_n)
                v.driver_index1 = 0;
        for (std::size_t k = drv_at; k < drv_at + drv_n && k < all.size(); ++k) {
            all[k].aboard = false;
            all[k].vehicle_index1 = 0;
            const auto k1 = static_cast<std::uint32_t>(k + 1);
            if (std::find(w.destroyed_.begin(), w.destroyed_.end(), k1) == w.destroyed_.end())
                w.destroy_person(k);
        }
        sim_log("load: %zu synthetic ambient driver(s) of a pre-v96 writer dropped", drv_n);
    }
    w.rebase_news_digest();   // The world-side week digest
    // The rebase reads the world as it stands; the save's snapshot
    // is the last rollover's, and what changed since is next week's news.
    if (version >= 62) w.news_digest_.restore_snapshot(w, v62_news);
    return true;
}

std::string sanitize_save_stem(const std::string& stem) {
    std::string out = stem;
    for (char& c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || c == ':' || c == '\\' || c == '/' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            c = '_';
    }
    return out;
}

bool verify_save_state(const std::string& path) {
    BufReader in;
    if (!in.open(path)) return false;
    char magic[4];
    in.raw(magic, 4);
    if (!in.ok || std::memcmp(magic, kMagic, 4) != 0) return false;
    const std::uint32_t version = in.get<std::uint32_t>();
    if (version < 1 || version > kVersion) return false;
    if (version >= 14) {
        const std::uint32_t want = in.get<std::uint32_t>();
        if (!in.ok) return false;
        if (fnv1a32(in.buf.data() + in.pos, in.buf.size() - in.pos) != want)
            return false;
    }
    return true;
}

bool peek_save_state(const std::string& path, std::string* scene_out,
                     std::uint32_t* week_out, std::uint32_t* grid_w_out,
                     std::uint32_t* grid_h_out) {
    Reader in;
    in.f.open(path, std::ios::binary);
    if (!in.f) return false;
    char magic[4];
    in.raw(magic, 4);
    if (!in.ok || std::memcmp(magic, kMagic, 4) != 0) return false;
    const std::uint32_t version = in.get<std::uint32_t>();
    if (version < 1 || version > kVersion) return false;
    if (version >= 14) in.get<std::uint32_t>();   // body checksum (unverified)
    const std::uint8_t slen = in.get<std::uint8_t>();
    std::string sname(slen, '\0');
    in.raw(sname.data(), slen);
    const std::uint32_t week = in.get<std::uint32_t>();
    if (!in.ok) return false;
    // v5+ header dims (blocks) sit past ticks+outcome; pre-v5 files carry
    // none — report 0 so callers can tell "unknown" from a real size.
    std::uint32_t gw = 0, gh = 0;
    if ((grid_w_out || grid_h_out) && version >= 5) {
        in.get<std::uint64_t>();   // ticks
        in.get<std::uint8_t>();    // outcome
        gw = in.get<std::uint32_t>();
        gh = in.get<std::uint32_t>();
        if (!in.ok) return false;
    }
    if (scene_out) *scene_out = sname;
    if (week_out) *week_out = week;
    if (grid_w_out) *grid_w_out = gw;
    if (grid_h_out) *grid_h_out = gh;
    return true;
}

bool regen_merged_roster(const SaveGenIdentity& gi) {
    return gi.version != 0 && gi.version < 80;
}

bool regen_pre_v88(const SaveGenIdentity& gi) {
    return gi.version != 0 && gi.version < 88;
}

bool regen_pre_v91(const SaveGenIdentity& gi) {
    return gi.version != 0 && gi.version < 91;
}

bool regen_pre_v93(const SaveGenIdentity& gi) {
    return gi.version != 0 && gi.version < 93;
}

std::uint32_t current_save_version() { return kVersion; }

bool peek_generation_identity(const std::string& path, SaveGenIdentity* out) {
    if (out) *out = SaveGenIdentity{};
    Reader in;
    in.f.open(path, std::ios::binary);
    if (!in.f) return false;
    char magic[4];
    in.raw(magic, 4);
    if (!in.ok || std::memcmp(magic, kMagic, 4) != 0) return false;
    const std::uint32_t version = in.get<std::uint32_t>();
    if (version < 1 || version > kVersion) return false;
    if (out) out->version = version;   // G2: the generator the file was written by
    if (version < 24) return true;   // valid pre-v24 file: no identity
    in.get<std::uint32_t>();         // body checksum (unverified, like peek)
    const std::uint8_t slen = in.get<std::uint8_t>();
    std::string sname(slen, '\0');
    in.raw(sname.data(), slen);
    in.get<std::uint32_t>();   // week
    in.get<std::uint64_t>();   // ticks
    in.get<std::uint8_t>();    // outcome
    for (int i = 0; i < 5; ++i) in.get<std::uint32_t>();   // dims/progress/tpw
    const std::uint8_t llen = in.get<std::uint8_t>();
    std::string leader(llen, '\0');
    in.raw(leader.data(), llen);
    std::array<std::uint8_t, 4> garage{};
    for (auto& g : garage) g = in.get<std::uint8_t>();
    if (!in.ok) return false;
    if (out) {
        out->present = true;
        out->leader_name = std::move(leader);
        out->garages = garage;
    }
    if (version >= 62) {   // The knobs and the generator's inputs
        const std::uint16_t pct = in.get<std::uint16_t>();
        const std::uint8_t opp = in.get<std::uint8_t>();
        const std::uint8_t gen = in.get<std::uint8_t>();
        const std::int32_t cash = in.get<std::int32_t>();
        const std::uint8_t hoods = in.get<std::uint8_t>();
        if (!in.ok) return false;
        if (out) {
            out->has_session = true;
            out->economy_pct = pct;
            out->opponents_ai = opp;
            out->gen_economy = gen;
            out->starting_cash = cash;
            out->starting_hoods = hoods;
        }
    }
    if (version >= 88) {   // G2B: the human command's blob identity
        std::string str[3];
        for (auto& v : str) {
            const std::uint8_t n = in.get<std::uint8_t>();
            v.assign(n, '\0');
            in.raw(v.data(), n);
        }
        const std::uint8_t female = in.get<std::uint8_t>();
        const std::uint8_t ethnic = in.get<std::uint8_t>();
        if (!in.ok) return false;
        if (out) {
            out->leader_first = str[0];
            out->leader_nick = str[1];
            out->leader_last = str[2];
            out->leader_female = female != 0;
            out->leader_ethnic = ethnic;
        }
    }
    return true;
}

}  // namespace goc::core
