// (2026-11-14): follow-ups -d.
//
//  a. The book map's plain press: the City Plan block label, the Rooftop name
//     chip and the business popup (0x4EC3D0, 0x754420, 0x754570, 0x752BD0).
//  b. The job card's people spinner: retail's +11706 / +11824 (0x5B6900,
//     0x5B6AE0, 0x5B1D70, 0x5B10E0, 0x5B1600, 0x5B5340).
//  c. A team-row press with no job card: no row under a hood's sheet takes a
//     press; widget 107 takes the sheet down (0x58F810, 0x5E5E70, 0x417780).
//  d. The watch window's follow step asks the position of the car this[86]
//     rides in when its goal is (10, 2) (0x4A9DA0 / 0x4A9380 L69-L81).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/orders/orders.h"
#include "game/cell_info.h"
#include "game/frame_context.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/spread_chrome.h"
#include "game/ui/book_map.h"
#include "game/ui/book_layout.h"
#include "game/ui/watch_windows.h"
#include "present/camera/camera.h"
#include "present/views/city_plan_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using goc::game::ui::PageSpace;
using goc::present::Camera;
using goc::present::Framebuffer;
using rev3::press;

namespace {

// A tag-28 lieutenant row with `n` of the human gang's hoods on his team, the
// gang / map spread up on him. Returns the hoods (empty = no fixture).
std::vector<std::size_t> u6_stage_team(rev3::BookRig& r, std::size_t n) {
    std::vector<std::size_t> hoods;
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return hoods;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size(); ++i) {
        goc::core::Entity& e = r.ent(i);
        if (e.kind != goc::core::EntityKind::Person || i == lead) continue;
        if (e.crew_leader_index1 == static_cast<std::uint32_t>(lead) + 1)
            e.crew_leader_index1 = 0;   // only the staged hoods on his team
    }
    for (std::size_t i = 0; i < all.size() && hoods.size() < n; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != lead) {
            r.ent(i).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
            hoods.push_back(i);
        }
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.st.right_mode = goc::game::ui::BookRight::Map;
    return hoods;
}

bool u6_laid_out(const book::GangPage& page, const PageSpace& ps, int id) {
    goc::game::ui::WidgetList wl;
    page.layout(ps, wl);
    return rev3::find_widget(wl, id) != nullptr;
}

goc::core::Entity u6_person(std::uint8_t tag) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = tag;
    e.alive = true;
    return e;
}

}  // namespace

// ---- the watch window follows the car this[86] rides in ----------

// 0x4A9DA0: this[86] = a 28 himself, a 29 his +0xBC, a 31 himself when his
// own +0xC0 head, else his +0xBC, any other tag none. 0x4A9380 L69-L81: the
// position asked is this[86]'s +0x154 car's while this[86] is alive and its
// goal is (10, 2) (riding hidden); otherwise the watched man's own.
GOC_TEST(u6_watch_follow_target_rule) {
    using goc::game::ui::WatchWindows;
    using goc::core::Entity;
    std::vector<Entity> all;
    all.push_back(u6_person(28));   // 0 boss, rides car 6
    all.push_back(u6_person(29));   // 1 hood of 0 (+0xBC), on foot
    all.push_back(u6_person(29));   // 2 hood with no leader, aboard car 6
    all.push_back(u6_person(31));   // 3 lieutenant under 0, +0xBC = 0
    all.push_back(u6_person(31));   // 4 lieutenant, own head, rides car 7
    all.push_back(u6_person(16));   // 5 civilian, aboard car 7
    Entity car;
    car.kind = goc::core::EntityKind::Vehicle;
    all.push_back(car);             // 6
    all.push_back(car);             // 7
    all[0].aboard = true;
    all[0].vehicle_index1 = 7;
    all[1].squad_leader1 = 1;
    all[2].aboard = true;
    all[2].vehicle_index1 = 7;
    all[3].crew_leader_index1 = 1;  // his +0xC0 head is the boss
    all[3].squad_leader1 = 1;
    all[4].aboard = true;
    all[4].vehicle_index1 = 8;
    all[5].aboard = true;
    all[5].vehicle_index1 = 8;
    EXPECT_EQ(WatchWindows::follow_target(all, 0), std::size_t{6});   // 28 riding
    EXPECT_EQ(WatchWindows::follow_target(all, 1), std::size_t{6});   // 29: his leader's car
    EXPECT_EQ(WatchWindows::follow_target(all, 2), std::size_t{2});   // 29, no +0xBC
    EXPECT_EQ(WatchWindows::follow_target(all, 3), std::size_t{6});   // 31 under a head: +0xBC
    EXPECT_EQ(WatchWindows::follow_target(all, 4), std::size_t{7});   // 31, own head
    EXPECT_EQ(WatchWindows::follow_target(all, 5), std::size_t{5});   // other tag: none
    // Not riding (goal not (10, 2)): his own position.
    all[0].aboard = false;
    EXPECT_EQ(WatchWindows::follow_target(all, 0), std::size_t{0});
    EXPECT_EQ(WatchWindows::follow_target(all, 1), std::size_t{1});
    // this[86] not in the normal state ((+0x24 & 0x38000000) != 0): none.
    all[0].aboard = true;
    all[0].alive = false;
    EXPECT_EQ(WatchWindows::follow_target(all, 1), std::size_t{1});
    // A 31 with no +0xBC under another head: none.
    all[3].squad_leader1 = 0;
    EXPECT_EQ(WatchWindows::follow_target(all, 3), std::size_t{3});
}

