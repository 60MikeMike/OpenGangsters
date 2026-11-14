// R-11 page transitions as ONE app-level service
// (rider; the `fade_transition` remainder): the fade ramp, the
// deferred page swap and the UX8-04 buffered click, which were run() locals
// the menu, the street view and the session paths all reached through one
// `fade_transition` lambda. Screens take a reference and call begin().
//
// Retail runs BLOCKING palette ramps at every page transition (fade-out
// 0x5D0030 / fade-in 0x5CFD20 stall the frame loop
// consequences). The recode must NOT block the fixed-step frame
// loop, so the same ramps run as PRESENTATION frames: a transition begins
// a fade-out (input eaten, page still rendered), the page swap (the
// deferred action, possibly a blocking load or a video reel) runs at
// black, then the new page fades in. The transfer runs on the composed
// output at the frame tail (present::TransitionFade) — the sim scheduler
// is never gated on fade state (sim-inert; the pause choreography at each
// site matches today's instant transitions). Fade-in steps are inferred
// from the post-swap state exactly like retail: game view = step 7 +
// 2-frame arm (0x46FAD0/0x729CB0 -> 0x62CB30), frontend pages = step 5
// (0x63BD00 +0x11CC arm) — the frame driver picks them (it owns the app
// state the choice reads).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "present/fx/transition_fade.h"

namespace goc::platform {
struct InputFrame;
}

namespace goc::game {

class PageTransitions {
public:
    // A transition: fade the current frame out at `out_step` (retail 10 =
    // menu / in-game page swaps, quit, credits; 5 = the session teardown and
    // the outcome reel) and run `swap` once at black. Defensive: a begin
    // while a fade already owns the screen runs `swap` at once (input is
    // eaten mid-fade, so this cannot normally happen; the action is never
    // lost).
    void begin(int out_step, std::function<void()> swap);
    // A fade-IN alone (from idle or black): the boot's first page, the
    // at-black re-entry, the briefing's hard-cut slide change (retail
    // +0x11CC arm — 0x5CFD20 blanks to black first).
    void begin_in(int step, int hold_frames) {
        fade_.begin_in(step, hold_frames);
    }

    // A fade owns the screen (input is eaten).
    bool active() const { return fade_.active(); }
    // The fade-out completed: the frame driver runs the pending swap now.
    bool at_black() const { return fade_.at_black(); }

    // Frame driver, once per frame: advance the ramp.
    void tick(double dt) { fade_.tick(dt); }
    // Frame driver, at black: hand over the deferred swap (empty when none
    // is pending); the caller runs it, honours a quit raised inside it,
    // re-stamps its frame clock (the swap may block for seconds), then arms
    // the fade-in with begin_in.
    std::function<void()> take_pending();
    // Frame driver, after the tick: UX8-04 ★ buffered-click default (ledger2
    // row 10) — the documented input-buffering deviation AT THE FADE SITE:
    // retail fades BLOCKED the message pump, so a click landed mid-fade sat
    // in the OS queue and the ARRIVED page's handler received it when the
    // pump resumed. The recode ate it instead (~1.3 s of dead clicks per
    // transition — round-8 P3, round-9 re-verified). Shipped middle path:
    // the FIRST click landed while a fade owns the screen is buffered here
    // and re-delivered on the first post-fade frame, so the arrived page's
    // own hit-test resolves it at the buffered coordinates — one click, one
    // delivery. Any further click during the same fade is dropped (a
    // double-click cannot double-fire), and every OTHER input keeps the
    // eaten semantics (ESC included). The fade look/timing is untouched.
    void filter_input(platform::InputFrame& in);
    // Present tail: the frame-tail ramp on the composed RGBA output (in
    // place; identity while idle).
    void apply(std::uint8_t* rgba, std::size_t px_count) const {
        fade_.apply(rgba, px_count);
    }

private:
    present::TransitionFade fade_;
    std::function<void()> pending_;   // page swap; runs once at black
    bool click_pending_ = false;
    float click_x_ = 0.0f, click_y_ = 0.0f;
};

}  // namespace goc::game
