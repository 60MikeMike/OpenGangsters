// pins: the InputRouter's one binding table, the explicit
// modal stack (the old Esc ladder's order) and the PickMode variant.
#include <variant>
#include <vector>

#include "game/input_router.h"
#include "game/modal_stack.h"
#include "game/pick_mode.h"
#include "test_framework.h"

using goc::game::Action;
using goc::game::ActionFrame;
using goc::game::kCtxAny;
using goc::game::kCtxBook;
using goc::game::kCtxBookPage;
using goc::game::kCtxStreet;
using goc::game::ModalCancel;
using goc::game::ModalFlags;
using goc::game::ModalLayer;
using goc::game::ModalStack;
using goc::platform::InputFrame;
using goc::platform::Key;

// F1 means two things (retail DIK 0x3B): arm mode 0 on the street and the
// Lieutenants section in the book — the context picks, at query time.
GOC_TEST(input_router_f1_is_street_arm_and_book_section) {
    InputFrame in;
    in.keys = {Key::F1};
    const ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::ArmMode0, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::ArmMode0, kCtxBookPage), 0);
    EXPECT_EQ(af.count(Action::BookLieutenants, kCtxBookPage), 1);
    EXPECT_EQ(af.count(Action::BookLieutenants, kCtxStreet), 0);
}

// (retail-exact): F5-F8 = the street reader on categories 0-3
// (0x709380 -> 0x482770) AND the Organizer's 704-707 sections (0x593080);
// Ctrl+L / Ctrl+S = the Organizer's 418 / 419. No quick save/load action.
GOC_TEST(input_router_retail_f5_f8_and_ctrl_chords) {
    InputFrame in;
    in.keys = {Key::F5, Key::F6, Key::F7, Key::F8};
    const ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::ReaderCat0, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::ReaderCat3, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::ReaderCat0, kCtxBookPage), 0);
    EXPECT_EQ(af.count(Action::BookNewspaper, kCtxBookPage), 1);
    EXPECT_EQ(af.count(Action::BookNewspaper, kCtxStreet), 0);
    EXPECT_EQ(af.count(Action::BookGraphs, kCtxBookPage), 1);
    EXPECT_EQ(af.count(Action::BookOptions, kCtxBookPage), 1);
    InputFrame ch;
    ch.keys = {Key::CtrlL, Key::CtrlS};
    const ActionFrame a2 = ActionFrame::route(ch);
    EXPECT_EQ(a2.count(Action::BookLoadChord, kCtxBookPage), 1);
    EXPECT_EQ(a2.count(Action::BookSaveChord, kCtxBookPage), 1);
    EXPECT_EQ(a2.count(Action::BookSaveChord, kCtxStreet), 0);
    // Ctrl+Q = widget 420 in the Organizer (the no-confirm quit
    // to the menu); the platform still raises Esc for the street overlay.
    InputFrame cq;
    cq.keys = {Key::CtrlQ};
    const ActionFrame a3 = ActionFrame::route(cq);
    EXPECT_EQ(a3.count(Action::BookQuitChord, kCtxBookPage), 1);
    EXPECT_EQ(a3.count(Action::BookQuitChord, kCtxStreet), 0);
    // On the street the chord raises the quit dialog (0x709380 L405).
    EXPECT_EQ(a3.count(Action::StreetQuitChord, kCtxStreet), 1);
    EXPECT_EQ(a3.count(Action::StreetQuitChord, kCtxBookPage), 0);
}

// (retail-exact): P pauses, street only (0x709380 DIK 0x19); Space
// is only the book map's level key — no pause in any context.
GOC_TEST(input_router_pause_p_street_only) {
    InputFrame in;
    in.space = true;
    in.text = "pP";
    ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::PauseToggle, kCtxStreet), 2);
    EXPECT_EQ(af.count(Action::PauseToggle, kCtxBook), 0);
    EXPECT(af.fired(Action::BookMapLevel, kCtxBookPage));
    InputFrame sp;
    sp.space = true;
    EXPECT(!ActionFrame::route(sp).fired(Action::PauseToggle));
    // On the street Space swaps Street <-> Rooftop (0x709380
    // L366-394 / 0x754E30 L184-207); the book page keeps its level key.
    EXPECT(ActionFrame::route(sp).fired(Action::ViewSwap, kCtxStreet));
    EXPECT(!ActionFrame::route(sp).fired(Action::ViewSwap, kCtxBookPage));
}

