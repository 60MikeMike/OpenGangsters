// Native save format for the recode ("GOCS") — snapshots the World's
// runtime state on top of a scenario (documents
// the ORIGINAL save dialect; importing those is the load_scene "save:" path —
// this is the new engine's own format).
//
// Layout (little-endian):
//   char[4] "GOCS"; u32 version
//   [v14] u32 bodyFnv   (FNV-1a-32 over EVERYTHING after this field;
//         the loader refuses mismatches, older versions carry no checksum)
//   u8 sceneLen; char scene[]           (scenario file stem)
//   u32 week; u64 ticks; u8 outcome
//   [v5] u32 gridW; u32 gridH; u32 cellCount   (validated against the live grid)
//   u32 gangCount;   { i64 cash } x gangCount
//   [v5]             { u8 len; char name[len] } x gangCount
//   ... entity / business / economy / premises / churn / justice tails
//       (version-gated; see save_state.cpp)
//   [v5] u8 hasView; { f32 camX; f32 camY; f32 zoom }   (app camera snapshot)
//   [v12] planning phase + held week plans
//   [v13] SIM-CONTINUITY tail (QA): RNG stream state, telemetry,
//         politics/latches, last-week report, per-entity raw_tag/escort/
//         vehicle-triple/patrol-area, grid runtime planes (LV/claims/
//         protection/zones/occupier attitudes), police dept rosters, the
//         ACTIVE ORDER BOOK, live crew meetings, and the ambient agent
//         layers (movement/civilians/traffic/driver journeys) in live
//         vector order — a loaded game resumes the continuous timeline.
//   [v14] HOSTILITY-WINDOW tail (QA): per-gang rolling hostility
//         EVENT window (gang+0x52C u8[4 weeks][4 rivals]) + perceived
//         rival power (+0x594 i64[4]); per-entity skim_kept (person+0x13C,
//         the rider); the week-scoped digest counters the v13
//         tail missed (justice filed/witnessed pair, defection counters).
//         Mid-combat saves now replay the echo folds exactly — the
//         v0.13.27 "one echo-step delta" caveat is RETIRED for v14 files.
//   [v15] ELIMINATION TOMBSTONES (QA R4 soak SG4-01): per-gang `active`
//         enable byte + `elim_week`. Every load topology that rebuilds
//         the scene before applying the snapshot (fresh boot, menu load,
//         Continue, in-session F9 after QA4) re-actives all
//         authored gangs during the scenario parse; without this tail an
//         eliminated gang resurrected as a one-rollover zombie with a
//         restamped tombstone week. Dead gangs now stay dead with the
//         true week across every reload.
//   [v16] REMIT DIGEST COUNTERS (QA R5 baseline cert): the week-scoped
//         SG4-02 observability row (collect serves/refusals/take +
//         shakedown take) — v0.13.48 grew the counters without a save
//         tail, so a mid-week in-session F9 zeroed them and the replayed
//         week's `remit:` digest under-counted the pre-save span (the
//         only digest delta in an otherwise byte-exact replay). Same
//         counters-completion shape as the v14 justice/defection tail.
//   [v17] LIVE MOVEMENT TRANSIENTS (QA R5 SG5-02): the per-journey
//         walk-stall watchdog pin (pin_col/pin_row/pin_since) + ped-block
//         hold age (held_ticks), and the per-agent kerb-hold flag
//         (held_now), both in the v13 layers' vector order with
//         re-validated counts. The old "transient — a loaded journey just
//         re-measures" contract silently re-armed every in-flight stall
//         on load, so busy-world mid-week saves replayed into a legally
//         different continuation (racket-exec order swaps, remit drift —
//         the round-5 expansion-window/wk-15 divergence). None of the
//         three can be re-derived from a snapshot: the pins are memory of
//         PAST positions, the hold flag of the last heavy tick's
//         RNG-jittered substep evaluation.
//   [v18] KNOWNNESS MASKS (reserved slot): sparse
//         {u32 cellIdx; u8 mask} list of every cell with a non-zero
//         per-gang known nibble (Round-3 — the retail cell +0x28
//         nibble, serialized per business cell by 0x5243B0). The saved
//         list is authoritative on load (seeds zeroed first), so a
//         session's occupier-teardown clears survive the round-trip.
//   [v19] SCHEDULER SPEED LEVEL (QA planning-moment purity): one
//         byte, level index 0..4 = 1/2/4/8/10X — the retail city+0x16D8
//         byte, which rides the serialized city block in every retail
//         save. Unserialized, a loaded timeline inherited the PRE-LOAD
//         session's live speed (boot flags / in-session level), so the
//         same file continued differently per load topology; planning
//         fixtures now carry the halt's own 1X slam and the committed
//         week's pace is a pure function of (serialized state, explicit
//         edits).
//   [v20] PERSON IDENTITY KNOWNNESS + THE POLICE RAID-SQUAD REGISTRY
//         (wave-9 knownness/orders lane; ledger2 rows 7 + 6 share the
//         bump — the one-bump lesson, fourth application):
//         (a) sparse {index1 u32, mask u8} list of every entity with a
//         non-zero identity_known_mask (the retail person +0x84 bits
//         8-11; own-gang knowledge implied, never stored) — saved list
//         authoritative, seeds zeroed first, the v18 cell-mask contract;
//         (b) the live squad registry (the retail city+0x2A8 CList):
//         next_id + pump_tick + per squad {id, stagger, phase, target
//         cell, station cell, target_gang, watchdog age, member index1 +
//         arrived list}. Members' travel/hold orders already ride the
//         v13 order book, so a mid-raid v20 load RESUMES the raid.
//   [v22] EXTERNAL-AUDIT STATE (one bump for the wave, the
//         §8 lesson): mayor-org sentiment channels (hostility +
//         counter u8[4] each), the election-race block (active/
//         by-death byte + principal A/B index1 + seated mayor person
//         index1), and the wave's later tails (specialist hire tags,
//         snitch stamps, prisoner actions, 10-slot armory, WeekStat
//         series, lagged diplomacy snapshot) — see save_state.cpp.
//   [v23] SNITCH PERSON IDENTITY (wave-13 Q3 — the retail HQ-patrol
//         informant settled from the corpus): per gang {quality u8
//         (+0x99, rand%3+1), hostility i16, fear i16}. The per-buy count
//         fields stay transient (retail recomputes them at page open).
//         Pre-v23: the fresh scene-build rolls stand (deterministic per
//         scene; identical across load topologies).
//   [v24] GENERATION IDENTITY (the wave-13 v0.13.132 filed candidate):
//         {u8 leaderLen; char leader[]; u8 garage[4]} in the PEEKABLE
//         header (after ticksPerWeek, before the gang block) — the human
//         gang's display name plus the per-gang boot-seeded garage-car
//         counts, so the "New City #<seed>" regeneration chain (cold
//         menu-load / Continue / in-session F9) replays the SAVE'S
//         generation inputs instead of the live session's settings/
//         leftovers. Closes the wave-13 forward-load caveat (a 21-entity
//         positional drift between the menu topology — which boots Scene1
//         first and leaked its stock garage counts 8/9/10/2 into the
//         generated city's garage seeding — and the CLI topology's min-2
//         garages). Pre-v24: no identity — regeneration keeps the live
//         session knobs (the documented caveat semantics).
//   [v25] BOOKED DISPOSALS + NON-MASTER OWNERSHIP (wave 16 — the panel
//         Shut Down / Sell sim backing): sparse tail {u32 idx; u8
//         pending_disposal; i8 runner_gang; u32 runner_entity} for cells
//         carrying a booked shut/sell (the retail flag-window bits 7/9,
//         settled at the weekly rollover) or gang ownership outside the
//         v3 biz-master section (type-6 warehouses / type-7 kitchens
//         bought via the Buy arms; the shut-razed gang-owned Lots).
//         Pre-v25: no booked disposals; those bindings stay lost exactly
//         as the writing binaries lost them (documented legacy default).
//   [v26] RAIL MOVER MID-ROUTE STATE (wave 19 / W19-1): per tag-8 tram
//         {entity_index u32, authored +388 line byte, shuttle direction
//         i8} + the viaduct train's 0x52B940 state machine {master
//         index1, state, speed word, direction, dwell, ramp}. Geometry
//         (median runs / rail line / terminal stop) re-derives from the
//         grid at bind. Pre-v26 files: the fresh-bind derivation stands
//         AND the loader's rail-deficit arm erases the runtime rail
//         cohort (kRailSource: the stock scenes' spawned carriages / the
//         generated fleet) when the saved count lacks it — the police-
//         fleet precedent, so pre-v26 saves keep loading positionally.
//         W19-2/W19-3 riders (same wave, same dialect — no external
//         writers): the 40 Hoods.xtx used flags (the retail s4
//         hood_used bytes; hires stay consumed across a load), the HoF
//         scorer feeds (per gang i64 lifetime legal/illegal income —
//         the never-reset retail +1264/+1268 — + i32 attributed kills),
//         and the u32 career stamp (retail cmd+2084 GetTickCount id,
//         serialized verbatim; the HoF same-person dedupe key).
// Older versions (1..19) still load; absent fields keep their documented
// defaults (pre-v13: meetings reset, police beats re-issued, dice reseed;
// pre-v14: hostility window / perceived power / skim_kept reset to the
// fresh-world zeros so in-session and fresh-process loads agree;
// pre-v15: gang enable flags keep the BASE world's values — a scene
// rebuild re-actives all authored gangs, the legacy resurrection
// semantics, documented in SG4-01; pre-v16: the remit digest counters
// reset to the fresh-world zeros, same agreement contract as v14;
// pre-v17: stall pins re-arm and hold ages zero on load — the legacy
// re-measure semantics, agreement contract unchanged; pre-v18: the
// ADJUDICATED all-known-to-human default — those sessions showed full
// intel everywhere, so the human bit sets on every building/business
// master and rival bits keep the scene seeds; the retail-faithful
// "unknown until re-scouted" alternative would hide intel the save's
// own session had already shown, so it lost the adjudication;
// pre-v19: the live session speed persists across the load — the legacy
// inherit-the-boot-speed semantics, documented in the record;
// pre-v20: person identities default ALL-KNOWN-TO-HUMAN on gang persons
// (the v18 precedent — those sessions' picks treated every rival as
// identifiable; hiding them would refuse orders the save's own session
// allowed) and the squad registry stays EMPTY — the documented self-heal
// semantics: officers finish their walk legs, the weekly upkeep sweeps
// the orphaned auto-Stand holds, the raid re-arms at the next heat
// check (the round-9 fr4c behavior, bounded to one week).
//
// NOT byte-canonical across a frozen save→load→save cycle (documented contract):
// the lifetime tick counter (`ticks`, informational
// on load) is re-stamped from the live scheduler, and one ambient sub-cell
// rebind can move a parked driver by a sub-cell step. Both are proven
// replay-inert (round-3 B≡B2 0/104); TOOLING MUST NOT use byte-equality
// as save identity — replay equivalence is the contract.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace goc::core {