// Through the window's draw (Scene1): a hood standing in open street whose
// leader rides a car parked with a building at its col - 1 shows the flipped
// view (the car's cell decides); on the unfixed code his own open cell kept
// the flag at 0. A car with a building at col + 1 unflips it.
GOC_TEST(u6_watch_window_flips_from_the_car_his_leader_rides) {
    rev3::BookRig rig("u6_watch_car");
    if (!rig.load() || !rig.session->view || !rig.world.grid()) {
        std::puts("  [skip] no GOG install");
        return;
    }
    const goc::core::CityGrid& g = *rig.world.grid();
    const auto built = [&](int c, int r) {
        const goc::core::Cell* cell =
            g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return cell != nullptr && cell->type != 0;
    };
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    int wc = -1, wr = -1, ec = -1, er = -1, nc = -1, nr = -1;
    for (int r = 3; r < fh - 3; ++r)
        for (int c = 3; c < fw - 3; ++c) {
            if (built(c, r)) continue;
            const bool w = built(c - 1, r), e = built(c + 1, r), s = built(c, r + 1),
                       n = built(c, r - 1);
            if (w && !e && !s && !n && wc < 0) {
                wc = c;
                wr = r;
            }
            if (e && !w && !s && !n && ec < 0) {
                ec = c;
                er = r;
            }
            if (!w && !e && !s && !n && !built(c - 2, r) && !built(c + 2, r) &&
                !built(c, r + 2) && !built(c, r - 2) && nc < 0) {
                nc = c;
                nr = r;
            }
        }
    EXPECT(wc >= 0 && ec >= 0 && nc >= 0);
    if (wc < 0 || ec < 0 || nc < 0) return;
    std::size_t hood = SIZE_MAX, boss = SIZE_MAX, car = SIZE_MAX;
    const auto& all = rig.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind == goc::core::EntityKind::Vehicle && car == SIZE_MAX) car = i;
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (hood == SIZE_MAX)
            hood = i;
        else if (boss == SIZE_MAX)
            boss = i;
    }
    EXPECT(hood != SIZE_MAX && boss != SIZE_MAX && car != SIZE_MAX);
    if (hood == SIZE_MAX || boss == SIZE_MAX || car == SIZE_MAX) return;
    {
        goc::core::Entity& h = rig.ent(hood);
        h.raw_tag = 29;
        h.squad_leader1 = static_cast<std::uint32_t>(boss) + 1;
        h.fine_col = static_cast<std::uint16_t>(nc);
        h.fine_row = static_cast<std::uint16_t>(nr);
        h.sub_x = 48;
        h.sub_y = 48;
        goc::core::Entity& b = rig.ent(boss);
        b.raw_tag = 28;
        b.aboard = true;   // goal (10, 2): riding hidden
        b.vehicle_index1 = static_cast<std::uint32_t>(car) + 1;
    }
    goc::game::ui::WatchWindows ww(rig.world, rig.assets, *rig.wq, rig.session->view);
    EXPECT(ww.open(static_cast<std::uint32_t>(hood) + 1, 1024, 768, 1));
    if (ww.wins.empty()) return;
    Framebuffer fb;
    fb.w = 1024;
    fb.h = 768;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{0, 0, 0, 255});
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const auto park = [&](int c, int r) {
        goc::core::Entity& v = rig.ent(car);
        v.fine_col = static_cast<std::uint16_t>(c);
        v.fine_row = static_cast<std::uint16_t>(r);
        v.sub_x = 48;
        v.sub_y = 48;
    };
    park(wc, wr);   // a building at the car's col - 1: flip
    ww.draw(fc);
    std::printf("  car W-built at (%d,%d), hood at (%d,%d): flipped %d\n", wc, wr, nc, nr,
                ww.wins[0].flipped ? 1 : 0);
    EXPECT(ww.wins[0].flipped);
    park(ec, er);   // a building at the car's col + 1: unflip
    ww.draw(fc);
    EXPECT(!ww.wins[0].flipped);
    // The boss out of the car: the hood's own open cell keeps the flag.
    park(wc, wr);
    rig.ent(boss).aboard = false;
    ww.draw(fc);
    EXPECT(!ww.wins[0].flipped);
}

