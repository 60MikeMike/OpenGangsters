// Police raid squad machine — (the Squad base,
// previously staged): the weekly raid trigger no longer resolves a raid
// abstractly at dispatch; it drafts a VISIBLE squad at the precinct
// (0x4F6ED0 counts: one leader + up to 7 more from the reserve pool; the
// lead is a tag-18 sergeant when one is idle — the retail notify-22 split's
// "kind 18 police raid unit"), the squad travels to the site as a unit
// (same-destination GoTo legs, no-distract — the meeting group-move shape),
// waits for stragglers on a Stand order (the mode-3 AtMeeting shape),
// EXECUTES the existing raid resolution at the target (world.cpp seam:
// occupant wanted-flags per 0x4F6ED0, premises teardown + 4-week front
// closure, arrest pairing per 0x585CB0, and the notify-22 telegram routed
// POLICE by the raiding unit's kind @0x4C9AF5), then returns/disbands
// through the pulled-officer shepherd.
//
// Object model (Squad base 0x68, ctor 0x5212C0):
// id (+0x20, Squad_AllocEntityId analog), tick-stagger phase byte (+0x24,
// the `(phase + (cityTick >> 1)) & 0xF == 0` pump cadence), member list A
// (en route), the escort legs standing in for list B (escorted prisoners
// ride their officers' ArrestEscort orders).
//
// Staging notes (documented deviations):
// - Live squads are PERSISTENT as of GOCS v20 (the retail city+0x2A8 CList
//   is serialized; the v0.13.85 transience staging is retired): the
//   registry — per squad roster/phase/stagger/target/station/watchdog —
//   rides the save beside the officers' order queues (already in the v13
//   order book), so a mid-raid load RESUMES the raid instead of the old
//   self-heal re-arm. Pre-v20 files keep the documented self-heal
//   semantics: travelling officers finish their walk legs, the weekly
//   upkeep re-rosters them (the auto-Stand orphan sweep below), and the
//   untriggered raid re-arms at the next weekly heat check.
// - The two escort exec bodies (0x583DC0/0x5844A0, skimmed-medium in
//) are stood in by the existing ArrestEscort executor — the
//   custody chain the suite already pins.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/orders/order_system.h"

namespace goc::core {

enum class RaidSquadPhase : std::uint8_t {
    Travel = 0,    // walking to the site (early arrivals Stand and wait)
    // Assembled: the Raid order's phase 3 (RAID-TICK; X6.1: the squad is
    // the FBI detail 0x4F6ED0 builds, so its tick is 0x584940). The world
    // seam starts it (notify 22 + sound 12), `ticks` ages as the +8 dwell
    // (CrimeTime[0x15]) and the site work (0x584940's tail, then 0x585CB0)
    // runs when it is out.
    Execute = 1,
    Return = 2,    // resolution done; officers walking home / escorting
};

struct RaidSquadMember {
    std::uint32_t index1 = 0;   // officer entity index + 1
    bool arrived = false;       // reached the site ring (Travel bookkeeping)
};

struct RaidSquad {
    std::uint32_t id = 0;           // +0x20 squad id (debug "Meeting ID" pool)
    std::uint8_t stagger = 0;       // +0x24 pump phase byte (id & 0xF)
    RaidSquadPhase phase = RaidSquadPhase::Travel;
    std::uint16_t target_col = 0, target_row = 0;    // raid site (master cell)
    std::uint16_t station_col = 0, station_row = 0;  // precinct anchor
    int target_gang = -1;           // premises owner at dispatch time
    std::vector<RaidSquadMember> members;   // [0] = leader
    int ticks = 0;                  // phase watchdog age (SCALED units)
    // / ledger2 row 5 police-car ride: the precinct fleet car the
    // squad rides as a unit (entity index + 1; 0 = walking — no car mustered,
    // the documented fallback). `riding` is set while the leader's ride
    // journey is live (members hidden in the occupant bank); it clears when
    // the world seam disembarks the squad at the destination. BOTH ride the
    // GOCS v20 squad-registry rider beside the base fields, so a mid-ride
    // load RESUMES the ride exactly (the leader's ride journey + the members'
    // aboard flags already round-trip in the v13 order/entity layers).
    std::uint32_t car_index1 = 0;
    bool riding = false;
    // ESCORT-CAPTIVE-FBI-LIST: the detail's +0xBC, the F.B.I. docket crime its raid
    // answers (0x4F6ED0 @0x4F719B stores its argument: the planner's state-4 racket crime
    // 0x4F5AE0 L205, or the laundering / fencing crime 0x4F6220 files @0x4F654D just before).
    // A crime serial; 0 = none. The escort order carries it into 0x580360's delivery. GOCS v102.
    std::uint32_t case_serial = 0;
};

class PoliceRaidSquads {
public:
    // The stagger clock restarts with the registry, so a scene
    // loaded second pumps its squads on the phase it would have had first.
    void clear() { squads_.clear(); next_id_ = 1; pump_tick_ = 0; }

