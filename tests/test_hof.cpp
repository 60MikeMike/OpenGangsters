// Hall of Fame data layer (game/hof): record parse/serialize round-trip,
// DefaultHST.xtx regen against the REAL install file (name/field order per
// +34 = LAST, +48 = NICK), and the 0x667DA0 threshold tables.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "data/xtx/xtx.h"
#include "game/hof.h"
#include "test_framework.h"

namespace {
std::vector<std::uint8_t> read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}
}  // namespace

GOC_TEST(hof_roundtrip_and_field_order) {
    std::vector<goc::game::HofRecord> rows(goc::game::kHofRecords);
    rows[0].score = 80;
    rows[0].territory = 400;
    rows[0].manpower = 60;
    rows[0].wealth = 650000;
    rows[0].kills = 37;
    rows[0].first = "Alphonse";
    rows[0].last = "Capone";
    rows[0].nick = "Scarface";
    rows[0].occupation = 30;
    rows[0].face_bits = 0x8000u | 6;
    rows[0].is_default = true;
    const auto img = goc::game::hof_serialize(rows);
    EXPECT_EQ(img.size(), goc::game::kHofRecords * goc::game::kHofRecordSize);
    // Byte-layout spot checks: +34 carries the LAST name, +48 the NICK.
    EXPECT(std::memcmp(img.data() + 20, "Alphonse", 8) == 0);
    EXPECT(std::memcmp(img.data() + 34, "Capone", 6) == 0);
    EXPECT(std::memcmp(img.data() + 48, "Scarface", 8) == 0);
    const auto back = goc::game::hof_parse(img);
    EXPECT_EQ(back.size(), goc::game::kHofRecords);
    EXPECT_EQ(back[0].score, 80);
    EXPECT_EQ(back[0].wealth, 650000);
    EXPECT_EQ(back[0].kills, 37);
    EXPECT_EQ(back[0].first, "Alphonse");
    EXPECT_EQ(back[0].last, "Capone");
    EXPECT_EQ(back[0].nick, "Scarface");
    EXPECT(back[0].is_default);
    EXPECT(!back[1].is_default);
}

GOC_TEST(hof_defaults_regen_from_install_hst) {
    const std::string p =
        std::string(GOC_GAME_ROOT) + "/Data/DefaultHST.xtx";
    const auto raw = read_file(p);
    if (raw.empty()) {
        std::printf("  (DefaultHST.xtx not found - skipping)\n");
        return;
    }
    const auto dec = goc::data::xtx_decode(raw);
    const auto rows = goc::game::hof_defaults_from_hst(
        std::string(dec.begin(), dec.end()));
    EXPECT(rows.has_value());
    if (!rows) return;
    EXPECT_EQ(rows->size(), goc::game::kHofRecords);
    // Record 0 = Alphonse "Scarface" Capone (the C3 regression check).
    EXPECT_EQ((*rows)[0].first, "Alphonse");
    EXPECT_EQ((*rows)[0].last, "Capone");
    EXPECT_EQ((*rows)[0].nick, "Scarface");
    EXPECT_EQ((*rows)[0].score, 80);
    EXPECT_EQ((*rows)[0].wealth, 650000);
    EXPECT_EQ((*rows)[0].kills, 37);   // 5th int = KILLS (C14 resolution)
    EXPECT((*rows)[0].is_default);
    EXPECT((*rows)[0].face_bits & 0x8000u);
    // Record 10 = Joe "The Boss" Masseria (the row the old 10-cap hid).
    EXPECT_EQ((*rows)[10].first, "Joe");
    // Every default record must serialize + parse back identically.
    const auto img = goc::game::hof_serialize(*rows);
    const auto back = goc::game::hof_parse(img);
    for (std::size_t i = 0; i < back.size(); ++i) {
        EXPECT_EQ(back[i].score, (*rows)[i].score);
        EXPECT_EQ(back[i].first, (*rows)[i].first);
        EXPECT_EQ(back[i].nick, (*rows)[i].nick);
    }
}

GOC_TEST(hof_score_points_tables) {
    using goc::game::hof_score_points;
    // Below every table -> 0 points.
    EXPECT_EQ(hof_score_points(0, 0, 0, 0), 0);
    // First-entry thresholds: blocks 10 / men 10 / $10000 / crime 2000
    // each yield exactly 1 point at the boundary (entry <= value counts).
    EXPECT_EQ(hof_score_points(10, 0, 0, 0), 1);
    EXPECT_EQ(hof_score_points(0, 10, 0, 0), 1);
    EXPECT_EQ(hof_score_points(0, 0, 10000, 0), 1);
    EXPECT_EQ(hof_score_points(0, 0, 0, 2000), 1);
    // Topping every table caps each metric at 20 -> 80 total; the 0x667DA0
    // clamp keeps the sum inside 0..100.
    EXPECT_EQ(hof_score_points(10000000, 1000000, 100000000, 1000000), 80);
    // Mid-table: $200,000 clears the first 6 wealth entries only.
    EXPECT_EQ(hof_score_points(0, 0, 200000, 0), 6);
    // The shipped wealth table's [15] = 121000 misprint is kept byte-exact:
    // $1.1M clears entries 0..14 AND the misprinted [15] -> 16 points
    // (a correctly-authored 1210000 would stop at 15).
    EXPECT_EQ(hof_score_points(0, 0, 1100000, 0), 16);
}

