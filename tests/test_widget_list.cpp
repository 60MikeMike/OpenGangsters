// pins: the per-frame widget list (game/ui/widget.h) and
// its first consumer, the telegram reader's control rows (game/ui/
// msg_reader.h) — one geometry the draw, the cursor pick and the click
// routing all read instead of four rect lambdas re-derived per pass.
#include <string>
#include <vector>

#include "game/frame_context.h"
#include "game/ui/msg_reader.h"
#include "game/ui/screen.h"
#include "game/ui/widget.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

using goc::game::FrameContext;
using goc::game::ui::Widget;
using goc::game::ui::WidgetList;
using goc::game::ui::WidgetRect;

namespace {

// A minimal Screen: one widget laid out per frame on the chrome tier.
class ProbeScreen final : public goc::game::ui::Screen {
public:
    int draws = 0;
    void layout(const FrameContext& fc) override {
        widgets_.clear();
        widgets_.add(5, {0, 0, 10 * fc.wnd_scale, 10});
    }
    void draw(FrameContext&) override { ++draws; }
};

}  // namespace

// The Screen contract's defaults: a screen that only lays out and draws
// misses every hit (-1) and consumes no press; layout() builds the frame's
// one list on the frame's tier.
GOC_TEST(widget_screen_contract_defaults) {
    goc::present::Framebuffer fb;
    goc::present::Camera cam;
    goc::game::Selection sel;
    FrameContext fc{fb, cam, 2, sel};
    ProbeScreen s;
    EXPECT(s.widgets().empty());
    s.layout(fc);
    EXPECT_EQ(s.widgets().size(), std::size_t{1});
    EXPECT_EQ(s.widgets().widgets()[0].rect.w, 20);
    EXPECT_EQ(s.hit(fc, 1.0f, 1.0f), -1);
    EXPECT(!s.click(fc, 1.0f, 1.0f));
    s.draw(fc);
    EXPECT_EQ(s.draws, 1);
    EXPECT_EQ(goc::game::wnd_tier(1280, 720), 2);
    EXPECT_EQ(goc::game::wnd_tier(1279, 720), 1);
    EXPECT_EQ(goc::game::wnd_tier(1920, 719), 1);
}

// Hit tests are the half-open window-space rect test, relative to the
// origin the consumer passes; the first widget added wins an overlap.
GOC_TEST(widget_list_hit_order_and_origin) {
    WidgetList ws;
    ws.add(1, {10, 10, 20, 10});
    ws.add(2, {15, 12, 20, 10});   // overlaps widget 1
    EXPECT(ws.at(10.0f, 10.0f) != nullptr && ws.at(10.0f, 10.0f)->id == 1);
    EXPECT(ws.at(16.0f, 13.0f)->id == 1);   // overlap: the first added
    EXPECT(ws.at(32.0f, 13.0f)->id == 2);   // only 2 reaches x 32
    EXPECT(ws.at(30.0f, 10.0f) == nullptr);  // half-open right edge of 1
    EXPECT(ws.at(9.9f, 10.0f) == nullptr);
    // A list placed at origin (100, 50): the same rects shifted.
    EXPECT(ws.at(110.0f, 60.0f, 100, 50)->id == 1);
    EXPECT(ws.at(10.0f, 10.0f, 100, 50) == nullptr);
    // Fractional pointers compare against the integer rect like the
    // replaced point_in_rect call sites.
    EXPECT(ws.at(109.5f, 60.0f, 100, 50) == nullptr);
    EXPECT(ws.at(110.0f, 59.99f, 100, 50) == nullptr);
}

GOC_TEST(widget_list_hover_and_click) {
    WidgetList ws;
    int fired = 0;
    ws.add(7, {0, 0, 10, 10}, [&] { fired += 1; });
    ws.add(8, {20, 0, 10, 10});   // inert: consumes, acts on nothing
    const Widget* h = ws.hover(5.0f, 5.0f);
    EXPECT(h != nullptr && h->id == 7);
    EXPECT(ws.widgets()[0].hover && !ws.widgets()[1].hover);
    EXPECT(ws.hover(15.0f, 5.0f) == nullptr);
    EXPECT(!ws.widgets()[0].hover && !ws.widgets()[1].hover);
    EXPECT(ws.click(5.0f, 5.0f));
    EXPECT_EQ(fired, 1);
    EXPECT(ws.click(25.0f, 5.0f));   // the dead hit still consumes
    EXPECT_EQ(fired, 1);
    EXPECT(!ws.click(15.0f, 5.0f));  // between the widgets: not consumed
    ws.clear();
    EXPECT(ws.empty() && !ws.click(5.0f, 5.0f));
}

