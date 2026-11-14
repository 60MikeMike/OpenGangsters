// The newspaper page (mode 11; Newspaper_Construct 0x594EA0, layout table
// 0x7A9B50 records), moved out of app.cpp's
// run(): the masthead pick, the front page's lead story + the W19-4
// photo layout, the six section pages and the page art. The paper reads the
// sim-side rollover digest (core/sim/news_digest.h) and the World; the
// story composition is split from the pixels so it unit-tests headless.
// The page's input (tabs, fold, dismiss) rides the book's click chain.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "assets/spr/spr.h"
#include "core/sim/news_digest.h"
#include "game/app_context.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"

namespace goc::present {
struct Framebuffer;
}
namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

// Newspaper section names (Newspaper_Construct 0x594EA0 L62-68).
inline constexpr const char* kNewsSections[6] = {
    "Business Moves", "Law Enforcement", "Crimes",
    "Charitable Acts", "Deaths", "Political News"};

// The paper's widget berths, shared by the paint and the hit rects
// (table 0x7A9B50 / 0x7AE840; the 800 set is re-authored, not the 1.25 map).
// Tabs +0x7E.. / +0x1AA..: the 640 x stays kNewsTabX (layout-file overridable).
inline constexpr short kNewsTabX8[7] = {75, 167, 258, 351, 443, 534, 626};
inline B news_tab_berth(int i) {
    return {static_cast<short>(kNewsTabX[i]), 95, kNewsTabX8[i], 120};
}
inline constexpr B kBNewsFold{600, 427, 747, 555};  // +0x20 News fr27
inline constexpr B kBNewsPrev{512, 258, 637, 322};  // +0x238 News fr21-23
inline constexpr B kBNewsNext{512, 343, 637, 427};  // +0x246 News fr24-26

class Newspaper {
public:
    Newspaper(const AppContext& app, const WorldQueries& wq)
        : app_(app), wq_(wq) {}

    // The front page's lead story: headline, body and the hatless photo's
    // portrait seed (0 = text-only layout).
    struct Lead {
        std::string headline, body;
        std::uint32_t photo_seed = 0;
        // The +0x3C14 photo grid's portrait seeds when the lead story
        // owns it (VICTIMS OF HATE! 0x59D310); empty = the week's casualties.
        std::vector<std::uint32_t> grid_seeds;
    };
    Lead front_page_lead(const core::NewsDigest& d) const;
    // What the page prints: the rollover's selection, or the
    // composition from `d` (no rollover yet, or a staged digest).
    Lead printed_lead(const core::NewsDigest& d) const;
    // Section page `tab` (1..6)'s stories, in print order.
    std::vector<std::string> section_stories(int tab,
                                             const core::NewsDigest& d) const;
    // The 0x59E8A0 page packer (one story always opens a page;
    // more join while height_of(page) <= max_h).
    static std::vector<std::vector<std::string>> pack_pages(
        const std::vector<std::string>& stories,
        const std::function<int(const std::vector<std::string>&)>& height_of,
        int max_h);
    // The section's packed pages at the 402x300 columns record (SP_LEADER
    // measure); empty when the section has no story (its tab is disabled,
    // 0x59DB60).
    std::vector<std::vector<std::string>> section_pages(
        int tab, const core::NewsDigest& d) const;
    // Chain 3 (WeeklyReport_BuildNewspaper 0x596640 @0x596BC7 +
    // news__mayor_slams_mob_headline 0x599520): -2 = no declaration, -1 = a
    // declaration naming nobody (a hostility tie), else the gang.
    int crackdown_target() const;
    // 0x59B9C0's gate (the lawyers' employed police > 100).
    bool fbi_dismissal() const;
    // The first gang with a campaign in/out record, or -1.
    static int camp_lead_gang(const core::NewsDigest& d);
    // (5) / (a): ui__newspaper_masthead_select 0x59E330 —
    // the quadrant of the press office (newspaper block) NEAREST the human
    // HQ: the paper's name + the two ear frames (+15300 / +15301).
    const char* masthead(int& ear1, int& ear2) const;
    // The picker's pure core. `press` = the newspaper blocks (bx, by) in
    // row-major order (rows outer; retail keeps <= 10); each scores its
    // CENTRE fine cell (5bx+2, 5by+2) by (int)sqrt((96dx)^2 + (96dy)^2)
    // from the HQ fine cell (0x60ACF0), the first on ties (strict <). The
    // owner preference (@0x59E499 / @0x59E4AC) compares against a stack
    // slot never written / a local's address, so it never fires and is not
    // modelled. Returns the masthead index 0 Post / 1 Times / 2 Herald / 3
    // Tribune by the centre vs (5W/2, 5H/2): Tribune = east + cy >= half
    // (south), Herald = east + north, Times = west + south, Post = west +
    // north. No press office (retail: index -1, then an out-of-bounds
    // read) -> the HQ cell itself (a recode guard).
    static int masthead_pick(const std::vector<std::pair<int, int>>& press,
                             int hq_col, int hq_row, int blocks_w,
                             int blocks_h);

    // Paint the page for tab `news_tab` (0 = front page, 1..6 = sections).
    void draw(present::Framebuffer& out, int news_tab,
              const core::NewsDigest& d, int news_sub = 0);

    // W19-4: the newspaper PHOTO-style head (0x53E090 via the Hatless
    // catalog — flat colour-100 fill, no hat over-layers) for a stable seed,
    // cached (same seed as the book's portraits, a distinct style — the
    // retail catalogs 0x7AFA00 / 0x7AFA04 are likewise distinct).
    const assets::Sprite* photo(std::uint32_t seed);

private:
    const AppContext& app_;
    const WorldQueries& wq_;
    std::vector<std::pair<std::uint32_t, assets::Sprite>> photos_;
};

}  // namespace goc::game::ui
