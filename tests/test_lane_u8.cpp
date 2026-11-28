// (the 2026-11 play-test reports): the order target pick on the book
// map, the order label's backing, the team rename. Retail reads are in
// The rig is R1's (tests/rev3_rig.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/orders/orders.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "game/frame_context.h"
#include "game/target_gate.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/area_band.h"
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

constexpr const char* kSkipU8 = "  (no install - skip)\n";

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

// Pixels of the map cache that differ from `base`.
int lit_px(const BookRig& r, const std::vector<goc::assets::Rgba>& base) {
    int n = 0;
    const auto& px = r.st.map.px;
    for (std::size_t i = 0; i < px.size() && i < base.size(); ++i)
        if (px[i].r != base[i].r || px[i].g != base[i].g || px[i].b != base[i].b) ++n;
    return n;
}

// Arm the verb `kind` from the book's verb strip (the click chain's arming).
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

// The window point of fine cell (fc, fr)'s centre on the book map, or false
// when the cell is outside the map client at the current scroll.
bool cell_point(const BookRig& r, const PageSpace& ps, int fc, int fr, float& x,
                float& y) {
    const ui::WidgetRect wr = book::book_map_wrect(r.st, ps);
    const ui::BookMapProj pj = book::book_map_proj(r.st, ps, r.world.grid());
    x = static_cast<float>(wr.x) + pj.px_x(ui::book_cell_world(fc));
    y = static_cast<float>(wr.y) + pj.px_y(ui::book_cell_world(fr));
    return x > static_cast<float>(wr.x) + 1 && y > static_cast<float>(wr.y) + 1 &&
           x < static_cast<float>(wr.x + wr.w) - 1 && y < static_cast<float>(wr.y + wr.h) - 1;
}

// Scroll the map onto (fc, fr) and press there through the book's click chain,
// then release (the area pick applies at the release, 0x755FF0).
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

// The first cell (row-major) passing `ok`, or false.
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

bool recruit_site(const goc::core::CityGrid& g, int x, int y) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
    if (!c) return false;
    if (c->type == 8) return c->civic_kind == 2;
    if (c->master_col != 0xFFFF) c = g.at(c->master_col, c->master_row);
    return c && c->type == 3 && (c->biz_kind == 91 || c->biz_kind == 57 || c->biz_kind == 124);
}

}  // namespace

// Item 1 (a): every Personnel verb and Ambush, armed, lights its targets on the
// City Plan. Retail has targets for each at
// Scene1's start: recruitment sites, unknown buildings, the open map.
GOC_TEST(u8_armed_ground_orders_light_their_targets) {
    BookRig r("u8lit");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.map_zoom = ui::kBookMapPlanLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const std::vector<goc::assets::Rgba> base = r.st.map.px;
    for (const OrderKind k : {OrderKind::Recruit, OrderKind::Explore, OrderKind::GoTo,
                              OrderKind::Patrol, OrderKind::Ambush}) {
        EXPECT(arm_verb(r, ps, k));
        r.st.map_zoom = ui::kBookMapPlanLevel;
        r.st.map_dirty = true;
        r.screen->map.draw(paint, -1.0f, -1.0f);
        const int lit = lit_px(r, base);
        if (lit == 0) std::printf("  kind 0x%02X lit nothing\n", static_cast<unsigned>(k));
        EXPECT(lit > 0);
        press(r.screen->gang, ps, book::kTrayCancelId);
    }
}

