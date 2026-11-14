#include "game/ui/book/news_page.h"

#include "core/sim/world.h"
#include "game/ui/newspaper.h"

namespace goc::game::ui::book {

namespace {

// Retail hit-tests a piece against its base frame (0x62A6C0 ->
// 0x6A1420: the frame's extents at record + hotspot, then its 1-bit mask, here
// reduced to the extents), so the rect is the rung's own art at its authored
// berth.
WidgetRect news_art_rect(const PageSpace& ps, const AppAssets& a, const B& b,
                         std::size_t fr) {
    const auto& bank = ps.hi && a.mh_news ? a.mh_news : a.news_bank;
    if (!bank || fr >= bank->size()) return {ps.BX(b), ps.BY(b), 0, 0};
    const assets::Sprite& s = (*bank)[fr];
    return {ps.BX(b) + static_cast<int>(s.hotspot_x * ps.s),
            ps.BY(b) + static_cast<int>(s.hotspot_y * ps.s),
            static_cast<int>(s.w * ps.s), static_cast<int>(s.h * ps.s)};
}

}  // namespace

void NewsPage::layout(const PageSpace& ps, WidgetList& wl) const {
    const AppAssets& art = bx_.app.assets;
    // Tabs switch pages (menus P2-5: strip position -> page follows the
    // icon art order — sections at 0..5, the front page last).
    // A section with no story has a disabled (state 2) tab that
    // takes no click (0x594EA0 L22-24 / 0x59DB60).
    for (int i = 0; i < 7; ++i) {
        const int t = i == 6 ? 0 : i + 1;
        if (t != 0 && hooks_.section_pages && hooks_.section_pages(t) == 0)
            continue;
        wl.add(kNewsTabId0 + i,
               news_art_rect(ps, art, news_tab_berth(i),
                             static_cast<std::size_t>(3 * i)),
               [this, t] {
                   bx_.st.news_tab = t;
                   bx_.cues.play(UiCue::Click);
               });
    }
    // The section pager — 108 previous (0x59ED30, live while
    // sub > 0) and 109 next (0x59ECB0, live while page[sub+1] exists).
    if (bx_.st.news_tab >= 1 && bx_.st.news_tab <= 6 && hooks_.section_pages) {
        const int n = hooks_.section_pages(bx_.st.news_tab);
        int& sub = bx_.st.news_sub[static_cast<std::size_t>(bx_.st.news_tab - 1)];
        if (n > 0 && sub > n - 1) sub = n - 1;
        // The hit rects are the arrow frames' own extents (News fr 21/24).
        if (sub > 0)
            wl.add(kNewsPrevId, news_art_rect(ps, art, kBNewsPrev, 21), [this] {
                --bx_.st.news_sub[static_cast<std::size_t>(bx_.st.news_tab - 1)];
                bx_.cues.play(UiCue::Click);
            });
        if (sub + 1 < n)
            wl.add(kNewsNextId, news_art_rect(ps, art, kBNewsNext, 24), [this] {
                ++bx_.st.news_sub[static_cast<std::size_t>(bx_.st.news_tab - 1)];
                bx_.cues.play(UiCue::Click);
            });
    }
    // Reader-opened papers keep the SECTION tabs live (the retail 0x5EB600
    // double-switch); the auto-presented paper stays
    // click-anywhere-dismisses. The top tab strip (700-707) is live
    // (MgmtBook_CursorForHit 0x5FF080: any hit widget in the book's id bands 100-298 / 418-437 / 400 / 438 / 10 / 700-818 shows the arrow 8) —
    // the old cursor pass never listed it and showed deny.
    if (!bx_.st.news_auto) {
        for (int t = 0; t < 4; ++t) {
            wl.add(700 + t, page_widget(ps, tab_rect_l(t)),
                               [this, t] {
                                   set_pages(bx_.st, bx_.confirm,
                                             kLeftTabPages[t].left,
                                             kLeftTabPages[t].right);
                                   bx_.cues.play(UiCue::Click);
                               });
        }
        wl.add(705, page_widget(ps, tab_rect_r(1)), [this] {
            set_pages(bx_.st, bx_.confirm, BookLeft::Graphs,
                      BookRight::Graphs);
            bx_.cues.play(UiCue::Click);
        });
        wl.add(706, page_widget(ps, tab_rect_r(2)), [this] {
            set_pages(bx_.st, bx_.confirm, BookLeft::Map, BookRight::Map);
            bx_.st.map_dirty = true;
            bx_.cues.play(UiCue::Click);
        });
        wl.add(707, page_widget(ps, tab_rect_r(3)), [this] {
            set_pages(bx_.st, bx_.confirm, BookLeft::SaveLoad,
                      BookRight::SaveLoad);
            bx_.st.sl_status.clear();
            bx_.cues.play(UiCue::Click);
        });
    }
    // Fold: an auto-presented paper returns to the city (§1.3) — while
    // PLANNING it goes to the book spread instead (assign the week orders);
    // a reader-opened one back to the book page it came from (restore
    // token 1).
    wl.add(kNewsFoldId,
           ps.hi ? news_art_rect(ps, art, kBNewsFold, 27)
                 : page_widget(ps, kNewsFoldHit),
           [this] {
        const core::World& world = bx_.app.world;
        if (bx_.st.news_auto && !world.planning()) {
            if (hooks_.close_home) hooks_.close_home();
        } else {
            bx_.st.news = false;
            bx_.st.news_auto = false;
            set_pages(bx_.st, bx_.confirm, BookLeft::Restore,
                      BookRight::Restore);
            if (world.planning()) rebuild_roster(bx_.st, world);
        }
        bx_.cues.play(UiCue::Click);
    });
    // Week-end presentation: a click anywhere on the page dismisses to the
    // world (planning: to the book — the plan is assigned there); it cannot
    // re-fire until the next rollover (edge-triggered). The whole window.
    if (bx_.st.news_auto)
        wl.add(kNewsDismissId, WidgetRect{-(1 << 20), -(1 << 20), 1 << 21,
                                          1 << 21},
               [this] {
                   const core::World& world = bx_.app.world;
                   if (world.planning()) {
                       bx_.st.news = false;
                       bx_.st.news_auto = false;
                       set_pages(bx_.st, bx_.confirm, BookLeft::Restore,
                                 BookRight::Restore);
                       rebuild_roster(bx_.st, world);
                   } else if (hooks_.close_home) {
                       hooks_.close_home();
                   }
                   bx_.cues.play(UiCue::Click);
               });
}

}  // namespace goc::game::ui::book
