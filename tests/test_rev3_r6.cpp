// remainder: what lane
// R1 left open in the in-game screens. Every rule here was read from retail
// (static); each test names the functions. The rig is
// R1's (tests/rev3_rig.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/modal_stack.h"
#include "game/ui/area_band.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/book_tables.h"
#include "game/ui/verb_picker.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::Action;
using goc::game::ActionFrame;
using goc::game::ui::PageSpace;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using goc::platform::Key;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace {

constexpr const char* kSkipR6 = "  (no install - skip)\n";

// A cleared page target and the frame context over it.
struct Shot {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc;
    Shot(int w, int h) : fc{fb, cam, 1, sel} {
        fb.w = w;
        fb.h = h;
        fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{1, 2, 3, 255});
    }
};

// A lieutenant row and a hood of his team, the gang / map spread up on them.
struct Crew {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hood = SIZE_MAX;
    bool ok() const { return hood != SIZE_MAX; }
};
Crew stage_crew(BookRig& r) {
    Crew t;
    t.row = r.roster_row_with_tag(28);
    if (t.row == SIZE_MAX) return t;
    t.lead = r.st.roster[t.row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size() && t.hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != t.lead)
            t.hood = i;
    if (t.hood == SIZE_MAX) return t;
    r.ent(t.hood).crew_leader_index1 = static_cast<std::uint32_t>(t.lead) + 1;
    r.st.roster_sel = static_cast<int>(t.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    return t;
}

// Press the team row of `hood` (the rows toggle: a row that is someone else
// is un-picked again). `slot` is the pick the rows write in the current mode.
bool pick_team_row(BookRig& r, const PageSpace& ps, std::size_t hood, const std::size_t& slot) {
    for (int row = 0; row < 9; ++row) {
        if (!press(r.screen->gang, ps, book::kTeamRowId0 + row)) return false;
        if (slot == hood) return true;
        press(r.screen->gang, ps, book::kTeamRowId0 + row);
    }
    return false;
}

// The card lieutenant's allocated blocks.
int lt_blocks(const BookRig& r, std::size_t lead) {
    const std::vector<std::uint8_t>* g =
        r.world.lieutenant_area(static_cast<std::uint32_t>(lead) + 1);
    int n = 0;
    if (g)
        for (const std::uint8_t v : *g) n += v ? 1 : 0;
    return n;
}

}  // namespace

// G9: the roster spine tabs (ids 709-716) are live where they are drawn: the
// gang page and Resources. Retail has an arm for them only in the gang
// handler 0x5E5E70 (L619-626 -> 0x5EE200, the selected lieutenant +316) and
// the Resources handler 0x5E98F0 (L287-297, its target +15172); the
// accountant 0x5E84B0, the lawyer 0x5E8D70, the City Maps 0x5E52D0 and the
// graphs 0x5EB900 have none, and on Diplomacy 0x5ECBA0 ids 709-713 are that
// page's own gang tabs (+17076). The chrome laid the tabs out on every left
// page, so a press in the strip there changed the selected lieutenant with
// nothing on the page to show it.
GOC_TEST(rev3_r6_g9_roster_tabs_are_live_only_where_drawn) {
    BookRig r("r6g9");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(r.st.roster.size() >= 3);
    if (r.st.roster.size() < 3) return;
    const auto tabs = [&] {
        WidgetList wl;
        r.screen->chrome.tail().layout(ps, wl);
        int n = 0;
        for (const Widget& w : wl.widgets())
            if (w.id >= book::kRosterId0 && w.id < book::kRosterId0 + 8) ++n;
        return n;
    };
    // A point of spine tab i (16, 47 + 52i, 33 x 52).
    const float tab_x = static_cast<float>(ps.X(16 + 16));
    const auto tab_y = [&](int i) { return static_cast<float>(ps.Y(47 + 52 * i + 26)); };
    struct Pages {
        ui::BookLeft left;
        ui::BookRight right;
    };
    for (const Pages pg : {Pages{ui::BookLeft::Accountant, ui::BookRight::Map},
                           Pages{ui::BookLeft::Lawyer, ui::BookRight::Map},
                           Pages{ui::BookLeft::Graphs, ui::BookRight::Graphs},
                           Pages{ui::BookLeft::Map, ui::BookRight::Map},
                           Pages{ui::BookLeft::Diplomacy, ui::BookRight::Diplomacy}}) {
        book::set_pages(r.st, r.confirm, pg.left, pg.right, true);
        r.st.roster_sel = 0;
        EXPECT_EQ(tabs(), 0);
        r.screen->click(s.fc, tab_x, tab_y(2));
        EXPECT_EQ(r.st.roster_sel, 0);
        r.screen->click(s.fc, tab_x, tab_y(1));
        EXPECT_EQ(r.st.roster_sel, 0);
    }
    // Where the strip is drawn the tabs are there, one per row, and select.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    r.st.roster_sel = 0;
    EXPECT_EQ(tabs(), static_cast<int>(r.st.roster.size()));
    r.screen->click(s.fc, tab_x, tab_y(2));
    EXPECT_EQ(r.st.roster_sel, 2);
    book::ResourcesPage::enter_weapons(r.st, r.confirm);
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT_EQ(tabs(), static_cast<int>(r.st.roster.size()));
    r.screen->click(s.fc, tab_x, tab_y(1));
    EXPECT_EQ(r.st.roster_sel, 1);
}

