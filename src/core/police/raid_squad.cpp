// Police raid squad lifecycle see raid_squad.h
// for the machine contract and the staging notes.
#include "core/police/raid_squad.h"

#include <algorithm>

#include "core/sim/sim_log.h"

namespace goc::core {

namespace {

int cheb(int ac, int ar, int bc, int br) {
    return std::max(std::abs(ac - bc), std::abs(ar - br));
}

}  // namespace

std::uint32_t PoliceRaidSquads::dispatch(
    std::uint16_t target_col, std::uint16_t target_row,
    std::uint16_t station_col, std::uint16_t station_row, int target_gang,
    const std::vector<std::size_t>& pool, EntityStore& entities,
    OrderSystem& orders) {
    if (pool.empty()) return 0;
    for (const RaidSquad& sq : squads_)
        if (sq.target_col == target_col && sq.target_row == target_row)
            return 0;   // a live squad already owns this site
    RaidSquad sq;
    sq.id = next_id_++;
    sq.stagger = static_cast<std::uint8_t>(sq.id & 0xF);
    sq.phase = RaidSquadPhase::Travel;
    sq.target_col = target_col;
    sq.target_row = target_row;
    sq.station_col = station_col;
    sq.station_row = station_row;
    sq.target_gang = target_gang;
    // 0x4F6ED0 counts: the leader + up to 7 more (pool order is the
    // caller's leader-preferred order — deterministic, no RNG draw).
    const std::size_t n = std::min<std::size_t>(pool.size(), 8);
    const auto& all = entities.all();
    for (std::size_t k = 0; k < n; ++k) {
        const std::size_t i = pool[k];
        if (i >= all.size()) continue;
        RaidSquadMember m;
        m.index1 = static_cast<std::uint32_t>(i) + 1;
        sq.members.push_back(m);
        // The travel leg: a shared-destination GoTo (the meeting group-move
        // shape); no-distract keeps the reaction pass off the detail while
        // it marches (retail flag 0x80 no-sighting-interrupt analog).
        Order o;
        o.kind = OrderKind::GoTo;
        o.flags = kOrderAutoIssued | kOrderNoDistract;
        o.dest_col = target_col;
        o.dest_row = target_row;
        orders.clear(i);
        orders.assign(i, o);
    }
    if (sq.members.empty()) return 0;
    const std::uint32_t id = sq.id;
    const std::uint32_t lead1 = sq.members.front().index1;
    const Entity& lead = all[lead1 - 1];
    sim_log("police-raid: squad %u formed at station (%u,%u): %zu officers "
            "(lead tag-%u) -> premises (%u,%u) gang %d",
            id, station_col, station_row, sq.members.size(), lead.raw_tag,
            target_col, target_row, target_gang);
    squads_.push_back(std::move(sq));
    return id;
}

bool PoliceRaidSquads::is_member(std::size_t entity_index) const {
    const std::uint32_t idx1 = static_cast<std::uint32_t>(entity_index) + 1;
    for (const RaidSquad& sq : squads_)
        for (const RaidSquadMember& m : sq.members)
            if (m.index1 == idx1) return true;
    return false;
}

void PoliceRaidSquads::tick(EntityStore& entities, OrderSystem& orders,
                            std::uint32_t ticks_per_week, int tick_scale) {
    ++pump_tick_;
    if (squads_.empty()) return;
    // Phase watchdog budgets in SCALED units (SG4-02: ticks_per_week is a
    // scaled budget — a real-tick age wedges at 10X): HALF a week each to
    // assemble and to drift home. The squad walks (the retail detail rides
    // a police car spawned at the HQ, 0x4F73D0 — the recode's driving
    // system is gang-journey-shaped, so the drive leg is a documented
    // staging gap); a cross-map walk runs ~5-6k scaled units, so the old
    // quarter-week budget (6k) fired on far targets and degraded the raid
    // to the abstract shape. Half a week holds the weekly cadence: a squad
    // formed by one weekly pass resolves before the next.
    const int budget = static_cast<int>(std::max<std::uint32_t>(
        1u, ticks_per_week / 2));
    auto& all = entities.all_mutable();
    std::size_t out = 0;
    for (std::size_t s = 0; s < squads_.size(); ++s) {
        RaidSquad& sq = squads_[s];
        sq.ticks += tick_scale;
        // Pump cadence: step this squad once per 16 half-ticks,
        // staggered by its phase byte.
        const bool step =
            ((sq.stagger + (pump_tick_ >> 1)) & 0xF) == 0;
        bool drop = false;
        if (sq.riding) {
            // The squad is riding the police car: members are
            // hidden in the occupant bank and the leader drives. The world
            // seam (pump_police_raid_squads) polls the ride journey and
            // disembarks the squad — clearing `riding` — when it completes,
            // aborts, or the phase watchdog expires; until then the travel/
            // return bookkeeping below is suspended so hidden, order-less
            // members are not mistaken for "arrived". Ticks still age (read
            // by the world seam's watchdog).
            if (out != s) squads_[out] = std::move(squads_[s]);
            ++out;
            continue;
        }
        if (step && sq.phase == RaidSquadPhase::Travel) {
            std::size_t live = 0, arrived = 0;
            for (RaidSquadMember& m : sq.members) {
                if (m.index1 == 0 || m.index1 > all.size()) continue;
                Entity& e = all[m.index1 - 1];
                if (!e.alive) continue;
                ++live;
                if (m.arrived) { ++arrived; continue; }
                const OrderQueue* q = orders.queue(m.index1 - 1);
                const bool leg_done = !q || !q->has_current();
                const bool close = cheb(e.fine_col, e.fine_row,
                                        sq.target_col, sq.target_row) <= 2;
                if (leg_done || close) {
                    m.arrived = true;
                    ++arrived;
                    // Early arrivals hold at the door (the mode-3 Stand
                    // shape) so the weekly formers/upkeep leave them be.
                    Order hold;
                    hold.kind = OrderKind::Stand;
                    hold.flags = kOrderAutoIssued;
                    orders.clear(m.index1 - 1);
                    orders.assign(m.index1 - 1, hold);
                }
            }
            if (live == 0) {
                sim_log("police-raid: squad %u wiped out en route, disbands",
                        sq.id);
                drop = true;
            } else if (arrived == live) {
                sim_log("police-raid: squad %u assembled at (%u,%u) "
                        "(%zu officers)",
                        sq.id, sq.target_col, sq.target_row, live);
                sq.phase = RaidSquadPhase::Execute;
                sq.ticks = 0;
            } else if (sq.ticks > budget) {
                sim_log("police-raid: squad %u travel watchdog fired "
                        "(%zu/%zu arrived) — executing with who is there",
                        sq.id, arrived, live);
                sq.phase = RaidSquadPhase::Execute;
                sq.ticks = 0;
            }
        } else if (step && sq.phase == RaidSquadPhase::Return) {
            // A member is RELEASED once he is back at the precinct ring,
            // idle (his walk-home/escort leg finished — the pulled-officer
            // shepherd owns the re-roster from there), or still walking an
            // escort (the ArrestEscort banks the captive at his own
            // anchor). Only members mid-walk-home hold the squad open.
            std::size_t live = 0, settled = 0;
            for (const RaidSquadMember& m : sq.members) {
                if (m.index1 == 0 || m.index1 > all.size()) continue;
                const Entity& e = all[m.index1 - 1];
                if (!e.alive) continue;
                ++live;
                const OrderQueue* q = orders.queue(m.index1 - 1);
                const bool idle = !q || !q->has_current();
                const bool escorting =
                    !idle && q->current()->kind == OrderKind::ArrestEscort;
                const bool home = cheb(e.fine_col, e.fine_row, sq.station_col,
                                       sq.station_row) <= 2;
                if (idle || escorting || home) ++settled;
            }
            if (live == 0 || settled == live || sq.ticks > budget) {
                sim_log("police-raid: squad %u disbands (%zu officers home "
                        "or released)",
                        sq.id, settled);
                drop = true;
            }
        }
        if (!drop) {
            // No move onto itself. It leaves the member vector
            // in an unspecified state by the standard (libstdc++ empties it,
            // MSVC's keeps it), and it ran whenever no earlier squad dropped.
            if (out != s) squads_[out] = std::move(squads_[s]);
            ++out;
        }
    }
    squads_.resize(out);
}

}  // namespace goc::core
