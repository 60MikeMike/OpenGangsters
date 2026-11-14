// Cart.xtx value pins and the pure picker 0x465330 /
// applier 0x465C20. The word vectors are the live retail ones from
// (the line is cited at
// each); the RNG values are chosen to land on the row the capture logged.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/rng/rng.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc::core;
namespace data = goc::data;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}
std::string data_dir() { return (fs::path(GOC_GAME_ROOT) / "Data").string(); }

struct ScriptedRng final : IRng {
    std::vector<std::uint32_t> vals;
    std::size_t pos = 0;
    explicit ScriptedRng(std::vector<std::uint32_t> v) : vals(std::move(v)) {}
    std::uint32_t next_u32() override {
        const std::uint32_t r = pos < vals.size() ? vals[pos] : 0u;
        ++pos;
        return r;
    }
    void seed(std::uint32_t) override {}
};

Entity fighter(std::uint8_t tag, int anim_set, std::uint8_t facing) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.anim_set = static_cast<std::uint8_t>(anim_set);
    e.facing = facing;
    e.fine_col = 105;
    e.fine_row = 94;
    e.sub_x = 48;
    e.sub_y = 48;
    e.skills_aux[1] = 255;   // Fists: class 32
    e.stealth = 0;           // defends at class 1
    return e;
}

struct Tables {
    std::optional<data::CartTable> cart;
    std::optional<data::HitDamageTables> hit;
    std::optional<data::ActionsTable> acts;
    BoutTables t;
    bool load() {
        if (!install_present()) return false;
        cart = data::CartTable::load(data_dir() + "/Cart.xtx");
        hit = data::HitDamageTables::load_from_dir(data_dir());
        acts = data::ActionsTable::load(
            (fs::path(GOC_GAME_ROOT) / "Graphics/Actions.xtx").string());
        if (!cart || !hit || !acts) return false;
        t.cart = &*cart;
        t.hit = &*hit;
        t.actions = &*acts;
        return true;
    }
};

}  // namespace

GOC_TEST(bout_cart_value_pins) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto cart = data::CartTable::load(data_dir() + "/Cart.xtx");
    EXPECT(cart.has_value());
    if (!cart) return;
    EXPECT_EQ(cart->size(), 16u);
    // Every section of every move is non-empty: retail divides by the count.
    for (std::size_t m = 0; m < cart->size(); ++m)
        for (const auto& sec : cart->type(m).sections) EXPECT(!sec.empty());
    // Type 0, sections in FILE order: nonHitBehind / hitBehind / nonHitFront /
    // hitFront; rows {result, trigger, missTurns, damage}.
    const auto& t0 = cart->type(0);
    EXPECT_EQ(t0.sections[0][0].result, 7u);
    EXPECT_EQ(t0.sections[0][0].damage, 0u);
    EXPECT_EQ(t0.sections[0][1].result, 1u);
    EXPECT_EQ(t0.sections[0][2].result, 2u);
    EXPECT_EQ(t0.sections[1][0].result, 1u);
    EXPECT_EQ(t0.sections[1][0].trigger_frame, 3u);
    EXPECT_EQ(t0.sections[1][0].miss_turns, 1u);
    EXPECT_EQ(t0.sections[1][0].damage, 1u);
    EXPECT_EQ(t0.sections[3][2].result, 5u);
    // Move 5 (the capture's most common): row 0 of hitFront triggers on frame 4
    // with missTurns (log L52); row 2 of nonHitFront triggers on 0, no missTurns
    // (log L38); row 3 of hitFront is the spinning fall (log L56).
    const auto& t5 = cart->type(5);
    EXPECT_EQ(t5.sections[3][0].trigger_frame, 4u);
    EXPECT_EQ(t5.sections[3][0].miss_turns & 1, 1);
    EXPECT_EQ(t5.sections[2][2].trigger_frame, 0u);
    EXPECT_EQ(t5.sections[2][2].miss_turns & 1, 0);
    EXPECT_EQ(t5.sections[3][3].result, 5u);
    EXPECT_EQ(t5.sections[2][1].result, 1u);   // log L42
}

GOC_TEST(bout_event_frame_table_is_6AC6D0) {
    EXPECT(bout_event_frame(0, 16, 4));   // the capture's "0:16:4"
    EXPECT(bout_event_frame(11, 15, 4));
    EXPECT(!bout_event_frame(0, 2, 4));
    EXPECT(bout_event_frame(0, 12, 4));   // kick
    EXPECT(bout_event_frame(0, 14, 8));   // coup
    EXPECT(!bout_event_frame(0, 14, 4));
    EXPECT(bout_event_frame(4, 7, 4));
    EXPECT(bout_event_frame(1, 7, 5));
    EXPECT(bout_event_frame(3, 7, 1));
    EXPECT(bout_event_frame(9, 7, 1));
    EXPECT(bout_event_frame(6, 7, 7));
    EXPECT(bout_event_frame(10, 7, 0));
    EXPECT(bout_event_frame(10, 7, 3));
    EXPECT(!bout_event_frame(10, 7, 1));
    EXPECT(bout_event_frame(7, 12, 4));   // "other" sets: kick and coup only
    EXPECT(!bout_event_frame(7, 15, 4));
}

