#include "game/input_router.h"

#include <array>

namespace goc::game {
namespace {

using platform::Key;

constexpr std::uint8_t F(Flag f) { return static_cast<std::uint8_t>(f); }
constexpr std::uint8_t K(Key k) { return static_cast<std::uint8_t>(k); }
constexpr std::uint8_t C(char c) { return static_cast<std::uint8_t>(c); }
constexpr std::uint8_t P(platform::PadButton b) {
    return static_cast<std::uint8_t>(b);
}

constexpr Binding flag(Flag f, Action a, std::uint8_t ctx) {
    return {SourceKind::Flag, F(f), a, ctx};
}
constexpr Binding key(Key k, Action a, std::uint8_t ctx) {
    return {SourceKind::Key, K(k), a, ctx};
}
constexpr Binding chr(char c, Action a, std::uint8_t ctx) {
    return {SourceKind::Char, C(c), a, ctx};
}
constexpr Binding pad(platform::PadButton b, Action a, std::uint8_t ctx) {
    return {SourceKind::Pad, P(b), a, ctx};
}
using platform::PadButton;

// The one keymap. Each row's context is the gate the old inline consumer
// applied (app.cpp's PLAYING input block; the comments there carry the
// retail anchors per key). (2026-11-04, retail-exact): only keys
// the retail handlers read stay — street StreetView_UpdateStripAndKeys
// 0x709380 / 0x754E30, the organizer 0x593080, the clock 0x74E2C0, the
// glide 0x707EB0. Gone: Space pause, +/- speed, V cut-away, F rotate (the
// strip's widget 108 is retail's path), T territory (strip layer 0x800),
// N reader, Esc glide abort (retail: numpad-5 only), M music.
constexpr std::array kTable = {
    // Modal / dialog keys (ungated: the modal stack decides what they mean).
    flag(Flag::Escape, Action::Cancel, kCtxAny),
    key(Key::NumPad5, Action::GlideAbort, kCtxAny),
    flag(Flag::Enter, Action::Confirm, kCtxAny),
    // QA-only book toggle (no key; the --qa-script `key tab`).
    flag(Flag::QaBook, Action::BookToggle, kCtxAny),
    // Clock / session.
    chr('p', Action::PauseToggle, kCtxStreet),
    chr('P', Action::PauseToggle, kCtxStreet),
    chr(']', Action::SpeedUp, kCtxStreet),
    chr('.', Action::SpeedUp, kCtxStreet),
    chr('[', Action::SpeedDown, kCtxStreet),
    chr(',', Action::SpeedDown, kCtxStreet),
    // (2.12): the main tick 0x62D850 slams the clock to 1X
    // while LMB AND RMB are held at speed >= 5 - no book/window gate.
    flag(Flag::ChordLR, Action::SpeedSlam, kCtxAny),
    // Street view.
    chr('b', Action::ViewToggle, kCtxStreet),
    chr('B', Action::ViewToggle, kCtxStreet),
    flag(Flag::RightPress, Action::Disarm, kCtxStreet),
    key(Key::F1, Action::ArmMode0, kCtxStreet),
    key(Key::F2, Action::ArmMode1, kCtxStreet),
    key(Key::F3, Action::ArmMode2, kCtxStreet),
    key(Key::F4, Action::ArmMode3, kCtxStreet),
    key(Key::End, Action::StopSelection, kCtxStreet),
    // Retail F5-F8 on the street = the telegram reader on
    // categories 0-3 (0x709380 -> Inbox_OpenReaderOnCategory 0x482770; the
    // consumer reads InputFrame::ctrl for the 0x482960 centre variant).
    key(Key::F5, Action::ReaderCat0, kCtxStreet),
    key(Key::F6, Action::ReaderCat1, kCtxStreet),
    key(Key::F7, Action::ReaderCat2, kCtxStreet),
    key(Key::F8, Action::ReaderCat3, kCtxStreet),
    chr('r', Action::RestartSame, kCtxStreet),
    chr('R', Action::RestartSame, kCtxStreet),
    chr('g', Action::RestartNew, kCtxStreet),
    chr('G', Action::RestartNew, kCtxStreet),
    // Space swaps Street <-> Rooftop (byte_8FCC49, sc 0x39).
    flag(Flag::Space, Action::ViewSwap, kCtxStreet),
    // Insert = 102 (byte_8FCCE2); on the City Plan Home / PgUp arm
    // the rooftop / street footprint (byte_8FCCD7 / byte_8FCCD9).
    key(Key::Insert, Action::CityPlanKey, kCtxStreet),
    key(Key::Home, Action::FootprintRooftopKey, kCtxStreet),
    key(Key::PageUp, Action::FootprintStreetKey, kCtxStreet),
    // The management book (spread with no sub-page / confirm up).
    key(Key::F1, Action::BookLieutenants, kCtxBookPage),
    key(Key::F2, Action::BookAccountant, kCtxBookPage),
    key(Key::F3, Action::BookLawyer, kCtxBookPage),
    key(Key::F4, Action::BookDiplomacy, kCtxBookPage),
    key(Key::F5, Action::BookNewspaper, kCtxBookPage),   // 704
    key(Key::F6, Action::BookGraphs, kCtxBookPage),
    key(Key::F7, Action::BookCityMaps, kCtxBookPage),
    key(Key::F8, Action::BookOptions, kCtxBookPage),
    key(Key::CtrlL, Action::BookLoadChord, kCtxBookPage),   // 418
    key(Key::CtrlS, Action::BookSaveChord, kCtxBookPage),   // 419
    key(Key::CtrlQ, Action::BookQuitChord, kCtxBookPage),   // 420
    key(Key::CtrlQ, Action::StreetQuitChord, kCtxStreet),
    flag(Flag::Space, Action::BookMapLevel, kCtxBookPage),
    key(Key::PageUp, Action::BookPrevPage, kCtxBookPage),
    key(Key::PageDown, Action::BookNextPage, kCtxBookPage),
    key(Key::Up, Action::BookListUp, kCtxBookPage),
    key(Key::Down, Action::BookListDown, kCtxBookPage),
    chr('c', Action::BookClipboard, kCtxBookPage),
    chr('C', Action::BookClipboard, kCtxBookPage),
    chr('h', Action::BookHoods, kCtxBookPage),
    chr('H', Action::BookHoods, kCtxBookPage),
    // V is 740 (byte_8FCC3F, DIK 0x2F) and W 741 (byte_8FCC21,
    // DIK 0x11) in 0x593080 - the vehicles and the weapons bookmark.
    chr('v', Action::BookVehicles, kCtxBookPage),
    chr('V', Action::BookVehicles, kCtxBookPage),
    chr('w', Action::BookArmoury, kCtxBookPage),
    chr('W', Action::BookArmoury, kCtxBookPage),
    chr('1', Action::RosterSlot1, kCtxBookPage),
    chr('2', Action::RosterSlot2, kCtxBookPage),
    chr('3', Action::RosterSlot3, kCtxBookPage),
    chr('4', Action::RosterSlot4, kCtxBookPage),
    chr('5', Action::RosterSlot5, kCtxBookPage),
    chr('6', Action::RosterSlot6, kCtxBookPage),
    chr('7', Action::RosterSlot7, kCtxBookPage),
    chr('8', Action::RosterSlot8, kCtxBookPage),
    // The street's 1-8 (byte_8FCC12..19, 0x709380 L148-L163).
    chr('1', Action::TeamKey1, kCtxStreet),
    chr('2', Action::TeamKey2, kCtxStreet),
    chr('3', Action::TeamKey3, kCtxStreet),
    chr('4', Action::TeamKey4, kCtxStreet),
    chr('5', Action::TeamKey5, kCtxStreet),
    chr('6', Action::TeamKey6, kCtxStreet),
    chr('7', Action::TeamKey7, kCtxStreet),
    chr('8', Action::TeamKey8, kCtxStreet),
    // The gamepad (a recode extension — retail read no pad). Each
    // button fires its keyboard twin's action in the twin's context; the
    // positional buttons (South/West = the virtual cursor's clicks) and the
    // sticks / d-pad / triggers never reach the table (platform folds them
    // into the mouse + pan + zoom fields).
    pad(PadButton::East, Action::Cancel, kCtxAny),             // Esc
    pad(PadButton::Start, Action::Confirm, kCtxAny),           // Return
    pad(PadButton::Back, Action::PauseToggle, kCtxStreet),     // P
    pad(PadButton::LeftShoulder, Action::SpeedDown, kCtxStreet),   // [
    pad(PadButton::RightShoulder, Action::SpeedUp, kCtxStreet),    // ]
    pad(PadButton::North, Action::ViewSwap, kCtxStreet),       // Space
    pad(PadButton::North, Action::BookMapLevel, kCtxBookPage), // Space
    pad(PadButton::LeftStick, Action::StopSelection, kCtxStreet),  // End
    pad(PadButton::RightStick, Action::GlideAbort, kCtxAny),   // numpad-5
};

void emit(std::vector<ActionEvent>& out, SourceKind kind, std::uint8_t code) {
    for (const Binding& b : kTable)
        if (b.kind == kind && b.code == code)
            out.push_back({b.action, b.ctx, false});
}

}  // namespace

std::span<const Binding> bindings() { return kTable; }

ActionFrame ActionFrame::route(const platform::InputFrame& in) {
    ActionFrame af;
    auto& ev = af.events_;
    const auto flag_on = [&](bool on, Flag f) {
        if (on) emit(ev, SourceKind::Flag, F(f));
    };
    flag_on(in.escape, Flag::Escape);
    flag_on(in.enter, Flag::Enter);
    flag_on(in.qa_book_toggle, Flag::QaBook);
    flag_on(in.space, Flag::Space);
    flag_on(in.right_clicked, Flag::RightPress);
    flag_on(in.lmb_down && in.rmb_down, Flag::ChordLR);
    for (Key k : in.keys) emit(ev, SourceKind::Key, K(k));
    for (char c : in.text) emit(ev, SourceKind::Char, C(c));
    for (PadButton b : in.pad) emit(ev, SourceKind::Pad, P(b));
    return af;
}

void eat_dialog_input(platform::InputFrame& in) {
    in.clicked = false;
    in.right_clicked = false;
    in.escape = false;
    in.enter = false;
    in.qa_book_toggle = false;
    in.space = false;
    in.text.clear();
    in.keys.clear();
    in.pad.clear();
    in.pan_x = 0.0f;
    in.pan_y = 0.0f;
    in.zoom_mul = 1.0f;
    in.lmb_down = false;
    in.rmb_down = false;
    in.mouse_x = -1.0f;
    in.mouse_y = -1.0f;
}

void eat_glide_input(platform::InputFrame& in) {
    in.clicked = false;
    in.right_clicked = false;
    in.escape = false;
    in.qa_book_toggle = false;
    in.space = false;
    in.text.clear();
    in.keys.clear();
    in.pad.clear();
    in.pan_x = 0.0f;
    in.pan_y = 0.0f;
    in.zoom_mul = 1.0f;
}

int ActionFrame::count(Action a, std::uint8_t ctx) const {
    int n = 0;
    for (const ActionEvent& e : events_)
        if (e.action == a && !e.consumed && (e.ctx & ctx) != 0) ++n;
    return n;
}

void ActionFrame::consume(Action a) {
    for (ActionEvent& e : events_)
        if (e.action == a) e.consumed = true;
}

}  // namespace goc::game
