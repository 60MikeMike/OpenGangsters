#pragma once
// The InputRouter: ONE binding table maps the platform's
// per-frame input (platform::InputFrame — the key bools, the named Key
// events, the typed text, the right-button press) onto game ACTIONS. The
// street view and the management book consume actions, never raw keys, so a
// rebinding / a gamepad backend only adds rows to kBindings.
//
// Context: a binding carries the input contexts it is live in (Street = the
// open city, Book = the management book open, BookPage = the book with no
// sub-page / pending confirm). The CONSUMER evaluates the context at its own
// point in the frame (`count(action, ctx)`), exactly where the old inline
// gate sat — so a (QA) book toggle that opens the book earlier in the same
// frame still hands that frame's F1 to the book, as before. The same source may carry
// several bindings (F1 = arm mode 0 on the street AND the Lieutenants
// section in the book — retail's DIK 0x3B means both).
//
// Order: events keep the platform's source order — the key bools in a fixed
// order, then the named keys in press order, then the typed text in char
// order, then the pad presses so a consumer that walks `events()` sees the order the old
// `for (k : in.keys)` / `for (kc : in.text)` loops saw.
//
// Not routed (stay raw on InputFrame, recorded reduction): positional mouse
// input (clicks, cursor, drags, wheel/pan deltas — they carry coordinates
// the hit-tests own), the text-capture streams (the cheat matcher walks the
// raw typed sequence, 0x62D850), and the window chrome keys handled before
// the fade input-eat (Alt+Enter, F12, M — they stay live in every state).
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "platform/sdl/sdl_platform.h"

namespace goc::game {

enum class Action : std::uint8_t {
    Cancel,           // Esc — closes the top of the modal stack
    GlideAbort,       // numpad-5 (retail DIK 0x4C, 0x707EB0)
    Confirm,          // Return — the type-14 dialog's first option
    BookToggle,       // QA-only book toggle (retail has no key)
    PauseToggle,      // P (retail DIK 0x19 -> 0x46AF90, street only)
    ViewToggle,       // B (retail DIK 0x30 "lower buildings", street only)
    SpeedUp,          // ] .   (0x74E2C0)
    SpeedDown,        // [ ,
    SpeedSlam,        // LMB+RMB held (0x62D850 -> 0x74E470)
    Disarm,           // right-button press on the street
    ArmMode0,         // F1-F4: the armed-order modes
    ArmMode1,
    ArmMode2,
    ArmMode3,
    StopSelection,    // End: mode 4 (0x70D680)
    ReaderCat0,       // F5-F8 on the street: the reader on category 0-3
    ReaderCat1,       //   (0x482770; Ctrl held = centre on its newest
    ReaderCat2,       // message, 0x482960)
    ReaderCat3,
    RestartSame,      // R on the outcome overlay (0x7045F0)
    RestartNew,       // G on the outcome overlay (0x7047D0)
    ViewSwap,         // Space on the street / Rooftop (0x709380 L366-394 /
                      //   0x754E30 L184-207): swap the full-screen view
    CityPlanKey,      // Insert on the street / Rooftop: id 102
    FootprintRooftopKey,   // Home on the City Plan (0x4EC770 L57-62)
    FootprintStreetKey,    // PgUp on the City Plan (0x4EC770 L63-68)
    // The book's Organizer keys.
    BookLieutenants,  // F1
    BookAccountant,   // F2
    BookLawyer,       // F3
    BookDiplomacy,    // F4
    BookNewspaper,    // F5 (704; no longer ceded to a quick slot)
    BookGraphs,       // F6
    BookCityMaps,     // F7
    BookOptions,      // F8
    BookLoadChord,    // Ctrl+L (418: the save & load spread)
    BookSaveChord,    // Ctrl+S (419)
    BookQuitChord,    // Ctrl+Q (420: quit to the menu, no confirm)
    StreetQuitChord,  // Ctrl+Q (0x709380 L405 -> 0x738EB0, the dialog)
    BookClipboard,    // C
    BookPrevPage,     // PgUp: Clipboard rows
    BookNextPage,     // PgDn
    BookListUp,       // Up: Clipboard row selection
    BookListDown,     // Down
    BookHoods,        // H
    BookArmoury,      // W (741, the weapons bookmark)
    BookVehicles,     // V (740, the vehicles bookmark)
    BookMapLevel,     // Space on a map page (City Plan <-> Rooftop)
    RosterSlot1,      // 1-8: roster-row selection
    RosterSlot2,
    RosterSlot3,
    RosterSlot4,
    RosterSlot5,
    RosterSlot6,
    RosterSlot7,
    RosterSlot8,
    TeamKey1,         // 1-8 on the street (0x709380 L148-L358, DIK 2..9):
    TeamKey2,         //   step through lieutenant n and his team, centre
    TeamKey3,         // on the man and show his label
    TeamKey4,
    TeamKey5,
    TeamKey6,
    TeamKey7,
    TeamKey8,
    Count
};

// Input contexts (bit mask).
enum Ctx : std::uint8_t {
    kCtxStreet = 1u << 0,    // !book open
    kCtxBook = 1u << 1,      // book open (any sub-state)
    kCtxBookPage = 1u << 2,  // book open, no sub-page / confirm
    kCtxAny = kCtxStreet | kCtxBook | kCtxBookPage,
};

// One input source.
enum class SourceKind : std::uint8_t {
    Flag,   // a key bool on InputFrame (see Flag)
    Key,    // a named platform::Key event
    Char,   // a typed character (exact byte)
    Pad,    // a gamepad button press (platform::PadButton)
};
enum class Flag : std::uint8_t {
    Escape, Enter, QaBook, Space,
    RightPress,
    ChordLR,    // both mouse buttons held (dword_7B3B70 && dword_7B3B74)
};

struct Binding {
    SourceKind kind;
    std::uint8_t code;   // Flag / platform::Key / char
    Action action;
    std::uint8_t ctx;    // Ctx mask the binding is live in
};

// THE table (input_router.cpp): keyboard + mouse, and the gamepad
// rows (each pad button binds to the action its keyboard twin fires).
std::span<const Binding> bindings();

struct ActionEvent {
    Action action;
    std::uint8_t ctx;   // the binding's context mask
    bool consumed = false;
};

class ActionFrame {
public:
    // Events fired by `in` through the binding table, in source order.
    static ActionFrame route(const platform::InputFrame& in);

    // Unconsumed events of `a` live in context `ctx`.
    int count(Action a, std::uint8_t ctx = kCtxAny) const;
    bool fired(Action a, std::uint8_t ctx = kCtxAny) const {
        return count(a, ctx) > 0;
    }
    // Mark every event of `a` consumed (a consumer that owns the press —
    // e.g. the book map's Space — so later consumers no longer see it).
    void consume(Action a);
    const std::vector<ActionEvent>& events() const { return events_; }
    void clear() { events_.clear(); }

private:
    std::vector<ActionEvent> events_;
};

// The two input-modal windows of the PLAYING frame eat the frame
// here, so a new input source is eaten by both (the pad was missed:
// East said No to the quit dialog and then ran the Esc ladder underneath).
// The quit dialog's grab (0x4A5800) holds every source, the pointer included;
// the rotate glide (dword_7B3B7C) keeps the pointer and Return.
void eat_dialog_input(platform::InputFrame& in);
void eat_glide_input(platform::InputFrame& in);

}  // namespace goc::game