// Item 1 (b): Recruit - a click on a recruitment site (lit) selects it at the
// City Plan (0x4ED4F0 applies the band there, no zoom) and the card issues; a
// click on a plain street cell (not lit) selects nothing (0x755FF0 toggles only
// eligible bits; no beep or line was read for that miss).
GOC_TEST(u8_recruit_click_on_a_site_issues_and_off_site_selects_nothing) {
    BookRig r("u8rec");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    int fc = 0, fr = 0, sc = 0, sr = 0;
    EXPECT(find_cell(r, [&](int x, int y) { return recruit_site(g, x, y); }, fc, fr));
    EXPECT(find_cell(r, [&](int x, int y) {
               const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
               return c && c->type == 0 && !recruit_site(g, x, y);
           }, sc, sr));
    EXPECT(arm_verb(r, ps, OrderKind::Recruit));
    r.st.map_zoom = ui::kBookMapPlanLevel;
    click_cell(r, s, ps, sc, sr);   // off the set
    EXPECT_EQ(r.st.map_zoom, ui::kBookMapPlanLevel);
    EXPECT(!r.st.target_staged);
    click_cell(r, s, ps, fc, fr);   // a site
    EXPECT_EQ(r.st.map_zoom, ui::kBookMapPlanLevel);
    EXPECT(r.st.target_staged);
    EXPECT(!r.st.area_sel.empty());
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    std::printf("  status '%s'\n", r.st.order_status.c_str());
    EXPECT(r.st.order_status == "Planned: Recruit" ||
           r.st.order_status == "Order issued: Recruit");
}

// Item 1 (b): Explore - a click on an UNKNOWN building selects it (0x4D8EA0
// kind 0xC) and the card issues; a click on a building the gang knows does not.
GOC_TEST(u8_explore_takes_unknown_buildings_not_known_ones) {
    BookRig r("u8exp");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    const int h = r.human();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const auto master = [&](int x, int y) -> const goc::core::Cell* {
        const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        if (c && c->master_col != 0xFFFF) c = g.at(c->master_col, c->master_row);
        return c;
    };
    int uc = 0, ur = 0, kc = 0, kr = 0;
    // U8-INFER re-pin (main's approval): the Explore page plane +0x9C
    // (0x5AB500 @0x5AB6DB-0x5AB755) - a master of type 1..9 (0xA and >= 0xB
    // rejected) in a block's inner 3x3 that the human does not know; no flag
    // test. (The old finder, types 1..10 with flags & 2 clear, was the
    // executor's 0x4D8EA0 kind 0xC and landed on a type-10 master.)
    EXPECT(find_cell(r, [&](int x, int y) {
               const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
               const goc::core::Cell* m = master(x, y);
               return c && m && m->type >= 1 && m->type <= 9 && m->fine_col % 5 >= 1 &&
                      m->fine_col % 5 <= 3 && m->fine_row % 5 >= 1 && m->fine_row % 5 <= 3 &&
                      !m->known_to(h);
           }, uc, ur));
    const bool have_known = find_cell(r, [&](int x, int y) {
        const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        const goc::core::Cell* m = master(x, y);
        // A known building alone in its block (mode 4 toggles whole blocks).
        if (!c || !m || c->type < 1 || c->type > 10 || !m->known_to(h)) return false;
        for (int yy = y - y % 5; yy < y - y % 5 + 5; ++yy)
            for (int xx = x - x % 5; xx < x - x % 5 + 5; ++xx) {
                const goc::core::Cell* o = g.at(static_cast<std::uint32_t>(xx),
                                                static_cast<std::uint32_t>(yy));
                const goc::core::Cell* om = master(xx, yy);
                if (o && om && o->type >= 1 && o->type <= 10 && !om->known_to(h)) return false;
            }
        return true;
    }, kc, kr);
    EXPECT(arm_verb(r, ps, OrderKind::Explore));
    r.st.map_zoom = ui::kBookMapPlanLevel;
    if (have_known) {
        click_cell(r, s, ps, kc, kr);
        EXPECT(!r.st.target_staged);
    }
    click_cell(r, s, ps, uc, ur);
    EXPECT(r.st.target_staged);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT(r.st.order_status == "Planned: Explore" ||
           r.st.order_status == "Order issued: Explore");
}

