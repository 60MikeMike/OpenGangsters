// (2026-11-17): the remaining UI rows.
//
//  1. The watch window (0x4A89E0 class):
//     - the order band this[91] / this[93] (0x4AB250) only for a 27..31 man of
//       the local gang (SetTarget 0x4A91C0); the style-4 strip stays on every
//       window (0x752820 -> 0x62EA80(4));
//     - the skills panel +408 (0x4AB670), toggled by a right press on the
//       client (0x4A97F0 L174-191);
//     - a double click on the client centres the main view (L162-170).
//  2. The Rooftop: the flash rect's 177 / 182 cycle; no dot for a rider.
//  3. The book's hint chips on the one Tooltip clock (0x58EFD0 -> 0x42B600).
//  4. UI-TEAMNAME-B: the team line's caret (0x5FAAF0 / 0x5FA7B0).
//  5. The autosave's names (0x7041E0).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "game/frame_context.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/watch_windows.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/rooftop_view.h"
#include "rev3_rig.h"
#include "test_framework.h"

using goc::assets::Rgba;
using goc::present::Camera;
using goc::present::Framebuffer;
using goc::game::ui::WatchWindows;

namespace {

bool same(const Rgba& a, const Rgba& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

// The first living, on-map person matching `pred`.
template <typename P>
std::size_t u15_find(rev3::BookRig& r, P pred) {
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (pred(e)) return i;
    }
    return SIZE_MAX;
}

struct U15Win {
    rev3::BookRig rig{"u15_watch"};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    std::unique_ptr<WatchWindows> ww;
    int hg = -1;
    bool ok = false;
    U15Win() {
        if (!rig.load() || !rig.session->view || !rig.world.grid() || !rig.assets.pal ||
            !rig.assets.tip_font)
            return;
        hg = goc::game::human_gang_idx(rig.world);
        fb.w = 1024;
        fb.h = 768;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        ww = std::make_unique<WatchWindows>(rig.world, rig.assets, *rig.wq,
                                            rig.session->view);
        ok = hg >= 0;
    }
    std::size_t local(int tag) {
        return u15_find(rig, [&](const goc::core::Entity& e) {
            return e.gang == hg && e.raw_tag == tag;
        });
    }
    std::size_t outsider() {
        return u15_find(rig, [&](const goc::core::Entity& e) {
            return e.gang != hg && e.raw_tag >= 0x1C && e.raw_tag <= 0x1F;
        });
    }
    bool open(std::size_t man) {
        return man != SIZE_MAX && ww->open(static_cast<std::uint32_t>(man) + 1, 1024, 768, 1);
    }
    const goc::game::ui::WatchWin& w(std::size_t k = 0) const { return ww->wins[k]; }
    int cx0(std::size_t k = 0) const { return static_cast<int>(w(k).x) + 4; }
    int cy0(std::size_t k = 0) const { return static_cast<int>(w(k).y) + 21; }
    void draw() {
        fb.px.assign(fb.px.size(), Rgba{0, 0, 0, 255});
        ww->draw(fc);
    }
    const Rgba& px(int x, int y) const {
        return fb.px[static_cast<std::size_t>(y) * fb.w + x];
    }
    // Rows from the client top + strip down whose two edge pixels are
    // palette 251 (the band fill), counted until the first that is not.
    int band_rows(std::size_t k = 0) const {
        const Rgba& c = (*rig.assets.pal)[251];
        int n = 0;
        for (int y = cy0(k) + WatchWindows::kStripH; y < cy0(k) + w(k).ch; ++y) {
            if (!same(px(cx0(k), y), c) || !same(px(cx0(k) + w(k).cw - 1, y), c)) break;
            ++n;
        }
        return n;
    }
};

}  // namespace

// 1a. The band: a local-gang lieutenant's window has it, the tooltip font's
// height, under the strip; a rival gang's man has none (red before U15: no
// window drew a band).
GOC_TEST(u15_watch_order_band_only_for_the_local_gang) {
    U15Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene / human gang\n");
        return;
    }
    const std::size_t lt = t.local(28);
    const std::size_t rv = t.outsider();
    if (lt == SIZE_MAX || rv == SIZE_MAX || !t.open(lt) || !t.open(rv)) {
        std::printf("  SKIP: no local lieutenant / rival man\n");
        return;
    }
#ifndef U15_RED
    EXPECT(WatchWindows::has_band(t.rig.world, lt));
    EXPECT(!WatchWindows::has_band(t.rig.world, rv));
