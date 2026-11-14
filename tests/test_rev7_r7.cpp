// The Book and Clipboard differences found, and the
// street view's leftovers, read from retail (static:
// Each test names the functions). The book rig is R1's
// (tests/rev3_rig.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/ui/area_band.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/book_tables.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "game/ui/watch_windows.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ActionFrame;
using goc::game::ui::PageSpace;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace r7 {

constexpr const char* kSkipR7 = "  (no install - skip)\n";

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

// One typed key through the router and the book's key pass.
void type_key(BookRig& r, Shot& s, const std::string& t) {
    goc::platform::InputFrame in;
    in.text = t;
    ActionFrame act = ActionFrame::route(in);
    r.screen->key_input(s.fc, act, in, false);
}

// A lieutenant row and a hood of his team, the gang / map spread up on them
// (R6's stage_crew).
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

// The card lieutenant's allocated blocks.
int lt_blocks(const BookRig& r, std::size_t lead) {
    const std::vector<std::uint8_t>* g =
        r.world.lieutenant_area(static_cast<std::uint32_t>(lead) + 1);
    int n = 0;
    if (g)
        for (const std::uint8_t v : *g) n += v ? 1 : 0;
    return n;
}

// The chrome tail's widget ids in [lo, hi].
std::vector<int> tail_ids(BookRig& r, const PageSpace& ps, int lo, int hi) {
    WidgetList wl;
    r.screen->chrome.tail().layout(ps, wl);
    std::vector<int> ids;
    for (const Widget& w : wl.widgets())
        if (w.id >= lo && w.id <= hi) ids.push_back(w.id);
    return ids;
}

// A drag on the book map from (x0,y0) to (x1,y1): the latch frame, then the
// release (MapPage::band_step as BookScreen::input runs it).
void drag(BookRig& r, const PageSpace& ps, float x0, float y0, float x1, float y1) {
    r.screen->map.band_step(ps, x0, y0, x1, y1, true, false, true);
    r.screen->map.band_step(ps, x0, y0, x1, y1, false, true, false);
}

}  // namespace r7
using namespace r7;

