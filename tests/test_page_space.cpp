// pins: the book's page-space transform + the shared hit
// tests (game/ui/page_space.h) and the Framebuffer -> RGBA routine
// (game/ui/fb_rgba.h). The FND steps are behaviour-preserving, so
// these pins hold the hoisted code to the inline arithmetic it
// replaced.
#include <cstdint>
#include <vector>

#include "game/ui/fb_rgba.h"
#include "game/ui/page_space.h"
#include "test_framework.h"

namespace ui = goc::game::ui;

namespace {

// The replaced lambdas' arithmetic, spelled out once more.
bool old_over(const ui::PageSpace& ps, float mx, float my, int x, int y,
              int w, int h) {
    return mx >= ps.X(x) && mx < ps.X(x) + ps.W(w) && my >= ps.Y(y) &&
           my < ps.Y(y) + ps.W(h);
}
bool old_grid(const ui::PageSpace& ps, float mx, float my, int gx, int gy,
              int w6, int h6) {
    const int wx = ps.ox + static_cast<int>(gx * ps.s);
    const int wy = ps.oy + static_cast<int>(gy * ps.s);
    return mx >= wx && mx < wx + ps.W(w6) && my >= wy && my < wy + ps.W(h6);
}

}  // namespace

// ---- the presentation ladder (W-D) ----------------------------------------
GOC_TEST(page_space_ladder_rungs) {
    // 640x480: the 640 rung at 1:1, no letterbox.
    const ui::PageSpace a = ui::page_space(640, 480);
    EXPECT(!a.hi);
    EXPECT_EQ(a.ox, 0);
    EXPECT_EQ(a.oy, 0);
    EXPECT(a.s == 1.0f);
    EXPECT_EQ(a.X(100), 100);
    // 1024x768: the 800 canvas at 1:1 centred at (112,84) — page point ->
    // screen (112 + 1.25x, 84 + 1.25y).
    const ui::PageSpace b = ui::page_space(1024, 768);
    EXPECT(b.hi);
    EXPECT(b.s == 1.0f);
    EXPECT_EQ(b.ox, 112);
    EXPECT_EQ(b.oy, 84);
    EXPECT_EQ(b.X(100), 112 + 125);
    EXPECT_EQ(b.Y(40), 84 + 50);
    EXPECT_EQ(b.W(40), 50);
    EXPECT(b.ts == 1.25f);
    // 1920x1200 (re-pin): the book fits the whole 1024x768 desk frame,
    // 1200/768; the old 2.0 fit the canvas alone and cropped the desk. The
    // menu has no desk and keeps the canvas fit + integer snap.
    const ui::PageSpace c = ui::page_space(1920, 1200);
    EXPECT(c.hi);
    EXPECT(c.s == 1200.0f / 768.0f);
    EXPECT_EQ(c.ox, (1920 - static_cast<int>(800 * c.s)) / 2);
    const ui::PageSpace cm = ui::canvas_space(1920, 1200);
    EXPECT(cm.hi);
    EXPECT(cm.s == 2.0f);
    EXPECT_EQ(cm.ox, (1920 - 1600) / 2);
    // 700x500: below the 800 fit -> the 640 rung's fit-min scale.
    const ui::PageSpace d = ui::page_space(700, 500);
    EXPECT(!d.hi);
    EXPECT(d.s == 500.0f / 480.0f);
    // Authored dual-berth resolve.
    const ui::B berth{257, 285, 323, 355};
    EXPECT_EQ(a.BX(berth), 257);
    EXPECT_EQ(b.BX(berth), 112 + 323);
    EXPECT_EQ(b.BY(berth), 84 + 355);
}