#endif
    t.draw();
    const int fh = t.rig.assets.tip_font->line_height();
    std::printf("  lieutenant %zu: band %d rows (font %d); rival %zu: %d rows\n", lt,
                t.band_rows(0), fh, rv, t.band_rows(1));
    EXPECT_EQ(t.band_rows(0), fh);
    EXPECT(t.band_rows(1) < fh);
    // The text: palette 136 ink somewhere inside the band.
    const Rgba& ink = (*t.rig.assets.pal)[136];
    int inked = 0;
    for (int y = 0; y < fh; ++y)
        for (int x = 0; x < t.w(0).cw; ++x)
            if (same(t.px(t.cx0(0) + x, t.cy0(0) + WatchWindows::kStripH + y), ink)) ++inked;
    EXPECT(inked > 0);
    // The strip stays on both windows: its first row matches.
    int strip_diff = 0;
    for (int x = 0; x < WatchWindows::kStripH * 4 && x < t.w(1).cw; ++x)
        if (!same(t.px(t.cx0(0) + x, t.cy0(0) + 2), t.px(t.cx0(1) + x, t.cy0(1) + 2)))
            ++strip_diff;
    EXPECT_EQ(strip_diff, 0);
}

#ifndef U15_RED
// 1a'. A rival's window keeps the whole style-4 strip but has no band: the
// view starts right under the strip (main's ask; 0x752820 -> 0x62EA80(4) for
// every window, this[93] = 0 from 0x4A91C0 for a non-local man).
GOC_TEST(u15_watch_rival_window_has_the_strip_but_no_band) {
    U15Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene / human gang\n");
        return;
    }
    const std::size_t rv = t.outsider();
    if (rv == SIZE_MAX || !t.open(rv) || !t.rig.assets.winicons_bank ||
        t.rig.assets.winicons_bank->size() <= 3) {
        std::printf("  SKIP: no rival man / strip art\n");
        return;
    }
    EXPECT(!WatchWindows::has_band(t.rig.world, rv));
    t.draw();
    // The strip: WindowIcons fr 3's opaque pixels over slots 100 / 101 (faces 100
    // and 101 are drawn on the strip for every window in the street mode).
    const goc::assets::Sprite& st = (*t.rig.assets.winicons_bank)[3];
    int strip_px = 0, strip_ok = 0;
    for (int y = 0; y < WatchWindows::kStripH && y < st.h; ++y)
        for (int x = 0; x < 24 && x < st.w; ++x) {
            const Rgba s = st.pixels[static_cast<std::size_t>(y) * st.w + x];
            if (s.a == 0) continue;
            ++strip_px;
            if (same(t.px(t.cx0() + x, t.cy0() + y), s)) ++strip_ok;
        }
    std::printf("  rival %zu: strip slot 100 %d / %d px, band rows %d\n", rv, strip_ok, strip_px,
                t.band_rows());
    EXPECT(strip_px > 0);
    EXPECT(strip_ok > strip_px / 2);
    EXPECT_EQ(t.band_rows(), 0);
    // The strip answers 100 on this window too.
    std::vector<std::uint32_t> located;
    t.ww->locate = [&](std::uint32_t id1) { located.push_back(id1); };
    t.ww->click(t.fc, static_cast<float>(t.cx0() + 12), static_cast<float>(t.cy0() + 12));
    EXPECT_EQ(located.size(), std::size_t{1});
}

