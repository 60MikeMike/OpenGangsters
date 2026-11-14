// The street view's small floating overlays, moved out of app.cpp's
// run() as Screens for the window stack (game/ui/window_stack.h): the
// week-ended interstitial, the pre-week planning plaque and the plan-view
// tooltip chip. Each keeps its state public — the frame driver's rollover,
// timers, Esc ladder and session reset still write it (moves those).
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "game/app_assets.h"
#include "game/ui/screen.h"

namespace goc::core {
class World;
}

namespace goc::game::ui {

// ---- week-ended interstitial (factory type 18, ctor 0x43DCE0 / update
// 0x43DE20): spawned at the rollover; RETURN / the OK widget (408) / the
// 300-tick auto-advance opens the management book on the newspaper.
// There is no other exit — 0x43DE20 never reads ESC, and the sim
// stays parked on the week-complete latch city+0x16E8 throughout.
struct WeekEnd {
    bool active = false;
    std::uint32_t week = 0;
    double t = 0.0;                 // auto-advance timer (seconds)
    bool ok = false;                // OK widget clicked (2.17:
                                    // interactive play waits for the
                                    // player; only autoplay soaks keep
                                    // the 9 s auto-advance)
};

// The interstitial's inputs for one frame.
struct WeekEndInput {
    bool ok = false;           // widget 408 released
    bool return_key = false;   // RETURN (byte_8FCC2C)
    bool escape = false;       // read by nothing
    bool attract_due = false;  // the attract/autoplay auto-advance
};

// True when the interstitial advances into the book (every retail exit of
// 0x43DE20 calls the book open 0x4045FC; none returns to the street).
inline bool week_end_advances(const WeekEndInput& in) {
    return in.ok || in.return_key || in.attract_due;
}

class WeekEndWindow final : public Screen {
public:
    static constexpr int kW = 240, kH = 78;   // client (design px)
    static constexpr int kOkId = 408;         // the OK widget

    explicit WeekEndWindow(const AppAssets& assets) : assets_(assets) {}

    WeekEnd state;

    // Outer top-left: centred, 60 px above the middle.
    static void origin(const present::Framebuffer& out, int S, int& x,
                       int& y);
    // The OK widget (window px).
    static WidgetRect ok_rect(const present::Framebuffer& out, int S);

    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    const AppAssets& assets_;
};

// ---- PRE-WEEK PLANNING plaque (world layer, top-centre): the week line +
// the bracketed begin-week hotspot, a view-side GO command that requests the
// week start (retail FSM state 4) and raises the "Begin the Working Week?"
// confirm over the management book (wave-11 R1). A recode surface until
// retires it.
class PlanningPlaque final : public Screen {
public:
    static constexpr int kBeginId = 1;   // the begin-week hotspot (recode)
    // The "TAB: ASSIGN ORDERS" prefix is gone with the TAB key
    // (the planning book no longer closes to the city; this plaque is now
    // reached only through the QA book toggle; closed the two
    // live leaks: the interstitial's Esc skip and a planning-phase load
    // that resumed on the street).
    static constexpr const char* kPre = "";
    static constexpr const char* kBtn = "[ BEGIN THE WORKING WEEK ]";
    // Under the street window's title bar and strip.
    static constexpr int kTop = 57;

    // `book_open` / `week_end` are read live (the plaque hides under the
    // book and the interstitial); `on_begin` is the begin-week confirm.
    PlanningPlaque(const core::World& world, const AppAssets& assets,
                   const bool& book_open, const WeekEnd& week_end,
                   std::function<void()> on_begin)
        : world_(world), assets_(assets), book_open_(book_open),
          week_end_(week_end), on_begin_(std::move(on_begin)) {}

    // The begin-week hotspot (window px).
    WidgetRect button_rect(const present::Framebuffer& out) const;

    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

private:
    bool up() const;

    const core::World& world_;
    const AppAssets& assets_;
    const bool& book_open_;
    const WeekEnd& week_end_;
    std::function<void()> on_begin_;
};

// ---- plan-view tooltip chip (planview_click 0x754420 / tooltip 0x754570):
// the first click on a cell shows a name chip anchored above the click
// point for 4 s; a second click on the same cell — or on the chip itself,
// which acts as a button — opens the info window (the street click arms
// and fires it; this Screen paints it).
struct ChipState {
    bool active = false;
    int fc = 0, fr = 0;          // armed cell (dword_902C6C)
    double expire = 0.0;         // seconds left (4.0 at arm)
    int x = 0, y = 0, w = 0, h = 0;   // chip rect (screen px)
    std::string label;
};

class TooltipChip final : public Screen {
public:
    explicit TooltipChip(const AppAssets& assets) : assets_(assets) {}

    ChipState state;

    void draw(FrameContext& fc) override;

private:
    const AppAssets& assets_;
};

}  // namespace goc::game::ui
