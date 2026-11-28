// The management book's spread chrome — what every left/right page
// pair sits in: the spread base + the two top tab
// strips (700-707) + the corner curls (172 / the planning "Hit the
// streets!" 400) + the spine plate and bookmark clips (739/740) + the
// roster spine tabs (709-716); the 2-button confirm dialog (the 0x406F32
// factory, confirm slot book[1327]); the in-game HELP
// pad / topic popup; the curl hint, the UX8-05 spine-tab tooltip and the
// drag ghost. The chrome's widgets ride the frame driver's
// click chain at their own precedence slots (confirm first, the tabs ahead
// of the pages, the bookmarks / curls / roster rows after them), so it
// exposes one list per slot.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "game/ui/book/book_page.h"

namespace goc::assets {
struct Sprite;
}

namespace goc::game::ui {
struct BizHover;
struct DragPayload;
}  // namespace goc::game::ui

namespace goc::game::ui::book {

// U17 (TIP-CHIPS): a hovered roster tab's text tip, 0x58EFD0 @0x58F084:
// wsprintf("%s \"%s\" %s<newline>%s", vt+0x70(15) forename 0x461A90, vt+0x12C nickname
// 0x461AF0 (+0x70), vt+0x74(15) surname 0x461AC0, +352 the team name) - the
// arguments are pushed by the three calls in turn (the 0x284 vtable 0x77E848
// slots 28 / 75 / 29). The recode's names: person_name_parts. Reduction: an
// unset team name prints an empty second line (retail passes the +352 pointer).
std::string roster_tab_tip(const BookContext& bx, std::size_t ent);
// U17: its anchor, the panel's +260 / +264 from 0x62A940's offsTab case 0 for
// the roster strip record (gang table +1632: 640 0x7A6120 (11,41), 800 0x7AAE10
// (11,48); bank 0 LieutenantsLeftScreen, size frame 63, ids 709-716): x = record
// x + frame width + 10, y = record y + frame height / 2 + the offsTab-0 y offset
// of tab `i` (640 0x7A65F8: 6 + 52i; 800 0x7AB2E8: 4, 68, 134, 199, 264, 329,
// 394, 459). Screen pixels.
void roster_tab_anchor(const AppAssets& a, const PageSpace& ps, int i, int& x, int& y);

// Confirm dialog furniture (640-space; shared by draw / click / cursor).
inline constexpr int kCfPlX = 170, kCfPlY = 200, kCfPlW = 300, kCfPlH = 86;
inline constexpr int kCfYesX = 205, kCfYesY = 254, kCfBtnW = 60,
                     kCfBtnH = 22;
inline constexpr int kCfNoX = 375, kCfNoY = 254;
// A one-button message box (MsgBoxWindow_Build 0x4A5830 codes 0 /
// 9000) centres its Buttons.spr face on the plaque (the retail single-
// button berth: (width - margins - button) / 2 + left margin), on the
// YES / NO row.
int confirm_button_frame(int buttons);   // -1 = the YES / NO pair
WidgetRect confirm_single_rect(const PageSpace& ps, const AppAssets& a,
                               int buttons);
// Ghost art switch (identity MED): true = the dragged
// person's composed portrait under the cursor (this build's choice —
// unambiguous, matches the recode's portrait language); false = the
// byte-true Sprites.spr frame drag.ghost_frame (fr 0 for person codes, a
// 68x22 beige chrome plate whose on-screen look retail never showed).
inline constexpr bool kDragGhostPortrait = true;

// Widget ids: the retail tab / bookmark / roster ids; recode ids for the
// confirm buttons and the curls' context-return slot.
inline constexpr int kTabLId0 = 700, kTabRId0 = 704;
inline constexpr int kRosterId0 = 709;
inline constexpr int kBmPoolId = 739, kBmVehId = 740, kBmWpnId = 741;
inline constexpr int kHitStreetsId = 400;
inline constexpr int kCurlId = 172;
inline constexpr int kCfYesId = 0x2300, kCfNoId = 0x2301, kCfOkId = 0x2302;

// The help pass's verdict on a book click (the click chain's help slot).
enum class HelpClick {
    None,      // not a help click — the chain continues
    Toggled,   // the "?" pad flipped help mode — consumed, chain continues
    Done,      // the popup dismissed / a topic opened — the click is spent
};

// The shell-owned chrome state (held by reference: it outlives the screen).
struct ChromeShell {
    bool& help_mode;            // "?" armed: the next click explains
    std::string& help_popup;    // the open topic text ("" = none)
    const BizHover& spine_hover;   // the hovered roster spine tab
    const DragPayload& drag;       // the drag machine
};
// The shell's services the chrome calls back into.
struct ChromeHooks {
    // The cached composed portrait for a stable seed (the drag ghost).
    std::function<const assets::Sprite*(std::uint32_t)> portrait;
    // The planning bottom curl raises "Begin the Working Week?".
    std::function<void()> begin_week;
};

class SpreadChrome {
public:
    void set_report_enabled(std::function<bool(int)> f) { report_enabled_ = std::move(f); }
    SpreadChrome(const BookContext& bx, const ChromeShell& sh)
        : bx_(bx), sh_(sh) {}

    void set_hooks(ChromeHooks h) { hooks_ = std::move(h); }

    // One click-chain slot's widget list.
    struct Slot {
        const SpreadChrome& c;
        void (SpreadChrome::*fn)(const PageSpace&, WidgetList&) const;
        void layout(const PageSpace& ps, WidgetList& wl) const {
            (c.*fn)(ps, wl);
        }
    };
    // The modal confirm's YES / NO (while up the book denies elsewhere).
    Slot confirm() const { return {*this, &SpreadChrome::layout_confirm}; }
    // The two top tab strips (right 704-707 first, then left 700-703).
    Slot tabs() const { return {*this, &SpreadChrome::layout_tabs}; }
    // The spine bookmarks, the curls (the planning gate ahead of the
    // context return) and the roster spine tabs.
    Slot tail() const { return {*this, &SpreadChrome::layout_tail}; }

    // The help slot of the click chain (the popup dismiss, the "?" pad,
    // the armed "explain this" topic pick).
    HelpClick help_click(const PageSpace& ps, float click_x,
                         float click_y) const;
    // The cursor's help question: an open popup dismisses anywhere (all
    // live); the "?" pad is always live on the book spreads.
    bool help_live(const PageSpace& ps, float mx, float my) const;

    // Paint: the spread base, tab strips, curls, the gang page's category /
    // reports column and the spine plate + bookmarks (the 0x46FD00 record
    // order); the confirm dialog; the curl hint; the help banner / popup,
    // the spine-tab tooltip and the drag ghost (over everything).
    void draw_spread(const BookPaint& p) const;
    void draw_spine(const BookPaint& p) const;
    void draw_confirm(const BookPaint& p) const;
    void draw_curl_hint(const BookPaint& p, float mx, float my) const;
    // U15: post the curl / roster-tab hover to the book's Tooltip clock
    // (book_state tip_post) ahead of the page draws.
    void post_tips(const BookPaint& p, float mx, float my) const;
    void draw_overlays(const BookPaint& p, float mx, float my) const;

private:
    std::function<bool(int)> report_enabled_;
    void layout_confirm(const PageSpace& ps, WidgetList& wl) const;
    void layout_tabs(const PageSpace& ps, WidgetList& wl) const;
    void layout_tail(const PageSpace& ps, WidgetList& wl) const;

    const BookContext& bx_;
    ChromeShell sh_;
    ChromeHooks hooks_;
};

}  // namespace goc::game::ui::book
