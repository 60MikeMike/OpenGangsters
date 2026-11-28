// Justice pipeline — deep-RE parity port:
// crime events (0x48 objects, police +0xF8 / FBI +0x138 dockets) -> witness
// sweep -> investigation details -> the COURT-CASE machine (0xC records keyed
// by crime SERIAL at city+0x6F20: interrogation -> adjourn -> trial -> verdict
// over ~9-13 weeks) -> the exact verdict inequality (04 §6.4) -> convicts
// removed from gang, then PERMANENTLY world-removed two court passes later
// (0x485030 stage 3, COURT-STAGE3; 04 §6.5:
// there is no sentence-length countdown in the original; the Crime.xtx
// `sentence` column is only a raid/AI weight).
//
// Also here: the FBI department state (op records fbi+0x170 armed by
// low-loyalty convictions and consumed as pre-solved leader-arrest raids,
// per-gang pressure dwords +0x190, street wanted threshold suspicion >
// 200+rng%64, arrest-on-sight at >10 cop-kills), the prisoner hold/release
// pass, tax-evasion filings from held accountants (row 37), and the
// chief-bribe -> favor-blend corruption channel (04 §9).
//
// Staging notes (documented deviations from the original):
// - Squad/detail OBJECTS are not modeled; investigation assignment is a
//   per-crime {investigator skill, weeks} pair fed by the world's weekly
//   former pass (04 §4.1) and the "out of time" drop lives in the docket
//   pass (0x580360 Detail_WeeklyWork shape).
// - Officials: tag-22 attorneys carry the retail +0x70 PROSECUTOR-SKILL
//   byte in Entity::stealth (authored s22 values 140..253; minted
//   replenish attorneys roll 128+rng%128 = the retail 0x4FBDC0 tail) —
//   the verdict roll reads it (the old
//   "judge.skill" transcription was the ATTORNEY read). Judges (tag 21)
//   and jurors (tag 16) carry no skill byte (the judge's authored +0x80
//   u8 has no recovered reader); official_skill() remains the id-derived
//   64..191 stand-in for legacy-save officials with stealth 0. Favor (the
//   marker15 per-gang channel) lives on the Entity (official_favor[4]),
//   default 0 = unhostile court (04 §6.4 interpretation note: bribes
//   lower it, docket pressure raises it).
// - The FBI heat bytes (+0x15E/+0x162/+0x166) are not modeled
//   settled them INERT in retail: their pass 0x4F4C60 runs
//   weekly (the post-rollover driver 0x7669D0 phase 0, not daily; +0x15E :=
//   +0x162, +0x162 := 0, streak +0x166 = 5 while both >= 2 else -1), and
//   +0x162 has no writer besides the ctor zero 0x4F36C0 / the section-10
//   load 0x4467F0 / that shift, nor +0x166 a reader. The op/pressure
//   tables are the live FBI state.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/constants.h"