// ---- a team-row press with no job card ----------------------------

// The no-card row press (0x5E5E70 L628-L640) runs 0x417AF0(1), which sets the
// row's sheet flag +32 and never clears it; the hit pre-pass 0x58F810 L36-L38
// tests the rows only while that flag is down. So with a hood's sheet up no
// row takes a press - his own or another's - and widget 107 (record
// 0x7A5F8C, (49,412)) takes the sheet down (0x417780(1)). The recode toggled
// the sheet on a second press of the row and switched sheets on another row.
GOC_TEST(u6_team_rows_take_no_press_under_a_hood_sheet) {
    rev3::BookRig r("u6_rows");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const std::vector<std::size_t> hoods = u6_stage_team(r, 2);
    EXPECT_EQ(hoods.size(), std::size_t{2});
    if (hoods.size() < 2) return;
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    EXPECT(u6_laid_out(gang, ps, book::kSheetBackId));  // 0x58F810 L41-L43, the list shown (rec+62)
    EXPECT(press(gang, ps, book::kTeamRowId0));
    const std::size_t first = r.st.team_sel;
    EXPECT(first == hoods[0] || first == hoods[1]);
    // The sheet is up: neither row is laid out, 107 is.
    EXPECT(!press(gang, ps, book::kTeamRowId0));
    EXPECT(!press(gang, ps, book::kTeamRowId0 + 1));
    EXPECT_EQ(r.st.team_sel, first);
    EXPECT(press(gang, ps, book::kSheetBackId));
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    // Back on the list: the other row opens the other hood's sheet.
    EXPECT(press(gang, ps, book::kTeamRowId0 + 1));
    EXPECT(r.st.team_sel != SIZE_MAX && r.st.team_sel != first);
    // A job card up: the rows set the card's person (item 5), the
    // sheet being down (the book open).
    r.st.team_sel = SIZE_MAX;
    r.st.book_open = true;
    book::arm_job_card(r.st, static_cast<int>(goc::core::OrderKind::Patrol));
    EXPECT(press(gang, ps, book::kTeamRowId0));
    EXPECT(press(gang, ps, book::kTeamRowId0));
    EXPECT(r.st.order_pref == hoods[0] || r.st.order_pref == hoods[1]);
    EXPECT(u6_laid_out(gang, ps, book::kSheetBackId));  // 0x58F810 L41-L43, the list shown (rec+62)
}

// ---- the job card's people spinner --------------------------------