    // Dispatch (the 0x5815C0 find-or-create + 0x4F6ED0 draft, staged): form
    // a squad of `pool` officers (already vetted by the caller: idle reserve
    // constables, leader-preferred order) against the premises at
    // (target_col,row). Returns the squad id (0 = no officers / already a
    // live squad on this cell — the caller falls back to the abstract
    // resolution).
    std::uint32_t dispatch(std::uint16_t target_col, std::uint16_t target_row,
                           std::uint16_t station_col, std::uint16_t station_row,
                           int target_gang,
                           const std::vector<std::size_t>& pool,
                           EntityStore& entities, OrderSystem& orders);

    // The phase pump (cadence: a squad steps when
    // `(stagger + (tick >> 1)) & 0xF == 0`; the watchdog ages every call in
    // scaled units — the SG4-02 lesson). Travel: arrival bookkeeping (GoTo
    // done -> Stand + arrived) and the assembled/watchdog promotion to
    // Execute. Return: disband when every live member is home, escorting,
    // or the watchdog expires. The EXECUTE step itself is the World's
    // (raid resolution + telegram + arrest pairing — world.cpp seam).
    void tick(EntityStore& entities, OrderSystem& orders,
              std::uint32_t ticks_per_week, int tick_scale = 1);

    // True when `entity_index` is a member of any live squad (the police
    // alert/arrest dispatchers must not hijack travelling squad members —
    // retail details are off the pool while +0x88 is set).
    bool is_member(std::size_t entity_index) const;

    // True when a live squad already owns this raid site (the weekly
    // re-trigger must neither double-dispatch nor fall back to the
    // abstract resolution while a squad is still en route).
    bool targeting(std::uint16_t col, std::uint16_t row) const {
        for (const RaidSquad& sq : squads_)
            if (sq.target_col == col && sq.target_row == row) return true;
        return false;
    }

    const std::vector<RaidSquad>& squads() const { return squads_; }
    std::vector<RaidSquad>& squads_mutable() { return squads_; }
    bool any_live() const { return !squads_.empty(); }

    // GOCS v20 serialization surface (the squad-registry rider): the id
    // fountain and the stagger-gate clock ride the save so a loaded
    // registry resumes on the exact pump phase (in-session and
    // fresh-process loads agree — the QA4- contract).
    std::uint32_t next_id() const { return next_id_; }
    std::uint64_t pump_tick() const { return pump_tick_; }
    void restore(std::vector<RaidSquad>&& squads, std::uint32_t next_id,
                 std::uint64_t pump_tick) {
        squads_ = std::move(squads);
        next_id_ = next_id > 0 ? next_id : 1;
        pump_tick_ = pump_tick;
    }

private:
    std::vector<RaidSquad> squads_;
    std::uint32_t next_id_ = 1;
    std::uint64_t pump_tick_ = 0;   // cityTick analog for the stagger gate
};

}  // namespace goc::core
