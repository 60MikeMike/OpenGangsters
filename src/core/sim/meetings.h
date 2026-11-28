// Week-order meeting/rendezvous system (deep-RE
// §1.2): every week each crew walks to a rendezvous point, the check-in
// machine transfers the roster (hood -> lieutenant PROMOTION when no leader
// came, lieutenant -> hood DEMOTION when a second leader arrives, crew
// hand-over to an arriving boss), the booked week orders are released to
// the assembled crew, and completed week orders BANK the carried take —
// minus the member's own cut only when he is disgruntled AND underpaid
// (Person_WeekOrderComplete 0x4C3AA0).
//
// Staging notes (the recode's flat entity/order model):
// - The original keys crews on the person +0x68 squad pointer and the two
//   book queues (+0x88/+0x140); the recode keys crews on the
//   crew_leader_index1 backref (the +0xC0 team; the check-ins write the +0xBC
//   head, head_index1, ROSTER-LINKS) and captures the weekly AI's planned orders
//   into the meeting instead of the gangster-book commit path (which the
//   recode does not model yet — SWARM GAP LEDGER item 1).
// - Meetings round-trip through GOCS v13 saves (a mid-muster save resumes
//   with its captured week orders); pre-v13 files still reload with the
//   meeting list reset and re-form at the next weekly pass.
// - A watchdog force-finishes meetings whose members cannot path to the
//   anchor (the original relies on arrival/death only; the recode's
//   parking/pathing edge cases need the fallback).
// - A lost host: every check-in drops a host who is dead or in
//   custody and seats the arrival by the no-host arms (0x5226D0
//   @0x5227F9). Retail seats its host at check-in; the recode names him at
//   creation, so a host lost while still en route is succeeded at the
//   list-A purge by the earliest arrival, as retail's first check-in would
//   have seated him.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/move/movement.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/gang.h"
#include "core/sim/sim_log.h"

namespace goc::core {

// Person week-order mode (person +0x150 bits 2-3).
enum : std::uint8_t {
    kModeNormal = 0,
    kModeInWeekOrder = 1,
    kModeGoingToMeeting = 2,
    kModeAtMeeting = 3,
};

// A captured week order awaiting release (the meeting +0x6C queue): the
// planned order plus the unit it was planned for (release re-targets to
// the host when the unit never arrived — the crew hand-over of jobs).
struct CapturedOrder {
    std::uint32_t unit_index1 = 0;
    Order order;
};

struct Meeting {
    std::uint32_t id = 0;               // +0x20 (debug "Meeting ID")
    int gang = -1;
    std::uint16_t anchor_col = 0, anchor_row = 0;   // +0x04 rendezvous
    std::uint32_t host_index1 = 0;      // +0x68 host person
    std::vector<std::uint32_t> en_route;   // CList A: members on the way
    std::vector<std::uint32_t> arrived;    // checked-in crew
    std::vector<CapturedOrder> captured;   // +0x6C captured week orders
    std::uint8_t max_crew = 0;          // +0x8C max crew requirement
    bool done = false;                  // +0x1C done flag
    int ticks = 0;                      // watchdog age
};

class MeetingSystem {
public:
    void clear() {
        meetings_.clear();
        next_id_ = 1;
        promotions = demotions = handovers = releases = 0;
        banked = 0;
    }

    // Meeting_CreateForGroups 0x4DC340 (staged): form a meeting for a crew.
    // `host_index1` 0 = leaderless crew (the first arriving hood promotes).
    // Members get mode GoingToMeeting + a GoTo to the (perturbed) anchor.
    std::uint32_t create(int gang, std::uint32_t host_index1,
                         const std::vector<std::uint32_t>& members_index1,
                         std::vector<CapturedOrder> captured,
                         EntityStore& entities, OrderSystem& orders,
                         MovementSystem& movement, IRng& rng);

