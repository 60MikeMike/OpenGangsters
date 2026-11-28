// (user bug, 2026-11-12): the street view's person name labels.
// Retail keeps a LIST of labels on the street view (view +0x1D0 vector, one
// 16-byte record per labelled person) that only its triggers fill and that
// the 4000 ms deadline view +0x174 empties (0x709380 L119); the draw 0x70E160
// paints exactly that list. The recode painted one over every live member of
// the player's gang on every frame. "Street person labels".
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/ui/biz_popup.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_overlays.h"
#include "game/ui/street_screen.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::present::IsoView;

// Scene1 at the start of week 1 with the street camera where the session
// parks it: on the human gang's HQ (app.cpp park_camera_at_hq).
struct LabelRig {
    rev3::BookRig book;
    goc::game::ui::RooftopWindow rooftop{book.assets};
    goc::game::ui::CityPlanWindow city_plan{book.assets};
    goc::game::ui::StreetScreen street{book.world, *book.wq, book.assets,
                                       rooftop, city_plan};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    bool ok = false;
    int hq_col = -1, hq_row = -1;

    explicit LabelRig(const char* tag) : book(tag) {
        ok = book.load() && book.session->view != nullptr;
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        if (!ok) return;
        street.view = book.session->view.get();
        for (const goc::core::GangDef& g : book.world.gangs())
            if (g.human && g.hq_col >= 0) {
                hq_col = g.hq_col;
                hq_row = g.hq_row;
                int sx = 0, sy = 0;
                IsoView::cell_to_iso(g.hq_col, g.hq_row, sx, sy);
                cam.set_focus(static_cast<float>(sx + 48),
                              static_cast<float>(sy + 16));
            }
    }
    goc::game::FrameContext frame() { return {fb, cam, 1, sel}; }
    const std::vector<Entity>& all() const {
        return book.world.entities().all();
    }
    // The world render alone: what the street pass paints under any label.
    Framebuffer world_only() {
        Framebuffer ref;
        ref.w = fb.w;
        ref.h = fb.h;
        ref.px.assign(fb.px.size(), Rgba{0, 0, 0, 255});
        street.view->set_anim_time(book.world.sim_ticks());
        street.view->render(ref, cam);
        street.view->render_entities(ref, cam, book.world.entities());
        return ref;
    }
    // The human gang's live roster members whose cell projects into the
    // frame (the people the always-on pass labelled).
    int members_in_frame() const {
        const int h = book.human();
        int n = 0;
        for (const Entity& e : all()) {
            if (!e.alive || e.gang != h) continue;
            if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
            int sx = 0, sy = 0;
            IsoView::cell_to_iso(e.fine_col, e.fine_row, sx, sy);
            float px = 0.0f, py = 0.0f;
            cam.world_to_screen(static_cast<float>(sx), static_cast<float>(sy),
                                static_cast<float>(fb.w),
                                static_cast<float>(fb.h), px, py);
            if (px > 100 && px < fb.w - 100 && py > 100 && py < fb.h - 100) ++n;
        }
        return n;
    }
    // The first live human-gang person with `tag` (SIZE_MAX none).
    std::size_t member(int tag, std::size_t skip = 0) const {
        const int h = book.human();
        for (std::size_t i = 0; i < all().size(); ++i) {
            const Entity& e = all()[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == h &&
                e.raw_tag == tag && skip-- == 0)
                return i;
        }
        return SIZE_MAX;
    }
    // The n-th flat, single-level cell scanning outward from the HQ: open
    // ground, where the view draws a walker.
    bool flat_cell(int n, int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 1; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy) != r)
                        continue;
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(rr));
                    if (!cell || cell->type != 0 || cell->levels.size() > 1)
                        continue;
                    if (n-- == 0) {
                        col = c;
                        row = rr;
                        return true;
                    }
                }
        return false;
    }
    // The nearest multi-level cell to the HQ: inside a building, where the
    // view draws no walker.
    bool built_cell(int& col, int& row) const {
        const goc::core::CityGrid& g = *book.world.grid();
        for (int r = 0; r < 40; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    const int c = hq_col + dx, rr = hq_row + dy;
                    if (c < 0 || rr < 0) continue;
                    const goc::core::Cell* cell =
                        g.at(static_cast<std::uint32_t>(c),
                             static_cast<std::uint32_t>(rr));
                    if (!cell || cell->levels.size() <= 1) continue;
                    col = c;
                    row = rr;
                    return true;
                }
        return false;
    }
    // Stand entity `i` in the middle of the n-th flat cell.
    void stand_outdoors(std::size_t i, int n) {
        int c = 0, r = 0;
        if (!flat_cell(n, c, r)) return;
        Entity& e = book.ent(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    // Retail's map point for a person (0x7380D0: x = wx + wy,
    // y = (wy - wx) / 2 - 48 against the scroll; the compose runs one row
    // above it, 0x5C5400 step 3), through this camera.
    void map_point(std::size_t i, float& sx, float& sy) const {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.world_to_screen(static_cast<float>(wx + wy),
                            static_cast<float>((wy - wx) / 2 - 48 - 1),
                            static_cast<float>(fb.w), static_cast<float>(fb.h),
                            sx, sy);
    }
    void look_at(std::size_t i) {
        const Entity& e = all()[i];
        const int wx = 96 * e.fine_col + e.sub_x;
        const int wy = 96 * e.fine_row + e.sub_y;
        cam.set_focus(static_cast<float>(wx + wy),
                      static_cast<float>((wy - wx) / 2 - 49));
    }
    bool labelled(std::size_t i) const {
        for (const auto& l : street.labels())
            if (l.ent == i) return true;
        return false;
    }
};

int differing(const Framebuffer& a, const Framebuffer& b) {
    int n = 0;
    for (std::size_t i = 0; i < a.px.size() && i < b.px.size(); ++i) {
        const Rgba& p = a.px[i];
        const Rgba& q = b.px[i];
        if (p.r != q.r || p.g != q.g || p.b != q.b) ++n;
    }
    return n;
}

bool skip(const LabelRig& r) {
    if (r.ok && r.book.assets.ui_font && r.hq_col >= 0) return false;
    std::puts("  [skip] no GOG install");
    return true;
}

}  // namespace

