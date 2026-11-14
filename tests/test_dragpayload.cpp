// Drag-and-drop person management — the state machine pins.
// The engine (game/ui/drag_payload.h) is pure logic: the mouse-manager drag
// latch (0x765550 @0x765704), the one-payload slot + one-frame drop window
// (0x62F830/0x62DCF1), the staged WageQuote(31) promote quote (0x460870)
// and the two verb gates (lieutCount<8 roster tabs, team members<9 band).
#include "game/ui/drag_payload.h"

#include "core/entity/entity.h"
#include "test_framework.h"

namespace ui = goc::game::ui;
using goc::core::Entity;
using goc::core::EntityKind;

namespace {

Entity person(int gang, std::uint8_t tag, std::uint32_t leader1 = 0,
              bool alive = true) {
    Entity e;
    e.kind = EntityKind::Person;
    e.gang = gang;
    e.raw_tag = tag;
    e.crew_leader_index1 = leader1;
    e.alive = alive;
    return e;
}

}  // namespace

// Latch semantics (0x765704): ON requires LMB held AND displacement from
// the press pixel (any distance, no threshold); OFF on release or on the
// return to the exact press pixel; re-arms when displaced again.
GOC_TEST(dragpayload_latch_arms_on_held_movement) {
    ui::DragLatch l;
    l.step(false, 100, 100);
    EXPECT(!l.latched());
    l.step(true, 100, 100);          // press — no movement yet
    EXPECT(!l.latched());
    EXPECT_EQ(l.press_x(), 100.0f);
    l.step(true, 101, 100);          // 1 px = armed (no threshold)
    EXPECT(l.latched());
    l.step(true, 100, 100);          // back to the exact press pixel: OFF
    EXPECT(!l.latched());
    l.step(true, 140, 120);          // displaced again: re-armed
    EXPECT(l.latched());
    l.step(false, 140, 120);         // release: off + the release edge
    EXPECT(!l.latched());
    EXPECT(l.released());
    l.step(false, 140, 120);         // the edge is one frame wide
    EXPECT(!l.released());
}

// A fresh press re-anchors the press pixel (the latch state machine is
// per-hold, like the retail pump that stamps the press point on the down
// transition).
GOC_TEST(dragpayload_latch_reanchors_per_press) {
    ui::DragLatch l;
    l.step(true, 50, 50);
    l.step(true, 60, 50);
    EXPECT(l.latched());
    l.step(false, 60, 50);
    EXPECT(l.released());
    l.step(true, 60, 50);            // second hold anchors at 60,50
    EXPECT(!l.latched());            // no movement since THIS press
    l.step(true, 50, 50);            // old anchor is not this anchor
    EXPECT(l.latched());
}

// The one-frame drop window: the payload survives the release frame for
// its consumers and dies with the frame-driver cancel while LMB is up
// (0x62DCF1 — the app clears on !lmb_down after consumption).
GOC_TEST(dragpayload_one_frame_window_shape) {
    ui::DragLatch l;
    ui::DragPayload p;
    l.step(true, 10, 10);
    l.step(true, 30, 10);
    EXPECT(l.latched());
    // Registrar gate (0x5ED7A0): latch on + no active payload.
    if (l.latched() && !p.active()) {
        p.code = ui::kDragMember;
        p.person = 7;
    }
    EXPECT(p.active());
    l.step(false, 200, 200);         // release over a zone
    EXPECT(l.released());
    EXPECT(p.active());              // consumers see code+payload THIS frame
    EXPECT_EQ(p.code, ui::kDragMember);
    EXPECT_EQ(p.person, static_cast<std::size_t>(7));
    p.clear();                       // the frame-driver cancel
    EXPECT(!p.active());
    EXPECT_EQ(p.code, ui::kDragNone);
    EXPECT_EQ(p.person, SIZE_MAX);
    EXPECT_EQ(p.pool_row, -1);
}