// Item 1 (b): Patrol (mode 4, a Ground area page) - a click on a plain street
// cell at the City Plan selects that block and the card issues.
// U8-INFER re-pin (main's approval): the Patrol page plane +0x16C
// lights only the blocks holding a held (vt+0x5C) or protected (vt+0x64) type
// 1..10 master (0x5AB500 block gate 0x5AC8DE-0x5AC96D, bits 0x5AC9B3-0x5ACA2C),
// so the click is on the human HQ's block (it was "any block", read from the
// executor's 0x4D9280).
GOC_TEST(u8_patrol_click_on_a_held_block_issues) {
    BookRig r("u8pat");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    int sc = 0, sr = 0, hq_col = -1, hq_row = -1;
    for (const goc::core::GangDef& gd : r.world.gangs())
        if (gd.human && gd.hq_col >= 0) {
            hq_col = gd.hq_col;
            hq_row = gd.hq_row;
        }
    EXPECT(find_cell(r, [&](int x, int y) {
               const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
               return c && c->type == 0 && x / 5 == hq_col / 5 && y / 5 == hq_row / 5;
           }, sc, sr));
    EXPECT(arm_verb(r, ps, OrderKind::Patrol));
    r.st.map_zoom = ui::kBookMapPlanLevel;
    click_cell(r, s, ps, sc, sr);
    EXPECT_EQ(r.st.map_zoom, ui::kBookMapPlanLevel);
    EXPECT(r.st.target_staged);
    EXPECT(press(r.screen->gang, ps, book::kTrayIssueId));
    EXPECT(r.st.order_status == "Planned: Patrol" ||
           r.st.order_status == "Order issued: Patrol");
}

// U8-INFER (main's negative pin): a Patrol click on a block with no
// held (vt+0x5C) or protected (vt+0x64) type 1..10 master in its inner 3x3
// fails the plane's block gate (0x5AB500 0x5AC8DE-0x5AC96D), so the release
// (0x755FF0) toggles nothing and nothing is staged.
GOC_TEST(u8_patrol_click_on_an_unheld_block_selects_nothing) {
    BookRig r("u8patneg");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    const goc::core::CityGrid& g = *r.world.grid();
    const int h = r.human();
    const auto& ents = r.world.entities().all();
    const auto held_or_protected = [&](const goc::core::Cell& m) {
        if (m.type < 1 || m.type > 10) return false;
        if (m.racket_gang == h || m.runner_gang == h) return true;
        if (m.premises && m.premises->owner_gang == h) return true;
        return m.runner_entity != 0 && m.runner_entity <= ents.size() &&
               ents[m.runner_entity - 1].gang == h;
    };
    const auto block_passes = [&](int bx, int by) {
        for (int y = 5 * by + 1; y <= 5 * by + 3; ++y)
            for (int x = 5 * bx + 1; x <= 5 * bx + 3; ++x) {
                const goc::core::Cell* c =
                    g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                if (c && c->master_col == 0xFFFF && c->master_row == 0xFFFF &&
                    held_or_protected(*c))
                    return true;
            }
        return false;
    };
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    int sc = 0, sr = 0;
    EXPECT(find_cell(r, [&](int x, int y) {
               const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x),
                                               static_cast<std::uint32_t>(y));
               return c && c->type == 0 && !block_passes(x / 5, y / 5);
           }, sc, sr));
    EXPECT(arm_verb(r, ps, OrderKind::Patrol));
    r.st.map_zoom = ui::kBookMapPlanLevel;
    click_cell(r, s, ps, sc, sr);
    EXPECT(!r.st.target_staged);
}