// log L37-38: a miss. w3c28 -> w3c29, move 5, row 2, trigger 0, action 16.
GOC_TEST(bout_pick_matches_capture_miss) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity att = fighter(31, 0, 5), opp = fighter(31, 5, 1);
    att.skills_aux[1] = 0;   // class 1 v class 32: this roll misses
    opp.stealth = 255;
    BoutRecord rec, orec;
    rec.word = 0x3C28;
    orec.word = 0x3C28;
    // wobble, roll (100: misses), stance bit (1 -> stance 1 -> move 5), row 2.
    ScriptedRng rng({0, 99, 1, 2});
    EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rng.pos, 4u);
    EXPECT_EQ(rec.word, 0x3C29u);
    EXPECT_EQ(rec.move, 5);
    EXPECT_EQ(rec.cart_row, 2);
    EXPECT_EQ(rec.trigger, 0);
    EXPECT_EQ(att.action, 16);
    EXPECT_EQ(att.anim_id, 74);   // the capture's row59
    EXPECT_EQ(att.facing, 5);
    EXPECT_EQ(orec.word, 0x3C08u);   // his word took his live facing
}

// log L51-52: a hit clears front and takes hitFront. w3c29 -> w3f28, row 0.
GOC_TEST(bout_pick_matches_capture_hit) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity att = fighter(31, 0, 5), opp = fighter(31, 5, 1);
    BoutRecord rec, orec;
    rec.word = 0x3C29;
    orec.word = 0x3C09;
    ScriptedRng rng({39, 0, 1, 0});
    EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rng.pos, 4u);
    EXPECT_EQ(rec.word, 0x3F28u);
    EXPECT_EQ(rec.move, 5);
    EXPECT_EQ(rec.trigger, 4);
}

// The prediction swing draws first; a civilian defender adds the 0x155 class
// draw before it, and every draw stays in retail's order.
GOC_TEST(bout_pick_draw_order_with_civilian_defender) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity att = fighter(31, 0, 5), opp = fighter(16, 0, 1);
    BoutRecord rec, orec;
    rec.word = 0x3C28;
    orec.word = 0x3C08;
    // 0x155, 0x156, 0x157, 0x158 (stance 0), 0x15F (move), row.
    ScriptedRng rng({0, 0, 99, 0, 1, 0});
    EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rng.pos, 6u);
    EXPECT_EQ(rec.move, 2);   // stance 0: ((rng&1)!=0)+1
    EXPECT_EQ(att.action, 15);
}

// The early branch: even facing, opponent up. One draw, no swing, phase 0, and a
// 5 px walk left on top of the goal (0x407068 = the router 0x564060): he does not
// move inside the pick.
GOC_TEST(bout_pick_early_step_aside) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity att = fighter(31, 0, 2), opp = fighter(31, 0, 1);
    opp.fine_col = 106;
    BoutRecord rec, orec;
    rec.phase = 1;
    rec.word = 0x3C00;
    orec.word = 0x3C00;
    ScriptedRng rng({1});
    EXPECT(!bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rng.pos, 1u);
    EXPECT_EQ(rec.phase, 0);
    EXPECT_EQ(rec.word & bout_word::kFacingMask, 2u << 3);
    EXPECT_EQ(att.sub_x, 48);
    EXPECT_EQ(att.sub_y, 48);
    EXPECT_EQ(std::abs(rec.step_x) + std::abs(rec.step_y), 5);
    EXPECT(!rec.top_is_13());
}

GOC_TEST(bout_pick_kick_turns_the_body_not_the_word) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity att = fighter(31, 0, 2), opp = fighter(31, 0, 5);
    BoutRecord rec, orec;
    rec.word = 0x3C10;
    orec.word = 0xBC28;   // down, so the even facing skips the early branch
    // miss, 0x161 no coup test passes -> move 14; nonHitFront row.
    ScriptedRng rng({0, 99, 0, 0});
    EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rec.move, 14);
    EXPECT_EQ(att.action, 12);
    EXPECT_EQ(att.facing, 1);
    EXPECT_EQ(bout_word::facing(rec.word), 2);
}