// The Organizer's hotkeys under the Clipboard's search box. The box is
// retail's edit control; while it has the keyboard (dword_7B3B80) the whole
// hotkey routine 0x593080 returns nothing: the section keys F1-F8 (700-707),
// Ctrl+L / Ctrl+S / Ctrl+Q (418 / 419 / 420), the team keys 1-8, C, H, V, W.
// The box takes the keyboard when the Clipboard opens (0x50ED00 -> 0x5FBB70),
// gives it back on Return (0x5FAAF0 L43-47: +272 = 0, dword_7B3B80 = 0), takes
// it again on a press on the box (0x5FAAF0 L97-122) and loses it when the
// Clipboard shuts (0x5FA720). The recode held only the letter and digit keys.
GOC_TEST(rev3_r6_search_box_holds_the_organizer_hotkeys) {
    BookRig r("r6keys");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    EXPECT(r.st.roster.size() >= 3);
    if (r.st.roster.size() < 3) return;
    r.st.roster_sel = 0;
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open);
    if (!r.st.cb.open) return;
    EXPECT(r.st.cb.focus);
    const auto key = [&](goc::platform::InputFrame in) {
        ActionFrame act = ActionFrame::route(in);
        r.screen->key_input(s.fc, act, in, false);
    };
    const auto press_key = [&](Key k) {
        goc::platform::InputFrame in;
        in.keys = {k};
        key(in);
    };
    const auto type = [&](const std::string& t) {
        goc::platform::InputFrame in;
        in.text = t;
        key(in);
    };
    const auto same_spread = [&] {
        return r.st.left_mode == ui::BookLeft::Gang && r.st.right_mode == ui::BookRight::Map &&
               !r.st.news && !r.st.saveload && r.st.cb.open;
    };
    // The section keys and the save / load chords do nothing, silently.
    const std::size_t cues0 = r.cues.rows.size();
    for (const Key k : {Key::F1, Key::F2, Key::F3, Key::F4, Key::F5, Key::F6, Key::F7, Key::F8,
                        Key::CtrlL, Key::CtrlS}) {
        press_key(k);
        EXPECT(same_spread());
    }
    EXPECT(r.st.opt.panel == book::OptPanel::None);
    EXPECT_EQ(r.cues.rows.size(), cues0);
    // Ctrl+Q (420) is one of them. The platform's twin Esc is still eaten.
    {
        goc::platform::InputFrame in;
        in.keys = {Key::CtrlQ};
        in.escape = true;
        ActionFrame act = ActionFrame::route(in);
        EXPECT(act.fired(Action::Cancel));
        EXPECT(!r.screen->quit_chord(act));
        EXPECT(!act.fired(Action::Cancel));
        EXPECT(!act.fired(Action::BookQuitChord));
    }
    // Letters and digits are the box's text.
    type("h2c");
    EXPECT(r.st.cb.search == "h2c");
    EXPECT(same_spread());
    EXPECT_EQ(r.st.roster_sel, 0);
    // Return gives the keyboard back: the box keeps its text, and typed keys
    // are hotkeys again.
    {
        goc::platform::InputFrame in;
        in.enter = true;
        key(in);
    }
    EXPECT(!r.st.cb.focus && r.st.cb.open);
    type("x");
    EXPECT(r.st.cb.search == "h2c");
    {
        goc::platform::InputFrame in;
        in.backspace = true;
        key(in);
    }
    EXPECT(r.st.cb.search == "h2c");
    type("2");
    EXPECT_EQ(r.st.roster_sel, 1);
    {
        goc::platform::InputFrame in;
        in.keys = {Key::CtrlQ};
        in.escape = true;
        ActionFrame act = ActionFrame::route(in);
        EXPECT(r.screen->quit_chord(act));
        EXPECT(!act.fired(Action::Cancel));
    }
    press_key(Key::F2);
    EXPECT(r.st.left_mode == ui::BookLeft::Accountant);
    // A press on the box takes the keyboard again.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    EXPECT(r.st.cb.open && !r.st.cb.focus);
    EXPECT(press(r.screen->gang, ps, book::kClipSearchId));
    EXPECT(r.st.cb.focus);
    type("z");
    EXPECT(r.st.cb.search == "h2cz");
    press_key(Key::F3);
    EXPECT(same_spread());
    // Shut, the Clipboard holds no keyboard; opened again it takes it.
    book::clipboard_close(r.bx());
    EXPECT(!r.st.cb.focus);
    press_key(Key::F2);
    EXPECT(r.st.left_mode == ui::BookLeft::Accountant);
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open);
    EXPECT(r.st.cb.focus);
    press_key(Key::F1);
    EXPECT(r.st.left_mode == ui::BookLeft::Accountant);
}