namespace goc::core {

// Crime state bits0-4 of +0x14 (04 §1.5). 7 = post-court hold: the case
// record closed, the crime waits one week for the delete pass.
enum class CrimeState : std::uint8_t {
    Pending = 1, Investigating = 2, Dropped = 3, Solved = 4, InCourt = 5,
    Deleting = 6, Concluded = 7,
};

struct CrimeEvent {
    std::uint32_t serial = 0;
    std::uint8_t order_type = 0;    // Crime-table row (order kind id, +0x06)
    CrimeState state = CrimeState::Pending;
    std::uint8_t owner = 0;         // +0x20: 0 = police docket, 1 = FBI docket
    int suspicion = 0;              // +0x24 case VALUE (grows 25%/witness;
                                    // feeds the verdict + dispatch rolls)
    int grace = 0;                  // +0x28: ticks ONLY in state Dropped
    int gang = 15;                  // lead-suspect gang (+0x40; 15 = none)
    std::uint16_t col = 0, row = 0;
    std::vector<std::uint32_t> suspects;    // entity index + 1 (cap 10)
    std::vector<std::uint32_t> witnesses;   // entity index + 1 (cap 6)
    int court_weeks = 0;            // legacy v4-save field (machine unused)
    bool cop_victim = false;        // murder of a police/FBI victim: the
                                    // suspects' cop-killer +2/-1 bookkeeping
    // ---- case-phase fields (04 §1.5 raw +0x2C..+0x3C) ----------------------
    int investigator_skill = -1;    // assigned detail's interrogation skill
                                    // (+0x2C; -1 = none, state 2 reverts to 1)
    int investigation_weeks = 0;    // detail work countdown ("out of time")
    std::uint32_t judge_index1 = 0;     // +0x30 assigned judge (entity idx+1)
    std::uint32_t attorney_index1 = 0;  // +0x34 prosecuting attorney
    std::vector<std::uint32_t> jurors;  // +0x3C {person} pairs, target 12
    // marker15 per-gang favor bytes: weekly blend toward the dept channel
    // (04 §4 step 2 — the police-chief corruption bleed).
    std::array<std::int16_t, 4> favor{};
    // (GOCS v55). +0x14 bits 5-6: the ctor 0x722DF0 sets 2 and the
    // weekly 0x723DA0 steps it down, so a crime prints in exactly the paper
    // of the week that filed it (the 0x598140 / 0x599520 gate `& 0x60`).
    std::uint8_t decay = 2;
    std::uint32_t victim_index1 = 0;   // +0x44 retained target (entity idx+1)
    // The event log's tip list (stats+0, 0x43AED0 add, 0x43B130 age, freed at
    // age 8): 0 = not listed, else age + 1 (0x43B2E0 tests membership).
    std::uint8_t tip_age = 0;
};

// Court-case record (0xC, ctor 0x484500; city+0x6F20 list — 04 §1.6).
struct CourtCase {
    std::uint8_t state = 0;    // 0 interrogation, 1 trial, 2 adjourned,
                               // 3 verdict/closing (dbg page 0x61D160)
    std::uint8_t timer = 4;    // week timer (ctor 4)
    std::uint8_t docket = 1;   // 1 = crime lives in the police list, 0 = FBI
    std::uint8_t verdict = 0;  // 1 acquitted, 2 guilty, 3 void/no-case
    std::uint32_t crime_serial = 0;
};

// FBI per-gang operation record (fbi+0x170 {u8 kind, u32 value} — the
// biggest financial crime the FBI can pin on the gang; armed by court
// convictions (04 §6.3), consumed by the weekly leader-raid (04 §8.4)).
struct FbiOpRecord {
    std::uint8_t kind = 0;
    std::int32_t value = 0;
};

// FBI department state (game[168], 04 §1.2): the op records and the
// per-gang pressure dwords (+0x190) added to investigation success rolls.
// +0x190 is written ONLY by the weekly 0x4F5860 engine — it holds
// THIS week's gang-suspicion rise (0 when the illegal lane is negative),
// read by next week's racket-branch investigation roll.
struct FbiState {
    std::array<FbiOpRecord, 4> ops{};        // fbi+0x170
    std::array<std::int32_t, 4> pressure{};  // fbi+0x190
    // The department's ZEAL byte fbi+0x04 — the addend of the
    // street-crime investigation roll, the accountant flag, the racket
    // roll, 0x4F6220's manager bar and the 0x4F6750 crackdown (0x4F5AE0
    // `*(u8*)(this+4)`). A scenario/save load takes the authored first byte
    // of the section-10 tag-34 walk (0x4467F0 -> 0x44AB30 reads 1 byte into
    // dept+4); a replaced chief rolls 128 + rand%80 (0x4F80D0 -> 0x4F3CE0).
    // 0x4F80D0 is the chief's vt+0x30: it news a fresh 0x1A8
    // dept, swaps game[168] and re-parents the four agent lists.
    // reached through his vt+0x90 by a strike on his building, seen live.
    // 156 = the modal stock value (Scene1/4/7/8/9), the World-less default.
    std::uint8_t zeal = 156;
    // fbi+0x16C — the 0x4F6750 payroll crackdown latch: a week that
    // counts more than 100 police officers on any gang's payroll arms it,
    // the next week's pass disarms it and culls the lawyers' lists. GOCS
    // v34 tail (e).
    bool payroll_crackdown = false;
};

struct JusticeWeekly {
    int dropped = 0;
    int squealed = 0;          // interrogation-stage squeals (adjournments)
    int to_court = 0;          // crimes promoted to state 5 this pass
    int convictions = 0;       // guilty verdicts applied to suspects
    int acquittals = 0;        // cases closed with verdict 1
    int releases = 0;          // prisoners released home by the dept pass
    int removed = 0;           // convicts world-removed (CourtCase_Delete)
    int fbi_ops_armed = 0;     // informant convictions arming +0x170 records
    int fbi_ops_consumed = 0;  // leader-arrest raids filed from op records
    int tax_filings = 0;       // row-37 crimes filed from held accountants
    int street_wanted = 0;     // FBI street-flagging wanted writes
    int squad_solved = 0;      // Police crimes solved by their squad (0x7425E0)
    int fbi_solved = 0;        // FBI-DETAIL-ROLL: F.B.I. crimes solved by their detail (0x580360)
    bool human_boss_convicted = false;   // human tag-31 guilty verdict
    int human_boss_sentence = 0;   // sentence/10 clamp 1..52 (outcome pick
                                   // only — no jail term exists, 04 §11.1)
    // Pipeline instrumentation (QA round-2): filings since the last
    // weekly + the end-of-pass docket/custody snapshot, so the always-on
    // `justice:` digest line can expose stage starvation at a glance.
    int filed = 0;             // crimes filed since the last weekly tick
    int witnessed = 0;         // ...of which carried >= 1 witness
    int dk_pending = 0;        // docket snapshot AFTER the pass, by state
    int dk_investigating = 0;
    int dk_solved = 0;
    int dk_in_court = 0;
    int cases_open = 0;        // live court-case records after the pass
    int in_custody = 0;        // persons banked at the stations right now
    int judges = 0;            // live bench (tag 21 / tag 22) — court opens
    int attorneys = 0;         // need one of each (04 §5 state 4)
    // RAID-RECLASS stage 3: the F.B.I. custody walk 0x4F4340 (prisoner_pass).
    // fbi_walked: every man it took, whose current goal +0x54 it deleted (the World drops
    // his current order); fbi_sent_home: the ones it moved to their +720 (vt+4 = 0x5D1E50,
    // a setPos), which the World re-seats on the map.
    std::vector<std::uint32_t> fbi_walked;
    std::vector<std::uint32_t> fbi_sent_home;
};

// A queued constable response; the World drains it per tick and sends the
// nearest idle constable at the man. S22: no live producer.
// The filing and the fire event queued one, citing 0x7224D0 and 0x40466F;
// those are the molotov's street burst (vt+0x90 setOnFire) and
// Sound_PlaySample46At. Retail's police take a man through their own stimulus
// (vt+0x5C 0x516450 codes 0 / 0x0A); its senders are not read.
struct CrimeAlert {
    std::uint16_t col = 0, row = 0;
    std::uint32_t perp_index1 = 0;   // entity index + 1
};

// The 0x576B30 detective draw — the index (into
// `pool`, searched from `from`) of the officer minimising the 0x578500
// comparator |R - res_o(g)| + |R - o+0x70|, the first minimum in pool order;
// res_o = (hostility[g] - fear[g] + 256) >> 1 (0x5A4400), o+0x70 =
// police_stats[0]. R is the department's own 0x5A4400 toward the crime
// gang; the recode has no department attitude object, so R is the neutral
// 128 (documented reduction). pool.size() when nothing is left.
std::size_t pick_detective(const std::vector<std::size_t>& pool, std::size_t from,
                           const std::vector<Entity>& all, int gang);

class JusticeSystem {
public:
    void set_crime_table(const data::CrimeTable* t) { crimes_table_ = t; }
    void set_constants(const data::GameConstants* c) { constants_ = c; }
    // The city grid the FBI docket dispatch reads for the kind >= 44
    // racket branch (0x4F5AE0 L178-197: the crime cell's GetType and its
    // vt+0xA8 occupier). The World re-binds it before each weekly pass.
    void set_grid(const CityGrid* g) { grid_ = g; }
    // CLASS30-READERS: each gang's command object (entity index + 1; the World's
    // boss latches), retail's class 30, which the recode spawns as raw_tag 31.
    void set_gang_commands(const std::array<std::uint32_t, 4>& c) { commands_ = c; }
    const std::array<std::uint32_t, 4>* gang_commands() const { return &commands_; }
    const std::vector<CrimeEvent>& crimes() const { return crimes_; }
    std::vector<CrimeEvent>& crimes_mutable() { return crimes_; }
    const std::vector<CourtCase>& court_cases() const { return court_cases_; }
    // The type-9 press records (0x438C80, deduped by person): who
    // the custody insert took this week and the crime that named him.
    struct NewsArrest {
        std::uint32_t person_index1 = 0;
        std::uint32_t crime_serial = 0;
    };
    std::vector<NewsArrest>& news_arrests() { return news_arrests_; }
    const std::vector<NewsArrest>& news_arrests() const { return news_arrests_; }
    // RAID-RECLASS stage 3: the F.B.I.'s custody list (+0xB0, the detail's
    // +0x8C + 0xF8), entity index + 1 in list order. 0x585CB0's tag-30 arm appends the held
    // command (unless he is on it); the F.B.I. weekly 0x4F4340 walks it (prisoner_pass).
    // GOCS v100.
    std::vector<std::uint32_t>& fbi_custody() { return fbi_custody_; }
    const std::vector<std::uint32_t>& fbi_custody() const { return fbi_custody_; }
    // The 0x407BBC > 200 sites: the victim tips the police off. Files the
    // crime, then +5 case value and the tip list (0x4C64C0, 0x4DD6A0,
    // 0x4CD730, 0x4DD9C0, 0x4DE030: `+0x24 += 5; 0x43AED0(serial)`).
    std::uint32_t file_tipped_crime(int order_type, EntityStore& entities,
                                    std::size_t perp_index,
                                    std::uint32_t victim_index1,
                                    std::uint16_t col, std::uint16_t row,
                                    const CityGrid* grid, IRng& rng);
    // 0x43B130 at the head of the paper: every listed crime ages one week.
    void age_news_tips();
    std::vector<CourtCase>& court_cases_mutable() { return court_cases_; }
    void clear();