// Retail's spinner +11706 (crew = +11706 + 1, 0x5B8DC0) opens at 0 (0x5B1D70
// tail), goes up only while under the cap less one (0x5B10E0 case 0xC0) and
// down only while above 0 (0x5B1600), no wrap. The cap +11824 = the card
// lieutenant's team count + 1, held to the kind's max manpower (0x5B6900 /
// 0x5B6AE0), re-derived by a roster-tab press with the card up (0x5EE200 ->
// 0x5B68C0 -> 0x5B6900(0)); a staged target holds the spinner to the cap
// (0x5B5340), crew cap + 1. The recode opened at the authored minimum,
// wrapped, never took the team into account and never re-derived anything.
GOC_TEST(u6_job_card_crew_spinner_follows_the_team) {
    rev3::BookRig r("u6_crew");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const std::vector<std::size_t> hoods = u6_stage_team(r, 2);
    EXPECT_EQ(hoods.size(), std::size_t{2});
    if (hoods.size() < 2 || r.st.roster.size() < 2) return;
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    r.st.book_open = true;
    r.st.book_cat = 0;
    r.st.opt_crew = 7;   // a previous card's spinner
    EXPECT(press(gang, ps, book::kVerbSlotId0));
    EXPECT(r.st.order_pending >= 0);
    if (r.st.order_pending < 0) return;
    int lo = 1, hi = 4;
    r.world.order_crew_range(static_cast<goc::core::OrderKind>(r.st.order_pending), &lo, &hi);
    const int cap = std::min(3, hi);   // two hoods + the lieutenant
    std::printf("  kind %d: manpower %d..%d, cap %d\n", r.st.order_pending, lo, hi, cap);
    EXPECT_EQ(r.st.opt_crew, 1);
    EXPECT_EQ(r.st.opt_crew_cap, cap);
    // Up to the cap, no wrap.
    for (int i = 0; i < 6; ++i) EXPECT(press(gang, ps, book::kJcMenId));
    EXPECT_EQ(r.st.opt_crew, cap);
    // Down to 1, no wrap.
    goc::game::ui::WidgetList wl;
    gang.layout(ps, wl);
    const goc::game::ui::Widget* men = rev3::find_widget(wl, book::kJcMenId);
    EXPECT(men != nullptr);
    if (!men) return;
    const float mx = static_cast<float>(men->rect.x + men->rect.w / 2);
    const float my = static_cast<float>(men->rect.y + men->rect.h / 2);
    for (int i = 0; i < 6; ++i) EXPECT(gang.right_click(ps, mx, my));
    EXPECT_EQ(r.st.opt_crew, 1);
    for (int i = 0; i < 6; ++i) press(gang, ps, book::kJcMenId);
    EXPECT_EQ(r.st.opt_crew, cap);
    // A roster tab to a lieutenant with no team: the cap re-derives to 1, the
    // spinner stays until a target is staged (then cap + 1).
    const int other = r.st.roster_sel == 0 ? 1 : 0;
    const std::size_t lead2 = r.st.roster[static_cast<std::size_t>(other)];
    for (std::size_t i = 0; i < r.world.entities().all().size(); ++i)
        if (r.ent(i).crew_leader_index1 == static_cast<std::uint32_t>(lead2) + 1)
            r.ent(i).crew_leader_index1 = 0;
    EXPECT(press(r.screen->chrome.tail(), ps, book::kRosterId0 + other));
    EXPECT_EQ(r.st.roster_sel, other);
    EXPECT_EQ(r.st.opt_crew_cap, 1);
    EXPECT_EQ(r.st.opt_crew, cap);
    book::clamp_staged_crew(r.st);
    EXPECT_EQ(r.st.opt_crew, std::min(cap, 2));
    EXPECT(press(gang, ps, book::kJcMenId));   // at or over the cap: no step
    EXPECT_EQ(r.st.opt_crew, std::min(cap, 2));
}

// ---- the book map's labels and the business popup ----------------