// The report: "when I start the week it starts showing my HQ ... my HQ shows
// big name plates". Nothing clicked, nothing selected, the pointer nowhere:
// the street pass paints the world and nothing else (the label list +0x1D0
// is empty until a trigger fills it; 0x70E160 returns on an empty list).
GOC_TEST(u1_no_person_label_at_week_start_over_the_hq) {
    LabelRig r("u1_weekstart");
    if (skip(r)) return;
    // The men are there (inside the HQ, undrawn) - the old pass labelled them.
    EXPECT(r.members_in_frame() > 0);
    const Framebuffer ref = r.world_only();
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT_EQ(differing(r.fb, ref), 0);
    EXPECT(r.street.labels().empty());
}

// The deadline: every trigger arms 4000 ms (view +0x174) and the update
// drops the whole list once it has passed (0x709380 L119-L145).
GOC_TEST(u1_labels_expire_together_after_4s) {
    LabelRig r("u1_expire");
    if (skip(r)) return;
    const std::size_t hood = r.member(29), lt = r.member(28);
    EXPECT(hood != SIZE_MAX && lt != SIZE_MAX);
    if (hood == SIZE_MAX || lt == SIZE_MAX) return;
    r.street.show_label(hood);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    r.street.tick_labels(3.0);
    // A later trigger re-arms the one deadline for both.
    r.street.show_label(lt);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    r.street.tick_labels(3.9);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    const Framebuffer ref = r.world_only();
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT(differing(r.fb, ref) > 0);   // the labels are on the frame
    r.street.tick_labels(0.2);
    EXPECT(r.street.labels().empty());
    r.street.draw(fc);
    EXPECT_EQ(differing(r.fb, ref), 0);
}