// G2 (the cursor): Sack / Kill / Demote are greyed while a job card is up
// (0x5E6C20 sets their state bytes +5201 / +5202 / +5204 to 2). Retail's
// button hit test 0x62A6C0 answers 0 for a state-2 button (`a3 == 2`), the
// gang page's 0x58F810 hands those three their bytes, and the cursor pick
// 0x5FF080 turns hit 0 into the deny cursor 9: over a greyed button the
// pointer reads dead paper and the press goes to nothing. R1 stopped the
// verbs; the widgets were still live to the cursor.
GOC_TEST(rev3_r6_g2_greyed_card_buttons_are_dead_paper_to_the_cursor) {
    BookRig r("r6g2");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    int demoted = 0;
    r.screen->gang.set_hooks(book::GangHooks{[&](std::size_t) { ++demoted; },
                                             [&](std::size_t) { ++demoted; },
                                             {},
                                             nullptr,
                                             {}});
    const auto at = [&](int cb, float& x, float& y) {
        const ui::B& b = ui::kBCardBtn[cb];
        x = static_cast<float>(ps.BX(b) + ps.W(13));
        y = static_cast<float>(ps.BY(b) + ps.W(12));
    };
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(OrderKind::GoTo);
    for (int cb = 0; cb < 5; ++cb) {
        float x = 0.0f, y = 0.0f;
        at(cb, x, y);
        EXPECT_EQ(r.screen->hit(s.fc, x, y), cb < 3 ? 9 : 8);
    }
    // A press there dispatches nothing: no verb, no confirm, no click cue,
    // and the card stays up.
    const std::size_t cues0 = r.cues.rows.size();
    for (int cb = 0; cb < 3; ++cb) {
        float x = 0.0f, y = 0.0f;
        at(cb, x, y);
        EXPECT(r.screen->click(s.fc, x, y));
        EXPECT(!r.confirm.active);
    }
    EXPECT_EQ(demoted, 0);
    EXPECT_EQ(r.cues.rows.size(), cues0);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[t.lead].raw_tag), 28);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::GoTo));
    // No card (orders mode, then reports mode): the five are live.
    r.st.order_pending = -1;
    for (const bool orders : {true, false}) {
        r.st.book_open = orders;
        for (int cb = 0; cb < 5; ++cb) {
            float x = 0.0f, y = 0.0f;
            at(cb, x, y);
            EXPECT_EQ(r.screen->hit(s.fc, x, y), 8);
        }
    }
}

