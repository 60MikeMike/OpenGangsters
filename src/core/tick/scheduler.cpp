#include "core/tick/scheduler.h"

namespace goc::core {

Scheduler::Scheduler(double tick_hz) : tick_dt_(tick_hz > 0.0 ? 1.0 / tick_hz : 0.03) {}

int Scheduler::speed_multiplier(int level) {
    switch (level) {
        case 0: return 1;
        case 1: return 2;
        case 2: return 4;
        case 3: return 8;
        case 4: return 10;
        default: return 1;
    }
}

void Scheduler::set_speed_level(int level) {
    if (level < 0) level = 0;
    if (level > 4) level = 4;
    speed_level_ = level;
}

int Scheduler::begin_pump(double real_dt_seconds) {
    if (paused_ || real_dt_seconds <= 0.0) return 0;
    // Constant tick RATE: real time only (the speed multiplier scales the
    // per-tick work via tick_scale(), not the tick count).
    accumulator_ += real_dt_seconds;
    int budget = 0;
    double probe = accumulator_;
    while (probe >= tick_dt_ && budget < kMaxCatchUp) {
        probe -= tick_dt_;
        ++budget;
    }
    // Burst cap hit: drop the surplus WALL-CLOCK backlog now (slew). The
    // accumulator keeps exactly the budgeted ticks' worth, so consuming the
    // full budget drains it; the executed tick sequence never gaps.
    if (budget >= kMaxCatchUp) accumulator_ = kMaxCatchUp * tick_dt_;
    return budget;
}

void Scheduler::consume_tick() {
    accumulator_ -= tick_dt_;
    if (accumulator_ < 0.0) accumulator_ = 0.0;  // FP dust guard (never a whole tick)
    ticks_ += static_cast<std::uint64_t>(speed_multiplier(speed_level_));  // scaled units
}

int Scheduler::pump(double real_dt_seconds) {
    const int budget = begin_pump(real_dt_seconds);
    for (int i = 0; i < budget; ++i) consume_tick();
    return budget;
}

}  // namespace goc::core