    // fileCrime port (0x4DB700, p4 spec §6): victim-suppression rules,
    // suspect heat (only Crime rows above 59 heat anyone — the
    // perpetrator and his +0x114 team, i.e. the persons whose
    // head_index1 names him), witness sweep with the stealth
    // shedding, cap 4.
    // `victim_index1` 0 = no victim entity. Returns the serial (0 =
    // suppressed). Murder (kind 26) of a police victim adds +2 to every
    // suspect's cop-killer counter (person +0xA0 low 5 bits, 04 §1.7).
    // NOTE (04 §11.4): filing never sets the wanted flag — wanted comes from
    // squeals, going-to-court, FBI thresholds, raids and op-arrests.
    std::uint32_t file_crime(int order_type, EntityStore& entities,
                             std::size_t perp_index, std::uint32_t victim_index1,
                             std::uint16_t col, std::uint16_t row,
                             const CityGrid* grid, IRng& rng);

    // THE weekly justice pass, in the original's order (02 §6 steps 25-26; SK01-ORDER):
    //   PoliceForce_Weekly 0x56D5E0: favor blend -> the squads' weeklies (0x7425E0) ->
    //   prisoner walk -> docket pass (dedupe / grace / court pipeline 0x723FC0) ->
    //   FBI_Weekly 0x4F4340: custody walk + docket pass -> raid planner 0x4F5AE0
    //   (op consumption, accountant flags, street wanted/arrest-on-sight) ->
    //   court-case sync 0x484CF0 + state machine 0x485030 + verdicts.
    // `gangs` supplies HQ positions, human flags, ledgers (accountant
    // evidence) and the retained attorney/accountant member slots.
    JusticeWeekly weekly_tick(EntityStore& entities,
                              std::vector<struct GangDef>* gangs, IRng& rng);