// A verb opens a new job card. Retail's card open 0x5B1D70 calls 0x5B6900(0),
// which sets the card's preferred person (+11820) afresh: the team row whose
// sheet is up (the row flag +32, set by 0x417AF0) or nobody. A row picked on
// the previous card went through 0x5B6900(1), which writes +11820 and never
// that flag, so it does not carry. After the open 0x417780(1) puts the team
// list back (the flag down). The Orders button does the same (0x5E5E70 case
// 119 -> 0x417780(1)), so a sheet left up on the reports side does not
// address the first card. The recode kept the previous card's pick.
GOC_TEST(rev3_r6_a_new_verb_opens_a_new_card) {
    BookRig r("r6verb");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.book_open = true;
    r.st.book_cat = 3;
    const ui::VerbCat& cat = ui::kVerbCats[3];
    EXPECT(cat.count >= 2);
    // A card: the category's first verb, addressed to the lieutenant.
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0));
    EXPECT_EQ(r.st.order_pending, static_cast<int>(cat.verbs[0].kind));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // A team row picked on it is its preferred person.
    EXPECT(pick_team_row(r, ps, t.hood, r.st.order_pref));
    // Another verb is another card.
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0 + 1));
    EXPECT_EQ(r.st.order_pending, static_cast<int>(cat.verbs[1].kind));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // So is the same verb picked again.
    EXPECT(pick_team_row(r, ps, t.hood, r.st.order_pref));
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0 + 1));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // A hood whose row is picked when the verb is (no card up: 0x417AF0)
    // takes the card, and the pick goes down with the open.
    EXPECT(press(r.screen->gang, ps, book::kTrayCancelId));
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT(pick_team_row(r, ps, t.hood, r.st.team_sel));
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0));
    EXPECT_EQ(r.st.order_pref, t.hood);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    // One who is not on this lieutenant's team does not.
    EXPECT(press(r.screen->gang, ps, book::kTrayCancelId));
    r.st.team_sel = t.hood;
    r.ent(t.hood).crew_leader_index1 = 0;
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    r.ent(t.hood).crew_leader_index1 = static_cast<std::uint32_t>(t.lead) + 1;
    // The Orders button puts the team list back.
    EXPECT(press(r.screen->gang, ps, book::kTogReportsId));
    EXPECT(!r.st.book_open);
    r.st.team_sel = t.hood;   // his sheet, on the reports side
    EXPECT(press(r.screen->gang, ps, book::kTogOrdersId));
    EXPECT(r.st.book_open);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
}