// The draw 0x70E160: left = x - (w >> 1), top = y - h - 40 from the
// person's map point (0x7380D0); the list is kept sorted by top.
GOC_TEST(u1_label_sits_40px_over_the_map_point) {
    LabelRig r("u1_place");
    if (skip(r)) return;
    const std::size_t a = r.member(29), b = r.member(28);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    r.stand_outdoors(a, 0);
    r.stand_outdoors(b, 3);
    r.look_at(a);
    // Pushed lower-on-screen first: the draw sorts by top.
    const bool a_lower = [&] {
        float ax = 0, ay = 0, bx = 0, by = 0;
        r.map_point(a, ax, ay);
        r.map_point(b, bx, by);
        return ay > by;
    }();
    r.street.show_label(a_lower ? a : b);
    r.street.show_label(a_lower ? b : a);
    auto fc = r.frame();
    r.street.draw(fc);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    if (r.street.labels().size() != 2) return;
    EXPECT(r.street.labels()[0].y <= r.street.labels()[1].y);
    for (const auto& l : r.street.labels()) {
        float sx = 0.0f, sy = 0.0f;
        r.map_point(l.ent, sx, sy);
        EXPECT(l.w > 6 && l.h > 6);
        EXPECT_EQ(l.x, static_cast<int>(sx) - (l.w >> 1));
        EXPECT_EQ(l.y, static_cast<int>(sy) - l.h - 40);
    }
    // The chip is on the frame where the record says (its rule, palette 213).
    r.street.clear_labels();
    r.street.show_label(a);
    r.street.draw(fc);
    const auto& l0 = r.street.labels()[0];
    const Rgba rule = (*r.book.assets.pal)[213];
    const Rgba& edge =
        r.fb.px[static_cast<std::size_t>(l0.y) * r.fb.w + l0.x];
    EXPECT(edge.r == rule.r && edge.g == rule.g && edge.b == rule.b);
}

// T1 (0x708470 L230-L415): a press on a DRAWN person empties the list and
// labels him - anyone, not only the player's men - and the cell under him
// is not picked.
GOC_TEST(u1_press_on_a_drawn_person_labels_him) {
    LabelRig r("u1_press");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    // Someone who is not ours.
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive &&
            r.all()[i].gang != r.book.human() && !r.all()[i].aboard &&
            !r.all()[i].custody && r.all()[i].raw_tag != 21 &&
            r.all()[i].raw_tag != 22) {
            other = i;
            break;
        }
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    r.stand_outdoors(hood, 0);
    r.stand_outdoors(other, 4);
    r.look_at(hood);
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster, r.book.st.roster_sel);
    auto fc = r.frame();
    goc::platform::InputFrame in;
    float sx = 0.0f, sy = 0.0f;
    r.map_point(hood, sx, sy);
    in.clicked = true;
    in.click_x = sx;
    in.click_y = sy - 20.0f;   // his body, over the map point
    EXPECT_EQ(r.street.person_at(fc, in.click_x, in.click_y), hood);
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(hood));
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    EXPECT(!chip.active);     // the cell was not picked
    EXPECT(!r.sel.active);
    // A press on another person replaces it (L254-L278 empties the list).
    r.map_point(other, sx, sy);
    in.click_x = sx;
    in.click_y = sy - 20.0f;
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(other));
    // A press on open ground leaves the list to its deadline and goes to
    // the cell as before.
    in.click_x = sx + 300.0f;
    in.click_y = sy + 150.0f;
    EXPECT_EQ(r.street.person_at(fc, in.click_x, in.click_y), SIZE_MAX);
    r.street.world_click(fc, in, chip, popup, false);
    EXPECT(r.labelled(other));
}

// A man the view does not draw has no hit-rect (0x5C6010 walks the compose's
// own list): the HQ's occupants are not pickable through its walls.
GOC_TEST(u1_a_man_indoors_is_not_pickable) {
    LabelRig r("u1_indoors");
    if (skip(r)) return;
    auto fc = r.frame();
    int indoors = 0;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.alive ||
            e.gang != r.book.human())
            continue;
        const goc::core::Cell* c = r.book.world.grid()->at(e.fine_col, e.fine_row);
        if (!c || c->levels.size() <= 1) continue;
        ++indoors;
        float sx = 0.0f, sy = 0.0f;
        r.map_point(i, sx, sy);
        int x0, y0, x1, y1;
        EXPECT(!r.street.person_box(fc, i, x0, y0, x1, y1));
        EXPECT(!r.street.person_click(fc, sx, sy - 20.0f) || !r.labelled(i));
    }
    EXPECT(indoors > 0);
    // Esc empties the list (0x709380 L449-L535).
    const std::size_t hood = r.member(29);
    if (hood == SIZE_MAX) return;
    r.street.show_label(hood);
    goc::platform::InputFrame in;
    in.escape = true;
    r.street.label_input(fc, goc::game::ActionFrame::route(in), in, false,
                         1.0 / 60.0);
    EXPECT(r.street.labels().empty());
}