// 1b. The skills panel (new API): a right press on a local man's client opens
// it (palette 168 frame, palette 3 fill, at the view origin + 2), a second
// closes it; a rival's window has no panel (+420 == 0).
GOC_TEST(u15_watch_right_press_toggles_the_skills_panel) {
    U15Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene / human gang\n");
        return;
    }
    const std::size_t lt = t.local(28);
    const std::size_t rv = t.outsider();
    if (lt == SIZE_MAX || rv == SIZE_MAX || !t.open(lt)) {
        std::printf("  SKIP: no local lieutenant / rival man\n");
        return;
    }
    const auto rows = WatchWindows::skills_lines(t.rig.world, lt);
    EXPECT_EQ(rows.size(), std::size_t{11});
    EXPECT(WatchWindows::skills_lines(t.rig.world, rv).empty());
    if (rows.size() == 11) {
        namespace bk = goc::game::ui::book;
        const goc::core::Entity& e = t.rig.ent(lt);
        for (int k = 0; k < 11; ++k) {
            EXPECT(rows[static_cast<std::size_t>(k)].first == bk::kHpSkillNames[k] ||
                   (k == 1 && rows[1].first == "Organization"));
            const int h = bk::hp_half_stars(k, bk::hp_skill(e, k));
            std::string s(static_cast<std::size_t>(h / 2), '\x8E');
            if (h % 2) s += '\x8D';
            EXPECT(rows[static_cast<std::size_t>(k)].second == s);
        }
    }
    const int fh = t.rig.assets.tip_font->line_height();
    const int vx = t.cx0(), vy = t.cy0() + WatchWindows::kStripH + fh;
    const auto& pal = *t.rig.assets.pal;
    EXPECT(t.ww->right_press(t.fc, static_cast<float>(vx + 60), static_cast<float>(vy + 100)));
    EXPECT(t.w().skills);
    t.draw();
    EXPECT(same(t.px(vx + 2, vy + 2), pal[168]));
    EXPECT(same(t.px(vx + 3, vy + 3), pal[168]));
    EXPECT(same(t.px(vx + 4, vy + 4), pal[3]));
    const int ph = 11 * fh + 6;
    EXPECT(same(t.px(vx + 2, vy + 2 + ph - 1), pal[168]));
    EXPECT(t.ww->right_press(t.fc, static_cast<float>(vx + 60), static_cast<float>(vy + 100)));
    EXPECT(!t.w().skills);
    // A right press on the strip does not toggle it (hit 100..104).
    EXPECT(t.ww->right_press(t.fc, static_cast<float>(t.cx0() + 5),
                             static_cast<float>(t.cy0() + 5)));
    EXPECT(!t.w().skills);
    // The rival's window: no rows, no panel.
    if (t.open(rv)) {
        EXPECT(t.ww->right_press(t.fc, static_cast<float>(t.cx0(1) + 60),
                                 static_cast<float>(t.cy0(1) + 120)));
        EXPECT(!t.w(1).skills);
    }
}

#endif

// 1c. A double click on the client centres the main view on the man (red
// before U15: only the strip's 100 did).
GOC_TEST(u15_watch_double_click_centres_the_view) {
    U15Win t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene / human gang\n");
        return;
    }
    const std::size_t lt = t.local(28);
    if (!t.open(lt)) {
        std::printf("  SKIP: no local lieutenant\n");
        return;
    }
    std::vector<std::uint32_t> located;
    t.ww->locate = [&](std::uint32_t id1) { located.push_back(id1); };
    const float px = static_cast<float>(t.cx0() + 60);
    const float py = static_cast<float>(t.cy0() + 150);
    goc::platform::InputFrame in;
    const auto frame = [&](bool press, bool down, double dt) {
        in.clicked = press;
        in.lmb_down = down;
        in.click_x = in.mouse_x = px;
        in.click_y = in.mouse_y = py;
        t.ww->track(in, t.fc);
        if (press) t.ww->click(t.fc, px, py);
        t.ww->tick(dt);
    };
    frame(true, true, 0.05);     // first press
    frame(false, false, 0.10);   // release
    EXPECT(located.empty());
    frame(true, true, 0.05);     // second press inside the double-click time
    EXPECT_EQ(located.size(), std::size_t{1});
    if (!located.empty()) EXPECT_EQ(located[0], static_cast<std::uint32_t>(lt) + 1);
    frame(false, false, 0.10);
    // A third press soon after is locked out (dword_902C78 = now + 4 x time).
    frame(true, true, 0.05);
    EXPECT_EQ(located.size(), std::size_t{1});
    frame(false, false, 3.0);
    frame(false, false, 1.0);    // the lock has passed: this release re-arms
    // A slow pair is two single clicks.
    frame(true, true, 0.05);
    frame(false, false, 1.0);
    frame(true, true, 0.05);
    EXPECT_EQ(located.size(), std::size_t{1});
}

// ---- 2. the Rooftop ---------------------------------------------------------

