// pins: the pad focus ring over widget lists — the first
// d-pad press focuses the widget nearest the cursor, later presses walk
// spatially, inert / dead widgets are skipped, a vanished widget drops the
// focus, and the ring paints only while focus is active.
#include "game/ui/focus_ring.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::game::ui::FocusRing;
using goc::game::ui::WidgetList;

namespace {

WidgetList grid() {
    // A 2x2 grid of buttons plus an inert label and a dead button.
    WidgetList wl;
    const auto act = [] {};
    wl.add(1, {10, 10, 20, 10}, act);
    wl.add(2, {60, 10, 20, 10}, act);
    wl.add(3, {10, 60, 20, 10}, act);
    wl.add(4, {60, 60, 20, 10}, act);
    wl.add(5, {35, 35, 10, 10});                 // no action: not focusable
    wl.add(6, {100, 10, 20, 10}, act).live = false;   // dead: skipped
    return wl;
}

}  // namespace

GOC_TEST(focus_ring_walks_the_widget_list) {
    const WidgetList wl = grid();
    FocusRing f;
    EXPECT(!f.active());
    // First press: the widget nearest the cursor (here: near #4).
    EXPECT(f.step(wl, 1, 0, 70.0f, 66.0f));
    EXPECT_EQ(f.id(), 4);
    EXPECT(f.step(wl, 0, -1, 0.0f, 0.0f));   // up -> #2
    EXPECT_EQ(f.id(), 2);
    EXPECT(f.step(wl, -1, 0, 0.0f, 0.0f));   // left -> #1
    EXPECT_EQ(f.id(), 1);
    EXPECT(!f.step(wl, -1, 0, 0.0f, 0.0f));  // nothing further left
    EXPECT_EQ(f.id(), 1);
    EXPECT(f.step(wl, 0, 1, 0.0f, 0.0f));    // down -> #3 (not the label)
    EXPECT_EQ(f.id(), 3);
    EXPECT(f.cx() == 20.0f && f.cy() == 65.0f);
    // Right from #1 skips the dead #6 beyond #2.
    FocusRing g;
    g.step(wl, 0, 0, 12.0f, 12.0f);
    EXPECT(g.step(wl, 1, 0, 0.0f, 0.0f));
    EXPECT_EQ(g.id(), 2);
    EXPECT(!g.step(wl, 1, 0, 0.0f, 0.0f));
    // The focused widget gone from the next frame's list: focus drops.
    WidgetList other;
    other.add(9, {0, 0, 5, 5}, [] {});
    g.refresh(other);
    EXPECT(!g.active());
}

GOC_TEST(focus_ring_paints_only_while_active) {
    goc::present::Framebuffer fb;
    fb.w = 64;
    fb.h = 64;
    const goc::assets::Rgba bg{0, 0, 0, 255}, ring{255, 0, 0, 255};
    fb.px.assign(64 * 64, bg);
    FocusRing f;
    goc::game::ui::draw_focus_ring(fb, f, ring);
    int lit = 0;
    for (const auto& p : fb.px) lit += p.r == 255;
    EXPECT_EQ(lit, 0);
    WidgetList wl;
    wl.add(1, {20, 20, 10, 10}, [] {});
    f.step(wl, 0, 1, 25.0f, 25.0f);
    goc::game::ui::draw_focus_ring(fb, f, ring);
    for (const auto& p : fb.px) lit += p.r == 255;
    // A 14x14 box with a 2-px rule just outside the 10x10 widget.
    EXPECT_EQ(lit, 14 * 14 - 10 * 10);
}
