// pins: the in-game screens'
// findings. Each test stages the state the sweep read out of the code and
// drives the page modules the way the click chain does (tests/rev3_rig.h).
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
#include "game/ui/book_tables.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using rev3::BookRig;
using rev3::find_widget;
using rev3::press;

namespace {

constexpr const char* kSkip = "  (no install - skip)\n";

// A cleared page target.
goc::present::Framebuffer page_fb(int w, int h) {
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h, goc::assets::Rgba{1, 2, 3, 255});
    return fb;
}

// Put roster member `hood` on `lead`'s team (the squad plate's rows).
void join_team(BookRig& r, std::size_t hood, std::size_t lead) {
    r.ent(hood).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
}

// A lieutenant row and a hood of his team, the gang page up on them.
struct Team {
    std::size_t row = SIZE_MAX, lead = SIZE_MAX, hood = SIZE_MAX;
    bool ok() const { return hood != SIZE_MAX; }
};
Team stage_team(BookRig& r) {
    Team t;
    t.row = r.roster_row_with_tag(28);
    if (t.row == SIZE_MAX) return t;
    t.lead = r.st.roster[t.row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    // A hood of the gang (the roster rows cap at eight, so look past them).
    for (std::size_t i = 0; i < all.size() && t.hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != t.lead)
            t.hood = i;
    if (t.hood == SIZE_MAX) return t;
    join_team(r, t.hood, t.lead);
    r.st.roster_sel = static_cast<int>(t.row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    return t;
}

}  // namespace

// G1: the Diplomacy list's Up arrow (page 14's twin of the Clipboard arrows,
// 0x5903D0) pages back one list but never past the top. The last page starts
// at rows - 11, which is rarely a multiple of 11: fourteen rows put it at 3,
// and the old `-= kClipRows` then left -8, so that frame's draw indexed the
// rows before the vector.
GOC_TEST(rev3_g1_diplomacy_list_up_arrow_stops_at_the_top) {
    BookRig r("g1");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const int h = r.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    // Fourteen known people on the shown gang's list (the player's own gang:
    // a gang always knows its members).
    r.st.dip_gang = h;
    r.st.dip_tray = 0;
    auto& all = r.world.entities_mutable().all_mutable();
    for (auto& e : all) {
        if (book::clipboard_diplomacy_rows(r.bx()).size() >= 14) break;
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.id == 0) continue;
        e.gang = h;
        e.raw_tag = 29;
    }
    const int n = static_cast<int>(book::clipboard_diplomacy_rows(r.bx()).size());
    EXPECT(n > book::kClipRows + 1);
    if (n <= book::kClipRows + 1) return;
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        r.st.dip_list_scroll = 0;
        const auto click = [&](int id) {
            WidgetList wl;
            book::clipboard_diplomacy_layout(r.bx(), ps, wl);
            const Widget* w = find_widget(wl, id);
            if (w && w->on_click) w->on_click();
            return w != nullptr;
        };
        EXPECT(!click(book::kClipUpId));     // at the top: no Up arrow
        // Down to the last page (each layout clamps the scroll to it) ...
        int downs = 0;
        while (downs < 20 && click(book::kClipDownId)) ++downs;
        EXPECT(downs > 0);
        {
            WidgetList wl;
            book::clipboard_diplomacy_layout(r.bx(), ps, wl);
        }
        EXPECT_EQ(r.st.dip_list_scroll, n - book::kClipRows);
        // ... and back up: a page per press, stopping at the top.
        int ups = 0;
        while (ups < 20 && click(book::kClipUpId)) {
            ++ups;
            EXPECT(r.st.dip_list_scroll >= 0);
            if (r.st.dip_list_scroll < 0) break;
        }
        EXPECT(ups > 0);
        EXPECT_EQ(r.st.dip_list_scroll, 0);
        // The same frame's draw reads the rows at the scroll it is handed: a
        // scroll outside the list (a stale value, a shrunk list) is clamped.
        goc::present::Framebuffer fb = page_fb(ps.hi ? 1024 : 640, ps.hi ? 768 : 480);
        const book::BookPaint p{fb, ps, r.assets};
        book::clipboard_diplomacy_draw(r.bx(), p, -1.0f, -1.0f);
        r.st.dip_list_scroll = -7;
        book::clipboard_diplomacy_draw(r.bx(), p, -1.0f, -1.0f);
        r.st.dip_list_scroll = n + 40;
        book::clipboard_diplomacy_draw(r.bx(), p, -1.0f, -1.0f);
    }
}