class World;

// Optional presentation-state snapshot riding along with the sim state (the
// app's camera). Core does not interpret it; it round-trips for the caller.
struct SaveView {
    float x = 0.0f;
    float y = 0.0f;
    float zoom = 1.0f;
    bool present = false;
};

// Serialize the world's runtime state (+ optional camera). Returns false on
// IO failure.
bool save_world_state(const World& w, const std::string& scene,
                      const std::string& path, const SaveView* view = nullptr);

// Apply a snapshot onto a freshly-loaded World of the SAME scenario.
// Returns false on IO/validation failure (wrong scene, dim/count mismatch).
// `view_out` (optional) receives the saved camera when the file carries one.
bool load_world_state(World& w, const std::string& scene, const std::string& path,
                      SaveView* view_out = nullptr);

// The loader's entity-count refusal diagnostic, composed pure so tests can
// pin both message forms (QA round-12 F-1). `scene` is the save's HEADER
// scene name: the generated form ("New City #<seed>" — the app's new-game
// title mint, which the regeneration chain parses back) names the probable
// cause, because a generated city failing the census guard means the city
// GENERATOR changed between writer and reader (the round-12 repro: pre-W20
// banks vs the W20 register-F census). Every other scene keeps the wave-13
// count diagnostic verbatim. Message only — the guard's gate and return
// path are untouched.
std::string entity_count_refusal_message(const std::string& scene,
                                         std::uint32_t saved_count,
                                         std::size_t live_count);