// 2a. The flash rect cycles 177 / 182 (0x754E30 runs 0x7368C0 first; red
// before U15: it was 177 only).
GOC_TEST(u15_rooftop_flash_rect_blinks) {
    rev3::BookRig rig{"u15_roof"};
    if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.roof_tiles ||
        !rig.assets.templates) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    goc::game::ui::RooftopWindow rw{rig.assets};
    const int wx = 96 * static_cast<int>(g.fine_width()) / 2;
    const int wy = 96 * static_cast<int>(g.fine_height()) / 2;
    rw.open(g, wx, wy, 1024, 768, 1, true);
    const auto shot = [&](double dt) {
        rw.tick(g, dt, -1.0f, -1.0f, false, 1024, 768, 1);
        Framebuffer f;
        f.w = 1024;
        f.h = 768;
        f.px.assign(static_cast<std::size_t>(f.w) * f.h, Rgba{0, 0, 0, 255});
        rw.draw(f, 1, g, nullptr, -1);
        return f;
    };
    const Framebuffer a = shot(1.0 / 60.0);   // the first update steps: 182
    const Framebuffer b = shot(0.3);          // inside 400 ms: unchanged
    const Framebuffer c = shot(0.2);          // past it: 177
    const auto& pal = *rig.assets.pal;
    int ab = 0, ac = 0, ac_ok = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i) {
        if (!same(a.px[i], b.px[i])) ++ab;
        if (!same(a.px[i], c.px[i])) {
            ++ac;
            if (same(a.px[i], pal[182]) && same(c.px[i], pal[177])) ++ac_ok;
        }
    }
    std::printf("  flash: a/b differ %d px, a/c differ %d px (%d 182 -> 177)\n", ab, ac, ac_ok);
    EXPECT_EQ(ab, 0);
    EXPECT(ac > 0);
    EXPECT_EQ(ac_ok, ac);
}

// 2b. No dot for a rider on the Rooftop's mobile pass (0x712810 takes him
// off the cell chain; red before U15: the dot was drawn).
GOC_TEST(u15_rooftop_draws_no_rider_dot) {
    rev3::BookRig rig{"u15_roof_dot"};
    if (!rig.load() || !rig.world.grid() || !rig.assets.pal || !rig.assets.roof_tiles ||
        !rig.assets.templates || !rig.assets.dots_bank) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const auto& g = *rig.world.grid();
    std::vector<goc::core::Entity> ents = rig.world.entities().all();
    // A living crowd / police person or one of the local gang (a dot or a
    // ring) on a street cell.
    const int hg = goc::game::human_gang_idx(rig.world);
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < ents.size() && man == SIZE_MAX; ++i) {
        const goc::core::Entity& e = ents[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map() ||
            e.aboard || e.custody)
            continue;
        const bool crowd = e.raw_tag == 0x10 || e.raw_tag == 0x19 || e.raw_tag == 0x23 ||
                           e.raw_tag == 0x24 || e.raw_tag == 0x11 || e.raw_tag == 0x12;
        const bool ours = hg >= 0 && e.gang == hg && e.raw_tag >= 0x1A && e.raw_tag <= 0x1F;
        if (!crowd && !ours)
            continue;
        const goc::core::Cell* c = g.at(e.fine_col, e.fine_row);
        if (c != nullptr && c->type == 0) man = i;
    }
    if (man == SIZE_MAX) {
        std::printf("  SKIP: no dot person on a street cell\n");
        return;
    }
    goc::present::RooftopArt art;
    art.roofs = &*rig.assets.roof_tiles;
    art.templates = &*rig.assets.templates;
    art.dots = &*rig.assets.dots_bank;
    art.pal = &*rig.assets.pal;
    const goc::present::RooftopView view(g, art);
    goc::present::RooftopFrame f;
    f.cam_x = 20 * static_cast<int>(ents[man].fine_col) - 100;
    f.cam_y = 20 * static_cast<int>(ents[man].fine_row) - 100;
    f.local_gang = hg;
    const auto shot = [&]() {
        Framebuffer fb;
        fb.w = 200;
        fb.h = 200;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
        view.render(fb, 0, 0, 200, 200, f, &ents);
        return fb;
    };
    const Framebuffer walking = shot();
    ents[man].aboard = true;
    const Framebuffer riding = shot();
    int diff = 0;
    for (std::size_t i = 0; i < walking.px.size(); ++i)
        if (!same(walking.px[i], riding.px[i])) ++diff;
    std::printf("  civilian %zu at (%u,%u): walking vs riding differ %d px\n", man,
                static_cast<unsigned>(ents[man].fine_col), static_cast<unsigned>(ents[man].fine_row), diff);
    EXPECT(diff > 0);
}
// ---- 3. the book's hint chips on the Tooltip clock ---------------------------