    // The FBI gang-suspicion engine 0x4F5860, once per gang 0..3 —
    // retail runs it after the four finance cores (0x65FA00 L483-489, i.e.
    // after the FBI weekly), so the World calls it after the justice weekly:
    // the op it arms is consumed by NEXT week's leader-raid step and the
    // pressure it writes feeds next week's investigation roll. `week` = the
    // finance pass's closed ledgers (+0x4F0 legal / +0x4F4 illegal);
    // `opponents` = the city+0x25BD AI-difficulty byte.
    void fbi_gang_suspicion_weekly(std::vector<struct GangDef>& gangs,
                                   const std::vector<struct GangLedger>& week,
                                   const EntityStore& entities, int opponents);

    // The number of live (pending/investigating/solved/court) crimes
    // charging `gang`.
    int open_crimes_against(int gang) const;

    // Custody insert (0x580360 / 0x40829C): solve open crimes naming this
    // suspect — including duplicates naming the same person (0x578A30
    // cross-match, 04 §11.6).
    // CONSTABLE-CUFF-SOLVE: no executor calls it any more. Retail's cuffs and
    // station banks solve nothing (0x746950 case 3, 0x583DC0 case 3); a police crime is
    // solved only by its investigation squad's weekly roll (police_investigation_weekly,
    // 0x7425E0). It stays as the fixtures' solve, and like both retail solves it refills
    // the crime's +0x28 window (0x724750).
    void mark_suspect_captured(std::uint32_t suspect_index1);
    // the half of the custody insert alone: the type-9 press record 0x438C80 on the
    // person's lowest-state crime, police docket (0x578A30) first, then the F.B.I.'s
    // (0x4F7FC0), deduped by person. Returns that crime's serial (0 = none names him). The
    // raid's tag-30 arm (0x585CB0 L452-L462) books it with no crime solved.
    std::uint32_t book_press_arrest(std::uint32_t suspect_index1);
    // ESCORT-CAPTIVE-FBI-LIST: the three pieces of the F.B.I. detail's weekly
    // delivery 0x580360 (L201-L286). police_docket_crime is 0x578A30 alone (thunk 0x40466A,
    // ecx = the police, city +0x29C): the police docket's crime naming the person, the lowest
    // state first, no state filter; its serial, 0 = none. add_case_suspect is 0x723A10 (thunk
    // 0x402815) on the crime with that serial: below 10 suspects the person is appended (no
    // duplicate check) and the crime's +0x40 takes his faction (+0x84 & 0x1F: his gang, or 15);
    // a serial no record holds any more adds nothing. book_press_record is 0x438C80 (thunk
    // 0x40486D) on a given crime, deduped by person like book_press_arrest.
    std::uint32_t police_docket_crime(std::uint32_t person_index1) const;
    // ESCORT-CUFF-SOLVE: 0x4F7FC0 (thunk 0x402DA6, ecx = the F.B.I., its docket
    // +0x138), the F.B.I. docket's twin of 0x578A30: the crime naming the person, the lowest
    // state first (strict <, so the first of that state in list order), no state filter; its
    // serial, 0 = none. The detail's station bank 0x583DC0 case 3 books its press record.
    std::uint32_t fbi_docket_crime(std::uint32_t person_index1) const;
    void add_case_suspect(std::uint32_t serial, std::uint32_t person_index1, int faction);
    void book_press_record(std::uint32_t person_index1, std::uint32_t serial);