// Item 1: the team keys 1-8 and C / H / V / W are 0x593080's per-view switch
// on the left view (this+276). The byte array is the DirectInput key state
// (0x8FCC10 + scan code: F1 0x3B -> 0x8FCC4B, 1 0x02 -> 0x8FCC12, C 0x2E ->
// 0x8FCC3E, H 0x23 -> 0x8FCC33, V 0x2F -> 0x8FCC3F, W 0x11 -> 0x8FCC21).
//  - view 3 (gang) / view 10 (Resources): key n -> 709 + n while n < the
//    lieutenant count (+312) and n is not the page's pick (+316 / +15172);
//    C -> 230, H -> 739, V -> 740, W -> 741;
//  - views 7 / 8 (Accountant / Lawyer): C -> 230 and V -> 740 only;
//  - any other view: nothing.
// The recode took 1-8 on every page but the vault (clamping an absent row to
// the last), H as "open the Hoods page" and V and W both as Weapons.
GOC_TEST(rev7_r7_organizer_keys_follow_the_view_switch) {
    BookRig r("r7keys");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    Shot s(640, 480);
    std::printf("  roster rows %zu\n", r.st.roster.size());
    EXPECT(r.st.roster.size() >= 3);
    if (r.st.roster.size() < 3) return;
    // A roster of fewer than eight leaves the key past it to test.
    while (r.st.roster.size() > 7) r.st.roster.pop_back();
    // Views with no arm for any of them: the selection and the spread stay.
    struct Pages {
        ui::BookLeft left;
        ui::BookRight right;
    };
    for (const Pages pg : {Pages{ui::BookLeft::Map, ui::BookRight::Map},
                           Pages{ui::BookLeft::Graphs, ui::BookRight::Graphs},
                           Pages{ui::BookLeft::Diplomacy, ui::BookRight::Diplomacy},
                           Pages{ui::BookLeft::Accountant, ui::BookRight::Map},
                           Pages{ui::BookLeft::Lawyer, ui::BookRight::Map}}) {
        book::set_pages(r.st, r.confirm, pg.left, pg.right, true);
        r.st.roster_sel = 0;
        for (const char* k : {"2", "3", "h", "w"}) {
            type_key(r, s, k);
            EXPECT_EQ(r.st.roster_sel, 0);
            EXPECT(r.st.left_mode == pg.left);
            EXPECT(r.st.right_mode == pg.right);
        }
    }
    // The gang page: a key past the roster does nothing (no clamp to the
    // last row); the key of the selected tab does nothing (the team row's
    // sheet stays up); another live tab selects as its press does.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    r.st.roster_sel = 0;
    type_key(r, s, "8");
    EXPECT_EQ(r.st.roster_sel, 0);
    r.st.team_sel = 12345;
    type_key(r, s, "1");
    EXPECT_EQ(r.st.team_sel, std::size_t{12345});
    type_key(r, s, "2");
    EXPECT_EQ(r.st.roster_sel, 1);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    // H is the Pool bookmark 739: the Hoods page, and again the restore
    // (the restore target is the recode's stash; set it for the test).
    r.st.prev_right = ui::BookRight::Map;
    type_key(r, s, "h");
    EXPECT(r.st.right_mode == ui::BookRight::Hoods);
    type_key(r, s, "H");
    EXPECT(r.st.right_mode == ui::BookRight::Map);
    // V is 740 (vehicles), W 741 (weapons).
    type_key(r, s, "v");
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT_EQ(r.st.res_section, book::BookState::kResSectionVehicles);
    // On Resources (view 10) the team keys select too.
    type_key(r, s, "3");
    EXPECT_EQ(r.st.roster_sel, 2);
    type_key(r, s, "w");
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT_EQ(r.st.res_section, book::BookState::kResSectionWeapons);
    // The Accountant (view 7): V opens his vehicles (+15184 = 1, 0x5E84B0).
    book::set_pages(r.st, r.confirm, ui::BookLeft::Accountant, ui::BookRight::Map);
    type_key(r, s, "v");
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT_EQ(r.st.res_section, book::BookState::kResSectionVehicles);
    EXPECT_EQ(r.st.res_target, 1);
}