// The Lieutenant's Area layer on, nothing armed: a press on the map toggles
// the block and does not recentre the map. Retail's map children do no
// scrolling on a client press: the Rooftop child 0x754E30 runs 0x7564E0 on
// the press edge (it acts for pick modes 1 / 5 / 2 only) and, the band being
// enabled by the layer (+432, draw 0x756FE0 L317-331), anchors a one-tile
// band (0x755DA0) that 0x755FF0 applies at the release; the City Plan child
// 0x4EC770 is the same shape (0x4ED9B0 / 0x4ED4F0). REJECTED as a fault: this
// pins the shape R1's G8 left.
GOC_TEST(rev3_r6_lt_area_press_toggles_and_does_not_recentre) {
    BookRig r("r6area");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok() || !r.world.grid()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    // The flight counter went with MapHooks - no path flies
    // the camera from a map press any more; map_cx / map_cy / zoom pin it.
    r.screen->map.draw(paint, -1.0f, -1.0f);   // builds the tile cache
    EXPECT(r.st.map_scale > 0.0f);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float xs = static_cast<float>(wr.x + wr.w / 2) + 6.0f;
    const float ys = static_cast<float>(wr.y + wr.h / 2) + 4.0f;   // beside the HQ
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    const int level0 = r.st.map_zoom;
    for (const int level : {level0, level0 == ui::kBookMapRoofLevel ? ui::kBookMapPlanLevel
                                                                    : ui::kBookMapRoofLevel}) {
        r.st.map_zoom = level;
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const float cx = r.st.map_cx, cy = r.st.map_cy;
        const int before = lt_blocks(r, t.lead);
        // The press, through the book's whole click chain.
        EXPECT(r.screen->click(s.fc, xs, ys));
        EXPECT(r.st.map_cx == cx && r.st.map_cy == cy);
        EXPECT_EQ(r.st.map_zoom, level);
        EXPECT(r.st.area_click_pending);
        EXPECT_EQ(lt_blocks(r, t.lead), before);   // nothing until the release
        r.screen->map.band_step(ps, xs, ys, xs, ys, false, false, false);
        EXPECT(!r.st.area_click_pending);
        EXPECT(r.st.map_cx == cx && r.st.map_cy == cy);
        if (level == level0) EXPECT_EQ(lt_blocks(r, t.lead), before + 1);
    }
}

// G8 (the layer and an area order together). Two retail rules:
//  - Arming a job card switches the layer off: every pick-mode message to a
//    map child first sends that child {0x800000, 8} (Rooftop 0x759DA0, City
//    Plan 0x4F03E0), which clears layer 8 and its +480 / +476 / +432. So the
//    two are up together only when the layer is switched on over the card.
//  - Then the release 0x755FF0 (City Plan 0x4ED4F0) toggles the lieutenant's
//    blocks and nothing else. Both arms are entered, but the layer's arm
//    walks the band with the row variable the order's arm reads (0x75623E-
//    0x75624C: var_10 is left at the last row + 1), so the order's loops see
//    an empty band and only its notice (op 14) is posted. This is the
//    original's behaviour: with the layer on, an area card cannot be banded.
// The recode's drag already gave the lieutenant-only result; the one-tile
// press went to the order instead, and arming left the layer on.
GOC_TEST(rev3_r6_g8_layer_over_an_area_card_toggles_only_the_lieutenant) {
    BookRig r("r6g8");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok() || !r.world.grid()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.screen->map.draw(paint, -1.0f, -1.0f);
    EXPECT(r.st.map_scale > 0.0f);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float x0 = static_cast<float>(wr.x + wr.w / 2), y0 = static_cast<float>(wr.y + wr.h / 2);
    const float x1 = x0 + 40.0f, y1 = y0 + 40.0f;
    const float xs = x0 + 6.0f, ys = y0 + 4.0f;
    const auto drag = [&] {
        r.screen->map.band_step(ps, x0, y0, x1, y1, true, false, true);
        const bool band = r.st.area_band;
        const bool done = r.screen->map.band_step(ps, x0, y0, x1, y1, false, true, false);
        return band && done;
    };
    const auto tap = [&] {
        WidgetList wl;
        r.screen->map.layout(ps, wl, xs, ys);
        const Widget* w = find_widget(wl, book::kMapClientId);
        EXPECT(w != nullptr);
        if (w && w->on_click) w->on_click();
        const bool pending = r.st.area_click_pending;
        r.screen->map.band_step(ps, xs, ys, xs, ys, false, false, false);
        return pending;
    };
    // The layer on, then a card armed from the verb strip: the layer is off.
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on && (r.st.map_layers & 8u) != 0);
    r.st.book_open = true;
    r.st.book_cat = 1;
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0 + 2));   // Explore
    EXPECT_EQ(r.st.order_pending, 0x0C);
    EXPECT_EQ(ui::area_pick_mode(r.st.order_pending), 4);
    EXPECT(!r.st.lt_area_on);
    EXPECT_EQ(r.st.map_layers & 8u, 0u);
    // ... so the card's own band works, and the lieutenant's blocks stay.
    EXPECT(drag());
    EXPECT_EQ(lt_blocks(r, t.lead), 0);
    // The layer switched on over the card: a drag is the lieutenant's.
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    const std::vector<std::uint8_t> sel0 = r.st.area_sel;
    const bool staged0 = r.st.target_staged;
    const int tfc = r.st.target_fc, tfr = r.st.target_fr;
    EXPECT(drag());
    const int lit = lt_blocks(r, t.lead);
    EXPECT(lit > 0);
    EXPECT(r.st.area_sel == sel0);
    EXPECT(r.st.target_staged == staged0 && r.st.target_fc == tfc && r.st.target_fr == tfr);
    // A one-tile press is the same release: his block under it, not the card's.
    const float cx = r.st.map_cx, cy = r.st.map_cy;
    const int zoom = r.st.map_zoom;
    EXPECT(tap());
    EXPECT_EQ(lt_blocks(r, t.lead), lit - 1);
    EXPECT(r.st.area_sel == sel0);
    EXPECT(r.st.target_staged == staged0 && r.st.target_fc == tfc && r.st.target_fr == tfr);
    EXPECT(r.st.map_cx == cx && r.st.map_cy == cy && r.st.map_zoom == zoom);
    EXPECT(r.st.order_status.empty() || r.st.order_status == "Pick a target on the map.");
    // The pointer reads live there (the press acts).
    {
        WidgetList wl;
        r.screen->map.layout(ps, wl, xs, ys);
        const Widget* w = find_widget(wl, book::kMapClientId);
        EXPECT(w != nullptr && w->live);
    }
    // The layer off again: the lieutenant's blocks are no longer the pick's.
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(!r.st.lt_area_on);
    drag();
    EXPECT_EQ(lt_blocks(r, t.lead), lit - 1);
    // The same with a cell-mode card (mode 3) armed under the layer.
    EXPECT(press(r.screen->gang, ps, book::kTrayCancelId));
    r.st.book_cat = 2;
    EXPECT(press(r.screen->gang, ps, book::kVerbSlotId0 + 2));   // Extort
    EXPECT_EQ(ui::area_pick_mode(r.st.order_pending), 3);
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    const int lit3 = lt_blocks(r, t.lead);
    EXPECT(tap());
    EXPECT(lt_blocks(r, t.lead) != lit3);
    EXPECT(r.st.area_sel.empty());
    EXPECT(!r.st.target_staged);
}

