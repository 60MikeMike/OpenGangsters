#include "core/sim/meetings.h"

#include <algorithm>

#include "core/entity/person_class.h"   // CLASS30-READERS

namespace goc::core {
namespace {

// CLASS30-READERS (inference, no summons anchor): 0x5226D0 sends the command
// object (class 30, the recode's raw_tag-31 boss) to its exits in both arms
// (@0x522D23-@0x522D34, @0x522839-@0x52284A), so he is never checked in and is
// not summoned.
bool is_field_unit(const Entity& e, std::uint32_t idx1, const GangCommands* commands) {
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    if (e.raw_tag == 26 || e.raw_tag == 27) return false;   // The +0x488 / +0x48C slots
    if (is_gang_command(e, idx1, commands)) return false;
    return e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31 ||
           e.source_section == 0xFF;
}

// The recode's reading of retail's removal test (+0x24 & 0x38000000 != 0),
// as the list-A purge in tick() has it: dead, or taken into custody.
bool gone(const Entity& e) { return !e.alive || e.custody; }

// 0x5226D0's no-host arms (@0x522D1E): an arriving lieutenant or boss hosts;
// a hood is promoted first (the lone-hood arm: a booked week order on a
// leaderless crew turns the first hood into a lieutenant).
// 0x5226D0 L195-L218 builds a 0x160 object (0x4C3760) copied by
// 0x4D9C20: class byte := 28 (type_index), +0xBC := 0, wage and demand copied, no
// re-quote; so the seat's figure keeps base 50.
// ROSTER-LINKS: 0x4D9C20's base copy 0x6F8A70 takes +0xC0 (and +0xBC) from the
// hood before the +0xBC store, so the new head keeps his team (crew_leader_index1).
void seat_host(Meeting& m, std::uint32_t idx1, Entity& p, int& promotions) {
    if (p.raw_tag != 28 && p.raw_tag != 31) {
        p.raw_tag = 28;
        p.type_index = 28;
        p.head_index1 = 0;
        ++promotions;
    }
    m.host_index1 = idx1;
}

}  // namespace

std::uint32_t MeetingSystem::create(int gang, std::uint32_t host_index1,
                                    const std::vector<std::uint32_t>& members,
                                    std::vector<CapturedOrder> captured,
                                    EntityStore& entities, OrderSystem& orders,
                                    MovementSystem& movement, IRng& rng) {
    auto& all = entities.all_mutable();
    Meeting m;
    m.id = next_id_++;
    m.gang = gang;
    // Anchor at the host (or the first member) — the crew's Monday spot.
    std::uint32_t anchor_src = host_index1;
    if (anchor_src == 0 || anchor_src > all.size())
        anchor_src = members.empty() ? 0 : members.front();
    if (anchor_src == 0 || anchor_src > all.size()) return 0;
    m.anchor_col = all[anchor_src - 1].fine_col;
    m.anchor_row = all[anchor_src - 1].fine_row;
    // 0x60BAB0 staging: nudge the anchor onto a walkable cell — and
    // specifically one CLEAR OF THE ROADWAY (SG5-01 adjudication): retail
    // crews "cluster on a sidewalk spot Monday morning" (the rendezvous
    // perturbation re-rolls until walkable, and the visible
    // result is a pavement huddle). Retail could seat a muster anywhere
    // because its cars never brake for big-family persons; the recode's
    // car-side hold turns an on-carriageway muster into a lane wall — the
    // round-5 8% journey-abort cluster at HQ-approach kerbs. Two-pass:
    // prefer a stand-clear cell (ring 0..4), fall back to any walkable
    // cell (the old rule) only when the neighbourhood has none.
    {
        std::uint16_t best_col = m.anchor_col, best_row = m.anchor_row;
        bool found = movement.stand_clear_of_traffic(m.anchor_col,
                                                     m.anchor_row);
        for (int r = 1; r <= 4 && !found; ++r) {
            for (int dy = -r; dy <= r && !found; ++dy)
                for (int dx = -r; dx <= r && !found; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (movement.stand_clear_of_traffic(m.anchor_col + dx,
                                                        m.anchor_row + dy)) {
                        best_col =
                            static_cast<std::uint16_t>(m.anchor_col + dx);
                        best_row =
                            static_cast<std::uint16_t>(m.anchor_row + dy);
                        found = true;
                    }
                }
        }
        if (!found && !movement.walkable(m.anchor_col, m.anchor_row)) {
            for (int r = 1; r <= 4 && !found; ++r) {
                for (int dy = -r; dy <= r && !found; ++dy)
                    for (int dx = -r; dx <= r && !found; ++dx) {
                        if (std::max(std::abs(dx), std::abs(dy)) != r)
                            continue;
                        if (movement.walkable(m.anchor_col + dx,
                                              m.anchor_row + dy)) {
                            best_col = static_cast<std::uint16_t>(
                                m.anchor_col + dx);
                            best_row = static_cast<std::uint16_t>(
                                m.anchor_row + dy);
                            found = true;
                        }
                    }
            }
        }
        if (found) {
            m.anchor_col = best_col;
            m.anchor_row = best_row;
        }
    }
    m.captured = std::move(captured);
    for (const CapturedOrder& c : m.captured)
        if (c.order.crew > m.max_crew) m.max_crew = c.order.crew;

    // Members (host included when set) walk to the perturbed anchor with
    // mode GoingToMeeting; their queues are cleared for the week muster
    // (the original clears the leader's book + current order).
    auto summon = [&](std::uint32_t idx1) {
        if (idx1 == 0 || idx1 > all.size()) return;
        Entity& e = all[idx1 - 1];
        if (!is_field_unit(e, idx1, &commands_)) return;
        if (std::find(m.en_route.begin(), m.en_route.end(), idx1) !=
            m.en_route.end())
            return;
        e.week_order_mode = kModeGoingToMeeting;
        m.en_route.push_back(idx1);
        orders.clear(idx1 - 1);
        Order go;
        go.kind = OrderKind::GoTo;
        go.flags = kOrderAutoIssued | kOrderNoDistract;
        // Small per-member scatter so the crew clusters, not stacks — the
        // scatter target must also stand clear of the roadway (SG5-01): a
        // ±1 jitter off a pavement anchor otherwise seats a slice of every
        // 80-man muster ON the adjacent lane cells for the whole
        // quarter-week rendezvous window.
        const int jx = static_cast<int>(rng.next_u32() % 3) - 1;
        const int jy = static_cast<int>(rng.next_u32() % 3) - 1;
        const bool jok = movement.stand_clear_of_traffic(m.anchor_col + jx,
                                                         m.anchor_row + jy);
        go.dest_col = static_cast<std::uint16_t>(jok ? m.anchor_col + jx
                                                     : m.anchor_col);
        go.dest_row = static_cast<std::uint16_t>(jok ? m.anchor_row + jy
                                                     : m.anchor_row);
        orders.assign(idx1 - 1, go);
    };
    if (host_index1 != 0) summon(host_index1);
    for (std::uint32_t idx1 : members) summon(idx1);
    if (m.en_route.empty()) return 0;
    // The meeting is OWNED by its crew leader from creation (+0x68 host —
    // Meeting_CreateForGroups runs on the lieutenant and AddMembers him
    // first); check-in only takes over hosting for leaderless crews (the
    // 0x5226D0 lone-hood promotion arm) or a boss walk-in.
    if (host_index1 != 0 &&
        std::find(m.en_route.begin(), m.en_route.end(), host_index1) !=
            m.en_route.end())
        m.host_index1 = host_index1;
    meetings_.push_back(std::move(m));
    return meetings_.back().id;
}

// Meeting_CheckIn 0x5226D0 — the roster-transfer machine.
void MeetingSystem::check_in(Meeting& m, std::uint32_t idx1,
                             EntityStore& entities, OrderSystem& orders,
                             MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (idx1 == 0 || idx1 > all.size()) return;
    Entity& p = all[idx1 - 1];
    // CLASS30-READERS: retail's class byte. The command (class 30) leaves list A
    // and takes neither arm's case: no host @0x522D23-@0x522D34 (1Ch hosts, 1Dh is
    // promoted, 1Fh hosts, else 0x522850), a host @0x522839-@0x52284A (1Ch, 1Dh, 1Fh,
    // else out). A lieutenant the recode keeps as raw_tag 28 is class 31 on his
    // type_index (person_class), and takes the 1Fh arm.
    const int cls = person_class(p, idx1, &commands_);
    if (cls == kClassCommand) return;
    p.week_order_mode = kModeAtMeeting;
    orders.clear(idx1 - 1);   // stand and wait (order type 4)
    // An arrival standing ON the carriageway steps to the nearest clear
    // spot before settling in for the wait (SG5-01): check-in fires within
    // cheb 1 of the anchor, so a member whose walk ended on the lane cell
    // beside a kerb anchor otherwise stands mid-road for the rendezvous
    // window (up to a quarter week) — the crowd wall the round-5 soak
    // caught. Same ring-step idiom as the pocket exits (sub 48,48 centre).
    if (!movement.stand_clear_of_traffic(p.fine_col, p.fine_row)) {
        bool moved = false;
        for (int r = 1; r <= 2 && !moved; ++r)
            for (int dy = -r; dy <= r && !moved; ++dy)
                for (int dx = -r; dx <= r && !moved; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (movement.stand_clear_of_traffic(p.fine_col + dx,
                                                        p.fine_row + dy)) {
                        p.fine_col =
                            static_cast<std::uint16_t>(p.fine_col + dx);
                        p.fine_row =
                            static_cast<std::uint16_t>(p.fine_row + dy);
                        p.sub_x = 48;
                        p.sub_y = 48;
                        moved = true;
                    }
                }
    }

    // A host index past the entity list (a save can hand one in;
    // the load-side check is save_state's) reads as no host. The host was
    // indexed below with no bounds test.
    if (m.host_index1 > all.size()) m.host_index1 = 0;
    // C8 (0x5226D0 @0x5227F9..0x52281B): every check-in first reads the
    // host's life state (+0x24 & 0x38000000) and zeroes +0x68 when he is no
    // longer alive; the arrival then takes the no-host arms. The host was
    // kept whatever became of him: arrivals joined a corpse, a second
    // lieutenant was demoted under one.
    if (m.host_index1 != 0 && gone(all[m.host_index1 - 1])) m.host_index1 = 0;

    if (m.host_index1 == 0) {
        seat_host(m, idx1, p, promotions);   // first leader hosts / promotion
        m.arrived.push_back(idx1);
        return;
    }
    if (idx1 == m.host_index1) { m.arrived.push_back(idx1); return; }

    Entity& host = all[m.host_index1 - 1];
    // ROSTER-LINKS: every link 0x5226D0 writes is +0xBC, the crew head
    // (head_index1: @0x522A11 / @0x522A7A / @0x522B07 / @0x522B84 / @0x522C46); it only
    // reads +0xC0 (@0x5228B9, @0x522C4C), and 0x6F8B60's copy into a hood keeps +0xC0, so
    // no man's team (crew_leader_index1) changes at a check-in.
    if (cls == 31) {
        // Lieutenant takeover (0x522B12): the host's team takes the arrival as
        // leader (+0xBC), and the host himself, whatever his class, is rebuilt as a
        // 0xCC hood (0x6F8B60 copy, +0xBC = the arrival) and his old object freed.
        // CLASS30-READERS: this arm belonged to the recode's raw_tag-31 boss; retail's
        // class 31 is the lieutenant record (the recode's raw 28 / type 31).
        for (std::uint32_t a1 : m.arrived) {
            if (a1 == 0 || a1 > all.size()) continue;
            all[a1 - 1].head_index1 = idx1;
            ++handovers;
        }
        host.raw_tag = 29;
        host.type_index = 29;   // A hood's class byte
        host.head_index1 = idx1;
        ++demotions;
        m.host_index1 = idx1;
        m.arrived.push_back(idx1);
        return;
    }
    if (cls == 28) {
        // DEMOTION: a second lieutenant at the meeting becomes a hood; his
        // crew transfers to the host. ROSTER-LINKS: his +0x114 men (the persons whose
        // +0xBC names him, head_index1) take +0xBC = the host (0x5226D0 case 28's walk).
        p.raw_tag = 29;
        p.type_index = 29;   // A hood's class byte
        p.head_index1 = m.host_index1;
        ++demotions;
        for (Entity& e : all) {
            if (e.kind != EntityKind::Person) continue;
            if (e.head_index1 == idx1) {
                e.head_index1 = m.host_index1;
                ++handovers;
            }
        }
        m.arrived.push_back(idx1);
        return;
    }
    // Hood joins the host's crew (0x5226D0 case 29: +0xBC := the host).
    p.head_index1 = m.host_index1;
    m.arrived.push_back(idx1);
}

// Person_WeekOrderComplete 0x4C3AA0 banking (@0x4C3C4A..0x4C3D29; review
//  had dropped both gates and read the cell's
// attitudes). ecx is the PERSON throughout:
//   d = (u8)hostility(g) - (u8)fear(g)   // his own bytes: 0x5A2AB0
//                                        // this[24+g], 0x5A42B0 this[28+g]
//   if (d <= 64)                     +0x13C = 0;              // content
//   else if (wage +0x7E < demand +0x9A)  // signed words, @0x4C3C95
//       { cut = (u8)0x5A4400(g) * till >> 8; +0x13C = max(cut, 0); }
//   // else — disgruntled but PAID: the jge @0x4C3C99 skips the store and
//   // +0x13C keeps whatever the box holds (the week's 0x48E140 skim).
//   home-type lane (2 -> +0x4F4, 3/9 -> +0x4F0) += till - +0x13C;
//   treasury +0x514 += till - +0x13C;  till(+0x134) = 0.
// The person keeps +0x13C (the pocketed skim — Entity::skim_kept, the
// same week-scoped box the remit zeroes and writes).
// Remainder (04C/004C3AA0.txt L33-99):
//   c = cell(home +0x3E/+0x3F); t = c.GetType()
//   if t in {2,3,9} and c.runner (vt+0xA8) != this: no banking, till kept
//   d = h - f (the person's own +0x18[g] / +0x1C[g] pair) ...
//   type 2 -> the illegal lane +0x4F4, 3/9 -> the legal lane +0x4F0, other
//   types bank the cash with no lane.
// Recode reductions (documented): the home re-anchor (pos := home, the
// off-map hop) is left to the movement system (positions are its state);
// the runner test reads the master cell's runner_entity binding (the
// census equates vt+0xA8 with the s12 OptId #1 occupier
// medium); a person with no home set banks with no gate and no lane, as
// retail's home (0, 0) would. Hires are not such people: 0x6D8D10 gives them
// the gang's HQ office, a type-2 home they don't run, so they keep the till.
void MeetingSystem::bank_till(Entity& e, std::uint32_t index1,
                              std::vector<GangDef>& gangs) {
    // No empty-till early-out: retail runs the gate (and its +0x13C store)
    // on every completion, whatever the till holds.
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= gangs.size()) return;
    GangDef& gd = gangs[static_cast<std::size_t>(e.gang)];
    int home_type = -1;
    if (grid_scratch_ && e.has_home) {
        const Cell* c = grid_scratch_->at(e.home_col, e.home_row);
        if (c) {
            home_type = c->type;
            if (home_type == 2 || home_type == 3 || home_type == 9) {
                const Cell* m = c;
                if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
                    m = grid_scratch_->at(c->master_col, c->master_row);
                if (!m || m->runner_entity != index1)
                    return;   // a premises he does not run: till kept
            }
        }
    }
    const int g = e.gang;
    const int disgruntle =
        g < 4 ? static_cast<int>(e.attitude_hostility[static_cast<std::size_t>(g)]) -
                    static_cast<int>(e.attitude_fear[static_cast<std::size_t>(g)])
              : 0;
    if (disgruntle <= 64) {
        e.skim_kept = 0;
    } else if (e.underpaid()) {   // +0x7E < +0x9A
        const auto resistance =   // 0x5A4400 (h - f + 256) >> 1, as u8
            static_cast<std::uint8_t>((disgruntle + 256) >> 1);
        const std::int64_t cut =
            (static_cast<std::int64_t>(e.till) * resistance) >> 8;
        e.skim_kept = cut < 0 ? 0 : static_cast<std::int32_t>(cut);
    }
    const std::int64_t take =
        static_cast<std::int64_t>(e.till) - e.skim_kept;
    if (home_type == 2) gd.ledger.illegal_income += take;          // +0x4F4
    else if (home_type == 3 || home_type == 9) gd.ledger.legal_income += take;
    gd.cash += take;                                               // +0x514
    banked += take;
    e.till = 0;
}