// The seam: focus_order ranks the focusable widgets (wrapping),
// independent of the add order; -1 widgets are skipped.
GOC_TEST(widget_list_focus_ring) {
    WidgetList ws;
    EXPECT(ws.focus_step(0, 1) == nullptr);
    ws.add(10, {0, 0, 1, 1}, {}, 2);
    ws.add(11, {0, 0, 1, 1}, {}, -1);
    ws.add(12, {0, 0, 1, 1}, {}, 0);
    ws.add(13, {0, 0, 1, 1}, {}, 1);
    EXPECT_EQ(ws.focus_step(-1, 1)->id, 12);   // unknown: the first slot
    EXPECT_EQ(ws.focus_step(-1, -1)->id, 10);  // ... or the last
    EXPECT_EQ(ws.focus_step(12, 1)->id, 13);
    EXPECT_EQ(ws.focus_step(13, 1)->id, 10);
    EXPECT_EQ(ws.focus_step(10, 1)->id, 12);   // wraps
    EXPECT_EQ(ws.focus_step(12, -1)->id, 10);
    EXPECT_EQ(ws.focus_step(11, 1)->id, 12);   // unfocusable: restart
}

// The reader's control rects are retail's: the strip's ten 24-px slots
// under the title bar (0x735820) and the bar below the body (0x69AE90), origin
// = the reader's outer top-left, at both chrome tiers. The bar follows the body.
GOC_TEST(widget_reader_control_rects_are_retail) {
    using namespace goc::game::ui;
    for (const int S : {1, 2}) {
        for (int i = 0; i < 6; ++i) {
            const WidgetRect r = reader_control_rect(kRdNavId0 + i, S);
            // Re-pin: the MessageButtons bar (0x69AE90).
            const int x = i < 4 ? 24 * i : kRdW - 48 + 24 * (i - 4);
            EXPECT_EQ(r.x, 4 * S + x * S);
            EXPECT_EQ(r.y, 21 * S + (24 + 91) * S);
            EXPECT(r.w == 24 * S && r.h == 24 * S);
            EXPECT_EQ(reader_control_rect(kRdNavId0 + i, S, 140).y,
                      21 * S + (24 + 140) * S);
        }
        for (int c = 0; c < 4; ++c) {
            const WidgetRect r = reader_control_rect(kRdFilterId0 + c, S);
            EXPECT_EQ(r.x, 4 * S + 24 * c * S);
            EXPECT_EQ(r.y, 21 * S);
            EXPECT(r.w == 24 * S && r.h == 24 * S);
        }
        for (int c = 0; c < 6; ++c) {
            const WidgetRect r = reader_control_rect(kRdGenMuteId0 + c, S);
            EXPECT_EQ(r.x, 4 * S + 24 * (4 + c) * S);
            EXPECT_EQ(r.y, 21 * S);
            EXPECT(r.w == 24 * S && r.h == 24 * S);
        }
    }
    const WidgetRect none = reader_control_rect(407, 1);
    EXPECT(none.w == 0 && none.h == 0);
    EXPECT_EQ(reader_control_rect(kRdNavId0 + 6, 1).w, 0);
}

// The control rows are pairwise disjoint at both tiers.
GOC_TEST(widget_reader_controls_are_disjoint) {
    using namespace goc::game::ui;
    std::vector<int> ids;
    for (int c = 0; c < 4; ++c) ids.push_back(kRdFilterId0 + c);
    for (int c = 0; c < 6; ++c) ids.push_back(kRdGenMuteId0 + c);
    for (int i = 0; i < 6; ++i) ids.push_back(kRdNavId0 + i);
    for (const int S : {1, 2})
        for (std::size_t a = 0; a < ids.size(); ++a)
            for (std::size_t b = a + 1; b < ids.size(); ++b) {
                const WidgetRect p = reader_control_rect(ids[a], S);
                const WidgetRect q = reader_control_rect(ids[b], S);
                const bool overlap = p.x < q.x + q.w && q.x < p.x + p.w &&
                                     p.y < q.y + q.h && q.y < p.y + p.h;
                EXPECT(!overlap);
            }
}
