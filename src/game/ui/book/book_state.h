// The management book's page state — the former run()-
// local `Clipboard` aggregate (panel 13) and the
// book confirm dialog, moved out of app.cpp so the page modules
// (game/ui/book/*) read and write ONE state object. Fields, defaults and
// comments are the run() structs' verbatim; per-session fields reset in
// run()'s reset_session_ui ('s one list).
//
// Fullscreen book rendered in 640x480 layout space (the recovered record
// coordinates), scaled to the window: the (3,2) default spread — gang page
// left, city map right — plus tabs/curls/spine furniture.
#pragma once

#include <cstddef>
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "assets/spr/spr.h"
#include "core/sim/gang.h"
#include "game/music_director.h"
#include "game/ui/book/setup_picker.h"
#include "game/ui/book_tables.h"
#include "game/ui/tip_clock.h"
#include "present/views/iso_view.h"

namespace goc::core {
class World;
}

namespace goc::game::ui::book {

// The Game Options view's (13,13) exclusive
// sub-panels — the slot list (+16928), Quit (+16968), Volume (+16973) and
// the CD player (+16997); the Objectives popup (+17037) rides beside them.
enum class OptPanel : std::uint8_t { None, SlotList, Quit, Volume, Cd };

// The view's panel block (book panel +16812..+17044). Reset by 0x703A20 on
// every view entry / exit and before a panel opens.
struct OptionsState {
    OptPanel panel = OptPanel::None;
    // +16952: the slot list's mode (1 = load list, 4 = save list).
    int slot_mode = 0;
    bool objectives = false;     // +17037 the Objectives popup is up
    // +16970..+16972: the Quit button (106/107/108) whose confirm is up —
    // lit until the dialog slot +5312 is gone again (0 = none).
    int quit_lit = 0;
    // The volume block (+16976..+16996): the mixer volumes 0..255 (WaveOut
    // = SFX, the CD line = music), the mutes, the knob offsets (0..travel
    // px, top = loudest) and the drag latch (the pressed knob id 133 / 134,
    // 0 none). off_rung = the rung the offsets were laid out for (0 the 640,
    // 1 the 800 set; -1 = re-derive them from the volumes).
    int sfx_vol = 200, cd_vol = 100;
    bool sfx_mute = false, cd_mute = false;
    int sfx_off = 0, cd_off = 0;
    int off_rung = -1;
    int drag = 0;
    // The CD-player panel (+17016..+17029; game/music_director.h).
    CdPanel cd;
    // +17030: the Test SFX button lit (the Sound\Test.wav loop is live).
    bool test = false;
};

// One Clipboard row. A person (ent), an organisation's caption
// (official: 0 Mayor, 1 Chief, 2 Judge, 3 D.A., 4 FBI Head, -1 none) or a building
// type's name (ent none).
struct ClipRow {
    std::size_t ent = SIZE_MAX;
    int official = -1;
    std::string text;
    int ink = 0;        // game.pal index, 0 = the record's 87 (0x503880)
    bool tick = false;  // +11561, fr253
    bool mark = false;  // +11550, fr252: mode 3, a witness marked for this gang
};
// The retail Clipboard's state (game/ui/book/clipboard_panel.h).
struct ClipboardState {
    bool open = false;   // +11444
    int mode = 0;        // +11596: 0 people, 1 buildings, 2 audit, 3 bribed
    int cat = -1;        // +11448
    int sub = -1;        // +11464
    int scroll = 0;      // +11580
    int sel = -1;        // +11584 (and +11592 = sel >= 0)
    std::array<std::uint8_t, 8> cat_state{};   // +11452
    std::array<std::uint8_t, 9> sub_state{};   // +11468
    std::array<std::uint8_t, 2> tray{};        // +11608
    std::vector<ClipRow> rows;                 // +11572 / +11600
    std::vector<std::uint8_t> highlight;       // +11644, fine cells
    std::string search;                        // the +11588 box
    // The box has the keyboard (the edit control's +272 and the global
    // dword_7B3B80): on at open (0x5FBB70), off on Return (0x5FAAF0), on
    // again at a press on the box, off when the Clipboard shuts (0x5FA720).
    bool focus = false;
    int armed_kind = -1;                       // order the columns were built for
    int armed_class = 0;                       // U9.3: and Recruit's class (0x5BB160)
    // 0x406EE7's mask from an Accountant report (721 Police on Payroll).
    bool has_report_mask = false;
    std::array<std::uint8_t, 16> report_mask{};
};

struct BookState {
    bool open = false;
    bool news = false;           // newspaper page (mode 11) is up
    bool saveload = false;       // save&load spread (mode 13) is up
    int news_tab = 0;            // 0 = front page, 1..6 = sections
    // The per-section sub-page index (mgmt+0x3B90.., widgets
    // 108 prev / 109 next); clamped to the section's pages at draw.
    std::array<int, 6> news_sub{};
    // Week-end presentation state (P2-4): the paper auto-presents at
    // each rollover; a click anywhere then dismisses back to the city.
    bool news_auto = false;      // current paper was auto-presented
    // (autoplay only): seconds the auto paper has been up + the
    // week it reported — the soak harness auto-dismisses after a short
    // read beat instead of parking the frame loop on the book branch.
    double news_auto_t = 0.0;
    std::uint32_t news_week = 0;
    // The paper's rollover story facts (the deaths delta + the
    // casualty photo ids, the gang-mayor change, the election
    // deltas) live in the sim-side digest (core/sim/news_digest.h —
    // World::news_digest()), not in book state.
    // The setMode page pair (0x414BA0 +276/+280; ui/book_tables.h).
    BookLeft left_mode = BookLeft::Gang;
    BookRight right_mode = BookRight::Map;
    // setMode previous-page stash (0x414BA0 +284/+288): only updated
    // from non-map modes; Restore (1) = the "restore previous" token.
    BookLeft prev_left = BookLeft::Gang;
    BookRight prev_right = BookRight::Map;
    // Lawyer reports: the open report +5324 (-1 none,
    // 0..5 = the strip ids 719-724), the crime type +14628 (strip 743-753),
    // the record / case index +14936 and the in-court person +14680.
    int law_report = -1;
    int law_type = 0;
    int law_idx = 0;
    int law_person = 0;
    // The lawyer's Orders column (+5218), its open job card (+5336: 0
    // Bribe Officials, 1 Employ Police, 2 Go Straight, 3 Run for Office, -1 none)
    // and the Bribe card's pick (0-3 the officials, -1 none; ent = the Clipboard
    // row's person, SIZE_MAX for a caption).
    bool law_orders = false;
    int law_order = -1;
    int law_pick = -1;
    std::size_t law_pick_ent = SIZE_MAX;
    std::string lawyer_status;   // lawyer page feedback line
    // The diplomacy tabs (+17076 gang row, +17756 snitch, +17664 list), the
    // snitch's open offer (a gang row, -1 none), the highlighted name.
    int dip_gang = 0;
    int dip_snitch = -1;
    int dip_offer = -1;
    // True = the map is up in place of the person cards (+17664).
    bool dip_list = false;
    int dip_card = -1;        // selected card +17660 (with slot +32 set)
    int dip_scroll = 0;       // +17652
    int dip_sort = 0;         // +17656, strip 743-753
    int dip_tray = 0;         // +17665 / 6: the left list People / Buildings
    int dip_list_scroll = 0;  // +11580 on this page
    std::function<void(std::size_t)> dip_list_target;   // 0x7511C0, set by the page
    std::size_t dip_row = SIZE_MAX;
    std::string diplo_status;    // diplomacy page feedback line
    // Graphs page state: selected series (0..6 = the retail
    // seven), the line/bar toggle, the Your/All Data scope.
    int graph_series = 0;
    bool graph_bars = false;
    bool graph_all = true;
    int hire_scroll = 0;         // PERSONNEL first visible row (+15192)
    int pers_scroll = 0;         // HOODS first visible row (+15196)
    // (§1.2): the HOODS sort key +9576 (0..10) and selected
    // slot +9788 (-1 = no slot +32 set), the PERSONNEL type tab +14072 (0
    // accountant / 1 lawyer / 2 hood) and selected row +14076, the money
    // clip (the selected slot's +48) and its value +16696.
    int hood_key = 0;
    int hood_sel = -1;
    // The +14072 initial value was not read in the pass; the hood
    // tab (the bulk of the market) is the recode's documented default.
    int pers_tab = 2;
    int pers_sel = -1;
    bool hp_clip = false;
    int hp_clip_val = 0;
    // save&load: the picked slot row 0..11 (16820, -1 = none;
    // the 0x703A20 reset and Reject 104 clear it).
    int slot_sel = -1;
    // U13 (UI-SAVENAME): the save-name edit over record +1024 (0x703E70): its
    // text (a used slot's pick fills it with the slot's name, an empty one's
    // leaves it empty) and whether it has the keyboard (0x5FBB70 at the pick).
    std::string save_name;
    bool save_name_focus = false;
    // U17 (UI-SAVENAME-B): the edit's caret +296 and blink (+312 / +316, as the
    // team line's below), and Accept's state byte +16815 (0 live, 2 dead): the
    // pick 0x703E70 sets 0 for a used slot and 2 for an empty one; the vault's
    // message-9 handler 0x703630 sets it after each edit key (edit_line.h).
    std::size_t save_caret = 0;
    std::uint32_t save_blink_ms = 500;
    bool save_caret_on = false;
    int save_accept = 2;
    std::string sl_status;       // save&load: last action feedback
    OptionsState opt;            // The Game Options sub-panels
    // Resources (mode 10,10; the panel+15068 block):
    // the up section res_view (ResSection: +15071/+15072/+15121/+15122;
    // res_section / res_target below are the family + the +15184
    // target), the quoted price +15144 (0 = none), buy / sell mode +15152 /
    // +15153 and the picked kind +15156 (weapons) / row +15160 (vehicles);
    // -1 = none.
    int res_view = 0;
    std::int64_t res_price = 0;
    bool res_buy = false;
    bool res_sell = false;
    int res_kind = -1;
    // Orders book (wave-7 finisher, ui/verb_picker.h):
    // opened by the LieutLeft fr28/29 icon pair; the 4 order-category
    // tabs (retail ids 729-732, left page (243,44)) pick the RIGHT-page
    // verb strip variant (ids 743+i at (324,43)) -> target pick on the
    // map child -> confirm/cancel pair 736/737.
    bool book_open = false;      // ORDERS MODE (retail +5218: the widget
                                 // 119 column toggle) — category tabs +
                                 // verb strip + job card live while set
    int book_cat = 0;            // selected category tab 0..3 (+5344)
    // REPORTS BOOK (retail +5217/+5324: the widget-118 column,
    // ids 719-724, the 0x4ADxxx page family): the gangster-type
    // column shows while the orders book is CLOSED; a selected tab
    // (0..5, -1 none) swaps the lower-left Reports Panel content.
    // Tips 146-151: This Week's / Last Week's Orders, Deaths and
    // Desertion, Other Gangs, Prisoners, Recruit.
    int report_tab = -1;
    int report_idx = 0;          // the Reports card's record (+17976.. pagers)
    // 228 Retry Order is once per result (0x4AF560 clears the order's bit).
    int report_gang = 0;         // Deaths: the colour strip 743-746 (+5332 = 0)
    ClipboardState cb;           // The Clipboard (hotkey C, spine plate 230)
    // UI-TEAMNAME: the gang card's team-name line, the text-entry control 0x687170
    // builds (0x62A1D0, record gang+132) and 0x687030 commits on a roster-tab switch
    // and on leaving the page (team_line_sync).
    std::size_t team_ent = SIZE_MAX;   // the lieutenant the line holds (SIZE_MAX none)
    std::string team_text;             // its text
    bool team_focus = false;           // it has the keyboard (dword_7B3B80)
    // UI-TEAMNAME-B (U15.5): the edit's caret index +296 and its
    // blink (+312 the deadline on clock_ms, +316 shown). The ctor 0x5FA5A0
    // starts it hidden with the deadline 500 ms out; every key restarts it
    // shown (0x5FAAF0 L40-42); the draw 0x5FA7B0 flips it each 500 ms.
    std::size_t team_caret = 0;
    std::uint32_t team_blink_ms = 500;
    bool team_caret_on = false;
    // UI-PAYCLIP (U11.3): the card Pay button's money clip. 'j' (106) opens it on
    // the card's man (0x417E40(1): his record +373 := 1, +5206 := 1) with the
    // staged wage +16696 := his +0x7E; 160 / 161 step it; any close commits it
    // (0x416A70(1) -> 0x67FC90; pay_clip_close / pay_clip_sync).
    std::size_t pay_clip_ent = SIZE_MAX;   // the man the clip is open on (SIZE_MAX shut)
    int pay_clip_value = 0;                // the staged wage (+16696), 0..999
    // U13: the hood sheet's clip, the same records at +134..+190 (0x471280 L117-L132):
    // 'p' (112) opens it on the sheet's hood (0x417EB0(1): his row +112 := 1, +5211 :=
    // 1, +16696 := his +0x7E); 162 / 163 step it; 0x416B20(1) -> 0x67FE60 commits.
    // The two clips share +16696, and each one's open closes the other first.
    bool pay_clip_hood = false;
    // U13 (U8-TIP): the book's clock (ms, advanced by the frame step) and the verb
    // caption's tooltip clock (Tooltip_Update 0x42B600, ui/tip_clock.h).
    std::uint32_t clock_ms = 0;
    ui::TipClock verb_tip;
    // U15: verb_tip is the book's ONE Tooltip object (0x58EFD0 hands it the
    // hovered widget whatever it is). The other hint surfaces post their
    // hovered id here during the draw (tip_post); tip_step runs the clock once
    // per frame (clock_ms) with the verb's id, else the posted one. The
    // shown hint's text / anchor style are kept in tip_shown.
    struct TipPost {
        int id = 0;
        int x = 0, y = 0;
        std::string text;
        int style = 0;   // kTipPlate / kTipCurl
    };
    static constexpr int kTipPlate = 0, kTipCurl = 1;
    TipPost tip_posted;
    std::uint32_t tip_post_ms = 0;
    bool tip_post_set = false;
    TipPost tip_shown;
    std::uint32_t tip_step_ms = 0;
    bool tip_step_set = false;
    bool show_skills = false;    // team/attributes toggle: flips
                                 // the squad plate between the plan/team
                                 // list and the skills sheet
    bool lmb = false;            // LMB held this frame (pressed faces)
    int order_pending = -1;      // OrderKind awaiting a map target (-1 none)
    bool target_staged = false;  // a map target has been picked
    // (8): the area pick (panel+0x2DF8, fine cells row-major), its kind,
    // and the live drag's cell span. `lt_area_on` = the 783 strip slot (mask 8):
    // a drag then toggles the card lieutenant's blocks (0x755FF0 arm). Arming
    // a job card switches it off (arm_job_card).
    std::vector<std::uint8_t> area_sel;
    int area_sel_kind = -1;
    bool area_band = false;
    bool area_click_pending = false;   // clicks fire on the press edge
    int band_c0 = 0, band_r0 = 0, band_c1 = 0, band_r1 = 0;
    bool lt_area_on = false;
    // The area card's band is dead - the plan's band enable
    // +432 went with the layer's off message {0x800000, 8} (0x759DA0 /
    // 0x4F03E0), and only an arm's pick-mode message sets it again.
    bool area_band_dead = false;
    // (.2): the book map's Rooftop child's base colour
    // cycle (0x7368C0 via its update 0x754E30; a new child at each entry of
    // the Rooftop level, base ctor 0x736DA0: this[54] = this[58] = 0), which
    // the Set Up hover rect reads (this[55 + this[54]], 177 / 182). The level
    // the cycle belongs to, its index and its next step on clock_ms.
    int map_blink_level = 0;
    int map_blink = 0;
    std::uint32_t map_blink_due = 0;
    // The book map's plain-press label - at the City Plan
    // level the City Plan child's block label (0x4EC770 L156-168 ->
    // 0x4EC3D0), at the Rooftop level the Rooftop child's name chip (0x754420
    // -> 0x754570); 4 s each (GetTickCount() + 4000). Top-left in world px
    // (it scrolls with the map, as retail's map-px rect), size in window px,
    // the level it belongs to, the cell it names. `biz_open_*` = a Rooftop
    // second press's request for the business popup (0x752BD0), which the
    // shell opens over the book (-1 none).
    struct MapLabel {
        bool active = false;
        int level = 0;
        std::string text;
        float wx = 0.0f, wy = 0.0f;
        int w = 0, h = 0;
        int fc = -1, fr = -1;
        double left = 0.0;   // seconds
    };
    MapLabel map_label;
    int biz_open_fc = -1, biz_open_fr = -1;
    int target_fc = 0, target_fr = 0;
    std::size_t target_victim = SIZE_MAX;   // person-target entity index
    // The job-card options for the pending order —
    // the retail panel bytes +11701..+11704 (0x5B8DC0 packs them into
    // OrderTarget flags bits 1/2/9/8) + the people spinner (right-click
    // decrements per).
    // ('s authored-manpower band and its wrap are
    // withdrawn): the spinner is retail's +11706 + 1 (0x5B8DC0 writes the
    // order's crew byte +13 = +11706 + 1): 1 at a card open (0x5B1D70
    // tail), up while below the cap (0x5B10E0 case 0xC0), down while above
    // 1 (0x5B1600), no wrap; a staged target holds it to the cap + 1
    // (0x5B5340: +11706 > +11824 -> +11824). The cap is +11824 = the card
    // lieutenant's team count (+356) + 1, held to the kind's Crime.xtx max
    // manpower (0x5B6900 / 0x5B6AE0), re-derived only where 0x5B6900 runs
    // (book::card_crew_cap).
    bool opt_priority = false;   // bit1 AGGRESSIVE ("Priority")
    bool opt_private = false;    // bit2 (Public/Private, smash/torch/bomb)
    bool opt_repeat = false;     // bit9 WEEKLY-REPEAT (patrol/collect/guard)
    bool opt_wait = false;       // bit8 STAY/NO-DISTRACT ("Wait")
    int opt_crew = 1;            // crew spinner value (+11706 + 1)
    int opt_crew_cap = 1;        // +11824
    // U9: the per-page card state 0x5B1D70 sets at a card open.
    // Adjust Protection (page 5): the level +12604, 0..4 = Zero .. Very high,
    // 2 at the open (0x5B1D70 L258); 197 / 198 step it (0x5B1600 L156-L230)
    // and 0x5B8DC0 case 5 packs it into the order's +28 (Order::money).
    int prot_level = 2;
    // U9.3: Recruit (page 0xB): the person class +12649, 26 accountant / 27
    // lawyer / 29 hood, 29 at the open (0x5B1D70 L371); the strip 754-756 picks
    // it (0x5B10E0 L104-L170). Card state only: 0x4CF0A0 never reads the
    // record's +32 copy (.3).
    int recruit_class = 29;
    // U9.1: Set Up Business (page 2): the type picker over the lower-left page
    // and the type it staged (setup_picker.h). Opened by the card (0x5B1D70
    // case 2), shut with it (drop_job_card; 0x5424B0(0)).
    SetupPicker setup;
    // U12: the planning-HUD build's Business-strip snapshot
    // (0x5A9CE0 -> 0x5AB500 / 0x5AB220): the Set Up / Export covers, the card's
    // cap / illegal byte and the site masks, once per week.
    game::StripCoverCache strip_cover;
    std::string order_status;    // command bar feedback line
    int roster_sel = 0;          // selected roster row
    // Book-map zoom LEVEL (ui/book_map.h): 0 overview fit /
    // 1 City Plan (32px-per-block strategic) / 2 Rooftop (20px-per-
    // fine-tile plan). Retail's Organizer map is a scrolled tile view —
    // it opens at City Plan, Space toggles Plan/Rooftop (GOG ReadMe).
    int map_zoom = 1;
    // The filter strip's layer word (782-791; +456 / +0x200 of the map child).
    std::uint32_t map_layers = 0;
    present::Framebuffer map;    // cached right-page city render
    float map_scale = 0.0f, map_cx = 0.0f, map_cy = 0.0f;
    bool map_dirty = true;
    int map_w = 0, map_h = 0;    // cache size (window px)
    std::vector<std::size_t> roster;   // human-gang unit entity indices
    // Composed-portrait cache (gang page, hire list, personnel rows).
    std::vector<std::pair<std::uint32_t, assets::Sprite>> faces;
    bool face_hi = false;        // the draw pass's rung (the 800 face art)
    int card_idx = 0;            // the job card shown while browsing booked cards
    // Squad slot L[+40] (ids 121-129): the hood's sheet, or with a job
    // card up the preferred person (0x5B6900). Entity index, or SIZE_MAX.
    std::size_t team_sel = SIZE_MAX;
    std::size_t order_pref = SIZE_MAX;
    // The LEFT accountant page (left 7). The column
    // strip (retail +5217 Reports / +5218 Orders, the page's own copy —
    // the gang page keeps book_open), the selected report 0..4 (+5324,
    // -1 none) and the report panels: Finances = the right-page ledger
    // (+14556), Tax Evasion (+14558), Audit (+14555). set_pages clears
    // them on leave (the 0x5207F0 close semantics).
    int acct_strip = kAcctStripReports;
    int acct_report = -1;
    bool acct_fin = false;
    bool acct_tax = false;
    bool acct_audit = false;
    // The audited lieutenant (retail acct+0xF4): the Audit exec writes it
    // when the accountant reaches the target's home building (0x4C0780
    // step 2: `this[61] = order+0x1C`; settled). The
    // recode's audit is the World::politics_audit levy reduction (no
    // walk), so nothing in play writes this yet — the Audit panel is
    // drawn over it when set (the --menu-page acctaudit view).
    std::size_t acct_audit_l = SIZE_MAX;
    // The Resources section a spine bookmark opened
    // (retail +15071 Weapon Pool via 0x531030 / +15121 Vehicle Pool via
    // 0x5312D0) and its target (+15184: 0 the selected lieutenant, 1 the
    // accountant). The four-section page body is.
    int res_section = 0;
    int res_target = 0;