    // 0x668AD0 (thunk 0x405CEA), run by a held man's release
    // callback (person +0x84 bit 7 set) once his gang has let him go. `man_index1` is
    // the released man, `faction` his +0x84 low five bits at the call (15 after the
    // hood callback 0x6F9300, his old gang after the accountant's 0x4C0A20 / lawyer's
    // 0x760170). It walks the police then the F.B.I. docket: the first event that
    // lists him loses him, and a state 1-4 event is split (a state-7 copy naming him,
    // with a guilty court record at the closing stage) while a state-5 event's court
    // record is closed guilty; suspects of his faction are made wanted. Returns the
    // employed suspects (index + 1, list order) of the event it ended on; the caller
    // releases each from his gang with bit 7 cleared.
    std::vector<std::uint32_t> held_man_released(std::uint32_t man_index1, int faction,
                                                 EntityStore& entities);

    // Investigation-former hook (04 §4.1 0x576B30): assign a detail to a
    // pending crime -> state 2 with the detail's interrogation skill and the
    // Crime.xtx investigation-week budget. Returns false if the crime is
    // not pending.
    bool assign_investigator(std::uint32_t serial, int skill);

    // CONSTABLE-CUFF-SOLVE: the crime's +0x28 byte as the ctor 0x722DF0 seeds it
    // and 0x724750 (thunk 0x401C8A) refills it: the Crime row's investigation column
    // (game + 5880 + 32 * kind + 0x0F). CrimeEvent::grace carries +0x28 in every state; 4
    // when no Crime table is installed (the World-less default file_crime already uses).
    int crime_window(int order_type) const;