// G10 (the bound): the search box holds as many characters as its record
// says. The Clipboard table's record +502 carries the count in its third
// word (0x62A1D0 hands a2[2] to the edit control's init 0x5FADD0 as the
// capacity +288; 0x5FB110 inserts only while the length +328 differs from
// it): 18 on the 640 rung (table 0x7A7BF0: 66 00 12 01 | 12 00 | A8 00) and 24
// on the 800 rung (0x7AC8E0: 7B 00 4F 01 | 18 00 | E0 00). R1's 32 was the
// recode's own number.
GOC_TEST(rev3_r6_g10_search_box_holds_the_records_count) {
    BookRig r("r6len");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    struct Size {
        int w, h;
        std::size_t max;
    };
    for (const Size z : {Size{640, 480, 18}, Size{800, 600, 24}, Size{1024, 768, 24}}) {
        Shot s(z.w, z.h);
        book::clipboard_close(r.bx());
        book::clipboard_open(r.bx());
        EXPECT(r.st.cb.open);
        if (!r.st.cb.open) return;
        EXPECT_EQ(ui::page_space(z.w, z.h).hi, z.max == 24);
        const auto type = [&](const std::string& t) {
            goc::platform::InputFrame in;
            in.text = t;
            ActionFrame act = ActionFrame::route(in);
            r.screen->key_input(s.fc, act, in, false);
        };
        type(std::string(z.max - 1, 'w'));
        EXPECT_EQ(r.st.cb.search.size(), z.max - 1);
        type("xyz");                              // one more fits, the rest is refused
        EXPECT_EQ(r.st.cb.search.size(), z.max);
        EXPECT(r.st.cb.search.back() == 'x');
        type(std::string(300, 'q'));
        EXPECT_EQ(r.st.cb.search.size(), z.max);
        // Backspace makes room for one again.
        goc::platform::InputFrame bk;
        bk.backspace = true;
        ActionFrame act = ActionFrame::route(bk);
        r.screen->key_input(s.fc, act, bk, false);
        EXPECT_EQ(r.st.cb.search.size(), z.max - 1);
        type("ab");
        EXPECT_EQ(r.st.cb.search.size(), z.max);
        EXPECT(r.st.cb.search.back() == 'a');
    }
    // The count is in characters, one byte each.  re-pin: the
    // box holds retail's Latin-1 bytes (the filter 0x5FB7A0 / off_7A5954), so
    // a typed U+00E9 goes in as the one byte 0xE9; it pinned R6's CHOICE of
    // keeping the UTF-8 sequence C3 A9 whole.
    {
        Shot s(640, 480);
        book::clipboard_close(r.bx());
        book::clipboard_open(r.bx());
        goc::platform::InputFrame in;
        in.text = std::string(17, 'w') + "\xC3\xA9" + "\xC3\xA9" + "x";
        ActionFrame act = ActionFrame::route(in);
        r.screen->key_input(s.fc, act, in, false);
        EXPECT(r.st.cb.search == std::string(17, 'w') + "\xE9");
    }
    EXPECT_EQ(book::clipboard_search_max(false), static_cast<std::size_t>(18));
    EXPECT_EQ(book::clipboard_search_max(true), static_cast<std::size_t>(24));
    EXPECT_EQ(book::kClipSearchMax, static_cast<std::size_t>(18));
}