// Item 1 (the bookmarks the keys reach): each left page's handler has its own
// arms for the spine bookmarks 739 / 740 / 741 (states +15068 / 69 / 70).
//  - gang 0x5E5E70: all three;
//  - Accountant 0x5E84B0: 740 only (+15184 = 1, the accountant's vehicles);
//  - Lawyer 0x5E8D70: 740 only (+15184 = 2, the lawyer's vehicles);
//  - Resources 0x5E98F0: 739 unlit -> setMode(3,2) + 0x4181C0 (the gang page
//    with the Hoods page), lit -> nothing; 740 / 741 lit -> setMode(1,1);
//  - City Maps 0x5E52D0, the target map 0x5E5920, Diplomacy 0x5ECBA0, the
//    graphs 0x5EB900, the paper 0x5EB600: none.
// The recode laid the three out on every page, with the gang page's arms.
GOC_TEST(rev7_r7_bookmarks_follow_each_pages_handler) {
    BookRig r("r7bm");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    const PageSpace ps = ui::page_space(640, 480);
    const auto bms = [&] { return tail_ids(r, ps, book::kBmPoolId, book::kBmWpnId); };
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    EXPECT_EQ(bms().size(), std::size_t{3});
    book::set_pages(r.st, r.confirm, ui::BookLeft::Accountant, ui::BookRight::Map, true);
    EXPECT((bms() == std::vector<int>{book::kBmVehId}));
    book::set_pages(r.st, r.confirm, ui::BookLeft::Lawyer, ui::BookRight::Map, true);
    EXPECT((bms() == std::vector<int>{book::kBmVehId}));
    for (const ui::BookLeft l : {ui::BookLeft::Map, ui::BookLeft::Graphs, ui::BookLeft::Diplomacy}) {
        book::set_pages(r.st, r.confirm, l, ui::BookRight::Map, true);
        EXPECT(bms().empty());
    }
    // The lawyer's 740 opens the lawyer's vehicles.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Lawyer, ui::BookRight::Map, true);
    EXPECT(press(r.screen->chrome.tail(), ps, book::kBmVehId));
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT_EQ(r.st.res_section, book::BookState::kResSectionVehicles);
    EXPECT_EQ(r.st.res_target, 2);
    // On Resources the Pool goes to the gang page with the Hoods page.
    EXPECT(press(r.screen->chrome.tail(), ps, book::kBmPoolId));
    EXPECT(r.st.left_mode == ui::BookLeft::Gang);
    EXPECT(r.st.right_mode == ui::BookRight::Hoods);
    // From the gang page into the vehicles, then the lit 740 on Resources
    // restores both halves (setMode(1,1)): the gang page is back on the left.
    book::set_pages(r.st, r.confirm, ui::BookLeft::Gang, ui::BookRight::Map);
    r.st.prev_right = ui::BookRight::Map;   // the recode's restore stash
    EXPECT(press(r.screen->chrome.tail(), ps, book::kBmVehId));
    EXPECT(r.st.left_mode == ui::BookLeft::Resources);
    EXPECT(press(r.screen->chrome.tail(), ps, book::kBmVehId));
    EXPECT(r.st.left_mode == ui::BookLeft::Gang);
    EXPECT(r.st.right_mode == ui::BookRight::Map);
}

// Item 2: a plain press on the book's city map (nothing armed, the
// Lieutenant's Area layer off) neither recentres the map nor moves the world
// camera. Retail's map children: the Rooftop child 0x754E30 runs 0x754420 on
// a client press (the name chip 0x754570 for 4 s, the two-click business
// panel 0x752BD0) and 0x7564E0, which acts for the pick modes 1 / 5 / 2; the
// City Plan child 0x4EC770 shows the block label 0x4EC3D0. Neither calls a
// scroll (vt+116) from the client press. The recode recentred the book map
// on the press and flew the street camera there.
GOC_TEST(rev7_r7_plain_press_on_the_book_map_moves_nothing) {
    BookRig r("r7plain");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipR7);
        return;
    }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    r.screen->map.draw(paint, -1.0f, -1.0f);   // the tile cache
    EXPECT(r.st.map_scale > 0.0f);
    EXPECT(!r.st.lt_area_on && r.st.order_pending < 0);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    for (const int level : {ui::kBookMapPlanLevel, ui::kBookMapRoofLevel}) {
        r.st.map_zoom = level;
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const float cx = r.st.map_cx, cy = r.st.map_cy;
        const float x = static_cast<float>(wr.x + wr.w / 2 + 50);
        const float y = static_cast<float>(wr.y + wr.h / 2 + 30);
        EXPECT(r.screen->click(s.fc, x, y));
        r.screen->map.draw(paint, -1.0f, -1.0f);
        std::printf("  level %d: centre (%.1f,%.1f) -> (%.1f,%.1f)\n", level, cx, cy,
                    r.st.map_cx, r.st.map_cy);
        EXPECT(r.st.map_cx == cx && r.st.map_cy == cy);
        EXPECT_EQ(r.st.map_zoom, level);
    }
}