// The book map stands for the City Plan child at the City Plan level and the
// Rooftop child at the Rooftop level. A plain press (nothing armed, the
// Lieutenant's Area layer off): City Plan 0x4EC770 L156-168 -> the block's
// 0x4EC3D0 label for 4 s; Rooftop 0x754420 -> the cell's 0x754570 name chip
// for 4 s, and a second press on that cell (or on the chip) asks for the
// business popup 0x752BD0. Nothing scrolls. The recode showed nothing.
GOC_TEST(u6_book_map_plain_press_labels_and_popup) {
    rev3::BookRig r("u6_maplabel");
    if (!r.load() || !r.world.grid() || !r.assets.econ) {
        std::puts("  (no install - skip)");
        return;
    }
    goc::present::Framebuffer fb;
    fb.w = 640;
    fb.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, goc::assets::Rgba{1, 2, 3, 255});
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.st.right_mode = goc::game::ui::BookRight::Map;
    // A business cell (make_cell_info answers it) to centre on.
    const goc::core::CityGrid& g = *r.world.grid();
    int bc = -1, br = -1;
    for (int y = 10; y < static_cast<int>(g.fine_height()) - 10 && bc < 0; ++y)
        for (int x = 10; x < static_cast<int>(g.fine_width()) - 10 && bc < 0; ++x) {
            const auto info = goc::game::make_cell_info(g, *r.assets.econ, x, y, r.world.economy());
            if (info && info->is_business) {
                bc = x;
                br = y;
            }
        }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    r.st.map_cx = goc::game::ui::book_cell_world(bc);
    r.st.map_cy = goc::game::ui::book_cell_world(br);
    const goc::game::ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const float x = static_cast<float>(wr.x + wr.w / 2);
    const float y = static_cast<float>(wr.y + wr.h / 2);
    // City Plan: the block label, 4 s, nothing moves.
    r.st.map_zoom = goc::game::ui::kBookMapPlanLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    EXPECT(r.st.map_scale > 0.0f);
    const float cx = r.st.map_cx, cy = r.st.map_cy;
    EXPECT(r.screen->click(fc, x, y));
    const book::BookState::MapLabel& lb = r.st.map_label;
    std::printf("  plan: '%s' %dx%d, cell (%d,%d) of (%d,%d)\n", lb.text.c_str(), lb.w, lb.h,
                lb.fc, lb.fr, bc, br);
    EXPECT(lb.active && lb.level == goc::game::ui::kBookMapPlanLevel);
    EXPECT_EQ(lb.left, 4.0);
    EXPECT_EQ(std::string(goc::present::CityPlanView::zone_label(g.block_zone(
                  static_cast<std::size_t>(lb.fr / 5) * g.width() + static_cast<std::size_t>(lb.fc / 5)))),
              lb.text);
    EXPECT_EQ(r.st.biz_open_fc, -1);
    EXPECT(r.st.map_cx == cx && r.st.map_cy == cy);
    // The label is drawn at the press (plate rule 213 at its top-left).
    r.screen->map.draw(paint, -1.0f, -1.0f);
    // Rooftop: a first press = the chip (the plan's label is not this level's).
    r.st.map_zoom = goc::game::ui::kBookMapRoofLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const float rcx = r.st.map_cx, rcy = r.st.map_cy;   // this level's clamp
    EXPECT(r.screen->click(fc, x, y));
    std::printf("  roof: '%s' cell (%d,%d)\n", lb.text.c_str(), lb.fc, lb.fr);
    EXPECT(lb.active && lb.level == goc::game::ui::kBookMapRoofLevel);
    EXPECT(lb.fc == bc && lb.fr == br);
    EXPECT(!lb.text.empty());
    EXPECT_EQ(r.st.biz_open_fc, -1);
    // The second press on the chip's cell asks for the popup; the chip goes.
    EXPECT(r.screen->click(fc, x, y));
    EXPECT_EQ(r.st.biz_open_fc, bc);
    EXPECT_EQ(r.st.biz_open_fr, br);
    EXPECT(!lb.active);
    EXPECT(r.st.map_cx == rcx && r.st.map_cy == rcy);
}