// Leaving the Organizer shuts the Clipboard. Retail's leave (0x5E4500 exit
// state 7, the begin-week path) runs 0x50ED00(0): the Clipboard goes down,
// its edit control with it (0x5FA720), and the keyboard is free. The recode
// kept the Clipboard open across a close, so at the next week's book its
// search box still held the keyboard - and with every hotkey now held by
// the box, the section keys would have been dead from the first frame.
GOC_TEST(rev3_r6_leaving_the_book_shuts_the_clipboard) {
    BookRig r("r6leave");
    if (!r.load()) {
        std::printf(kSkipR6);
        return;
    }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const auto open_clipboard = [&] {
        r.st.open = true;
        book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
        book::clipboard_open(r.bx());
        return r.st.cb.open && r.st.cb.focus;
    };
    // The fold-corner close of the gang / map spread.
    EXPECT(open_clipboard());
    EXPECT(press(r.screen->chrome.tail(), ps, book::kCurlId));
    EXPECT(!r.st.open);
    EXPECT(!r.st.cb.open && !r.st.cb.focus);
    // Esc on the bare book (outside planning).
    EXPECT(open_clipboard());
    EXPECT(!r.world.planning());
    EXPECT(r.screen->cancel(goc::game::ModalLayer::Book));
    EXPECT(!r.st.open);
    EXPECT(!r.st.cb.open && !r.st.cb.focus);
    // The book up again: the section keys work from the first frame.
    r.st.open = true;
    {
        goc::platform::InputFrame in;
        in.keys = {Key::F2};
        ActionFrame act = ActionFrame::route(in);
        r.screen->key_input(s.fc, act, in, false);
    }
    EXPECT(r.st.left_mode == ui::BookLeft::Accountant);
    // A curl that only returns from a sub-page is not a leave: the Clipboard
    // stays (it lies over the accountant page too).
    EXPECT(open_clipboard());
    book::set_pages(r.st, r.confirm, ui::BookLeft::Accountant, ui::BookRight::Map);
    EXPECT(press(r.screen->chrome.tail(), ps, book::kCurlId));
    EXPECT(r.st.open && r.st.left_mode == ui::BookLeft::Gang);
    EXPECT(r.st.cb.open);
}