// Registrar gate: an active payload blocks re-registration (one shared
// slot) — the retail !DragPayload_IsActive() arm.
GOC_TEST(dragpayload_single_slot_gate) {
    ui::DragPayload p;
    p.code = ui::kDragPoolHood;
    p.person = 3;
    bool registered_second = false;
    if (!p.active()) {   // second registrar sees the slot taken
        p.code = ui::kDragHireRow;
        registered_second = true;
    }
    EXPECT(!registered_second);
    EXPECT_EQ(p.code, ui::kDragPoolHood);
}

// Staged WageQuote(31) (0x460870 port note in the header): quote = wage +
// the $50 lieutenant class premium; retained (wage-0) members price like a
// bottom-band hire + premium; the +20 waiver folds a near-quote to the
// current wage (no dialog).
GOC_TEST(dragpayload_promote_wage_quote) {
    EXPECT_EQ(ui::promote_wage_quote(40), 90);    // wage-earner: +$50
    EXPECT_EQ(ui::promote_wage_quote(24), 74);
    EXPECT_EQ(ui::promote_wage_quote(0), 74);     // retained: 24 + 50
    // The waiver branch (quote <= wage + 20 -> current wage) is
    // structurally present per the retail shape; with the +50 premium it
    // never folds — pin that the premium beats the waiver everywhere.
    for (int w = 0; w <= 999; w += 37)
        EXPECT(ui::promote_wage_quote(w) > w);
}

// (wave-15): the card PAY editor step — a click RAISES the shown wage
// by $5, never resets it. Authored members carry wage 0 and the
// card displays the $40 flat: the step must start from that effective
// base (the audit's boss $40 -> $5 DEAD row), ceiling 999, floor $5.
GOC_TEST(dragpayload_pay_step) {
    EXPECT_EQ(ui::pay_step(40, true), 45);     // the audit repro: $40 + $5
    EXPECT_EQ(ui::pay_step(0, true), 45);      // authored 0 shows $40
    EXPECT_EQ(ui::pay_step(45, true), 50);
    EXPECT_EQ(ui::pay_step(999, true), 999);   // ceiling
    EXPECT_EQ(ui::pay_step(998, true), 999);
    EXPECT_EQ(ui::pay_step(40, false), 35);
    EXPECT_EQ(ui::pay_step(0, false), 35);     // placeholder base down too
    EXPECT_EQ(ui::pay_step(8, false), 5);      // floor: never back to 0
    EXPECT_EQ(ui::pay_step(5, false), 5);
    // Round-trip stability: up then down lands where it started (>= 10).
    for (int w = 10; w <= 990; w += 35)
        EXPECT_EQ(ui::pay_step(ui::pay_step(w, true), false), w);
}

// lieutCount gate (book+312 model): tag-28 crew leaders of the gang only —
// the tag-31 boss holds no lieutenant slot, dead/foreign members don't
// count. The tab verbs refuse at 8.
GOC_TEST(dragpayload_lieutenant_count_gate) {
    std::vector<Entity> all;
    all.push_back(person(0, 31));            // boss: NOT a lieutenant slot
    all.push_back(person(0, 29));            // hood
    all.push_back(person(1, 28));            // rival lieutenant: no
    all.push_back(person(0, 28, 0, false));  // dead lieutenant: no
    EXPECT_EQ(ui::lieutenant_count(all, 0), 0);
    for (int i = 0; i < 8; ++i) all.push_back(person(0, 28));
    EXPECT_EQ(ui::lieutenant_count(all, 0), 8);
    EXPECT(!(ui::lieutenant_count(all, 0) < 8));   // the 9th refuses
}

// Team-band gate (rec[8] < 9): live members referencing the leader.
GOC_TEST(dragpayload_team_size_gate) {
    std::vector<Entity> all;
    all.push_back(person(0, 28));            // leader at index 0
    EXPECT_EQ(ui::team_size(all, 0), 0);
    for (int i = 0; i < 9; ++i) all.push_back(person(0, 29, 1));
    EXPECT_EQ(ui::team_size(all, 0), 9);
    EXPECT(!(ui::team_size(all, 0) < 9));    // the 10th member refuses
    all[3].alive = false;                    // a death frees a slot
    EXPECT_EQ(ui::team_size(all, 0), 8);
    EXPECT(ui::team_size(all, 0) < 9);
}