    // CRIME-KIND-WEEKLY-SKIP: the crime weekly 0x723DA0's kind switch (+0x06; the
    // jumptable @0x723DC3-@0x723DEF). True for the kinds it hands 0x723FC0 (the case pipeline
    // and the +0x28 countdown): 0, 3-29, 31-37, 41 and 44-60. The others (1 guard business,
    // 2 own business, 30 wait, 38 employ police, 39 go straight, 40 run for office, 42 go back
    // to crime, 43 drop out, and anything above 60) return after the head: the decay step and
    // the 0x724770 prune.
    static bool crime_kind_weekly(int order_type);

    // Pending alert queue (drained by the World's response pass).
    std::vector<CrimeAlert>& alerts() { return alerts_; }

    // ---- corruption / favor channel (04 §9) --------------------------------
    // Police-chief bribe: lowers dept.favor[gang]; the weekly blend then
    // drags every crime's favor toward it, and juror/judge favor feeds the
    // verdict roll directly.
    void bribe_police_chief(int gang, int favor_delta);
    const std::array<std::int16_t, 4>& dept_favor() const { return dept_favor_; }
    std::array<std::int16_t, 4>& dept_favor_mutable() { return dept_favor_; }
    // Gang-AI court bribery (tasks 34/40, 03 §9): on the oldest live case
    // against `gang`, lower the judge's (bribe_judge) or the most hostile
    // juror's favor toward the gang — the exact verdict-roll swing. Returns
    // false when no live case / official offers a target (caller keeps its
    // money).
    bool bribe_court(int gang, EntityStore& entities, bool bribe_judge);
    // Stable official skill byte (64..191) derived from the entity id
    // (stand-in for the +0x70 skill of judge/attorney persons).
    static int official_skill(std::uint32_t entity_id);

    // The chiefs stand on their building cell (POI city+9200
    // police, +9206 F.B.I.), registered as its occupier by 0x56CE80 / 0x4F3EA0. A blast
    // over a person in the cell runs vt+0x90, which on a chief is `jmp [eax+30h]`
    // (0x57A250 / 0x4F89D0): the replace-and-retire 0x578B40 / 0x4F80D0, which books
    // press types 10 / 11. Index 0 police, 1 F.B.I.; col -1 = no post.
    struct ChiefPost {
        int col = -1, row = -1;
    };
    void set_chief_post(int which, int col, int row) {
        chief_posts_[static_cast<std::size_t>(which & 1)] = {col, row};
    }
    const ChiefPost& chief_post(int which) const {
        return chief_posts_[static_cast<std::size_t>(which & 1)];
    }
    // The strike on a cell of the post's block and building class (0x6FD910 forwards a
    // type-8 event to the block's other parts). Queued for World's tick boundary.
    void chief_struck(int which) { chief_hits_ |= 1u << (which & 1); }
    unsigned take_chief_hits() {
        const unsigned h = chief_hits_;
        chief_hits_ = 0;
        return h;
    }

    // ---- FBI department state (04 §1.2) ------------------------------------
    FbiState& fbi() { return fbi_; }
    const FbiState& fbi() const { return fbi_; }

    std::uint32_t next_serial() const { return next_serial_; }
    void set_next_serial(std::uint32_t s) { next_serial_ = s; }