// 0x70E340 L37-L50: line 1 is the forename (vt+0x70), line 2 the surname
// (vt+0x74) - for anyone, no rank word, no nickname; "%s %c" with the
// activity glyph only on the local gang's 28 / 29 / 31.
GOC_TEST(u1_label_reads_forename_over_surname) {
    LabelRig r("u1_lines");
    if (skip(r)) return;
    const std::size_t hood = r.member(29);
    std::size_t civ = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].kind == EntityKind::Person && r.all()[i].alive &&
            r.all()[i].gang < 0) {
            civ = i;
            break;
        }
    EXPECT(hood != SIZE_MAX && civ != SIZE_MAX);
    if (hood == SIZE_MAX || civ == SIZE_MAX) return;
    std::string first, nick, sur;
    EXPECT(r.book.wq->person_triple(r.all()[hood], first, nick, sur));
    r.street.show_label(hood);
    r.street.show_label(civ);
    EXPECT_EQ(r.street.labels().size(), std::size_t{2});
    if (r.street.labels().size() != 2) return;
    const auto& lh = r.street.labels()[0];
    EXPECT_EQ(lh.line1, first);
    EXPECT(lh.line1.find('"') == std::string::npos);
    // The glyph of his state (idle at week start: Stop, TextFont frame 25).
    const unsigned char gl = goc::game::ui::activity_glyph(
        true, r.all()[hood].vehicle_index1 != 0,
        r.book.wq->order_status_text(hood) != "No current orders.");
    EXPECT(gl != goc::game::ui::kGlyphNone);
    EXPECT_EQ(lh.line2, sur + ' ' + static_cast<char>(gl));
    EXPECT(r.book.wq->person_triple(r.all()[civ], first, nick, sur));
    const auto& lc = r.street.labels()[1];
    EXPECT_EQ(lc.line1, first);
    EXPECT_EQ(lc.line2, sur);   // not ours: no glyph
}