void MeetingSystem::finish(Meeting& m, EntityStore& entities,
                           OrderSystem& orders) {
    auto& all = entities.all_mutable();
    // Crew-size prune (Meeting_Update step 2). Capacity per the 0x522EA0
    // contract = list A (members still en route) + the checked-in crew —
    // the original counts the WHOLE expected group, not just arrivals, so
    // slow walkers (watchdog finishes) don't shrink the crew on paper;
    // their jobs hand over to the host on release anyway. Orders whose
    // crew requirement exceeds that capacity are cancelled and the gang's
    // failure mask learns the kind (recruiting consumes it) — the muster
    // pre-drafts crews (world.cpp), so this fires only for deaths/edges.
    int capacity = static_cast<int>(m.arrived.size());
    for (std::uint32_t idx1 : m.en_route) {
        if (idx1 == 0 || idx1 > all.size()) continue;
        const Entity& e = all[idx1 - 1];
        if (e.alive && !e.custody) ++capacity;
    }
    // U7 (the ORD follow-up): 0x522EA0 L86-L101 walks the queue only when the
    // group holds fewer men than its cached most demanding kind (this[35]) and
    // drops an order whose kind's AUTHORED manpower (Crime.xtx +4, game dword
    // 1471 + 8 * kind) passes the men; a kept order's crew byte is not read
    // there. The team's schedule rebuild 0x494D50 L440-L444 then cuts a kept
    // order whose crew +17 passes the men to the men (one whose authored
    // manpower passes them is skipped). The recode tested the order's own crew,
    // so a human card booked over the men there (its spinner caps at the team
    // + 1) was dropped though its kind needs fewer. CHOICE: the cut
    // sits here, at the release (the recode has no per-team schedule rebuild);
    // without Crime.xtx (fixtures) the crew stands in for the column.
    const auto authored = [&](const CapturedOrder& c) {
        const auto row = static_cast<std::size_t>(c.order.kind);
        if (crimes_ && row < crimes_->size() && (*crimes_)[row].manpower > 0)
            return (*crimes_)[row].manpower;
        return static_cast<int>(c.order.crew);
    };
    std::vector<CapturedOrder> kept;
    kept.reserve(m.captured.size());
    for (CapturedOrder& c : m.captured) {
        if (authored(c) > capacity) {
            if (gangs_scratch_ && m.gang >= 0 &&
                static_cast<std::size_t>(m.gang) < gangs_scratch_->size() &&
                static_cast<int>(c.order.kind) < 32)
                (*gangs_scratch_)[static_cast<std::size_t>(m.gang)]
                    .failed_kinds |= 1u << static_cast<int>(c.order.kind);
            if (telemetry_) ++telemetry_->wk_crew_drops;
            sim_log("muster prune: gang %d '%s' manpower %d > capacity %d "
                    "(order cancelled, failure mask set)",
                    m.gang, order_name(c.order.kind), authored(c), capacity);
            continue;
        }
        if (static_cast<int>(c.order.crew) > capacity)   // 0x494D50 L444
            c.order.crew = static_cast<std::uint8_t>(capacity);
        kept.push_back(std::move(c));
    }
    // Release: each captured order goes to its planned unit when it
    // attended, else to the host (jobs hand over with the crew). A
    // hostless watchdog finish (leaderless crew still walking) releases
    // to the planned unit directly. An order whose taker is off
    // the map by now goes with him, as in retail (0x522EA0 splices the
    // captured queues into the host's book whatever his state, and into
    // nobody's when there is no host); a host lost before the finish has
    // been replaced by then (check_in, the list-A purge in tick()).
    std::vector<std::pair<std::uint32_t, int>> crews;   // unit1, max crew
    const bool ai_meeting = gangs_scratch_ && m.gang >= 0 &&
                            static_cast<std::size_t>(m.gang) < gangs_scratch_->size() &&
                            !(*gangs_scratch_)[static_cast<std::size_t>(m.gang)].human;
    for (CapturedOrder& c : kept) {
        std::uint32_t unit1 = c.unit_index1;
        const bool attended =
            std::find(m.arrived.begin(), m.arrived.end(), unit1) !=
            m.arrived.end();
        if (!attended && m.host_index1 != 0) unit1 = m.host_index1;
        if (unit1 == 0 || unit1 > all.size()) continue;
        if (!all[unit1 - 1].on_map()) continue;
        orders.assign(unit1 - 1, c.order);
        ++releases;
        // S34b / C17.2 (step 3): an AI week's schedule commit 0x48FF60 -> 0x496310 ->
        // 0x495C00 picks each row's head (class 31 over 28 over 29); a class-29 hood is copied
        // into a new 0x160 class-28 record (0x4D9C20 @0x495D47, wage and demand copied, no
        // re-quote) whose +0xC0 is the team, and the row's orders are handed to him (0x4C8BB0
        // @0x496A44). C17 counter 5: 22 of 23 kept Collects went to such a head, 1 to the
        // team's own class-31 record; counters 0-5 ran 87 class 28, 14 class 31, 0 hoods. The
        // recode's team is the host; his own orders stay his. Reductions: the record stays (no
        // new id), and the promotion sits at the release, after the check-ins (whose
        // second-leader arm would demote a rank-28 arrival).
        // ROSTER-LINKS: 0x4D9C20 copies +0xC0 (his team, crew_leader_index1, the
        // muster's draft) through 0x6F8A70 and stores +0xBC := 0.
        if (ai_meeting && unit1 != m.host_index1) {
            Entity& r = all[unit1 - 1];
            if (r.raw_tag == 29) {
                r.raw_tag = 28;
                r.type_index = 28;
                r.head_index1 = 0;
            }
        }
        auto it = std::find_if(crews.begin(), crews.end(),
                               [&](const auto& p) { return p.first == unit1; });
        if (it == crews.end())
            crews.emplace_back(unit1, static_cast<int>(c.order.crew));
        else if (static_cast<int>(c.order.crew) > it->second)
            it->second = static_cast<int>(c.order.crew);
    }
    // Squad assembly (0x48FF60): a unit given a
    // crew-n order takes n-1 squad members from the assembled crew — the
    // attendees left without a released order of their own (the retail
    // pool +0x1A0 minus the picked missions), each unlinked from the pool
    // once picked. The 0x49B540 score pick ((m+0x80 + Σ masked skills +
    // noise)/(1+n) >= 32) reads the per-tier skill-mask rows gang+0xF4[tier],
    // whose writer is not located: the recode takes the pool in arrival
    // order (documented reduction). A short pool leaves the squad short
    // (a failed pick jumps out @0x4909F7, nothing aborts). The boss (tag 31)
    // never joins a squad.
    for (const auto& [unit1, crew] : crews) {
        if (crew <= 1) continue;
        std::vector<std::uint32_t> picks;
        for (std::uint32_t a1 : m.arrived) {
            if (static_cast<int>(picks.size()) >= crew - 1) break;
            if (a1 == 0 || a1 > all.size() || a1 == unit1) continue;
            if (std::find_if(crews.begin(), crews.end(), [&](const auto& p) {
                    return p.first == a1;
                }) != crews.end())
                continue;
            const Entity& p = all[a1 - 1];
            if (!p.on_map() || p.raw_tag == 31 || p.squad_leader1 != 0 ||
                !p.squad.empty())
                continue;
            const OrderQueue* q = orders.queue(a1 - 1);
            if (q && q->has_current()) continue;
            picks.push_back(a1);
        }
        if (!picks.empty()) orders.form_squad(unit1 - 1, picks, entities);
    }
    // Attendees leave in week-order mode; the completion sweep banks their
    // take when the released orders finish.
    for (std::uint32_t a1 : m.arrived) {
        if (a1 == 0 || a1 > all.size()) continue;
        all[a1 - 1].week_order_mode = kModeInWeekOrder;
    }
    m.done = true;
}