// Item 3 (a): switching the Lieutenant's Area layer off over an area card
// leaves the card's band dead until the card is armed again. Retail: the
// layer's off message {0x800000, 8} (0x759DA0 / City Plan 0x4F03E0) clears
// layer 8 with +480 / +476 / +432, and +432 is the band's enable, which only
// the pick-mode message of an arm (modes 3 / 4 / 7) sets again; with it 0
// 0x755DA0 anchors no band, and the press 0x7564E0 does nothing for the area
// modes. The recode gave the card its band back when the layer went off.
GOC_TEST(rev7_r7_layer_off_leaves_the_area_cards_band_dead) {
    BookRig r("r7deadband");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipR7);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    constexpr int kArea = 0x0E;   // an area page (pick mode 4)
    EXPECT_EQ(ui::area_pick_mode(kArea), 4);
    r.st.map_zoom = ui::kBookMapRoofLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float x0 = static_cast<float>(wr.x + 20), y0 = static_cast<float>(wr.y + 20);
    const float x1 = static_cast<float>(wr.x + wr.w - 20),
                y1 = static_cast<float>(wr.y + wr.h - 20);
    const auto arm = [&] {
        book::arm_job_card(r.st, kArea);
        r.st.target_staged = false;   // a fresh card (the verb pick)
        r.st.area_sel.clear();
    };
    // Control: armed, the drag stages the card's area.
    arm();
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(r.st.target_staged);
    // The layer on over the card, then off again: the band is dead.
    arm();
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(!r.st.lt_area_on);
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(!r.st.target_staged);
    EXPECT(r.st.area_sel.empty());
    // A press (a one-tile pick) does nothing either.
    EXPECT(r.screen->click(s.fc, x0, y0));
    r.screen->map.band_step(ps, x0, y0, x0, y0, false, false, false);
    EXPECT(!r.st.target_staged);
    // The same with 791 (clear all) in place of the 783 toggle.
    arm();
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(press(r.screen->map, ps, book::kMapClearId));
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(!r.st.target_staged);
    // Armed again: the band is back.
    arm();
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(r.st.target_staged);
}

// Item 3 (b): with the layer on and no lieutenant on the card (+480 null) no
// band opens at all: the draw 0x756FE0 (L317-331) clears +432 whenever the
// layer is on without +480, the card's enable with it. Gave a
// non-lieutenant card its own band back under the layer.
GOC_TEST(rev7_r7_layer_without_a_lieutenant_opens_no_band) {
    BookRig r("r7nolt");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipR7);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    constexpr int kArea = 0x0E;
    r.st.map_zoom = ui::kBookMapRoofLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float x0 = static_cast<float>(wr.x + 20), y0 = static_cast<float>(wr.y + 20);
    const float x1 = static_cast<float>(wr.x + wr.w - 20),
                y1 = static_cast<float>(wr.y + wr.h - 20);
    const auto arm = [&] {
        book::arm_job_card(r.st, kArea);
        r.st.target_staged = false;
        r.st.area_sel.clear();
    };
    // The card's lieutenant is no longer one the layer resolves (killed while
    // the book is up): the layer has no +480.
    r.ent(t.lead).alive = false;
    arm();
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(r.st.target_staged);   // control: the card has its band
    arm();
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    drag(r, ps, x0, y0, x1, y1);
    EXPECT(!r.st.target_staged);
    EXPECT(r.st.area_sel.empty());
    EXPECT(r.screen->click(s.fc, x0, y0));
    r.screen->map.band_step(ps, x0, y0, x0, y0, false, false, false);
    EXPECT(!r.st.target_staged);
}

