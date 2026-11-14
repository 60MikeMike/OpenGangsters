// Hall of Fame data layer (C-section).
//
// Data\Hall Of Fame.dat = 11 records x 104 bytes, kept sorted by score
// (reader 0x646ED0, defaults writer 0x646FA0, scorer 0x667DA0):
//   +0  i32 score          +4  i32 territory (blocks)
//   +8  i32 manpower       +12 i32 wealth ($)
//   +16 i32 kills          +20 char[14] first name
//   +34 char[14] LAST name +48 char[14] NICKNAME   ( CAUTION)
//   +64 u8 gender flags    +65 u8 ethnic group     +72 u8 occupation
//   +76 u32 face bits (|0x8000 forced)             +80 u32 person id/seed
//   +96 u32 career id (cmd+2084 — the dedupe key)
//   +100 u32 default-entry flag (1 = seeded from DefaultHST.xtx)
//
// Missing/reset files regenerate from Data\DefaultHST.xtx (0x646FA0): a
// #-comment tokenizer reading count + 11 x {first,last,nick, 5 ints
// SCORE TERRITORY MANPOWER MONEY KILLS, 7 ints Gender EthnicGroup Head
// Hair Eyes Nose Mouth}; records pack occupation 30, id = index,
// default = 1, face bits | 0x8000.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::game {

struct HofRecord {
    std::int32_t score = 0;
    std::int32_t territory = 0;
    std::int32_t manpower = 0;
    std::int32_t wealth = 0;
    std::int32_t kills = 0;
    std::string first, last, nick;       // char[14] fields (13 + NUL)
    std::uint8_t gender = 0;             // +64 (bit7 set on live records)
    std::uint8_t ethnic = 0;             // +65
    std::uint8_t occupation = 30;        // +72 (30 = gang leader)
    std::uint32_t face_bits = 0;         // +76 (head/hair/eyes/nose/mouth)
    std::uint32_t seed = 0;              // +80 person id/seed (retail: the
                                         //   gang command's entity id +64)
    std::uint32_t career = 0;            // +96 career id (retail cmd+2084,
                                         //   the dedupe key; 0 = unset —
                                         //   the dedupe then keys on +80)
    bool is_default = false;             // +100
};

constexpr std::size_t kHofRecords = 11;
constexpr std::size_t kHofRecordSize = 104;

// Parse Hall Of Fame.dat bytes (>= 11x104). Short buffers yield fewer rows.
std::vector<HofRecord> hof_parse(const std::vector<std::uint8_t>& raw);

// Serialize exactly 11 records to the 1144-byte file image (missing tail
// records pad as zeroed non-default rows).
std::vector<std::uint8_t> hof_serialize(const std::vector<HofRecord>& rows);

// Parse the DECODED DefaultHST.xtx text (xtx_decode output) into the 11
// default records — HallOfFame_resetFromDefaults 0x646FA0. nullopt when the
// text doesn't carry a count + full entries.
std::optional<std::vector<HofRecord>> hof_defaults_from_hst(
    const std::string& text);

// Score points (0x667DA0): each metric adds the index of the first
// strictly-greater entry in its ascending 21-value table (20 when the
// metric tops the table). Tables read from the pristine exe .data
// image.
// W19-3: the caller feeds the retail
// composites — blocks + gang+1236, members + gang+1240, wealth +
// gang+1244, crime = gang+1248 + the lifetime +1264/+1268 income
// accumulators (128).
int hof_score_points(std::int64_t territory, std::int64_t manpower,
                     std::int64_t wealth, std::int64_t crime);

// W19-3 end bonus (the "difficulty/victory modifiers" of coverage_09 —
// its "difficulty (map+5840)" label is a mislabel: byte 5840 IS the
// outcome code city+0x16D0). For outcome > 1 the scorer reads the
// evaluator's humBonus cmd+1252 (20 for the type-win/eliminate outcomes,
// 10 become-mayor, 1 go-straight; 0 on a loss) and applies
// `if (v25) { if (v25 > 1) += v25; } else if (!type) -= 5` — so a
// go-straight win (bonus 1) adds NOTHING and only a type-0 loss
// docks 5; the sum clamps 0..100 at the caller. outcome_code = the Outcome
// enum byte; victory_type = the scenario's win-type blob (0 open /
// 1 territory / 2 money / 3 power).
int hof_outcome_bonus(int outcome_code, int victory_type);

// The live metric triple + the composites 0x667DA0 scores (the
// / app wiring). v58 = 0x6DEAE0 the claimed-block count,
// v59 = 0x6D8B80 the manpower count, v60 = 0x6DD2A0 the total-wealth rating
// (NOT the treasury); the score adds each to its gang+1236 / +1240
// / +1244 weekly high-water base, crime = +1248 + +1264 + +1268, kills =
// +1232.
struct HofLiveMetrics {
    std::int64_t blocks = 0, members = 0, wealth = 0;   // RAW live metrics
    std::int64_t base_blocks = 0, base_members = 0, base_wealth = 0;
    std::int64_t crime = 0;
    std::int32_t kills = 0;
};

// The scored half of the record 0x667DA0 writes (the caller owns the
// identity fields): +0 the score over the composites + the outcome bonus
// (hof_outcome_bonus), clamped 0..100; +4/+8/+12 the RAW v58 / v59 / v60
// (each clamped to int32); +16 kills; +80 the gang command's person id
// (cmd+64 - the record's portrait seed); +96 the career id (cmd+2084 - the
// hof_insert dedupe key).
void hof_fill_scored(HofRecord& nr, const HofLiveMetrics& m, int bonus,
                     std::uint32_t person_id, std::uint32_t career);

// Same-person dedupe + sorted insert, 0x667DA0 L147-239: first a
// slot must QUALIFY — a row the score beats-or-ties that is not this
// career's own; none -> nothing is written and an older row of the career
// stands. Then the career's old row (key: +96 career id, or the +80 seed
// while the career is unset; default rows never match) is removed and the
// new row inserts above the first row it beats (ties: above), cap 11.
// Returns the insertion slot (the retail dword_80CB94 red-highlight index)
// or -1 when nothing was written.
int hof_insert(std::vector<HofRecord>& rows, const HofRecord& nr);

// The outcome sub-code city+0x16D1 the weekly rollover sets once
// an outcome has latched (0x65FA00 @0x660794): 2 when the local player's HoF
// slot +0x16D4 is 0..2, 3 when it is 3+, and 0 (the session-build value,
// the main menu) when the player never ranked (-1). The shell opens menu
// page = the sub-code (0x72AC00 -> 0x634B20: 2 = Hall Of Fame1, 3 = Hall Of
// Fame2). The tutorial's 6 and the quit paths' 1 / 6 (0x7045F0) are set
// elsewhere.
inline int outcome_menu_subcode(int hof_rank) {
    if (hof_rank < 0) return 0;
    return hof_rank <= 2 ? 2 : 3;
}

}  // namespace goc::game