// Cheap header probe for save-slot labels: reads magic/version/scene/week
// without touching a World. Returns false if the file is not a GOCS save.
// Deliberately does NOT hash the body (the save/load spread re-labels
// slots per frame): a v14 file with a corrupt BODY still lists — the
// loader's checksum verify refuses it through the failure path.
// `grid_w_out`/`grid_h_out` (optional) receive the v5+ header's grid
// dimensions in blocks (0 for pre-v5 files) — the wave-13 F2 surface: a
// cold load regenerates "New City #" scenes with the FIXED retail citygen
// (40x32, city[178]/[179]; the retail New Game has no map-size
// input), so a save written under the QA-only --map-w/--map-h override
// refuses the dims guard, and the caller can now say WHY.
bool peek_save_state(const std::string& path, std::string* scene_out,
                     std::uint32_t* week_out,
                     std::uint32_t* grid_w_out = nullptr,
                     std::uint32_t* grid_h_out = nullptr);

// The v24 generation identity (see the format ledger above): what the
// "New City #<seed>" regeneration chain needs to rebuild the SAVE'S city
// rather than the live session's variant of it.
// F4 (GOCS v62): the header also carries the session's two knobs and
// the generator's inputs the writer ran with — 9 bytes after the garage
// vector {u16 economy strength %, u8 opponents AI, u8 the generator's
// economy band, i32 starting cash, u8 starting hoods}. They sit in the
// header because the regeneration reads them before a world exists; the
// loader applies the first two (and restores the victory block's copies of
// the rest) itself. Pre-v62 files: has_session false, and every load keeps
// the caller's knobs, as it did.
struct SaveGenIdentity {
    bool present = false;                    // v24+ file
    std::string leader_name;                 // human gang display identity
    std::array<std::uint8_t, 4> garages{};   // per-gang seeded garage cars
    bool has_session = false;                // v62+ file: the five below are the save's
    int economy_pct = 100;                   // World::economy_strength()
    int opponents_ai = 0;                    // World::opponents_ai() (0..3; city+0x25BD)
    int gen_economy = 1;                     // VictoryInfo::economy_strength (0..2)
    int starting_cash = 0;                   // VictoryInfo::starting_cash (city[2416])
    int starting_hoods = 0;                  // VictoryInfo::starting_hoods (city[2417])
    std::uint32_t version = 0;               // G2: the file's GOCS stamp (0 = no file)
    // G2B (GOCS v88): the human command's New Game blob (empty names = unnamed).
    std::string leader_first, leader_nick, leader_last;
    bool leader_female = false;
    int leader_ethnic = 0;
};