// The clock speed keys are exactly retail's ] . [ , (0x74E2C0); the recode
// +/- pair and the other modern letters are unbound.
GOC_TEST(input_router_speed_sum) {
    InputFrame in;
    in.text = "].[,,";
    const ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::SpeedUp, kCtxStreet) -
                  af.count(Action::SpeedDown, kCtxStreet),
              -1);
    InputFrame modern;   // (v/V stay the book's Vehicles key, 0x593080)
    modern.text = "+-=vVfFtTnNmM";
    // The frame is held in a named object. A range-for over
    // route(modern).events() bound the loop to a member of a temporary that is
    // destroyed before the body runs (C++20 extends only the range expression's
    // own temporary, not one a member call returns into; P2718 is C++23):
    // stack-use-after-scope under /fsanitize=address.
    const ActionFrame mf = ActionFrame::route(modern);
    for (const auto& e : mf.events())
        EXPECT(!(e.ctx & kCtxStreet));
}

// Source order is preserved: bools, then named keys (press order), then
// typed text (char order) — the order the old per-stream loops walked.
GOC_TEST(input_router_event_order) {
    InputFrame in;
    in.escape = true;
    in.keys = {Key::F7, Key::F2};
    in.text = "3c";
    const ActionFrame af = ActionFrame::route(in);
    std::vector<Action> book;
    for (const auto& e : af.events())
        if (e.ctx & kCtxBookPage) book.push_back(e.action);
    EXPECT((book == std::vector<Action>{Action::Cancel,
                                        Action::BookCityMaps,
                                        Action::BookAccountant,
                                        Action::RosterSlot3,
                                        Action::BookClipboard}));
    // Numpad-5 aborts a glide but is not a Cancel; Esc is not a glide
    // abort (retail 0x707EB0 reads numpad-5 only).
    InputFrame esc;
    esc.escape = true;
    EXPECT(!ActionFrame::route(esc).fired(Action::GlideAbort));
    InputFrame np;
    np.keys = {Key::NumPad5};
    const ActionFrame a2 = ActionFrame::route(np);
    EXPECT(a2.fired(Action::GlideAbort));
    EXPECT(!a2.fired(Action::Cancel));
    // Every binding names a real action.
    for (const auto& b : goc::game::bindings())
        EXPECT(b.action < Action::Count && b.ctx != 0);
}

// The modal stack's top = the first true branch of the old Esc ladder.
GOC_TEST(modal_stack_esc_ladder_order) {
    ModalFlags f;
    EXPECT(ModalStack::build(f).top() == ModalLayer::Session);
    f.book_open = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::Book);
    f.book_targeting = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::BookTargeting);
    f.book_saveload = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::BookSubPage);
    f.book_saveload = false;
    f.book_news = true;
    f.book_news_auto = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::BookAutoPaper);
    f.book_confirm = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::BookConfirm);
    // The reader only counts on the street.
    f.reader_open = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::BookConfirm);
    EXPECT(!ModalStack::build(f).contains(ModalLayer::Reader));
    f.week_end = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::WeekEnd);
    f.pick_armed = true;
    EXPECT(ModalStack::build(f).top() == ModalLayer::PickMode);
    ModalFlags s;
    s.reader_open = true;
    const ModalStack rs = ModalStack::build(s);
    EXPECT(rs.top() == ModalLayer::Reader && rs.size() == 2 &&
           rs.at(0) == ModalLayer::Session);
}