// Item 3 (c): the layer on over a single-location card (pick mode 1): the
// press both stages the card's target (0x7564E0, mode 1) and, the band being
// enabled by the layer (+432, 0x756FE0), anchors a one-tile band that the
// release 0x755FF0 applies to the lieutenant's blocks. The recode staged the
// target and left the block alone.
GOC_TEST(rev7_r7_layer_over_a_single_card_stages_and_toggles) {
    BookRig r("r7single");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipR7);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    const int kind = static_cast<int>(OrderKind::GoTo);
    EXPECT_EQ(ui::area_pick_mode(kind), 0);
    r.st.map_zoom = ui::kBookMapRoofLevel;   // a ground pick stages at Rooftop
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float xs = static_cast<float>(wr.x + wr.w / 2) + 6.0f;
    const float ys = static_cast<float>(wr.y + wr.h / 2) + 4.0f;
    book::arm_job_card(r.st, kind);
    r.st.target_staged = false;
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    const int before = lt_blocks(r, t.lead);
    EXPECT(r.screen->click(s.fc, xs, ys));
    EXPECT(r.st.target_staged);
    EXPECT(r.st.area_click_pending);
    EXPECT_EQ(lt_blocks(r, t.lead), before);   // nothing until the release
    r.screen->map.band_step(ps, xs, ys, xs, ys, false, false, false);
    EXPECT(!r.st.area_click_pending);
    std::printf("  lieutenant blocks %d -> %d\n", before, lt_blocks(r, t.lead));
    EXPECT(lt_blocks(r, t.lead) != before);
    EXPECT(r.st.target_staged);
    EXPECT_EQ(r.st.order_pending, kind);
}

// Item 4: the Clipboard's search box is retail's edit window: the factory
// 0x62A1D0 opens it at the record's (x, y - 3) on the 640 rung ((x, y) plus
// the book's origin on the 800 rung), and the edit init 0x5FADD0 then sets its
// size from the page font (+344 = mgmt+17908): width = the measure 0x6A31E0
// of `count` 'W's (+88 = +304), height = the font's line height (+92 = +308,
// 0x6A3260). The record is {102, 274, 18, 168} / {123, 335, 24, 224}; Font.spr
// 'W' advances 10 (9 + the CText spacing 1) on both rungs, the line heights
// are 15 / 21: 180 x 15 at (102, 271), 240 x 21 at
// (123, 335). The recode painted 168 x 18 / 224 x 24 at (x, y): the count read
// as the height.
GOC_TEST(rev7_r7_search_band_is_the_edit_windows_size) {
    BookRig r("r7band");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open);
    if (!r.st.cb.open) return;
    struct Size {
        int w, h;
    };
    for (const Size z : {Size{640, 480}, Size{800, 600}, Size{1024, 768}}) {
        const PageSpace ps = ui::page_space(z.w, z.h);
        WidgetList wl;
        r.screen->gang.layout(ps, wl);
        const Widget* w = find_widget(wl, book::kClipSearchId);
        EXPECT(w != nullptr);
        if (!w) continue;
        const ui::B b{102, 271, 123, 335};
        std::printf("  %dx%d: (%d,%d) %dx%d\n", z.w, z.h, w->rect.x, w->rect.y, w->rect.w,
                    w->rect.h);
        EXPECT_EQ(w->rect.x, ps.BX(b));
        EXPECT_EQ(w->rect.y, ps.BY(b));
        EXPECT_EQ(w->rect.w, static_cast<int>((ps.hi ? 240.0f : 180.0f) * ps.s));
        EXPECT_EQ(w->rect.h, static_cast<int>((ps.hi ? 21.0f : 15.0f) * ps.s));
    }
}

// Item 5: a team row pressed with a job card up sets the card's person and
// nothing else (0x5E5E70 ids 121-129 -> 0x5B6900(1): +11820 = the row's
// person, every time). The recode toggled: a second press on the same row
// took him off the card.
GOC_TEST(rev7_r7_team_row_on_a_card_only_sets) {
    BookRig r("r7row");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(OrderKind::Patrol);
    int row = -1;
    for (int i = 0; i < 9 && row < 0; ++i) {
        r.st.order_pref = SIZE_MAX;
        if (!press(r.screen->gang, ps, book::kTeamRowId0 + i)) break;
        if (r.st.order_pref == t.hood) row = i;
    }
    EXPECT(row >= 0);
    if (row < 0) return;
    EXPECT(press(r.screen->gang, ps, book::kTeamRowId0 + row));
    EXPECT_EQ(r.st.order_pref, t.hood);
    EXPECT(press(r.screen->gang, ps, book::kTeamRowId0 + row));
    EXPECT_EQ(r.st.order_pref, t.hood);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
}

