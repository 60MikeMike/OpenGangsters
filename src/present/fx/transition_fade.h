// Page-transition fade: the retail palette-ramp fades translated onto the
// recode's 32-bit composed output (R-11; recode mapping note,
// "replace fades with render-target alpha fade").
//
// Retail model (blocking loops over IDirectDrawPalette::SetEntries):
//   fade-out 0x5D0030: every RGB channel of the CURRENT palette decrements
//     by `step` per pass (floor 0) until all black - one pass per flip wait.
//   fade-in  0x5CFD20: current := black, then every channel steps toward the
//     target by +-`step` per pass (overshoot snaps) until converged.
//   Steps shipped: fade-out 5 (boot/session/outcome sites) and 10 (menu page
//     swaps, in-game page swaps, quit, credits); fade-in 7 (game.pal apply,
//     0x62CB30) and 5 (menu pages via 0x63BD00, intro logos 0x72A5E0).
//
// Because every retail screen pixel showed a palette entry, mutating entries
// by f() equals applying f() per pixel of the composed output. The faithful
// output ramp is therefore NOT a plain multiply:
//   fade-out pass k:  out = max(c - k*step, 0)      (shadows die first)
//   fade-in  pass k:  out = min(c, k*step)          (highlights land last)
// Pass cadence: retail runs one pass per vblank of the 640x480 fullscreen
// mode (~60 Hz), so durations are ceil(255/step)/60 s:
//   out 10 = 26 passes ~ 433 ms   out 5 = 51 passes ~ 850 ms
//   in   7 = 37 passes ~ 617 ms   in  5 = 51 passes ~ 850 ms
// The recode time-bases the pass counter (note) and quantises
// to whole passes, so high-refresh displays keep the retail cadence and the
// stepped look. The game-view fade-in additionally holds 2 presented frames
// of black before ramping (the 0x729CB0 dword_902828 / 0x46FAD0 +0x3AD8
// two-frame arm counters).
//
// Sim-inert by construction: this class holds no world/scheduler reference;
// it maps (dt, frame) -> a per-pixel transfer applied at the present tail.
#pragma once

#include <cstddef>
#include <cstdint>

namespace goc::present {

class TransitionFade {
public:
    enum class Phase : std::uint8_t {
        Idle,    // no fade; apply() is the identity
        Out,     // ramping down (retail 0x5D0030)
        Black,   // fade-out complete; holding black until begin_in()
        HoldIn,  // begin_in() issued; holding black for the 2-frame arm
        In,      // ramping up (retail 0x5CFD20)
    };

    // Retail pass clock: one palette pass per vblank of the 640x480@60 mode.
    static constexpr double kPassHz = 60.0;

    // Begin a fade-out at `step` (retail 5 or 10) from the full image.
    void begin_out(int step);
    // Begin a fade-in at `step` (retail 5 menu pages / 7 game.pal) after
    // `hold_frames` presented frames of black (retail 2-frame view-entry arm;
    // 0 for menu pages). Callable from Idle (boot/autoplay first page) or
    // from Black (the normal out -> swap -> in choreography).
    void begin_in(int step, int hold_frames);
    // Abandon any fade (apply() becomes identity).
    void cancel();

    Phase phase() const { return phase_; }
    // True while a fade owns the screen (input is eaten - retail fades ran
    // as blocking loops, so no input was processed while one ran).
    bool active() const { return phase_ != Phase::Idle; }
    // True exactly when the fade-out has completed and the page swap (the
    // deferred transition action) should run.
    bool at_black() const { return phase_ == Phase::Black; }

    // Advance by one presented frame worth of wall time. Call once per frame
    // before the present-tail apply().
    void tick(double dt_seconds);

    // Apply the current transfer to the composed RGBA output (px_count
    // pixels, 4 bytes each; alpha untouched). Identity when Idle.
    void apply(std::uint8_t* rgba, std::size_t px_count) const;

    // Whole passes completed for the current ramp (tests/telemetry).
    int passes() const;
    // Ramp passes needed to finish a ramp at `step` (= ceil(255/step)).
    static int passes_for(int step) { return (255 + step - 1) / step; }

private:
    Phase phase_ = Phase::Idle;
    int step_ = 0;           // palette units per pass for the active ramp
    int hold_left_ = 0;      // HoldIn: presented frames of black remaining
    double clock_ = 0.0;     // seconds into the active ramp (quantised out)
};

}  // namespace goc::present
