// / pins: the street view's floating-window stack
// (game/ui/window_stack.h) — ONE z-order shared by the click routing, the
// cursor pick and the paint (retail's window list), with recording fake
// windows standing in for the real ones.
#include <string>
#include <vector>

#include "game/frame_context.h"
#include "game/ui/window_stack.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::game::FrameContext;
using goc::game::Selection;
using goc::game::ui::FnWindow;
using goc::game::ui::WindowId;
using goc::game::ui::WindowStack;

namespace {

struct Rig {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    FrameContext fc{fb, cam, 2, sel};
    FnWindow wins[goc::game::ui::kWindowCount];
    WindowStack stack;
    std::vector<int> log;   // window ids in call order
    // Per-window scripted answers.
    bool consume[goc::game::ui::kWindowCount] = {};
    int cursor[goc::game::ui::kWindowCount];

    Rig() {
        for (std::size_t i = 0; i < goc::game::ui::kWindowCount; ++i) {
            cursor[i] = -1;
            const int id = static_cast<int>(i);
            wins[i].on_draw = [this, id](FrameContext&) { log.push_back(id); };
            wins[i].on_hit = [this, id](const FrameContext&, float, float) {
                log.push_back(id);
                return cursor[id];
            };
            wins[i].on_click = [this, id](FrameContext&, float, float) {
                log.push_back(id);
                return consume[id];
            };
            stack.bind(static_cast<WindowId>(i), wins[i]);
        }
    }
};

int I(WindowId id) { return static_cast<int>(id); }

}  // namespace

// ONE z-order (retail's window list). The
// front-to-back walk every pass shares: the tooltips, the modal week-end
// interstitial, the floating band (reader, plaque, reveal toast, toast,
// watch windows, business popup — the old paint order), the clock, the
// street strip.
const std::vector<int> kZ = {
    I(WindowId::BizTooltip), I(WindowId::Chip),    I(WindowId::Quit),
    I(WindowId::WeekEnd),
    I(WindowId::Reader),     I(WindowId::Plaque),  I(WindowId::RevealToast),
    I(WindowId::Toast),      I(WindowId::Watch),   I(WindowId::BizPopup),
    I(WindowId::Clock),      I(WindowId::Strip)};

// The click walk is the z-order front-to-back; the first consumer stops
// it (routed the plaque and the watch windows BEFORE the reader they
// paint behind — re-pinned to the one order).
GOC_TEST(window_stack_click_routing_order) {
    Rig r;
    EXPECT(!r.stack.click(r.fc, 1.0f, 1.0f).has_value());
    EXPECT(r.log == kZ);
    r.log.clear();
    r.consume[I(WindowId::Plaque)] = true;
    r.consume[I(WindowId::Clock)] = true;
    const auto hit = r.stack.click(r.fc, 1.0f, 1.0f);
    EXPECT(hit.has_value() && *hit == WindowId::Plaque);
    EXPECT((r.log == std::vector<int>{I(WindowId::BizTooltip),
                                      I(WindowId::Chip), I(WindowId::Quit),
                                      I(WindowId::WeekEnd),
                                      I(WindowId::Reader),
                                      I(WindowId::Plaque)}));
}

// A press raises the consuming floating window to the front of the band
// (0x7357E0 raise flag -> 0x62E830); the pinned bands never move.
GOC_TEST(window_stack_click_raises_the_window) {
    Rig r;
    r.consume[I(WindowId::BizPopup)] = true;
    EXPECT(r.stack.click(r.fc, 1.0f, 1.0f) == WindowId::BizPopup);
    r.log.clear();
    r.stack.draw(r.fc);
    // Back-to-front: the popup now paints over the reader, under the
    // modal interstitial and the tooltips.
    EXPECT((r.log ==
            std::vector<int>{I(WindowId::Strip), I(WindowId::Clock),
                             I(WindowId::Watch), I(WindowId::Toast),
                             I(WindowId::RevealToast), I(WindowId::Plaque),
                             I(WindowId::Reader), I(WindowId::BizPopup),
                             I(WindowId::WeekEnd), I(WindowId::Quit),
                             I(WindowId::Chip), I(WindowId::BizTooltip)}));
    // ...and takes the next press first among the floating windows.
    r.log.clear();
    r.consume[I(WindowId::Reader)] = true;
    EXPECT(r.stack.click(r.fc, 1.0f, 1.0f) == WindowId::BizPopup);
    // Pinned windows do not raise.
    r.stack.raise(WindowId::Clock);
    r.stack.raise(WindowId::Strip);
    EXPECT(r.stack.z_order().back() == WindowId::Strip);
    EXPECT(r.stack.z_order()[r.stack.z_order().size() - 2] == WindowId::Clock);
    // A session build restores the initial order.
    r.stack.reset_order();
    EXPECT(r.stack.z_order() == goc::game::ui::kInitialZ);
}

// The cursor walks the same order; a window answering the client crosshair
// 10 leaves the slot open for the next (the old `want == 10` chaining), any
// other answer stops it. The watch windows and the clock are asked now.
GOC_TEST(window_stack_cursor_ladder) {
    Rig r;
    EXPECT_EQ(r.stack.cursor(r.fc, 1.0f, 1.0f), 10);   // nobody claims
    EXPECT(r.log == kZ);
    r.log.clear();
    r.cursor[I(WindowId::WeekEnd)] = 10;
    r.cursor[I(WindowId::Reader)] = 8;
    r.cursor[I(WindowId::Plaque)] = 9;
    EXPECT_EQ(r.stack.cursor(r.fc, 1.0f, 1.0f), 8);
    EXPECT((r.log == std::vector<int>{I(WindowId::BizTooltip),
                                      I(WindowId::Chip), I(WindowId::Quit),
                                      I(WindowId::WeekEnd),
                                      I(WindowId::Reader)}));
    r.log.clear();
    r.cursor[I(WindowId::WeekEnd)] = -1;
    r.cursor[I(WindowId::Reader)] = -1;
    r.cursor[I(WindowId::Plaque)] = -1;
    r.cursor[I(WindowId::Watch)] = 8;
    EXPECT_EQ(r.stack.cursor(r.fc, 1.0f, 1.0f), 8);
}

// The paint is the z-order back-to-front: the strip, the clock, the
// floating band, the interstitial, the tooltips (front-most — the cursor
// pass paints tooltip text after the draw pass).
GOC_TEST(window_stack_paint_order) {
    Rig r;
    r.stack.draw(r.fc);
    const std::vector<int> back(kZ.rbegin(), kZ.rend());
    EXPECT(r.log == back);
}

// Unbound slots are skipped by every walk.
GOC_TEST(window_stack_unbound_slots) {
    WindowStack s;
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    Selection sel;
    FrameContext fc{fb, cam, 1, sel};
    EXPECT(!s.click(fc, 0.0f, 0.0f).has_value());
    EXPECT_EQ(s.cursor(fc, 0.0f, 0.0f), goc::game::ui::kClientCursor);
    s.draw(fc);
    s.layout(fc);
    FnWindow only;
    int clicks = 0;
    only.on_click = [&](FrameContext&, float, float) { return ++clicks > 0; };
    s.bind(WindowId::Clock, only);
    EXPECT(s.click(fc, 0.0f, 0.0f) == WindowId::Clock);
    EXPECT_EQ(clicks, 1);
    EXPECT(s.get(WindowId::Reader) == nullptr);
}