// Header probe for the generation identity (peek-cheap, body unhashed —
// the same contract as peek_save_state). Returns false only for a missing/
// non-GOCS file; a valid pre-v24 file returns true with present == false,
// and the caller keeps its legacy regeneration knobs.
bool peek_generation_identity(const std::string& path, SaveGenIdentity* out);

// ROSTER-B3 (GOCS v80): true when the save was written by the pre-v80 city
// generator (the merged boss), whose "New City #<seed>" store the regeneration
// must rebuild for the positional snapshot to apply (CityGenParams::merged_roster_pre_v80).
bool regen_merged_roster(const SaveGenIdentity& gi);
// G2B (GOCS v88): true when the save was written by the pre-v88 generator (no command
// attitude draws, no known bits, no blob identity, the staged garage; B), which
// the regeneration must rebuild (CityGenParams::generator_pre_v88).
bool regen_pre_v88(const SaveGenIdentity& gi);
// V3 (GOCS v91): true when the save was written by the pre-v91 generator (no roster man's own
// 0x460640 draws, no blob face word), which the regeneration must rebuild
// (CityGenParams::generator_pre_v91).
bool regen_pre_v91(const SaveGenIdentity& gi);
// Y4 (GOCS v93): true when the save was written by the pre-v93 generator (each starting car
// on the recode's lane berth, not 0x6161E0's spiral from the HQ), which the
// regeneration must rebuild (CityGenParams::generator_pre_v93).
bool regen_pre_v93(const SaveGenIdentity& gi);
// The GOCS stamp this build writes.
std::uint32_t current_save_version();

// Standalone integrity probe, no World required (QA4): magic +
// version range + the v14 body-checksum verify — the same gates the loader
// itself runs before parsing a byte. The app's in-session reload path
// (F9 / the book's LOAD plate) tears the live scene down and rebuilds it
// from disk BEFORE applying the snapshot; this probe runs first so a
// corrupt file refuses while the live session is still intact. Pre-v14
// files carry no checksum — for them this is the magic/version gate only
// (the same guarantee the loader has for them).
bool verify_save_state(const std::string& path);

// QA state-hash instrument (SG5-02 diff-driven method, wave 6): named
// per-layer FNV-1a-64 hashes over the byte spans the WRITER would emit for
// this world — the "subsystem hashes right after load vs the continuous
// twin at the same tick" tool. Because the spans are the save's own bytes,
// the instrument can never drift from the format; a differing row names
// the leaking subsystem directly (hdr/entities/biz/…/move_states/civs/
// cars/journeys/v14…v17). Diagnostic only: no world mutation; with
// `dump_path` set it also writes the raw image + a .marks.txt offset
// sidecar so an offline byte-diff maps straight to a section.
std::vector<std::pair<std::string, std::uint64_t>> debug_save_section_hashes(
    const World& w, const std::string& dump_path = std::string());

// The same writer pass as a RULER: each section mark as {name, END offset}
// in the image, plus the image size. The header carries the scene name, so
// tests measure FROM THE IMAGE END (`image_size - end`) — the distance is the
// same in a real save of the same world. The tail-offset pins locate a field
// by its section instead of summing every later tail, so a new version
// rung (or one slotted in between at integration) needs no pin edits.
std::vector<std::pair<std::string, std::size_t>> debug_save_section_ends(
    const World& w, std::size_t* image_size);

// Filename-safe form of a scene stem for composing .gocsave paths:
// Windows-illegal filename characters <>:"/\|?* and control bytes
// map to '_'. Unsanitised, the ':' in "save:Week 1.011" / "tutorial:Tutorial1"
// stems diverts the write into an NTFS alternate data stream on a 0-byte
// host file — invisible to every directory scan and silently lost on any
// non-NTFS copy. Callers keep the ORIGINAL stem inside the GOCS header
// (save_world_state's `scene`), so loads and Continue still resolve the
// right scene; only the on-disk filename changes.
std::string sanitize_save_stem(const std::string& stem);

}  // namespace goc::core