namespace {
struct U15Book {
    rev3::BookRig r{"u15_book"};
    Framebuffer fb;
    Camera cam;
    goc::game::Selection sel;
    goc::game::FrameContext fc{fb, cam, 1, sel};
    bool ok = false;
    U15Book() {
        ok = r.load() && r.assets.pal && !r.st.roster.empty();
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h, Rgba{0, 0, 0, 255});
    }
    void draw(float mx, float my, std::uint32_t now) {
        r.st.clock_ms = now;
        r.screen->set_pointer(mx, my);
        fb.px.assign(fb.px.size(), Rgba{0, 0, 0, 255});
        r.screen->draw(fc);
    }
};
}  // namespace

// 3a. The gang page's hover hint (the orders toggle, widget 119) waits the
// clock's 1000 ms and is the book's one Tooltip (red before U15: it drew at
// once and never reached the clock).
GOC_TEST(u15_book_hover_hint_waits_for_the_tooltip_clock) {
    U15Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    const float mx = static_cast<float>(ps.X(243 + 14)), my = static_cast<float>(ps.Y(44 + 14));
    t.draw(mx, my, 5000);
    const std::vector<Rgba> first = t.fb.px;
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
    t.draw(mx, my, 5600);
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
    t.draw(mx, my, 6000);
    EXPECT_EQ(t.r.st.verb_tip.shown, 119);
#ifndef U15_RED
    // U17 re-pin (TIP-CHIPS, main's approval 2026-11-18): the record +2012 (0x7A629C,
    // id 119) carries tooltip 146 -> Tooltips.dat row 145 "Orders" (0x62A6C0 -> 0x58EFD0).
    EXPECT(t.r.st.tip_shown.text == "Orders");
#endif
    int diff = 0;
    for (std::size_t i = 0; i < first.size(); ++i)
        if (!same(first[i], t.fb.px[i])) ++diff;
    std::printf("  orders toggle: the chip at 1000 ms changed %d px\n", diff);
    EXPECT(diff > 0);
    // Left: it stays up for the wait, then closes.
    t.draw(5.0f, 470.0f, 6100);
    EXPECT_EQ(t.r.st.verb_tip.shown, 119);
    t.draw(5.0f, 470.0f, 7100);
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
}

#ifndef U15_RED
// 3b. The roster tab's identity tip and the curl hint run on the same clock
// (red before U15: the spine had its own 400 ms arm, the curl drew at once).
GOC_TEST(u15_book_spine_and_curl_tips_share_the_clock) {
    U15Book t;
    if (!t.ok) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    t.r.spine_hover.id = 1;
    t.r.spine_hover.t = 0.5;   // past the old 400 ms arm
    t.draw(5.0f, 470.0f, 5000);
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
    t.draw(5.0f, 470.0f, 6000);
    EXPECT_EQ(t.r.st.verb_tip.shown, goc::game::ui::book::kTipSpineId0);
    t.r.spine_hover.id = 0;
    t.draw(5.0f, 470.0f, 7000);   // left: stays up for the 1000 ms wait
    EXPECT_EQ(t.r.st.verb_tip.shown, goc::game::ui::book::kTipSpineId0);
    t.draw(5.0f, 470.0f, 8000);   // closed
    EXPECT_EQ(t.r.st.verb_tip.shown, 0);
    // Within 500 ms of that close another hint shows at once.
    const goc::game::ui::PageSpace ps = goc::game::ui::page_space(640, 480);
    const auto& c = goc::game::ui::kCurlBotHit;
    t.draw(static_cast<float>(ps.X(c.x + c.w / 2)), static_cast<float>(ps.Y(c.y + c.h / 2)),
           8300);
    EXPECT(t.r.st.verb_tip.shown == goc::game::ui::book::kTipCurlBotId ||
           t.r.st.verb_tip.shown == goc::game::ui::book::kTipCurlTopId);
}

// ---- 4. UI-TEAMNAME-B: the line's caret ---------------------------------------

