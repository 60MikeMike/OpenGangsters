// (wave 30): the remaining book / street UI rows. Retail reads are in
// The rig is R1's (tests/rev3_rig.h).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "core/sim/world.h"
#include "game/frame_context.h"
#include "game/target_gate.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/verb_picker.h"
#include "present/camera/camera.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
namespace ui = goc::game::ui;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::game::ui::PageSpace;
using rev3::BookRig;
using rev3::press;

namespace {

constexpr const char* kSkipU11 = "  (no install - skip)\n";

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

// A lieutenant row and a hood of his team, the gang / map spread up on them
// (U8's stage_crew).
bool stage_crew(BookRig& r) {
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return false;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != lead)
            hood = i;
    if (hood == SIZE_MAX) return false;
    r.ent(hood).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    r.st.right_mode = ui::BookRight::Map;
    return true;
}

bool arm_verb(BookRig& r, const PageSpace& ps, OrderKind kind) {
    for (int cat = 0; cat < 4; ++cat)
        for (int i = 0; i < ui::kVerbCats[cat].count; ++i)
            if (ui::kVerbCats[cat].verbs[i].kind == static_cast<std::uint8_t>(kind)) {
                r.st.book_open = true;
                r.st.book_cat = cat;
                press(r.screen->gang, ps, book::kVerbSlotId0 + i);
                return r.st.order_pending == static_cast<int>(kind);
            }
    return false;
}

bool cell_point(const BookRig& r, const PageSpace& ps, int fc, int fr, float& x,
                float& y) {
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc));
    y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    return x > static_cast<float>(wr.x) + 1 && y > static_cast<float>(wr.y) + 1 &&
           x < static_cast<float>(wr.x + wr.w) - 1 && y < static_cast<float>(wr.y + wr.h) - 1;
}

// Scroll the map onto (fc, fr), press there through the book's click chain and
// release (the area pick applies at the release, 0x755FF0).
void click_cell(BookRig& r, Shot& s, const PageSpace& ps, int fc, int fr) {
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.map_cx = ui::book_cell_world(fc);
    r.st.map_cy = ui::book_cell_world(fr);
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    float x = 0, y = 0;
    EXPECT(cell_point(r, ps, fc, fr, x, y));
    EXPECT(r.screen->click(s.fc, x, y));
    r.screen->map.band_step(ps, x, y, x, y, false, false, false);
}

template <typename F>
bool find_cell(const BookRig& r, F ok, int& fc, int& fr) {
    const goc::core::CityGrid& g = *r.world.grid();
    for (int y = 2; y < static_cast<int>(g.fine_height()) - 2; ++y)
        for (int x = 2; x < static_cast<int>(g.fine_width()) - 2; ++x)
            if (ok(x, y)) {
                fc = x;
                fr = y;
                return true;
            }
    return false;
}

const goc::core::Cell* master_of(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = g.at(c->master_col, c->master_row);
    return c;
}

// 0x5AB500's three Recruit bitmaps (.1), written out independently.
bool hood_site(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c) return false;
    if (c->type == 8) return c->civic_kind == 2;
    c = master_of(g, x, y);
    return c && c->type == 3 && (c->biz_kind == 91 || c->biz_kind == 57 || c->biz_kind == 124);
}
bool accountant_site(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = master_of(g, x, y);
    return c && c->type == 3 && (c->biz_kind == 0 || c->biz_kind == 67);
}
bool lawyer_site(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c) return false;
    if (c->type == 8) return c->civic_kind == 1;
    c = master_of(g, x, y);
    return c && c->type == 3 && c->biz_kind == 70;
}

}  // namespace

// RECRUIT-LIT (U11.1): the Recruit card's eligibility plane is the class's
// page bitmap, which 0x5AB500 builds from buildings: hoods +12408 = kinds 57 /
// 91 / 124 and the Exchange (type 8 sub-kind 2); accountants +12424 = type 3
// kinds 0 / 67; lawyers +12440 = type 3 kind 70 and the type-8 sub-kind 1
// (the Courthouse). 0x5B10E0 swaps the plane with the class (0x5AB150 copies
// the bitmap first). So with the accountant button down a pool hall is off the
// set and an accountant's office takes the click; the lawyer's likewise.
GOC_TEST(u11_recruit_class_lights_its_own_sites) {
    BookRig r("u11rec");
    if (!r.load()) {
        std::printf(kSkipU11);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    int hc = 0, hr = 0, ac = 0, ar = 0, lc = 0, lr = 0;
    const bool have_h = find_cell(r, [&](int x, int y) {
        return hood_site(g, x, y) && !accountant_site(g, x, y) && !lawyer_site(g, x, y);
    }, hc, hr);
    const bool have_a = find_cell(r, [&](int x, int y) {
        return accountant_site(g, x, y) && !hood_site(g, x, y);
    }, ac, ar);
    const bool have_l = find_cell(r, [&](int x, int y) {
        return lawyer_site(g, x, y) && !hood_site(g, x, y);
    }, lc, lr);
    std::printf("  sites: hood %d (%d,%d) accountant %d (%d,%d) lawyer %d (%d,%d)\n",
                have_h ? 1 : 0, hc, hr, have_a ? 1 : 0, ac, ar, have_l ? 1 : 0, lc, lr);
    EXPECT(have_h && have_a && have_l);
    if (!have_h || !have_a || !have_l) return;
    // The predicate, per class.
    EXPECT(goc::game::pick_cell_ok(g, hc, hr, r.human(), OrderKind::Recruit, 29));
    EXPECT(!goc::game::pick_cell_ok(g, hc, hr, r.human(), OrderKind::Recruit, 26));
    EXPECT(!goc::game::pick_cell_ok(g, hc, hr, r.human(), OrderKind::Recruit, 27));
    EXPECT(goc::game::pick_cell_ok(g, ac, ar, r.human(), OrderKind::Recruit, 26));
    EXPECT(!goc::game::pick_cell_ok(g, ac, ar, r.human(), OrderKind::Recruit, 29));
    EXPECT(goc::game::pick_cell_ok(g, lc, lr, r.human(), OrderKind::Recruit, 27));
    EXPECT(!goc::game::pick_cell_ok(g, lc, lr, r.human(), OrderKind::Recruit, 29));

    // The card: accountant (754). A pool hall selects nothing; the office does.
    EXPECT(arm_verb(r, ps, OrderKind::Recruit));
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 0));
    EXPECT_EQ(r.st.recruit_class, 26);
    r.st.map_zoom = ui::kBookMapPlanLevel;
    click_cell(r, s, ps, hc, hr);
    std::printf("  accountant card, hood site: staged %d\n", r.st.target_staged ? 1 : 0);
    EXPECT(!r.st.target_staged);
    click_cell(r, s, ps, ac, ar);
    std::printf("  accountant card, accountant site: staged %d\n", r.st.target_staged ? 1 : 0);
    EXPECT(r.st.target_staged);
    // Lawyer (755): the class change drops the pick (0x5B10E0), then the
    // lawyer's site takes it and the accountant's office does not.
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 1));
    EXPECT(!r.st.target_staged);
    click_cell(r, s, ps, ac, ar);
    EXPECT(!r.st.target_staged);
    click_cell(r, s, ps, lc, lr);
    std::printf("  lawyer card, lawyer site: staged %d\n", r.st.target_staged ? 1 : 0);
    EXPECT(r.st.target_staged);
    // Hood (756): the recruitment sites, as U8 pinned.
    EXPECT(press(r.screen->gang, ps, book::kRecruitTypeId0 + 2));
    click_cell(r, s, ps, hc, hr);
    EXPECT(r.st.target_staged);
}