GOC_TEST(bout_pick_coup_needs_pistol_stamina_one_and_a_hit) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    for (int anim_set : {0, 5, 0xB}) {
        Entity att = fighter(31, anim_set, 5), opp = fighter(31, 0, 1);
        att.skills_aux[4] = 255;
        att.weapon = 9;
        BoutRecord rec, orec;
        rec.word = 0x3C28;
        orec.word = 0x8000u | (1u << 10) | (1u << 3);   // down, stamina 1
        // hit, then stance 3's draw: set 0/0xB bit 1; set 5 %3 == 1.
        ScriptedRng rng({39, 0, 1, 0});
        EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
        EXPECT_EQ(rec.move, 15);
        EXPECT_EQ(att.action, 14);
        EXPECT(opp.alive);
    }
    // No pistol: the same draws give the kick (set 0).
    Entity att = fighter(31, 0, 5), opp = fighter(31, 0, 1);
    BoutRecord rec, orec;
    rec.word = 0x3C28;
    orec.word = 0x8000u | (1u << 10) | (1u << 3);
    ScriptedRng rng({39, 0, 1, 0});
    EXPECT(bout_pick(tb.t, att, opp, rec, orec, rng));
    EXPECT_EQ(rec.move, 14);
}

// log L41-42: miss, front, result 1. Word unchanged, action 32.
GOC_TEST(bout_apply_matches_capture_res1) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity d = fighter(31, 5, 1);
    d.action = 2;
    BoutRecord rec, arec;
    rec.word = 0x3C09;
    rec.move = 5;
    arec.word = 0x3C29;
    ScriptedRng rng({1});
    bout_apply(tb.t, d, rec, &arec, rng);
    EXPECT_EQ(rng.pos, 1u);
    EXPECT_EQ(rec.word, 0x3C09u);
    EXPECT_EQ(rec.move, 1);
    EXPECT_EQ(rec.cart_row, 1);
    EXPECT_EQ(d.action, 32);
    EXPECT_EQ(d.frame, 0);
}

// log L55-56: hit, res5, the spinning fall. w3f08 -> wbb21, stamina 15 -> 14,
// the word's facing (1+4)&6 = 4, the entity's untouched, the attacker asked to
// sidestep. The stamina draw is spent and no death happens.
GOC_TEST(bout_apply_matches_capture_spinning_fall) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity d = fighter(31, 5, 1);
    BoutRecord rec, arec;
    rec.word = 0x3F08;
    rec.move = 5;
    arec.word = 0x3F28;
    ScriptedRng rng({3, 0});
    bout_apply(tb.t, d, rec, &arec, rng);
    EXPECT_EQ(rng.pos, 2u);
    EXPECT_EQ(rec.word, 0xBB21u);
    EXPECT_EQ(rec.move, 5);
    EXPECT_EQ(d.action, 23);
    EXPECT_EQ(d.facing, 1);
    EXPECT((arec.word & bout_word::kSidestep) != 0);
    EXPECT(d.alive);
}

// log L75-76: hit, res1, stamina 15 -> 14, no sidestep. w3f38 -> w3b39.
GOC_TEST(bout_apply_matches_capture_hit_res1) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity d = fighter(28, 4, 7);
    BoutRecord rec, arec;
    rec.word = 0x3F38;
    rec.move = 5;
    arec.word = 0x3F18;
    ScriptedRng rng({0, 0});
    bout_apply(tb.t, d, rec, &arec, rng);
    EXPECT_EQ(rec.word, 0x3B39u);
    EXPECT_EQ(d.action, 32);
    EXPECT_EQ(arec.word & bout_word::kSidestep, 0u);
}

// log L49: res 7 keeps the action and frame.
GOC_TEST(bout_apply_result7_keeps_the_animation) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity d = fighter(31, 0, 5);
    d.action = 16;
    d.frame = 6;
    BoutRecord rec, arec;
    rec.word = 0x3C29;
    rec.move = 3;
    arec.word = 0x3C09;
    ScriptedRng rng({0});
    bout_apply(tb.t, d, rec, &arec, rng);
    EXPECT_EQ(rec.move, 7);
    EXPECT_EQ(d.action, 16);
    EXPECT_EQ(d.frame, 6);
}

// No result reaches a death: stamina runs to 0 and the defender stays alive.
GOC_TEST(bout_apply_never_kills) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    for (std::uint8_t move = 0; move < 16; ++move)
        for (std::uint32_t r = 0; r < 12; ++r) {
            Entity d = fighter(31, 0, 1);
            BoutRecord rec, arec;
            rec.word = 0x0208 | (1u << 10);   // hit, stamina 1
            rec.move = move;
            arec.word = 0x3C28;
            ScriptedRng rng({r, 200});
            bout_apply(tb.t, d, rec, &arec, rng);
            EXPECT(d.alive);
            EXPECT(bout_word::stamina(rec.word) <= 1);
        }
}

// The guard: no attacker record, no draw and no change.
GOC_TEST(bout_apply_without_attacker_goal_draws_nothing) {
    Tables tb;
    if (!tb.load()) { std::printf("  (skipped: no install)\n"); return; }
    Entity d = fighter(31, 0, 1);
    BoutRecord rec;
    rec.word = 0x3F08;
    rec.move = 5;
    ScriptedRng rng({});
    bout_apply(tb.t, d, rec, nullptr, rng);
    EXPECT_EQ(rng.pos, 0u);
    EXPECT_EQ(rec.word, 0x3F08u);
}