    // Per-person-update pump (Meeting_Update 0x522EA0 + the 0x4C3DD0 mode
    // machine, staggered 1/16 by id; the World calls it on its heavy tick
    // only, MEETING-CADENCE): check-ins with the roster-transfer rules,
    // crew-size order pruning, finish (release orders), and the mode-1
    // week-order completion banking (0x4C3AA0). `tick_scale` ages the
    // meeting watchdog in SCALED units (SG4-02): ticks_per_week is a
    // scaled budget, so a real-tick age let a stuck muster pin its crew
    // for 2.5 WEEKS at 10X (quarter-week watchdog x the 10x multiplier)
    // while the whole week's captured orders sat unreleased.
    void tick(EntityStore& entities, OrderSystem& orders,
              MovementSystem& movement, std::vector<GangDef>& gangs,
              const CityGrid* grid, std::uint32_t ticks_per_week,
              int tick_scale = 1);

    // Telemetry sink (crew-prune drops); optional.
    void set_telemetry(SimTelemetry* t) { telemetry_ = t; }
    // CLASS30-READERS: each gang's command object (entity index + 1), retail's
    // class 30, which 0x5226D0's class switches send to their exits.
    void set_gang_commands(const std::array<std::uint32_t, 4>& c) { commands_ = c; }
    // U7: the Crime.xtx table the crew prune reads (0x522EA0 L86-L101 tests
    // the order kind's authored manpower, game+0x16F8 + 32 * kind + 4).
    void set_crime_table(const data::CrimeTable* t) { crimes_ = t; }

    const std::vector<Meeting>& meetings() const { return meetings_; }
    bool any_live() const { return !meetings_.empty(); }

    // Weekly telemetry (tests + the report line).
    int promotions = 0;   // hood -> lieutenant (29 -> 28)
    int demotions = 0;    // lieutenant -> hood (28 -> 29)
    int handovers = 0;    // crew members transferred to a new leader
    int releases = 0;     // captured orders released
    long long banked = 0; // week-order income banked (after the cut)
    // Test/debug hook: one 0x4C3AA0 banking against grid.
    void debug_bank_till(Entity& e, std::uint32_t index1,
                         std::vector<GangDef>& gangs, const CityGrid* grid) {
        grid_scratch_ = grid;
        bank_till(e, index1, gangs);
    }

private:
    // GOCS v13 serialization entry points (core/sim/save_state.cpp): live
    // meetings (en-route/arrived rosters + captured week orders) round-trip
    // so a mid-muster save resumes instead of losing the captured book.
    // (The pre-v13 "meetings are transient" note above is now historical —
    // v13 files carry them; older files still reload with the meeting reset.)
    friend bool save_world_state(const class World&, const std::string&,
                                 const std::string&, const struct SaveView*);
    friend bool load_world_state(class World&, const std::string&,
                                 const std::string&, struct SaveView*);
    void check_in(Meeting& m, std::uint32_t person_index1,
                  EntityStore& entities, OrderSystem& orders,
                  MovementSystem& movement);
    void finish(Meeting& m, EntityStore& entities, OrderSystem& orders);
    // Person_WeekOrderComplete 0x4C3AA0 banking: the member keeps
    // a cut (resistance * till >> 8 into his +0x13C box) only when HE is
    // disgruntled (hostility - fear > 64) AND underpaid; till - +0x13C
    // lands in the weekly income lane + the treasury.
    void bank_till(Entity& e, std::uint32_t index1, std::vector<GangDef>& gangs);

    std::vector<Meeting> meetings_;
    std::uint32_t next_id_ = 1;
    std::vector<GangDef>* gangs_scratch_ = nullptr;   // finish() banking ctx
    const CityGrid* grid_scratch_ = nullptr;
    SimTelemetry* telemetry_ = nullptr;               // Event counters
    std::array<std::uint32_t, 4> commands_{};   // set_gang_commands (a copy: a moved World keeps it)
    const data::CrimeTable* crimes_ = nullptr;        // U7: the prune's manpower column
};

}  // namespace goc::core