// T2 (0x709380 L148-L358): key n steps through lieutenant n and his team -
// the lieutenant himself only while he has an order - centres the view on
// the man, APPENDS his label and re-arms the deadline.
GOC_TEST(u1_team_key_steps_through_a_lieutenants_team) {
    LabelRig r("u1_teamkey");
    if (skip(r)) return;
    const std::size_t lt = r.member(28);
    const std::size_t h0 = r.member(29), h1 = r.member(29, 1);
    EXPECT(lt != SIZE_MAX && h0 != SIZE_MAX && h1 != SIZE_MAX);
    if (lt == SIZE_MAX || h0 == SIZE_MAX || h1 == SIZE_MAX) return;
    const auto has_order = [&] {
        const goc::core::OrderQueue* q = r.book.world.orders().queue(lt);
        return q && q->current() != nullptr;
    };
    auto fc = r.frame();
    const double dt = 1.0 / 60.0;
    // Week start: the lieutenant has no order, so he is not in his own cycle
    // (L202-L212); with nobody crewed under him the key does nothing.
    EXPECT(!has_order());
    for (std::size_t i = 0; i < r.all().size(); ++i)
        if (r.all()[i].crew_leader_index1 == lt + 1)
            r.book.ent(i).crew_leader_index1 = 0;
    EXPECT(!r.street.team_key(0, r.cam));
    EXPECT(r.street.labels().empty());
    // Two hoods crewed under him (store order = the list order), one of
    // them inside a building.
    {
        int bc = -1, br = -1;
        EXPECT(r.built_cell(bc, br));
        r.book.ent(h0).fine_col = static_cast<std::uint16_t>(bc);
        r.book.ent(h0).fine_row = static_cast<std::uint16_t>(br);
    }
    r.book.ent(h0).crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    r.book.ent(h1).crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;
    const std::vector<std::size_t> cycle{std::min(h0, h1), std::max(h0, h1)};
    int undrawn = 0;
    for (std::size_t step = 0; step <= cycle.size(); ++step) {
        const std::size_t who = cycle[step % cycle.size()];
        goc::platform::InputFrame in;
        in.text = "1";
        r.street.tick_labels(1.0);
        r.street.label_input(fc, goc::game::ActionFrame::route(in), in, false,
                             dt);
        EXPECT_EQ(r.street.labels().size(), step + 1);   // appended
        EXPECT(!r.street.labels().empty() &&
               r.street.labels().back().ent == who);
        EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
        // He is at the centre of the view, drawn or not.
        float sx = 0.0f, sy = 0.0f;
        r.map_point(who, sx, sy);
        EXPECT(sx > r.fb.w / 2 - 2 && sx < r.fb.w / 2 + 2);
        EXPECT(sy > r.fb.h / 2 - 2 && sy < r.fb.h / 2 + 2);
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!r.street.person_box(fc, who, x0, y0, x1, y1)) ++undrawn;
    }
    // Unlike the press and the drag box, this trigger does not ask whether
    // the man is drawn (0x709380 L262-L320 has no such test): a team waiting
    // inside a building is centred on and labelled all the same.
    EXPECT(undrawn > 0);
    // Once the lieutenant has an order he joins the cycle as its index 0.
    // The index stands at 1 after the wrap above: hood, hood, then him.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Stand;
    r.book.world.orders().assign(lt, o);
    EXPECT(has_order());
    r.street.clear_labels();
    for (const std::size_t who : {cycle[0], cycle[1], lt, cycle[0]}) {
        EXPECT(r.street.team_key(0, r.cam));
        EXPECT(!r.street.labels().empty() &&
               r.street.labels().back().ent == who);
    }
    // A key past the lieutenant list does nothing (L171); the street's keys
    // and the book's roster rows are separate bindings of the same digits.
    const std::size_t before = r.street.labels().size();
    int lts = 0;
    while (r.member(28, static_cast<std::size_t>(lts)) != SIZE_MAX) ++lts;
    if (lts < 8) EXPECT(!r.street.team_key(lts, r.cam));
    EXPECT(!r.street.team_key(8, r.cam));
    EXPECT_EQ(r.street.labels().size(), before);
    goc::platform::InputFrame in;
    in.text = "1";
    const goc::game::ActionFrame act = goc::game::ActionFrame::route(in);
    EXPECT(act.fired(goc::game::Action::TeamKey1, goc::game::kCtxStreet));
    EXPECT(!act.fired(goc::game::Action::TeamKey1, goc::game::kCtxBookPage));
    EXPECT(act.fired(goc::game::Action::RosterSlot1, goc::game::kCtxBookPage));
}