// The caret keys, insert / Backspace / Delete at the caret, the blink restart
// and the pressed column (new API: before U15 the line typed at its end).
GOC_TEST(u15_team_line_caret_keys_and_click) {
    rev3::BookRig r("u15_team");
    if (!r.load()) {
        std::printf("  SKIP: no assets / scene\n");
        return;
    }
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) {
        std::printf("  SKIP: no lieutenant tab\n");
        return;
    }
    namespace bk = goc::game::ui::book;
    const std::size_t lt = r.st.roster[row];
    r.ent(lt).team_name.clear();
    r.st.roster_sel = static_cast<int>(row);
    bk::team_line_sync(r.bx());
    EXPECT(r.st.team_text == "No name");
    EXPECT_EQ(r.st.team_caret, std::size_t{7});   // 0x5FB5F0: at the end
    bk::team_line_focus(r.bx(), -1.0f, 1.0f, false);
    EXPECT(bk::team_line_has_keyboard(r.st));
    r.st.clock_ms = 1000;
    bk::team_line_key(r.bx(), bk::TeamKey::Home, false);
    EXPECT_EQ(r.st.team_caret, std::size_t{0});
    EXPECT(r.st.team_caret_on);
    EXPECT_EQ(r.st.team_blink_ms, 1500u);
    bk::team_line_backspace(r.bx());   // nothing before column 0
    EXPECT(r.st.team_text == "No name");
    bk::team_line_type(r.bx(), "A", false);
    EXPECT(r.st.team_text == "ANo name");
    EXPECT_EQ(r.st.team_caret, std::size_t{1});
    bk::team_line_key(r.bx(), bk::TeamKey::Right, false);
    bk::team_line_backspace(r.bx());
    EXPECT(r.st.team_text == "Ao name");
    EXPECT_EQ(r.st.team_caret, std::size_t{1});
    bk::team_line_key(r.bx(), bk::TeamKey::End, false);
    EXPECT_EQ(r.st.team_caret, std::size_t{7});
    bk::team_line_key(r.bx(), bk::TeamKey::Right, false);   // past the text: no
    EXPECT_EQ(r.st.team_caret, std::size_t{7});
    bk::team_line_key(r.bx(), bk::TeamKey::Left, false);
    bk::team_line_key(r.bx(), bk::TeamKey::Delete, false);
    EXPECT(r.st.team_text == "Ao nam");
    EXPECT_EQ(r.st.team_caret, std::size_t{6});
    // A full line refuses the insert (0x5FB110) and keeps the caret.
    bk::team_line_type(r.bx(), "0123456789ABCDEFGHIJ", false);
    EXPECT_EQ(r.st.team_text.size(), bk::team_line_max(false));
    const std::size_t at = r.st.team_caret;
    bk::team_line_type(r.bx(), "Z", false);
    EXPECT_EQ(r.st.team_caret, at);
    // The pressed column (0x5FAAF0 L104-123).
    if (r.assets.ui_font) {
        r.st.team_text = "No name";
        const int w2 = r.assets.ui_font->text_width(std::string("No"), 1.0f);
        bk::team_line_focus(r.bx(), static_cast<float>(w2) + 1.0f, 1.0f, false);
        EXPECT_EQ(r.st.team_caret, std::size_t{3});
        bk::team_line_focus(r.bx(), static_cast<float>(w2), 1.0f, false);
        EXPECT_EQ(r.st.team_caret, std::size_t{2});
        bk::team_line_focus(r.bx(), 0.0f, 1.0f, false);
        EXPECT_EQ(r.st.team_caret, std::size_t{0});
        bk::team_line_focus(r.bx(), 500.0f, 1.0f, false);
        EXPECT_EQ(r.st.team_caret, std::size_t{7});
        // The caret's x: the column less 2 (0 at column 0).
        r.st.team_caret = 2;
        EXPECT_EQ(bk::team_caret_x(r.bx(), 1.0f), w2 - 2);
    }
}

// ---- 5. the autosave's names (0x7041E0) ----------------------------------------

GOC_TEST(u15_autosave_names_are_retail_week_slots) {
    namespace bk = goc::game::ui::book;
    // The 0-based counter: even -> slot 11 (index 10) ".011", odd -> ".012",
    // named with the counter + 1.
    EXPECT(bk::autosave_file(0) == "saves/Week 1.011");
    EXPECT(bk::autosave_file(1) == "saves/Week 2.012");
    EXPECT(bk::autosave_file(10) == "saves/Week 11.011");
    EXPECT_EQ(bk::autosave_slot(0), 10);
    EXPECT_EQ(bk::autosave_slot(7), 11);
    EXPECT(bk::is_autosave_name("Week 12.011"));
    EXPECT(bk::is_autosave_name("Week 3.012"));
    EXPECT(!bk::is_autosave_name("Week 3.010"));
    EXPECT(!bk::is_autosave_name("Week x.011"));
    EXPECT(!bk::is_autosave_name("Mywork.011"));
    EXPECT(!bk::is_autosave_name("Week .011"));
}
#endif  // U15_RED
