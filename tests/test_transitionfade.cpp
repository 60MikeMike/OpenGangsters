// R-11 transition-fade ramp pins: the retail
// palette-fade family translated onto the recode's composed RGBA output.
//   fade-out 0x5D0030: out = max(c - k*step, 0) per channel, one pass per
//     1/60 s; all-black after ceil(255/step) passes (step 10 = 26 passes
//     ~433 ms, step 5 = 51 ~850 ms).
//   fade-in 0x5CFD20: out = min(c, k*step); converged after ceil(255/step)
//     passes (step 7 = 37 ~617 ms, step 5 = 51 ~850 ms); the game-view
//     variant holds 2 PRESENTED frames of black first (0x729CB0
//     dword_902828 / 0x46FAD0 +0x3AD8 arm counters).
// The ramp is sim-inert: pure (dt, frame) -> per-pixel transfer, no world
// or scheduler access; idle apply() must be the identity.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "present/fx/transition_fade.h"
#include "test_framework.h"

using goc::present::TransitionFade;

namespace {

constexpr double kFrame = 1.0 / 60.0;   // one retail vblank pass

// A 6-pixel probe covering black, dark, mid, bright, white, mixed.
std::vector<std::uint8_t> probe_pixels() {
    return {
        0,   0,   0,   255,   // black
        10,  20,  30,  255,   // dark
        100, 120, 140, 255,   // mid
        200, 210, 220, 255,   // bright
        255, 255, 255, 255,   // white
        7,   130, 250, 255,   // mixed channels
    };
}

}  // namespace

GOC_TEST(transitionfade_fadeout_subtractive_transfer) {
    // Retail 0x5D0030: every nonzero channel decrements by step per pass
    // (floor 0). Pin the transfer at pass counts 1, 13 and 26 for step 10.
    const std::vector<std::uint8_t> src = probe_pixels();
    for (int target_pass : {1, 13, 26}) {
        TransitionFade g;
        g.begin_out(10);
        for (int k = 0; k < target_pass; ++k) g.tick(kFrame);
        EXPECT_EQ(g.passes(), target_pass);
        std::vector<std::uint8_t> px = src;
        g.apply(px.data(), px.size() / 4);
        const int L = target_pass * 10 > 255 ? 255 : target_pass * 10;
        for (std::size_t i = 0; i < px.size(); i += 4) {
            for (std::size_t c = 0; c < 3; ++c) {
                const int want = src[i + c] > L ? src[i + c] - L : 0;
                EXPECT_EQ(static_cast<int>(px[i + c]), want);
            }
            EXPECT_EQ(static_cast<int>(px[i + 3]), 255);   // alpha untouched
        }
    }
    // Retail pass-count identity: ceil(255/10) = 26, ceil(255/5) = 51,
    // ceil(255/7) = 37 (the fade durations).
    EXPECT_EQ(TransitionFade::passes_for(10), 26);
    EXPECT_EQ(TransitionFade::passes_for(5), 51);
    EXPECT_EQ(TransitionFade::passes_for(7), 37);
}

GOC_TEST(transitionfade_fadeout_reaches_black_at_retail_duration) {
    // Step 10: 26 passes = ~433 ms. One frame before, white must still be
    // visible; at 26 passes the phase is Black and the output all-black.
    TransitionFade f;
    f.begin_out(10);
    for (int k = 0; k < 25; ++k) f.tick(kFrame);
    EXPECT(f.phase() == TransitionFade::Phase::Out);
    std::vector<std::uint8_t> px = probe_pixels();
    f.apply(px.data(), px.size() / 4);
    EXPECT_EQ(static_cast<int>(px[16]), 5);   // white channel: 255 - 250
    f.tick(kFrame);
    EXPECT(f.at_black());
    px = probe_pixels();
    f.apply(px.data(), px.size() / 4);
    for (std::size_t i = 0; i < px.size(); i += 4)
        EXPECT_EQ(static_cast<int>(px[i]) + px[i + 1] + px[i + 2], 0);
    // Wall-clock mapping: 26 passes at 60 Hz = 433 ms (retail vblank pace).
    EXPECT(26.0 / 60.0 > 0.432 && 26.0 / 60.0 < 0.434);
}

GOC_TEST(transitionfade_fadein_ceiling_transfer) {
    // Retail 0x5CFD20: from black, out = min(c, k*step). Dark channels land
    // early (c <= k*step shows the FINAL value), highlights last.
    TransitionFade f;
    f.begin_in(7, 0);
    EXPECT(f.phase() == TransitionFade::Phase::In);
    const std::vector<std::uint8_t> src = probe_pixels();
    for (int k = 1; k <= 37; ++k) {
        f.tick(kFrame);
        std::vector<std::uint8_t> px = src;
        f.apply(px.data(), px.size() / 4);
        if (f.phase() == TransitionFade::Phase::Idle) {
            // Converged (pass 37): identity from here on.
            EXPECT_EQ(k, 37);
            for (std::size_t i = 0; i < px.size(); ++i)
                EXPECT_EQ(static_cast<int>(px[i]), static_cast<int>(src[i]));
            break;
        }
        const int L = k * 7 > 255 ? 255 : k * 7;
        for (std::size_t i = 0; i < px.size(); i += 4)
            for (std::size_t c = 0; c < 3; ++c) {
                const int s = src[i + c];
                EXPECT_EQ(static_cast<int>(px[i + c]), s < L ? s : L);
            }
    }
    EXPECT(f.phase() == TransitionFade::Phase::Idle);
}