// Item 6 (REJECTED as retail's own behaviour, pinned): a roster tab pressed
// with a job card up. Retail 0x5EE200 selects the lieutenant (+316), runs
// 0x417780(1) on him (his team list back, the selected row's flag +32 down:
// the hood sheet closes), then 0x5B68C0: with the card armed (+11724,
// +11828) 0x5B6900(0) re-derives the card's person from that row flag - now
// down - so +11820 = nobody, and the card stays armed. The recode's "both
// picks cleared, the card kept" is that result.
GOC_TEST(rev7_r7_roster_tab_on_a_card_rederives_nobody) {
    BookRig r("r7tab");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    const Crew t = stage_crew(r);
    EXPECT(t.ok());
    if (!t.ok() || r.st.roster.size() < 2) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.st.book_open = true;
    book::arm_job_card(r.st, static_cast<int>(OrderKind::Patrol));
    r.st.order_pref = t.hood;
    r.st.team_sel = t.hood;
    const int other = t.row == 0 ? 1 : 0;
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + other));
    EXPECT_EQ(r.st.roster_sel, other);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT_EQ(r.st.order_pending, static_cast<int>(OrderKind::Patrol));
}

// Item 7: the Clipboard's bare plate denies. Its hit test 0x5903D0 ends on
// the plate (0x408EF9) returning 9, and the cursor pick 0x5FF080 turns 9 into
// the deny cursor (a2 < 100, not 10). The recode reported the plate live.
GOC_TEST(rev7_r7_clipboard_bare_plate_is_dead_paper) {
    BookRig r("r7plate");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open);
    if (!r.st.cb.open) return;
    WidgetList gl, tl, tb;
    r.screen->gang.layout(ps, gl);
    r.screen->chrome.tail().layout(ps, tl);
    r.screen->chrome.tabs().layout(ps, tb);
    const Widget* plate = find_widget(gl, book::kClipBackId);
    EXPECT(plate != nullptr);
    if (!plate) return;
    int bare = 0, deny = 0;
    for (int y = plate->rect.y; y < plate->rect.y + plate->rect.h; y += 3)
        for (int x = plate->rect.x; x < plate->rect.x + plate->rect.w; x += 3) {
            const Widget* g = gl.at(x, y);
            if (!g || g->id != book::kClipBackId || tl.at(x, y) || tb.at(x, y)) continue;
            ++bare;
            if (r.screen->hit(s.fc, static_cast<float>(x), static_cast<float>(y)) == 9) ++deny;
        }
    std::printf("  bare plate points %d, deny %d\n", bare, deny);
    EXPECT(bare > 0);
    EXPECT_EQ(deny, bare);
}

