// PRE-WEEK PLANNING phase model — the planning/working alternation the
// original delimits with the week-complete latch (city+0x16E8) and the sim
// thread teardown/restart: at the week
// boundary the sim parks, the weekly rollover + the AI planners run in the
// halted window, the player books each member's week orders in the
// management book, and "Begin the Working Week" releases the booked plan
// (through the crew rendezvous meetings) and restarts the sim.
//
// The recode holds the player's booked orders in a per-gang WeekPlan while
// World::phase() == GamePhase::Planning; World::begin_working_week() commits
// the plan through the same muster path the AI weekly planner uses
// (meetings release the orders when the crew assembles — the original's
// person+0x88 book-queue release, flag 0x40).
//
// This header is the shared contract between the sim lane (world.cpp /
// save_state.cpp) and the UI lane (game/app.cpp planning screens).
#pragma once

#include <cstdint>
#include <vector>

#include "core/sim/meetings.h"   // CapturedOrder (unit binding + order)

namespace goc::core {

// city+0x16E8 week-complete latch, modeled as an explicit phase.
// Working  = real-time street phase (sim ticks run).
// Planning = the halted pre-week window (World::advance() runs nothing;
//            the held WeekPlans are editable; the weekly rollover already
//            ran, so the newspaper/report describe the completed week).
enum class GamePhase : std::uint8_t { Working = 0, Planning = 1 };

// One gang's held week plan: the booked orders awaiting the begin-week
// commit. Entries bind an order to the roster member it was planned for
// (CapturedOrder.unit_index1 = entity index + 1) — the same record the
// meeting machine captures/releases.
struct WeekPlan {
    std::vector<CapturedOrder> entries;

    bool empty() const { return entries.empty(); }
    void clear() { entries.clear(); }
    // Booked-order count for one roster member (unit order card badge).
    int count_for(std::uint32_t unit_index1) const {
        int n = 0;
        for (const CapturedOrder& c : entries)
            if (c.unit_index1 == unit_index1) ++n;
        return n;
    }
};

}  // namespace goc::core