GOC_TEST(transitionfade_view_entry_two_frame_hold) {
    // The game-view fade-in (step 7) arms after 2 PRESENTED frames of black
    // (0x729CB0 counts frames, not time - a fast or slow frame pair must
    // behave identically).
    TransitionFade f;
    f.begin_in(7, 2);
    EXPECT(f.phase() == TransitionFade::Phase::HoldIn);
    std::vector<std::uint8_t> px = probe_pixels();
    f.apply(px.data(), px.size() / 4);
    for (std::size_t i = 0; i < px.size(); i += 4)
        EXPECT_EQ(static_cast<int>(px[i]) + px[i + 1] + px[i + 2], 0);
    f.tick(1.0);   // a whole SECOND of stall: still only ONE frame consumed
    EXPECT(f.phase() == TransitionFade::Phase::HoldIn);
    f.tick(kFrame);
    EXPECT(f.phase() == TransitionFade::Phase::In);
    // First ramp frame: ceiling 7 (pass 1).
    f.tick(kFrame);
    px = probe_pixels();
    f.apply(px.data(), px.size() / 4);
    EXPECT_EQ(static_cast<int>(px[4]), 7);    // dark r=10 clamps to 7
    EXPECT_EQ(static_cast<int>(px[20]), 7);   // mixed r=7 already final
}

GOC_TEST(transitionfade_choreography_discipline) {
    // Out -> Black (at_black holds until the swap runs) -> begin_in -> In
    // -> Idle; cancel() from any phase idles; idle apply() is the identity.
    TransitionFade f;
    EXPECT(!f.active());
    std::vector<std::uint8_t> px = probe_pixels();
    const std::vector<std::uint8_t> src = probe_pixels();
    f.apply(px.data(), px.size() / 4);   // idle = identity
    for (std::size_t i = 0; i < px.size(); ++i)
        EXPECT_EQ(static_cast<int>(px[i]), static_cast<int>(src[i]));
    f.begin_out(5);
    EXPECT(f.active());
    EXPECT(!f.at_black());
    int guard = 0;
    while (!f.at_black() && ++guard < 200) f.tick(kFrame);
    EXPECT_EQ(guard, TransitionFade::passes_for(5));   // 51 passes
    // Black holds indefinitely until the swap runs (pending action window).
    for (int i = 0; i < 10; ++i) f.tick(kFrame);
    EXPECT(f.at_black());
    f.begin_in(5, 0);
    EXPECT(f.phase() == TransitionFade::Phase::In);
    guard = 0;
    while (f.active() && ++guard < 200) f.tick(kFrame);
    EXPECT_EQ(guard, TransitionFade::passes_for(5));
    // cancel() mid-ramp -> identity immediately.
    f.begin_out(10);
    f.tick(kFrame);
    f.cancel();
    EXPECT(!f.active());
    px = probe_pixels();
    f.apply(px.data(), px.size() / 4);
    for (std::size_t i = 0; i < px.size(); ++i)
        EXPECT_EQ(static_cast<int>(px[i]), static_cast<int>(src[i]));
}

GOC_TEST(transitionfade_pass_quantised_high_refresh) {
    // 144 Hz frames must produce the SAME pass sequence as 60 Hz (the ramp
    // quantises to whole retail passes; between vblanks retail held the
    // palette). Compare inside one pass window: 12 x 1/60 s = 200.0 ms and
    // 29 x 1/144 s = 201.4 ms both sit in pass 12 of the step-10 ramp
    // (window [200.0, 216.7) ms).
    TransitionFade a;
    TransitionFade b;
    a.begin_out(10);
    b.begin_out(10);
    for (int k = 0; k < 12; ++k) a.tick(kFrame);
    for (int k = 0; k < 29; ++k) b.tick(1.0 / 144.0);
    EXPECT_EQ(a.passes(), 12);
    EXPECT_EQ(b.passes(), 12);
    std::vector<std::uint8_t> pa = probe_pixels(), pb = probe_pixels();
    a.apply(pa.data(), pa.size() / 4);
    b.apply(pb.data(), pb.size() / 4);
    for (std::size_t i = 0; i < pa.size(); ++i)
        EXPECT_EQ(static_cast<int>(pa[i]), static_cast<int>(pb[i]));
    // A 144 Hz full ramp still finishes at the retail duration: the pass
    // count at 433 ms (62 x 1/144 = 430.6 ms -> pass 25, still Out; 63
    // frames = 437.5 ms -> pass 26 = Black).
    TransitionFade c;
    c.begin_out(10);
    for (int k = 0; k < 62; ++k) c.tick(1.0 / 144.0);
    EXPECT(c.phase() == TransitionFade::Phase::Out);
    c.tick(1.0 / 144.0);
    EXPECT(c.at_black());
}
