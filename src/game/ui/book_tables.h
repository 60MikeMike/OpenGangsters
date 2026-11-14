// Management-book page modes + the shared layout tables.
//
// The book's page-mode ids lived as magic ints (clip.left_mode/right_mode,
// 84 comparisons + ~45 clip_set_pages literal sites in app.cpp
//), and its geometry/label tables as
// duplicated `static const` literals inside the draw / hover
// (clip_live_widget) / click copies of the book (the map's §5): both live
// here now, so every copy reads ONE definition. Values are byte-identical to
// the literals they replace (pinned by tests/test_book_tables.cpp). Pure
// data/predicates only — the modding seam (a layout file can
// later override these tables).
#pragma once

#include "game/ui/book_layout.h"

namespace goc::game::ui {

// ---- the setMode page ids (0x414BA0 mgmt_set_pages) -------
// Values = the retail setMode mode ints — the recode's former magic
// clip.left_mode/right_mode ints, unchanged. Restore (1) is the restore-
// previous TOKEN, not a page: clip_set_pages resolves it from the +284/+288
// stash (639). TargetMap (4) is the retail target-map child
// (0x5E5920/0x5E5C40); the recode has no mode-4 page, but the stash rule
// skips it like the city map (L645-646), so the id stays named.
enum class BookLeft : int {
    Restore = 1,
    Map = 2,          // City Maps SECTION: the full-spread map (tab 706)
    Gang = 3,         // gang page + person card + orders/reports book
    TargetMap = 4,
    // The LEFT accountant page (draw 0x4747C0, input
    // 0x5E84B0) — tab 701 = setMode(7,2) (0x5E5E70 psL67-71).
    Accountant = 7,
    Lawyer = 8,
    Objectives = 9,   // the spine clip-2 objectives page (0x704E30 port)
    Resources = 10,   // The Resources target block (0x4766B0)
    News = 11,
    Graphs = 12,      // the graphs SPREAD (705 -> setMode(12,12))
    SaveLoad = 13,
    Diplomacy = 14,
};
enum class BookRight : int {
    Restore = 1,
    Map = 2,          // the right-page city map (the default)
    TargetMap = 4,
    // (row 9): right 5 is the HOODS page
    // (HoodsPage_Track 0x5E7990 — the gang's unassigned-hood pool, drag
    // source 1), right 6 the PERSONNEL hire market (PersonnelPage_Track
    // 0x5E8140 — rows typed 26 accountant / 27 lawyer / 29 hood, drag
    // source 6).
    Hoods = 5,
    Personnel = 6,
    // The accountant ledger: opened ONLY by the left accountant page's
    // Finances report 719 (0x5E84B0 psL232-239: setMode(0,7) + +14556=1;
    //) — tab 701 is (7,2).
    Ledger = 7,
    // The Diplomacy person cards (0x478C90); 708 / 165 swap it with the map.
    Diplomacy = 14,
    Court = 8,        // the lawyer page's court list
    Blank = 9,        // the newspaper's blank right half ((11,9))
    Resources = 10,
    News = 11,
    Graphs = 12,
    SaveLoad = 13,
};

// bookmark_lit (book_layout.h) over the page enum.
inline constexpr bool bookmark_lit(int idx, BookRight r, int res_section) {
    return bookmark_lit(idx, static_cast<int>(r), res_section);
}

// The shared LEFT top-tab map (ids 700-703) as the newspaper and Save &
// Load spreads dispatch it (retail dispatches 700-707 in EVERY page
// handler): Gang (3,2) / Accountant (7,2, 0x5E5E70
// case 701; the ledger opens from the page's Finances report) / Lawyer
// (8,8) / Diplomacy (14, the stashed right half — the restore token, which
// clip_set_pages resolves to prev_right before touching the stash).
struct BookTabPages {
    BookLeft left;
    BookRight right;
};
inline constexpr BookTabPages kLeftTabPages[4] = {
    {BookLeft::Gang, BookRight::Map},
    {BookLeft::Accountant, BookRight::Map},
    {BookLeft::Lawyer, BookRight::Court},
    {BookLeft::Diplomacy, BookRight::Restore}};

// ---- page-space hit rects (640-space page px, half-open boxes) -----------
// The rects the draw / hover / click copies of the book geometry share.
// The GEOMETRY tables below are plain (non-const) inline tables —
// constant-initialized to the retail values, overridable at boot by a
// layout file (ui/layout_file.h; a mod pack restyles without recompiling).
// Nothing writes them after the boot load. The label tables below are
// overridable too; the session knob tables stay constexpr.
struct PageRect {
    int x, y, w, h;
};

// Top tab strips: left ids 700-703 at (42 + 68k, 0), right ids 704-707 at
// (327 + 68k, 0), 68x39 each (the active faces ride y 2 on the t4 offsets
// 0/68/136/204 off the strip bases).
inline int kTabStripLX = 42, kTabStripRX = 327, kTabPitch = 68;
inline PageRect tab_rect_l(int k) {
    return {kTabStripLX + kTabPitch * k, 0, 68, 39};
}
inline PageRect tab_rect_r(int k) {
    return {kTabStripRX + kTabPitch * k, 0, 68, 39};
}
// Corner curls (the LR fr121/fr123 berths kBCurlTop/kBCurlBot; the retail
// records +364 / +350 = widgets 438 help / 400 "Hit the streets!"
// §8): the recode's context return / close page; while planning the
// bottom curl is widget 400, the begin-week request.
inline PageRect kCurlTopHit{598, 0, 42, 45};
inline PageRect kCurlBotHit{599, 427, 41, 53};
// The bottom curl's authored caption + help topic (0-based rows of
// Tooltips.dat / Help.dat; the record's 1-based ids 109): "Hit the
// streets!" / "HIT THE STREETS!. This button begins the Working Week."
inline constexpr int kHitStreetsTip = 108;
inline constexpr int kHitStreetsHelp = 108;
// The newspaper's corner fold (News fr27 at (600,427)).
inline PageRect kNewsFoldHit{600, 427, 40, 53};
// The gold "?" pad baked on the top-right curl (help widget 438).
inline PageRect kHelpPadHit{608, 2, 30, 30};
// Spine bookmark clips 739-741: Pool / Vehicles / Weapons at
// the t7 item berths (263,337) / (264,370) / (264,402), 28x28; help
// 399+i = Help.dat rows 398+i (the id - 1 caption rule).
inline PageRect kBmHit[3] = {{263, 337, 28, 28},
                                       {264, 370, 28, 28},
                                       {264, 402, 28, 28}};
inline constexpr int kBmHelp0 = 398;
// Gang page column toggles: ORDERS (widget 119, LL fr38-40; Help 145) /
// REPORTS (widget 118, LL fr35-37; Help 144).
inline PageRect kTogOrdersHit{243, 44, 29, 29};
inline PageRect kTogReportsHit{268, 44, 29, 28};
// Their authored hover captions: Tooltips.dat rows (0-based) 144 "Reports"
// / 145 "Orders" (the records' 1-based tooltip ids 145 / 146).
inline constexpr int kTogReportsTip = 144;
inline constexpr int kTogOrdersTip = 145;
// Lawyer page (left 8): the order chips (15 px tall outlined
// text chips; the draw boxes are these rects).
// Accountant ledger (right 7): the right-page close control — record
// 0x7A93B4 id 146 (578,40) / 800 0x7AE0A4 (718,48), LieutLeft fr62 22x21,
// help 160 = Help.dat row 159 "Close Page" (145/146 close
// the open report, 0x5E4500 psL495-505; they do not page). Moved
// the EVADE TAX / AUDIT chips to the left page's retail 'g' / 729.
inline B kBLedgerClose{578, 40, 718, 48};
inline constexpr int kLedgerCloseHelp = 159;
// The verb-strip plate band over the map's left edge while the orders book
// is open (the fr28-family plate at (324,43) 55x413): dead paper, not map.
inline PageRect kVerbBandHit{324, 41, 60, 415};

// ---- strip / berth tables ------------------------------------------------
// Map control strips (§5): the zoom strip (779-781, base (598,39)) and the
// filter strip (782-791, base (598,137)) items sit at base y + this t1
// offset table (29-px pitch).
inline int kMapStripY[13] = {11,  40,  69,  98,  127, 156, 185,
                                       214, 243, 272, 301, 330, 359};
// Newspaper page tabs (ids 101-107) at y 95: the strip art orders the icons
// SECTIONS-FIRST with the mini front page LAST (strip position != news_tab).
inline int kNewsTabX[7] = {55, 127, 200, 274, 347, 420, 497};
// Business popup (factory case 10): the 26x25 BuildingWindow triplet
// (408 sack / 409 raid / 410 wage) at client x 70/96/122 (y kBizBtnY).
inline int kBizBtnX[3] = {70, 96, 122};

// ---- label tables --------------------------------------------------------
// Overridable from the layout file like the geometry (mutable
// pointer tables; an override points into the loader's label pool).
// Diplomacy five-level setting bar: full names + chip faces.
inline const char* kStanceNames[5] = {
    "Alliance", "Peace", "Cease-Fire", "Aggression", "War"};  // Tooltips 471
inline const char* kStanceChips[5] = {"ALLY", "PEACE", "CEASE",
                                                "AGGR", "WAR"};
// The four prisoner actions (World::set_prisoner_action
// codes 1..4): chip faces + the status line each issue prints (retail's
// captions, Tooltips rows 165-168).
inline const char* kPrisonActChips[4] = {"INT", "BEAT", "KILL",
                                                   "FREE"};
inline const char* kPrisonActLines[4] = {
    "Interrogate", "Assault", "Kill", "Release"};
// The reports-book tab captions (ids 719-724) — the fallback when the
// Tooltips.dat rows kRepTipBase+t are absent.
inline const char* kRepTabNames[kRepTabs] = {
    "This Week's Orders", "Last Week's Orders", "Deaths and Desertion",
    "Other Gangs",        "Prisoners",          "Recruit"};

// ---- session knob tables (menu summary + session starts) -----------------
// Economy strength % per difficulty band (0 weak / 1 normal / 2 strong).
inline constexpr int kEconomyPct[3] = {80, 100, 120};
// Opponents AI names per band (DEFAULT_OPPONENTS 0..3).
inline const char* kOpponentNames[4] = {"Passive", "Normal",
                                                  "Aggressive", "Random"};

}  // namespace goc::game::ui