// (pressed in the running original): Esc never leaves the game.
// The session layer takes the app's verb (a deselect, or the Hall of Fame after a
// finished game), the reader stays open, and a book layer answering false does nothing.
GOC_TEST(modal_stack_esc_never_leaves_the_game_ui23) {
    int pick = 0, reader = 0, street = 0, session = 0, book = 0;
    ModalCancel mc;
    mc.pick_mode = [&] { ++pick; };
    mc.reader = [&] { ++reader; };
    mc.street = [&] { ++street; };
    mc.session = [&] { ++session; };
    mc.book = [&](ModalLayer) { ++book; return false; };
    ModalStack::dispatch_cancel(ModalLayer::Reader, mc);
    EXPECT_EQ(reader, 0);   // stays open
    EXPECT_EQ(street, 1);
    EXPECT_EQ(session, 0);
    ModalStack::dispatch_cancel(ModalLayer::PickMode, mc);
    EXPECT_EQ(pick, 1);     // disarm + deselect, in one press
    EXPECT_EQ(street, 2);
    ModalStack::dispatch_cancel(ModalLayer::WeekEnd, mc);
    EXPECT_EQ(street, 2);   // nothing at all
    EXPECT_EQ(session, 0);
    ModalStack::dispatch_cancel(ModalLayer::Book, mc);
    EXPECT_EQ(book, 1);
    EXPECT_EQ(session, 0);  // a refused book layer no longer falls through
    ModalStack::dispatch_cancel(ModalLayer::Session, mc);
    EXPECT_EQ(session, 1);
}

// PickMode: the arms are one variant (mutually exclusive by construction).
GOC_TEST(pick_mode_variant_queries) {
    using namespace goc::game;
    PickMode p;
    EXPECT(armed_mode_of(p) == -1 && !pick_armed(p) && !gliding(p));
    p = PickArmed{2};
    EXPECT(armed_mode_of(p) == 2 && pick_armed(p) && !rotate_armed(p));
    p = PickRotate{};
    EXPECT(armed_mode_of(p) == -1 && pick_armed(p) && rotate_armed(p));
    PickGlide g;
    g.tx = 100;
    g.pending_flip = true;
    p = g;
    EXPECT(gliding(p) && !pick_armed(p) && armed_mode_of(p) == -1);
    EXPECT(std::get<PickGlide>(p).tx == 100);
}

// (2.12): the LMB+RMB chord is one held-state action, live in
// every context (0x62D850 checks only the two held flags + the speed byte).
GOC_TEST(input_router_lmb_rmb_chord_speed_slam) {
    InputFrame in;
    in.lmb_down = true;
    EXPECT(!ActionFrame::route(in).fired(Action::SpeedSlam));
    in.rmb_down = true;
    const ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::SpeedSlam, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::SpeedSlam, kCtxBook), 1);
    in.lmb_down = false;
    EXPECT(!ActionFrame::route(in).fired(Action::SpeedSlam));
}

// The pad rows bind to the SAME actions as their keyboard twins, in
// the twins' contexts; no pad input = no pad events (inert).
GOC_TEST(input_router_pad_buttons_fire_the_key_actions) {
    using goc::platform::PadButton;
    InputFrame none;
    EXPECT(ActionFrame::route(none).events().empty());
    InputFrame in;
    in.pad = {PadButton::East, PadButton::Start, PadButton::RightShoulder,
              PadButton::North};
    const ActionFrame af = ActionFrame::route(in);
    EXPECT_EQ(af.count(Action::Cancel), 1);
    EXPECT_EQ(af.count(Action::Confirm), 1);
    EXPECT_EQ(af.count(Action::SpeedUp, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::SpeedUp, kCtxBookPage), 0);
    EXPECT_EQ(af.count(Action::ViewSwap, kCtxStreet), 1);
    EXPECT_EQ(af.count(Action::BookMapLevel, kCtxBookPage), 1);
    // Same table: the keyboard Esc and the pad East are the one action.
    InputFrame kb;
    kb.escape = true;
    kb.pad = {PadButton::East};
    EXPECT_EQ(ActionFrame::route(kb).count(Action::Cancel), 2);
    // The positional buttons never reach the table (virtual cursor).
    InputFrame pos;
    pos.pad = {PadButton::South, PadButton::West, PadButton::DpadUp};
    EXPECT(ActionFrame::route(pos).events().empty());
}