// T3 (0x709380 L610-L634 + 0x70DC10): a held, moved press drags a box; its
// release labels every drawn person wholly inside - at most 30 - after
// emptying the list unless Ctrl is held. No box while an order mode is armed.
GOC_TEST(u1_drag_box_labels_the_people_inside) {
    LabelRig r("u1_box");
    if (skip(r)) return;
    // 35 people on one open cell, one more elsewhere.
    std::vector<std::size_t> crowd;
    std::size_t apart = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag == 21 ||
            e.raw_tag == 22)
            continue;
        if (crowd.size() < 35)
            crowd.push_back(i);
        else if (apart == SIZE_MAX)
            apart = i;
    }
    EXPECT_EQ(crowd.size(), std::size_t{35});
    EXPECT(apart != SIZE_MAX);
    if (crowd.size() != 35 || apart == SIZE_MAX) return;
    for (std::size_t i : crowd) r.stand_outdoors(i, 0);
    r.stand_outdoors(apart, 6);
    r.look_at(crowd[0]);
    auto fc = r.frame();
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    EXPECT(r.street.person_box(fc, crowd[0], x0, y0, x1, y1));
    int ax0 = 0, ay0 = 0, ax1 = 0, ay1 = 0;
    EXPECT(r.street.person_box(fc, apart, ax0, ay0, ax1, ay1));
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster, r.book.st.roster_sel);
    const goc::game::ActionFrame none;
    const double dt = 1.0 / 60.0;
    const auto drag = [&](float fx, float fy, float tx, float ty, bool ctrl,
                          bool armed) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = fx;
        in.click_y = in.mouse_y = fy;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT(!r.street.box_live());   // held, not moved
        in.clicked = false;
        in.mouse_x = tx;
        in.mouse_y = ty;
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT_EQ(r.street.box_live(), !armed);
        in.lmb_down = false;
        in.ctrl = ctrl;
        r.street.label_input(fc, none, in, armed, dt);
        EXPECT(!r.street.box_live());
    };
    // Round the crowd: 30 of the 35, and not the man who stands apart.
    drag(static_cast<float>(x0 - 6), static_cast<float>(y0 - 6),
         static_cast<float>(x1 + 6), static_cast<float>(y1 + 6), false, false);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(goc::game::ui::kLabelBoxCap));
    EXPECT(!r.labelled(apart));
    EXPECT(r.street.labels_left() == goc::game::ui::kLabelSeconds);
    // A box that only cuts through a body labels nobody and, without Ctrl,
    // empties the list.
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(ax1 - 4), static_cast<float>(ay1 + 6), false, false);
    EXPECT(r.street.labels().empty());
    // Round the man apart; then, with Ctrl, round the crowd: his stays.
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(ax1 + 6), static_cast<float>(ay1 + 6), false, false);
    EXPECT_EQ(r.street.labels().size(), std::size_t{1});
    EXPECT(r.labelled(apart));
    drag(static_cast<float>(x0 - 6), static_cast<float>(y0 - 6),
         static_cast<float>(x1 + 6), static_cast<float>(y1 + 6), true, false);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(1 + goc::game::ui::kLabelBoxCap));
    EXPECT(r.labelled(apart));
    // An armed order mode owns the pointer: no box, the list untouched.
    drag(static_cast<float>(ax0 - 6), static_cast<float>(ay0 - 6),
         static_cast<float>(ax1 + 6), static_cast<float>(ay1 + 6), false, true);
    EXPECT_EQ(r.street.labels().size(),
              static_cast<std::size_t>(1 + goc::game::ui::kLabelBoxCap));
}