// G2: while a job card is up the card's Sack / Kill / Demote read disabled
// (the piece3 third frame, gang_page draw). A disabled piece takes the press
// as dead paper: no confirm, no demotion. Team / Attributes and Pay keep
// working, and the three act again once the card is gone.
GOC_TEST(rev3_g2_card_buttons_are_dead_under_a_job_card) {
    BookRig r("g2");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Team t = stage_team(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    int demoted = 0;
    r.screen->gang.set_hooks(book::GangHooks{[&](std::size_t) { ++demoted; },
                                             [&](std::size_t) { ++demoted; },
                                             {},
                                             nullptr,
                                             {}});
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(OrderKind::GoTo);
    // Still laid out (the plate eats the press), but nothing happens.
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 2));   // Demote
    EXPECT_EQ(demoted, 0);
    EXPECT(r.st.order_status.empty());
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0));       // Sack
    EXPECT(!r.confirm.active);
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 1));   // Kill
    EXPECT(!r.confirm.active);
    EXPECT_EQ(static_cast<int>(r.world.entities().all()[t.lead].raw_tag), 28);
    const bool skills = r.st.show_skills;
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 3));   // Team / Attributes
    EXPECT(r.st.show_skills != skills);
    r.st.show_skills = skills;
    const int wage = r.world.entities().all()[t.lead].wage;
    // UI-PAYCLIP (main's approval): 'j' opens the money clip (0x5E5E70
    // 'j', 0x417E40), 160 steps it (0x5E6C20 L371-L390), 'j' again commits
    // (0x416A70 -> 0x67FC90).
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));   // Pay: the money clip opens
    EXPECT(press(r.screen->gang, ps, book::kPayClipUpId));        // 160: +1
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));   // shut: commits the wage
    EXPECT(r.world.entities().all()[t.lead].wage != wage);
    // Orders mode with no card up: the three are live.
    r.st.order_pending = -1;
    r.st.order_status.clear();
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 2));
    EXPECT_EQ(demoted, 1);
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0));
    EXPECT(r.confirm.active);
}