// UI-PROMOTE (U11.2): the promotion confirms 0x5EDA60 / 0x5EDB40 read
// q = 0x460870(31) on the hood (thunk 0x406D48) and d = his demand +0x9A
// (s16): q <= d promotes with no dialog (0x40849F / 0x405EF2), otherwise the
// dialog shows "an extra $%i each week" with q - d.
GOC_TEST(u11_promote_confirm_shows_the_class31_quote_over_the_demand) {
    BookRig r("u11pro");
    if (!r.load()) {
        std::printf(kSkipU11);
        return;
    }
    const auto& all = r.world.entities().all();
    const int h = r.human();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    // Scene1's gang starts with a full bench (the tab gate, lieutCount < 8): free
    // a tab.
    for (std::size_t i = 0; i < all.size() && ui::lieutenant_count(all, h) >= 8; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 28)
            r.ent(i).alive = false;
    // A demand below the quote: the dialog, q - d.
    r.ent(hood).wage = 40;
    r.ent(hood).wage_demand = 0;
    const int q = goc::core::wage_quote_for_class(all[hood], 31);
    std::printf("  hood %zu: q %d, d 0\n", hood, q);
    EXPECT(q > 0);
    r.confirm = book::BookConfirm{};
    r.screen->verbs.drag_promote_member(hood);
    std::printf("  confirm %d '%s'\n", r.confirm.active ? 1 : 0, r.confirm.text.c_str());
    EXPECT(r.confirm.active);
    const std::string want = "extra $" + std::to_string(q) + " each week";
    EXPECT(r.confirm.text.find(want) != std::string::npos);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 29);   // nothing applied yet
    // A demand at the quote: no dialog, promoted at once.
    r.ent(hood).wage_demand = static_cast<std::uint16_t>(q);
    r.confirm = book::BookConfirm{};
    r.screen->verbs.drag_promote_member(hood);
    std::printf("  at demand %d: confirm %d, tag %d\n", q, r.confirm.active ? 1 : 0,
                static_cast<int>(all[hood].raw_tag));
    EXPECT(!r.confirm.active);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
}

// UI-PAYCLIP (U11.3): the card's Pay button 106 'j' opens the money clip
// (0x5E5E70 'j' -> 0x417E40(1): the staged wage +16696 := his +0x7E); 160 / 161
// step the staged figure by one, 0..999 (0x5E6C20 L371-L390); the second 'j'
// shuts it and commits (0x416A70(1) -> 0x67FC90 -> 0x40355D). Nothing is paid
// while the clip is open.
GOC_TEST(u11_pay_button_opens_the_money_clip_and_its_close_commits) {
    BookRig r("u11pay");
    if (!r.load()) {
        std::printf(kSkipU11);
        return;
    }
    const std::size_t row = r.roster_row_with_tag(28);
    EXPECT(row != SIZE_MAX);
    if (row == SIZE_MAX) return;
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = ui::BookLeft::Gang;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    r.ent(lead).wage = 50;
    const PageSpace ps = ui::page_space(640, 480);
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));   // open
    std::printf("  after open: wage %d\n", static_cast<int>(all[lead].wage));
    EXPECT_EQ(static_cast<int>(all[lead].wage), 50);
    for (int i = 0; i < 3; ++i) EXPECT(press(r.screen->gang, ps, 160));
    EXPECT(press(r.screen->gang, ps, 161));
    EXPECT_EQ(static_cast<int>(all[lead].wage), 50);
    EXPECT(press(r.screen->gang, ps, book::kCardBtnId0 + 4));   // shut: commit
    std::printf("  after shut: wage %d\n", static_cast<int>(all[lead].wage));
    EXPECT_EQ(static_cast<int>(all[lead].wage), 52);
    // Shut, the spinners are not laid out.
    EXPECT(!press(r.screen->gang, ps, 160));
}
