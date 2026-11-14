// Fixed-step simulation scheduler. The original sim thread targets a ~30 ms tick
// (sub_729D90/sub_729DD0) decoupled from render framerate; the master entity update
// (sub_663EF0) runs the heavy phase every other tick. We reproduce the fixed step
// with an accumulator so the sim is deterministic and framerate-independent.
//
// SPEED MODEL (matches the original): fast-forward
// does NOT run more ticks — the tick RATE is constant and the discrete speed
// multiplier {1,2,4,8,10} becomes the tickScale (city+0x16D8) passed into the
// per-tick movement/anim update, which multiplies step distances and frame
// advances. The game clock advances `city time += 30 * tickScale` per tick, so
// tick_count() here counts SCALED TIME UNITS (+= multiplier per executed tick):
// weekly cadence (ticks_per_week units) arrives multiplier-times faster in
// wall-clock at fast-forward, exactly like the original.
//
// DETERMINISM CONTRACT: the sim must be a pure function of
// (state, tick_count). Wall-clock and frame pacing decide only HOW MANY ticks
// run per frame — never WHICH sim work happens at a given tick. Two rules
// enforce it here:
//   1. Game-time credit lands per EXECUTED tick (consume_tick), so a consumer
//      stepping the batch one tick at a time sees the exact per-tick clock and
//      can fire tick-indexed work (weekly commits) at the precise crossing
//      tick instead of at the frame-batch boundary.
//   2. The kMaxCatchUp burst cap DROPS WALL-CLOCK BACKLOG, never sim ticks:
//      the executed tick sequence stays gapless (…N, N+1, N+2…) and game time
//      simply slews (runs slower than real time) on slow frames — a speed
//      governor, not a tick skip.
#pragma once

#include <cstdint>

namespace goc::core {

class Scheduler {
public:
    // tick_hz: simulation ticks per real second (default ~33.33 = 30 ms),
    // independent of the speed level.
    explicit Scheduler(double tick_hz = 1000.0 / 30.0);

    // Feed real elapsed seconds; returns the number of BASE-RATE ticks to run
    // now and credits game time for all of them up front. Caps the catch-up
    // burst at kMaxCatchUp ticks per pump (~a frame's worth of sim budget)
    // and DROPS the wall-clock backlog beyond it (slewing) so a stall or an
    // expensive tick can never snowball into a catch-up spiral.
    // Equivalent to begin_pump() + consume_tick() x budget.
    int pump(double real_dt_seconds);

    // Split pump (World::advance): bank real elapsed seconds and return this
    // frame's tick budget WITHOUT crediting game time yet. The caller runs
    // each tick and calls consume_tick() as it executes (accumulator -= one
    // tick, ticks_ += live multiplier), so tick_count() is exact at every
    // step and tick-indexed work (the weekly commit) can fire at the precise
    // crossing tick. When the burst cap is hit the surplus backlog is
    // dropped HERE (accumulator clipped to the budget) — wall-time slew,
    // never a tick skip. Unconsumed budget stays banked (an early stop —
    // the planning halt — may discard it explicitly via drop_backlog()).
    int begin_pump(double real_dt_seconds);
    void consume_tick();
    // Discard any banked fraction/backlog (the planning halt parks the sim;
    // wall-clock accrued behind the parked window must not burst on release).
    void drop_backlog() { accumulator_ = 0.0; }

    // Discrete speed levels 1,2,4,8,10 (index 0..4); level 0 is 1X. Pause is the
    // separate set_paused() flag, as in retail (0x663EF0 gates on city+0x14E4,
    // the speed byte is city+0x16D8).
    void set_speed_level(int level);
    int speed_level() const { return speed_level_; }
    // The tickScale to pass into the per-tick subsystem updates.
    int tick_scale() const { return speed_multiplier(speed_level_); }
    void set_paused(bool p) { paused_ = p; }
    bool paused() const { return paused_; }

    // Scaled time units: advances by speed_multiplier() per executed tick
    // (the original's city-time counter; weeks accrue against this).
    std::uint64_t tick_count() const { return ticks_; }
    double tick_seconds() const { return tick_dt_; }
    static int speed_multiplier(int level);  // level 0..4 -> {1,2,4,8,10}; else 1

    // Max base ticks per pump: 8 x ~3.5 ms movement tick ≈ 28 ms of sim, so a
    // slow frame recovers instead of spiralling (the wall-clock remainder is
    // dropped; the sim tick sequence itself never gaps).
    static constexpr int kMaxCatchUp = 8;

private:
    double tick_dt_;        // seconds per tick (speed-independent)
    double accumulator_ = 0.0;
    std::uint64_t ticks_ = 0;   // scaled time units (see tick_count())
    int speed_level_ = 0;   // index into {1,2,4,8,10}
    bool paused_ = false;
};

}  // namespace goc::core