// The Guard Business report: retail-side nothing was found wrong. Guard is a
// KnownBuilding verb (stage_cell_ok: a building the gang knows or runs); at
// Scene1's start that set is the player's own and the civic know-alls, and the
// City Plan view opened on the HQ lights them.
GOC_TEST(u8_guard_business_lights_the_known_buildings_at_the_start) {
    BookRig r("u8grd");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    if (!r.world.grid()) return;
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.map_zoom = ui::kBookMapPlanLevel;
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    const std::vector<goc::assets::Rgba> base = r.st.map.px;
    EXPECT(arm_verb(r, ps, OrderKind::GuardLocation));
    r.st.map_dirty = true;
    r.screen->map.draw(paint, -1.0f, -1.0f);
    EXPECT(lit_px(r, base) > 0);
    const goc::core::CityGrid& g = *r.world.grid();
    int n = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); ++y)
        for (int x = 0; x < static_cast<int>(g.fine_width()); ++x)
            n += goc::game::pick_cell_ok(g, x, y, r.human(), OrderKind::GuardLocation) ? 1 : 0;
    std::printf("  guard cells %d\n", n);
    EXPECT(n > 0);
}

// Item 2: a hovered verb's caption ("Recruit") stands on the retail tooltip
// surface (0x42B0B0: fill pal 247, top row 251, bottom row 213), not bare over
// the map tiles.
GOC_TEST(u8_verb_caption_has_the_tooltip_backing) {
    BookRig r("u8tip");
    if (!r.load() || !r.assets.pal) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    Shot s(640, 480);
    const PageSpace ps = ui::page_space(640, 480);
    const book::BookPaint paint{s.fb, ps, r.assets};
    r.st.book_open = true;
    r.st.book_cat = 1;   // Personnel: Recruit is slot 3
    const int sx = ui::kVerbStripX + ui::kVerbSlotX;
    const int sy = ui::kVerbStripY + ui::verb_slot_y(3);
    const float mx = static_cast<float>(ps.X(sx + 10)), my = static_cast<float>(ps.Y(sy + 10));
    // U13 re-pin (U8-TIP, main's approval): Tooltip_Update 0x42B600 shows a new id
    // after a 1000 ms hover, at the anchor 0x58EFD0 hands 0x42B4C0: the strip hit
    // test 0x62A940 case 3 (offsTab 3) = x + item width 34 + offs_x + 5, y + offs_y.
    const auto& pal = *r.assets.pal;
    const int x0 = ps.X(sx + 39), y0 = ps.Y(sy);
    const auto at = [&](int x, int y) { return s.fb.px[static_cast<std::size_t>(y) * s.fb.w + x]; };
    const auto same = [](goc::assets::Rgba a, goc::assets::Rgba b) {
        return a.r == b.r && a.g == b.g && a.b == b.b;
    };
    r.st.clock_ms = 5000;
    r.screen->gang.draw_verbs(paint, mx, my);
    EXPECT(!same(at(x0 + 1, y0 + 1), pal[247]));  // not yet
    r.st.clock_ms += 1000;
    r.screen->gang.draw_verbs(paint, mx, my);
    EXPECT(same(at(x0 + 3, y0), pal[251]));       // top row
    EXPECT(same(at(x0, y0 + 3), pal[213]));       // left column
    EXPECT(same(at(x0 + 1, y0 + 1), pal[247]));   // the fill
}

// ---- Item 3: UI-TEAMNAME (.4; 0x687170 / 0x687030 / 0x499F80) --------

namespace {
std::size_t first_lieutenant_row(const BookRig& r) { return r.roster_row_with_tag(28); }
}  // namespace

// The scenario's tag-31 records author the name (+352 blob); the load keeps it.
GOC_TEST(u8_team_name_scenario_authored_survives_load) {
    BookRig r("u8tn1");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    int named = 0;
    for (const goc::core::Entity& e : r.world.entities().all())
        if (e.kind == EntityKind::Person && e.raw_tag == 28 && !e.team_name.empty()) {
            if (named < 4) std::printf("  g%d '%s'\n", e.gang, e.team_name.c_str());
            ++named;
        }
    EXPECT(named > 0);
}