GOC_TEST(hof_outcome_bonus_modifiers) {
    using goc::game::hof_outcome_bonus;
    // W19-3: the evaluator's humBonus (cmd+1252) —
    // 20 for every win except become-mayor (10) and go-straight (1).
    // Re-pin: 0x667DA0 adds the bonus only when it is > 1 (and docks
    // 5 only when it is 0), so go-straight's 1 scores NOTHING (was +1).
    EXPECT_EQ(hof_outcome_bonus(2, 0), 20);   // eliminate competition
    EXPECT_EQ(hof_outcome_bonus(3, 0), 10);   // become mayor
    EXPECT_EQ(hof_outcome_bonus(4, 0), 0);    // go straight: 1 is not > 1
    EXPECT_EQ(hof_outcome_bonus(5, 2), 20);   // win money
    EXPECT_EQ(hof_outcome_bonus(6, 1), 20);   // win territory
    EXPECT_EQ(hof_outcome_bonus(7, 3), 20);   // win power
    // §4 L130-142: losing a TYPE-0 open game docks 5; typed losses carry
    // no modifier; a running/aborted game scores flat.
    for (int lose = 8; lose <= 15; ++lose) {
        EXPECT_EQ(hof_outcome_bonus(lose, 0), -5);
        EXPECT_EQ(hof_outcome_bonus(lose, 1), 0);
        EXPECT_EQ(hof_outcome_bonus(lose, 2), 0);
        EXPECT_EQ(hof_outcome_bonus(lose, 3), 0);
    }
    EXPECT_EQ(hof_outcome_bonus(0, 0), 0);
    EXPECT_EQ(hof_outcome_bonus(1, 0), 0);
}

GOC_TEST(hof_insert_same_person_dedupe) {
    using goc::game::HofRecord;
    using goc::game::hof_insert;
    // An 11-row default table (authored ids 0..10, descending scores).
    std::vector<HofRecord> rows(goc::game::kHofRecords);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i].score = 80 - static_cast<int>(i) * 5;
        rows[i].seed = static_cast<std::uint32_t>(i);
        rows[i].is_default = true;
        rows[i].first = "Default";
    }
    // Week 1: the career (stamp 0x1234) scores 42 -> lands mid-table.
    HofRecord me;
    me.score = 42;
    me.seed = 0x1234;
    me.first = "Player";
    const int s1 = hof_insert(rows, me);
    EXPECT_EQ(s1, 8);   // above the 40 (ties insert above)
    EXPECT_EQ(rows.size(), goc::game::kHofRecords);
    // Week 2: the SAME career re-scores 55 — the old row dedupes away,
    // one row per career (0x667DA0 L147-239), table still 11 deep. The
    // walk stops AT the default 55 row (ties insert above it) -> slot 5.
    me.score = 55;
    const int s2 = hof_insert(rows, me);
    EXPECT_EQ(s2, 5);
    int mine = 0;
    for (const auto& r : rows)
        if (!r.is_default && r.seed == 0x1234) ++mine;
    EXPECT_EQ(mine, 1);
    EXPECT_EQ(rows.size(), goc::game::kHofRecords);
    // A DIFFERENT career (new stamp) inserts its own row — no dedupe.
    HofRecord other;
    other.score = 50;
    other.seed = 0x9999;
    other.first = "Rival";
    EXPECT_EQ(hof_insert(rows, other), 7);
    int players = 0;
    for (const auto& r : rows)
        if (!r.is_default) ++players;
    EXPECT_EQ(players, 2);
    // Default rows never dedupe against a live stamp that matches their
    // authored index id.
    HofRecord clash;
    clash.score = 60;
    clash.seed = 3;   // collides with default id 3
    const int s3 = hof_insert(rows, clash);
    EXPECT(s3 >= 0);
    int defaults = 0;
    for (const auto& r : rows)
        if (r.is_default) ++defaults;
    EXPECT_EQ(defaults, goc::game::kHofRecords - 3);   // trimmed by cap only
    // A score below the whole table refuses (slot -1, table unchanged).
    HofRecord low;
    low.score = -1;
    low.seed = 0x7777;
    EXPECT_EQ(hof_insert(rows, low), -1);
    EXPECT_EQ(rows.size(), goc::game::kHofRecords);
}