// (user report 2026-11-05): at every window that holds 1024x768 the whole
// desk frame is on screen: the frame's corners stay inside the window.
GOC_TEST(page_space_book_frame_never_cropped) {
    const int sizes[][2] = {{1024, 768}, {1280, 800}, {1366, 768}, {1600, 900},
                            {1920, 1080}, {2560, 1440}, {3840, 2160},
                            {2048, 1536}};
    for (const auto& sz : sizes) {
        const ui::PageSpace ps = ui::page_space(sz[0], sz[1]);
        EXPECT(ps.hi);
        EXPECT(ps.oy - static_cast<int>(84 * ps.s) >= 0);
        EXPECT(ps.ox - static_cast<int>(112 * ps.s) >= 0);
        EXPECT(static_cast<int>(1024 * ps.s) <= sz[0]);
        EXPECT(static_cast<int>(768 * ps.s) <= sz[1]);
    }
    // The user's 1080p: 1080/768, the old fit was 1.8.
    EXPECT(ui::page_space(1920, 1080).s == 1080.0f / 768.0f);
    // Exact multiples and a hair over stay pixel-exact.
    EXPECT(ui::page_space(2048, 1536).s == 2.0f);
    EXPECT(ui::page_space(1280, 780).s == 1.0f);
    // Too small for the frame: the canvas 1:1, the desk cropped evenly.
    const ui::PageSpace w = ui::page_space(1280, 720);
    EXPECT(w.s == 1.0f);
    EXPECT_EQ(w.ox, 240);
    EXPECT_EQ(w.oy, 60);
}

// (user report "grainy"): only the book and the menu in a window bigger
// than their composition render at a logical size; golden's sizes never do.
GOC_TEST(present_logical_size) {
    using ui::book_logical_size;
    const std::pair<int, int> off{0, 0}, book{1024, 768}, menu{800, 600};
    EXPECT(book_logical_size(1920, 1080, false, true) == book);
    EXPECT(book_logical_size(1920, 1080, true, false) == menu);
    EXPECT(book_logical_size(1920, 1080, false, false) == off);   // the street
    EXPECT(book_logical_size(1024, 768, false, true) == off);
    EXPECT(book_logical_size(1024, 768, true, false) == off);
    EXPECT(book_logical_size(640, 480, false, true) == off);
    EXPECT(book_logical_size(800, 600, true, false) == off);
    EXPECT(book_logical_size(1280, 720, false, true) == off);
}

// ---- the one page-space rect test == the five replaced copies -------------
GOC_TEST(page_space_probe_matches_inline_tests) {
    const int sizes[][2] = {{640, 480}, {1024, 768}, {1280, 720},
                            {1920, 1200}, {800, 600}, {700, 500}};
    const ui::PageRect rects[] = {ui::kCurlTopHit, ui::kCurlBotHit,
                                  ui::kHelpPadHit, ui::kTogOrdersHit,
                                  ui::kVerbBandHit, ui::tab_rect_r(2)};
    long checked = 0, inside = 0, bad = 0;
    const auto probe_at = [&](const ui::PageSpace& ps, float mx, float my) {
        const ui::PageProbe probe{ps, mx, my};
        for (const ui::PageRect& r : rects) {
            const bool want = old_over(ps, mx, my, r.x, r.y, r.w, r.h);
            if (probe(r) != want) ++bad;
            if (probe(r.x, r.y, r.w, r.h) != want) ++bad;
            if (ui::page_hit(ps, mx, my, r.x, r.y, r.w, r.h) != want) ++bad;
            if (probe.grid(r.x, r.y, r.w, r.h) !=
                old_grid(ps, mx, my, r.x, r.y, r.w, r.h))
                ++bad;
            inside += want ? 1 : 0;
            ++checked;
        }
    };
    for (const auto& sz : sizes) {
        const ui::PageSpace ps = ui::page_space(sz[0], sz[1]);
        // A dense sweep of the whole window...
        for (float my = -2.0f; my < sz[1] + 2.0f; my += 3.7f)
            for (float mx = -2.0f; mx < sz[0] + 2.0f; mx += 3.3f)
                probe_at(ps, mx, my);
        // ...plus every rect's half-open edges, on and half a pixel off.
        for (const ui::PageRect& r : rects) {
            const float xs[] = {float(ps.X(r.x)), float(ps.X(r.x)) - 0.5f,
                                float(ps.X(r.x) + ps.W(r.w)),
                                float(ps.X(r.x) + ps.W(r.w)) - 0.5f};
            const float ys[] = {float(ps.Y(r.y)), float(ps.Y(r.y)) - 0.5f,
                                float(ps.Y(r.y) + ps.W(r.h)),
                                float(ps.Y(r.y) + ps.W(r.h)) - 0.5f};
            for (float x : xs)
                for (float y : ys) probe_at(ps, x, y);
        }
    }
    EXPECT_EQ(bad, 0);
    EXPECT(checked > 100000);
    EXPECT(inside > 0);   // the sweep really lands inside the rects
}