void MeetingSystem::tick(EntityStore& entities, OrderSystem& orders,
                         MovementSystem& movement,
                         std::vector<GangDef>& gangs, const CityGrid* grid,
                         std::uint32_t ticks_per_week, int tick_scale) {
    gangs_scratch_ = &gangs;
    grid_scratch_ = grid;
    auto& all = entities.all_mutable();

    // Week-order completion sweep (0x4C3AA0): a unit in mode 1 whose queue
    // emptied banks the carried take and returns to Normal.
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person) continue;
        if (e.week_order_mode != kModeInWeekOrder) continue;
        if (!e.alive || e.custody) {
            e.week_order_mode = kModeNormal;
            continue;
        }
        const std::uint32_t idx =
            static_cast<std::uint32_t>(&e - all.data());
        const OrderQueue* q = orders.queue(idx);
        if (q && q->has_current()) continue;   // still working the week
        e.week_order_mode = kModeNormal;
        bank_till(e, idx + 1, gangs);
    }

    // Watchdog budget: a quarter week, clamped for tiny test weeks. Both
    // sides in SCALED units (m.ticks ages by tick_scale below) — a real-
    // tick age against the scaled ticks_per_week let a stuck muster hold
    // its crew (and the week's whole captured order book) for 2.5 weeks
    // at 10X before releasing (SG4-02 cold-seed starvation feeder).
    const int watchdog =
        std::max<int>(60, static_cast<int>(ticks_per_week / 4));

    for (Meeting& m : meetings_) {
        if (m.done) continue;
        // Staggered update (1/16 by id, the +0x24 phase byte), on the
        // 32-scaled-unit lattice: fire when the id-shifted age crosses a
        // 32-unit boundary. Pure function of the SERIALIZED age (m.ticks)
        // — a transient call counter here diverged the A/B save replays
        // (zero-divergence contract), and an `& 0xF` mask on a
        // tick_scale-strided age never fires for half the ids.
        // MEETING-CADENCE: one call is one person update (the
        // World calls this on its heavy tick only), two base ticks, so the
        // age steps 2 * tick_scale and keeps its meaning in ticks (the
        // quarter-week watchdog, the 32-tick check-in). 0x663EF0 L526-L540
        // fires vt+0x10 when ((obj+0x20 + (city+0x504 >> 1)) & 0xF) == 0 inside
        // the heavy branch: once per 16 person updates, 32 ticks; the lattice
        // fires every 16 calls at speed 1. Reduction kept: retail's counter
        // city+0x504 steps 1 a tick whatever the speed, the recode's age by
        // tick_scale.
        const int aged = m.ticks + 2 * tick_scale;
        const bool fire = ((aged + 2 * static_cast<int>(m.id)) >> 5) !=
                          ((m.ticks + 2 * static_cast<int>(m.id)) >> 5);
        m.ticks = aged;
        if (!fire) continue;

        // Purge dead/removed members; arrivals check in.
        std::vector<std::uint32_t> still;
        still.reserve(m.en_route.size());
        for (std::uint32_t idx1 : m.en_route) {
            if (idx1 == 0 || idx1 > all.size()) continue;
            Entity& e = all[idx1 - 1];
            if (gone(e)) {   // died on the way
                // The host named at creation was lost before he
                // checked in. Retail seats no host until a check-in (the
                // ctor 0x521F90 zeroes +0x68, 0x5226D0 writes it, and this
                // purge, 0x522EA0 step 1, only unlinks list A), so a leader
                // who dies on the way never hosted: the first arrival did, a
                // lone hood by promotion, and the later arrivals joined him.
                // The recode names the host at creation, so the same end is
                // reached here: the earliest arrival still standing is
                // seated by the no-host arms and the arrived crew is his.
                // With nobody in yet the next check-in seats the host.
                // (CHOICE: the mapping onto the creation-time host is the
                // recode's; retail has no host to lose at this point.)
                if (idx1 == m.host_index1) {
                    m.host_index1 = 0;
                    for (const std::uint32_t a1 : m.arrived) {
                        if (a1 == 0 || a1 > all.size() || gone(all[a1 - 1]))
                            continue;
                        seat_host(m, a1, all[a1 - 1], promotions);
                        break;
                    }
                    if (m.host_index1 != 0)
                        for (const std::uint32_t a1 : m.arrived) {
                            if (a1 == 0 || a1 > all.size() ||
                                a1 == m.host_index1)
                                continue;
                            all[a1 - 1].head_index1 = m.host_index1;
                            ++handovers;
                        }
                }
                continue;
            }
            const int d = std::max(
                std::abs(static_cast<int>(e.fine_col) - m.anchor_col),
                std::abs(static_cast<int>(e.fine_row) - m.anchor_row));
            const OrderQueue* q =
                orders.queue(static_cast<std::size_t>(idx1 - 1));
            const bool walk_done = !q || !q->has_current();
            if (d <= 1 || (walk_done && m.ticks > 32)) {
                check_in(m, idx1, entities, orders, movement);
                continue;
            }
            still.push_back(idx1);
        }
        m.en_route = std::move(still);

        // Everyone in (or the watchdog fired): finish — release orders.
        // finish() runs BEFORE the en-route reset so the capacity count
        // still sees the stragglers (0x522EA0 counts list A as crew).
        if (m.en_route.empty() || m.ticks > watchdog) {
            if (m.host_index1 == 0 && m.arrived.empty() &&
                m.en_route.empty()) {
                m.done = true;   // nobody made it
            } else {
                finish(m, entities, orders);
            }
            for (std::uint32_t idx1 : m.en_route) {
                // Unarrived members drop back to Normal (mode reset).
                if (idx1 > 0 && idx1 <= all.size())
                    all[idx1 - 1].week_order_mode = kModeNormal;
            }
            m.en_route.clear();
        }
    }
    meetings_.erase(std::remove_if(meetings_.begin(), meetings_.end(),
                                   [](const Meeting& m) { return m.done; }),
                    meetings_.end());
}

}  // namespace goc::core