// Item 8: what the search box takes. Its key loop 0x5FAAF0 passes a byte
// > 0x1F through the filter 0x5FB7A0, which (mode 0, the Clipboard's) keeps
// it only if it is in the string at off_7A5954 (0x7A59A0): a-z, space, A-Z,
// 0-9, the Latin-1 letters 0xC0-0xFF and , . ? ! " £ $ % & * ( ) [ ] + - # > < /
// - and inserts it as one byte (0x5FB110). The recode kept any UTF-8
// sequence whole (a CHOICE of R6's). Now typed UTF-8 folds to Latin-1 and the
// set is retail's: é is one byte, € and ~ @ _ are refused.
GOC_TEST(rev7_r7_search_box_takes_retails_characters) {
    BookRig r("r7chars");
    if (!r.load()) {
        std::printf(kSkipR7);
        return;
    }
    Shot s(640, 480);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open && r.st.cb.focus);
    if (!r.st.cb.open) return;
    type_key(r, s, std::string("a\xC2\xA3\xC3\xA9\xE2\x82\xAC~@_ Z9,.?!\""));
    EXPECT(r.st.cb.search == std::string("a\xA3\xE9 Z9,.?!\""));
    book::clipboard_close(r.bx());
    book::clipboard_open(r.bx());
    type_key(r, s, std::string("$%&*()[]+-#></`^{}|\\=;:'\x7F"));
    EXPECT(r.st.cb.search == std::string("$%&*()[]+-#></"));
    // Bytes below 0x20 never go in (0x5FAAF0: > 0x1F); Backspace is its own
    // path (case 8).
    book::clipboard_close(r.bx());
    book::clipboard_open(r.bx());
    type_key(r, s, std::string("\x01\x07\x09\x1F") + "b");
    EXPECT(r.st.cb.search == "b");
    // Each case on its own: e-acute is the byte 0xE9, the pound sign 0xA3;
    // the euro (U+20AC, past U+00FF) and the tilde are refused.
    book::clipboard_close(r.bx());
    book::clipboard_open(r.bx());
    type_key(r, s, "\xC3\xA9");
    EXPECT(r.st.cb.search == "\xE9");
    type_key(r, s, "\xC2\xA3");
    EXPECT(r.st.cb.search == "\xE9\xA3");
    type_key(r, s, "\xE2\x82\xAC");
    EXPECT(r.st.cb.search == "\xE9\xA3");
    type_key(r, s, "~");
    EXPECT(r.st.cb.search == "\xE9\xA3");
    EXPECT_EQ(r.st.cb.search.size(), std::size_t{2});
    // A Latin-1 letter is one byte of the 18, and the 18 still bound the box.
    book::clipboard_close(r.bx());
    book::clipboard_open(r.bx());
    type_key(r, s, std::string(17, 'w') + "\xC3\xA9\xC3\xA9x");
    EXPECT(r.st.cb.search == std::string(17, 'w') + "\xE9");
    book::clipboard_close(r.bx());
    book::clipboard_open(r.bx());
    type_key(r, s, std::string(30, 'a'));
    EXPECT_EQ(r.st.cb.search.size(), book::kClipSearchMax);
}

// Item 10: the flip badge. Retail paints WindowIcons (dword_80CA24) frame 79
// right after the compose whenever the view is flipped, at the sprite's own
// hotspot (0x6A0820 adds the frame's +4 / +6):
//  - the street draw 0x7074E0 (L58-62, @0x7075AB-0x7075E7): x = the client
//    x (+0xB8) + the window's OUTER width (0x738490) - w(79) - 10, y = the
//    client y (+0xBC, under the title and the strip) + 5;
//  - the watch window draw 0x4A8D10 (L40-47): x = the view x (this[46]) +
//    its client width - w(79) - 10, y = the view y (this[47], below the
//    strip) + 5.
// Both clip to the window (this+168 / this+42). The recode drew no badge.
namespace r7 {
// The opaque pixels of `spr` placed at (x, y) that `fb` shows in its colours.
int badge_hits(const goc::present::Framebuffer& fb, const goc::assets::Sprite& spr, int x,
               int y, int& opaque) {
    int hits = 0;
    opaque = 0;
    for (int r = 0; r < spr.h; ++r)
        for (int c = 0; c < spr.w; ++c) {
            const goc::assets::Rgba p = spr.pixels[static_cast<std::size_t>(r) * spr.w + c];
            if (p.a == 0) continue;
            ++opaque;
            const int px = x + c, py = y + r;
            if (px < 0 || py < 0 || px >= fb.w || py >= fb.h) continue;
            const goc::assets::Rgba q = fb.px[static_cast<std::size_t>(py) * fb.w + px];
            if (q.r == p.r && q.g == p.g && q.b == p.b) ++hits;
        }
    return hits;
}
}  // namespace r7

