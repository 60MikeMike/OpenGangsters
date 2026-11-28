// The retail Clipboard, the rolodex-style target picker
// (panel byte +11444; draw 0x473150, input 0x50E940 / 0x50E330, hit test
// 0x5903D0, open / close 0x50ED00, table +5088 = 0x7A7BF0 / 0x7AC8E0). It lies
// over the lower left page on the gang, accountant and lawyer pages: tray
// People / Buildings, category column, sub-list column, eleven rows, scroll
// arrows, a close control. It opens from the spine plate (widget 230, tooltip
// 114) and the C key (0x593080). Armed, an order's mask (0x5BC170 tables)
// narrows what it offers; a person row stages the order's target (0x5B85F0), a
// building row only highlights and centres the map (0x50F050).
//
// Reductions, each named at its site in the .cpp:
//   * The FBI Head and an organisation's Mayor are named records, not entities
//     (World::OfficialPerson). Their rows read and bribe as retail's; an armed
//     street verb can't stage them, because an order's target is an entity. An
//     elected Mayor's row is his person.
//   * "Bribed" is known only for police (Entity::payroll_flags), so mode 3 and
//     the row ticks show the payroll alone.
//   * Won't Pay Protection and the Squealers have no store: empty.
//   * The building class is the Economics Type plus the cell dispatch, because
//     the retail vt+64 was not traced per class.
//   * The verb whitelist (0x50BD30) is the recode's stage gate on the row.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "game/ui/book/book_page.h"