    static constexpr int kAcctStripReports = 1, kAcctStripOrders = 2;
    static constexpr int kResSectionNone = 0, kResSectionWeapons = 1,
                         kResSectionVehicles = 2;
};

// The book confirm dialog (the retail 2-button factory dialog
// 0x406F32, confirm callback slot book[1327]). While a confirm is up the
// WHOLE book denies except the two buttons — the retail "+272 net verb
// pending" window.
struct BookConfirm {
    bool active = false;
    std::string text;
    std::function<void()> on_yes;
    // The MsgBoxWindow_Build (0x4A5830) button-set code the dialog
    // was raised with — 4 = the YES / NO pair (the 0x406F32(text, 0, 4,
    // book) confirms), 0 = one OK button (Buttons.spr fr 10: "Game loaded
    // successfully.", 0x703BC0), 9000 = one fr-4 button (the corrupt-save
    // variant). A one-button dialog's button dismisses (on_yes if set).
    int buttons = 4;
};

// The setMode port (0x414BA0): Restore (1) = the restore-previous token;
// the +284/+288 stash only updates from non-map modes; the lawyer page
// insists on its right half (degrade guard L146-157); the graphs own the
// spread. News / Save&Load ride the page bools the draw pass keys off.
// Every switch clears the pending order target and tears down a pending
// confirm (the retail dialog is owned by the spread that raised it).
// setMode's left-8 guard (0x414BA0) forces the right page to 8 only
// while the gang has no lawyer (+14596 == 0): keep_right = a lawyer is
// retained (callers without one keep the old forced (8,8)).
void set_pages(BookState& st, BookConfirm& confirm, BookLeft l, BookRight r,
               bool keep_right = false);

// The job card goes down (the retail 0x5B1B60(0) teardown): the
// armed order, its staged target and the card's preferred person (0x5B6900)
// go together. Every way a card ends runs this - Issue, Cancel, Esc, the
// right-tap back-out, a category tab, the column toggles, a page switch, the
// book's close - so none can leave the NEXT card addressed to him.
void drop_job_card(BookState& st);
// G8: a job card goes up and arms the map. Retail's map
// children take the card's pick mode as a message (Rooftop 0x759DA0, City
// Plan 0x4F03E0), and every pick-mode message first sends the child
// {0x800000, 8}: the Lieutenant's Area layer goes off, its lieutenant (+480 /
// +476) and band flag (+432) with it. So the layer and a card are up together
// only when the layer is switched on over the card.
void arm_job_card(BookState& st, int kind);

// A target staged on the job card (0x5B5340): the spinner is held
// to the cap + 1 (`+11706 > +11824 -> +11706 = +11824`, so crew <= cap + 1;
// the press steps keep it at or under the cap, so only a cap lowered under a
// raised spinner is caught here, one over).
inline void clamp_staged_crew(BookState& st) {
    if (st.opt_crew - 1 > st.opt_crew_cap) st.opt_crew = st.opt_crew_cap + 1;
}

// The Game Options reset 0x703A20 — every sub-panel closed, the
// popup gone, the slot pick and the drag latch dropped, the test lit
// cleared (the vault's per-frame track stops a stream that outlives it).
// set_pages runs it on the way into and out of the vault.
void options_reset(BookState& st);

// F6: a session build replaced the entity
// store. Everything in the book state that names an entity of the old one -
// by index (the Clipboard rows, the roster rows and their selection, the team
// and job-card picks, the staged victim, the lawyer's and diplomacy's picks,
// the audited lieutenant, the hoods / personnel slot picks), by id (the
// composed-portrait cache) or by map cell (the area pick) - is dropped. The
// shell's one session reset calls this, then rebuilds the roster. Retail
// builds the management screen afresh with the session (0x72BA90), so none of
// this state exists across one there. Pages, options and the map view stay.
void reset_session(BookState& st);

// The roster rows (the former clip_rebuild_roster): the human gang's live
// roster-tag persons (game/world_queries.h gang_roster, the 8 tabs 709-716).
// The selected person keeps the selection at his new row; if he
// is gone his staged job card goes with him; a selection past the end falls
// back to row 0.
void rebuild_roster(BookState& st, const core::World& w);

// U15 (U8-TIP for the other hint chips): post the hovered non-verb hint of
// this frame (the first non-zero post of a clock_ms wins; id 0 posts
// nothing), and run the book's Tooltip clock once for the frame: the verb id
// when one is hovered, else the posted one (0x42B4C0 + 0x42B600). Returns
// the shown id. A second call in the same frame changes nothing.
// The posted ids: the toggles 119 / 118, the curl 400 (the bottom curl's
// widget) and the roster tabs 709..716 are retail widget ids; the card
// buttons, the report tabs and the top curl take recode keys.
inline constexpr int kTipCardBtnId0 = 0x7A00, kTipRepTabId0 = 0x7B00;
inline constexpr int kTipCurlBotId = 400, kTipCurlTopId = 0x7C00;
inline constexpr int kTipSpineId0 = 709;
void tip_post(BookState& st, int id, int x, int y, std::string text, int style);
int tip_step(BookState& st, int verb_id, int vx, int vy);

}  // namespace goc::game::ui::book