// ---- the probe reads its point live (like the [&] lambdas) ----------------
GOC_TEST(page_space_probe_reads_point_live) {
    const ui::PageSpace ps = ui::page_space(640, 480);
    float mx = 0.0f, my = 0.0f;
    const ui::PageProbe probe{ps, mx, my};
    EXPECT(!probe(ui::kHelpPadHit));
    mx = 610.0f;
    my = 5.0f;
    EXPECT(probe(ui::kHelpPadHit));    // (608,2,30,30) at 1:1
    mx = 638.0f;                       // the half-open right edge
    EXPECT(!probe(ui::kHelpPadHit));
}

// ---- the window-space twin --------------------------------------------------
GOC_TEST(page_space_point_in_rect) {
    // Half-open on both axes, mixed operand types like the call sites.
    EXPECT(ui::point_in_rect(10.0f, 10.0f, 10, 10, 5, 5));
    EXPECT(!ui::point_in_rect(15.0f, 10.0f, 10, 10, 5, 5));
    EXPECT(!ui::point_in_rect(10.0f, 15.0f, 10, 10, 5, 5));
    EXPECT(ui::point_in_rect(14.9f, 14.9f, 10, 10, 5, 5));
    EXPECT(!ui::point_in_rect(9.99f, 12.0f, 10, 10, 5, 5));
    const float fx = 100.5f;
    EXPECT(ui::point_in_rect(100.5f, 3.0f, fx, 0, 26 * 2, 25 * 2));
    EXPECT(!ui::point_in_rect(152.5f, 3.0f, fx, 0, 26 * 2, 25 * 2));
    static_assert(ui::point_in_rect(1, 1, 0, 0, 2, 2));
}

// ---- Framebuffer -> RGBA8 (the six replaced loops) -------------------------
GOC_TEST(fb_rgba_keep_vs_opaque) {
    goc::present::Framebuffer fb;
    fb.w = 3;
    fb.h = 2;
    fb.px.assign(6, goc::assets::Rgba{0, 0, 0, 0});
    for (std::size_t i = 0; i < fb.px.size(); ++i)
        fb.px[i] = goc::assets::Rgba{static_cast<std::uint8_t>(10 + i),
                                     static_cast<std::uint8_t>(20 + i),
                                     static_cast<std::uint8_t>(30 + i),
                                     static_cast<std::uint8_t>(40 + i)};
    const std::vector<std::uint8_t> keep = ui::fb_to_rgba(fb, false);
    const std::vector<std::uint8_t> opq = ui::fb_to_rgba(fb, true);
    EXPECT_EQ(keep.size(), static_cast<std::size_t>(fb.w) * fb.h * 4);
    EXPECT_EQ(opq.size(), keep.size());
    for (std::size_t i = 0; i < fb.px.size(); ++i) {
        EXPECT_EQ(keep[i * 4 + 0], fb.px[i].r);
        EXPECT_EQ(keep[i * 4 + 1], fb.px[i].g);
        EXPECT_EQ(keep[i * 4 + 2], fb.px[i].b);
        EXPECT_EQ(keep[i * 4 + 3], fb.px[i].a);
        EXPECT_EQ(opq[i * 4 + 0], fb.px[i].r);
        EXPECT_EQ(opq[i * 4 + 3], 255);
    }
    // The keep-alpha pack IS the zero-copy byte view of px (the frame
    // loop's fb_bytes(): Rgba is r,g,b,a — the app pins the layout).
    const auto* raw = reinterpret_cast<const std::uint8_t*>(fb.px.data());
    EXPECT(std::vector<std::uint8_t>(raw, raw + keep.size()) == keep);
    // The reused-buffer form resizes like the reel loop's vrgba did.
    std::vector<std::uint8_t> buf(100, 7);
    ui::fb_to_rgba(fb, buf, true);
    EXPECT(buf == opq);
}