// G3: the hood sheet's Pay acts only while his sheet is up (0x46FD00 L491-513).
// U13 re-pin (main's approval): retail's Pay 'p' (112, 0x5E5E70 L392-L404) has no
// right-click step; it toggles the hood clip (0x417EB0(1) opens on his +0x7E,
// 0x416B20(1) -> 0x67FE60 commits; spinners 162 / 163, 0x5E6C20 L383-L398). The
// "right page 3" arms of those calls are dead (0x414BA0 is the only writer of
// +280 and no setMode passes 3). The G3 rule now rides the clip: it opens only
// from the laid-out sheet and closes (commits) the moment the sheet goes.
GOC_TEST(rev3_g3_hood_pay_right_click_needs_the_sheet) {
    BookRig r("g3");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Team t = stage_team(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    const ui::B& b = ui::kBHoodBtn[4];
    const float x = static_cast<float>(ps.BX(b) + 3), y = static_cast<float>(ps.BY(b) + 3);
    const auto wage = [&] { return static_cast<int>(r.world.entities().all()[t.hood].wage); };
    r.ent(t.hood).wage = 50;
    r.st.team_sel = t.hood;
    // The sheet is up: the right press is no pay step any more.
    EXPECT(!r.screen->gang.right_click(ps, x, y));
    EXPECT_EQ(wage(), 50);
    // 112 opens the clip on him with his wage staged.
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == t.hood && r.st.pay_clip_hood);
    EXPECT_EQ(r.st.pay_clip_value, 50);
    // The skill sheet replaces the team rows and the hood's sheet: the clip
    // closes and commits the staged figure.
    r.st.pay_clip_value = 45;
    r.st.show_skills = true;
    book::pay_clip_sync(r.bx());
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
    EXPECT_EQ(wage(), 45);
    r.st.show_skills = false;
    // He left the team (moved, sacked, dead): the sheet goes, the clip closes.
    EXPECT(press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == t.hood);
    r.st.pay_clip_value = 40;
    r.ent(t.hood).crew_leader_index1 = 0;
    book::pay_clip_sync(r.bx());
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
    EXPECT_EQ(wage(), 40);
    // With no sheet laid out there is no 112 to press.
    EXPECT(!press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    // An index from another session's store never opens a clip.
    join_team(r, t.hood, t.lead);
    r.st.team_sel = r.world.entities().all().size() + 1000;
    EXPECT(!press(r.screen->gang, ps, book::kHoodBtnId0 + 4));
    EXPECT(r.st.pay_clip_ent == SIZE_MAX);
    EXPECT(!r.screen->gang.right_click(ps, x, y));
}

// G4: the job card's preferred person (0x5B6900, a team row picked while the
// card is up) belongs to that card. Every way the card goes down drops him:
// the old code cleared him only on Issue, Cancel, the Orders toggle and a
// roster tab, so Esc, the right-tap back-out, a category tab, the Reports
// toggle or a page switch left the NEXT card addressed to him. And a
// preferred person who is no longer on the team does not take the card.
GOC_TEST(rev3_g4_preferred_hood_goes_down_with_the_job_card) {
    BookRig r("g4");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Team t = stage_team(r);
    EXPECT(t.ok());
    if (!t.ok()) return;
    const PageSpace ps = ui::page_space(640, 480);
    const auto arm = [&] {
        r.st.left_mode = ui::BookLeft::Gang;
        r.st.right_mode = ui::BookRight::Map;
        r.st.book_open = true;
        r.st.order_pending = static_cast<int>(OrderKind::GoTo);
        r.st.target_staged = false;
        r.st.order_pref = t.hood;
    };
    // Esc on the armed card (the modal ladder's BookTargeting layer).
    arm();
    EXPECT(r.screen->cancel(goc::game::ModalLayer::BookTargeting));
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // The right-click tap (the Esc ladder's pointer twin): press, then release.
    arm();
    {
        goc::present::Framebuffer fb = page_fb(640, 480);
        goc::present::Camera cam;
        goc::game::Selection sel;
        goc::game::FrameContext fc{fb, cam, 1, sel};
        ui::DragLatch latch;
        goc::platform::InputFrame in;
        in.right_clicked = true;
        in.rmb_down = true;
        in.mouse_x = in.click_x = 500.0f;
        in.mouse_y = in.click_y = 300.0f;
        r.screen->input(fc, in, latch, r.drag);
        goc::platform::InputFrame up;
        up.mouse_x = 500.0f;
        up.mouse_y = 300.0f;
        r.screen->input(fc, up, latch, r.drag);
    }
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // A category tab.
    arm();
    EXPECT(press(r.screen->gang, ps, book::kCatTabId0 + 1));
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // The Reports toggle.
    arm();
    EXPECT(press(r.screen->gang, ps, book::kTogReportsId));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // A page switch (0x414BA0 runs 0x5B1B60(0)).
    arm();
    book::set_pages(r.st, r.confirm, ui::BookLeft::Accountant, ui::BookRight::Map);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    // The fold-corner close.
    arm();
    EXPECT(press(r.screen->chrome.tail(), ps, book::kCurlId));
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    r.st.open = true;

    // A live preferred hood takes the card; one who left the team does not.
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const auto issue_to = [&](std::size_t pref) -> std::uint32_t {
        // (A clear week for both, so the team's time never refuses the card.)
        r.world.plan_clear_unit(static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(t.lead));
        r.world.plan_clear_unit(static_cast<std::uint32_t>(hg), static_cast<std::uint32_t>(t.hood));
        arm();
        r.st.target_staged = true;
        r.st.target_fc = r.world.entities().all()[t.lead].fine_col;
        r.st.target_fr = r.world.entities().all()[t.lead].fine_row;
        r.st.order_pref = pref;
        const std::size_t before = r.world.week_plan(hg).entries.size();
        EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
        const auto& es = r.world.week_plan(hg).entries;
        EXPECT_EQ(es.size(), before + 1);
        EXPECT_EQ(r.st.order_pref, SIZE_MAX);
        return es.size() == before + 1 ? es.back().unit_index1 : 0u;
    };
    EXPECT_EQ(issue_to(t.hood), static_cast<std::uint32_t>(t.hood) + 1);
    r.ent(t.hood).crew_leader_index1 = 0;   // moved off the team
    EXPECT_EQ(issue_to(t.hood), static_cast<std::uint32_t>(t.lead) + 1);
    join_team(r, t.hood, t.lead);
    r.ent(t.hood).alive = false;            // dead
    EXPECT_EQ(issue_to(t.hood), static_cast<std::uint32_t>(t.lead) + 1);
}

// G5: on the lawyer page the job card is painted over the Clipboard
// (draw_card after clipboard_draw), so the card's Confirm / Cancel take the
// press before the Clipboard's plate does - the gang page's order. With the
// Clipboard laid out first its plate ate the Bribe Officials card's Confirm.
GOC_TEST(rev3_g5_lawyer_job_card_buttons_over_the_clipboard) {
    BookRig r("g5");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    r.st.left_mode = ui::BookLeft::Lawyer;
    r.st.law_orders = true;
    r.st.law_order = 0;   // Bribe Officials: picks its target on the Clipboard
    book::clipboard_open(r.bx());
    r.st.cb.open = true;   // (whatever the Dignitaries lists hold)
    for (const PageSpace ps : {ui::page_space(640, 480), ui::page_space(1024, 768)}) {
        WidgetList wl;
        r.screen->lawyer.layout(ps, wl);
        EXPECT(find_widget(wl, book::kClipBackId) != nullptr);
        for (const int id : {book::kLawConfirmId, book::kLawCancelId}) {
            const Widget* w = find_widget(wl, id);
            EXPECT(w != nullptr);
            if (!w) continue;
            const Widget* hit = wl.at(w->rect.x + w->rect.w / 2, w->rect.y + w->rect.h / 2);
            EXPECT(hit != nullptr && hit->id == id);
        }
    }
}

// G6: Edit Order pops a booked card open again; the confirm re-books it. The
// card comes back with its territory (0x5B8DC0's area bitmap), as it does
// with its place, victim, options and crew: an edit that changes nothing
// books the same order. The old Edit dropped the area, so a re-confirmed
// Patrol / Collect / Extort had no territory.
GOC_TEST(rev3_g6_edit_order_keeps_the_booked_territory) {
    BookRig r("g6");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Team t = stage_team(r);
    EXPECT(t.ok());
    if (!t.ok() || !r.world.grid()) return;
    const PageSpace ps = ui::page_space(640, 480);
    r.world.set_planning_enabled(true);
    r.world.enter_planning();
    const std::size_t hg = goc::game::human_gang_slot(r.world);
    const int fw = static_cast<int>(r.world.grid()->fine_width());
    const int fh = static_cast<int>(r.world.grid()->fine_height());
    const goc::core::Entity& lead = r.world.entities().all()[t.lead];
    for (const OrderKind kind : {OrderKind::Patrol, OrderKind::ExtortBusiness}) {
        const int k = static_cast<int>(kind);
        const bool cells = ui::area_pick_mode(k) == 3;
        EXPECT(ui::area_pick_mode(k) != 0);
        goc::core::Order o;
        o.kind = kind;
        o.dest_col = lead.fine_col;
        o.dest_row = lead.fine_row;
        o.area.resize(static_cast<std::uint16_t>(cells ? fw : fw / 5),
                      static_cast<std::uint16_t>(cells ? fh : fh / 5));
        const int ax = cells ? lead.fine_col : lead.fine_col / 5;
        const int ay = cells ? lead.fine_row : lead.fine_row / 5;
        o.area.set(ax, ay);
        o.area.set(ax + 1, ay);
        o.area.set(ax, ay + 1);
        EXPECT_EQ(o.area.count(), 3);
        r.world.plan_clear_unit(static_cast<std::uint32_t>(hg),
                                static_cast<std::uint32_t>(t.lead));
        const bool booked = r.cmd.issue_order({static_cast<std::uint32_t>(hg),
                                               static_cast<std::uint32_t>(t.lead), o})
                                .ok;
        EXPECT(booked);
        if (!booked) continue;
        const std::size_t n0 = r.world.week_plan(hg).entries.size();
        r.st.book_open = true;
        r.st.order_pending = -1;
        r.st.card_idx = 0;
        EXPECT(press(r.screen->gang, ps, book::kJcEditId));
        EXPECT_EQ(r.st.order_pending, k);
        EXPECT_EQ(r.world.week_plan(hg).entries.size(), n0 - 1);   // unbooked
        // (The map page's per-frame band step runs between the two presses.)
        r.screen->map.band_step(ps, 0.0f, 0.0f, 0.0f, 0.0f, false, false, false);
        EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
        const auto& es = r.world.week_plan(hg).entries;
        EXPECT_EQ(es.size(), n0);
        if (es.size() != n0) continue;
        const goc::core::Order& b = es.back().order;
        EXPECT(b.kind == kind);
        EXPECT_EQ(b.area.count(), 3);
        EXPECT(b.area.w == o.area.w && b.area.h == o.area.h);
        EXPECT(b.area.bits == o.area.bits);
        // The pure round trip the Edit rides: bitmap -> selection -> bitmap.
        const std::vector<std::uint8_t> sel = ui::selection_from_area(k, o.area, fw, fh);
        EXPECT_EQ(sel.size(), static_cast<std::size_t>(fw) * static_cast<std::size_t>(fh));
        const goc::core::OrderArea back = ui::area_from_selection(k, sel, fw, fh);
        EXPECT(back.w == o.area.w && back.h == o.area.h && back.bits == o.area.bits);
    }
    // No bitmap, a single-location kind or a bitmap of another map size: no
    // selection (the card re-opens as a plain pick).
    goc::core::OrderArea none;
    EXPECT(ui::selection_from_area(static_cast<int>(OrderKind::Patrol), none, fw, fh).empty());
    goc::core::OrderArea odd;
    odd.resize(3, 3);
    odd.set(1, 1);
    EXPECT(ui::selection_from_area(static_cast<int>(OrderKind::Patrol), odd, fw, fh).empty());
    EXPECT(ui::selection_from_area(static_cast<int>(OrderKind::GoTo), odd, 15, 15).empty());
}

// G7: the roster selection is a person, not a row number. When the rows are
// rebuilt (the post-command hook after every sack, kill, hire, promotion) the
// selection follows him to his new row; if he has left the roster, the job
// card staged for him and his team picks go with him instead of landing on
// whoever now sits in that row.
GOC_TEST(rev3_g7_roster_selection_follows_the_person) {
    BookRig r("g7");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    // The shell's post-command hook (app.cpp).
    r.cmd.set_post_hook([&](goc::game::CmdId id, const goc::game::CmdResult& res) {
        if (!res.ok || goc::game::is_clock_command(id) || goc::game::is_qa_command(id)) return;
        book::rebuild_roster(r.st, r.world);
    });
    const auto& all = r.world.entities().all();
    // U13 re-pin (main's approval): retail's roster is the +0xFC lieutenant list
    // (0x5FF5E0), no boss row: Scene1 shows three.
    EXPECT(r.st.roster.size() >= 3);
    if (r.st.roster.size() < 3) return;
    // Select the third-last row; sack an earlier row that is not the boss.
    const int sel = static_cast<int>(r.st.roster.size()) - 2;
    const std::size_t who = r.st.roster[static_cast<std::size_t>(sel)];
    std::size_t victim = SIZE_MAX;
    for (int i = 0; i < sel; ++i)
        if (all[r.st.roster[static_cast<std::size_t>(i)]].raw_tag != 31) {
            victim = r.st.roster[static_cast<std::size_t>(i)];
            break;
        }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    r.st.roster_sel = sel;
    r.cmd.dismiss({static_cast<std::uint32_t>(victim)});
    EXPECT(std::find(r.st.roster.begin(), r.st.roster.end(), victim) == r.st.roster.end());
    EXPECT_EQ(r.st.roster_sel, sel - 1);
    EXPECT_EQ(r.st.roster[static_cast<std::size_t>(r.st.roster_sel)], who);
    // A job card staged for the selected man dies with him.
    EXPECT(all[who].raw_tag != 31);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(OrderKind::GoTo);
    r.st.target_staged = true;
    r.st.order_pref = who;
    r.st.team_sel = who;
    r.cmd.dismiss({static_cast<std::uint32_t>(who)});
    EXPECT(std::find(r.st.roster.begin(), r.st.roster.end(), who) == r.st.roster.end());
    EXPECT_EQ(r.st.order_pending, -1);
    EXPECT(!r.st.target_staged);
    EXPECT_EQ(r.st.order_pref, SIZE_MAX);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT(r.st.roster_sel >= 0 &&
           static_cast<std::size_t>(r.st.roster_sel) < r.st.roster.size());
    // A selection past the end still falls back to row 0.
    r.st.roster_sel = 99;
    book::rebuild_roster(r.st, r.world);
    EXPECT_EQ(r.st.roster_sel, 0);
}

// G8: the Lieutenant's Area layer (filter slot 783, mask 8) enables the map's
// drag band by itself. Retail: the plan's draw 0x756FE0 sets the band-enable
// flag +432 whenever the layer is on and the card has a lieutenant, whatever
// the pick mode (+528); the release 0x755FF0 then toggles his blocks under
// `+512 & 8` before it looks at the mode. The old band_step returned as soon
// as no area ORDER was armed, so the layer's drag only worked while one was.
GOC_TEST(rev3_g8_lieutenants_area_drag_needs_no_armed_order) {
    BookRig r("g8");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    const Team t = stage_team(r);
    EXPECT(t.ok());
    if (!t.ok() || !r.world.grid()) return;
    const PageSpace ps = ui::page_space(640, 480);
    goc::present::Framebuffer fb = page_fb(640, 480);
    const book::BookPaint paint{fb, ps, r.assets};
    r.screen->map.draw(paint, -1.0f, -1.0f);   // builds the tile cache
    EXPECT(r.st.map_scale > 0.0f);
    // Two points of the map client on different cells (the map opens centred
    // on the player's HQ: blocks the gang knows).
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    const float x0 = static_cast<float>(wr.x + wr.w / 2), y0 = static_cast<float>(wr.y + wr.h / 2);
    const float x1 = x0 + 40.0f, y1 = y0 + 40.0f;
    const int c0 = pj.cell_x(x0 - static_cast<float>(wr.x)), r0 = pj.cell_y(y0 - static_cast<float>(wr.y));
    const int c1 = pj.cell_x(x1 - static_cast<float>(wr.x)), r1 = pj.cell_y(y1 - static_cast<float>(wr.y));
    EXPECT(c0 >= 0 && r0 >= 0 && c1 >= 0 && r1 >= 0);
    EXPECT(c0 != c1 || r0 != r1);
    const std::uint32_t lt1 = static_cast<std::uint32_t>(t.lead) + 1;
    const auto blocks = [&] {
        const std::vector<std::uint8_t>* g = r.world.lieutenant_area(lt1);
        int n = 0;
        if (g)
            for (const std::uint8_t v : *g) n += v ? 1 : 0;
        return n;
    };
    const auto drag = [&] {
        r.screen->map.band_step(ps, x0, y0, x1, y1, true, false, true);    // held, moved
        const bool band = r.st.area_band;
        const bool done = r.screen->map.band_step(ps, x0, y0, x1, y1, false, true, false);
        return band && done;
    };
    // Layer off, nothing armed: no band (a drag is just a click that moved).
    EXPECT(!drag());
    EXPECT_EQ(blocks(), 0);
    // Slot 783 on: the drag toggles the card lieutenant's blocks.
    EXPECT(press(r.screen->map, ps, book::kMapFilterId0 + 1));
    EXPECT(r.st.lt_area_on);
    EXPECT(drag());
    const int lit = blocks();
    EXPECT(lit > 0);
    // The same drag again takes them back (0x755FF0 is a toggle).
    EXPECT(drag());
    EXPECT_EQ(blocks(), 0);
    // A press and release on one cell toggles the block under it (0x755FF0
    // runs at the release, a one-tile pick included). The press does not
    // recentre the map under the pick.
    {
        const float cx = r.st.map_cx, cy = r.st.map_cy;
        const float xs = x0 + 6.0f, ys = y0 + 4.0f;   // beside the HQ: a known block
        WidgetList wl;
        r.screen->map.layout(ps, wl, xs, ys);
        const Widget* w = find_widget(wl, book::kMapClientId);
        EXPECT(w != nullptr);
        if (w && w->on_click) w->on_click();
        EXPECT(r.st.map_cx == cx && r.st.map_cy == cy);
        EXPECT(r.st.area_click_pending);
        r.screen->map.band_step(ps, xs, ys, xs, ys, false, false, false);
        EXPECT(!r.st.area_click_pending);
        EXPECT_EQ(blocks(), 1);
        if (w && w->on_click) w->on_click();
        r.screen->map.band_step(ps, xs, ys, xs, ys, false, false, false);
        EXPECT_EQ(blocks(), 0);
    }
    // With a single-location order armed (pick mode 1) the layer still drags.
    r.st.book_open = true;
    r.st.order_pending = static_cast<int>(OrderKind::GoTo);
    EXPECT_EQ(ui::area_pick_mode(r.st.order_pending), 0);
    EXPECT(drag());
    EXPECT_EQ(blocks(), lit);
    // U13 re-pin (main's approval): the boss is the 0x844 command object, never a tab
    // (0x5FF5E0 walks gang +0xFC alone), so there is no boss card to drag on.
    EXPECT(r.roster_row_with_tag(31) == SIZE_MAX);
}

// G10: the Clipboard's search box (+11588) is retail's edit control with the
// keyboard focus (0x50ED00 opens it through 0x5FBB70: dword_7B3B80 = 1).
//  - Backspace takes the last character and searches again (0x5FAAF0 case 8).
//  - Space is a character of the box, not the map's Plan / Rooftop key (the
//    map child's key block 0x754E30 sits under `!dword_7B3B80`).
//  - The match is an exact prefix, walked back to the first such row; no row
//    with that prefix leaves the selection alone (0x5076E0 / 0x507830).
//  - The box holds a bounded string (0x5FB110 refuses at its max length).
GOC_TEST(rev3_g10_clipboard_search_box_backspace_space_and_bound) {
    BookRig r("g10");
    if (!r.load()) {
        std::printf(kSkip);
        return;
    }
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    book::clipboard_open(r.bx());
    EXPECT(r.st.cb.open);
    if (!r.st.cb.open) return;
    goc::present::Framebuffer fb = page_fb(640, 480);
    goc::present::Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    const auto key = [&](goc::platform::InputFrame in) {
        goc::game::ActionFrame act = goc::game::ActionFrame::route(in);
        r.screen->key_input(fc, act, in, false);
    };
    const auto type = [&](const std::string& t) {
        goc::platform::InputFrame in;
        in.text = t;
        for (const char c : t)
            if (c == ' ') in.space = true;
        key(in);
    };
    const auto backspace = [&] {
        goc::platform::InputFrame in;
        in.backspace = true;
        key(in);
    };
    // A list with several rows: the Buildings tray, the first category that
    // has them.
    const PageSpace ps = ui::page_space(640, 480);
    press(r.screen->gang, ps, book::kClipTrayId0 + 1);
    for (int c = 0; c < 7 && r.st.cb.rows.size() < 2; ++c)
        press(r.screen->gang, ps, book::kClipCatId0 + c);
    EXPECT(r.st.cb.rows.size() >= 2);
    if (r.st.cb.rows.size() < 2) return;
    const auto lower = [](std::string s) {
        for (char& c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        return s;
    };
    const std::string last = lower(r.st.cb.rows.back().text);
    const auto first_with = [&](const std::string& pre) {
        for (std::size_t i = 0; i < r.st.cb.rows.size(); ++i)
            if (lower(r.st.cb.rows[i].text).compare(0, pre.size(), pre) == 0)
                return static_cast<int>(i);
        return -1;
    };
    EXPECT(last.size() >= 3);
    if (last.size() < 3) return;
    type(last.substr(0, 3));
    EXPECT(r.st.cb.search == last.substr(0, 3));
    EXPECT_EQ(r.st.cb.sel, first_with(last.substr(0, 3)));
    // A character no row continues with: the box takes it, the pick stays.
    // Retail's mode-0 set (0x7A59A0) refuses '~'; '#' is in the set
    // and in no row name.
    const int kept = r.st.cb.sel;
    type("#");
    EXPECT(r.st.cb.search == last.substr(0, 3) + "#");
    EXPECT_EQ(r.st.cb.sel, kept);
    // Backspace, twice: the box shortens and the search runs again.
    backspace();
    EXPECT(r.st.cb.search == last.substr(0, 3));
    backspace();
    EXPECT(r.st.cb.search == last.substr(0, 2));
    EXPECT_EQ(r.st.cb.sel, first_with(last.substr(0, 2)));
    backspace();
    backspace();
    backspace();   // an empty box stays empty
    EXPECT(r.st.cb.search.empty());
    // Space types into the box; the map keeps its level.
    const int zoom = r.st.map_zoom;
    type("a b");
    EXPECT(r.st.cb.search == "a b");
    EXPECT_EQ(r.st.map_zoom, zoom);
    // The box is bounded.
    type(std::string(300, 'z'));
    EXPECT_EQ(r.st.cb.search.size(), book::kClipSearchMax);
    // ... and is painted inside its band (the draw fits the tail).
    {
        const book::BookPaint p{fb, ps, r.assets};
        book::clipboard_draw(r.bx(), p, -1.0f, -1.0f);
        // The box is rec +502 at (102,274), 168 wide; the right page starts
        // at x 330 and the Clipboard paints nothing there.
        bool spill = false;
        for (int y = ps.Y(270); y < ps.Y(292) && !spill; ++y)
            for (int x = ps.X(330); x < fb.w && !spill; ++x) {
                const goc::assets::Rgba c = fb.px[static_cast<std::size_t>(y) * fb.w + x];
                spill = !(c.r == 1 && c.g == 2 && c.b == 3);
            }
        EXPECT(!spill);
    }
    // The Clipboard shut: Space is the map's Plan / Rooftop key again.
    book::clipboard_close(r.bx());
    type(" ");
    EXPECT(r.st.map_zoom != zoom);
}

// G12: the business popup's hover captions follow the strip's own gates. The
// draw, the cursor and the click enable Shutdown / Sell through
// WorldQueries::biz_action_gates; widget_at had both slots hard-wired
// disabled, so captions 78 / 79 could never arm.
GOC_TEST(rev3_g12_biz_popup_shutdown_and_sell_captions_follow_the_gates) {
    BookRig r("g12");
    if (!r.load() || !r.assets.econ) {
        std::printf(kSkip);
        return;
    }
    const int human = r.human();
    EXPECT(human >= 0);
    if (human < 0) return;
    const goc::core::CityGrid& g = *r.world.grid();
    // A business of ours the sim lets us shut down and sell.
    const goc::core::Cell* biz = nullptr;
    goc::game::BizActionGates ga;
    for (const goc::core::Cell& c : g.cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        ga = r.wq->biz_action_gates(c.fine_col, c.fine_row);
        if (ga.shut_ok && ga.sell_ok) {
            biz = &c;
            break;
        }
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    const int fc0 = biz->fine_col, fr0 = biz->fine_row;
    auto info = goc::game::make_cell_info(g, *r.assets.econ, fc0, fr0, r.world.economy());
    EXPECT(info.has_value());
    if (!info) return;
    goc::present::Framebuffer fb = page_fb(1024, 768);
    goc::present::Camera cam;
    goc::game::Selection sel;
    sel.active = true;
    sel.fc = fc0;
    sel.fr = fr0;
    sel.info = *info;
    std::vector<std::size_t> roster;
    int roster_sel = 0;
    ui::BizPopupWindow pop(*r.ctx, *r.wq, r.cues,
                           [](std::uint32_t) {
                               return static_cast<const goc::assets::Sprite*>(nullptr);
                           },
                           roster, roster_sel);
    goc::game::FrameContext fc{fb, cam, 1, sel};
    pop.draw(fc);
    const ui::BizLayout L = pop.layout_for(sel, r.wq->biz_cell(fc0, fr0));
    EXPECT(L.strip);
    if (!L.strip) return;
    const float cx0 = pop.state.x + 4.0f, cy0 = pop.state.y + 21.0f;
    const auto slot_x = [&](int slot) { return cx0 + 24.0f * static_cast<float>(slot) + 12.0f; };
    // The cursor and the caption agree on every slot.
    for (int slot = 0; slot < 4; ++slot) {
        const bool live = pop.hit(fc, slot_x(slot), cy0 + 10.0f) == 8;
        EXPECT_EQ(pop.widget_at(sel, slot_x(slot), cy0 + 10.0f, 1), live ? 100 + slot : 0);
    }
    EXPECT_EQ(pop.widget_at(sel, slot_x(2), cy0 + 10.0f, 1), 102);   // Shutdown, tip 78
    EXPECT_EQ(pop.widget_at(sel, slot_x(3), cy0 + 10.0f, 1), 103);   // Sell, tip 79
}