// Promotion names the team "<forename>'s team", "' team" after a final 's'
// (0x67DC90 -> 0x499F80).
GOC_TEST(u8_team_name_promotion_default_and_s_rule) {
    BookRig r("u8tn2");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    // T1 re-pin (main's ruling): the forename is the whole 0x58DEC0(+0x3C,
    // ethnic, 1, gender) cell and the suffix is the exe's aTeam "' team" / aSTeam "'s team"
    // (0x499F80 / 0x495A00, lower-case t; capture C13 read "Li Jian's team"). U8 pinned the
    // id-keyed display forename cut at its first space and "Team".
    const goc::data::NamesDat* names = r.assets.names_dat ? &*r.assets.names_dat : nullptr;
    const auto fore = [&](const goc::core::Entity& e) {
        return goc::core::person_forename(names, e);
    };
    bool saw_s = false, saw_plain = false;
    for (const goc::core::Entity& e : r.world.entities().all()) {
        if (e.kind != EntityKind::Person) continue;
        const std::string f = fore(e);
        if (f.empty()) continue;
        const std::string d = r.world.default_team_name(e);
        if (f.back() == 's') {
            EXPECT_EQ(d, f + "' team");
            saw_s = true;
        } else {
            EXPECT_EQ(d, f + "'s team");
            saw_plain = true;
        }
        if (saw_s && saw_plain) break;
    }
    EXPECT(saw_s && saw_plain);
    // A live promotion writes it.
    const int h = r.human();
    for (std::size_t i = 0; i < r.world.entities().all().size(); ++i) {
        const goc::core::Entity& e = r.world.entities().all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == h && e.raw_tag == 29) {
            EXPECT(r.world.promote_member(i, 0));
            EXPECT_EQ(r.world.entities().all()[i].team_name,
                      r.world.default_team_name(r.world.entities().all()[i]));
            break;
        }
    }
}

// The card's line: "No name" when unset, typing up to the record's count (17 /
// 19), a commit on the roster-tab switch and on leaving the page (0x687030), a
// save / load round trip, and the 50-character commit cap.
GOC_TEST(u8_team_name_edit_commits_on_switch_and_leave_and_saves) {
    BookRig r("u8tn3");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    EXPECT(stage_crew(r));
    const std::size_t row = first_lieutenant_row(r);
    EXPECT(row != SIZE_MAX);
    if (row == SIZE_MAX) return;
    const std::size_t lt = r.st.roster[row];
    const PageSpace ps = ui::page_space(640, 480);
    // "No name" when +352 is unset (0x687170).
    r.ent(lt).team_name.clear();
    r.st.roster_sel = static_cast<int>(row);
    book::team_line_sync(r.bx());
    EXPECT_EQ(r.st.team_ent, lt);
    EXPECT_EQ(r.st.team_text, std::string("No name"));
    // A press on the line takes the keyboard; the text edits.
    EXPECT(press(r.screen->gang, ps, book::kTeamNameId));
    EXPECT(book::team_line_has_keyboard(r.st));
    for (int k = 0; k < 7; ++k) book::team_line_backspace(r.bx());
    EXPECT(r.st.team_text.empty());
    book::team_line_type(r.bx(), "The Untouchables Of Chicago", false);
    EXPECT_EQ(r.st.team_text.size(), book::team_line_max(false));   // 17 at 640
    EXPECT_EQ(book::team_line_max(true), 19u);
    const std::string typed = r.st.team_text;
    EXPECT(r.world.entities().all()[lt].team_name.empty());   // nothing until the commit
    // The roster-tab switch commits.
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < r.st.roster.size(); ++i)
        if (i != row) other = i;
    EXPECT(other != SIZE_MAX);
    r.st.roster_sel = static_cast<int>(other);
    book::team_line_sync(r.bx());
    EXPECT_EQ(r.world.entities().all()[lt].team_name, typed);
    // Back on him, edit again, then leave the page: the leave commits.
    r.st.roster_sel = static_cast<int>(row);
    book::team_line_sync(r.bx());
    EXPECT_EQ(r.st.team_text, typed);
    r.st.team_focus = true;
    book::team_line_backspace(r.bx());
    const std::string typed2 = r.st.team_text;
    r.st.left_mode = ui::BookLeft::Lawyer;
    book::team_line_sync(r.bx());
    EXPECT_EQ(r.world.entities().all()[lt].team_name, typed2);
    EXPECT_EQ(r.st.team_ent, SIZE_MAX);
    // GOCS v70 round trip.
    const std::string tmp =
        goctest::temp_fixture_dir("goc_u8_team").string() + "_save.gocs";
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp, nullptr));
    r.ent(lt).team_name = "scratch";
    EXPECT(goc::core::load_world_state(r.world, "Scene1", tmp, nullptr));
    EXPECT_EQ(r.world.entities().all()[lt].team_name, typed2);
    // The commit reads at most 50 characters.
    const std::string longname(60, 'x');
    EXPECT(r.cmd.set_team_name({static_cast<std::uint32_t>(lt), longname}).ok);
    EXPECT_EQ(r.world.entities().all()[lt].team_name.size(), 50u);
}