    // GOCS v14 (save lane): the weekly digest's filed/witnessed counters
    // are WEEK-SCOPED state — a mid-week load restarting them at zero was
    // the last deterministic digest echo after the hostility window landed
    // in the save (QA4 A/B: "justice: filed 1" vs "filed 0").
    int filed_since_weekly() const { return filed_since_tick_; }
    int witnessed_since_weekly() const { return witnessed_since_tick_; }
    void set_filed_witnessed(int filed, int witnessed) {
        filed_since_tick_ = filed;
        witnessed_since_tick_ = witnessed;
    }

private:
    const data::CrimeTable* crimes_table_ = nullptr;
    const data::GameConstants* constants_ = nullptr;
    const CityGrid* grid_ = nullptr;   // Racket branch (set_grid)
    std::array<std::uint32_t, 4> commands_{};   // set_gang_commands (a copy: a moved World keeps it)
    std::vector<CrimeEvent> crimes_;
    std::vector<CourtCase> court_cases_;
    std::vector<NewsArrest> news_arrests_;   // (GOCS v55)
    std::vector<std::uint32_t> fbi_custody_;   // RAID-RECLASS stage 3 (GOCS v100)
    std::vector<CrimeAlert> alerts_;
    std::uint32_t next_serial_ = 1;
    // Digest inputs: filings between weekly ticks (consumed + reset
    // by weekly_tick into JusticeWeekly.filed/witnessed).
    int filed_since_tick_ = 0;
    int witnessed_since_tick_ = 0;
    std::array<std::int16_t, 4> dept_favor_{};      // police dept marker15
    std::array<ChiefPost, 2> chief_posts_{};
    unsigned chief_hits_ = 0;
    FbiState fbi_;                                  // ops + pressure

    CrimeEvent* find_by_serial(std::uint32_t serial);
    data::CrimeRow row_for(int order_type) const;
    // Weekly sub-passes (04 §4 / §6 / §8).
    void favor_blend();
    void prisoner_pass(EntityStore& entities, std::vector<GangDef>* gangs,
                       JusticeWeekly& out);
    // RAID-RECLASS stage 3: the F.B.I. weekly 0x4F4340's custody walk (+0xB0).
    void fbi_custody_walk(EntityStore& entities, std::vector<GangDef>* gangs,
                          JusticeWeekly& out);
    void docket_pass(EntityStore& entities, std::uint8_t owner,
                     JusticeWeekly& out, IRng& rng);
    // WANTED-REACH: 0x724DD0's arm for a crime deleted in state 3 (thunk 0x40381E,
    // both dockets' "Crime deleted"): its suspects' wanted bit 0x40 cleared.
    void release_dropped_suspects(const CrimeEvent& c, EntityStore& entities);
    // CONSTABLE-CUFF-SOLVE: the police investigation squad's weekly 0x7425E0, its
    // goal-33 arm (@0x742FE4-@0x74325F), over the police docket's Investigating crimes.
    void police_investigation_weekly(EntityStore& entities, JusticeWeekly& out, IRng& rng);
    // FBI-DETAIL-ROLL: the F.B.I. detail's weekly 0x580360, its crime arm (LABEL_154,
    // @0x580DC4-@0x581002), over the F.B.I. docket's Investigating crimes.
    void fbi_investigation_weekly(EntityStore& entities, JusticeWeekly& out, IRng& rng);
    void court_pipeline(CrimeEvent& c, EntityStore& entities, IRng& rng,
                        JusticeWeekly& out);
    void fbi_weekly_plan(EntityStore& entities, std::vector<GangDef>* gangs,
                         JusticeWeekly& out, IRng& rng);
    void court_case_sync(EntityStore& entities, std::vector<GangDef>* gangs,
                         JusticeWeekly& out, IRng& rng);
    int verdict_roll(CourtCase& cc, CrimeEvent& crime, EntityStore& entities,
                     std::vector<GangDef>* gangs, IRng& rng);
    void case_delete(CourtCase& cc, EntityStore& entities, JusticeWeekly& out);
    bool squeal_check(CrimeEvent& c, EntityStore& entities);
};

}  // namespace goc::core
