// pins: the StreetScreen's world pass, moved out of run()
// verbatim — the camera clamp into the projected extent; and the
// re-pin of the selected-cell marker (retail paints none).
#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/frame_context.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/hud_style.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/street_screen.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace {

struct StreetRig {
    goc::core::World world;
    goc::game::WorldQueries wq{world, nullptr, nullptr};
    goc::game::AppAssets assets;
    goc::game::ui::RooftopWindow rooftop{assets};
    goc::game::ui::CityPlanWindow city_plan{assets};
    goc::game::ui::StreetScreen street{world, wq, assets, rooftop, city_plan};
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    StreetRig() {
        fb.w = 320;
        fb.h = 240;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{0, 0, 0, 255});
    }
    goc::game::FrameContext frame() { return {fb, cam, 1, sel}; }
};

int count_accent(const goc::present::Framebuffer& fb) {
    int n = 0;
    for (const auto& p : fb.px)
        if (p.r == goc::game::kAccent.r && p.g == goc::game::kAccent.g &&
            p.b == goc::game::kAccent.b)
            ++n;
    return n;
}

}  // namespace

// The marker. RE-PINNED (user bug 2026-11-12, "the gold box
// outline is very unaligned"): this test pinned a 2-px kAccent box of 96x48
// about (cell_to_iso + (48, 16)) once a cell was selected. Retail paints no
// outline for an inspected cell at all - the street draw 0x7074E0 composes,
// then draws the title, the label list, the cell chip, the order strip and
// the drag box, none of them anchored on a selection, and the compose reads
// no selection state so the box is gone: with a building
// selected the street pass paints the world and nothing else.
GOC_TEST(street_screen_marker_only_with_selection) {
    rev3::BookRig b("street_marker");
    if (!b.load() || !b.session->view) {
        std::puts("  [skip] no GOG install");
        return;
    }
    goc::game::ui::RooftopWindow rooftop{b.assets};
    goc::game::ui::CityPlanWindow city_plan{b.assets};
    goc::game::ui::StreetScreen street{b.world, *b.wq, b.assets, rooftop,
                                       city_plan};
    street.view = b.session->view.get();
    goc::present::Framebuffer fb, ref;
    fb.w = ref.w = 640;
    fb.h = ref.h = 480;
    fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                 goc::assets::Rgba{0, 0, 0, 255});
    ref.px = fb.px;
    goc::present::Camera cam;
    goc::game::Selection sel;
    for (const goc::core::GangDef& g : b.world.gangs())
        if (g.human && g.hq_col >= 0) {
            sel.active = true;     // the HQ, inspected
            sel.fc = g.hq_col;
            sel.fr = g.hq_row;
            int sx = 0, sy = 0;
            goc::present::IsoView::cell_to_iso(g.hq_col, g.hq_row, sx, sy);
            cam.set_focus(static_cast<float>(sx + 48),
                          static_cast<float>(sy + 16));
        }
    EXPECT(sel.active);
    street.view->set_anim_time(b.world.sim_ticks());
    street.view->render(ref, cam);
    street.view->render_entities(ref, cam, b.world.entities());
    goc::game::FrameContext fc{fb, cam, 1, sel};
    street.draw(fc);
    int diff = 0;
    for (std::size_t i = 0; i < fb.px.size(); ++i)
        if (fb.px[i].r != ref.px[i].r || fb.px[i].g != ref.px[i].g ||
            fb.px[i].b != ref.px[i].b)
            ++diff;
    EXPECT_EQ(diff, 0);
    EXPECT_EQ(count_accent(fb), count_accent(ref));
}

// The clamp with no grid: nothing to clamp to, the focus stays.
// item 4 re-pinned this test (it was street_screen_clamp_pulls_focus_into_
// extent): it pinned the stage-1 extent box (the whole viewport
// kept inside the map's projected box), which retail does not have - every
// street scroll writer clamps only the map point under the client centre
// to the map rectangle (0x7079B0 / 0x7078E0 / 0x7090C0, bounds from the
// ctor 0x706E30), and with no map there is no rectangle. The retail clamp
// is covered by the u5_street_scroll_* tests (test_lane_u5.cpp).
GOC_TEST(street_screen_clamp_without_a_grid_leaves_the_focus) {
    StreetRig r;
    r.cam.set_focus(-9000.0f, 9000.0f);
    auto fc = r.frame();
    r.street.clamp_camera(fc);
    EXPECT(r.cam.x() == -9000.0f && r.cam.y() == 9000.0f);
}
