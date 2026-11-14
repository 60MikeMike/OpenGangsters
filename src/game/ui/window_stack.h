// The street view's floating windows as ONE stack of
// Windows — a Window is a Screen (game/ui/screen.h: layout / draw / hit /
// click) bound to a stack slot. The frame driver lays the stack out once
// per frame, routes the press, asks it for the cursor and paints it; the
// windows no longer reach into run()'s scope.
//
// (flagged behaviour change): ONE z-order, retail's window list
// (the doubly-linked z-list
// dword_80CA1C, create 0x62CC00 inserts at the top, raise 0x62E830; the
// frame driver 0x62D850 hit-scans front-to-back for the hovered panel —
// L121-132 — and draws back-to-front — L329-342). Click routing, the
// cursor pick and the paint all walk the SAME list now (kept three
// disagreeing orders: the plaque and the watch windows took presses before
// the reader but painted behind it; the cursor ladder never asked the
// watch windows or the clock). The list's bands, bottom to top:
//  - the street view's strip (the full-screen view = the bottom-most
//    window, type 2);
//  - the clock (world layer: its hit-test runs after ALL panels, 0x62D850
//    L133-138 — so it sits under every floating window);
//  - the floating windows, in a live z-order: a window that consumes a
//    press is raised to the front of the band (0x7357E0 sets the raise
//    flag +0x08 on any click inside; the driver raises it, L166-169) —
//    except the week-ended interstitial, the modal type-18 window (+0x3C
//    modal grab), which stays front-most;
//  - the tooltips (the chip, the popup captions): the cursor pass paints
//    the hovered panel's tooltip text AFTER the draw pass (L346-378), so
//    they paint over every window and never take input.
// Recorded reduction: the floating band starts in the old paint order and
// re-orders only on presses — the stack cannot see a window's creation
// (0x62CC00's insert-at-top) because the windows' open state lives in each
// Screen; a window opened behind another stays behind until clicked.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

#include "game/ui/screen.h"

namespace goc::game::ui {

using Window = Screen;

enum class WindowId : std::uint8_t {
    WeekEnd,       // week-ended interstitial (type 18)
    Plaque,        // pre-week planning plaque
    Watch,         // the person watch windows (their own inner z-order)
    Reader,        // telegram reader (type 21)
    Toast,         // telegram arrival toast
    RevealToast,   // UX10-01(c) scout-reveal toast
    BizPopup,      // business info popup (case 10)
    BizTooltip,    // the popup's hover captions
    Chip,          // plan-view tooltip chip
    Clock,         // the clock window
    Strip,         // The street view's icon strip (world_strip.h)
    Quit,          // The quit dialog (type 17, quit_dialog.h)
};
inline constexpr std::size_t kWindowCount = 12;

// The initial z-order, FRONT-to-back (the old paint order reversed).
inline constexpr std::array<WindowId, kWindowCount> kInitialZ = {
    WindowId::BizTooltip,  WindowId::Chip,     WindowId::Quit,
    WindowId::WeekEnd,
    WindowId::Reader,      WindowId::Plaque,   WindowId::RevealToast,
    WindowId::Toast,       WindowId::Watch,    WindowId::BizPopup,
    WindowId::Clock,       WindowId::Strip};
// The pinned bands (everything else floats and raises on a press).
constexpr bool is_tooltip(WindowId id) {
    return id == WindowId::BizTooltip || id == WindowId::Chip;
}
constexpr bool is_pinned(WindowId id) {
    return is_tooltip(id) || id == WindowId::WeekEnd ||
           id == WindowId::Clock || id == WindowId::Strip ||
           id == WindowId::Quit;
}

// The cursor slot over the open city when no window claims the point.
inline constexpr int kClientCursor = 10;

class WindowStack {
public:
    void bind(WindowId id, Window& w) {
        wins_[static_cast<std::size_t>(id)] = &w;
    }
    Window* get(WindowId id) const {
        return wins_[static_cast<std::size_t>(id)];
    }

    // Lay every bound window out for the frame (after the client resize
    // has picked the chrome tier).
    void layout(const FrameContext& fc);
    // Route a press front-to-back; the consuming window's id (nullopt =
    // the press falls through to the city). A consuming floating window is
    // raised to the front of the floating band.
    std::optional<WindowId> click(FrameContext& fc, float x, float y);
    // The cursor slot the windows show at (x,y); kClientCursor when none
    // claims it (the caller's armed-mode override applies then).
    int cursor(const FrameContext& fc, float x, float y) const;
    // Paint back-to-front.
    void draw(FrameContext& fc);

    // The live z-order, front-to-back.
    const std::array<WindowId, kWindowCount>& z_order() const { return z_; }
    // Raise a floating window to the front of its band (no-op for a pinned
    // one) — 0x62E830.
    void raise(WindowId id);
    // Back to kInitialZ (a session build: retail rebuilds the window list,
    // Level_InitSession 0x72BA90).
    void reset_order() { z_ = kInitialZ; }

private:
    std::array<Window*, kWindowCount> wins_{};
    std::array<WindowId, kWindowCount> z_ = kInitialZ;
};

// Transitional adapter: a Window over callables, for a window whose code
// has not moved into a module yet (the stack can hold it meanwhile).
class FnWindow final : public Window {
public:
    std::function<void(FrameContext&)> on_draw;
    std::function<int(const FrameContext&, float, float)> on_hit;
    std::function<bool(FrameContext&, float, float)> on_click;

    void draw(FrameContext& fc) override {
        if (on_draw) on_draw(fc);
    }
    int hit(const FrameContext& fc, float x, float y) const override {
        return on_hit ? on_hit(fc, x, y) : -1;
    }
    bool click(FrameContext& fc, float x, float y) override {
        return on_click ? on_click(fc, x, y) : false;
    }
};

}  // namespace goc::game::ui