// The press and the drag box take their people from the compose's hit-rect
// list (0x5C6010 / 0x5C6080 over map+0x25D4, one rect per sprite the compose
// drew): a man indoors and a man riding in a car have none.
GOC_TEST(u1_press_and_box_skip_men_indoors_and_aboard) {
    LabelRig r("u1_undrawn");
    if (skip(r)) return;
    const std::size_t walker = r.member(29), rider = r.member(29, 1);
    std::size_t inside = SIZE_MAX;
    for (std::size_t i = 0; i < r.all().size(); ++i) {
        const Entity& e = r.all()[i];
        if (e.kind != EntityKind::Person || !e.on_map() || i == walker ||
            i == rider)
            continue;
        const goc::core::Cell* c =
            r.book.world.grid()->at(e.fine_col, e.fine_row);
        if (c && c->levels.size() > 1) {
            inside = i;
            break;
        }
    }
    EXPECT(walker != SIZE_MAX && rider != SIZE_MAX && inside != SIZE_MAX);
    if (walker == SIZE_MAX || rider == SIZE_MAX || inside == SIZE_MAX) return;
    // The walker and the rider share an open cell; the rider is in a car.
    r.stand_outdoors(walker, 0);
    r.stand_outdoors(rider, 0);
    r.book.ent(rider).aboard = true;
    r.look_at(walker);
    auto fc = r.frame();
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, ux0 = 0, uy0 = 0, ux1 = 0, uy1 = 0;
    EXPECT(r.street.person_box(fc, walker, x0, y0, x1, y1));
    EXPECT(!r.street.person_box(fc, rider, ux0, uy0, ux1, uy1));
    EXPECT(!r.street.person_box(fc, inside, ux0, uy0, ux1, uy1));
    goc::game::ui::ChipState chip;
    goc::game::ui::BizPopupWindow popup(
        *r.book.ctx, *r.book.wq, r.book.cues,
        [](std::uint32_t) -> const goc::assets::Sprite* { return nullptr; },
        r.book.st.roster, r.book.st.roster_sel);
    const goc::game::ActionFrame none;
    const auto drag = [&](float fx, float fy, float tx, float ty) {
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = fx;
        in.click_y = in.mouse_y = fy;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        in.clicked = false;
        in.mouse_x = tx;
        in.mouse_y = ty;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        in.lmb_down = false;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
    };
    // A press on the shared spot takes the walker, never the rider.
    float sx = 0.0f, sy = 0.0f;
    r.map_point(rider, sx, sy);
    EXPECT_EQ(r.street.person_at(fc, sx, sy - 20.0f), walker);
    // A box round both labels the walker only.
    drag(static_cast<float>(x0 - 8), static_cast<float>(y0 - 8),
         static_cast<float>(x1 + 8), static_cast<float>(y1 + 8));
    EXPECT(r.labelled(walker));
    EXPECT(!r.labelled(rider));
    // A press on the walker that drifts 1 px before the release is a press,
    // not a drag (retail's pointer moves in 2-px steps, 0x765550): his label
    // stays. Two px is a drag, and its empty box takes the label away.
    {
        r.map_point(walker, sx, sy);
        goc::platform::InputFrame in;
        in.clicked = true;
        in.click_x = in.mouse_x = sx;
        in.click_y = in.mouse_y = sy - 20.0f;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT_EQ(r.street.labels().size(), std::size_t{1});
        in.clicked = false;
        in.mouse_x += 1.0f;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(!r.street.box_live());
        in.lmb_down = false;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(r.labelled(walker));
        in.clicked = true;
        in.mouse_x = in.click_x;
        in.lmb_down = true;
        r.street.world_click(fc, in, chip, popup, false);
        in.clicked = false;
        in.mouse_x += 2.0f;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(r.street.box_live());
        in.lmb_down = false;
        r.street.label_input(fc, none, in, false, 1.0 / 60.0);
        EXPECT(!r.labelled(walker));
    }
    // A box round where the man indoors stands labels nobody for him, and a
    // press there does not find him.
    r.look_at(inside);
    r.map_point(inside, sx, sy);
    EXPECT(r.street.person_at(fc, sx, sy - 20.0f) != inside);
    drag(sx - 40.0f, sy - 70.0f, sx + 40.0f, sy + 30.0f);
    EXPECT(!r.labelled(inside));
}

// The armed verbs' person pick (0x708470 hands the sprite under the press to
// ArmedOrder_IssueOnTarget 0x70C6D0): the man under the pointer is the
// target. The old pick measured 22 px about cell_to_iso + (48, 16) - a point
// some 80 px down-left of where he is drawn - so a press on him was denied.
GOC_TEST(u1_armed_click_targets_the_man_under_the_press) {
    LabelRig r("u1_armed");
    if (skip(r)) return;
    const std::size_t actor = r.member(29), target = r.member(29, 1);
    EXPECT(actor != SIZE_MAX && target != SIZE_MAX);
    if (actor == SIZE_MAX || target == SIZE_MAX) return;
    r.stand_outdoors(target, 0);
    r.look_at(target);
    auto fc = r.frame();
    goc::game::PickMode pick = goc::game::PickArmed{0};   // F1: kill
    goc::platform::InputFrame in;
    float sx = 0.0f, sy = 0.0f;
    r.map_point(target, sx, sy);
    in.clicked = true;
    in.click_x = sx;
    in.click_y = sy - 20.0f;   // his body
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, actor, 1.0f, r.book.cmd, r.book.cues);
    EXPECT_EQ(r.book.cues.rows.size(), std::size_t{1});
    EXPECT(!r.book.cues.rows.empty() &&
           r.book.cues.rows[0] == rev3::UiCue::Click);   // issued
    // The old pick point is empty road: denied.
    pick = goc::game::PickArmed{0};   // retail 0x70C6D0 -> 0x70DA90(0): the issue disarmed; re-arm
    in.click_x = sx - 48.0f;
    in.click_y = sy + 65.0f;
    r.book.cues.rows.clear();
    r.street.armed_click(fc, in, pick, actor, 1.0f, r.book.cmd, r.book.cues);
    EXPECT(!r.book.cues.rows.empty() &&
           r.book.cues.rows[0] == rev3::UiCue::Invalid);
}
