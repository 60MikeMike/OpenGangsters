// Gang-book drag-and-drop payload engine (the fully recovered
// retail machine). One shared payload slot + the mouse-manager drag latch,
// exactly the 0x62F800-family model:
//
//   * Latch (`MouseMgr_PumpEvents_DragLatch` 0x765550 @0x765704, the
//     mouse-manager +0xA64 byte): ON while LMB is held AND the cursor is
//     displaced from the press pixel (any distance, no threshold); OFF on
//     release OR when the cursor returns to the exact press pixel. Retail
//     also zeroes the pending click bits when the latch drops — "a drag
//     consumes the click". The recode's clicks fire on the PRESS edge (SDL
//     button-down), before any latch can exist, so the consume maps onto
//     the release edge: a drop never doubles as a widget click because no
//     release-click event exists in the recode input model at all.
//   * Registrars (`Book_DragPayload_RegisterPerson` 0x5ED7A0): gated on
//     `latch && !payload.active() && page-enabled`, payload = the person
//     under the cursor, ghost frame 0. Codes 1..6 are the person codes
//     (7..33 = the resources/police book row-icon family — same engine,
//     not this lane's surface). App-side: the per-page source rects.
//   * Drop (`DragPayload_GetOnRelease` 0x62F830): the code is readable only
//     when LMB is UP and a payload exists; the window frame driver clears
//     the payload every frame while LMB is up (@0x62DCF1), so consumers get
//     exactly ONE frame after release — an unconsumed drop cancels
//     silently (no sound, no snap-back).
//
// Pure logic (no app/platform deps) so the state machine unit-tests headless.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"

namespace goc::game::ui {

// Person payload codes (the four LIVE registrations; retail
// codes 4/5 are the cut tab-2 twins, registrable nowhere, not modeled).
enum : int {
    kDragNone = 0,
    kDragPoolHood = 1,     // hoods-page pool slot (retail HoodsPage 0x418170)
    kDragLieutenant = 2,   // gang-page selected lieutenant portrait (widget 218)
    kDragMember = 3,       // gang-page selected member-row portrait (widget 219)
    kDragHireRow = 6,      // hire-market row (retail PersonnelPage 0x4181E0)
};

// The Resources row-icon codes 7..33 (game/ui/book/resources_page;
// 0x5ED2E0) ride the same slot; their ghost is the icon, not a portrait.
inline constexpr bool is_resource_drag(int code) {
    return code >= 7 && code <= 33;
}

// The one shared payload slot (dword_80C3E0 payload / dword_80C81C code /
// dword_80C3B8 ghost frame).
struct DragPayload {
    int code = kDragNone;
    std::size_t person = SIZE_MAX;  // entity index (codes 1/2/3)
    int pool_row = -1;              // hire-pool index (code 6)
    // Ghost art: retail draws Sprites.spr frame dword_80C3B8
    // under the cursor — frame 0 for the person codes (art identity MED).
    // The recode ghost is the dragged person's composed portrait keyed by
    // `ghost_seed` (see the app's ghost-draw note); `ghost_frame` keeps the
    // byte-true Sprites.spr alternative one switch away.
    int ghost_frame = 0;
    std::uint32_t ghost_seed = 0;
    bool active() const { return code != kDragNone; }
    void clear() { *this = DragPayload{}; }
};

// Drag latch (mouse-manager +0xA64 mirror, dword_80C3BC). step() feeds one
// input frame; released() is the one-frame drop edge.
class DragLatch {
public:
    void step(bool lmb_down, float mx, float my) {
        released_ = prev_lmb_ && !lmb_down;
        if (lmb_down && !prev_lmb_) {
            press_x_ = mx;
            press_y_ = my;
        }
        // ON requires held + displaced; the return-to-press-pixel case drops
        // the latch even while the button stays held (0x765704).
        latched_ = lmb_down && (mx != press_x_ || my != press_y_);
        prev_lmb_ = lmb_down;
    }
    bool latched() const { return latched_; }
    bool released() const { return released_; }
    float press_x() const { return press_x_; }
    float press_y() const { return press_y_; }
    void reset() { *this = DragLatch{}; }

private:
    bool latched_ = false;
    bool prev_lmb_ = false;
    bool released_ = false;
    float press_x_ = 0.0f;
    float press_y_ = 0.0f;
};

// Promote wage quote — the staged WageQuote(31) port (retail 0x460870 via
// thunk 0x406D48). The retail quote = class base ($100 for the
// lieutenant/specialist ranks 26/27/31 vs $50 for hoods 28/29 — a $50 class
// premium, the same $50 the hire-as-lieutenant confirm quotes) + per-person
// skill/attitude terms + a raise waiver: a quote within $20 of the current
// wage folds to the current wage (no dialog, no raise). The recode wage
// ladder prices rank + skills once at hire (24 + 8·rank + 4·d4) and wages do
// not drift afterwards, so the skill terms reduce to the person's own
// demanded wage and the quote = wage + the $50 class premium; retained
// (wage-0 authored) members price like a fresh bottom-band hire ($24) plus
// the premium. The waiver branch is kept for the retail shape (reachable
// when a custom manager wage was set near the quote).
inline int promote_wage_quote(int current_wage) {
    const int base = current_wage > 0 ? current_wage : 24;
    const int quote = base + 50;
    return quote <= current_wage + 20 ? current_wage : quote;
}

// (wave-15): the card PAY editor step ("+$5 / right-click
// -$5"). The adjustment starts from the EFFECTIVE wage the card displays —
// authored members carry wage 0 (they bill inside baked running costs)
// and show the retail-style flat $40 placeholder, so a bare `0 + 5` set
// the boss's shown $40 to $5/wk (the human-path audit's DEAD row).
// Ceiling 999 (the field's display width); floor $5 — a 0 write would
// flip the member back to placeholder billing and the card would read
// $40 again.
inline int pay_step(int current_wage, bool up) {
    const int base = current_wage > 0 ? current_wage : 40;
    if (up) return base + 5 > 999 ? 999 : base + 5;
    return base - 5 < 5 ? 5 : base - 5;
}

// lieutCount — the roster-tab promote gate (retail book+312, gated < 8 by
// every tab-drop promote verb): live crew leaders (tag 28) of `gang`. The
// tag-31 boss is not a lieutenant slot (the recode convention everywhere:
// AI quota, meetings promotion, succession all count/write tag 28).
int lieutenant_count(const std::vector<core::Entity>& all, int gang);

// Team size for one leader — the team-band gate (retail `rec[8] < 9`):
// live members whose crew_leader_index1 references `leader_index`.
int team_size(const std::vector<core::Entity>& all, std::size_t leader_index);

}  // namespace goc::game::ui
