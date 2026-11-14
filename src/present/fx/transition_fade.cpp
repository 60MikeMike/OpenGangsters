#include "present/fx/transition_fade.h"

#include <algorithm>

namespace goc::present {

void TransitionFade::begin_out(int step) {
    step_ = std::max(1, step);
    hold_left_ = 0;
    clock_ = 0.0;
    phase_ = Phase::Out;
}

void TransitionFade::begin_in(int step, int hold_frames) {
    step_ = std::max(1, step);
    hold_left_ = std::max(0, hold_frames);
    clock_ = 0.0;
    phase_ = hold_left_ > 0 ? Phase::HoldIn : Phase::In;
}

void TransitionFade::cancel() {
    phase_ = Phase::Idle;
    step_ = 0;
    hold_left_ = 0;
    clock_ = 0.0;
}

int TransitionFade::passes() const {
    if (phase_ == Phase::Idle) return 0;
    if (phase_ == Phase::Black) return passes_for(step_);
    if (phase_ == Phase::HoldIn) return 0;
    // Epsilon absorbs accumulated FP dust from summed frame times (a pass
    // boundary hit by N exact 1/60 s frames must count as N passes).
    return static_cast<int>(clock_ * kPassHz + 1e-6);
}

void TransitionFade::tick(double dt_seconds) {
    switch (phase_) {
        case Phase::Idle:
        case Phase::Black:
            return;
        case Phase::HoldIn:
            // The retail arm counters count PRESENTED frames, not time
            // (0x729CB0 increments dword_902828 once per frame tail).
            if (--hold_left_ <= 0) {
                hold_left_ = 0;
                clock_ = 0.0;
                phase_ = Phase::In;
            }
            return;
        case Phase::Out:
            clock_ += std::max(0.0, dt_seconds);
            if (passes() >= passes_for(step_)) phase_ = Phase::Black;
            return;
        case Phase::In:
            clock_ += std::max(0.0, dt_seconds);
            if (passes() >= passes_for(step_)) cancel();   // converged
            return;
    }
}

void TransitionFade::apply(std::uint8_t* rgba, std::size_t px_count) const {
    if (phase_ == Phase::Idle || rgba == nullptr) return;
    // Level in palette units. Out: subtract L (retail decrements the live
    // palette k times by step). In/holds: ceiling L (retail steps every
    // channel up from black toward its target, so a channel c shows
    // min(c, k*step)).
    const int L = std::min(255, passes() * step_);
    if (phase_ == Phase::Out) {
        if (L <= 0) return;
        for (std::size_t i = 0; i < px_count; ++i) {
            std::uint8_t* p = rgba + i * 4;
            p[0] = static_cast<std::uint8_t>(p[0] > L ? p[0] - L : 0);
            p[1] = static_cast<std::uint8_t>(p[1] > L ? p[1] - L : 0);
            p[2] = static_cast<std::uint8_t>(p[2] > L ? p[2] - L : 0);
        }
        return;
    }
    // Black / HoldIn / In: rising ceiling (0 while holding black).
    const int C = (phase_ == Phase::In) ? L : 0;
    for (std::size_t i = 0; i < px_count; ++i) {
        std::uint8_t* p = rgba + i * 4;
        if (p[0] > C) p[0] = static_cast<std::uint8_t>(C);
        if (p[1] > C) p[1] = static_cast<std::uint8_t>(C);
        if (p[2] > C) p[2] = static_cast<std::uint8_t>(C);
    }
}

}  // namespace goc::present