// Employ Police 0x26 (a block area, page 0x1A): any block is a target (0x75FFF0 ph0
// walks to a random pavement point of a set block, 0x760560 -> 0x606700).
GOC_TEST(u8_employ_police_pick_set_is_every_cell) {
    BookRig r("u8emp");
    if (!r.load() || !r.world.grid()) {
        std::printf(kSkipU8);
        return;
    }
    const goc::core::CityGrid& g = *r.world.grid();
    int n = 0;
    for (int y = 0; y < static_cast<int>(g.fine_height()); y += 7)
        for (int x = 0; x < static_cast<int>(g.fine_width()); x += 7) {
            EXPECT(goc::game::pick_cell_ok(g, x, y, r.human(), OrderKind::EmployPolice));
            ++n;
        }
    EXPECT(n > 0);
    EXPECT_EQ(ui::area_pick_mode(static_cast<int>(OrderKind::EmployPolice)), 3);
}

// GOCS v70 ladder: a v70 image carries the edited names; a v69 image (the same bytes
// stamped 69) reads the rebuild's authored names and gives a lieutenant without
// one, here a hood promoted in play, the promotion default (CHOICE.4).
GOC_TEST(u8_savestate_v70_team_name_ladder) {
    BookRig r("u8lad");
    if (!r.load()) {
        std::printf(kSkipU8);
        return;
    }
    const int h = r.human();
    std::size_t lt = SIZE_MAX, hood = SIZE_MAX;
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].gang != h) continue;
        if (lt == SIZE_MAX && all[i].raw_tag == 28 && !all[i].team_name.empty()) lt = i;
        if (hood == SIZE_MAX && all[i].raw_tag == 29) hood = i;
    }
    EXPECT(lt != SIZE_MAX && hood != SIZE_MAX);
    if (lt == SIZE_MAX || hood == SIZE_MAX) return;
    const std::string authored = all[lt].team_name;
    EXPECT(r.cmd.set_team_name({static_cast<std::uint32_t>(lt), "Edited Name"}).ok);
    EXPECT(r.world.promote_member(hood, 0));
    r.ent(hood).team_name = "Promoted Edit";
    const std::string tmp = goctest::temp_fixture("goc_u8_v70_team");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    {
        BookRig r2("u8lad2");
        EXPECT(r2.load());
        EXPECT(goc::core::load_world_state(r2.world, "Scene1", tmp));
        EXPECT_EQ(r2.world.entities().all()[lt].team_name, std::string("Edited Name"));
        EXPECT_EQ(r2.world.entities().all()[hood].team_name, std::string("Promoted Edit"));
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 69));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        BookRig r3("u8lad3");
        EXPECT(r3.load());
        EXPECT(goc::core::load_world_state(r3.world, "Scene1", tmp));
        const auto& a3 = r3.world.entities().all();
        EXPECT_EQ(a3[lt].team_name, authored);
        EXPECT_EQ(static_cast<int>(a3[hood].raw_tag), 28);
        EXPECT_EQ(a3[hood].team_name, r3.world.default_team_name(a3[hood]));
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}