GOC_TEST(rev7_r7_flip_badge_on_the_street_and_the_watch_window) {
    BookRig r("r7badge");
    if (!r.load() || !r.session->view || !r.world.grid() || !r.assets.winicons_bank ||
        r.assets.winicons_bank->size() <= 79) {
        std::printf(kSkipR7);
        return;
    }
    const goc::assets::Sprite& b = (*r.assets.winicons_bank)[79];
    std::printf("  WindowIcons fr79: %dx%d hot (%d,%d)\n", b.w, b.h, b.hotspot_x, b.hotspot_y);
    // The street, 1024 x 768 at chrome scale 1: client (4, 45), outer width
    // 1024.
    goc::game::ui::RooftopWindow rooftop{r.assets};
    goc::game::ui::CityPlanWindow city_plan{r.assets};
    goc::game::ui::StreetScreen street{r.world, *r.wq, r.assets, rooftop, city_plan};
    street.view = r.session->view.get();
    goc::present::Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    float vx = 0.0f, vy = 0.0f;
    goc::present::IsoView::cell_centre_view(100, 80, vx, vy);
    cam.set_focus(vx, vy);
    const int sx = 4 + 1024 - b.w - 10 + b.hotspot_x, sy = 45 + 5 + b.hotspot_y;
    int opaque = 0;
    street.draw(fc);
    const int plain = badge_hits(fb, b, sx, sy, opaque);
    cam.set_flipped(true);
    street.draw(fc);
    const int flipped = badge_hits(fb, b, sx, sy, opaque);
    std::printf("  street badge at (%d,%d): %d / %d px plain, %d / %d flipped\n", sx, sy, plain,
                opaque, flipped, opaque);
    EXPECT(opaque > 0);
    EXPECT_EQ(flipped, opaque);
    EXPECT(plain < opaque);
    // A watch window on a man with a building at col - 1 (0x4A9380 flips it).
    const goc::core::CityGrid& g = *r.world.grid();
    const auto built = [&](int c, int rr) {
        const goc::core::Cell* cell =
            g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(rr));
        return cell != nullptr && cell->type != 0;
    };
    int wc = -1, wr = -1;
    for (int rr = 3; rr < static_cast<int>(g.fine_height()) - 3 && wc < 0; ++rr)
        for (int c = 3; c < static_cast<int>(g.fine_width()) - 3 && wc < 0; ++c)
            if (!built(c, rr) && built(c - 1, rr) && !built(c + 1, rr) && !built(c, rr + 1) &&
                !built(c, rr - 1)) {
                wc = c;
                wr = rr;
            }
    std::size_t man = SIZE_MAX;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].on_map()) man = i;
    EXPECT(wc >= 0 && man != SIZE_MAX);
    if (wc < 0 || man == SIZE_MAX) return;
    goc::core::Entity& e = r.ent(man);
    e.fine_col = static_cast<std::uint16_t>(wc);
    e.fine_row = static_cast<std::uint16_t>(wr);
    e.sub_x = 48;
    e.sub_y = 48;
    goc::game::ui::WatchWindows ww(r.world, r.assets, *r.wq, r.session->view);
    EXPECT(ww.open(static_cast<std::uint32_t>(man) + 1, 1024, 768, 1));
    if (ww.wins.empty()) return;
    cam.set_flipped(false);
    fb.px.assign(fb.px.size(), goc::assets::Rgba{0, 0, 0, 255});
    ww.draw(fc);
    EXPECT(ww.wins[0].flipped);
    const goc::game::ui::WatchWin& w = ww.wins[0];
    const int vx0 = static_cast<int>(w.x) + 4;
    const int vy0 = static_cast<int>(w.y) + 21 + goc::game::ui::WatchWindows::kStripH;
    const int wx = vx0 + w.cw - b.w - 10 + b.hotspot_x, wy = vy0 + 5 + b.hotspot_y;
    const int watch = badge_hits(fb, b, wx, wy, opaque);
    std::printf("  watch window client %dx%d at (%d,%d): badge at (%d,%d) %d / %d px\n", w.cw,
                w.ch, vx0, vy0, wx, wy, watch, opaque);
    EXPECT_EQ(watch, opaque);
}