// 0x667DA0 first needs a QUALIFYING slot — a row the new score
// beats or ties that is not the career's own — before it removes the
// career's old row; with none, nothing is written and the old row STANDS
// (the old port erased it first and then lost it). The dedupe key is the
// +96 career id (cmd+2084), the +80 seed standing in while it is unset;
// +96 round-trips through the file image.
GOC_TEST(hof_insert_qualifies_before_removing_flow9) {
    using goc::game::HofRecord;
    using goc::game::hof_insert;
    std::vector<HofRecord> rows(goc::game::kHofRecords);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i].score = 80 - static_cast<int>(i) * 5;   // 80..30
        rows[i].seed = static_cast<std::uint32_t>(i);
        rows[i].is_default = true;
    }
    HofRecord me;
    me.score = 72;
    me.seed = 0x5150;      // person id
    me.career = 0xBEEF;    // the dedupe key
    EXPECT_EQ(hof_insert(rows, me), 2);   // above the default 70
    // The career re-scores 10: no other row is <= 10 -> nothing written,
    // the 72 stands.
    me.score = 10;
    EXPECT_EQ(hof_insert(rows, me), -1);
    int mine = 0, mine_score = -1;
    for (const auto& r : rows)
        if (!r.is_default && r.career == 0xBEEF) {
            ++mine;
            mine_score = r.score;
        }
    EXPECT_EQ(mine, 1);
    EXPECT_EQ(mine_score, 72);
    // A qualifying re-score REPLACES the old row (latest per career), keyed
    // on +96 even with a different +80 seed.
    me.score = 40;
    me.seed = 0x6000;
    EXPECT(hof_insert(rows, me) >= 0);
    mine = 0;
    for (const auto& r : rows)
        if (!r.is_default && r.career == 0xBEEF) {
            ++mine;
            mine_score = r.score;
        }
    EXPECT_EQ(mine, 1);
    EXPECT_EQ(mine_score, 40);
    // +96 rides the 104-byte record.
    const auto back = goc::game::hof_parse(goc::game::hof_serialize(rows));
    bool found = false;
    for (const auto& r : back)
        if (r.career == 0xBEEF && r.seed == 0x6000) found = true;
    EXPECT(found);
}

// (app wiring, 3.19): the scored half of
// the 0x667DA0 record - the score over metric + high-water base composites
// + the outcome bonus, but the RAW v58 / v59 / v60 stored at +4/+8/+12, the
// command's person id at +80 and the career id at +96.
GOC_TEST(app1a_hof_record_raw_metrics_career_and_person_id) {
    goc::game::HofLiveMetrics m;
    m.blocks = 12;
    m.members = 9;
    m.wealth = 150000;
    m.base_blocks = 30;
    m.base_members = 20;
    m.base_wealth = 50000;
    m.crime = 40000;
    m.kills = 7;
    goc::game::HofRecord nr;
    goc::game::hof_fill_scored(nr, m, 10, 4242u, 0xBEEFu);
    EXPECT_EQ(nr.territory, 12);        // RAW, not 12 + 30
    EXPECT_EQ(nr.manpower, 9);          // RAW, not 9 + 20
    EXPECT_EQ(nr.wealth, 150000);       // RAW rating, not + 50000
    EXPECT_EQ(nr.kills, 7);
    const int pts = goc::game::hof_score_points(42, 29, 200000, 40000);
    EXPECT_EQ(nr.score, std::min(100, pts + 10));
    EXPECT_EQ(nr.seed, 4242u);          // +80 the command's person id
    EXPECT_EQ(nr.career, 0xBEEFu);      // +96 the dedupe key
    // a loss docks the score, floored at 0
    goc::game::HofLiveMetrics zero;
    goc::game::hof_fill_scored(nr, zero, -5, 0u, 1u);
    EXPECT(nr.score >= 0 && nr.score <= 100);
    EXPECT_EQ(nr.score, std::max(0, goc::game::hof_score_points(0, 0, 0, 0) - 5));
    // the int32 record fields clamp a huge rating
    zero.wealth = 5000000000LL;
    goc::game::hof_fill_scored(nr, zero, 0, 0u, 1u);
    EXPECT_EQ(nr.wealth, INT32_MAX);
    // the same career replaces its own row (the +96 key)
    std::vector<goc::game::HofRecord> rows(11);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i].score = 0;
        rows[i].is_default = true;
    }
    goc::game::HofRecord a, b;
    goc::game::hof_fill_scored(a, m, 0, 1u, 77u);
    goc::game::hof_fill_scored(b, m, 20, 2u, 77u);   // same career, later
    EXPECT(goc::game::hof_insert(rows, a) >= 0);
    EXPECT(goc::game::hof_insert(rows, b) >= 0);
    int mine = 0;
    for (const auto& r : rows)
        if (!r.is_default && r.career == 77u) ++mine;
    EXPECT_EQ(mine, 1);
}
// (0x65FA00 @0x660794, menu pages 0x634B20 cases 2/3): the
// latched outcome's shell page by the session's HoF slot.
GOC_TEST(regrade49_outcome_subcode_by_hof_rank) {
    using goc::game::outcome_menu_subcode;
    EXPECT_EQ(outcome_menu_subcode(-1), 0);   // never ranked: main menu
    EXPECT_EQ(outcome_menu_subcode(0), 2);    // Hall Of Fame1
    EXPECT_EQ(outcome_menu_subcode(2), 2);
    EXPECT_EQ(outcome_menu_subcode(3), 3);    // Hall Of Fame2
    EXPECT_EQ(outcome_menu_subcode(10), 3);
}