namespace goc::game::ui::book {

inline constexpr int kClipOpenId = 230;     // the spine plate (rec +2074)
inline constexpr int kClipCloseId = 173, kClipUpId = 174, kClipDownId = 175;
inline constexpr int kClipRowId0 = 176;     // 176..186
inline constexpr int kClipCatId0 = 792, kClipSubId0 = 802;
inline constexpr int kClipTrayId0 = 0x2506; // retail 736 / 737 (the job card
                                            // keeps those two recode ids)
inline constexpr int kClipBackId = 0x2508;  // the plate eats its clicks
inline constexpr int kClipSearchId = 0x2509;   // the search box (rec +502)
inline constexpr int kClipRows = 11;
// ClipRow::official for an embedded person (the Lawyer's Bribe card's pick).
inline constexpr int kClipOfficialMayor = 0, kClipOfficialFbiHead = 4;

// Retail's list indices (panel+9804 + 4i), mode 0, 2, 3.
inline constexpr int kClipListCount = 60;
// First list index of each mode-0 category, and how many sub-lists it has.
inline constexpr std::array<int, 8> kClipCatFirst{0, 7, 10, 11, 18, 22, 23, 27};
inline constexpr std::array<int, 8> kClipCatSubs{7, 3, 1, 7, 4, 1, 4, 3};

// The 16 mask bytes +11660..: b0 = tray (1 people, 2 buildings, 4 mode 2,
// 8 mode 3), b1-b8 person categories, b9-b15 building categories.
using ClipMask = std::array<std::uint8_t, 16>;
// 0x5BC170 by retail UI verb id; 0 (or an unknown id) = 0x50B660's open mask.
ClipMask clipboard_verb_mask(int ui_id, int own_colour);
// U9.3: Recruit's mask by the card's class (0x5BB160 picks +12917 hood, +12933
// accountant, +12949 lawyer; 0x5BC170 L249-L292).
ClipMask clipboard_recruit_mask(int cls, int own_colour);
// The retail UI id of the armed OrderKind (verb_picker.h); 0 = none.
int clipboard_ui_id(int order_kind);

// One retail list (0x4FE990's fill rules on the recode's entities).
std::vector<ClipRow> clipboard_people(const BookContext& bx, int list);
// Mode 1: the row names of category `cat`, slot `sub` (0x505C60 / 0x506A90).
std::vector<ClipRow> clipboard_buildings(const BookContext& bx, int cat, int sub);
// Sub-list count of building category `cat` (the strip's n).
int clipboard_building_subs(int cat);
// A building sub slot's mask bit (0 All, 1-4 colours, 5 Neutral, 6 Owned,
// 7 Protected -> bits 0, 3-6, 7, 1, 2).
int clipboard_building_bit(int sub);

void clipboard_open(const BookContext& bx);   // 0x5ED8F0
void clipboard_close(const BookContext& bx);  // 0x50ED00(0)
// Accountant reports 720 / 721 (0x5E84B0): mode 3, or People with only Police >
// On Payroll enabled. False, and the panel stays shut, when the list is empty.
bool clipboard_open_bribed(const BookContext& bx);
bool clipboard_open_payroll(const BookContext& bx);
// Those two reports' tab states (0x6004C0 L173-176, +11611 and +10520).
bool clipboard_bribed_any(const BookContext& bx);
bool clipboard_payroll_any(const BookContext& bx);
// The list has changed or the order was armed: rebuild what is up.
void clipboard_refresh(const BookContext& bx);
// Up / down / page keys, -11, -1, +1, +11 rows (0x50E330).
void clipboard_step(const BookContext& bx, int delta);
// Per frame: an order armed or dropped while open re-reads its mask.
void clipboard_track(const BookContext& bx);
// The search box (+11588), retail's edit control. It takes the keyboard when
// the Clipboard opens (0x50ED00 -> 0x5FBB70). Typed characters append up to
// the box's length, Backspace takes the last one (0x5FAAF0 case 8), and
// either way the list jumps to the first row the text is a prefix of
// (0x50B720; no such row = nothing moves).
// The length is the record's: the Clipboard table's
// record +502 is {x, y, count, width, ink, paper}; the factory 0x62A1D0 hands
// the third word to the edit control's init 0x5FADD0 as its capacity (+288),
// and 0x5FB110 inserts only while the length (+328) differs from it. 640
// rung (table 0x7A7BF0): 66 00 12 01 | 12 00 | A8 00 = 18 characters. 800 rung
// (0x7AC8E0): 7B 00 4F 01 | 18 00 | E0 00 = 24.
inline constexpr std::size_t kClipSearchMax = 18;     // the 640 rung
inline constexpr std::size_t kClipSearchMaxHi = 24;   // the 800 rung
inline constexpr std::size_t clipboard_search_max(bool hi_rung) {
    return hi_rung ? kClipSearchMaxHi : kClipSearchMax;
}
// `hi_rung` = the page space's rung (PageSpace::hi): which record the box is.
void clipboard_type(const BookContext& bx, const std::string& text, bool hi_rung);
void clipboard_backspace(const BookContext& bx);
// The box has the keyboard (ClipboardState::focus on an open Clipboard).
// While it does the box takes the typed text and Backspace, and none of the
// Organizer's hotkeys fire: retail's hotkey routine 0x593080 (F1-F8, Ctrl+L /
// Ctrl+S / Ctrl+Q, 1-8, C, H, V, W) and the map child's key block 0x754E30
// both sit under `!dword_7B3B80`.
inline bool clipboard_has_keyboard(const BookState& st) {
    return st.cb.open && st.cb.focus;
}
// Return in the box gives the keyboard back (0x5FAAF0 L43-47: the edit's +272
// and dword_7B3B80 to 0). The Clipboard stays up with its text; a press on the
// box (kClipSearchId) takes the keyboard again (0x5FAAF0 L97-122).
void clipboard_return(const BookContext& bx);

void clipboard_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl);
// Page 14 (0x473150 L25, 0x5903D0 L20, 0x751140): the plate, the tray, the rows
// and the arrows only; the list is the shown gang's, people or held buildings.
std::vector<ClipRow> clipboard_diplomacy_rows(const BookContext& bx);
void clipboard_diplomacy_layout(const BookContext& bx, const PageSpace& ps, WidgetList& wl);
void clipboard_diplomacy_draw(const BookContext& bx, const BookPaint& p, float mx, float my);
void clipboard_draw(const BookContext& bx, const BookPaint& p, float mx, float my);

}  // namespace goc::game::ui::book
