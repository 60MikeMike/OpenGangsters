#include "core/orders/order_system.h"

#include "core/map/gang_host.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>

#include "core/economy/economy.h"
#include "core/entity/person_class.h"   // CLASS30-READERS
#include "core/map/ring_walk.h"   // 0x60AD60, the bar spiral
#include "core/orders/group_time.h"   // 0x608B00's snap
#include "core/move/civilian_director.h"   // S34: 0x607530, the Collect's door point
#include "core/move/driving.h"
#include "core/police/justice.h"
#include "core/sim/election.h"   // The race record helpers
#include "core/police/payroll.h"
#include "core/police/witness.h"   // vt+0x64 valueScore
#include "core/sim/gang.h"   // gang_hostility_direct
#include "core/sim/sim_log.h"
#include "core/sim/world.h"   // wage_quote, the 0x460A20 quote the hire register pays

namespace goc::core {

namespace {
// S39 (.2, main's ruling): the destination arm of the route entry 0x564060
// (@0x564159 onward). A walk's destination inside a building is moved to the door point of the
// door scan 0x6071E0 (none found: the master 0x5C4610 and the scan again), so a built
// destination whose door the scan finds is handed to the walk as it is, and the walk's plan
// ends it at that door point (MovementSystem::pick_directed_step, its two draws on the world's
// stream). A building with no door keeps the ring anchor (col, row) the caller found.
void walk_to_door(const MovementSystem& movement, int built_col, int built_row, int& col,
                  int& row) {
    if (!movement.walkable(built_col, built_row) && movement.door_start(built_col, built_row)) {
        col = built_col;
        row = built_row;
    }
}

// S39: a travel_leg to a built destination that ended at its door point (walk_to_door) has
// arrived, however far that door stands from the order's cell: retail's executors test the
// arrival on the building at the order's position (0x609F40 / 0x40764E = 0x4DD1B0), not by
// distance. The recode's distance guards stay for every other leg.
bool leg_reached(const MovementSystem& movement, std::size_t index, const Entity& e, int col,
                 int row, int reach) {
    return std::max(std::abs(col - static_cast<int>(e.fine_col)),
                    std::abs(row - static_cast<int>(e.fine_row))) <= reach ||
           movement.goto_arrived(index);
}

// WATCH-SCATTER: 0x60B040(pos, r) (thunk 0x4033A5). Each try draws x then y as
// pos + rand(0x11) % (2r) - r, clamped to 0..199 / 0..159, and takes the first type 1..11
// cell that passes 0x609CF0 (0x408C33 = CivilianDirector::site_gate, its own rand % 4),
// moved to its master (0x408AEE), sub bytes (48, 48) (@this[2] = 0x3030). Fifty tries
// without one widen r by 5. GUARD (retail retries for ever): r past the map gives up.
bool watch_scatter_point(const CityGrid* grid, const CivilianDirector* civ,
                         const MovementSystem& movement, IRng& rng, int& col, int& row) {
    if (!grid || !civ) return false;
    for (int r = 25; r <= 400; r += 5) {
        for (int k = 0; k < 50; ++k) {
            const auto span = static_cast<std::uint32_t>(2 * r);
            int x = col + static_cast<int>(rng.next_u32() % span) - r;
            int y = static_cast<int>(rng.next_u32() % span) + row - r;
            x = std::clamp(x, 0, 199);
            y = std::clamp(y, 0, 159);
            const Cell* c = grid->at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!c || c->type < 1 || c->type > 11) continue;
            if (!civ->site_gate(x, y, movement, &rng)) continue;
            if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
                x = c->master_col;
                y = c->master_row;
            }
            col = x;
            row = y;
            return true;
        }
    }
    return false;
}
}  // namespace

namespace {
// The exec's "face the site" step (0x5D7FA0 @0x4D2F40 /
// 0x4D3829 / 0x4D40E1, after the Stop(32) push): the world-px delta from
// me to the order's site through the 0x5D7FA0 quantizer. The person stands
// (the Stop goal's action 2 = an 8-facing stand row) so the 8-facing 2:1
// octant arm runs. Reduction: the site position's sub bytes are the cell
// centre (48, 48) — the order keeps fine coords only.
void face_site(Entity& e, const Order& o) {
    const int dx = 96 * (static_cast<int>(o.dest_col) - e.fine_col) + 48 - e.sub_x;
    const int dy = 96 * (static_cast<int>(o.dest_row) - e.fine_row) + 48 - e.sub_y;
    std::uint8_t flip = 0;
    MovementSystem::face_toward(dx, dy, 8, e.facing, flip);
}
}  // namespace

const char* order_name(OrderKind k) {
    switch (k) {
        case OrderKind::GoTo: return "Go to";
        case OrderKind::GuardLocation: return "Guard location";
        case OrderKind::RunBusiness: return "Run business";
        case OrderKind::Shoot: return "Shoot target";
        case OrderKind::Stand: return "Stand";
        case OrderKind::AdjustProtection: return "Adjust protection";
        case OrderKind::BuyPremises: return "Buy premises";
        case OrderKind::CollectProtection: return "Collect protection";
        case OrderKind::DeliverMoney: return "Deliver money";
        case OrderKind::SetUpBusiness: return "Set up business";
        case OrderKind::Explore: return "Explore";
        case OrderKind::WorkAtBusiness: return "Work at business";
        case OrderKind::Patrol: return "Patrol";
        // 0x0F adjudicated RECRUIT this wave (UX8-01/SG8-03): OrderFailed
        // canonical 0xF "recruit"; status 0xF "Recruiting"; the
        // 0x4CF0A0 body is the offer/pool-insert machine (orders.h note).
        case OrderKind::Recruit: return "Recruit";
        case OrderKind::ReturnToBase: return "Return to base";
        case OrderKind::BribePerson: return "Bribe person";
        case OrderKind::ExtortBusiness: return "Extort business";
        case OrderKind::IntimidatePerson: return "Intimidate person";
        case OrderKind::Kidnap: return "Kidnap";
        case OrderKind::Raid: return "Raid business";
        case OrderKind::Meeting: return "Meeting";
        case OrderKind::Ambush: return "Ambush";
        case OrderKind::AssaultPerson: return "Assault person";
        case OrderKind::BombBusiness: return "Bomb business";
        case OrderKind::KillPerson: return "Kill person";
        case OrderKind::SmashUpBusiness: return "Smash up business";
        case OrderKind::TorchBusiness: return "Torch business";
        case OrderKind::TailPerson: return "Tail person";
        case OrderKind::GuardPosition: return "Guard position";
        case OrderKind::ExportGoods: return "Export goods";
        case OrderKind::ArrestEscort: return "Arrest escort";
        case OrderKind::Audit: return "Audit";
        case OrderKind::EvadeTax: return "Evade tax";
        case OrderKind::EmployPolice: return "Employ police";
        case OrderKind::GoStraight: return "Go straight";
        case OrderKind::RunForOffice: return "Run for office";
        case OrderKind::BribeOfficial: return "Bribe official";
        case OrderKind::WithdrawCampaign: return "Withdraw campaign";
        case OrderKind::ResumeCrime: return "Resume crime";
        default: return "Unknown";
    }
}

void OrderSystem::bind(EntityStore& entities, bool preserve) {
    std::vector<Slot> old;
    std::vector<std::int32_t> old_of;
    if (preserve) {
        old = std::move(slots_);
        old_of = std::move(slot_of_);
    } else {
        abductions_.clear();   // escort links don't survive a fresh bind
        feedback_.clear();
        under_fire_.clear();   // stale attack events don't either
        result_log_.clear();   // A fresh scene's log is empty
        seen_rival_log_.clear();
        buy_book_.clear();         // AI-BUY-SETTLE: a fresh scene's book is empty
        fight_emitters_.clear();   // (transient)
        combat_cues_.clear();
        // A fresh scene starts the person-update alternator and
        // the flee queue as a new OrderSystem has them. Both outlived the
        // scene: the rebuilt world ticked its burning / falling / flee
        // updates on the parity the old session stopped on (an in-session
        // load and a fresh process disagreed), and a flee queued on the old
        // session's last tick named indices of a store that was gone.
        choreo_heavy_ = false;
        flee_requests_.clear();
    }
    slots_.clear();
    const auto& all = entities.all();
    slot_of_.assign(all.size(), -1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        Slot s;
        if (preserve && i < old_of.size() && old_of[i] >= 0) {
            s = std::move(old[static_cast<std::size_t>(old_of[i])]);
            s.leg_active = false;   // movement legs re-issue after the rebind
        } else {
            s.entity_index = static_cast<std::uint32_t>(i);
            s.anchor_col = e.fine_col;
            s.anchor_row = e.fine_row;
        }
        slot_of_[i] = static_cast<std::int32_t>(slots_.size());
        slots_.push_back(std::move(s));
    }
    // Order-report watch: re-anchor the generation shadow so a
    // rebind (fresh load / roster growth) never fires phantom
    // completed/starting reports for orders that were already in flight.
    gen_shadow_.assign(slots_.size(), 0);
    for (std::size_t k = 0; k < slots_.size(); ++k) {
        gen_shadow_[k] = slots_[k].q.generation();
        slots_[k].squad_gen = slots_[k].q.generation();
    }
}

void OrderSystem::extend(EntityStore& entities) {
    const auto& all = entities.all();
    const std::size_t from = slot_of_.size();
    if (all.size() <= from) return;
    slot_of_.resize(all.size(), -1);
    gen_shadow_.resize(slots_.size(), 0);
    for (std::size_t i = from; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person) continue;
        Slot s;
        s.entity_index = static_cast<std::uint32_t>(i);
        s.anchor_col = e.fine_col;
        s.anchor_row = e.fine_row;
        s.squad_gen = s.q.generation();   // As bind stamps it
        slot_of_[i] = static_cast<std::int32_t>(slots_.size());
        gen_shadow_.push_back(s.q.generation());
        slots_.push_back(std::move(s));
    }
}

OrderSystem::Slot* OrderSystem::slot_for(std::size_t entity_index) {
    if (entity_index >= slot_of_.size()) return nullptr;
    const std::int32_t i = slot_of_[entity_index];
    return i < 0 ? nullptr : &slots_[static_cast<std::size_t>(i)];
}
const OrderSystem::Slot* OrderSystem::slot_for(std::size_t entity_index) const {
    if (entity_index >= slot_of_.size()) return nullptr;
    const std::int32_t i = slot_of_[entity_index];
    return i < 0 ? nullptr : &slots_[static_cast<std::size_t>(i)];
}

// (order_results.h): 0x6D9CA0 reports only an order whose
// REPORT bit is set (OTGT+8 & 0x20, the "counted order" bit of
// it then also runs 0x6DE6D0, not ported here).
// The recode never models bit 5: the callers stand it in with the
// non-auto-issued test the telegram family uses (recorded reduction).
// 0x437DC0 then walks the log for a type 0/7 node of the same order and
// merges, else appends; it returns first for a reporter whose gang pointer
// +0x74 is null (the g < 0 test).
// (NIBBLES-40): 0x6DE6D0, the reporter's command's handler (0x6D9CA0 runs it after
// the log's 0x437DC0; this = the command, this[248] its gang g):
//  - kinds 0x15 / 0x19 / 0x1B / 0x1C (Raid, Bomb, Smash Up, Torch) with code 1: the order's
//    cell (+16 / +18), type 1..10, takes vt+0xA4(g, 0) (a part forwards to its master,
//    0x6B7C10); codes 0 / 3 / 4 run 0x40631B(g) instead (not a nibble write);
//  - kind 0x12 (Extort): each person of the a5 list that is not a tag-28 man of another gang
//    steps his home cell's (+0x3E / +0x3F, type 1..10) nibble g by one while it is <= 3.
// Reduction (recorded): the recode's reporters pass no a5 list (order_results.h, the sweep
// reporters' 5 / 11 person lists have no producer, and the refusing keepers are cell bytes,
// not persons), so the Extort arm only runs for a list a caller fills.
void OrderSystem::gang_report_nibbles(int g, OrderKind kind, std::uint16_t dest_col,
                                      std::uint16_t dest_row, std::uint8_t code,
                                      const std::vector<std::uint32_t>& names_index1) {
    CityGrid* grid = world_.grid;
    if (!grid || g < 0 || g > 3) return;
    const auto building_master = [&](int col, int row) -> Cell* {
        if (col < 0 || row < 0) return nullptr;
        Cell* c = grid->at_mutable(static_cast<std::uint32_t>(col), static_cast<std::uint32_t>(row));
        if (!c || c->type < 1 || c->type > 10) return nullptr;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) {
            Cell* m = grid->at_mutable(c->master_col, c->master_row);
            if (m) c = m;
        }
        return c;
    };
    switch (kind) {
        case OrderKind::Raid:
        case OrderKind::BombBusiness:
        case OrderKind::SmashUpBusiness:
        case OrderKind::TorchBusiness:
            if (code != kResultCompleted || dest_col == 0xFFFF) return;
            if (Cell* m = building_master(dest_col, dest_row)) set_gang_nibble(*m, g, 0);
            return;
        case OrderKind::ExtortBusiness: {
            if (!world_.store) return;
            const auto& all = world_.store->all();
            for (const std::uint32_t p1 : names_index1) {
                if (p1 == 0 || p1 > all.size()) continue;
                const Entity& p = all[p1 - 1];
                if (p.raw_tag == 28 && p.gang != g) continue;
                Cell* m = building_master(p.home_col, p.home_row);
                if (m && gang_nibble(*m, g) <= 3) set_gang_nibble(*m, g, gang_nibble(*m, g) + 1);
            }
            return;
        }
        default:
            return;
    }
}

void OrderSystem::log_order_result(std::size_t reporter_index,
                                   const Entity& reporter, OrderKind kind,
                                   std::uint16_t dest_col,
                                   std::uint16_t dest_row, std::uint8_t code,
                                   const std::vector<std::uint32_t>& names_index1,
                                   std::uint32_t target_index1) {
    const int g = reporter.gang;
    if (g < 0 || g > 3) return;
    gang_report_nibbles(g, kind, dest_col, dest_row, code, names_index1);
    const auto rep1 = static_cast<std::uint32_t>(reporter_index) + 1;
    for (OrderResult& r : result_log_) {
        if (r.reporter_index1 != rep1 || r.kind != kind ||
            r.dest_col != dest_col || r.dest_row != dest_row)
            continue;
        r.code = merge_order_result_code(r.code, code);
        for (const std::uint32_t p : names_index1)   // the a5 list union
            if (std::find(r.names_index1.begin(), r.names_index1.end(), p) ==
                r.names_index1.end())
                r.names_index1.push_back(p);
        return;
    }
    if (result_log_.size() >= 4096) return;   // bounded (a week's reports)
    OrderResult r;
    r.reporter_index1 = rep1;
    r.gang = static_cast<std::int8_t>(g);
    r.kind = kind;
    r.code = code;
    r.dest_col = dest_col;
    r.dest_row = dest_row;
    r.names_index1 = names_index1;
    r.target_index1 = target_index1;
    result_log_.push_back(std::move(r));
}

// 0x4A6C60, the prisoner record's ctor (0x4D45B0 @0x4D578C / @0x4D5A1D, tags
// 26 / 27 and 28 / 31 only). What he could tell is drawn now, from his +0x9D: age >> 3
// persons off his gang's roster (0x6D93B0) and age >> 4 of its buildings (+0x1DC), each from
// those the captor's gang doesn't know yet, without repeats. 0x4A7A10 reveals these and
// nothing else. Retail's draws are rand 0x269 / 0x26A: here a private LCG, the street look's
// no-draw doctrine, so a kidnap can't shift the main stream.
void OrderSystem::draw_prisoner_told(Abduction& ab, EntityStore& entities) {
    ab.told_persons.clear();
    ab.told_cells.clear();
    const auto& all = entities.all();
    if (ab.captor_index1 == 0 || ab.captor_index1 > all.size() || ab.captive_index1 == 0 ||
        ab.captive_index1 > all.size())
        return;
    const Entity& captor = all[ab.captor_index1 - 1];
    const Entity& captive = all[ab.captive_index1 - 1];
    const int bg = captor.gang, vg = captive.gang;
    if (bg < 0 || bg > 3 || vg < 0 || vg > 3 || bg == vg) return;
    // CLASS30-READERS: the jumptable @0x4D5785 takes cases 28 and 31 to the record
    // (0x4D5A1B); class 30, the boss (raw_tag 31 here), is a default case (0x4D59FD).
    if (captive.raw_tag != 26 && captive.raw_tag != 27 && captive.raw_tag != 28 &&
        captive.raw_tag != 31)
        return;
    if (is_gang_command(captive, ab.captive_index1, world_.gang_command)) return;
    const std::uint32_t week = world_.week ? *world_.week : 0;
    const int age = captive.age_weeks(week);
    const auto bbit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(bg));
    std::uint32_t seed = captor.id * 2654435761u ^ captive.id * 16777619u ^ (week + 0x269u);
    Msvc1998Rng draw(seed ? seed : 1u);

    std::vector<std::uint32_t> people;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == vg &&
            !(all[i].identity_known_mask & bbit))
            people.push_back(static_cast<std::uint32_t>(i) + 1);
    for (int k = 0; k < (age >> 3) && !people.empty(); ++k) {
        const std::size_t at = draw.below(static_cast<std::uint32_t>(people.size()));
        ab.told_persons.push_back(people[at]);
        people.erase(people.begin() + static_cast<std::ptrdiff_t>(at));
    }
    if (!world_.grid) return;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> sites;
    for (const Cell& c : world_.grid->cells()) {
        if (c.type < 1 || c.type > 10) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const bool theirs = c.racket_gang == vg || c.runner_gang == vg ||
                            (c.premises && c.premises->owner_gang == vg);
        if (theirs && !(c.known_mask & bbit)) sites.emplace_back(c.fine_col, c.fine_row);
    }
    for (int k = 0; k < (age >> 4) && !sites.empty(); ++k) {
        const std::size_t at = draw.below(static_cast<std::uint32_t>(sites.size()));
        ab.told_cells.push_back(sites[at]);
        sites.erase(sites.begin() + static_cast<std::ptrdiff_t>(at));
    }
}

// The fight emitter 0x672540 (count = a2; thresh = 8 * (rand
// 0x181 & 3) + 8; the world point from the a3 cell + sub bytes).
void OrderSystem::add_fight_emitter(int count, std::uint16_t col,
                                    std::uint16_t row, std::int8_t sub_x,
                                    std::int8_t sub_y) {
    if (fight_emitters_.size() >= 64) return;   // bounded (transient)
    FightEmitter f;
    f.count = count;
    f.thresh = 8 * static_cast<int>(emitter_rng_.next_u32() & 3u) + 8;
    f.col = col;
    f.row = row;
    f.sub_x = sub_x;
    f.sub_y = sub_y;
    fight_emitters_.push_back(f);
}

// SmokeEmitter_Tick 0x6725A0 once per city tick (the +0x184 list
// slot, 0x40622B): phase 0 voices cat 3 every 8th tick until the tick
// passes thresh, then phase 1 (thresh 8) voices a gunshot every 8th tick —
// cat 4 when rand 0x182 has bit 0, else cat 5 — counting `count` down
// (0 = done, unlinked); passing thresh returns to phase 0 with thresh
// 8 * (rand 0x183 & 3) + 8. Deleted records leave the list (slot 3).
void OrderSystem::step_fight_emitters() {
    const auto cue = [&](const FightEmitter& f, std::uint8_t cat) {
        if (combat_cues_.size() >= 256) return;
        CombatSoundCue c;
        c.category = cat;
        c.col = f.col;
        c.row = f.row;
        c.sub_x = f.sub_x;
        c.sub_y = f.sub_y;
        combat_cues_.push_back(c);
    };
    for (FightEmitter& f : fight_emitters_) {
        if (f.done) continue;
        if (f.phase == 0) {
            const int t = f.tick;
            if ((t & 7) == 0) cue(f, 3);
            if (f.thresh < t) {
                f.phase = 1;
                f.thresh = 8;
                f.tick = 1;   // this[3] = 0, then the early-return ++
                continue;
            }
        } else if (f.phase == 1) {
            const int t = f.tick;
            if ((t & 7) == 0) {
                cue(f, (emitter_rng_.next_u32() & 1u) != 0 ? 4 : 5);
                if (--f.count <= 0) f.done = true;
            }
            if (f.thresh < t) {
                f.phase = 0;
                f.tick = 0;
                f.thresh = 8 * static_cast<int>(emitter_rng_.next_u32() & 3u) + 8;
            }
        }
        ++f.tick;
    }
    fight_emitters_.erase(
        std::remove_if(fight_emitters_.begin(), fight_emitters_.end(),
                       [](const FightEmitter& f) { return f.done; }),
        fight_emitters_.end());
}

void OrderSystem::assign(std::size_t entity_index, const Order& o_in) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    // (Person_CommandToOrder 0x4C8BB0, the one compiler every order
    // passes): bomb / smash-up / torch aimed at a block-CENTRE cell (dest % 5
    // == 2 on both axes — the illegal-premises site) carry the small-area
    // bit2 on top of the job card's own (@0x4C94AF / 0x4C959E / 0x4C9635).
    // Bit2 picks the walk-in-and-plant machine (the block-centre
    // site cannot be thrown at from the street) and the 0x4DE430 walk
    // radius 2.
    Order o = o_in;
    if ((o.kind == OrderKind::BombBusiness ||
         o.kind == OrderKind::SmashUpBusiness ||
         o.kind == OrderKind::TorchBusiness) &&
        o.dest_col != 0xFFFF && o.dest_col % 5 == 2 && o.dest_row % 5 == 2)
        o.flags |= kOrderAreaSmall;
    // An order without a picked area records its destination
    // point (the 0x5B8DC0 one-cell / one-block record).
    seed_area(o);
    // Msg_OrderWaiting (0x481480 via 0x4041EC): an order booked
    // BEHIND a live current one reports "I'm waiting to do the %s order."
    // — the retail wait-state install site. Assign-when-idle is reported
    // by the tick watch as the starting builder instead. The builder pass
    // resolves reporter gang/position and applies the human/mute gates.
    const bool queued_behind = s->q.has_current();
    s->q.assign(o);
    if (queued_behind && telegram_order_reportable(o))
        telegram_event(TelegramKind::OrderWaiting,
                       static_cast<std::uint32_t>(entity_index) + 1,
                       static_cast<std::uint8_t>(o.kind));
}

// Between its load and its unload (execute_export phases 2 and 3)
// an Export's cases exist only as the three counts in Slot::served_mask: the
// source stock is debited and the depot not yet credited. Every path that
// drops the order zeroed the scratch, so a Stop, the weekly recall of an AI
// exporter on the road, or a new order set over it made the contraband
// vanish. The cases go back to the gang's depot FRESH pool, as the
// executor's own failure arm returns them ('s refund branch).
void OrderSystem::refund_export_load(Slot& s) {
    if (s.served_mask == 0) return;
    const Order* ex = nullptr;
    if (s.q.has_current() && s.q.current()->kind == OrderKind::ExportGoods) {
        ex = s.q.current();
    } else {
        for (const Order& p : s.q.pending())   // waiting under a reactive goal
            if (p.kind == OrderKind::ExportGoods) { ex = &p; break; }
    }
    if (!ex || ex->phase() < 2) return;
    const EntityStore* store = live_store();
    if (!store || !world_.gangs || s.entity_index >= store->all().size()) return;
    const int gang = store->all()[s.entity_index].gang;
    if (gang < 0 || static_cast<std::size_t>(gang) >= world_.gangs->size()) return;
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(gang)];
    for (int k = 0; k < 3; ++k)
        gd.depot.fresh[static_cast<std::size_t>(k)] +=
            100 * static_cast<std::int32_t>((s.served_mask >> (8 * k)) & 0xFFu);
    sim_log("export: g%d order dropped on the road - %u/%u/%u cases back to the depot", gang,
            static_cast<unsigned>(s.served_mask & 0xFFu),
            static_cast<unsigned>((s.served_mask >> 8) & 0xFFu),
            static_cast<unsigned>((s.served_mask >> 16) & 0xFFu));
    s.served_mask = 0;
}

void OrderSystem::reset_slot(Slot& s) {
    refund_export_load(s);
    s.q.clear();
    s.leg_active = false;
    s.chase_col = 0xFFFF;
    s.chase_row = 0xFFFF;
    s.wait_ticks = 0;
    s.hold_ticks = 0;
    s.served_mask = 0;
    s.scan_count = 0;
    // The arrest machine's stage byte goes too — a cleared
    // escort (phase 1) used to leave the NEXT ArrestEscort starting at
    // the drag stage with a never-cuffed target. Its cuffed captive is
    // released by the escort-link upkeep at the next tick.
    s.phase = 0;
    // A cancelled kidnap releases its captive (escort-controller drop):
    // the entry stays on the list and the next update() upkeep — which
    // holds the entity/movement handles — sees the captor no longer
    // runs a Kidnap order and frees the un-held captive. REGISTERED
    // custody (Abduction::held) survives order churn: the
    // retail order is already complete at that point.
}

// The squad links of one man, both ways. As a member he leaves his
// leader's list; as a leader his men are freed, and each loses the copy of
// the leader's order he was running (run_squad_member's leave arm: "a cloned
// order is dropped"). A man the player has re-tasked keeps his own order.
void OrderSystem::dissolve_squad_links(std::size_t entity_index,
                                       EntityStore& entities) {
    auto& all = entities.all_mutable();
    if (entity_index >= all.size()) return;
    const auto me1 = static_cast<std::uint32_t>(entity_index) + 1;
    Entity& e = all[entity_index];
    if (e.squad_leader1 != 0) {
        if (e.squad_leader1 <= all.size()) {
            auto& list = all[e.squad_leader1 - 1].squad;
            list.erase(std::remove(list.begin(), list.end(), me1), list.end());
        }
        e.squad_leader1 = 0;
    }
    if (e.squad.empty()) return;
    const std::vector<std::uint32_t> men = std::move(e.squad);
    e.squad.clear();
    e.squad_released = false;
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size()) continue;
        Entity& m = all[m1 - 1];
        if (m.squad_leader1 != me1) continue;
        m.squad_leader1 = 0;
        Slot* ms = slot_for(m1 - 1);
        if (ms && ms->q.has_current() &&
            (ms->q.current()->flags & kOrderAutoIssued) != 0)
            reset_slot(*ms);
    }
}

void OrderSystem::clear(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    reset_slot(*s);
    // The man is out of his squad now, not at his next tick. The
    // links were dissolved only from the member's own tick, and a man with
    // no order gets none: after the weekly recall (World clears every
    // drafted man's queue) or a Stop on the whole crew they stood for good.
    // The muster passed such men over, form_squad refused them, and the
    // leader's next crew order cloned itself over whatever his old members
    // had been given since.
    if (EntityStore* store = live_store()) dissolve_squad_links(entity_index, *store);
}

void OrderSystem::set_order(std::size_t entity_index, const Order& o) {
    Slot* s = slot_for(entity_index);
    if (!s) return;
    refund_export_load(*s);   // The order this one replaces
    s->q.replace_current(o);
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->phase = 0;
}

void OrderSystem::push_goal_host(std::size_t entity_index, const Order& o) {
    if (Slot* s = slot_for(entity_index)) s->q.preempt(o);
}

namespace {
// 0x4DBF10 / 0x4DC130 / 0x4DC2E0 open on the same gate: not arrested
// (+0x84 & 0x80) and not dead (+0x24 & 0x38000000).
bool watch_verb_ok(const EntityStore* store, std::size_t entity_index) {
    if (!store || entity_index >= store->all().size()) return false;
    const Entity& e = store->all()[entity_index];
    return e.kind == EntityKind::Person && e.alive && !e.arrested && !e.custody;
}
}  // namespace

bool OrderSystem::cancel_current(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !watch_verb_ok(live_store(), entity_index)) return false;
    const Order* cur = s->q.current();
    // 0x4DBF10: no current order, or kind 0x10 (ReturnToBase): nothing.
    if (!cur || cur->kind == OrderKind::ReturnToBase) return false;
    // The order is freed and the next one popped into +0x54 (0x5691A0)
    // inside the press; its executor starts fresh (set_order's resets).
    refund_export_load(*s);
    s->q.complete_current();
    s->leg_active = false;
    s->chase_col = 0xFFFF;
    s->chase_row = 0xFFFF;
    s->wait_ticks = 0;
    s->hold_ticks = 0;
    s->served_mask = 0;
    s->scan_count = 0;
    s->phase = 0;
    return true;
}

bool OrderSystem::wait_hold(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    EntityStore* store = live_store();
    if (!s || !watch_verb_ok(store, entity_index)) return false;
    const Order* cur = s->q.current();
    // 0x4DC130 L32-35: a man already on a kind-0x1E order is left alone
    // (0x487EF0 case 15 sends him to 0x4DC2E0 instead).
    if (cur && cur->kind == OrderKind::GuardPosition) return false;
    const std::uint8_t prev = cur ? static_cast<std::uint8_t>(cur->kind) : 0;
    const Entity& e = store->all()[entity_index];
    // The kind-0x1E order over the current one (0x4C8A70 puts the current
    // order back on his queue), at his cell - the ambush hold's shape.
    Order hold;
    hold.kind = OrderKind::GuardPosition;
    hold.flags = kOrderAutoIssued;
    hold.dest_col = e.fine_col;
    hold.dest_row = e.fine_row;
    s->q.preempt(hold);
    s->leg_active = false;
    // L55-56: 0x4041EC -> 0x481480 with the held order's kind, gang 15 not.
    if (!is_police_tag(e))
        telegram_event(TelegramKind::OrderWaiting,
                       static_cast<std::uint32_t>(entity_index) + 1, prev);
    return true;
}

bool OrderSystem::release_hold(std::size_t entity_index) {
    Slot* s = slot_for(entity_index);
    if (!s || !watch_verb_ok(live_store(), entity_index)) return false;
    Order* cur = s->q.current_mutable();
    if (!cur || cur->kind != OrderKind::GuardPosition) return false;
    // 0x4DC2E0: +12 |= 1. The hold is not ended inside the press; the
    // executor honours the bit at its next step (execute_guard).
    cur->flags = static_cast<std::uint16_t>(cur->flags | kOrderDone);
    return true;
}

void OrderSystem::engage(std::size_t entity_index, std::uint32_t target_index1,
                         std::uint32_t target_id) {
    Order o;
    o.kind = OrderKind::Shoot;
    o.flags = kOrderAutoIssued;
    o.target_id = target_id;
    o.target_index1 = target_index1;
    push_goal_host(entity_index, o);
}

bool OrderSystem::leg_active_of(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s && s->leg_active;
}
int OrderSystem::exec_phase_of(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s ? s->phase : -1;
}
const OrderQueue* OrderSystem::queue(std::size_t entity_index) const {
    const Slot* s = slot_for(entity_index);
    return s ? &s->q : nullptr;
}

std::size_t OrderSystem::active_orders() const {
    std::size_t n = 0;
    for (const Slot& s : slots_)
        if (s.q.has_current()) ++n;
    return n;
}

// resistance(g) = (hostility[g] - fear[g] + 256) >> 1 (Occupier_GetResistance
// 0x5A4400).
static int occupier_resistance(const Cell& c, int gang) {
    if (gang < 0 || gang > 3) return 128;
    return (static_cast<int>(c.occ_hostility[gang]) -
            static_cast<int>(c.occ_fear[gang]) + 256) >> 1;
}

// / KILL-CREDIT (the user's ruling 2026-11-27.2): retail's
// one combat +33 is the gunfire kill, the shooter's Update 0x6F22D0 case 3 phase 3
// (@0x6F2B76-@0x6F2BF6): once the shot roll 0x6F7490 kills, a victim whose +0x24 &
// 0x38000000 is clear (`clear`: alive, not burning, not held) has the crime report run,
// then a victim of class byte 29 / 28 / 31 / 27 / 26 (@0x6F2BB5-@0x6F2BCA; not 30, and a
// runtime hire by his class like anyone) with an owning command +0x74 (@0x6F2BCF, the
// recode's gang) takes `push 21h`, the shooter's +0x84 & 0x1F, call 0x40524A (@0x6F2BE1)
// on that command: 0x6DF6E0 = the raw add 0x5A2B10 on book[shooter gang] (any slot 0..3,
// the command's own included; clamp 0..255), then the floor 106 through vt+0x68
// (0x5A2AB0 reads 0 for a slot over 3). The entry fight 0x665A90, the strike 0x4E0220
// and the blast 0x524820 post nothing.
static void kill_hostility_event(const OrderWorldContext& w, const Entity& victim,
                                 bool clear, int perp_gang) {
    if (!w.gangs || !clear || victim.gang < 0 || victim.gang > 3) return;
    const std::uint8_t c = victim.raw_tag;
    if (!(c == 29 || c == 28 || c == 31 || c == 27 || c == 26)) return;
    if (victim.gang != perp_gang) {
        gang_hostility_direct(*w.gangs, victim.gang, perp_gang, 33, "gunfire kill");
        return;
    }
    // An own-gang kill books on the command's own slot (gang_hostility_direct skips it).
    const auto v = static_cast<std::size_t>(victim.gang);
    if (v >= w.gangs->size()) return;
    GangDef& book = (*w.gangs)[v];
    if (!book.active) return;
    int h = static_cast<int>(book.hostility[v]) + 33;
    if (h > 255) h = 255;
    if (h < 106) h = 106;
    book.hostility[v] = static_cast<std::uint8_t>(h);
    sim_log("hostility: g%d +33 on its own slot (gunfire kill) -> %u", victim.gang,
            book.hostility[v]);
}

// The struck cell's registered occupier (cell vt+0xA8) as the asset-
// violence execs classify it: 28 = a stationed tag-28 front
// (the live runner — retail books `[occ+74h]`, the front's gang), 30 = the
// gang host itself (a runner-less gang-run cell or premises), 15 = the
// civilian keeper (Cell::occupied), 0 = no occupier. Ownership rides the
// footprint master in the recode, so callers pass the master.
struct CellOccupier {
    int cls = 0;
    int gang = -1;
};
static CellOccupier cell_occupier(const Cell& m, const EntityStore& entities) {
    int g = m.runner_gang;
    if (g < 0 && m.premises && m.premises->ill_type <= 14)
        g = m.premises->owner_gang;
    if (g >= 0) {
        if (m.runner_entity > 0 && m.runner_entity <= entities.size()) {
            const Entity& fr = entities.all()[m.runner_entity - 1];
            if (fr.alive && fr.gang >= 0) return {28, fr.gang};
        }
        return {30, g};
    }
    if (m.occupied) return {15, -1};
    return {};
}

// Bomb and torch resolve an occupier only when the STRUCK cell is a type-3/9
// business cell (0x4D2950 / 0x4D3AB0: vt+0x20 == 3 || 9 before vt+0xA8);
// anything else (premises slots, HQ blocks, lots) yields no occupier.
// Returns the footprint master carrying the binding, or null.
static Cell* struck_business_master(CityGrid& grid, std::uint16_t col,
                                    std::uint16_t row) {
    Cell* struck = grid.at_mutable(col, row);
    if (!struck || (struck->type != 3 && struck->type != 9)) return nullptr;
    if (struck->master_col != 0xFFFF || struck->master_row != 0xFFFF) {
        Cell* m = grid.at_mutable(struck->master_col, struck->master_row);
        if (m) return m;
    }
    return struck;
}

// The occupier handed to 0x4DE430 as its victim a3. A tag-15 keeper
// lives in his shop (the master); a tag-28 front stands where he stands; the
// tag-30 GangCommand's own +4/+6 is not recovered statically, so the struck
// master anchors its walk (documented reduction).
static FireSystem::CascadeVictim cascade_victim_of(Cell* m,
                                                   const CellOccupier& occ,
                                                   const EntityStore& entities) {
    FireSystem::CascadeVictim v;
    if (!m || occ.cls == 0) return v;
    v.cls = occ.cls;
    v.gang = occ.gang;
    v.fine_col = m->fine_col;
    v.fine_row = m->fine_row;
    if (occ.cls == 15) {
        v.keeper = m;
    } else if (occ.cls == 28 && m->runner_entity > 0 &&
               m->runner_entity <= entities.size()) {
        const Entity& fr = entities.all()[m->runner_entity - 1];
        v.fine_col = fr.fine_col;
        v.fine_row = fr.fine_row;
    }
    return v;
}

// The FireContext an executor hands the 0x4DE430 cascade: the grid (the
// walk), the gangs (the class-30 host's book) and the officials' channels
// (the mayor org + the police dept).
static FireContext cascade_context(const OrderWorldContext& w) {
    FireContext fc;
    fc.grid = w.grid;
    fc.gangs = w.gangs;
    fc.mayor = w.mayor;
    fc.justice = w.justice;
    fc.entities = w.store;   // The person arm's attitude bytes
    return fc;
}

// The FireContext of an executor's DIRECT cell strike (SmashUp's
// vt+0xD0(3, this) = 0x524820). The econ pointer is the World's own mutable
// EconState, handed to the order context as const — the strike's NP / LV
// bookkeeping writes it, as the fire tick's context does. The tick-boundary
// works-dressing queue is World-owned and not reachable from here: a strike
// from an executor records no dressing (documented reduction).
static FireContext strike_context(const OrderWorldContext& w) {
    FireContext fc = cascade_context(w);
    fc.econ = const_cast<data::EconState*>(w.econ);
    fc.economy = w.economy;
    fc.telemetry = w.telemetry;
    fc.telegrams = w.telegrams;
    return fc;
}

// The cascade with a PERSON victim a3 (class byte = raw_tag, the walk
// centred on his cell): the kill exec's 200 once the target is dead (0x4D6E40
// ph2 @0x4D78C0; its class-15 arm @0x4D71D8), the assault exec's 100 at ph5
// (0x4D6060 @0x4D6DC4; its class-15 arm @0x4D63D0) and the mission debrief's
// 50 on a target still alive (0x49B700 case 0x1A -> 0x4D79E0, case 0x18 ->
// 0x4D7AD0; settled when the order completes - the kidnap-debrief
// convention). The walk radius rides the order's bit2 (@0x4DE792).
static void person_cascade(const OrderWorldContext& w, int perp_gang, int a2,
                           const Entity& victim, const Order& o) {
    FireSystem::CascadeVictim v;
    v.cls = victim.raw_tag;
    v.gang = victim.gang;
    v.fine_col = victim.fine_col;
    v.fine_row = victim.fine_row;
    if (w.store) {   // The person arm's attitude bytes
        const auto& all = w.store->all();
        if (!all.empty() && &victim >= all.data() &&
            &victim < all.data() + all.size())
            v.person_index1 = static_cast<std::uint32_t>(&victim - all.data()) + 1;
    }
    FireSystem::violence_cascade(cascade_context(w), perp_gang, a2, v,
                                 (o.flags & kOrderAreaSmall) != 0);
}

// The racket-owner setter (cell vt+0xB4 = 0x526570): the 0x4DD9C0 extort
// success write-back and the 0x4DE030 keeper arm share it - a
// teardown of the old owner (vt+0x98: its knownness bit drops, the ONLY
// clear path) and an install of the new one (vt+0x94 reveal, on this cell
// only). 0x526570 reveals nothing else; the block-centre reveal
// (@0x5260EA-0x526167) is 0x525710's case-30 arm, a class-30 command
// installed as the cell's occupier (vt+0xAC), not the racket setter. Staging
// kept unchanged from the extort lane: the 0x690E80 spiral-claim
// plant of the new owner's claim on an UNCLAIMED block (the
// setter itself steps the claim byte block+0x6A+g, -1 for the old owner
// @0x5265E4 and +1 for the new @0x52682A - CityGrid::step_block_claim; the
// plant then finds the block claimed), and the protection tier byte block+0x79+g (stock default 2
// "Normal") stamped as the cell's racket level
// (the weekly demand re-accrual and the W19-8 attitude drift key on it).
// The only runtime writers of block+0x68 are the raid (0x4D2250
// @0x4D2791, -16), the smash (0x4D3290, -8) and the torch (0x4D3AB0 @0x4D3ECD,
// -16), floored at 0, on the block of the order's site. Retail's Land Value
// Reductions table (city+0xA05..) has no reader. The recode's land value lives
// on the block's 25 cells.
static void block_land_value_drop(CityGrid& grid, std::uint32_t col, std::uint32_t row,
                                  int drop) {
    const std::uint32_t bc = col / 5u, br = row / 5u;
    for (std::uint32_t sc = 0; sc < 5; ++sc)
        for (std::uint32_t sr = 0; sr < 5; ++sr) {
            Cell* b = grid.at_mutable(bc * 5 + sc, br * 5 + sr);
            if (!b) continue;
            b->land_value = static_cast<std::uint8_t>(
                b->land_value >= drop ? b->land_value - drop : 0);
        }
}

// (NIBBLES-40): the actor's gang pointer +0x74 is the local command (city+0x210,
// the human): the gate of the +0x40 nibble writes of 0x4DD9C0 / 0x4CD730 / 0x4DE030.
static bool gang_is_local(const OrderWorldContext& w, int g) {
    return w.gangs && g >= 0 && static_cast<std::size_t>(g) < w.gangs->size() &&
           (*w.gangs)[static_cast<std::size_t>(g)].human;
}
// 0x4DD9C0 L79-L80 / L142-L143 / L187-L188, 0x4CD730 L205-L207 / L234-L237: a refusal of
// the human's man marks the cell 1 when its nibble is 0 (a mark already there is kept).
static void mark_local_refusal(const OrderWorldContext& w, Cell& c, int g) {
    if (gang_is_local(w, g) && gang_nibble(c, g) == 0) set_gang_nibble(c, g, 1);
}

static void install_racket(const OrderWorldContext& w, Cell& c, int g,
                           const char* how) {
    if (!w.grid || g < 0 || g > 3) return;
    if (c.racket_gang >= 0 && c.racket_gang != g)
        conceal_cell_from_gang(c, c.racket_gang);
    if (c.racket_gang >= 0)   // The teardown arm's -1 (@0x5265E4)
        w.grid->step_block_claim(c.fine_col, c.fine_row, c.racket_gang, -1);
    w.grid->step_block_claim(c.fine_col, c.fine_row, g, +1);   // @0x52682A
    c.racket_gang = static_cast<std::int8_t>(g);
    set_gang_nibble(c, g, 0);   // Y3: 0x526570 L167, vt+0xA4(the new owner, 0)
    c.known_mask |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
    if (w.telemetry) {
        w.telemetry->count_racket();
        sim_log("racket: g%d %s business at (%u,%u)", g, how, c.fine_col,
                c.fine_row);
    }
    {
        const std::uint32_t bc = c.fine_col / 5u, br = c.fine_row / 5u;
        if (auto* claims = w.grid->block_claims_mutable(bc, br)) {
            bool unclaimed = true;
            for (int k = 0; k < 4; ++k)
                if ((*claims)[static_cast<std::size_t>(k)] > 0) unclaimed = false;
            if (unclaimed) (*claims)[static_cast<std::size_t>(g)] = 1;
        }
    }
    const auto* tiers = w.grid->block_prot_levels(c.fine_col / 5u, c.fine_row / 5u);
    c.racket_level = (tiers && (*tiers)[static_cast<std::size_t>(g)] > 0)
                         ? (*tiers)[static_cast<std::size_t>(g)]
                         : 2;
}

bool OrderSystem::execute_extort(std::size_t perp_index, EntityStore& entities,
                                 const Order& o, IRng& rng) {
    Entity& e = entities.all_mutable()[perp_index];
    if (!world_.grid || e.gang < 0) return false;
    Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (!c0) return false;
    Cell* c = c0;
    if (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF)
        c = world_.grid->at_mutable(c0->master_col, c0->master_row);
    if (!c || !c->is_business()) return false;
    // S36 (d): 0x4DD9C0's occupant tests come before every other arm. No vt+0xA8
    // occupier (@0x4DDA0F / 0x4DDA15), or one whose +0x24 & 0x38000000 is set (@0x4DDA1B /
    // 0x4DDA24), returns 0 at 0x4DE023: no flag, no attitude write. The recode's occupier is
    // cell_occupier's class. A class-15 keeper has no life state of his own (the blast that
    // kills him clears Cell::occupied); a dead tag-28 front reads as his gang's host (class
    // 30), which the gang-run test below refuses as retail's vt+0x58 arm does.
    if (cell_occupier(*c, entities).cls == 0) return false;
    const int g = e.gang;
    if (c->racket_gang == g) return false;   // already ours
    if (c->runner_gang >= 0) return false;   // gang-RUN business: only re-mark (§6.2)

    // Intimidation skill from the HOODREC skill array (+0xB2).
    const int intimidation = e.intimidation;
    if (c->racket_gang >= 0) {
        // Rival-held: territory + fear contest gate (spec §6.2):
        // res(me) + claims(them) + 20 < res(them) + claims(me).
        const int me = occupier_resistance(*c, g);
        const int them = occupier_resistance(*c, c->racket_gang);
        const int my_claims = world_.grid->claimed_blocks(g);
        const int their_claims = world_.grid->claimed_blocks(c->racket_gang);
        if (!(me + their_claims + 20 < them + my_claims)) {
            mark_local_refusal(world_, *c, g);   // Y3: 0x4DD9C0 L142-L143
            return false;
        }
    }
    const int resistance = occupier_resistance(*c, g);
    if (resistance >= intimidation + 108) {
        mark_local_refusal(world_, *c, g);   // Y3: 0x4DD9C0 L79-L80 / L187-L188
        // Roll failed: the attempt is discovered — the extortion crime files
        // only when the occupier's channel toward this gang runs hot
        // (sub_407BBC > 200 on the 0x4DD9C0 fail path; occ_hostility proxies
        // the tag-15 +0x20 channel, matching the collect exec's crime gate).
        // S40: a filed crime marks the keeper for the gang (0x4DD9C0 L101 / L209,
        // 0x5A4780 on the occupier after the vt+0x144 filing).
        if (c->occ_hostility[g] > 200 && world_.justice &&
            world_.justice->file_tipped_crime(static_cast<int>(OrderKind::ExtortBusiness),
                                              entities, perp_index, 0, c->fine_col,
                                              c->fine_row, world_.grid, rng) != 0)
            c->occ_tip_marks |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
        return false;
    }
    // Muscling a rival's racket away books NO hostility — the
    // extort exec 0x4DD9C0 makes no 0x40524A call (audit) and the
    // retail +0x52C window has no writer (the old echo was invented).
    // The racket-owner write-back (cell vt+0xB4 @0x4DDB2B / @0x4DDDC4):
    // teardown + install, the spiral-claim plant and the tier stamp.
    // Y3: the human's win writes vt+0xA4(g, 0) first (0x4DD9C0 L108-L109 / L166-L167); the
    // setter's own write (0x526570 L167) follows in install_racket for any gang.
    if (gang_is_local(world_, g)) set_gang_nibble(*c, g, 0);
    install_racket(world_, *c, g, "extorted");
    // Demand write: the weekly racket word (vtbl+0x138 max-update,
    // Protection x tier / 2 — 0x4C9820/0x4DD9C0). NOTE the old build also
    // stamped the 0x627F90 "value·m·skill·roll/63000" pot here — that
    // formula is the CONSTRUCTION-WORKS repair bill (17_lot_dev headline
    // fix), an expense pool, not extortion income; it now lives with the
    // fire/bomb damage path in execute_sabotage.
    int protection = 20;
    if (world_.econ && c->biz_kind < world_.econ->records.size())
        protection = world_.econ->records[c->biz_kind].protection;
    const auto demand =
        static_cast<std::uint32_t>(protection * c->racket_level / 2);
    if (demand > c->biz_prot_demand) c->biz_prot_demand = demand;
    // Initial shakedown (0x4DD9C0 lines 121-124): vtbl+0x114 mode 1 takes
    // the just-stamped DEMAND word, mode 2 the BACKLOG — each all-or-nothing
    // against the till (0x626EE0: a till short of the demand books the
    // demand into the backlog instead and pays nothing; the backlog lane
    // then can never cover) — NOT the whole till (the same
    // lane semantics as the collect exec, minus the original's -1 fold).
    {
        std::int64_t take = 0;
        const auto want = static_cast<std::int32_t>(c->biz_prot_demand);
        if (want > c->biz_till) {
            c->biz_backlog = static_cast<std::uint16_t>(
                std::min<int>(0xFFFF, c->biz_backlog + want));
        } else {
            c->biz_till -= want;
            take += want;
            if (c->biz_backlog > 0 &&
                c->biz_till >= static_cast<std::int32_t>(c->biz_backlog)) {
                c->biz_till -= c->biz_backlog;
                take += c->biz_backlog;
                c->biz_backlog = 0;
            }
        }
        if (take > 0) e.till += static_cast<std::int32_t>(take);
        if (world_.telemetry && take > 0) world_.telemetry->count_shakedown(take);
    }
    // Attitude write-back: hostility -16, fear +16 (clamped).
    const int h = static_cast<int>(c->occ_hostility[g]) - 16;
    const int f = static_cast<int>(c->occ_fear[g]) + 16;
    c->occ_hostility[g] = static_cast<std::uint8_t>(h < 0 ? 0 : h);
    c->occ_fear[g] = static_cast<std::uint8_t>(f > 255 ? 255 : f);
    return true;
}

// (Single-cell demand collection was superseded by collect_block_sweep — the
// §4 phase-3 drain over the block's inner 3x3.)

// Kill order (0x1A, exec 0x4D6E40): the compiler pushes Tail mode 3 at
// assign; the exec machine is ph0 arm/route -> ph1 target-lost/LOS checks ->
// ph2 approach -> ph3 strike window (crime 26 on the confirm) -> ph4 done.
// Chase + cadence-released shots resolve via the ported fire formula;
// wound class 3/4 kills the target. Indoors (KILL-PARTY-PICKUP): the entry
// 0x665A90 with the hunter's party, then kOrderPhaseKillStrike (retail's
// phase 4) strikes on the holder's next exec.
bool OrderSystem::execute_kill(Slot& s, Entity& e, Order& o,
                               MovementSystem& movement, EntityStore& entities,
                               IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    // Target-gone split (retail 0x4D6E40 ph1 target-lost arms +
    // the Die-goal case 4): a DEAD target completes the kill honestly
    // (the goal is met, whoever landed it); a target merely LOST to the
    // map (custody, aboard, unresolvable) is the exec's Msg_OrderFailed
    // arm — the recode reported "completed" over a live target. Runs
    // BEFORE the tables gate: the split needs no combat model.
    if (!target) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(4);
        return true;
    }
    // KILL-PARTY-PICKUP (capture C30): phase 4 of 0x4D6E40's person arm, set
    // before the entry 0x665A90 (by the intruder, or carried by the copy 0x4C8450 gave
    // the man who took his order): the strike on the target, with no test of where he
    // is or whether he still stands (@0x4D7947: 0x4E0220, then phase 2).
    if (o.phase() == kOrderPhaseKillStrike)
        return kill_strike(s, e, o, *target, ti1, entities, rng);
    // BURNING-STRIKE: 0x4D6E40 phase 1, person arm (L294-L316): a target whose
    // state & 0x38000000 is set ends the order (the done bit); Msg_OrderFailed (0x40818E)
    // goes out unless that state is the dead 0x10000000 or the falling 0x08000000 (L316).
    // A burning target (0x20000000) is not dead: the order fails, as a held one does
    // below; it no longer completes as over a body.
    if (!target->alive && !target->burning) {
        o.set_phase(4);
        return true;   // dead: complete (Die-goal reaction case 4)
    }
    if (target->burning) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(4);
        return true;   // burning (state 0x20000000): failed
    }
    // S39 (fix39): a target riding a car is not lost. Boarding (goal 10 phase 1) only detaches
    // the rider from his cell chain (0x712810: no limbo append, no state change), so
    // his +0x24 keeps clear of the 0x38000000 dead / held mask that the pursuit goal 0x5DF4C0
    // tests on its target before it gives up (the head of its kind switch: the re-lookup by
    // id 0x4022FC, then the goal's end), and 0x4D6E40 itself tests only that a target is set
    // (order +0x1C). The hunter
    // keeps the order and works from the rider's last cell. The recode failed the Kill as
    // soon as its target boarded.
    if (target->custody) {   // merge 35: held fails even aboard (a car's hidden driver)
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(4);
        return true;   // alive but unreachable (custody): failed
    }
    // CHOICE (test-only): a tables-less world completes a Kill at once and settles
    // it; the app never runs tables-less (game/session.cpp wires the hit tables).
    if (!world_.combat) return true;   // no tables: complete
    if (o.phase() == 0) {
        // 0x4D6E40 phase 0 (04D/004D6E40.txt L229-291; disasm
        // 0x4D72D0 `mov al,[edi+0C4h]`, 12-case table 0x4D72E7): weapon
        // codes 1/2/3/9/10 shoot; 0, 4-8, 11 and default retype the order
        // `order+0x10 = 0x18` (AssaultPerson, 0x4D73F2) — a Kill without a
        // gun becomes an Assault. Police executors carry their gun in the
        // stat quartet instead (shooter_kit).
        if (!is_police_tag(e) && !is_gun_code(e.weapon)) {
            o.kind = OrderKind::AssaultPerson;
            o.set_phase(0);
            s.wait_ticks = 0;
            return false;   // the assault exec runs from the next tick
        }
        s.wait_ticks = 0;   // fresh hunt: reset the doorstep budget
        o.set_phase(1);     // ph0: Tail re-armed, hunting
    }
    // The goal's search phase runs ahead of the street / indoor
    // split. Retail's phase 1 reacts to the gang's sighting and to standing in his cell
    // only; the man stepping out of doors does not end it.
    if (o.phase() == kOrderPhaseKillSearch)
        return kill_search(s, e, o, *target, movement, entities);
    // ph1 interior branch: a target holed up INSIDE a building resolves
    // through the enter-building ambush machine (0x665A90)
    // instead of free-completing at the door — the recode gap (7.20) that
    // made every AI Attack-GL boss kill fizzle silently.
    // Walk to the doorstep (pavement anchor), then run the intruder-vs-
    // defenders resolution. A doorstep that never comes (sealed interior)
    // falls back to the original's approach-fail completion.
    if (!movement.walkable(target->fine_col, target->fine_row)) {
        // Who may walk in. 0x4D6E40 phase 1 (L293-L356)
        // takes this branch only when the target's cell is type 1..11
        // (0x6064C0) AND is the hunter's own cell, and the pursuit goal 6
        // (0x5DE990 L121-L216) brings him to an indoor man's cell at once only
        // when (0x5DF4C0 L191-L219 the same: the twin a gang hunter runs)
        //   (i)   the hunter is police or of no gang (the `v45 == 15` arm), or
        //         the target is no gang person (0x712D30: class outside 26..31);
        //   (ii)  the target is class 30, his gang's leader;
        //   (iii) the target is class 28 with +0x150 bit 0, a building's
        //         occupier (the recode's stationed runner of his cell);
        //   (iv)  the target is gangless and not class 29;
        //   (v)   one of the hunter's gang slotted him within the last 166
        //         person ticks (person +0x5C + gang = Entity::seen_cooldown,
        //         written at the same store 0x6F66E0 -> vt+0x98).
        // Any other gang person (an accountant, a lawyer, a lieutenant, a hood
        // who keeps indoors) puts the goal in its search phase (L205-L216),
        // which kill_search ports: bar to bar (0x4E2130 ->
        // 0x60B950, type-3 cells whose vt+0x12C is 57 or 91), asking about him
        // there (0x4E1F00); a lead, the gang's sighting or standing in his cell
        // moves it to phase 2. The test runs here once, at entry, as phase 0
        // runs it. The walk once granted stands (phase 2), as retail's goal
        // keeps the cell it stored; a hunter who has had the man in range and
        // sight on the street (phases 2 / 3 below, retail's order +0x20 > 0)
        // follows him in. Before, any hunter walked to any indoor man's doorstep
        // and fought the house: task 58's weekly Kill on the accountant cost an
        // idle human's HQ four to twenty men where retail's three runs lose
        // one in eleven gang-weeks, and a gang's Kill on its own accountant or
        // lawyer (retail plants both: 0x73ED70, 0x73F0F0 have no self test)
        // landed, where retail's accountants stand to week 12.
        if (o.phase() == 1) {
            // (2) (.3, S35.1): 0x5DF4C0 L123-L135 (0x5DE990 L121-L137 the
            // same) runs ahead of the phase switch on every call: a hunter whose cell is the
            // man's cell (+4 / +6 against the man's +4 / +6) in a building (0x4080C6 =
            // 0x6064C0) sets the goal's phase 4 at once, whatever the walk-in cases say. C15
            // saw it: g2's hunter 19296 started in his accountant's own HQ cell, the goal went
            // to phase 4 on its first call and the executor ran 1 -> 3 -> 4 -> 2 -> 3, done.
            // The recode's phase 2 meets him there (chase_target's range 0) and resolves the
            // entry.
            const bool same_cell = e.fine_col == target->fine_col &&
                                   e.fine_row == target->fine_row;
            bool straight = is_police_tag(e) || e.gang < 0;
            if (target->raw_tag < 26 || target->raw_tag > 31) straight = true;
            if (target->raw_tag == 30 ||
                (world_.gang_command && target->gang >= 0 && target->gang < 4 &&
                 (*world_.gang_command)[static_cast<std::size_t>(target->gang)] == ti1))
                straight = true;
            if (target->raw_tag == 28 && world_.grid) {
                const Cell* c = world_.grid->at(target->fine_col, target->fine_row);
                if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                    c = world_.grid->at(c->master_col, c->master_row);
                if (c && c->runner_entity == ti1) straight = true;
            }
            if (target->gang < 0 && target->raw_tag != 29) straight = true;
            if (e.gang >= 0 && e.gang < 4 &&
                target->seen_cooldown[static_cast<std::size_t>(e.gang)] != 0)
                straight = true;
            if (same_cell && !straight)
                sim_log("kill: g%d #%zu walks in from #%u's own cell (%u,%u) (0x5DF4C0 L123-L135)",
                        e.gang, s.entity_index, ti1, static_cast<unsigned>(e.fine_col),
                        static_cast<unsigned>(e.fine_row));
            straight = straight || same_cell;
            if (!straight) {
                sim_log("kill: g%d #%zu searches for tag-%u #%u (0x5DF4C0 phase 1)", e.gang,
                        s.entity_index, static_cast<unsigned>(target->raw_tag), ti1);
                // Phase 1, the search (L215). It never ends by itself: the
                // weekly reset 0x460300 L63-L67 deletes the order unreported (S18 /
                // C9: World::run_weekly_crew_morale clears the queue), so the debrief
                // 0x49B700 never reaches its 0x1A arm. No feedback here.
                o.set_phase(kOrderPhaseKillSearch);
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                s.chase_col = s.chase_row = 0xFFFF;   // no walk point yet
                return false;
            }
            o.set_phase(2);
        }
        if (!chase_target(s, e, *target, movement, 2)) {
            // A live walk leg never times out; only STALLED ticks count
            // (no path to any doorstep = sealed interior) — then the
            // original's approach-fail completion (0x4D6E40 Msg path).
            const bool stalled =
                !s.leg_active || movement.goto_done(s.entity_index);
            if (stalled && ++s.wait_ticks > 600) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                o.set_phase(4);
                return true;
            }
            return false;   // still walking in
        }
        // KILL-PARTY-PICKUP: 0x4D6E40 phase 3 (@0x4D7930) sets phase 4, then enters.
        o.set_phase(kOrderPhaseKillStrike);
        return resolve_enter_building(s, e, o, *target, entities, rng);
    }

    // Weapon kit (police stat weapon / armory pick): shots release whenever
    // the target is in hit-table range WITH line of sight — the original's
    // shoot phase fires first, THEN moves closer when range > chaseRange
    // (spec §3.3 step 4; Shoot ph0 drops/holds on LOS fail @0x6F22D0
    // ln 732-737 — the recode keeps pursuing instead, closing until the
    // ray clears).
    const ShooterKit kit = shooter_kit(e);
    const int chase_range = kit.chase;
    const int table_range = 7;
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                  target->fine_col, target->fine_row,
                                  target->sub_x, target->sub_y);
    const bool los = los_between(e, *target);
    if (range <= table_range && los) {
        o.set_phase(3);   // strike window
        if (cooling(s.fire_cooldown)) {
            // cadence counter still running (steps by tickScale)
        } else {
            s.fire_cooldown = static_cast<std::uint8_t>(kit.cadence);
            if (release_shot(s, e, kit, *target, ti1, entities, rng)) {
                movement.cancel_goto(s.entity_index);
                // The strike killed him — ph2's dead check runs the
                // cascade at 200 (@0x4D78C0).
                person_cascade(world_, e.gang, 200, *target, o);
                o.set_phase(4);   // kill confirmed — complete
                return true;
            }
        }
    }
    if (range > chase_range || !los) {
        if (o.phase() == 3) o.set_phase(2);   // target broke off: re-approach
        // Pursue: (re)path toward the target's cell (or its pavement anchor
        // when the target is inside a building). Re-plan when the target has
        // drifted >= 2 cells from the leg's goal (tail_goal periodic re-eval).
        const int drift =
            std::max(std::abs(static_cast<int>(target->fine_col) - s.chase_col),
                     std::abs(static_cast<int>(target->fine_row) - s.chase_row));
        // The walk to him gave up (eight failed plans, MovementSystem::
        // pick_directed_step: no route to where he stands): the approach fails
        // and the order ends, as the interior branch above does (0x4D6E40's
        // approach-fail completion). Without this the leg was ordered again
        // every time it gave up: the Kill never ended on a man who could not
        // be reached, and each such hunter spent a walker's plan every tick,
        // so the men behind him in agent order never moved.
        if (s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index)) {
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            o.set_phase(4);
            return true;
        }
        if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
            int tc = target->fine_col, tr = target->fine_row;
            if (!movement.walkable(tc, tr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius) {
                    for (int dy = -radius; dy <= radius && !found; ++dy) {
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            const int mm = std::max(dx < 0 ? -dx : dx,
                                                    dy < 0 ? -dy : dy);
                            if (mm != radius) continue;
                            if (movement.walkable(target->fine_col + dx,
                                                  target->fine_row + dy)) {
                                tc = target->fine_col + dx;
                                tr = target->fine_row + dy;
                                found = true;
                            }
                        }
                    }
                }
                if (!found) return false;   // sealed; keep waiting
                // S39: Kill's goal 6 routes to him through 0x407068 = 0x564060
                // (0x5DF4C0): a built cell's door point (walk_to_door).
                walk_to_door(movement, target->fine_col, target->fine_row, tc, tr);
            }
            movement.ensure_agent(s.entity_index);
            if (!movement.order_goto(s.entity_index, tc, tr))
                return true;   // shooter cannot move (indoors, sealed)
            // S32 (.4): the pursuit runs. Kill's goal 6 walks to the target with
            // speed byte 1 (Run): 0x5DF4C0 L215 / L241 / L257 / L274 / L298 / L310 / L326 / L333
            // / L479 pass 1 to 0x407068 = 0x564060, which hands it to 0x565120 as the Walk
            // goals' +0x10 speed byte (L135, L194, L256, L315); its twin 0x5DE990 calls
            // 0x5E03A0(pos, 1) -> 0x407068(..., 1, 0). Only 0x5DF4C0 L155 (back from mode 4)
            // walks.
            movement.set_run(s.entity_index, true);
            s.leg_active = true;
            s.chase_col = target->fine_col;
            s.chase_row = target->fine_row;
        }
    } else {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
    }
    return false;
}

// Enter-building ambush resolver — 0x665A90, re-read
// against the disassembly for review (2026-11):
//  * Entry power E (v100): the object at the order position (vt+0x20)
//    is a kind-2 illegal premises -> 125 when its +0x54 type is 10, else
//    115; ANY other cell (businesses included) -> 105. Then
//    E -= max(+0xB0 over the attacking side) - 32 (the max starts at 0).
//    +0xB0 is the recode's `stealth`.
//  * KILL-PARTY-PICKUP (capture C30): the attacking
//    side is the intruder (0x40385F on him, since his +0x54 order is set)
//    and then each live man of his +0x114 list in list order (state &
//    0x38000000 == 0, the walk ahead of LABEL_40) - his party fights too.
//  * Defenders = occupants of the order position (plus, for a kind-2
//    premises, of its +0x56 front tile — v108.rem = 2 positions). Police
//    17-20 join only on a VIOLENT intruder order (v105: current kind in
//    0x14/0x15/0x18-0x1C). Rival gangsters 28/29/31 (another gang; the
//    recode's 0xFF hires ride with them — tags 26/27/30 never defend)
//    join when the order is violent OR their 0x5A4400 resistance toward
//    the intruder's gang (ecx = the DEFENDER, @0x66615C) clears the
//    stance table {Alliance 240, Peace 200, Cease-fire 200 / 50 when the
//    intruder's block is the defender gang's turf (0x411D30 on gang
//    +0x54C), Aggression 50, War 0}; a gangless 28/31 joins on
//    resistance > 200, a gangless 29 never (@0x666173).
//  * The fight (LABEL_142 on): the head attacker against the head
//    defender until a list empties; atk = the head ATTACKER's +0xB3
//    (firearms), def = police +0x71 / gangster +0xB3;
//    `atk > rand(0) % max(1, def*E/100 + atk)` (@0x666429..0x66644F) ->
//    the DEFENDER falls (vt+0x30), else the ATTACKER does. After a fall
//    the list is walked: dead men leave it, and a man re-made (state 3,
//    a hood promoted by a head's vt+0x30) is looked up by id (0x4022FC)
//    and appended at its end. A head who falls (class 31 0x496FF0, class
//    28 0x4C7700) hands his order and team to his first live man
//    (hand_over_team). The intruder's phase 3 set phase 4 before the call
//    (@0x4D7930), so whoever holds the order when the fight ends strikes on
//    his next exec (0x4D6E40 phase 4, @0x4D794F); this resolver no longer
//    strikes (execute_kill's kOrderPhaseKillStrike arm, kill_strike).
// Recode reductions (documented): defenders resolve by building
// footprint (master cell) and are listed in entity-store order; the recode
// carries no person attitude bytes, so the non-violent arm's resistance
// reads the building master's occupier channel; the police squad-list
// expansion (18/20 +0x98/+0x94) and the +0x88 squad-member skip are not
// modeled (in-footprint police join individually). The resolver's only
// caller is the Kill executor (always violent). The fight-smoke emitter
// (0x672540, count = rounds) is the visual layer — not staged here.
bool OrderSystem::resolve_enter_building(Slot& s, Entity& e, Order& o,
                                         Entity& target,
                                         EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    const auto master_of = [&](std::uint16_t c, std::uint16_t r,
                               std::uint16_t& mc, std::uint16_t& mr) {
        mc = c;
        mr = r;
        if (!world_.grid) return;
        const Cell* cell = world_.grid->at(c, r);
        if (cell && cell->master_col != 0xFFFF) {
            mc = cell->master_col;
            mr = cell->master_row;
        }
    };
    // Building anchor: the target cell's master resolution.
    std::uint16_t mcol, mrow;
    master_of(target.fine_col, target.fine_row, mcol, mrow);
    const Cell* master = world_.grid ? world_.grid->at(mcol, mrow) : nullptr;
    // Kind-2 premises object at the order position. Baked type-2 cells are
    // exactly retail's kind-2 slot objects; a runtime SetUpBusiness
    // install rides on its front business cell in the recode (retail
    // allocates a separate kind-2 slot), so a
    // premises-carrying master counts too. Type 4 (the 0x7C derived slot
    // class) is not kind 2.
    const bool kind2 =
        master && (master->type == 2 ||
                   (master->premises.has_value() && master->type != 4));
    int entry = 105;
    if (kind2)
        entry = (master->premises && master->premises->ill_type == 10) ? 125
                                                                      : 115;
    // KILL-PARTY-PICKUP: the attacking list (0x40385F): the intruder, then
    // his live +0x114 men in list order.
    std::vector<std::size_t> attackers;
    attackers.push_back(s.entity_index);
    int stealth_max = e.stealth;
    for (const std::uint32_t m1 : e.squad) {
        if (m1 == 0 || m1 > all.size() || m1 - 1 == s.entity_index) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive || m.custody || m.arrested) continue;
        if (std::find(attackers.begin(), attackers.end(), m1 - 1) != attackers.end())
            continue;
        attackers.push_back(m1 - 1);
        stealth_max = std::max(stealth_max, static_cast<int>(m.stealth));
    }
    // Notoriety: E -= max(stealth over the attacking side) - 32.
    entry -= stealth_max - 32;
    // Second defender position: the premises' front tile (+0x56).
    bool has_front = false;
    std::uint16_t fcol = 0, frow = 0;
    if (kind2 && master->premises && master->premises->tile_col != 0xFFFF) {
        master_of(master->premises->tile_col, master->premises->tile_row,
                  fcol, frow);
        has_front = fcol != mcol || frow != mrow;
    }
    // v105: the intruder's current order is violent.
    const auto k = static_cast<std::uint8_t>(o.kind);
    const bool violent = k == 0x14 || k == 0x15 || (k >= 0x18 && k <= 0x1C);
    const int atk_gang = e.gang;

    // The defending list (the collector between LABEL_40 and LABEL_142).
    const auto defends = [&](std::size_t i) {
        const Entity& d = all[i];
        if (d.kind != EntityKind::Person) return false;
        if (std::find(attackers.begin(), attackers.end(), i) != attackers.end())
            return false;
        // RAID-RECLASS stage 3: 0x665A90 tests the defenders' life state
        // (+0x24 & 0x38000000) alone; a command held standing defends.
        if (!d.alive || !d.on_map() || d.custody || (d.arrested && !d.held_standing))
            return false;
        std::uint16_t ac, ar;
        master_of(d.fine_col, d.fine_row, ac, ar);
        const bool inside = (ac == mcol && ar == mrow) ||
                            (has_front && ac == fcol && ar == frow);
        if (!inside) return false;   // not at either defended position
        if (is_police_tag(d)) return violent;   // police: v105 only
        if (d.raw_tag != 28 && d.raw_tag != 29 && d.raw_tag != 31 &&
            d.source_section != 0xFF)
            return false;   // civilians/specialists never defend (0x665A90)
        // Own side: the literal gang-code compare (@0x6660BA).
        if (d.gang == atk_gang) return false;
        // The collector takes classes 0x1C / 0x1D / 0x1F only: a gang's leader
        // is its class-30 command object and never defends. The recode spawns
        // him with tag 31 (the s6-9 stream's kind-30 record), so he is named
        // here.
        if (world_.gang_command && d.gang >= 0 && d.gang < 4 &&
            (*world_.gang_command)[static_cast<std::size_t>(d.gang)] == i + 1)
            return false;
        if (violent) return true;
        // Resistance toward the intruder's gang (proxy: the
        // building master's occupier channel, neutral 128).
        int resistance = 128;
        if (master && atk_gang >= 0 && atk_gang < 4)
            resistance =
                (static_cast<int>(master->occ_hostility[static_cast<std::size_t>(atk_gang)]) -
                 static_cast<int>(master->occ_fear[static_cast<std::size_t>(atk_gang)]) +
                 256) >>
                1;
        if (d.gang < 0 || !world_.gangs ||
            static_cast<std::size_t>(d.gang) >= world_.gangs->size())
            return d.raw_tag != 29 && resistance > 200;
        if (atk_gang < 0 || atk_gang >= 4) return false;
        const GangDef& dg = (*world_.gangs)[static_cast<std::size_t>(d.gang)];
        const std::uint8_t st = dg.stance[static_cast<std::size_t>(atk_gang)];
        // Cease-fire: 50 when the INTRUDER stands on the
        // defender gang's turf (0x411D30 on its +0x54C
        // own-territory block bitmap = block claim > 0).
        bool on_turf = false;
        if (world_.grid && d.gang < 4)
            if (const auto* bc = world_.grid->block_claims(e.fine_col / 5u, e.fine_row / 5u))
                on_turf = (*bc)[static_cast<std::size_t>(d.gang)] > 0;
        const int threshold = st == kStanceAlliance     ? 240
                              : st == kStancePeace      ? 200
                              : st == kStanceCeaseFire  ? (on_turf ? 50 : 200)
                              : st == kStanceAggression ? 50
                                                        : 0;   // War
        return resistance > threshold;
    };
    std::vector<std::size_t> defenders;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (defends(i)) defenders.push_back(i);
    // A man re-made by a head's vt+0x30 (a hood promoted: state 3 on the old
    // record) is found again by id and goes to the end of his list.
    const auto requeue = [](std::vector<std::size_t>& list, std::size_t i) {
        const auto it = std::find(list.begin(), list.end(), i);
        if (it == list.end()) return;
        list.erase(it);
        list.push_back(i);
    };

    std::size_t holder = s.entity_index;   // who holds the order now
    int rounds = 0;   // v103 (++ per head-vs-head round)
    while (!attackers.empty() && !defenders.empty()) {
        const std::size_t ai = attackers.front();
        const std::size_t di = defenders.front();
        Entity& a = all[ai];
        Entity& d = all[di];
        const int atk_skill = a.firearms;   // the head attacker's +0xB3
        const int def_skill = is_police_tag(d) ? static_cast<int>(d.police_stats[1])   // +0x71
                                               : static_cast<int>(d.firearms);         // +0xB3
        // The fight roll: the head attacker's firearms against the pooled
        // denominator — a win drops the defender, a loss the attacker.
        int denom = def_skill * entry / 100 + atk_skill;
        if (denom <= 0) denom = 1;
        ++rounds;
        const int roll = static_cast<int>(
            rng.next_u32() % static_cast<std::uint32_t>(denom));
        if (!(atk_skill > roll)) {
            a.alive = false;   // the ambush takes the attacker
            a.action = 13;
            attackers.erase(attackers.begin());
            if (world_.telemetry) {
                world_.telemetry->count_kill(static_cast<std::uint32_t>(ai) + 1);
                sim_log("kill: g%d tag-%u (%u) ambushed entering (%u,%u) — "
                        "defender g%d tag-%u (%u); atk %d def %d E %d, src %u",
                        atk_gang, a.raw_tag, static_cast<unsigned>(ai) + 1u, mcol, mrow,
                        d.gang, d.raw_tag, static_cast<unsigned>(di) + 1u, atk_skill,
                        def_skill, entry, static_cast<unsigned>(a.source_section));
            }
            // KILL-CREDIT: no credit and no +33 here - 0x665A90 makes no
            // 0x40524A / 0x6DF6E0 call (.2).
            telegram_event(TelegramKind::Dead, static_cast<std::uint32_t>(ai) + 1);
            bool promoted = false;
            const std::size_t heir = hand_over_team(ai, entities, &promoted);
            if (heir != SIZE_MAX) {
                if (ai == holder) holder = heir;
                if (promoted) requeue(attackers, heir);
            }
        } else {
            d.alive = false;   // the defender falls in the entry fight
            d.action = 13;
            defenders.erase(defenders.begin());
            if (world_.telemetry) {
                world_.telemetry->count_kill(static_cast<std::uint32_t>(di) + 1);
                sim_log("kill: g%d tag-%u (%u) cut down defender g%d tag-%u (%u) at "
                        "(%u,%u); atk %d def %d E %d, src %u",
                        atk_gang, a.raw_tag, static_cast<unsigned>(ai) + 1u, d.gang,
                        d.raw_tag, static_cast<unsigned>(di) + 1u, mcol, mrow, atk_skill,
                        def_skill, entry, static_cast<unsigned>(a.source_section));
            }
            telegram_event(TelegramKind::Dead, static_cast<std::uint32_t>(di) + 1);
            bool promoted = false;
            const std::size_t heir = hand_over_team(di, entities, &promoted);
            if (heir != SIZE_MAX && promoted) requeue(defenders, heir);
        }
    }
    // A fight with any round spawns the 0x672540 emitter (count =
    // rounds) into city+0x184 at the order position (@LABEL_271); the
    // 0x6725A0 stepper voices it (step_fight_emitters).
    if (rounds > 0) add_fight_emitter(rounds, target.fine_col, target.fine_row,
                                      target.sub_x, target.sub_y);
    if (!e.alive) {
        // The intruder fell: his order ends with him. A man of his who took it
        // over (0x4C8450's copy, at the strike phase) strikes on his own exec.
        if (holder != s.entity_index)
            sim_log("kill: g%d (%u) holds the order of fallen (%u) at the strike phase "
                    "(0x665A90 -> 0x496FF0 / 0x4C7700 -> 0x4C8450)",
                    atk_gang, static_cast<unsigned>(holder) + 1u,
                    static_cast<unsigned>(s.entity_index) + 1u);
        o.set_phase(4);
        return true;
    }
    // The intruder outlived every defender (or none joined): he strikes on
    // his next exec (0x4D6E40 phase 4).
    return false;
}

// KILL-PARTY-PICKUP (capture C30): a head's fall hands
// his order and his team on - the team arm of the class-31 vt+0x30 0x496FF0
// and of the class-28 0x4C7700. The first man of his +0x114 list with state &
// 0x38000000 == 0 is the heir; a hood (class 29) is re-made a class-28 head
// (0x4D9C20 / 0x6F8A70: class 28, +0xBC := 0; the recode keeps the entity, the
// meetings' re-class convention) and loses his own order. 0x4C8450 (@0x49749B,
// ecx = the heir) then copies the fallen head's current order over the heir's
// (0x567220: every field and the flag bits, the phase among them; a new order
// through 0x568CF0 when the heir has none; nothing when the head had none) and
// his pending list over the heir's (0x569660 on +0x88). Every other man of the
// list joins the heir's +0x114 with +0xBC := the heir (@0x497652 / @0x497661).
// The heir's own +0xBC is not written for a class-28 heir. Returns the heir's
// entity index, SIZE_MAX when there is none (the head had no live man; the dead
// men then go to his +0x1A0 pool, @0x49778C, which the recode does not keep).
// Not ported: the head's +0x154 group and his +0x68 seat object moving to the
// heir (the recode's riders are DrivingSystem's). Only the 0x665A90 port calls
// it: the recode's other death sites do not run a head's vt+0x30 yet.
std::size_t OrderSystem::hand_over_team(std::size_t dead_index, EntityStore& entities,
                                        bool* promoted) {
    auto& all = entities.all_mutable();
    if (promoted) *promoted = false;
    if (dead_index >= all.size()) return SIZE_MAX;
    Entity& head = all[dead_index];
    const auto head1 = static_cast<std::uint32_t>(dead_index) + 1;
    const int cls = person_class(head, head1, world_.gang_command);
    if (cls != 28 && cls != 31) return SIZE_MAX;
    std::size_t heir = SIZE_MAX;
    for (const std::uint32_t m1 : head.squad) {
        if (m1 == 0 || m1 > all.size() || m1 == head1) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive || m.custody || m.arrested) continue;
        heir = m1 - 1;
        break;
    }
    if (heir == SIZE_MAX) return SIZE_MAX;
    Entity& h = all[heir];
    const auto heir1 = static_cast<std::uint32_t>(heir) + 1;
    Slot* hs = slot_for(heir);
    const Slot* ds = slot_for(dead_index);
    if (h.raw_tag == 29) {   // 0x4D9C20: a hood becomes a class-28 head
        h.raw_tag = 28;
        h.type_index = 28;
        h.head_index1 = 0;
        if (promoted) *promoted = true;
        if (hs) reset_slot(*hs);   // the re-made record's +0x54 is deleted
    }
    if (hs) {
        std::optional<Order> cur;
        if (ds && ds->q.has_current()) cur = *ds->q.current();
        else if (hs->q.has_current()) cur = *hs->q.current();
        std::vector<Order> pend;
        if (ds)
            for (const Order& p : ds->q.pending()) pend.push_back(p);
        reset_slot(*hs);
        if (cur) hs->q.assign(*cur);
        for (const Order& p : pend) hs->q.assign(p);
    }
    // The team moves to the heir.
    const std::vector<std::uint32_t> men = std::move(head.squad);
    head.squad.clear();
    head.squad_released = false;
    for (const std::uint32_t m1 : men) {
        if (m1 == 0 || m1 > all.size() || m1 == heir1 || m1 == head1) continue;
        Entity& m = all[m1 - 1];
        m.squad_leader1 = heir1;
        m.head_index1 = heir1;
        if (std::find(h.squad.begin(), h.squad.end(), m1) == h.squad.end())
            h.squad.push_back(m1);
    }
    // The heir runs the order himself now (no longer a member); retail's gather
    // gate sits in the execs' phases 0 / 1 only, so a copy past them is not held
    // for the team (hold_for_squad's release).
    h.squad_leader1 = 0;
    h.squad_released = true;
    if (hs) hs->squad_gen = hs->q.generation();
    if (world_.telemetry)
        sim_log("kill: g%d tag-%u (%u) takes the order and team of fallen (%u) (%zu men; "
                "0x496FF0 / 0x4C7700 -> 0x4C8450)",
                h.gang, static_cast<unsigned>(h.raw_tag), static_cast<unsigned>(heir1),
                static_cast<unsigned>(head1), h.squad.size());
    return heir;
}

// KILL-PARTY-PICKUP: 0x4D6E40 phase 4 (person arm, @0x4D7947): the strike
// 0x4E0220 (thunk 0x408C2E) on the target wherever he is - the NoPlease bark
// rand % 3 + 45 at the striker, the target's vt+0x30, the crime report vt+0x144
// (0x4DB700), the ricochet - then phase 2 (@0x4D78C0): the target's state is
// set (dead, or already held), so the order is done and the cascade runs at 200
// (0x4DE430). The recode runs phase 2 in the same call, as the street arm does.
bool OrderSystem::kill_strike(Slot& s, Entity& e, Order& o, Entity& target,
                              std::uint32_t target_index1, EntityStore& entities,
                              IRng& rng) {
    const int atk_gang = e.gang;
    // Sound_PlayCombatOneShot cat 6 (ricochet 45) at the striker,
    // after the local-gang NoPlease bark rand%3+45.
    push_combat_cue(6, e, s.entity_index, /*bark=*/true);
    // BURNING-STRIKE: 0x4E0220 calls the target's vt+0x30 with no test of its
    // own (@0x4E0288), and every person Die takes a live or a burning man: the gate
    // `state & 0x38000000` is 0 or 0x20000000 (class 31 0x496FF0 L108-L110, class 28
    // 0x4C7700 L74-L75, the hood 0x4C0150 L28-L29, the base 0x5DB940 L47-L48). The Die
    // writes 0x10000000 over the burning bit (0x496FF0 L609, mask 0xC7FFFFFF), so the
    // burning run is over and a head's team arm runs. A held man (custody) or one
    // already falling / dead is refused by the gate. The strike's bookkeeping below is
    // the same for both, as retail's strike path is.
    // BURN-DEATH-KILL: a man set on fire by a building blast was booked at the
    // ignition (FireSystem's 0x43AB60 record, 0x524820 L386); his Die files no second record (0x43AB60 L39-L46 skips a booked man), so
    // the strike counts him no second time. His Msg_Dead is the Die's (0x496FF0 L614 / the
    // fall's end 0x5D2740 L1713; the blast sends none), so it is sent here.
    if ((target.alive || target.burning) && !target.custody) {
        const bool booked = target.burning && death_booked(target_index1);
        target.alive = false;
        target.burning = false;
        target.action = 13;
        if (booked) {
            if (world_.telemetry)
                sim_log("kill: g%d tag-%u (%u) struck burning g%d tag-%u (%u), booked at "
                        "the blast (0x43AB60 L39-L46)",
                        atk_gang, e.raw_tag, static_cast<unsigned>(s.entity_index) + 1u,
                        target.gang, target.raw_tag, target_index1);
        } else if (world_.telemetry) {
            world_.telemetry->count_kill(target_index1);
            std::uint16_t mc = target.fine_col, mr = target.fine_row;
            if (world_.grid)
                if (const Cell* c = world_.grid->at(mc, mr); c && c->master_col != 0xFFFF) {
                    mc = c->master_col;
                    mr = c->master_row;
                }
            sim_log("kill: g%d tag-%u (%u) struck g%d tag-%u (%u) inside (%u,%u)", atk_gang,
                    e.raw_tag, static_cast<unsigned>(s.entity_index) + 1u, target.gang,
                    target.raw_tag, target_index1, mc, mr);
        }
        // KILL-CREDIT: no credit and no +33 - the strike 0x4E0220 runs the Die,
        // the crime report and the effect only (.2).
        telegram_event(TelegramKind::Dead, target_index1);
        // SQUAD-HEAD-FALL: 0x4E0220 runs the target's vt+0x30 (@0x4E0288) before the
        // crime report vt+0x144: a struck head hands his order and team on, a burning
        // one too (BURNING-STRIKE).
        hand_over_team(target_index1 - 1, entities, nullptr);
    }
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::KillPerson), entities,
                                   s.entity_index, target_index1, target.fine_col,
                                   target.fine_row, world_.grid, rng);
    // The target is dead — the cascade at 200 (0x4D6E40 ph2).
    person_cascade(world_, atk_gang, 200, target, o);
    o.set_phase(4);
    return true;   // kill confirmed — complete
}

bool OrderSystem::death_booked(std::uint32_t index1) const {
    if (!world_.telemetry || index1 == 0) return false;
    for (const DeathNote& n : world_.telemetry->wk_death_book)
        if (n.index1 == index1) return true;
    return false;
}

// BURN-DEATH-KILL: see the header. The recode's burning run and the
// no-door set-on-fire end in the body at once (choreo burn_death, action 13), so
// the bookkeeping retail does at the end of the Die's fall (0x5DB940 pushes goal 4,
// 0x5D2740 case 4) runs at the Die here (named). The kill counter and the record go
// together (SimTelemetry::count_kill), so a man the blast booked is not counted twice.
void OrderSystem::book_die(std::size_t dead_index, bool death_book) {
    const std::uint32_t index1 = static_cast<std::uint32_t>(dead_index) + 1u;
    // Msg_Dead 0x480530 (0x496FF0 L613-L614 / 0x5D2740 L1712-L1713). The gang != 15 and
    // 0x712D30 (class 26..31) gates sit in the builder's human-inbox gate: a man of no
    // gang never reports to the human.
    telegram_event(TelegramKind::Dead, index1);
    if (!world_.telemetry || death_booked(index1)) return;
    world_.telemetry->count_kill(death_book ? index1 : 0u, 2);
    if (world_.store && dead_index < world_.store->size()) {
        const Entity& d = world_.store->all()[dead_index];
        sim_log("kill: g%d tag-%u (%u) died at (%u,%u), no killer (0x5D2740 case 9 / case 4 "
                "-> 0x43AB60(this, 2))",
                d.gang, d.raw_tag, index1, d.fine_col, d.fine_row);
    }
}

Entity* OrderSystem::find_target(const Order& o, EntityStore& entities,
                                 std::uint32_t* index1) {
    auto& all = entities.all_mutable();
    if (o.target_index1 > 0 && o.target_index1 <= all.size()) {
        if (index1) *index1 = o.target_index1;
        return &all[o.target_index1 - 1];
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].id == o.target_id && all[i].kind == EntityKind::Person) {
            if (index1) *index1 = static_cast<std::uint32_t>(i) + 1;
            return &all[i];
        }
    }
    if (index1) *index1 = 0;
    return nullptr;
}

// ---- fire-path shared pieces (reactive combat / LOS / weapons wave) --------

OrderSystem::ShooterKit OrderSystem::shooter_kit(const Entity& e) const {
    ShooterKit k;
    if (is_police_tag(e)) {
        // Police fire with the stat-quartet weapon (+0x73 @0x5168DE) and
        // firearm skill (+0x71 @0x516894). Pre-quartet cohorts (old saves)
        // default to the constable sidearm.
        const int w = e.police_stats[3];
        k.weapon = (w == 1 || w == 2 || w == 3 || w == 9 || w == 10) ? w : 9;
        k.atk_class = skill_class(e.police_stats[1]);
    } else if (is_gun_code(e.weapon)) {
        // The carried weapon +0xC4 the codes are the
        // combat-table ids (1 rifle / 2 shotgun / 3 tommy / 9 pistol / 10
        // twin pistols), written by the dispatch arming (0x6DBFE0).
        k.weapon = e.weapon;
        k.atk_class = skill_class(e.firearms);
    } else {
        // Hood lane, unarmed (+0xC4 = 0): the reactive paths that reach
        // the fire kit without a carried gun keep the staged armory stand-in
        // (best stocked gun: tommy 3 > shotgun 2 > rifle 1 > twin pistols
        // 10 > pistol default 9). A KILL order never gets
        // here unarmed — 0x4D6E40 retypes it to Assault (execute_kill).
        k.weapon = 9;
        if (world_.armories && e.gang >= 0) {
            const std::size_t base =
                static_cast<std::size_t>(e.gang) * kOrderArmorySlots;
            if (base + kOrderArmorySlots <= world_.armories->size()) {
                if ((*world_.armories)[base + 2] > 0) k.weapon = 3;
                else if ((*world_.armories)[base + 1] > 0) k.weapon = 2;
                else if ((*world_.armories)[base + 6] > 0) k.weapon = 1;
                else if ((*world_.armories)[base + 7] > 0) k.weapon = 10;
            }
        }
        k.atk_class = skill_class(e.firearms);
    }
    k.chase = weapon_chase_range(k.weapon);
    k.cadence = fire_cadence_ticks(k.weapon);
    return k;
}

int OrderSystem::fire_defender_class(const Entity& target, IRng& rng, bool command) {
    // Defender switch @0x5168B3: constables (17) and FBI juniors (19)
    // defend with the ranged-dodge stat (+0x72); the field ranks 28/29/31
    // (cases 0x1C/0x1D/0x1F) with Stealth (+0xB0); everyone else —
    // civilians, sergeants (18), FBI seniors (20), accountants (26),
    // lawyers (27), the gang host (30), specialists — rolls rng()&3 + 1
    // (one RNG draw, order exact). The old port gave 26/27/30 the
    // Stealth dodge. Runtime hires carry their real class tag (29 hood /
    // 26 accountant / 27 lawyer), so no source-0xFF special case applies.
    // CLASS30-READERS: the jumptable @0x5168B3 lists class 30 under its default
    // case (0x5168BA); the recode's boss is raw_tag 31, so `command` names him.
    if (command) return civilian_class(rng);
    if (target.raw_tag == 17 || target.raw_tag == 19)
        return skill_class(target.police_stats[2]);
    if (target.raw_tag == 28 || target.raw_tag == 29 || target.raw_tag == 31)
        return skill_class(target.stealth);
    return civilian_class(rng);
}

int OrderSystem::cc_defender_class(const Entity& target, IRng& rng, bool command) {
    // Close-combat defender switch (0x465150 @0x4651EF): 17/19 the melee
    // byte (+0x70 >> 5) + 1, 28/29/31 (Stealth >> 3) + 1, everyone else
    // rng()&3 + 1. The old port gave the police arm to sergeants /
    // FBI seniors (18/20) and the Stealth arm to 26/27/30. CLASS30-READERS: the
    // jumptable @0x4651D4 sends class 30 (the boss, raw_tag 31 here) to 0x4651DB.
    if (command) return civilian_class(rng);
    if (target.raw_tag == 17 || target.raw_tag == 19)
        return (target.police_stats[0] >> 5) + 1;
    if (target.raw_tag == 28 || target.raw_tag == 29 || target.raw_tag == 31)
        return skill_class(target.stealth);
    return civilian_class(rng);
}

bool OrderSystem::los_between(const Entity& a, const Entity& b) const {
    if (!world_.grid) return true;   // gridless tests: no occlusion model
    return los_clear(*world_.grid, a.fine_col, a.fine_row, a.sub_x, a.sub_y,
                     b.fine_col, b.fine_row, b.sub_x, b.sub_y);
}

int OrderSystem::armed_weapon(const Entity& e) const {
    if (is_police_tag(e)) {
        const int w = e.police_stats[3];
        return (w == 1 || w == 2 || w == 3 || w == 9 || w == 10) ? w : 9;
    }
    // Gang ranks: the armory model arms every made man (pistol default,
    // upgraded per shot by shooter_kit) — mirrors the ordered-kill lane.
    if ((e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF)
        return 9;
    return 0;   // civilians and site markers never return fire
}

bool OrderSystem::release_shot(Slot& s, Entity& e, const ShooterKit& kit,
                               Entity& target, std::uint32_t target_index1,
                               EntityStore& entities, IRng& rng) {
    // Under-fire notify precedes the roll (T->vtbl+0x5C(A, 4) @0x516877 is
    // the FIRST line of FireRoll) — the reactive channel triggers whether
    // or not the shot lands. The same notify is the retail Msg_UnderAttack
    // producer (0x4C9A60 case 4 → thunk 0x401F3C).
    if (target_index1 > 0) {
        queue_under_fire(s.entity_index, target_index1 - 1);
        telegram_event(TelegramKind::UnderAttack, target_index1);
    }
    // A gang man firing on another gang's: who, and on what order (soak reads).
    if (sim_log_enabled() && e.gang >= 0 && target.gang >= 0 && e.gang != target.gang) {
        const OrderQueue* fq = queue(s.entity_index);
        const Order* fo = fq && fq->has_current() ? fq->current() : nullptr;
        sim_log("shot: g%d tag-%u (%u) at g%d tag-%u (%u) at (%u,%u), order %d phase %d "
                "flags 0x%x",
                e.gang, e.raw_tag, static_cast<unsigned>(s.entity_index) + 1u, target.gang,
                target.raw_tag, target_index1, target.fine_col, target.fine_row,
                fo ? static_cast<int>(fo->kind) : -1, fo ? fo->phase() : -1,
                fo ? static_cast<unsigned>(fo->flags) : 0u);
    }
    e.facing = MovementSystem::facing_from_delta(
        target.fine_col - e.fine_col, target.fine_row - e.fine_row);
    if (released_shots_.size() < 256)   // The shot's audio row
        released_shots_.push_back({s.entity_index, target_index1,
                                   static_cast<std::uint8_t>(kit.weapon),
                                   e.fine_col, e.fine_row, e.sub_x, e.sub_y});
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                  target.fine_col, target.fine_row,
                                  target.sub_x, target.sub_y);
    const int def = fire_defender_class(
        target, rng, is_gang_command(target, target_index1, world_.gang_command));
    // The under-fire notify 0x5D6B70 code 4 on
    // the base person class (the civilian, class 16): a target that is not
    // engaged flees the shooter (vt+0xF8 = 0x5DBF30) — queued, the flee
    // walk starts at the tick tail (tick_choreography).
    if (target.raw_tag == 16 && target.alive && target_index1 > 0)
        flee_requests_.emplace_back(target_index1 - 1, s.entity_index);
    // 0x6F22D0 @0x6F2B8C: the victim's +0x24 & 0x38000000 read at the kill (the +33's gate).
    const bool clear = target.alive && !target.burning && !target.custody;
    if (fire_shot(*world_.combat, kit.atk_class, def, kit.weapon, range, rng) !=
        ShotResult::Killed) {
        // (0x516860 LABEL_10): a miss or a 0..2
        // wound puffs at the target's cell (0x6201F0; the draws are spent
        // even when the bounded feed is full).
        const ImpactPuff puff = spawn_impact_puff(target, rng);
        if (impact_puffs_.size() < 256) impact_puffs_.push_back(puff);
        return false;
    }
    target.alive = false;
    target.action = 13;   // death action (anim remap column 13)
    if (world_.telemetry) {
        world_.telemetry->count_kill(target_index1);
        const OrderQueue* sq = queue(s.entity_index);
        const Order* so = sq && sq->has_current() ? sq->current() : nullptr;
        sim_log("kill: g%d tag-%u shot g%d tag-%u at (%u,%u); shooter %u order %d "
                "phase %d flags 0x%x target %u, victim %u",
                e.gang, e.raw_tag, target.gang, target.raw_tag, target.fine_col,
                target.fine_row, static_cast<unsigned>(s.entity_index) + 1u,
                so ? static_cast<int>(so->kind) : -1, so ? so->phase() : -1,
                so ? static_cast<unsigned>(so->flags) : 0u, so ? so->target_index1 : 0u,
                target_index1);
    }
    telegram_event(TelegramKind::Dead, target_index1);   // Msg_Dead 0x480530
    // The gunfire kill's +33 (0x6F22D0 @0x6F2BE1). A police shooter (gang -1; retail's
    // 0x516A70 / FBI 0x425A90 Updates never reach 0x6F22D0) books nothing. No kill credit:
    // KILL-CREDIT.1.
    kill_hostility_event(world_, target, clear, e.gang);
    // SQUAD-HEAD-FALL: the fire goal runs the target's vt+0x30 once the roll kills
    // (0x516A70 @0x517328, after 0x404FD9 = 0x516860): a head shot in the street
    // hands his order and team to his first live man (0x4C7700 / 0x496FF0).
    if (target_index1 > 0) hand_over_team(target_index1 - 1, entities, nullptr);
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::KillPerson),
                                   entities, s.entity_index, target_index1,
                                   target.fine_col, target.fine_row,
                                   world_.grid, rng);
    return true;
}

void OrderSystem::apply_reactions(EntityStore& entities) {
    if (under_fire_.empty()) return;
    auto& all = entities.all_mutable();
    // Reaction Shoot orders execute from the NEXT tick, so draining here
    // cannot re-enter this pass.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> events;
    events.swap(under_fire_);
    for (const auto& [attacker_i, victim_i] : events) {
        if (attacker_i >= all.size() || victim_i >= all.size()) continue;
        Entity& atk = all[attacker_i];
        // Candidate validity (vtbl+0x44 analog): alive, still on the map,
        // not already cuffed. RAID-RECLASS stage 3: a gang man's vt+0x44
        // 0x6F6660 tests the life state (+0x24 & 0x38000000) alone, not +0x84 bit 0x80:
        // a command held standing is a candidate.
        if (!atk.on_map() || (atk.arrested && !atk.held_standing)) continue;
        const Entity& vic = all[victim_i];
        // Reactor set — staged 0x4C8520: the victim plus same-side armed
        // persons near the victim (the original distributes the candidate
        // set over the victim's crew/squad lists; the recode approximates
        // the group with an 8-cell ring — one past the hit table's reach).
        for (std::size_t r = 0; r < all.size(); ++r) {
            if (r == attacker_i) continue;
            Entity& re = all[r];
            if (re.kind != EntityKind::Person || !re.on_map() ||
                (re.arrested && !re.held_standing))
                continue;
            if (r != victim_i) {
                const bool same_side =
                    is_police_tag(vic)
                        ? is_police_tag(re)
                        : (vic.gang >= 0 && re.gang == vic.gang);
                if (!same_side) continue;
                const int d = std::max(
                    std::abs(static_cast<int>(re.fine_col) - vic.fine_col),
                    std::abs(static_cast<int>(re.fine_row) - vic.fine_row));
                if (d > 8) continue;
            }
            // Never against own side (candidate set = the ATTACKER's group).
            if (re.gang >= 0 && re.gang == atk.gang) continue;
            if (is_police_tag(re) && is_police_tag(atk)) continue;
            // ai_EngageTarget gates: armed with a firearm; not already in a
            // combat/arrest engagement; GoTo bit8 STAY ignores sightings.
            if (armed_weapon(re) == 0) continue;
            Slot* rs = slot_for(r);
            if (!rs) continue;
            if (rs->q.has_current()) {
                const Order& cur = *rs->q.current();
                if (cur.kind == OrderKind::Shoot ||
                    cur.kind == OrderKind::KillPerson ||
                    cur.kind == OrderKind::ArrestEscort)
                    continue;
                if ((cur.flags & kOrderNoDistract) != 0) continue;
            }
            // Reactor must see the attacker (vtbl+0x44 includes LOS).
            if (!los_between(re, atk)) continue;
            Order o;
            o.kind = OrderKind::Shoot;
            o.flags = kOrderAutoIssued;
            o.target_id = atk.id;
            o.target_index1 = attacker_i + 1;
            rs->q.preempt(o);
        }
    }
}

namespace {

// How near a walk to (col, row) gets. 0 on a walkable cell; else the
// distance (1 or 2) of the nearest walkable cell of its radius 1..2 ring, the
// door cell every approach leg walks to, handed back in (door_col, door_row);
// -1 when there is none.
int door_distance(const MovementSystem& movement, int col, int row, int* door_col = nullptr,
                  int* door_row = nullptr) {
    if (door_col) *door_col = col;
    if (door_row) *door_row = row;
    if (movement.walkable(col, row)) return 0;
    for (int radius = 1; radius <= 2; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!movement.walkable(col + dx, row + dy)) continue;
                if (door_col) *door_col = col + dx;
                if (door_row) *door_row = row + dy;
                return radius;
            }
    return -1;
}

}  // namespace

// DOOR-ANCHOR-B (.3). The raid 0x4D2250 (L70-L91), the smash 0x4D3290
// (L70-L84), the torch 0x4D3AB0 (L75-L89), the bomb 0x4D2950 (L71-L85) and the
// intimidate exec's site arm 0x4D1200 (L140-L177) share one approach:
// - phase 0: when 0x6064C0 reads the dest inside a building, they convert it in place with
//   0x607530 (gang = +0x84 & 0x1F), call 0x4C5810 (the car decision, else the walk to it,
//   0x568870) and restore +0x14;
// - phase 1 runs once the goal stack is empty (vt+0xD0). It tests 0x4046A6 = 0x609F40
//   (the same door scan on the dest, its rand(0x13) draws) and 0x40764E = 0x4DD1B0 (the
//   danger check at the dest, squad_proceeds). Pass: the exec's own arms follow (the
//   outside / interior split on 0x4C6A10). Fail: the 4 / 5 bark, Msg_OrderFailed for a
//   gang order with flags & 0xA0 (0x40818E), and the done bit.
// Retail tests no distance: the walk having ended is the arrival. The converted point is
// kept on the order (Order::door_col, GOCS v83) through the car's fetch and the ride.
int OrderSystem::business_door_leg(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                   EntityStore& entities, IRng& rng, int arm) {
    if (!world_.grid || !world_.civilians || o.dest_col == 0xFFFF) return -2;
    const int gang = (e.gang >= 0 && e.gang < 4) ? e.gang : 15;
    const bool riding_now = world_.driving && world_.driving->riding(s.entity_index);
    if (arm == kLegThrow && waiting(s.wait_ticks)) return 0;   // Stop(0, 166): watched
    if (o.door_col == 0xFFFF) {
        if (riding_now) return 0;
        const Cell* bc = world_.grid->at(o.dest_col, o.dest_row);
        const bool built = bc && bc->type >= 1 && bc->type <= 11;   // 0x4080C6 / 0x4065F0
        if (arm == kLegThrow) {
            // 0x402333 = 0x60B5C0 (060/0060B5C0.txt) on the dest copy (sub 48, 48): at a
            // block edge the street cell across it (x % 5 == 0 / 4: a column out, else y % 5
            // == 0 / 4: a row out), its sub byte on that axis mirrored (96 - sub) when the
            // cell's walk quadrant under it is open (else kept); the result kept only when
            // that cell is a street cell whose quadrant is open (LABEL_24), else the dest.
            int c = o.dest_col, r = o.dest_row, sx = o.dest_sub_x, sy = o.dest_sub_y;
            if (built) {
                const int px = c % 5, py = r % 5;
                int nc = c, nr = r, nsx = sx, nsy = sy;
                bool edge = true;
                if (px == 0 || px == 4) {
                    nc = px == 0 ? c - 1 : c + 1;
                    nsx = 96 - sx;
                    if (!movement.street_quadrant(nc, nr, nsx, nsy)) nsx = sx;
                } else if (py == 0 || py == 4) {
                    nr = py == 0 ? r - 1 : r + 1;
                    nsy = 96 - sy;
                    if (!movement.street_quadrant(nc, nr, nsx, nsy)) nsy = sy;
                } else {
                    edge = false;
                }
                if (edge && movement.street_quadrant(nc, nr, nsx, nsy)) {
                    c = nc;
                    r = nr;
                    sx = nsx;
                    sy = nsy;
                }
            }
            if (c == o.dest_col && r == o.dest_row) {
                // Unconverted (no block edge; Scene1's buildings stand inside their blocks):
                // 0x4C5810 walks to the building itself, whose door point 0x564060's arm
                // finds (the walk's plan, 06a21bfa); no door there: the recode's stand-off.
                if (built && movement.door_start(o.dest_col, o.dest_row)) {
                    o.door_col = o.dest_col;
                    o.door_row = o.dest_row;
                    o.door_sx = o.dest_sub_x;
                    o.door_sy = o.dest_sub_y;
                } else {
                    o.door_col = 0xFFFE;
                }
            } else {
                o.door_col = static_cast<std::uint16_t>(c);
                o.door_row = static_cast<std::uint16_t>(r);
                o.door_sx = static_cast<std::int8_t>(sx);
                o.door_sy = static_cast<std::int8_t>(sy);
            }
        } else {
            CivilianDirector::DoorPoint d;
            if (built &&
                world_.civilians->gang_door(o.dest_col, o.dest_row, gang, movement, rng, d)) {
                o.door_col = static_cast<std::uint16_t>(d.col);
                o.door_row = static_cast<std::uint16_t>(d.row);
                o.door_sx = static_cast<std::int8_t>(d.sub_x);
                o.door_sy = static_cast<std::int8_t>(d.sub_y);
            } else {
                o.door_col = 0xFFFE;
            }
        }
    }
    if (o.door_col == 0xFFFE) return -2;
    const std::uint16_t dc = o.door_col, dr = o.door_row;
    if (s.leg_active) {
        if (!movement.goto_done(s.entity_index)) return 0;
        s.leg_active = false;
    } else {
        // 0x4C5810: the car decision against the converted point, else the walk to it.
        if (world_.driving) {
            if (riding_now &&
                !world_.driving->cancel_stale_fetch(s.entity_index, dc, dr, entities, movement))
                return 0;   // the fetch or the ride in hand
            if (world_.driving->maybe_start_journey(entities, s.entity_index, dc, dr, movement))
                return 0;
        }
        if (e.fine_col != dc || e.fine_row != dr) {
            movement.ensure_agent(s.entity_index);
            if (movement.order_goto(s.entity_index, dc, dr)) {
                s.leg_active = true;
                return 0;
            }
            // No route: the goal stack is empty at once and phase 1 tests below.
        }
    }
    movement.cancel_goto(s.entity_index);
    if (arm == kLegThrow) {
        // The throw arm's phase 1 (0x4D3AB0 L346-L377, 0x4D3290 / 0x4D2950 the same): an
        // officer watching his own position (0x403F44(this + 1)) holds him on Stop(0, 166)
        // and the test runs again; else the face, the throw and phase 2.
        if (world_.police_watch_at &&
            world_.police_watch_at(s.entity_index, e.fine_col, e.fine_row, e.sub_x, e.sub_y)) {
            s.wait_ticks = 166;
            return 0;
        }
        return 1;
    }
    // Phase 1: 0x609F40 (the door scan again) && 0x4DD1B0 at the dest, and for the walk-in
    // arms !0x4C6A10 at the dest (police at the site).
    CivilianDirector::DoorPoint again;
    const bool door = world_.civilians->gang_door(o.dest_col, o.dest_row, gang, movement, rng,
                                                  again);
    if (!door || !squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) return -1;
    if (arm == kLegWalkIn && world_.police_watch_at &&
        world_.police_watch_at(s.entity_index, o.dest_col, o.dest_row, o.dest_sub_x,
                               o.dest_sub_y))
        return -1;
    reveal_arrival(e, o.dest_col, o.dest_row);   // 0x4DD1B0's reveal rider
    return 1;
}

// Shared pursuit leg (the tail_goal re-path model shared by kill/arrest/
// assault/tail): repath when the target drifts >= 2 cells off the leg goal.
// Returns true when within stop_range (chebyshev cells), or on the target's
// door cell when that is farther.
bool OrderSystem::chase_target(Slot& s, const Entity& me, const Entity& target,
                               MovementSystem& movement, int stop_range) {
    const int range =
        std::max(std::abs(static_cast<int>(target.fine_col) - me.fine_col),
                 std::abs(static_cast<int>(target.fine_row) - me.fine_row));
    // The door cell is as near as the walk gets, so standing
    // within its distance is the arrival, whatever stop_range asks. With the
    // pavement two cells out (a target on a block-centre cell, all eight
    // neighbours built) a caller's range of 1 was never met: the leg
    // arrived, the test failed and the same arrived leg was ordered again
    // on every tick, for ever. Retail's executors take the route goal's end
    // through one arrival test (0x609F40, thunk 0x4046A6: a building's door
    // cells, or a block-centre office's front tile, count as the
    // destination) and go on or fail on it; none orders the walk again. The
    // recode's walkers do not enter built cells, so its door cell is that
    // test passing.
    int tc = target.fine_col, tr = target.fine_row;
    const int door = door_distance(movement, target.fine_col, target.fine_row, &tc, &tr);
    if (range <= std::max(stop_range, door)) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        // Reaching the pursuit goal is a goal-arrival — reveal the
        // goal cell to my gang (0x4DD1B0 rides ALL 17 goal handlers, person
        // chases included: the goal position IS a cell).
        reveal_arrival(me, target.fine_col, target.fine_row);
        return true;
    }
    const int drift =
        std::max(std::abs(static_cast<int>(target.fine_col) - s.chase_col),
                 std::abs(static_cast<int>(target.fine_row) - s.chase_row));
    // The leg gave up (MovementSystem::pick_directed_step: no route to where he
    // stands) and he has not moved: the approach has failed. Retail's executors
    // share one shape for that (Assault 0x4D6060, Kidnap 0x4D45B0, Kill 0x4D6E40,
    // Guard 0x4CBD00, Torch 0x4D3AB0, each at phase 1): when the route goal has
    // ended and the arrival test fails (0x609F40 / 0x40764E / 0x403F44) the man
    // barks, Msg_OrderFailed goes out (0x40818E) and the order's done bit is
    // set. Ordering the leg again instead kept the order alive for ever and
    // spent a walker's plan every tick. The pump ends the order on its next
    // visit (run(): chase_gave_up).
    if (s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
        !movement.goto_arrived(s.entity_index)) {
        s.leg_active = false;
        s.chase_gave_up = true;
        s.chase_gave_up_gen = s.q.generation();
        return false;
    }
    if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
        if (door < 0) return false;   // sealed target; wait
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, tc, tr)) {
            s.leg_active = true;
            s.chase_col = target.fine_col;
            s.chase_row = target.fine_row;
        }
    }
    return false;
}

// ---- Kill's search phase -------------------------------------
//
// The pursuit goal (the goal's phase byte +0x1C, its stored cell +0x10) puts a gang hunter
// whose man is none of the walk-in cases (execute_kill) in phase 1, the search.
// (1) (.3, S35.1): 0x5DE910 (thunk 0x406E2E) sends kinds 0x0F / 0x14 / 0x18 /
// 0x1A / 0x1D to 0x5DE990 when vt+0xE4 (0x4E23F0, man +0x154 on the gangster vtables) is
// non-zero and to its twin 0x5DF4C0 (thunk 0x40788D) when it is zero. Every gang hunter
// C15 caught read +0x154 == 0 and ran 0x5DF4C0 (622 phase lines, none for 0x5DE990), so
// the port follows 0x5DF4C0 (search L221-L279, the same phase 0 / 1 / 2 / 4 logic and the
// same 0x4E2130 / 0x4E1F00 / 0x60B950 calls as 0x5DE990 L217-L269) and takes its walk
// where the twins differ: 0x407068(this + 4, point, 1, 0) = 0x564060 at speed byte 1
// (L232 / L248 after 0x40124E(0, 80), L265), where 0x5DE990 calls 0x408F7B = 0x5E03A0 (the
// run bit is S33's commit, carried on lane/s34; this file's walks here are its base). The line
// numbers below are 0x5DE990's, as S31 wrote them. Retail runs the goal on a class 18 / 20
// / 28 / 31 person (the L66-L73 switch: a team's order runs on its head.1);
// the recode's executor is the man given the order (its solo-actor reduction, as
// resolve_enter_building's).

namespace {

// The cell's object: 0x664D50 hands every cell of a building its one object, which the
// recode keeps on the building's master cell.
const Cell* search_object(const CityGrid* grid, int c, int r) {
    if (!grid || c < 0 || r < 0) return nullptr;
    const Cell* x = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
        x = grid->at(x->master_col, x->master_row);
    return x;
}

// 0x60B900 / 0x60BA00 L19-L25: a bar is a type-3 object whose vt+0x12C kind is 57 or 91
// (Economics rows 57 Gym and 91 Pool hall).
bool search_bar(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->type == 3 && (m->biz_kind == 57 || m->biz_kind == 91);
}

// 0x4E2130 L26-L27 / 0x4E1F00 L52-L53: a type-2 object whose +0x54 is 10 (an HQ). The
// recode's runtime premises ride on their front cell (resolve_enter_building's kind-2 rule).
bool search_hq(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->premises && m->type != 4 && m->premises->ill_type == 10;
}

// 0x6064C0: the cell's object is of type 1..11 (a building).
bool search_building(const CityGrid* grid, int c, int r) {
    const Cell* m = search_object(grid, c, r);
    return m && m->type >= 1 && m->type <= 11;
}

// 0x60B950 + its callback 0x60BA00: the 0x60AD60 spiral from (c, r) over the city's
// 5W x 5H cells for the first bar cell whose bit in the order's bitmap (order +0x28,
// resized to 200 x 160 when its width is not 200) is clear; the bit is set on the pick.
// None, and the bitmap had bits (0x4125C0, counted ahead of the spiral): cleared
// (0x411F40) and the spiral runs again. False (point unchanged) when there is no bar.
bool search_next_bar(const CityGrid* grid, OrderArea& a, int& c, int& r) {
    if (!grid) return false;
    const int W = static_cast<int>(grid->fine_width());
    const int H = static_cast<int>(grid->fine_height());
    for (;;) {
        const int had = a.count();
        int fc = c, fr = r;
        const bool found = ring_walk(c, r, W, H, [&](int x, int y) {
            if (a.w != 200) a.resize(200, 160);
            if (a.test(x, y) || !search_bar(grid, x, y)) return false;
            a.set(x, y);
            fc = x;
            fr = y;
            return true;
        });
        if (found) {
            c = fc;
            r = fr;
            return true;
        }
        if (had <= 0) return false;
        a.clear_all();
    }
}

}  // namespace

void OrderSystem::kill_search_point(const Entity& e, int col, int row, int sub_x, int sub_y,
                                    const Entity* man, Order& o,
                                    const MovementSystem& movement, int& pc, int& pr) const {
    const CityGrid* grid = world_.grid;
    // 0x608B00: the nearest cell passing 0x609060 (type 0, +0x28 bit 0, shape != 54, a
    // walkable quadrant row), as World::group_time_env builds it.
    OrderTimeEnv env;
    env.walkable = [grid, &movement](int c, int r) {
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = movement.walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
    pc = col;
    pr = row;
    if (man) {
        // L24: d = 0x60ACF0 (the Pos6 distance in px) / 96.
        const int dxp = 96 * (static_cast<int>(man->fine_col) - col) - sub_x + man->sub_x;
        const int dyp = 96 * (static_cast<int>(man->fine_row) - row) - sub_y + man->sub_y;
        const int dist = static_cast<int>(std::sqrt(static_cast<double>(dxp * dxp + dyp * dyp)));
        const int d = dist / 96;
        // L26-L30: the exact cell is not offered for a class-30 man or one in an HQ.
        const bool exact = man->raw_tag != 30 && !search_hq(grid, man->fine_col, man->fine_row);
        if (d < 15 && exact) {
            // L38-L41: his own cell, snapped when it is not a building.
            pc = man->fine_col;
            pr = man->fine_row;
            if (!search_building(grid, pc, pr)) (void)snap_walkable(pc, pr, env);
            return;
        }
        // L33 0x60B2D0: from the point toward him by min(dist, 96 * d * intelligence / 256)
        // px on the 0x60A970 heading (0x60AC10 / 0x60AC50 on the 16.16 ring); the new
        // sub byte is the offset alone (a carry past 96 moves the cell), then 0x608B00.
        const int cells = d * static_cast<int>(e.intelligence) / 256;
        const int rad = std::min(dist, 96 * cells);
        const std::uint8_t h = FireSystem::heading_to(dxp, dyp);
        const int ox = FireSystem::mul_sin(h, rad);
        const int oy = FireSystem::mul_cos(h, rad);
        if (static_cast<std::uint16_t>(ox) >= 0x60)
            pc = (96 * (pc + 200) + static_cast<std::int16_t>(ox)) / 96 - 200;
        if (static_cast<std::uint16_t>(oy) >= 0x60)
            pr = (96 * (pr + 200) + static_cast<std::int16_t>(oy)) / 96 - 200;
        (void)snap_walkable(pc, pr, env);
    }
    // L35 / L12: 0x60B950 on the order's bitmap from the point.
    (void)search_next_bar(grid, o.area, pc, pr);
}

int OrderSystem::kill_search_ask(const Entity& e, int col, int row, const Entity& man,
                                 const EntityStore& entities) const {
    const CityGrid* grid = world_.grid;
    if (!search_bar(grid, col, row)) return 0;   // L33-L36
    // L29 / L76-L97: the max Intimidation (+0xB2) of the asker and his team list +0x114;
    // the recode's executor is solo (as resolve_enter_building's stealth max).
    const int skill = e.intimidation;
    // L44-L50: a gang person (0x712D30, class 26..31) brings his faction; class 28 / 29 /
    // 31 hide by Stealth (+0xB0) >> 2. Anyone else is faction 15.
    // CLASS30-READERS: 0x4E1F00 compares 1Dh / 1Ch / 1Fh (@0x4E2023-@0x4E202B), so the
    // boss (class 30; raw_tag 31 here) hides 0, and @0x4E205A (cmp al, 1Eh) withholds
    // his exact cell.
    const int cls = person_class(man, index1_in(man, entities.all()), world_.gang_command);
    int g = 15, hide = 0;
    if (man.raw_tag >= 26 && man.raw_tag <= 31) {
        if (man.gang >= 0 && man.gang < 4) g = man.gang;
        if (field_class(cls)) hide = man.stealth >> 2;
    }
    // L51-L56: the exact cell is not given for a class-30 man or one in an HQ.
    const bool exact = cls != 30 && !search_hq(grid, man.fine_col, man.fine_row);
    const int hg = (e.gang >= 0 && e.gang < 4) ? e.gang : 15;
    // L57-L74: the occupants of HIS cell's object (0x61EF40 / 0x61EF60 on the object
    // 0x664D50 returns for +4 / +6 of the man, ecx = edi @0x4E207A) who are class 29 of
    // faction 15: v = skill + (res(his faction) - res(the asker's)) / 8 - hide, res the
    // occupant's 0x5A4400 ((hostility - fear + 256) >> 1; 128 for faction 15).
    const Cell* mc = search_object(grid, man.fine_col, man.fine_row);
    if (!mc) return 0;
    int found = 0;
    for (const Entity& p : entities.all()) {
        if (p.kind != EntityKind::Person || !p.on_map() || p.raw_tag != 29 || p.gang >= 0)
            continue;
        if (search_object(grid, p.fine_col, p.fine_row) != mc) continue;
        const int rg = g < 4 ? person_resistance(p, g) : 128;
        const int rh = hg < 4 ? person_resistance(p, hg) : 128;
        const int v = skill + (rg - rh) / 8 - hide;   // the signed / 8 rounds toward 0
        if (v > 16) {
            if (v >= 48 && exact) return 2;
            found = 1;
        }
    }
    return found;
}

bool OrderSystem::kill_search(Slot& s, Entity& e, Order& o, const Entity& target,
                              MovementSystem& movement, const EntityStore& entities) {
    const CityGrid* grid = world_.grid;
    const std::size_t idx = s.entity_index;
    const auto to_phase2 = [&] {
        o.set_phase(2);
        movement.cancel_goto(idx);
        s.leg_active = false;
        s.wait_ticks = 0;
        return false;
    };
    // L121-L122, L141-L148: the hunter's gang has slotted him (person +0x5C + gang, the
    // 166-tick sighting): phase 2 at his cell. The recode's phase 2 walks to where he is.
    if (e.gang >= 0 && e.gang < 4 && target.seen_cooldown[static_cast<std::size_t>(e.gang)] != 0)
        return to_phase2();
    // A walk is live (a leg an interloper cancelled is neither done nor live).
    const bool walking = s.leg_active && movement.goto_active(idx);
    const bool have_point = s.chase_col != 0xFFFF;
    // On the point's cell, or on its door cell: the recode's walkers stop on a building's
    // door cell (chase_target's arrival).
    const auto at_point = [&](int c, int r) {
        const int door = door_distance(movement, c, r);
        if (door < 0) return false;
        return std::max(std::abs(c - static_cast<int>(e.fine_col)),
                        std::abs(r - static_cast<int>(e.fine_row))) <= door;
    };
    // L123-L137 (0x5DF4C0 L123-L135): he stands in the man's cell and it is a building
    // (0x6064C0): phase 4, the way in (the recode's phase 2 indoor branch resolves the entry
    // on his door cell). Retail tests it on every call, before the phase switch: the exact
    // cell ((2)), and the recode's walkers, which stop on a building's door cell,
    // on that door cell after a walk to his cell.
    if (search_building(grid, target.fine_col, target.fine_row) &&
        ((e.fine_col == target.fine_col && e.fine_row == target.fine_row) ||
         (!walking && have_point &&
          search_object(grid, s.chase_col, s.chase_row) ==
              search_object(grid, target.fine_col, target.fine_row) &&
          at_point(target.fine_col, target.fine_row))))
        return to_phase2();
    if (walking) return false;   // L218-L219: the walk goal runs
    if (s.leg_active && have_point) {
        if (movement.goto_done(idx) && !movement.goto_arrived(idx) &&
            !search_bar(grid, s.chase_col, s.chase_row)) {
            // The walk to his cell gave up (no route to it): the approach fails and the
            // order ends, the recode's shape for every person chase (chase_target,
            //) so a hunter does not plan the same walk for ever.
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            o.set_phase(4);
            return true;
        }
        // The walk goal's arrival reveals its cell (0x4DD1B0).
        if (movement.goto_arrived(idx)) reveal_arrival(e, s.chase_col, s.chase_row);
    }
    s.leg_active = false;
    // L220 0x60B900: is his point a bar? (He stands in the bar he walked to.)
    const bool at_bar =
        have_point && search_bar(grid, s.chase_col, s.chase_row) && at_point(s.chase_col, s.chase_row);
    int hc = e.fine_col, hr = e.fine_row, hsx = e.sub_x, hsy = e.sub_y;
    if (at_bar) {
        hc = s.chase_col;
        hr = s.chase_row;
        hsx = hsy = 48;
    }
    int pc = hc, pr = hr;
    if (!at_bar) {
        kill_search_point(e, hc, hr, hsx, hsy, &target, o, movement, pc, pr);   // L223-L227
    } else {
        switch (kill_search_ask(e, hc, hr, target, entities)) {   // L230-L262
            case 0:   // L237-L242: the next bar from here
                kill_search_point(e, hc, hr, hsx, hsy, nullptr, o, movement, pc, pr);
                break;
            case 1:   // L243-L255: a closer point; not a bar (his own cell) -> phase 2
                kill_search_point(e, hc, hr, hsx, hsy, &target, o, movement, pc, pr);
                if (!search_bar(grid, pc, pr)) return to_phase2();
                break;
            default:   // 2, L256-L261: his cell, phase 2
                return to_phase2();
        }
    }
    // L226 / L241 / L254: walk there (0x5E03A0). A point with no walkable cell within two
    // is not walked to; the next tick picks again.
    s.chase_col = static_cast<std::uint16_t>(pc);
    s.chase_row = static_cast<std::uint16_t>(pr);
    int dc = pc, dr = pr;
    if (door_distance(movement, pc, pr, &dc, &dr) < 0) return false;
    movement.ensure_agent(idx);
    if (movement.order_goto(idx, dc, dr)) {
        s.leg_active = true;
        // S33 ((3)): the search's walks run. 0x5DF4C0 phase 1 passes speed byte 1
        // to 0x407068 = 0x564060 on each of them (export L232 / L248 / L265: to
        // 0x4E2130(man), to the next bar, to the closer point), as the pursuit (S32.4).
        movement.set_run(idx, true);
    }
    return false;
}

namespace {

// The cell a walk home can end on. Home (a station, a hideout) is a
// cell inside a building, which the recode's walkers do not enter: the walk
// goes to the nearest walkable cell of its radius 1..2 ring (the door cell
// every approach leg uses), one the walker can reach when there is one.
// false = no walkable cell within two cells of home.
bool home_door_cell(const MovementSystem& movement, int from_col, int from_row, int col,
                    int row, int& out_col, int& out_row) {
    if (movement.walkable(col, row)) {
        out_col = col;
        out_row = row;
        return true;
    }
    bool any = false;
    for (int radius = 1; radius <= 2; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!movement.walkable(col + dx, row + dy)) continue;
                if (!any) {
                    out_col = col + dx;
                    out_row = row + dy;
                    any = true;
                }
                if (movement.reachable(from_col, from_row, col + dx, row + dy)) {
                    out_col = col + dx;
                    out_row = row + dy;
                    return true;
                }
            }
    return any;
}

// RAID-CREW-HOLD: the F.B.I. detail's captive whose crew is held with him, a class
// 28 / 31 (0x4D9FB0 / 0x49A530 LABEL_102 and the two deliveries' `class byte == 28 || 31`
// tests, 0x583DC0 @0x584334 / 0x580360 L202). The recode's class 30 (the gang command) is
// never the escorted captive (raid_hold_command), so the raw tag says it.
bool detail_crew_head(const Entity& t) {
    return t.kind == EntityKind::Person && (t.raw_tag == 28 || t.raw_tag == 31);
}

// His +0x114 men as the deliveries walk them (index + 1, list order): the live persons of
// Entity::squad on the map or already in custody. Reduction (named): a man aboard a car is
// left out (the submit holds him only on foot, World::raid_hold_crew).
std::vector<std::uint32_t> detail_crew(const std::vector<Entity>& all, const Entity& head) {
    std::vector<std::uint32_t> out;
    for (const std::uint32_t m1 : head.squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        const Entity& m = all[m1 - 1];
        if (m.kind != EntityKind::Person || !m.alive || m.aboard) continue;
        out.push_back(m1);
    }
    return out;
}

// 0x4C5F70, the captive's vt+0xD0 (class 28 vtable 0x77EF60 + 0xD0 and class 31 0x77E848 +
// 0xD0 both = 0x404DA4): every man of his +0x114 list whose order (+0x54) is not of kind 4
// has as top goal a wait-forever Stop, a Tail over one, a goal 0xC or a goal 0xD with +8 == 0
// at phase 7 (L17-L79; a man with no top goal fails). The submit gave each held man a walk
// (0x564060) over a goal 12 (0x565790(0, 12000, detail)), so he is gathered once that walk is
// over, arrived or not; the recode's walk is his directed goto. A man the submit did not hold
// under this escort has no recode goal to read and passes (reduction, named).
bool detail_crew_gathered(const std::vector<Entity>& all, const Entity& head,
                          std::uint32_t officer1, const MovementSystem& movement) {
    for (const std::uint32_t m1 : detail_crew(all, head)) {
        const Entity& m = all[m1 - 1];
        if (m.custody || m.escort_officer != officer1) continue;
        if (movement.goto_active(m1 - 1)) return false;
    }
    return true;
}

}  // namespace

// Arrest escort (spec §5.4): chase like a kill order but cuff on contact
// (Person_Arrest 0x4616D0: flags |= Arrested, goals flushed, follow order),
// then walk the captive to the station and insert into custody (0x580360).
bool OrderSystem::execute_arrest(Slot& s, Entity& e, const Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    auto& all = entities.all_mutable();
    Entity* target = nullptr;
    if (o.target_index1 > 0 && o.target_index1 <= all.size())
        target = &all[o.target_index1 - 1];
    if (!target || !target->alive || target->custody) {
        s.phase = 0;
        return true;   // gone / already banked: complete
    }

    if (s.phase == 0) {
        // Chase phase: close to contact (adjacent cell).
        const int range = std::max(
            std::abs(static_cast<int>(target->fine_col) - e.fine_col),
            std::abs(static_cast<int>(target->fine_row) - e.fine_row));
        if (range <= 1) {
            target->arrested = true;
            target->escort_officer = static_cast<std::uint32_t>(s.entity_index) + 1;
            movement.cancel_goto(o.target_index1 - 1);
            // CANCEL-GOTO-REVIEW: 0x4616D0 empties the suspect's goal stack
            // (0x407FD1) before it pushes the follow, and the step is the walk goal's
            // (0x5D2740 L605-L610): he stops where he stands, not at his leg's end.
            movement.halt_walk(*target, o.target_index1 - 1, rng);
            // A hold, so the release gives him back the state he
            // had (MovementSystem::hold); a plain set_controlled(true) left
            // every released man uncontrolled, a civilian among them.
            movement.hold(o.target_index1 - 1);
            // ESCORT-CUFF-SOLVE: the F.B.I. detail books nothing at the cuff and
            // solves nothing anywhere: its goal 32 books the F.B.I. docket's press record at
            // the station (0x583DC0 case 3 @0x5843B8-@0x5843D8, the bank below), and neither
            // it nor the submit (0x4D9FB0 LABEL_102) touches a crime's state.
            // CONSTABLE-CUFF-SOLVE: nor does the street escort. Retail's class 17
            // has no bank of its own; the police escort is the tag-18 squad's goal 32
            // (0x746950), whose station bank (case 3, below) appends him and books the police
            // docket's press record, and a police crime is solved only by its investigation
            // squad's weekly roll (JusticeSystem::police_investigation_weekly, 0x7425E0). The
            // cuff's insert (mark_suspect_captured) is gone.
            s.phase = 1;
            s.scan_count = 0;   // The home leg's retries
            s.leg_active = false;
            movement.cancel_goto(s.entity_index);
            return false;
        }
        const int drift =
            std::max(std::abs(static_cast<int>(target->fine_col) - s.chase_col),
                     std::abs(static_cast<int>(target->fine_row) - s.chase_row));
        // The leg gave up and he has not moved: no route reaches him. Give up, as
        // the two arms below do for a sealed man and a refused leg; he stays
        // wanted and the next pairing may send an officer again. The recode's
        // choice: retail's street-cop pursuit (0x5DE990, read in part) was not
        // settled for this case.
        if (s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index))
            return true;
        if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
            int tc = target->fine_col, tr = target->fine_row;
            if (!movement.walkable(tc, tr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius)
                    for (int dy = -radius; dy <= radius && !found; ++dy)
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius)
                                continue;
                            if (movement.walkable(target->fine_col + dx,
                                                  target->fine_row + dy)) {
                                tc = target->fine_col + dx;
                                tr = target->fine_row + dy;
                                found = true;
                            }
                        }
                if (!found) return true;   // sealed: give up
                // S39: the street pursuit 0x5DE990 routes through 0x5E03A0 -> 0x407068 =
                // 0x564060: a built cell's door point (walk_to_door).
                walk_to_door(movement, target->fine_col, target->fine_row, tc, tr);
            }
            movement.ensure_agent(s.entity_index);
            if (!movement.order_goto(s.entity_index, tc, tr)) return true;
            s.leg_active = true;
            s.chase_col = target->fine_col;
            s.chase_row = target->fine_row;
        }
        return false;
    }

    // Escort phase: walk to the station (anchor); the captive is dragged one
    // step behind the officer (the original's 12000-tick follow order).
    target->fine_col = e.fine_col;
    target->fine_row = e.fine_row;
    target->sub_x = static_cast<std::int8_t>(e.sub_x > 40 ? e.sub_x - 24 : e.sub_x + 24);
    target->sub_y = e.sub_y;
    const auto bank = [&](bool at_station) {
        target->custody = true;
        target->escort_officer = 0;
        movement.set_controlled(o.target_index1 - 1, false);
        // ESCORT-CAPTIVE-FBI-LIST: the F.B.I. detail's goal 32 at the station
        // (0x583DC0 case 3, @0x58436A / @0x5843A4) appends its captive to the force's +0xF8
        // list (0x40829C = 0x434960, which skips a man already on it), the F.B.I.'s +0xB0
        // (JusticeSystem::fbi_custody), so the F.B.I. weekly 0x4F4340 decides his release
        // and the police pass leaves him alone. The on-the-spot bank (the recode's CHOICE
        // for a walk home that never arrives) stands in for the same delivery.
        // RAID-CREW-HOLD: for a class 28 / 31 captive every man of his +0x114 list
        // goes on first (@0x584371-@0x58438A), then he (@0x5843A4) and his +0xA4 := 0
        // (@0x5843AE; the recode's escort_officer, cleared above). The recode's custody is
        // the +0xF8 append's mapping, so each crew man appended is in custody (off the map)
        // and out of the escort's hold; retail moves none of them here (no setPos), so he
        // keeps the cell he stood on.
        // ESCORT-CUFF-SOLVE: then the F.B.I. docket's crime naming the captive
        // (0x402DA6 = 0x4F7FC0, @0x5843C7, ecx = the detail's +0x8C) gets the type-9 press
        // record (0x40486D = 0x438C80, @0x5843D8); no crime is solved, no suspect added.
        if ((o.flags & kOrderFbiDetail) != 0 && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            const auto append = [&list](std::uint32_t who1) {
                if (std::find(list.begin(), list.end(), who1) == list.end())
                    list.push_back(who1);
            };
            if (detail_crew_head(*target)) {
                for (const std::uint32_t m1 : detail_crew(all, *target)) {
                    append(m1);
                    Entity& m = all[m1 - 1];
                    if (!m.custody) {
                        movement.cancel_goto(m1 - 1);
                        movement.set_controlled(m1 - 1, false);
                    }
                    m.arrested = true;
                    m.custody = true;
                    m.escort_officer = 0;
                }
            }
            append(o.target_index1);
            world_.justice->book_press_record(
                o.target_index1, world_.justice->fbi_docket_crime(o.target_index1));
        } else if (world_.justice) {
            // CONSTABLE-CUFF-SOLVE: the police escort's bank, the tag-18 squad's
            // goal 32 at the station (0x746950 case 3, from the station-cell test @0x746EC3):
            // him onto the police's list (0x40829C @0x746F4B, a class 28 / 31 at @0x746F85;
            // the recode's custody, set above), then the police docket's crime naming him
            // (0x40466A = 0x578A30, @0x746FA8) gets the type-9 press record (0x40486D =
            // 0x438C80, @0x746FB9). No crime is solved.
            // Reduction (named): a class 28 / 31 captive's crew (@0x746F6B) is not
            // appended; the street path holds none.
            world_.justice->book_press_record(
                o.target_index1, world_.justice->police_docket_crime(o.target_index1));
        }
        s.phase = 0;
        s.scan_count = 0;
        s.leg_active = false;
        if (world_.telemetry) {
            world_.telemetry->count_arrest();
            if (at_station)
                sim_log("arrest: tag-%u of gang %d banked at the station",
                        target->raw_tag, target->gang);
            else
                sim_log("arrest: tag-%u of gang %d in custody (on the spot)",
                        target->raw_tag, target->gang);
        }
        telegram_event(TelegramKind::Arrested, o.target_index1);
        return true;
    };
    // Retail's escort (0x583DC0 phase 3, 058/00583DC0.txt) puts the
    // suspect into custody only when the officer stands on the station cell
    // (his force's +344 / +346) and the suspect has come up; from anywhere
    // else phase 2 routes to the station again. The leg went to the anchor
    // itself, a cell inside the station that no walk reaches, and goto_done
    // was taken for the arrival: the first plan gave up and the suspect was
    // "banked at the station" on the cell where he was cuffed. The leg goes
    // to the station's door cell (home_door_cell: the recode's walkers do
    // not enter built cells) and the bank waits for the arrival.
    if (!s.leg_active) {
        movement.ensure_agent(s.entity_index);
        int dc = s.anchor_col, dr = s.anchor_row;
        // S39: the escort's walk (0x583DC0 -> 0x568870 -> 0x407068 = 0x564060) ends at the
        // station's door point when the scan finds it (walk_to_door).
        const bool home = home_door_cell(movement, e.fine_col, e.fine_row, s.anchor_col,
                                         s.anchor_row, dc, dr);
        if (home) walk_to_door(movement, s.anchor_col, s.anchor_row, dc, dr);
        if (!home || !movement.order_goto(s.entity_index, dc, dr))
            return bank(false);   // no cell to walk home to: on the spot
        s.leg_active = true;
    } else if (movement.goto_done(s.entity_index)) {
        // RAID-CREW-HOLD: at the station a class 28 / 31 captive also needs his own
        // vt+0xD0 (0x4C5F70, his crew gathered, @0x58433F-@0x58434B); until then the detail
        // stands there (the default case) and asks again next tick.
        if (movement.goto_arrived(s.entity_index)) {
            if ((o.flags & kOrderFbiDetail) != 0 && detail_crew_head(*target) &&
                !detail_crew_gathered(all, *target, static_cast<std::uint32_t>(s.entity_index) + 1,
                                      movement))
                return false;
            return bank(true);
        }
        // The walk home gave up. Retail routes again from where he stands
        // (phase 3 -> 2); so does the recode, eight times, and then he books
        // the man where they are. CHOICE: retail has no bound; without one
        // an officer and his prisoner whom no route takes home stand cuffed
        // together for good.
        s.leg_active = false;
        if (++s.scan_count >= 8) return bank(false);
    }
    return false;
}

// ESCORT-CAPTIVE-FBI-LIST: 0x580360 L201-L286, the head of the F.B.I. detail's
// weekly (vt+0x50 of the detail vtable 0x77FD68, thunk 0x405939), which 0x4F4340 runs over
// the F.B.I.'s +0x70 details after its +0xD0 records and before its +0xB0 custody walk. With
// a captive (+0xB8):
//  - his goal +0x54 is deleted (@0x58041E); class 27's +0xEC and class 26's +0xAC are zeroed
//    (the recode's Entity::lt_vehicles, as the custody walks do);
//  - with the case +0xBC (@0x580475): onto the force's +0xF8 list (@0x58048C; 0x434960 skips
//    a man already on it), 0x723A10(case, him) (he becomes one of its suspects), the press
//    record 0x438C80 on the case and vt+4(force + 0x158) = 0x5D1E50, a setPos to the station
//    point (@0x580625 - @0x580645);
//  - with none: the police docket's crime naming him (0x40466A = 0x578A30, @0x5804C3); with
//    one, the same append, the press record on it and the setPos, no suspect added;
//  - with neither, only his goal is gone;
//  - then +0xB8 := 0 (@0x580648): the detail holds no captive, and its goal 32 (0x583DC0, which
//    ends on a null +0xB8) is over at its next tick.
// The recode's detail is the raid squad's escorting officer; the case rides his order
// (Order::money, from RaidSquad::case_serial). A delivered captive is the recode's custody
// (the station bank's mapping), placed at the escort's station anchor, off the escort and on
// the F.B.I.'s list; the officer's order ends here. The recode's chase (slot phase 0) is its
// approach to a man retail's detail already holds (0x4D9FB0 LABEL_102 sets his bit 0x80 at the
// submit), so he is delivered as well and is held (arrested) from then on.
// Reductions (named): the walk is the officers' slot order, not the +0x70 list order; a
// captive (or a crew man, RAID-CREW-HOLD) with neither a case nor a police crime keeps bit
// 0x80 in retail, while the recode's escort upkeep frees him once the escort is
// gone; the Arrested telegram and the arrest count go with the delivery, as with the
// recode's station bank (retail sends "I've been arrested!" at the submit).
void OrderSystem::fbi_detail_weekly(MovementSystem& movement, EntityStore& entities) {
    auto& all = entities.all_mutable();
    for (Slot& s : slots_) {
        const Order* o = s.q.current();
        if (!o || o->kind != OrderKind::ArrestEscort || (o->flags & kOrderFbiDetail) == 0)
            continue;
        if (s.entity_index >= all.size() || !all[s.entity_index].alive) continue;
        const std::uint32_t t1 = o->target_index1;
        if (t1 == 0 || t1 > all.size()) continue;
        Entity& t = all[t1 - 1];
        if (t.kind != EntityKind::Person || !t.alive || t.custody) continue;
        const std::uint32_t case_serial = static_cast<std::uint32_t>(o->money);
        // RAID-CREW-HOLD: his +0x114 list as it stands; the recode's clear() below
        // dissolves it, retail's goal delete (@0x58041E) does not.
        const std::vector<std::uint32_t> crew =
            detail_crew_head(t) ? detail_crew(all, t) : std::vector<std::uint32_t>{};
        clear(t1 - 1);
        movement.cancel_goto(t1 - 1);
        // RAID-CREW-HOLD: a class 28 / 31's +0x114 men first (@0x5804D7-@0x5805AB),
        // each as he is: with the case, onto the +0xF8 list (@0x580510), 0x723A10(case, him)
        // (@0x58051E, ecx = +0xBC), the press record on the case (@0x580537) and the setPos to
        // the station point (@0x580542); without, the police docket's crime naming him
        // (@0x580557) and with one the same append, press and setPos, no suspect added; with
        // neither he is left as he is. Their goals are not touched (only the captive's go);
        // the recode's custody at the station anchor stands for the list and the setPos.
        if (!crew.empty() && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            for (const std::uint32_t m1 : crew) {
                Entity& m = all[m1 - 1];
                const std::uint32_t mc =
                    case_serial != 0 ? case_serial : world_.justice->police_docket_crime(m1);
                if (mc == 0) continue;
                if (std::find(list.begin(), list.end(), m1) == list.end()) list.push_back(m1);
                if (case_serial != 0)
                    world_.justice->add_case_suspect(case_serial, m1, m.gang >= 0 ? m.gang : 15);
                world_.justice->book_press_record(m1, mc);
                if (!m.custody) {
                    movement.cancel_goto(m1 - 1);
                    movement.set_controlled(m1 - 1, false);
                }
                m.arrested = true;
                m.custody = true;
                m.escort_officer = 0;
                m.fine_col = s.anchor_col;
                m.fine_row = s.anchor_row;
                m.sub_x = 48;
                m.sub_y = 48;
            }
        }
        if (t.raw_tag == 27 || t.raw_tag == 26) t.lt_vehicles = {};
        std::uint32_t crime = case_serial;
        if (crime == 0 && world_.justice) crime = world_.justice->police_docket_crime(t1);
        if (crime != 0 && world_.justice) {
            std::vector<std::uint32_t>& list = world_.justice->fbi_custody();
            if (std::find(list.begin(), list.end(), t1) == list.end()) list.push_back(t1);
            if (case_serial != 0)
                world_.justice->add_case_suspect(case_serial, t1, t.gang >= 0 ? t.gang : 15);
            world_.justice->book_press_record(t1, crime);
            t.arrested = true;
            t.custody = true;
            t.escort_officer = 0;
            movement.set_controlled(t1 - 1, false);
            t.fine_col = s.anchor_col;
            t.fine_row = s.anchor_row;
            t.sub_x = 48;
            t.sub_y = 48;
            if (world_.telemetry) {
                world_.telemetry->count_arrest();
                sim_log("arrest: tag-%u of gang %d delivered to the station at the F.B.I. "
                        "weekly (0x580360)", t.raw_tag, t.gang);
            }
            telegram_event(TelegramKind::Arrested, t1);
        }
        const std::size_t oi = s.entity_index;
        s.q.complete_current();
        s.phase = 0;
        s.scan_count = 0;
        s.leg_active = false;
        movement.cancel_goto(oi);
    }
}

// RAID-CREW-HOLD: 0x4D9FB0 (class 28, vt+0x104 of 0x77EF60) / 0x49A530 (class 31,
// vt+0x104 of 0x77E848) at LABEL_102, after the submit (score above 128). The first crew loop
// (@0x4DA61C-@0x4DA647: +0x84 |= 0x80 and 0x4039D6 = 0x6F8D70 on each +0x114 man) is the
// World's (raid_hold_crew). This is the second (@0x4DA727-@0x4DA81E): per man, his +0x68 :=
// the head's (the detail's group, 0x5212C0's record: not modelled), his order's kind byte
// +0x10 := 0 and its goal stack emptied (0x407FD1 = 0x5631B0), then a goal 12 of 12000 ticks
// on the detail (0x402DB0 = 0x565790(0, 0x2EE0, detail), @0x4DA7B8) under a walk to the
// group's next ring spot (0x404656 = 0x60BAB0 on group + 4, then 0x407068 = 0x564060), and his
// vt+0x80. The recode's detail acts through its escorting officer, and its group's spot is
// that officer's cell when the escort is given (the raid site); the walk ends at its door
// point (walk_to_door), as the escort's own legs. He is held (arrested, escort_officer = the
// officer, a movement hold) until a delivery banks him or the escort upkeep frees him.
// Reductions (named): the group record and its ring (one spot for all), goal 12's own 32-tick
// upkeep and its 12000-tick count (he stands until the delivery), the vt+0x80 refresh.
int OrderSystem::hold_detail_crew(std::size_t officer, std::uint32_t head_index1,
                                  MovementSystem& movement, EntityStore& entities,
                                  IRng& rng) {
    auto& all = entities.all_mutable();
    if (officer >= all.size() || head_index1 == 0 || head_index1 > all.size()) return 0;
    const Entity& det = all[officer];
    const Entity& head = all[head_index1 - 1];
    if (!detail_crew_head(head)) return 0;
    const std::uint32_t officer1 = static_cast<std::uint32_t>(officer) + 1;
    int taken = 0;
    for (const std::uint32_t m1 : detail_crew(all, head)) {
        Entity& m = all[m1 - 1];
        if (m.custody || !m.arrested || m.escort_officer != 0 || m.held_by1 != 0) continue;
        const std::size_t mi = m1 - 1;
        // The queue only: clear() would take him off the head's +0x114 list,
        // which retail's 0x5631B0 leaves alone.
        if (Slot* ms = slot_for(mi)) reset_slot(*ms);
        movement.cancel_goto(mi);
        movement.hold(mi);
        m.escort_officer = officer1;
        ++taken;
        movement.ensure_agent(mi);
        int dc = det.fine_col, dr = det.fine_row;
        if (home_door_cell(movement, m.fine_col, m.fine_row, det.fine_col, det.fine_row, dc,
                           dr)) {
            walk_to_door(movement, det.fine_col, det.fine_row, dc, dr);
            if (movement.order_goto(mi, dc, dr)) continue;
        }
        // No walk to the spot (no agent, no cell near it): the emptied goal stack leaves him
        // standing where he is (CANCEL-GOTO-REVIEW's halt), his goal 12 on top.
        movement.halt_walk(m, mi, rng);
    }
    return taken;
}

// Shoot (0x03): fire at the target from where we stand (reactive kill goal);
// with `chase` (pursuit arrival behaviour) close in first.
bool OrderSystem::execute_shoot(Slot& s, Entity& e, const Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng, bool chase) {
    if (!world_.combat) return true;
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    // SHOOT-ONMAP (.1, W4.4): goal 3 of the hood tick 0x6F22D0 tests its target's
    // +0x24 & 0x38000000 (dead / held) and vt+0x44 (0x6F6660: alive, the deltas, the line);
    // nothing reads the car (vt+0xA4), so a rider at his boarding Pos (M1.2) stays a target.
    // Reductions: the test runs every tick, not on 0x6F22D0's every-8 cadence, and a dead
    // or held target ends the goal (the 0x4022FC re-lookup and 0x404EB2's new pick are not
    // ported).
    if (!target || !target->alive || target->custody) return true;
    // Shoot ph0 LOS gate (@0x6F22D0 ln 732-737: `0x609200(target+4, 0)`
    // fail drops the target and the goal pops).
    if (!los_between(e, *target)) {
        if (!chase) return true;
        chase_target(s, e, *target, movement, 1);
        return false;
    }
    const int range = range_cells(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                  target->fine_col, target->fine_row,
                                  target->sub_x, target->sub_y);
    if (range > 7) {
        if (!chase) return true;   // out of the hit table: goal pops
        chase_target(s, e, *target, movement, 5);
        return false;
    }
    if (cooling(s.fire_cooldown)) return false;
    const ShooterKit kit = shooter_kit(e);
    s.fire_cooldown = static_cast<std::uint8_t>(kit.cadence);
    return release_shot(s, e, kit, *target, ti1, entities, rng);
}

// Assault (0x18, close combat — NON-LETHAL, 0x4D6060). Chase to contact,
// swing (cc_swing); a landed beating cows the victim: the local occupier
// fear channel rises toward our gang. The beating never kills —
// retail 0x4D6060 carries no death call (its ph5 is the 0x4DE430(100)
// attitude cascade + the vt+0x6C gang-hostility +16, then complete), and
// the close-combat blow 0x465C20 only lowers the victim's STAMINA nibble
// (desc+8 bits 10-13: `v16 = rand % row[3] + 1; stamina <= v16 ? 0 :
// stamina - v16`), never the death latch. The W19-2 Cart.xtx wound
// accumulator (Slot::cc_wounds, >= 3 kills — un-anchored, and never reset
// so every landed assault from a hood's third on was fatal) is
// retired with it; the recode carries no stamina model, so the Cart
// reaction rows have no consumer here (documented no-carry).
bool OrderSystem::execute_assault(Slot& s, Entity& e, const Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->on_map()) {
        // The target-invalid arm reports (retail 0x4D6060 carries
        // the 0x40818E wire) — the beating never landed.
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    if (!chase_target(s, e, *target, movement, 1)) return false;
    // In contact: one opposed swing per cadence tick. First contact is the
    // retail fight-event broadcast (Msg_Fight 0x480700 via 0x401BE5 — the
    // brawl's participants report "There's a fight going on!"): both sides
    // push; the builder keeps whichever reporter is a human-gang member.
    if (s.fire_cooldown == 0) {
        telegram_event(TelegramKind::Fight, s.entity_index + 1);
        telegram_event(TelegramKind::Fight, ti1);
    }
    if (cooling(s.fire_cooldown)) return false;
    s.fire_cooldown = 10;
    bool landed = true;
    if (world_.combat) {
        const int atk = skill_class(e.intimidation);
        // CC defender (@0x4651EF): 17/19 the melee byte, 28/29/31
        // Stealth, everyone else rolls 1..4.
        const int def =
            cc_defender_class(*target, rng, is_gang_command(*target, ti1, world_.gang_command));
        landed = cc_swing(*world_.combat, atk, def, /*fists*/ 0, /*range*/ 0, rng);
    }
    if (!landed) return false;   // keep swinging next cadence
    // The landed grab is 0x4DFCB0's success arm (return 1):
    // Sound_PlayCombatOneShot cat 3 at the attacker (04d/004DFCB0.txt L291;
    // then the NoPlease bark the order table plays on this completion).
    push_combat_cue(3, e, s.entity_index, /*bark=*/false);
    // The beating's 0x6AC6D0 event frame -> +0xC5 -> 0x6A89D0's
    // melee row, one strike per landed assault (retail: one per anim cycle).
    if (e.raw_tag >= 28 && e.raw_tag <= 31)
        push_combat_cue(CombatSoundCue::kAnimStrike, e, s.entity_index, false);
    // (0x4D6060 ph5 @0x4D6DC4): the 0x4DE430 cascade at 100 on the
    // beaten victim. Retired with it: the old port's fear +32 / hostility
    // -16 on the CELL under the victim (no retail writer - a person
    // victim's own attitude bytes are not modeled; the cascade books the
    // officials' arms, the claims arm and the neighbourhood walk).
    person_cascade(world_, e.gang, 100, *target, o);
    // (0x4D6060 ph5 @0x4D6DC9..0x4D6DEC): a beaten gang rank (class
    // 26..31, 0x712D30) with a gang books +16 on that gang toward ours.
    if (world_.gangs && target->gang >= 0 &&
        ((target->raw_tag >= 26 && target->raw_tag <= 31) ||
         target->source_section == 0xFF))
        gang_hostility_direct(*world_.gangs, target->gang, e.gang, 16,
                              "member assaulted");
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::AssaultPerson),
                                   entities, s.entity_index, ti1,
                                   target->fine_col, target->fine_row,
                                   world_.grid, rng);
    return true;
}

// Assault (0x18), the street branch of 0x4D6060 (class 15 targets are
// the first switch, whose ph3 is the shop-keeper arm the recode's targets do not
// reach). ph0 chase, ph1 contact, ph2 -> ph5 once the goal is off him, ph5 the
// cascade and complete. A true return completes the order.
bool OrderSystem::execute_assault_bout(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                       EntityStore& entities, IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->on_map()) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    switch (o.phase()) {
        case 0:
            // L262-281: a leader out with his men ((+0x150 & 0xC) != 0, the squad state
            // of 0x4C3DD0; the recode reads a non-empty squad) clears +0xB8 bit 1 on
            // himself and each of them, so they fight in their own sets.
            if (!e.squad.empty()) {
                e.order_ended = false;
                auto& ents = entities.all_mutable();
                for (std::uint32_t f : e.squad)
                    if (f != 0 && f <= ents.size()) ents[f - 1].order_ended = false;
            }
            if (!chase_target(s, e, *target, movement, 1)) return false;
            o.set_phase(1);
            [[fallthrough]];
        case 1: {
            if (target->kind != EntityKind::Person || target->raw_tag <= 15) {
                // L536: retail just returns and waits; every order must end here.
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (world_.grid) {
                // L289-L352: a target inside a building completes the order with
                // no fight (captured on the police HQ and a c32 indoors).
                const Cell* c = world_.grid->at(target->fine_col, target->fine_row);
                if (c && c->type >= 1 && c->type <= 11) {
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
            }
            // The retries of results 0 and 2 run at the old path's cadence.
            if (cooling(s.fire_cooldown)) return false;
            // L452-470: 0x4E02E0, the attacker's side outnumbered: the bark, the report,
            // and the order is over.
            if (!bout_side_matches(s.entity_index, ti1 - 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            const int r = bout_target_reacts(ti1 - 1, s.entity_index, movement, rng);
            if (r != 1) {
                // Result 0: chase again. Result 2 he shoots: armed I shoot back
                // (vt+0x148, vt+0x14C), unarmed 0x4010D7 and chase again. Retail
                // can chase a shooter for ever; the existing 8-round bail ends it.
                // The phase reset and the bail are the ASSAULT's
                // (0x4D6060 L502-521: the Shoot goal goes on top, then the
                // order's flags &= 0xFFFF83FF), so both come before the push.
                // engage() preempts this very queue: after it `o` names the
                // Shoot, and the reset and the bail used to land on that.
                o.set_phase(0);
                s.fire_cooldown = 10;
                if (++s.scan_count >= 8) {
                    s.scan_count = 0;
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
                // Last: nothing below may read `o` (the tick sees the push
                // through the queue's generation and ends nothing).
                if (r == 2 && armed_weapon(e) != 0 && e.weapon != 0)
                    engage(s.entity_index, ti1, target->id);
                return false;
            }
            s.scan_count = 0;
            telegram_event(TelegramKind::Fight, s.entity_index + 1);
            telegram_event(TelegramKind::Fight, ti1);
            const std::uint32_t head = bout_head_of(ti1);
            if (head != 0) {
                bout_brawl(s.entity_index, head, movement, rng);
            } else if (!in_close_combat(s.entity_index)) {
                bout_push(s.entity_index, ti1, e.facing, movement, rng);
            }
            o.set_phase(2);
            return false;
        }
        case 2:
            o.set_phase(5);
            return false;
        default:
            break;
    }
    person_cascade(world_, e.gang, 100, *target, o);
    if (world_.gangs && target->gang >= 0 &&
        ((target->raw_tag >= 26 && target->raw_tag <= 31) || target->source_section == 0xFF))
        gang_hostility_direct(*world_.gangs, target->gang, e.gang, 16, "member assaulted");
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(OrderKind::AssaultPerson), entities,
                                   s.entity_index, ti1, target->fine_col, target->fine_row,
                                   world_.grid, rng);
    return true;
}

// Kidnap (0x14) — the escort-controller machine (0x4D45B0, the largest
// tactical exec). IDA settlement (live decompile, 2026-07-25):
//   ph0 target-acquire; ph1 grab (OnSeized vt+0x130 -> 0x4E13F0);
//   ph3/ph2 walk home with the captive + squad (the "ransomTimer
//   +0x11C := +0x114" reading is RETIRED — @0x4D4CFA..0x4D4D08 that triple
//   is the captor's followers list HEAD/ITERATOR/guard (+0x114/+0x11C/
//   +0x130, the coverage_04 lieutenant layout) resetting for the squad
//   go-home loop); ph2's per-round victim call is vt+0x134 -> 0x4E1790:
//   IF the captor is UNARMED (vt+0x148 = weapon class in {1,2,3,9,10},
//   0x6F9AA0) a muscle contest runs — SUM(Fists +0xAD) + RNG(0)%16 per
//   side, victim's squad vs captor's squad — and a victim win breaks the
//   hold (outcome 3); otherwise the victim SUBMITS (controlled-by +0xA4 :=
//   captor, moveFlags |= 0x80|0x80000, a kind-4 follow order). The recode
//   arms every made man (armed_weapon() = 9 for gang ranks), so the
//   break-free contest arm is unreachable here and is recorded, not wired.
//   ph5 walks to the GANG HQ + stamps the victim(-org) ransom-notify
//   (+0x154 family); ph6 verifies custody AT the HQ and ph7 REGISTERS the
//   prisoner (a 0x5C record, ctor sub_402635, onto gang+0x17C — tags
//   26/27/28/31; hoods/civilians register no record) and the ORDER
//   COMPLETES. There is NO tick-counted hold anywhere: custody persists
//   until the prisoner machinery resolves it (the recode's weekly
//   layer). The old staged 800-tick hold + auto-payoff is retired.
//   Order.money stays the documented stand-in for the UNRECOVERED ransom
//   response (open (c): the victim gang's AI sets the amount) —
//   transferred at custody registration when an issuer set it (no live
//   issue path does).
bool OrderSystem::execute_kidnap(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    // Drop this captor's IN-FLIGHT grab only: a REGISTERED prisoner
    // (held=true) belongs to the gang book, not to this order run — a later
    // kidnap's failure must not free the earlier custody.
    const auto drop_abduction = [&]() {
        abductions_.erase(
            std::remove_if(abductions_.begin(), abductions_.end(),
                           [&](const Abduction& a) {
                               return a.captor_index1 == my_index1 &&
                                      !a.held;
                           }),
            abductions_.end());
    };
    const auto release_captive = [&](Entity* t, std::uint32_t ti1) {
        if (t) {
            t->arrested = false;
            t->escort_officer = 0;
            if (ti1 > 0) movement.set_controlled(ti1 - 1, false);
        }
        drop_abduction();
    };
    // The kidnap debrief (0x49B700 case 0x14 -> 0x4D7AA0) — a
    // FINISHED kidnap (order done bit, whatever the outcome) whose target
    // carries a gang (+0x74) books +16 on that gang toward ours. Retail
    // books it at the lieutenant's weekly mission wrap; the recode settles
    // at completion (the settle_buy/run/setup convention).
    const auto debrief = [&](const Entity* t) {
        if (world_.gangs && t && t->gang >= 0)
            gang_hostility_direct(*world_.gangs, t->gang, e.gang, 16,
                                  "member kidnapped");
    };

    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->on_map()) {
        // Target dead/detached (+0x24 & 0x38000000): bark 74/75, fail, done.
        release_captive(target, ti1);
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        o.set_phase(7);
        debrief(target);
        return true;
    }
    // Retail's custody step (0x4D45B0 phase 6, 04D/004D45B0.txt
    // L942-963) registers the prisoner only while the victim is held by THIS
    // captor (+0x84 & 0x80 and & 0x80000, +0xA4 == the captor); anything
    // else is LABEL_246: the order's done bit, nobody registered, no
    // Msg_OrderFailed. The home leg and the registration did not look: a
    // captive freed, or cuffed by a policeman, while a reactive goal ran was
    // dragged home and registered all the same. Whoever holds him now keeps
    // him (the in-flight record goes; his flags are not this order's).
    const auto still_mine = [&] {
        return target->arrested && target->escort_officer == my_index1;
    };
    const auto lost_captive = [&] {
        drop_abduction();
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        o.set_phase(6);
        debrief(target);
        return true;
    };

    switch (o.phase()) {
        case 0: {
            // ph0: group gather + Tail goal mode 4 ("close-shadow"). When the
            // shadow closes to the target's cell the grab phase arms.
            if (!chase_target(s, e, *target, movement, 1)) return false;
            o.set_phase(1);
            return false;
        }
        case 1: {
            // ph1 grab attempt.
            const int range = std::max(
                std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                std::abs(static_cast<int>(target->fine_row) - e.fine_row));
            // In contact as the chase reads it: within a cell, or
            // on the door cell of a target the pavement stops two cells
            // short of. "Within one cell" alone sent the order back to
            // phase 0, whose chase had arrived: the two phases handed it
            // back and forth for ever.
            if (range >
                std::max(1, door_distance(movement, target->fine_col, target->fine_row))) {
                o.set_phase(0);
                return false;
            }
            // Inside a building (interior test 0x403F44): retail barks,
            // Stops(160), then RE-ROUTES THE INTERIOR LEG (0x407068 direct)
            // and retries — the grab happens AT the target's interior
            // position (ph1). The recode used
            // to re-arm the 160-tick wait forever WITHOUT the leg, so an
            // HQ-holed target wedged the machine in endless retry (soak
            // leg4d2..d7). The doorstep Stop runs once, then the captor
            // steps inside (the bomb-plant interior-entry precedent) and
            // the phase clears for the retry.
            if (!movement.walkable(target->fine_col, target->fine_row) &&
                (e.fine_col != target->fine_col ||
                 e.fine_row != target->fine_row)) {
                if (waiting(s.wait_ticks)) return false;
                if (!s.leg_active) {   // arm the doorstep Stop(160) once
                    s.wait_ticks = 160;
                    s.leg_active = true;
                    return false;
                }
                s.leg_active = false;
                movement.cancel_goto(s.entity_index);
                e.fine_col = target->fine_col;   // the interior leg
                e.fine_row = target->fine_row;
                o.set_phase(0);   // clear phase -> retry (grab at the cell)
                return false;
            }
            // OnSeized (victim vtbl+0x130): gang ranks and police resist
            // (outcome 2 -> fight); civilians follow (outcome 1).
            // CLASS30-READERS: the command's vt+0x130 is 0x462DB0 (vtable off_781428),
            // which takes him along and returns 1, a civilian's answer; 28 / 31's is
            // 0x4E13F0. The recode's boss is raw_tag 31, so he is named here.
            const bool victim_command = is_gang_command(*target, ti1, world_.gang_command);
            const bool resists =
                !victim_command && ((target->raw_tag >= 17 && target->raw_tag <= 20) ||
                                    (target->raw_tag >= 26 && target->raw_tag <= 31));
            const bool hood_victim =
                !victim_command &&
                (target->raw_tag == 28 || target->raw_tag == 29 || target->raw_tag == 31);
            if (resists && hood_victim && bout_ready()) {
                // The gang classes' OnSeized is 0x4E13F0.
                //  - The exec first (0x4D45B0 L277-300): 0x4E02E0(captor, victim) false,
                //    the captor's side is outnumbered: the bark and the order fails.
                //  - No captor, he or one of his men, known to the victim's gang
                //    (0x461600, +0x84 bits 8-11), or the victim's side no match for the
                //    captor's (0x4E02E0 the other way round): he submits, result 1.
                //  - Else a victim with a gun shoots, result 2: an armed captor shoots
                //    back, an unarmed one reports the failure (L528-548).
                //  - Else result 3: he brawls the captor (0x4E0C90), the captor the
                //    victim's head or goal 13 on himself (L575-600), and the grab goes
                //    back to ph0.
                // Equal sides brawl again on every return and neither function ends
                // that; the recode's 8-round bail does, so the order always ends. The
                // other resisting classes' vt+0x130 is not read: they keep the roll.
                if (bout_of(ti1 - 1) != nullptr) return false;
                const auto fail_grab = [&] {
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    o.set_phase(7);
                    s.scan_count = 0;
                    debrief(target);
                    return true;
                };
                if (!bout_side_matches(s.entity_index, ti1 - 1)) return fail_grab();
                bool known = false;
                if (target->gang >= 0 && target->gang < 4) {
                    const auto& ents = entities.all();
                    known = ((e.identity_known_mask >> target->gang) & 1) != 0;
                    for (std::uint32_t f : e.squad)
                        if (f != 0 && f <= ents.size() &&
                            ((ents[f - 1].identity_known_mask >> target->gang) & 1) != 0)
                            known = true;
                }
                if (known && bout_side_matches(ti1 - 1, s.entity_index)) {
                    if (++s.scan_count >= 8) return fail_grab();
                    if (is_gun_code(target->weapon)) {
                        engage(ti1 - 1, my_index1, e.id);
                        if (!is_gun_code(e.weapon)) return fail_grab();
                        engage(s.entity_index, ti1, target->id);
                        return false;
                    }
                    telegram_event(TelegramKind::Fight, s.entity_index + 1);
                    telegram_event(TelegramKind::Fight, ti1);
                    bout_brawl(ti1 - 1, my_index1, movement, rng);
                    const std::uint32_t head = bout_head_of(ti1);
                    if (head != 0) {
                        bout_brawl(s.entity_index, head, movement, rng);
                    } else if (!in_close_combat(s.entity_index)) {
                        bout_push(s.entity_index, ti1, e.facing, movement, rng);
                    }
                    return false;
                }
                s.scan_count = 0;            } else if (resists) {
                if (cooling(s.fire_cooldown)) return false;
                s.fire_cooldown = 10;
                bool subdued = true;
                if (world_.combat) {
                    const int atk = skill_class(e.intimidation);
                    // The grab's CC defender (@0x4651EF): 17/19 the
                    // melee byte, 28/29/31 Stealth, the other resisters
                    // (18/20, 26/27/30) roll 1..4.
                    const int def = cc_defender_class(
                        *target, rng, is_gang_command(*target, ti1, world_.gang_command));
                    subdued = cc_swing(*world_.combat, atk, def, /*fists*/ 0,
                                       /*range*/ 0, rng);
                }
                if (!subdued) {
                    if (++s.scan_count >= 8) {
                        // Bodyguards/target hold out: bark, Msg_OrderFailed.
                        push_feedback(s.entity_index, o.kind, kRefusalNone);
                        o.set_phase(7);
                        s.scan_count = 0;
                        debrief(target);
                        return true;
                    }
                    return false;
                }
                s.scan_count = 0;
            }
            // Seize: escort-controller attach (0x5212C0/0x5214F0 — the SAME
            // class the police arrest escort uses) + city abduction list.
            // The seize is the retail Msg_Kidnapped broadcast (0x4808C0 via
            // 0x4018D4): the captive reports "I've been kidnapped!".
            target->arrested = true;
            target->escort_officer = my_index1;
            movement.cancel_goto(ti1 - 1);
            // CANCEL-GOTO-REVIEW: the seized victim's vt+0x130 (0x462DB0 /
            // 0x462EF0) empties his goal stack (0x407FD1); the step is the walk goal's
            // (0x5D2740 L605-L610), so he stops where he stands.
            movement.halt_walk(*target, ti1 - 1, rng);
            movement.hold(ti1 - 1);
            abductions_.push_back({my_index1, ti1});
            telegram_event(TelegramKind::Kidnapped, ti1);
            // Kidnapping is a filed crime (investigation hooks 0x4A69F0).
            if (world_.justice)
                world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                           s.entity_index, ti1,
                                           target->fine_col, target->fine_row,
                                           world_.grid, rng);
            o.set_phase(3);   // return-leg with the captive
            s.leg_active = false;
            return false;
        }
        case 3: {
            // ph3: walk home with the captive in tow (dest := home, GoTo
            // semantics with flags|0x10 PLANNED).
            if (!still_mine()) return lost_captive();
            o.flags |= kOrderPlanned;
            target->fine_col = e.fine_col;
            target->fine_row = e.fine_row;
            const std::uint16_t hc =
                o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
            const std::uint16_t hr =
                o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
            if (!s.leg_active) {
                // An interior seize leaves the captor on an unwalkable
                // cell — step out through the pavement ring first (the
                // bomb-plant leave-leg precedent) so the home leg routes.
                // S39 (.2): unless the door scan finds the building's
                // door, which the walk's plan leaves by (MovementSystem::door_start).
                if (!movement.walkable(e.fine_col, e.fine_row) &&
                    !movement.door_start(e.fine_col, e.fine_row)) {
                    bool out = false;
                    for (int radius = 1; radius <= 2 && !out; ++radius)
                        for (int dy = -radius; dy <= radius && !out; ++dy)
                            for (int dx = -radius; dx <= radius && !out;
                                 ++dx) {
                                if (std::max(std::abs(dx), std::abs(dy)) !=
                                    radius)
                                    continue;
                                if (!movement.walkable(e.fine_col + dx,
                                                       e.fine_row + dy))
                                    continue;
                                e.fine_col = static_cast<std::uint16_t>(
                                    e.fine_col + dx);
                                e.fine_row = static_cast<std::uint16_t>(
                                    e.fine_row + dy);
                                out = true;
                            }
                }
                movement.ensure_agent(s.entity_index);
                // Retail registers the prisoner (0x4D45B0 phase 6,
                // 04D/004D45B0.txt L942-963) only with the captor and the
                // victim both on the gang's hideout cell (gang +720 / +722);
                // a walk that ended anywhere else is LABEL_246: the done bit
                // and nobody registered. The leg went to the hideout cell
                // itself, inside a building: its first plan gave up, and
                // goto_done was taken for the arrival, so custody registered
                // at the grab. The leg goes to the hideout's door cell
                // (home_door_cell) and only its arrival registers.
                int dc = hc, dr = hr;
                if (!home_door_cell(movement, e.fine_col, e.fine_row, hc, hr, dc, dr)) {
                    release_captive(target, ti1);   // no cell to walk home to
                    o.set_phase(6);
                    debrief(target);
                    return true;
                }
                // S39: the walk home (0x4D45B0 -> 0x407068 = 0x564060) ends at the
                // hideout's door point when the scan finds it (walk_to_door).
                walk_to_door(movement, hc, hr, dc, dr);
                if (!movement.order_goto(s.entity_index, dc, dr)) {
                    // Sealed hideout: custody registers on the spot.
                    o.set_phase(2);
                    return false;
                }
                s.leg_active = true;
            } else if (movement.goto_done(s.entity_index)) {
                s.leg_active = false;
                if (!movement.goto_arrived(s.entity_index)) {
                    // LABEL_246: he is not at the hideout. No prisoner, no
                    // Msg_OrderFailed; the grab is let go.
                    release_captive(target, ti1);
                    o.set_phase(6);
                    debrief(target);
                    return true;
                }
                o.set_phase(2);
            }
            return false;
        }
        case 2: {
            // ph2 at the hideout: CUSTODY REGISTRATION (retail ph6->ph7,
            // @0x4D5766: the report entry + the gang+0x17C prisoner record;
            // the armed captor's victim already submitted via 0x4E1790).
            // The order COMPLETES here; the captive stays arrested +
            // controlled at the hideout until the prisoner-choice
            // layer (weekly) resolves it — no tick timer exists in retail.
            if (!still_mine()) return lost_captive();
            target->fine_col = e.fine_col;
            target->fine_row = e.fine_row;
            // The Order.money ransom stand-in (open (c): the real
            // amount is the victim gang's unrecovered AI response) books at
            // custody when an issuer set it; live issue paths leave it 0.
            if (world_.gangs && o.money > 0 && target->gang >= 0 &&
                static_cast<std::size_t>(target->gang) < world_.gangs->size() &&
                e.gang >= 0 &&
                static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
                GangDef& victim_gang =
                    (*world_.gangs)[static_cast<std::size_t>(target->gang)];
                GangDef& my_gang =
                    (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                const std::int64_t pay =
                    victim_gang.cash < o.money ? victim_gang.cash : o.money;
                if (pay > 0) {
                    victim_gang.cash -= pay;
                    victim_gang.ledger.protection_paid += pay;
                    my_gang.cash += pay;
                    my_gang.ledger.illegal_income += pay;   // ransom lane
                }
            }
            for (Abduction& ab : abductions_)
                if (ab.captor_index1 == my_index1 &&
                    ab.captive_index1 == ti1) {
                    ab.held = true;
                    draw_prisoner_told(ab, entities);
                }
            o.set_phase(6);   // retail ph6/7: custody verified + registered
            debrief(target);
            return true;
        }
        case 4:
        case 5:
            // Legacy-resume arms (a pre-W21 save mid-handover): finish the
            // old model's release so those files complete gracefully.
            release_captive(target, ti1);
            debrief(target);
            return true;
        default:
            // ph6/ph7: abort/cleanup (group flags cleanup +0x150 &= ~0xC).
            release_captive(target, ti1);
            debrief(target);
            return true;
    }
}

// Tail (0x1D): follow at distance without engaging. Completes only when the
// target is gone (the original's tail order runs until cancelled).
bool OrderSystem::execute_tail(Slot& s, Entity& e, const Order& o,
                               MovementSystem& movement, EntityStore& entities) {
    Entity* target = find_target(o, entities);
    if (!target || !target->on_map()) return true;
    const int range =
        std::max(std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                 std::abs(static_cast<int>(target->fine_row) - e.fine_row));
    if (range > 4) chase_target(s, e, *target, movement, 3);
    else if (s.leg_active) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
    }
    return false;
}

// Guard location/position (0x01/0x1E, exec 0x4CBD00): walk to the order's
// destination and hold it. Guards hold forever.
bool OrderSystem::execute_guard(Slot& s, Entity& e, const Order& o,
                                MovementSystem& movement, IRng& rng) {
    // A hold released by the watch strip's Continue (0x4DC2E0
    // sets +12 |= 1 and empties its sub-goal stack, 0x5631B0) ends here at
    // its next step. Nothing else sets the bit on a guard order.
    if (o.flags & kOrderDone) {
        // CANCEL-GOTO-REVIEW: that 0x5631B0 took the step with the walk goal
        // (0x5D2740 L605-L610): a guard released on his way to the post stands there.
        if (s.leg_active) {
            movement.cancel_goto(s.entity_index);
            movement.halt_walk(e, s.entity_index, rng);
        }
        return true;
    }
    const std::uint16_t gc = o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
    const std::uint16_t gr = o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
    const int here = std::max(std::abs(static_cast<int>(gc) - e.fine_col),
                              std::abs(static_cast<int>(gr) - e.fine_row));
    // Where the walk to the post can end: the post, or the nearest walkable
    // cell of its radius 1..2 ring (a post indoors is stood at its door).
    int tc = gc, tr = gr;
    bool found = movement.walkable(tc, tr);
    for (int radius = 1; radius <= 2 && !found; ++radius)
        for (int dy = -radius; dy <= radius && !found; ++dy)
            for (int dx = -radius; dx <= radius && !found; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (movement.walkable(gc + dx, gr + dy)) {
                    tc = gc + dx;
                    tr = gr + dy;
                    found = true;
                }
            }
    // He is on post within a cell of it, or on that door cell when
    // the pavement starts two cells out (a block-centre post with all eight
    // neighbours built). At two cells the walk arrived and "within one" was
    // never met: the arrived leg was ordered again on every tick.
    const int reach =
        found ? std::max(1, std::max(std::abs(tc - static_cast<int>(gc)),
                                     std::abs(tr - static_cast<int>(gr))))
              : 1;
    if (here > reach) {
        // Retail's Guard, phase 1 (0x4CBD00, 04C/004CBD00.txt
        // L84-150): the route goal has ended; when the arrival test (0x609F40
        // through thunk 0x4046A6) fails he barks (samples 4 / 5),
        // Msg_OrderFailed goes out (0x40818E, order flags & 0xA0) and the
        // order's done bit is set. A leg that gave up was ordered again on
        // every tick instead: the Guard never ended and its walker spent a
        // plan a tick.
        if (s.leg_active && movement.goto_done(s.entity_index) &&
            !movement.goto_arrived(s.entity_index)) {
            s.leg_active = false;
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        if (!s.leg_active || movement.goto_done(s.entity_index)) {
            movement.ensure_agent(s.entity_index);
            if (!found) {
                // An unreachable post reports (retail
                // 0x4CBD00 GuardLocation carries the 0x40818E wire) —
                // the guard never stood it.
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (!movement.order_goto(s.entity_index, tc, tr)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            s.leg_active = true;
        }
        return false;
    }
    s.leg_active = false;
    // On post = arrived at the guard cell (goal-arrival reveal).
    reveal_arrival(e, gc, gr);
    // On post he stands (0x4CBD00's done arm: Stop 12000 and the walk restart). The
    // executor itself looks at nobody: who a standing man fires on is the hood
    // tick's look (0x6F22D0's goal-1 cadence, AcquireTarget 0x6F76B0) with its
    // keep test, which drops a gang man at Alliance or Peace
    // (World::threat_kept, sim/street_look.cpp). The old scan here shot the
    // nearest man of any other gang within five cells whatever the stance: with
    // the hit tables wired that is what set the rivals at each other inside
    // the first ten weeks.
    return false;
}

// ---- the police post squad's order --------------------
// Retail: the station-post former 0x574DF0 makes a squad (a new 0xCC tag-18
// head, vt 0x782360) and books it a kind-0x1E order at the 0x6071E0 door point
// whose template flags carry bit 0 (0x5751D9; setOrder 0x745860 -> 0x568810 ->
// 0x567220 copies it to the runtime order's +12, the done bit). The squad
// dispatcher 0x743CE0 runs the kind's tick when the squad's goal stack is
// empty: case 0x1E is 0x747290 (case 0x15, 0x7477D0, is the RAID tick).
// Recode: the head is the post's first constable (X2's reduction) and runs
// 0x747290 below; the squad's goal stack is his walk (s.leg_active) and the
// Stop(0, 12000) wait (s.wait_ticks). His men run what they are handed.
bool OrderSystem::police_post_order(const Entity& e, const Order& o) {
    return e.raw_tag >= 17 && e.raw_tag <= 20 && o.target_index1 != 0 &&
           (o.kind == OrderKind::GuardPosition || o.kind == OrderKind::Stand);
}

void OrderSystem::police_post_men(std::size_t head, const EntityStore& entities,
                                  std::vector<std::uint32_t>& out) {
    const auto& all = entities.all();
    if (!post_men_built_) {
        post_men_.clear();
        for (const Slot& ms : slots_) {
            const Order* mo = ms.q.current();
            if (!mo || ms.entity_index >= all.size()) continue;
            if (!police_post_order(all[ms.entity_index], *mo)) continue;
            if (mo->target_index1 - 1 == ms.entity_index) continue;   // the head himself
            post_men_.emplace_back(mo->target_index1 - 1, ms.entity_index);
        }
        post_men_built_ = true;
    }
    out.clear();
    for (const auto& [h, m] : post_men_) {
        if (h != head || m >= all.size() || !all[m].alive || all[m].custody) continue;
        const Slot* ms = slot_for(m);
        const Order* mo = ms ? ms->q.current() : nullptr;
        if (mo && police_post_order(all[m], *mo) && mo->target_index1 == head + 1)
            out.push_back(m);
    }
}

// 0x744FE0: a man is idle with no order, an order of kind 4, or a top goal
// that is a wait (Stop with +0xA set, 12, or 6 over such a Stop). The recode's
// men are on Stand (idle) or walking a handed leg (goal 2: not idle).
bool OrderSystem::police_post_idle(std::size_t head, const EntityStore& entities) {
    std::vector<std::uint32_t> men;
    police_post_men(head, entities, men);
    for (const std::uint32_t m : men) {
        const Slot* ms = slot_for(m);
        const Order* mo = ms ? ms->q.current() : nullptr;
        if (mo && mo->kind != OrderKind::Stand) return false;
    }
    return true;
}

// 0x747F90 (squad vt+0xC8): every man not dead or arrested (+0x24 &
// 0x38000000) gets a copy of the squad's order (0x568CF0) re-rooted at his own
// position (0x565F00). 0x565F00 runs 0x562990 on each leg goal of the copy:
// the leg's end byte along its axis moves by 8 * (rand(2 / 3) % 4), up when
// rand % 2 (the sign draw first), re-rolled until the spot passes 0x609AC0
// (a street cell's walkable quadrant; at most 25 rolls inside 0..95), and
// the cross axis keeps the byte he walks on. That is how each man ends 0..24
// sub from the head (C13 s3: 6531 at (82,33) beside his head's (82,49)).
// LANE-CHAIN (.4): with the head and the man both on the post
// cell, the copy is retail's lane chain: the head's 0x565120 goals, 0x565E40's prefix
// route from the man to the first of them, 0x562990 on every goal, then 0x563670's
// drop / merge / corner cut (MovementSystem::lane_copy), and the man walks those goals
// from the hand-off (0x747F90 hands the goal list over; vt+0x80 starts it). W4 (W4.1): a
// man off the post cell (or under a head off it) copies the same way, his prefix
// being 0x564060's long route (0x5642C0 -> 0x563DB0 -> 0x564850) and every goal rolled
// (MovementSystem::lane_far); he walks retail's goals, not the ped router's planned path.
void OrderSystem::police_post_hand_off(std::size_t head, const Order& o, bool walk,
                                       MovementSystem& movement, EntityStore& entities,
                                       IRng& rng) {
    std::vector<std::uint32_t> men;
    police_post_men(head, entities, men);
    const auto& all = entities.all();
    // The squad's goals: 0x564060 inside one cell is one 0x565120 (flag 0), from the
    // head's position to the dest Pos6.
    const Entity& hd = all[head];
    const bool head_in = hd.fine_col == o.dest_col && hd.fine_row == o.dest_row;
    const std::vector<MovementSystem::LaneGoal> squad =
        head_in ? MovementSystem::lane_route(hd.sub_x, hd.sub_y, o.dest_sub_x, o.dest_sub_y)
                : std::vector<MovementSystem::LaneGoal>{};
    // W4 (.1): the same goals in world px, for a man off the post cell. A head off
    // the cell routes by 0x564060's long arm (route_goals; his own walk is that route, planned
    // with his first re-plan count). REDUCTION: when his plan fell back to the BFS (ped_path
    // refused the route) the men still copy the router's goals.
    std::vector<MovementSystem::WorldGoal> squad_far;
    if (walk) {
        if (head_in) {
            for (const MovementSystem::LaneGoal& g : squad)
                squad_far.push_back({o.dest_col * 96 + g.sx, o.dest_row * 96 + g.sy, g.gx, g.gy,
                                     g.cut});
        } else {
            movement.route_goals(head, hd.fine_col, hd.fine_row, hd.sub_x, hd.sub_y, o.dest_col,
                                 o.dest_row, o.dest_sub_x, o.dest_sub_y, 1, squad_far);
        }
    }
    const auto quad = [&](int sx, int sy) {
        return movement.street_quadrant(o.dest_col, o.dest_row, sx, sy);
    };
    const auto roll = [&](int base, int col, int row, int other, bool y_axis) {
        int v = base;
        for (int tries = 0; tries < 25;) {
            const bool up = (rng.next_u32() % 2u) != 0;
            const int k = 8 * static_cast<int>(rng.next_u32() % 4u);
            const int nv = up ? base + k : base - k;
            if (nv < 0 || nv > 0x5F) continue;   // `<= 0x5Fu` on the unsigned word
            ++tries;
            v = nv;
            if (movement.street_quadrant(col, row, y_axis ? other : nv, y_axis ? nv : other))
                break;
        }
        return v;
    };
    for (const std::uint32_t m : men) {
        Slot* ms = slot_for(m);
        if (!ms) continue;
        Order c;
        std::vector<MovementSystem::LaneGoal> lane;
        bool chain = false;
        if (walk) {
            c = o;
            const Entity& me = all[m];
            const bool inside = me.fine_col == o.dest_col && me.fine_row == o.dest_row;
            if (inside && !squad.empty()) {
                chain = true;
                lane = MovementSystem::lane_copy(me.sub_x, me.sub_y, squad, rng, quad);
                c.dest_sub_x = lane.empty() ? me.sub_x : lane.back().sx;
                c.dest_sub_y = lane.empty() ? me.sub_y : lane.back().sy;
            } else if (!squad_far.empty() &&
                       movement.lane_far(m, me.fine_col, me.fine_row, me.sub_x, me.sub_y,
                                         squad_far, rng, lane)) {
                // W4: 0x565E40's prefix is 0x564060's long route to the squad's first goal;
                // 0x562990 rolls each of its goals and the squad's, 0x563670 cuts them.
                chain = true;
                c.dest_sub_x = lane.back().sx;
                c.dest_sub_y = lane.back().sy;
            } else {
                // No route (PedRouter refused): one roll per axis, as before (CHOICE).
                lane.clear();
                const int y = roll(o.dest_sub_y, o.dest_col, o.dest_row,
                                   inside ? me.sub_x : o.dest_sub_x, true);
                const int x = roll(o.dest_sub_x, o.dest_col, o.dest_row, y, false);
                c.dest_sub_x = static_cast<std::int8_t>(x);
                c.dest_sub_y = static_cast<std::int8_t>(y);
            }
        } else {
            // A copy with no goal: he stands (C13: kind 4 / Stop). One who
            // already stands on it is left as he is.
            const Order* mo = ms->q.current();
            if (mo && mo->kind == OrderKind::Stand && !ms->leg_active) continue;
            c.kind = OrderKind::Stand;
            c.flags = kOrderAutoIssued;
            c.target_index1 = static_cast<std::uint32_t>(head) + 1;
        }
        if (ms->leg_active) {
            movement.cancel_goto(m);
            // STOP-PUSH-WALK: the goal-less copy replaces his walk. 0x747F90 copies
            // the head's order onto him by 0x40145B = 0x568CF0, which deletes his goal list
            // (+0x5C loop) and clones the head's; the head's holds only the Stop(0, 12000)
            // 0x747290 pushed on an empty list (0x743CE0 runs the exec only when 0x4033EB
            // finds no goal, L112-L117), so 0x565E40 finds no Walk goal to prefix. The step is
            // the walk goal's own (0x5D2740 L605-L610): he stands where he is.
            if (!walk) movement.halt_walk(entities.all_mutable()[m], m, rng);
        }
        reset_slot(*ms);
        ms->q.assign(c);
        // LANE-CHAIN: the copied goals run from the hand-off.
        if (chain && !lane.empty()) {
            movement.ensure_agent(m);
            if (movement.order_goto(m, o.dest_col, o.dest_row)) {
                movement.set_dest_sub(m, c.dest_sub_x, c.dest_sub_y);
                movement.set_lane(m, lane);
                ms->leg_active = true;
            }
        }
    }
}

void OrderSystem::execute_police_post(Slot& s, Entity& e, Order& o, MovementSystem& movement,
                                      EntityStore& entities, IRng& rng) {
    movement.ensure_agent(s.entity_index);
    movement.set_controlled(s.entity_index, true);
    const std::size_t head = o.target_index1 - 1;
    const auto stand = [&] {
        if (s.leg_active) movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        Order st;
        st.kind = OrderKind::Stand;
        st.flags = kOrderAutoIssued;
        st.target_index1 = o.target_index1;
        s.q.replace_current(st);
    };
    if (head != s.entity_index) {
        // A man runs the goals he holds. A copy with a walk (phase 1, the
        // done bit clear) walks to his rolled spot; with none (the done bit,
        // or phase 0) he has no goal and stands. C13 s3: each man ends his
        // walk with no goal for a tick, then holds kind 4 / Stop.
        if (o.phase() == 1 && !(o.flags & kOrderDone)) {
            if (!s.leg_active) {
                if (movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
                    movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                    s.leg_active = true;
                    return;
                }
            } else if (!movement.goto_done(s.entity_index)) {
                return;
            }
        }
        stand();
        return;
    }
    // The head: 0x747290 (074/00747290.txt).
    if (waiting(s.wait_ticks)) return;   // Stop(0, 12000) on the squad's goal stack
    std::vector<std::uint32_t> men;
    if (o.flags & kOrderDone) {
        // Done bit: v6 = nobody of the squad (head or man) on the dest cell.
        bool v6 = e.fine_col != o.dest_col || e.fine_row != o.dest_row;
        police_post_men(head, entities, men);
        const auto& all = entities.all();
        for (const std::uint32_t m : men)
            if (all[m].fine_col == o.dest_col && all[m].fine_row == o.dest_row) v6 = false;
        if (v6) {
            // 0x565C30(0, 12000): Stop with +8 = 12000, then vt+0xC8 / vt+0x80.
            if (s.leg_active) movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = 12000;
            police_post_hand_off(head, o, false, movement, entities, rng);
            return;
        }
        o.flags = static_cast<std::uint16_t>(o.flags & ~kOrderDone);
        o.set_phase(0);
        return;
    }
    switch (o.phase()) {
        case 0: {
            // Not idle: Stop(1, 0) + vt+0x80, the squad waits for its men.
            if (!police_post_idle(head, entities)) {
                if (s.leg_active) movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                return;
            }
            o.set_phase(1);
            // 0x744A70: post squads have no car (+0xB8), so the order's kind
            // byte goes to 0 for 0x568870, whose case 0 routes the squad's
            // position to the dest Pos6 (0x564060); vt+0xC8 then copies it to
            // the men and vt+0x80 starts the head's goal. Standing on the Pos6
            // already, the route has no goal and the men have none to copy.
            const bool there = e.fine_col == o.dest_col && e.fine_row == o.dest_row &&
                               e.sub_x == o.dest_sub_x && e.sub_y == o.dest_sub_y;
            s.leg_active = false;
            if (!there && movement.order_goto(s.entity_index, o.dest_col, o.dest_row)) {
                movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                // LANE-CHAIN: on the post cell the head walks 0x565120's goals (the minor
                // axis first; X5.4: the recode took y first).
                if (e.fine_col == o.dest_col && e.fine_row == o.dest_row)
                    movement.set_lane(s.entity_index,
                                      MovementSystem::lane_route(e.sub_x, e.sub_y,
                                                                 o.dest_sub_x, o.dest_sub_y));
                s.leg_active = true;
            }
            police_post_hand_off(head, o, s.leg_active, movement, entities, rng);
            return;
        }
        case 1:
            if (s.leg_active && !movement.goto_done(s.entity_index)) return;   // the route runs
            s.leg_active = false;
            // Idle: the done bit; otherwise Stop(1, 0) until the men stand.
            if (police_post_idle(head, entities)) o.flags |= kOrderDone;
            return;
        default:
            return;
    }
}

// The Ambush exec 0x4D2840. An empty blob A ends
// the order (flags |= 1). ph0: once the squad is gathered (vt+0xD0 =
// 0x4C5F70, squad_gathered; else the 0x565C30 stand) route to a 0x4D9280
// random area point, phase 1; ph1 (the route goal done): with bit 8 (the job card's
// wait option) clear it and 0x4DC130 — a GuardPosition (0x1E) hold pushed
// over the order at the stand plus the Msg_OrderWaiting line (0x481480) —
// else back to ph0 for the next point. The order loops until cancelled or
// the week flush (no kill completion: the old "springs once" guard reading
// had no retail basis). Reduction: the roaming squad fires through the
// recode's reactive layer only; the wait hold engages from its post
// (execute_guard).
bool OrderSystem::execute_ambush(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement, EntityStore& entities,
                                 IRng& rng) {
    (void)entities;   // the squad lists ride the leader entity
    seed_area(o);
    if (o.area.empty() || o.area.count() == 0) o.flags |= kOrderDone;
    if (o.flags & kOrderDone) return true;
    switch (o.phase()) {
        case 0: {
            if (!squad_gathered(e)) return false;   // vt+0xD0 0x4C5F70: wait
            int tc = 0, tr = 0;
            if (!random_area_point(o, movement, rng, tc, tr)) return false;
            movement.ensure_agent(s.entity_index);
            if (!movement.order_goto(s.entity_index, tc, tr)) return false;
            o.dest_col = static_cast<std::uint16_t>(tc);
            o.dest_row = static_cast<std::uint16_t>(tr);
            o.set_phase(1);
            s.leg_active = true;
            return false;
        }
        case 1: {
            if (s.leg_active && !movement.goto_done(s.entity_index)) return false;
            s.leg_active = false;
            if (o.flags & kOrderNoDistract) {
                o.flags = static_cast<std::uint16_t>(o.flags & ~kOrderNoDistract);
                Order hold;
                hold.kind = OrderKind::GuardPosition;
                hold.flags = kOrderAutoIssued;
                hold.dest_col = e.fine_col;
                hold.dest_row = e.fine_row;
                if (telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderWaiting,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
                s.q.preempt(hold);
                return false;
            }
            o.set_phase(0);
            return false;
        }
        default:
            o.flags |= kOrderDone;
            return true;
    }
}

// Business sabotage (Raid 0x15 / SmashUp 0x1B): walk to the business, apply
// the damage model on arrival:
//  - raid: LOOT ROLL off the weekly-profit word (the retail vt+0x110
//    0x626620: profit·skill/126 + profit/2, skill = the raider's business
//    byte +0xAF), close 4 weeks, crime(21). (QA round 4): the old
//    reduction emptied the cell's whole ACCUMULATED till — city-run tills
//    grow unbounded (0x626DC0 has no civilian drain), so one raid on an
//    old rich business banked a five-figure single-week treasury spike
//    through the remit lane (round-3 soak: g3's $83.5k legal-lane week).
//    Retail never touches the till in the raid path; the recode debits it
//    up to the loot (conserving-money reading, like the depot lanes).
//  - smash-up: half the till destroyed (area damage T:0x407D6A), close 2
//    weeks, crime(27).
// Bomb (0x19) and Torch (0x1C) run their own phase machines — the damage
// arrives through the FireSystem projectile fuse + cell violence event.
bool OrderSystem::execute_sabotage(Slot& s, Entity& e, Order& o,
                                   MovementSystem& movement,
                                   EntityStore& entities, IRng& rng) {
    if (!world_.grid) return true;
    Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
    Cell* c = c0;
    if (c0 && (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c0->master_col, c0->master_row);
    if (!c0 || !c || !c->is_business()) {
        // The class-breach arm reports (the target stopped being
        // a business mid-walk — demolition/churn; retail 0x4D2250 raid and
        // 0x4D3290 smash both carry the 0x40818E wire).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    // DOOR-ANCHOR-B: the raid 0x4D2250 and the smash's walk-in arm 0x4D3290 (flags
    // bit2 set, L64-L84) approach by phase 0's 0x607530 point and 0x4C5810, phase 1's
    // 0x609F40 && 0x4DD1B0, the smash's also !0x403F44 (0x4C6A10, police at the site); the
    // smash's throw arm (bit2 clear) by 0x402333 = 0x60B5C0's street point and its own
    // phase 1 (Stop(0, 166) while watched; business_door_leg). A dest with no door keeps
    // the recode's travel leg (pavement anchor, within one).
    const int arm = o.kind == OrderKind::Raid ? kLegRaid
                    : (o.flags & kOrderAreaSmall) != 0 ? kLegWalkIn
                                                       : kLegThrow;
    if (o.phase() == 0) {
        const int leg = business_door_leg(s, e, o, movement, entities, rng, arm);
        if (leg == 0) return false;
        if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                                  std::abs(static_cast<int>(o.dest_row) - e.fine_row));
        if (leg == -2 && here > 1) {
            Entity fake;   // destination as a pseudo-target for the shared chase
            fake.fine_col = o.dest_col;
            fake.fine_row = o.dest_row;
            chase_target(s, e, fake, movement, 1);
            return false;
        }
    }

    // SmashUp's bit2-CLEAR arm (0x4D3290 ph1 @0x4D37FC
    // sub_405C5E(&site, 1, 1), then sub_40124E(0, 32) and the 0x5D7FA0 face
    // @0x4D3829): the Stop(32) pushed LAST runs first, then the Throw
    // goal flies an armed incendiary (kind 1) at the site; ph2 then books
    // the success arm below. The recode keeps its adjacency travel leg.
    const bool smash_throw = o.kind == OrderKind::SmashUpBusiness &&
                             (o.flags & kOrderAreaSmall) == 0;
    if (smash_throw) {
        if (o.phase() == 0) {
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            face_site(e, o);
            s.wait_ticks = 32;
            s.hold_ticks = 0;
            o.set_phase(5);
            return false;
        }
        if (waiting(s.wait_ticks)) return false;
        if (!run_throw_goal(s, e, o, 1, true)) return false;
    }

    switch (o.kind) {
        case OrderKind::Raid: {
            // Retail loot roll (0x626620): weekly profit scaled by the
            // raider's BUSINESS byte (+0xAF -> the recode's stealth, the
            // same positional mapping as the runner pct in)
            // — profit·skill/126 + profit/2, never the accumulated till.
            // Bounded haul; the till funds it so money conserves (the
            // city till can also be smaller than the roll).
            const int profit = c->biz_profit > 0 ? c->biz_profit : 0;
            std::int32_t loot =
                profit * static_cast<int>(e.stealth) / 126 + profit / 2;
            if (loot > c->biz_till) loot = c->biz_till;
            if (loot > 0) {
                e.till += loot;
                c->biz_till -= loot;
            }
            // 0x626620 sets the window bit (the week's tick earns
            // nothing, 0x627A20) and the exec drops the block's land value 16
            // (@0x4D2791). No closure: 0x4D2250 calls no vt+0xBC timer.
            c->order_flags |= 0x20;
            block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 16);
            // (0x4D2250 @0x4D26F9..0x4D2728): a tag-28 front's gang
            // books +12 through 0x40524A; a tag-30 host takes its own
            // vt+0x6C raw add +16 (0x5A2B10, no floor). A civilian keeper's
            // gang-less arm moves no gang book.
            if (world_.gangs) {
                const CellOccupier occ = cell_occupier(*c, entities);
                if (occ.cls == 28)
                    gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 12,
                                          "front raided");
                else if (occ.cls == 30)
                    gang_hostility_raw_add(*world_.gangs, occ.gang, e.gang, 16,
                                           "gang premises raided");
            }
            break;
        }
        case OrderKind::SmashUpBusiness: {
            // The occupier is read BEFORE the strike (0x4D3290 vt+0xA8
            // @ph3 precedes the vt+0xD0 call).
            const CellOccupier occ = cell_occupier(*c, entities);
            if (!smash_throw && world_.fire) {
                // The bit2-SET walk-in arm (0x4D3290 ph3): the
                // site cell's own violence event vt+0xD0(3, this) (@0x4D35C4
                // = 0x524820, fire kind 3) strikes it directly, THEN the
                // resting kind-1 incendiary is planted (@0x4D360D
                // sub_407194(1, &site, 0, this, 1)) — it strikes again when
                // its 166-tick fuse burns down.
                const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
                world_.fire->cell_violence_event(strike_context(world_),
                                                 o.dest_col, o.dest_row, 3,
                                                 me1, rng);
                world_.fire->spawn_projectile(1, o.dest_col, o.dest_row, me1,
                                              rng);
            }
            c->biz_till /= 2;
            // 0x4D3290 drops the block's land value 8 (both arms);
            // it calls no vt+0xBC closure timer.
            block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 8);
            // (0x4D3290 @0x4D3637 / ph2 twin): a gang-held occupier
            // (tag 28 front / tag 30 host) books +33 on its gang through
            // 0x40524A — any struck cell type (no 3/9 gate in this exec);
            // then the 0x4DE430 cascade at the FIXED magnitude 100
            // (@0x4D36A4 / @0x4D39EA — the old port fed the destroyed half
            // of the till in as the "damage value").
            if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
                gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 33,
                                      "gang business smashed");
            FireSystem::violence_cascade(cascade_context(world_), e.gang, 100,
                                         cascade_victim_of(c, occ, entities),
                                         (o.flags & kOrderAreaSmall) != 0);
            break;
        }
        default:
            break;
    }
    // The strike's hostility is the executor's direct book bump
    // above and nothing else — the old +16 echo into the
    // victim's +0x52C window was invented (retail never writes it).
    if (world_.justice)
        world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                   s.entity_index, 0, c->fine_col, c->fine_row,
                                   world_.grid, rng);
    return true;
}

// The person Throw goal (type 8). The push 0x5659F0 stores the
// site Pos6 (+8), released = 0 (+14), the projectile kind (+15) and armed
// (+16); the tick 0x6F22D0 case 8 advances the anim frame by the tickScale
// and, once it reaches 8, sets released, bumps the throw counter (+0x314,
// unmodeled) and — when |dx| > 30 or |dy| > 30 fine units (96*dCell -
// subA + subB, thrower -> site) — spawns the targeted projectile
// sub_407194(kind, &person+4, &site, person, armed) (0x721AC0's thrown
// branch). Documented reductions: the recode Order carries no site sub-
// cell bytes (the site is the cell centre 48/48); the anim frame starts
// at 0 on the push; and the goal ends at the release (retail plays the
// rest of the throw anim row first — its length lives in the person anim
// table the recode does not carry).
bool OrderSystem::run_throw_goal(Slot& s, const Entity& e, const Order& o,
                                 int kind, bool armed) {
    s.hold_ticks = static_cast<std::uint16_t>(s.hold_ticks + tick_scale_);
    if (s.hold_ticks < 8) return false;
    constexpr std::int8_t kSiteSub = 48;
    const int dx = 96 * (static_cast<int>(o.dest_col) - e.fine_col) - e.sub_x +
                   kSiteSub;
    const int dy = 96 * (static_cast<int>(o.dest_row) - e.fine_row) - e.sub_y +
                   kSiteSub;
    if ((std::abs(dx) > 30 || std::abs(dy) > 30) && world_.fire)
        world_.fire->spawn_thrown_projectile(
            kind, e.fine_col, e.fine_row, e.sub_x, e.sub_y, o.dest_col,
            o.dest_row, kSiteSub, kSiteSub,
            static_cast<std::uint32_t>(s.entity_index) + 1, armed);
    // @0x6F5BC5 bumps +0xC5 at the release; 0x6A89D0 action 0xB
    // plays 48 for the gang classes.
    if (e.raw_tag >= 28 && e.raw_tag <= 31)
        push_combat_cue(CombatSoundCue::kAnimThrow, e, s.entity_index, false);
    return true;
}

// Bomb business (0x19, exec 0x4D2950) — TWO machines selected by flags bit2
// (the UI tri-state "small area": the old port had the arms
// swapped — the note):
//   bit2 SET (plant): walk in (vt+0x8C(col, row, 11, 3, 0)) -> the order+8
//     countdown -> plant the resting kind-3 projectile (@0x4D2C59
//     sub_407194(3, &site, 0, this, 1)) -> the recode's leave-building leg
//     + Stop(166) safety wait -> done.
//   bit2 CLEAR (throw): route out (sub_402333) -> ph1 Stop(32) + face
//     (0x5D7FA0 @0x4D2F40) -> ph2 push the Throw goal (@0x4D3086
//     sub_405C5E(&site, 3, 1)): a FLYING bomb that detonates on impact.
// The planted fuse lives on the projectile; the blast damage arrives via
// FireSystem::cell_violence_event when it burns down / lands. Bomb stock: the gang's +0x340
// word, kOrderBombSlot (S28: it read slot 4, which no retail word fills; 0x4D2950 @0x4D2CE1).
// NOT PORTED: 0x4D2950 L176-L178 / L302-L304 decrement the head's (+0xC0) +0x198 when
// head+0x198 > 0 or gang+0x340 > 0, and never the gang word; the recode decrements the gang
// word.
bool OrderSystem::execute_bomb(Slot& s, Entity& e, Order& o,
                               MovementSystem& movement, EntityStore& entities,
                               IRng& rng) {
    if (!world_.grid || o.dest_col == 0xFFFF) return true;
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const bool plant_mode = (o.flags & kOrderAreaSmall) != 0;

    const auto has_bomb = [&]() {
        if (!world_.armories || e.gang < 0) return false;
        const std::size_t slot =
            static_cast<std::size_t>(e.gang) * kOrderArmorySlots + kOrderBombSlot;
        return slot < world_.armories->size() && (*world_.armories)[slot] > 0;
    };
    const auto consume_bomb = [&]() {
        const std::size_t slot =
            static_cast<std::size_t>(e.gang) * kOrderArmorySlots + kOrderBombSlot;
        if (world_.armories && slot < world_.armories->size())
            --(*world_.armories)[slot];
    };
    // The success arm as the bomb leaves the hand (0x4D2950 @0x4D2C62..
    // 0x4D2CF6 throw / @0x4D30FB..0x4D31F9 plant): the direct +100 on a
    // gang-held occupier of a type-3/9 struck cell, THEN the 0x4DE430
    // cascade with the fixed magnitude 400 (the miss arm's 50 has no recode
    // counterpart — the 0x4DFB70 gate, perp Explosives +0xB1 vs the cell
    // occupants' vigilance, is unmodeled: every throw lands).
    const auto bomb_success_attitudes = [&]() {
        Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
        const CellOccupier occ = m ? cell_occupier(*m, entities) : CellOccupier{};
        if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
            gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 100,
                                  "gang business bombed");
        FireSystem::violence_cascade(cascade_context(world_), e.gang, 400,
                                     cascade_victim_of(m, occ, entities),
                                     (o.flags & kOrderAreaSmall) != 0);
    };
    const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                              std::abs(static_cast<int>(o.dest_row) - e.fine_row));

    switch (o.phase()) {
        case 0: {
            // Fresh machine: clear stale slot scratch. W4 (.2): only on the
            // approach's first update (no point converted yet, no walk in hand). The throw
            // arm's phase 1 holds Stop(0, 166) on this word while an officer watches him
            // (0x4D2950 L318-L328: 0x403F44(this + 2), the 2 / 3 bark, 0x40124E(0, 166); the
            // phase runs again only once vt+0xD0 finds the goal stack empty, so the Stop is
            // counted down first). Clearing it every update re-tested the watch each update.
            if (o.door_col == 0xFFFF && !s.leg_active) s.wait_ticks = 0;
            s.scan_count = 0;
            // Resource refusal up front (PlayOrderRefusedSpeech -6).
            if (!has_bomb()) {
                push_feedback(s.entity_index, o.kind, kRefusalNotEnoughBombs);
                return true;
            }
            if (!plant_mode) {
                // DOOR-ANCHOR-B: the throw arm (flags bit2 clear, 0x4D2950 L352-L354)
                // walks to 0x402333 = 0x60B5C0's street point across the building's edge
                // (0x4C5810), and its phase 1 holds on Stop(0, 166) while an officer watches
                // him (0x403F44(this + 1); business_door_leg). A dest with no such point keeps
                // the recode's stand-off route.
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegThrow);
                if (leg == 0) return false;
                if (leg == -2 && here > 3) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 2);
                    return false;
                }
                // ph1 (outside): Stop(32) + face the site, then ph2.
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                face_site(e, o);
                s.wait_ticks = 32;
                o.set_phase(2);
            } else {
                // DOOR-ANCHOR-B: the walk-in arm (flags bit2, 0x4D2950 L65-L85)
                // approaches by 0x607530's point and 0x4C5810, then 0x609F40 && 0x4DD1B0 &&
                // !0x403F44 (0x4C6A10, police at the site; business_door_leg). A dest with no
                // door keeps the recode's leg (the site's door cell, as the chase
                // reads it).
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
                if (leg == 0) return false;
                if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
                if (leg == -2 && here > 1) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    if (!chase_target(s, e, fake, movement, 1)) return false;
                }
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                e.fine_col = o.dest_col;   // step inside the premises
                e.fine_row = o.dest_row;
                o.set_phase(3);
            }
            return false;
        }
        case 2: {
            if (!plant_mode) {
                // ph2: the 0x4DFB70 gate (unmodeled — every throw lands, so
                // the armed=0 miss push @0x4D3165 never runs), the Throw
                // goal push with the success arm, the stock decrement; the
                // goal then flies the bomb (ph5).
                if (waiting(s.wait_ticks)) return false;
                consume_bomb();
                bomb_success_attitudes();
                s.hold_ticks = 0;
                o.set_phase(5);
                return false;
            }
            // Plant machine ph2: leave-building leg, then the Stop(166)
            // safety wait — exactly the planted fuse.
            if (movement.walkable(e.fine_col, e.fine_row) &&
                std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                         std::abs(static_cast<int>(o.dest_row) - e.fine_row)) >= 2) {
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                s.wait_ticks = 166;
                o.set_phase(4);
                return false;
            }
            if (!s.leg_active || movement.goto_done(s.entity_index)) {
                // Round-8 soak obs-1b: the planter died in his own blast at
                // the bomb cell — the leave leg's walk never advanced out of
                // the unwalkable interior before the 166-tick fuse (retail's
                // leave-building goal walks the door path natively and only
                // arms the Stop(166) safety wait OUTSIDE; the blast kill
                // zone is the struck cell's occupants, 0x524820). Step out
                // through the pavement ring FIRST — the same door-step every
                // other indoor leg uses — so the planter is off the struck
                // cell whatever the pathfinder does next.
                if (!movement.walkable(e.fine_col, e.fine_row)) {
                    for (int radius = 1; radius <= 2; ++radius) {
                        bool out = false;
                        for (int dy = -radius; dy <= radius && !out; ++dy)
                            for (int dx = -radius; dx <= radius && !out;
                                 ++dx) {
                                if (std::max(std::abs(dx), std::abs(dy)) !=
                                    radius)
                                    continue;
                                if (!movement.walkable(e.fine_col + dx,
                                                       e.fine_row + dy))
                                    continue;
                                e.fine_col = static_cast<std::uint16_t>(
                                    e.fine_col + dx);
                                e.fine_row = static_cast<std::uint16_t>(
                                    e.fine_row + dy);
                                e.sub_x = 48;
                                e.sub_y = 48;
                                out = true;
                            }
                        if (out) break;
                    }
                }
                // Pick a pavement spot 2-3 cells out and walk to it.
                bool moved = false;
                for (int radius = 2; radius <= 3 && !moved; ++radius)
                    for (int dy = -radius; dy <= radius && !moved; ++dy)
                        for (int dx = -radius; dx <= radius && !moved; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius)
                                continue;
                            const int tc = o.dest_col + dx, tr = o.dest_row + dy;
                            if (!movement.walkable(tc, tr)) continue;
                            movement.ensure_agent(s.entity_index);
                            if (movement.order_goto(s.entity_index, tc, tr)) {
                                s.leg_active = true;
                                moved = true;
                            }
                        }
                if (!moved) {
                    // Boxed in: wait out the fuse — off the bomb cell (the
                    // step-out above), or on any adjacent interior cell as
                    // the last resort (the blast strikes ONE cell).
                    if (e.fine_col == o.dest_col && e.fine_row == o.dest_row) {
                        if (e.fine_col + 1 <
                            static_cast<int>(world_.grid->fine_width()))
                            e.fine_col =
                                static_cast<std::uint16_t>(e.fine_col + 1);
                        else if (e.fine_col > 0)
                            e.fine_col =
                                static_cast<std::uint16_t>(e.fine_col - 1);
                    }
                    s.wait_ticks = 166;
                    o.set_phase(4);
                }
            }
            return false;
        }
        case 5: {
            // The Throw goal (kind 3, armed): the order completes at the
            // release (crime 25 below).
            if (!run_throw_goal(s, e, o, 3, true)) return false;
            s.wait_ticks = 0;
            o.set_phase(4);
            return false;
        }
        case 3: {
            // Plant machine ph3: place the resting bomb (@0x4D2C59), then
            // the recode's Stop(32) set-up pause before the leave leg.
            if (s.scan_count == 0) {   // planted latch
                consume_bomb();
                if (world_.fire)
                    world_.fire->spawn_projectile(3, o.dest_col, o.dest_row,
                                                  my_index1, rng);
                bomb_success_attitudes();
                s.wait_ticks = 32;
                s.scan_count = 1;
                return false;
            }
            if (waiting(s.wait_ticks)) return false;
            s.scan_count = 0;
            o.set_phase(2);   // leave-building leg
            return false;
        }
        case 4: {
            if (plant_mode && waiting(s.wait_ticks)) return false;   // safety
            // Done paths file crime(25) upstream.
            if (world_.justice)
                world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                           s.entity_index, 0, o.dest_col,
                                           o.dest_row, world_.grid, rng);
            return true;
        }
        default:
            return true;
    }
}

// Torch business (0x1C, exec 0x4D3AB0) and crime(28) — two machines on
// flags bit2 like the bomb: bit2 SET enters and PLANTS the molotov
// (kind 0, fuse 166, then fire kind 2 — power 10), bit2 CLEAR stands off,
// Stop(32) + face (0x5D7FA0 @0x4D40E1), then pushes the Throw goal
// (@0x4D4229 sub_405C5E(&site, 0, 1)) — a flying molotov. The Arson skill
// gate (0x4E03F0 / 0x405290) is unmodeled (the +0xAC skill byte is not on
// the recode Entity): every plant/throw takes, so the armed=0 miss push
// @0x4D4367 never runs.
bool OrderSystem::execute_torch(Slot& s, Entity& e, Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng) {
    if (!world_.grid || o.dest_col == 0xFFFF) return true;
    const auto my_index1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const bool plant_mode = (o.flags & kOrderAreaSmall) != 0;
    const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                              std::abs(static_cast<int>(o.dest_row) - e.fine_row));
    // The success arm (0x4D3AB0 @0x4D3E34..0x4D3EE7 / ph2 twin): the +66
    // on a gang-held occupier of a type-3/9 struck cell, then the
    // 0x4DE430 cascade at magnitude 200 (the fail arm's 50 has no recode
    // counterpart — see the gate note above).
    const auto torch_success_attitudes = [&]() {
        block_land_value_drop(*world_.grid, o.dest_col, o.dest_row, 16);   // @0x4D3ECD
        Cell* m = struck_business_master(*world_.grid, o.dest_col, o.dest_row);
        const CellOccupier occ = m ? cell_occupier(*m, entities) : CellOccupier{};
        if (world_.gangs && (occ.cls == 28 || occ.cls == 30))
            gang_hostility_direct(*world_.gangs, occ.gang, e.gang, 66,
                                  "gang business torched");
        FireSystem::violence_cascade(cascade_context(world_), e.gang, 200,
                                     cascade_victim_of(m, occ, entities),
                                     (o.flags & kOrderAreaSmall) != 0);
    };
    switch (o.phase()) {
        case 0: {
            if (!plant_mode) {
                // Throw arm: the route to 0x402333 = 0x60B5C0's street point across the
                // building's edge (DOOR-ANCHOR-B; 0x4D3AB0 L396-L403), its phase 1
                // holding on Stop(0, 166) while an officer watches him (0x403F44(this + 1),
                // L346-L377), then Stop(32) + face the site (ph1) before the Throw push (ph4).
                // A dest with no such point keeps the recode's stand-off route.
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegThrow);
                if (leg == 0) return false;
                if (leg == -2 && here > 3) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 2);
                    return false;
                }
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                face_site(e, o);
                s.wait_ticks = 32;
                s.scan_count = 0;
                o.set_phase(4);
                return false;
            }
            // DOOR-ANCHOR-B: the plant arm (flags bit2, 0x4D3AB0 L69-L89)
            // approaches by 0x607530's point and 0x4C5810, then 0x609F40 && 0x4DD1B0 &&
            // !0x403F44 (0x4C6A10, police at the site; business_door_leg). A dest with no door
            // keeps the recode's leg.
            {
                const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
                if (leg == 0) return false;
                if (leg == -1) {   // the 4 / 5 bark, 0x40818E, done
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
                if (leg == -2 && here > 1) {
                    Entity fake;
                    fake.fine_col = o.dest_col;
                    fake.fine_row = o.dest_row;
                    chase_target(s, e, fake, movement, 1);
                    return false;
                }
            }
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = 0;
            s.scan_count = 0;
            e.fine_col = o.dest_col;
            e.fine_row = o.dest_row;
            o.set_phase(3);
            return false;
        }
        case 4: {
            // Throw arm ph2: the Throw goal push + the success arm, then the
            // goal flies the molotov; the order completes at the release.
            if (waiting(s.wait_ticks)) return false;
            if (s.scan_count == 0) {
                torch_success_attitudes();
                s.hold_ticks = 0;
                s.scan_count = 1;
            }
            if (!run_throw_goal(s, e, o, 0, true)) return false;
            s.scan_count = 0;
            if (world_.justice)
                world_.justice->file_crime(static_cast<int>(o.kind), entities,
                                           s.entity_index, 0, o.dest_col,
                                           o.dest_row, world_.grid, rng);
            return true;
        }
        case 3: {
            // Plant the fire + a short set-up pause. The retail
            // plant is KIND 0, the molotov (0x4D3AB0 @0x4D3E09 `push 0` ->
            // sub_407194(0, &site, 0, this, 1); detonation = fire kind 2,
            // power 10) — the incendiary kind 1 belongs to SmashUp.
            if (s.scan_count == 0) {
                if (world_.fire)
                    world_.fire->spawn_projectile(0, o.dest_col, o.dest_row,
                                                  my_index1, rng);
                torch_success_attitudes();
                s.wait_ticks = 32;
                s.scan_count = 1;
                return false;
            }
            if (waiting(s.wait_ticks)) return false;
            s.scan_count = 0;
            o.set_phase(2);
            return false;
        }
        case 2: {
            // Leave the building, then complete (crime 28 files on the way).
            if (movement.walkable(e.fine_col, e.fine_row) &&
                std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                         std::abs(static_cast<int>(o.dest_row) - e.fine_row)) >= 2) {
                if (world_.justice)
                    world_.justice->file_crime(static_cast<int>(o.kind),
                                               entities, s.entity_index, 0,
                                               o.dest_col, o.dest_row,
                                               world_.grid, rng);
                return true;
            }
            if (!s.leg_active || movement.goto_done(s.entity_index)) {
                bool moved = false;
                for (int radius = 2; radius <= 3 && !moved; ++radius)
                    for (int dy = -radius; dy <= radius && !moved; ++dy)
                        for (int dx = -radius; dx <= radius && !moved; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius)
                                continue;
                            const int tc = o.dest_col + dx, tr = o.dest_row + dy;
                            if (!movement.walkable(tc, tr)) continue;
                            movement.ensure_agent(s.entity_index);
                            if (movement.order_goto(s.entity_index, tc, tr)) {
                                s.leg_active = true;
                                moved = true;
                            }
                        }
                if (!moved) {
                    if (world_.justice)
                        world_.justice->file_crime(static_cast<int>(o.kind),
                                                   entities, s.entity_index, 0,
                                                   o.dest_col, o.dest_row,
                                                   world_.grid, rng);
                    return true;
                }
            }
            return false;
        }
        default:
            return true;
    }
}

std::int64_t police_chief_price(const PoliceChief& chief, int g,
                                const data::GameConstants* constants) {
    // 0x579820: dword_9028B4 + dword_902904 * res / 255 (Constants 118 / 119,
    // loader 0x72AED0's v118 / v119; 10,000 and 10,000 in the shipped file).
    return data::constant_or(constants, 118, 10000) +
           static_cast<std::int64_t>(data::constant_or(constants, 119, 10000)) * chief.res(g) / 255;
}

// / S16: the kind-41 order Bribe 36 puts on an AI
// lawyer's list for the police chief, run by 0x75F940 (0x75E0E0 case 41).
// Phase 0 walks him to the chief's post (Scene1's (96,52)); phase 1 is the
// answer: accepted iff res(g) <= the lawyer's +0x80 + 48. Accepted, the class-33
// arm takes A[g] = 80 * A / 100 and B[g] = min(255, 110 * B / 100); the price is
// then re-read at the new res, wealth +0x514 pays it into the bribe lane +0x500,
// and vt+0x34 sets the bribed bit. Refused, A[g] += 16 (clamped).
// Reductions: the refusal's crime record when C[g] > 200 (0x40183E, +0x24 += 5)
// was read but never seen and is not filed (Scene1's AI gangs' C are 33 / 137 /
// 71); phase 2's wait on the order's +8 countdown is not kept, so the order ends
// at the answer; the lawyer walks (no car journey).
bool OrderSystem::execute_chief_bribe(Slot& s, Entity& e, Order& o,
                                      MovementSystem& movement) {
    const auto idx = static_cast<std::uint32_t>(s.entity_index);
    if (e.gang < 0 || e.gang > 3 || !world_.chief || o.dest_col == 0xFFFF) {
        push_feedback(idx, o.kind, kRefusalNone);
        return true;
    }
    if (o.phase() == 0) {
        if (!s.leg_active) {
            std::uint16_t wc = o.dest_col, wr = o.dest_row;
            // The post is a built cell: walk to the nearest pavement around it.
            if (!movement.walkable(wc, wr)) {
                bool found = false;
                for (int radius = 1; radius <= 2 && !found; ++radius)
                    for (int dy = -radius; dy <= radius && !found; ++dy)
                        for (int dx = -radius; dx <= radius && !found; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                            if (!movement.walkable(o.dest_col + dx, o.dest_row + dy)) continue;
                            wc = static_cast<std::uint16_t>(o.dest_col + dx);
                            wr = static_cast<std::uint16_t>(o.dest_row + dy);
                            found = true;
                        }
                if (!found) {
                    push_feedback(idx, o.kind, kRefusalNone);
                    return true;
                }
            }
            // An indoor lawyer steps out onto the pavement ring first.
            if (!movement.walkable(e.fine_col, e.fine_row)) {
                bool out = false;
                for (int radius = 1; radius <= 2 && !out; ++radius)
                    for (int dy = -radius; dy <= radius && !out; ++dy)
                        for (int dx = -radius; dx <= radius && !out; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                            if (!movement.walkable(e.fine_col + dx, e.fine_row + dy)) continue;
                            e.fine_col = static_cast<std::uint16_t>(e.fine_col + dx);
                            e.fine_row = static_cast<std::uint16_t>(e.fine_row + dy);
                            e.sub_x = 48;
                            e.sub_y = 48;
                            out = true;
                        }
                if (!out) {
                    push_feedback(idx, o.kind, kRefusalNone);
                    return true;
                }
            }
            movement.ensure_agent(s.entity_index);
            if (!movement.order_goto(s.entity_index, wc, wr)) {
                push_feedback(idx, o.kind, kRefusalNone);
                return true;
            }
            s.leg_active = true;
            return false;
        }
        if (!movement.goto_done(s.entity_index)) return false;
        s.leg_active = false;
        if (!movement.goto_arrived(s.entity_index)) {
            push_feedback(idx, o.kind, kRefusalNone);
            return true;
        }
        o.set_phase(1);
    }
    // Phase 1: the chief's answer.
    PoliceChief& chief = *world_.chief;
    const auto g = static_cast<std::size_t>(e.gang);
    if (chief.res(e.gang) <= static_cast<int>(e.intelligence) + 48) {
        chief.a[g] = static_cast<std::uint8_t>(80 * static_cast<int>(chief.a[g]) / 100);
        chief.b[g] = static_cast<std::uint8_t>(
            std::min(255, 110 * static_cast<int>(chief.b[g]) / 100));
        const std::int64_t price = police_chief_price(chief, e.gang, world_.constants);
        if (world_.gangs && g < world_.gangs->size()) {
            GangDef& gd = (*world_.gangs)[g];
            gd.cash -= price;                    // wealth +0x514
            gd.ledger.purchases_paid += price;   // +0x500, the bribe lane
        }
        chief.bribed = static_cast<std::uint8_t>(chief.bribed | (1u << g));
        sim_log("chief: g%zu's lawyer bribes him, A %u B %u, paid %lld", g, chief.a[g],
                chief.b[g], static_cast<long long>(price));
    } else {
        chief.a[g] = static_cast<std::uint8_t>(std::min(255, static_cast<int>(chief.a[g]) + 16));
        push_feedback(idx, o.kind, kRefusalNone);
        sim_log("chief: g%zu's lawyer refused, A %u", g, chief.a[g]);
    }
    o.set_phase(2);
    return true;
}

// Bribe person (0x11, exec 0x4D0060 + roll 0x4DD6A0 — 15_dynamic P1):
//   ph0 route to the target (the original walks to their HOME tile; the
//   recode chases their current position — home tiles aren't modeled),
//   ph1 wait for presence, ph2->3 approach, ph3 the resolved roll: v14 =
//   the BRIBER's +0x80 byte + his +0xB2 intimidation;
//     the bribe FAILS iff v14 <= Resistance(TARGET, g) (0x5A4400 on the
//     pair, @0x4DD6E7/0x4DD6F4); a fail files crime(0x11) only when
//     the target's +0x20 channel toward g runs over 200 (0x5A4380
//     @0x4DD85F). On success the cost leaves the treasury into the
//     bribe-pot lane; classes 15/24/25/35 and a non-witness 16 take
//     hostility := low byte of h*80/100 (vt+0x68 = 0x5A2C50) and fear :=
//     f*110/100 (0x5A42E0 clamps); a witness 16 forgets (0x402DAB).
//     The briber's +0x80 is his Intelligence byte
//     (AO2 byte 10 / the 0x460640 roll / Hoods.xtx rec+0x01).
//     Reductions: the target vt+0x34 notify and the
//     crime's +0x24 += 5 bump are unmodeled; the witness forget strikes him
//     from every crime naming our gang (the 0x407329/0x403C24/0x405FE7
//     gates unmodeled).
bool OrderSystem::execute_bribe(Slot& s, Entity& e, Order& o,
                                MovementSystem& movement, EntityStore& entities,
                                IRng& rng) {
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->on_map()) {
        // Target-invalid reports (retail 0x4D0060's default arm:
        // "re-acquire once ... else fail" — no money moved, no favour).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    switch (o.phase()) {
        case 0:
        case 1:
        case 2: {
            // ph0 route / ph1 wait / ph2 approach — collapsed onto the
            // shared pursuit leg (arrival = interior position reached).
            if (!chase_target(s, e, *target, movement, 1)) {
                if (o.phase() == 0) o.set_phase(1);
                return false;
            }
            o.set_phase(3);
            return false;
        }
        case 3: {
            // The bribe roll (0x4DD6A0).
            const int g = e.gang;
            const bool gang_ok = g >= 0 && g < 4;
            const int v14 = e.intelligence + e.intimidation;   // +0x80 + +0xB2
            const bool receptive = v14 > person_resistance(*target, g);
            if (!receptive) {
                // S40: a filed crime marks the target for the gang (0x4DD6A0
                // @0x4DD8AF: 0x5A4780 on the target after the vt+0x144 filing).
                if (gang_ok &&
                    target->attitude_crime[static_cast<std::size_t>(g)] > 200 &&
                    world_.justice &&
                    world_.justice->file_tipped_crime(static_cast<int>(o.kind),
                                                      entities, s.entity_index, ti1,
                                                      target->fine_col,
                                                      target->fine_row, world_.grid,
                                                      rng) != 0)
                    target->tip_marks |=
                        static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                o.set_phase(4);
                return true;
            }
            // Success: spend cost (order+32; an order minted without a
            // price takes the TARGET's vt+0x64 valueScore toward the gang —
            // 0x5DD7C0 / 0x51B290 / 0x702F30; was the PEOPLE_CASE
            // quote at the neutral midpoint).
            if (world_.gangs && e.gang >= 0 &&
                static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
                const std::int64_t quote = value_score_person(
                    *target, ti1, e.gang, world_.justice, world_.constants);
                const std::int64_t price = o.money > 0 ? o.money : quote;
                GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                if (gd.cash < price) {
                    push_feedback(s.entity_index, o.kind, kRefusalNotEnoughMoney);
                    o.set_phase(4);
                    return true;
                }
                gd.cash -= price;
                gd.ledger.purchases_paid += price;   // +0x500 bribe-pot lane
            }
            // The class switch (@0x4DD760): hostility 80% (vt+0x68) / fear
            // 110% (0x5A42E0), or a witness civilian forgets.
            bool witness = false;
            if (target->raw_tag == 16 && world_.justice)
                for (const CrimeEvent& c : world_.justice->crimes())
                    if (std::find(c.witnesses.begin(), c.witnesses.end(), ti1) !=
                        c.witnesses.end()) {
                        witness = true;
                        break;
                    }
            const std::uint8_t cls = target->raw_tag;
            if (gang_ok && (cls == 15 || cls == 24 || cls == 25 || cls == 35 ||
                            (cls == 16 && !witness))) {
                const auto G = static_cast<std::size_t>(g);
                target->attitude_hostility[G] = static_cast<std::uint8_t>(
                    (80 * static_cast<int>(target->attitude_hostility[G]) / 100) & 0xFF);
                person_set_fear(*target, g,
                                110 * static_cast<int>(target->attitude_fear[G]) / 100);
            }
            if (witness && world_.justice && e.gang >= 0) {
                for (auto& c : world_.justice->crimes_mutable()) {
                    if (c.gang != e.gang) continue;
                    c.witnesses.erase(std::remove(c.witnesses.begin(),
                                                  c.witnesses.end(), ti1),
                                      c.witnesses.end());
                }
            }
            o.set_phase(4);
            return true;
        }
        default:
            return true;   // ph4 = leave/complete
    }
}

// EMPLOY-POLICE-AREA (.5, U15.7, X5.3): the lawyer's Employ Police
// order on page 0x1A's block area. Retail splits it in two:
// - the order tick 0x75FFF0, run when his goal stack is empty: ph0 sets the
//   dest to 0x760560 (below) and travels (0x75EC00); ph1 enlists the order's
//   +28 officer (0x75D3B0) and each man of his +152 list, then ph := 0.
//   Nothing sets the done bit: the lawyer roams the area until the order is
//   replaced (Crime.xtx row 38: the whole week).
// - the lawyer's own tick 0x75E0E0, while ph0 walks (a goal of type 2 on
//   top): the ring search 0x7607C0 / 0x760690 (employ_police_search) finds
//   an officer, whose consent vt+0x104 (the squad's 0x74A090) refuses when
//   u8 hostility[g] - u8 fear[g] > the lawyer's +0x80. Refused: his
//   hostility rises 16 (vt+0x6C(g, 16)); when his +0x20 channel toward g
//   runs over 200 (0x5A4380) the order's kind byte is set to 17 for a
//   0x7615F0 crime file (+36 += 5, the tip). Accepted: +28 := him, ph1, and
//   the goals 0x565790 (a 160..319 wait, rand(0x1A0)) under 0x407068 (a run
//   to him), so he runs to the officer, waits, and the order tick enlists.
// Reductions: the recode has no police squad objects, so the officer is the
// tag-17 / 18 man found (retail rolls a constable up to his squad +0x88 and
// enlists the squad's +152 men with it); 0x51B610's +148 mask has no writer
// on any recode path and is taken clear; the consenting squad's own walk to
// the lawyer and its 12000 wait (0x74A090) are not ported (.2); the barks (13,
// 66, 49..51; local gang only) ride take_employ_police_barks (V2.2); the vt+0x5C notify and the +68
// nibble that skips one search in 16 are not modeled. W3: a refusal that files
// the crime marks the officer (0x5A4780, tip_marks).
// CHOICE: an officer gone before the enlist sends the order back to ph0.
bool OrderSystem::execute_employ_police_area(Slot& s, Entity& e, Order& o,
                                             MovementSystem& movement,
                                             EntityStore& entities, IRng& rng) {
    const int g = e.gang;
    if (o.phase() == 0) {
        if (s.leg_active && !movement.goto_done(s.entity_index)) {
            const std::size_t oi = employ_police_search(e, g, entities);
            if (oi == SIZE_MAX) return true;
            Entity& off = entities.all_mutable()[oi];
            const auto G = static_cast<std::size_t>(g);
            const int block = static_cast<int>(off.attitude_hostility[G]) -
                              static_cast<int>(off.attitude_fear[G]);
            if (block > static_cast<int>(e.intelligence)) {   // 0x74A090 refuses
                person_add_hostility(off, g, 16);
                // V2.2: 0x75E0E0 L116-L131, 0x401F32(13, +0x28 & 1, 66, 0) at the lawyer.
                push_employ_police_bark(s.entity_index, e, 13, 66);
                if (off.attitude_crime[G] > 200 && world_.justice) {
                    world_.justice->file_tipped_crime(
                        static_cast<int>(OrderKind::BribePerson), entities, s.entity_index,
                        static_cast<std::uint32_t>(oi) + 1, off.fine_col, off.fine_row,
                        world_.grid, rng);
                    // W3: then 0x4062A3 = 0x5A4780 on the officer (ecx = him, 0x75E2DE):
                    // his +0x24 bit 0x100000 << g, the tip mark (S40's tip_marks). Retail
                    // sets it after the 0x7615F0 file with no test of the record.
                    off.tip_marks |= static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                }
                return true;
            }
            o.target_id = off.id;
            o.target_index1 = static_cast<std::uint32_t>(oi) + 1;
            o.set_phase(1);
            // V2.2: 0x75E0E0 L103-L112, 0x401F32(13, +0x28 & 1) at the lawyer.
            push_employ_police_bark(s.entity_index, e, 13, 0);
            movement.cancel_goto(s.entity_index);
            s.leg_active = false;
            s.wait_ticks = static_cast<std::uint16_t>(rng.next_u32() % 160u + 160u);
            s.hold_ticks = 1;   // the run to him is on top of the wait
            // STOP-PUSH-WALK: 0x75E0E0 empties his goal list (0x407FD1, L98) before
            // it pushes the wait and the run, so no walk resumes under them; the step was the
            // walk goal's own (0x5D2740 L605-L610), and the run starts from where he stands.
            movement.halt_walk(e, s.entity_index, rng);
            return true;
        }
        s.leg_active = false;
        s.hold_ticks = 0;
        int dc = 0, dr = 0;
        if (!employ_police_point(o, rng, dc, dr)) return false;
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, dc, dr)) s.leg_active = true;
        return true;
    }
    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->alive || !target->on_map() || ti1 == 0) {
        o.set_phase(0);   // CHOICE (above)
        s.hold_ticks = 0;
        s.wait_ticks = 0;
        s.leg_active = false;
        return true;
    }
    if (s.hold_ticks != 0) {
        if (!chase_target(s, e, *target, movement, 1)) return true;
        s.hold_ticks = 0;
    }
    if (waiting(s.wait_ticks)) return true;
    // 0x75FFF0 ph1: 0x75D3B0 on +28, then ph := 0 (the next walk).
    payroll_enlist(e, ti1 - 1, entities);
    if (world_.politics && g >= 0 && g < 4)
        world_.politics->employed_police[static_cast<std::size_t>(g)] =
            static_cast<std::int32_t>(e.payroll.size());
    o.set_phase(0);
    // V2.2: 0x75FFF0 ph1 L45-L60, 0x401F32(49 + rand() % 3, +0x28 & 1) at the lawyer.
    push_employ_police_bark(s.entity_index, e, 49, 0);
    s.leg_active = false;
    return true;
}

// EMPLOY-POLICE-SQUAD (.2): the Employ Police barks play only when the lawyer's
// gang (+0x74) is the local gang (city+0x210, the human); the consumer resolves the voice
// (+0x28 bit 0) and rolls the enlist's CRT rand() % 3.
void OrderSystem::push_employ_police_bark(std::size_t lawyer, const Entity& e,
                                          std::uint8_t first, std::uint8_t second) {
    if (!world_.gangs || e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        !(*world_.gangs)[static_cast<std::size_t>(e.gang)].human)
        return;
    if (employ_police_barks_.size() < 64)
        employ_police_barks_.push_back({static_cast<std::uint32_t>(lawyer), first, second});
}

// 0x760560 (thunk 0x403E36): rand(15) % W, rand(15) % H until a set block,
// then (5 * bx + rand(15) % 5, 5 * by + rand(15) % 5) until 0x606700(1) holds:
// a type-0 cell, shape <= 0x36, the pavement bit. Retail's inner loop has no
// bound (a block with no pavement hangs it); the recode bounds both loops.
bool OrderSystem::employ_police_point(const Order& o, IRng& rng, int& oc,
                                      int& orow) const {
    if (o.area.empty() || o.area.count() == 0 || !world_.grid) return false;
    const auto pavement = [&](int x, int y) {
        const Cell* c = world_.grid->at(static_cast<std::uint32_t>(x),
                                        static_cast<std::uint32_t>(y));
        return c != nullptr && c->type == 0 && c->shape <= 0x36u && (c->attr & 1u) != 0;
    };
    for (int tries = 0; tries < 8192; ++tries) {
        const int bx = static_cast<int>(rng.next_u32() % o.area.w);
        const int by = static_cast<int>(rng.next_u32() % o.area.h);
        if (!o.area.test(bx, by)) continue;
        for (int k = 0; k < 64; ++k) {
            const int x = 5 * bx + static_cast<int>(rng.next_u32() % 5u);
            const int y = 5 * by + static_cast<int>(rng.next_u32() % 5u);
            if (!pavement(x, y)) continue;
            oc = x;
            orow = y;
            return true;
        }
    }
    return false;
}

// 0x7607C0: the lawyer's own cell, then for v = 1..9 the columns x -+ v
// (y from -v to v, the left cell before the right) and the rows y -+ v
// (x from 1 - v to v - 1, the top before the bottom); the first cell whose
// 0x760690 names someone wins. 0x760690 skips a building cell (vt+32) and
// walks the cell's occupants in order: the first tag-17 man (retail: his
// squad +0x88) or tag-18 man not on g's payroll (0x51B2C0), not 0x51B610,
// not dead or held (+0x24 & 0x38000000), and in line of sight (0x609200).
std::size_t OrderSystem::employ_police_search(const Entity& e, int g,
                                              const EntityStore& entities) const {
    if (g < 0 || g > 3 || !world_.grid) return SIZE_MAX;
    const auto& all = entities.all();
    std::vector<std::pair<std::uint32_t, std::size_t>> firsts;   // cell key -> man
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() || p.custody ||
            p.arrested)
            continue;
        if (p.raw_tag != 17 && p.raw_tag != 18) continue;
        if (std::abs(static_cast<int>(p.fine_col) - e.fine_col) > 9 ||
            std::abs(static_cast<int>(p.fine_row) - e.fine_row) > 9)
            continue;
        if (on_payroll_of(p, g)) continue;
        const std::uint32_t key =
            (static_cast<std::uint32_t>(p.fine_row) << 16) | p.fine_col;
        bool seen = false;
        for (const auto& f : firsts)
            if (f.first == key) seen = true;
        if (seen || !los_between(e, p)) continue;
        firsts.push_back({key, i});
    }
    if (firsts.empty()) return SIZE_MAX;
    const auto visit = [&](int x, int y) -> std::size_t {
        if (x < 0 || y < 0) return SIZE_MAX;
        const Cell* c = world_.grid->at(static_cast<std::uint32_t>(x),
                                        static_cast<std::uint32_t>(y));
        if (c == nullptr || c->type != 0) return SIZE_MAX;
        const std::uint32_t key = (static_cast<std::uint32_t>(y) << 16) |
                                  static_cast<std::uint32_t>(x);
        for (const auto& f : firsts)
            if (f.first == key) return f.second;
        return SIZE_MAX;
    };
    const int x0 = e.fine_col, y0 = e.fine_row;
    std::size_t hit = visit(x0, y0);
    for (int v = 1; v < 10 && hit == SIZE_MAX; ++v) {
        for (int dy = -v; dy <= v && hit == SIZE_MAX; ++dy) {
            hit = visit(x0 - v, y0 + dy);
            if (hit == SIZE_MAX) hit = visit(x0 + v, y0 + dy);
        }
        for (int dx = 1 - v; dx < v && hit == SIZE_MAX; ++dx) {
            hit = visit(x0 + dx, y0 - v);
            if (hit == SIZE_MAX) hit = visit(x0 + dx, y0 + v);
        }
    }
    return hit;
}

// Intimidate (0x13, exec 0x4D1200 + roll 0x4DE030
// corrected). The exec branches on the order's target slot (+0x1C
// @0x4D1233):
//   PERSON target: ph0 split-up + escort attach (ph3 shortcut when
//     adjacent) + the 0x4DD1B0 danger check (a known hostile
//     made man at the goal cell ends the order unless AGGRESSIVE bit1 or a
//     tier-2 kind), ph1/ph2 approach, ph3 the roll against the person
//     (@0x4D1A1C) with the squad's summed intimidation.
//   SITE target (no person: the order names an area of cells): the area
//     machine (W4): each building of the area in turn (0x4D8950), the roll
//     against the cell's occupier (vt+0xA8 @0x4D1E81, the roll @0x4D1E94) -
//     the only road to the class-15 keeper arm (a shop's keeper is a CELL
//     occupier in the recode, never an entity). A cell outside types 1..10
//     or without an occupier takes no roll (LABEL_152); no candidate left
//     ends the order.
// A SUCCESSFUL roll waits out the ph3 countdown before ph4 — the
// word +8 starts at CrimeTime[0x13] (the roll runs on its first tick,
// @0x4D1A0C) and counts down by the game speed (@0x4D1F9B); a resisted roll
// ends at once.
bool OrderSystem::execute_intimidate(Slot& s, Entity& e, Order& o,
                                     MovementSystem& movement,
                                     EntityStore& entities, IRng& rng) {
    if (o.phase() == 4) return !waiting(s.wait_ticks);   // wait
    const auto post_success_wait = [&]() {
        s.wait_ticks = static_cast<std::uint16_t>(
            crime_time(OrderKind::IntimidatePerson, 0));
        o.set_phase(4);
        return s.wait_ticks == 0;
    };
    if (o.target_index1 == 0 && o.target_id == 0 && o.dest_col != 0xFFFF) {
        // W4 (.5): the site arm (0x4D1200 L136-L310, the order with no target +0x1C)
        // is an area machine, as the Extort's:
        // - phase 0 moves +0x14 to 0x403143 = 0x4D8950 (the nearest candidate of the order's
        //   area in growing rings around the man; 0x4D8EA0 case 0x13: a type 3 / 9 cell with a
        //   door whose flag word has none of 4, 2, 0x10). None (0x609130: his own position
        //   comes back): phase 3 and the done bit, no report. Else it converts the point with
        //   0x607530 and calls 0x4C5810 (business_door_leg), phase 1;
        // - phase 1 tests 0x609F40 && 0x4DD1B0 && !0x403F44 (0x4C6A10 at the dest). Fail: the
        //   4 / 5 bark, the cell at his own position (types 1..11) flags |= 2, and phase 0 (no
        //   Msg_OrderFailed, no done bit). Pass: the enter goal vt+0x8C(dest, 11, 3, 0),
        //   phase 2, then phase 3 (0x665A90);
        // - phase 3 counts +8 (CrimeTime[0x13] from the template) down by the game speed,
        //   then rolls 0x4DE030 on the dest cell's occupier (vt+0xA8, types 1..10; none: no
        //   roll) and, whatever the roll, goes back to phase 0 with +8 reloaded (LABEL_152):
        //   the next building of the area.
        // The old port took 0x4D8950 as the order's one cell and ended after one roll.
        // REDUCTIONS: the enter goal is a set-down on the dest cell (the bomb plant's); a dest
        // with no door keeps the recode's route (a stand within 2 cells).
        if (o.phase() == 3) {
            if (waiting(s.wait_ticks)) return false;
            Cell* m = nullptr;
            if (world_.grid) {
                Cell* c0 = world_.grid->at_mutable(o.dest_col, o.dest_row);
                m = c0;
                if (c0 && (c0->master_col != 0xFFFF || c0->master_row != 0xFFFF))
                    m = world_.grid->at_mutable(c0->master_col, c0->master_row);
            }
            if (m && m->type >= 1 && m->type <= 10) {
                const CellOccupier occ = cell_occupier(*m, entities);
                bool rolled = true, ok = false;
                if (occ.cls == 15)
                    ok = resolve_intimidation(s, e, o, 15, 0, m, entities, rng);
                else if (occ.cls == 28)   // the stationed front himself
                    ok = resolve_intimidation(s, e, o, 28, m->runner_entity, nullptr, entities,
                                              rng);
                else if (occ.cls == 30)   // the gang host (GangCommand)
                    ok = resolve_intimidation(s, e, o, 30, 0, nullptr, entities, rng);
                else
                    rolled = false;
                // 0x4DE030's resist arm files Msg_OrderFailed (0x40818E, a gang order with
                // flags & 0xA0) while the order goes on.
                if (rolled && !ok && e.gang >= 0 && telegram_order_reportable(o))
                    telegram_event(TelegramKind::OrderFailed,
                                   static_cast<std::uint32_t>(s.entity_index) + 1,
                                   static_cast<std::uint8_t>(o.kind));
            }
            o.set_phase(0);   // LABEL_152
            o.door_col = 0xFFFF;
            return false;
        }
        if (o.phase() != 0) return true;   // 0x4D1200's default arm: the done bit
        if (o.door_col == 0xFFFF && !s.leg_active) {
            seed_area(o);
            std::uint16_t nc = 0, nr = 0;
            if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) return true;   // ph3 + the done bit
            o.dest_col = nc;
            o.dest_row = nr;
            o.dest_sub_x = 48;   // 0x4D8950's point is a 0x606340 Pos6: subs (48, 48)
            o.dest_sub_y = 48;
        }
        const int leg = business_door_leg(s, e, o, movement, entities, rng, kLegWalkIn);
        if (leg == 0) return false;
        if (leg == -1) {
            // The 4 / 5 bark; the cell he stands on (types 1..11) flags |= 2; phase 0.
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            if (world_.grid) {
                Cell* hc = world_.grid->at_mutable(e.fine_col, e.fine_row);
                if (hc && (hc->master_col != 0xFFFF || hc->master_row != 0xFFFF))
                    hc = world_.grid->at_mutable(hc->master_col, hc->master_row);
                if (hc && hc->type >= 1 && hc->type <= 11) hc->order_flags |= 2;
            }
            o.door_col = 0xFFFF;
            return false;
        }
        const int here = std::max(std::abs(static_cast<int>(o.dest_col) - e.fine_col),
                                  std::abs(static_cast<int>(o.dest_row) - e.fine_row));
        if (leg == -2 && here > 2) {
            Entity fake;   // the destination as a pseudo-target for the chase
            fake.fine_col = o.dest_col;
            fake.fine_row = o.dest_row;
            chase_target(s, e, fake, movement, 2);
            return false;
        }
        // The enter goal (vt+0x8C(dest, 11, 3, 0)), phase 2, then phase 3 with the countdown.
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        if (leg == 1) {
            e.fine_col = o.dest_col;   // step inside the premises
            e.fine_row = o.dest_row;
        }
        o.door_col = 0xFFFF;
        s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::IntimidatePerson, 0));
        o.set_phase(3);
        return false;
    }

    std::uint32_t ti1 = 0;
    Entity* target = find_target(o, entities, &ti1);
    if (!target || !target->on_map()) {
        // Target-invalid reports (the retail default arm's
        // refusal handling — the roll never happened).
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }

    switch (o.phase()) {
        case 0: {
            // The 0x4DD1B0 danger check at the goal cell (the
            // person-target arm @0x4D1CB7: `0x4046A6(gang) && 0x40764E(dest)`)
            // replaces the invented "target tag 28/31 -> superior crew"
            // retreat. Danger ends the order (flags |= 1) with the 4/5 bark
            // for the player's gang — no Msg_OrderFailed and no refusal
            // reason (the old NotEnoughPeople push was the recode's).
            if (!squad_proceeds(e, o, target->fine_col, target->fine_row,
                                entities))
                return true;
            const int range = std::max(
                std::abs(static_cast<int>(target->fine_col) - e.fine_col),
                std::abs(static_cast<int>(target->fine_row) - e.fine_row));
            o.set_phase(range <= 1 ? 3 : 1);
            return false;
        }
        case 1:
        case 2: {
            if (!chase_target(s, e, *target, movement, 1)) return false;
            // Escort-controller hold during the interaction (0x5212C0).
            movement.cancel_goto(ti1 - 1);
            movement.hold(ti1 - 1);
            o.set_phase(3);
            return false;
        }
        case 3: {
            movement.set_controlled(ti1 - 1, false);
            if (resolve_intimidation(s, e, o, target->raw_tag, ti1, nullptr,
                                     entities, rng))
                return post_success_wait();
            o.set_phase(4);
            return true;
        }
        default:
            return true;
    }
}

// The intimidate roll 0x4DE030: resist iff Resistance(victim, g)
// (0x5A4400 = (hostility - fear + 256) >> 1 with ecx = the VICTIM @0x4DE0EF;
// had read it as a "skill(gangSlot)" of the actor) >= the
// squad's intimidation sum (+0xB2) + 120 (@0x4DE0FA..0x4DE107
// the actor plus his live squad members, squad_intimidation()).
//   resist (result 0): the crime files only when the victim's +0x20 channel
//     toward the gang runs over 200 (0x5A4380 @0x4DE2FE..0x4DE305), and the
//     failure report.
//   otherwise the victim class byte (+0x0A, jump table @0x4DE122):
//     15 keeper (his shop cell, types 1..10): racket owner none or OURS ->
//        hostility -32 (vt+0x6C @0x4DE22C) / fear +32 (0x5A2BB0 @0x4DE234)
//        and the racket-owner setter (cell vt+0xB4 @0x4DE25A: our racket on
//        an unprotected shop - had "set fear flags"); a rival's
//        racket -> no attitude or racket change; result 1 either way.
//     16 civilian: a witness (person +0x64 bit 0x10000, set by 0x723AC0) ->
//        the first police-docket (city+0x29C, 0x579470) then FBI-docket
//        (city+0x2A0, 0x4F8620) crime whose witness list holds the ACTOR
//        (`push edi` @0x4DE287/@0x4DE29D - retail keys the lookup on the
//        intimidator, not on the target) loses the TARGET from its witness
//        list (0x723BB0: case value -= value/5); not a witness -> fear +10
//        (0x5A2BB0 @0x4DE2CE); result 1.
//     24/25/35: fear +10 (@0x4DE2E7); result 1.
//     default (police, officials, gang ranks, the gang host): result 0.
// A person victim rolls its own 0x5A4400 resistance (Entity::
// attitude_*), files on its +0x20 channel (attitude_crime) and books the
// +10 fear (0x5A2BB0). Recode reductions: the G15 model keeps the keeper's
// attitude on its master cell, so the keeper's +0x20 channel proxies
// through occ_hostility (the extort precedent, 0x4DD9C0); the witness flag reads as
// "listed in some crime's witnesses"; the cell flag-word writes (|4 on a
// fail, |0x10 on the keeper success) and the human status marker (cell
// vt+0xA4) are unmodeled. Both failure arms report (the exec's rand%4+70
// fail bark plays on either; the 0x40818E Msg_OrderFailed wire is the
// resist arm's).
bool OrderSystem::resolve_intimidation(Slot& s, Entity& e, const Order& o,
                                       int cls, std::uint32_t person_index1,
                                       Cell* keeper, EntityStore& entities,
                                       IRng& rng) {
    const int g = e.gang;
    const bool gang_ok = g >= 0 && g < 4;
    auto& vall = entities.all_mutable();
    Entity* victim = (!keeper && person_index1 != 0 && person_index1 <= vall.size())
                         ? &vall[person_index1 - 1]
                         : nullptr;
    const int resistance = keeper   ? occupier_resistance(*keeper, g)
                           : victim ? person_resistance(*victim, g)
                                    : 128;
    // v24 = self[+0xB2] + Σ member[+0xB2] over the squad.
    const int squad = squad_intimidation(e, entities);
    if (resistance >= squad + 120) {
        const int channel =
            !gang_ok ? 0
            : keeper ? keeper->occ_hostility[static_cast<std::size_t>(g)]
            : victim ? victim->attitude_crime[static_cast<std::size_t>(g)]
                     : 0;
        if (channel > 200 && world_.justice) {
            // A person victim files at his feet naming him (the bribe-fail
            // precedent); the keeper arm at the keeper's cell.
            const std::uint32_t vi1 = keeper ? 0 : person_index1;
            const std::uint16_t col = keeper ? keeper->fine_col : victim->fine_col;
            const std::uint16_t row = keeper ? keeper->fine_row : victim->fine_row;
            // S40: a filed crime marks the victim for the gang (0x4DE030 @0x4DE340:
            // 0x5A4780 on the victim after the vt+0x144 filing) - the keeper's mark
            // on its cell, a person's on him.
            if (world_.justice->file_tipped_crime(static_cast<int>(o.kind), entities,
                                                  s.entity_index, vi1, col, row,
                                                  world_.grid, rng) != 0) {
                const auto bit = static_cast<std::uint8_t>(1u << static_cast<unsigned>(g));
                if (keeper) keeper->occ_tip_marks |= bit;
                else victim->tip_marks |= bit;
            }
        }
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        // A resisting keeper's shop (types 1..10) flags |= 4
        // (@0x4DE0F8 arm, L92-104).
        if (cls == 15 && keeper && keeper->type >= 1 && keeper->type <= 10) {
            keeper->order_flags |= 4;
            // Y3 (NIBBLES-40): the human's resisted man marks the shop 2 (L104-L108).
            if (gang_is_local(world_, g)) set_gang_nibble(*keeper, g, 2);
        }
        return false;   // result 0
    }
    switch (cls) {
        case 15: {
            if (!keeper || !gang_ok) return true;
            if (keeper->racket_gang >= 0 && keeper->racket_gang != g) {
                keeper->order_flags |= 4;   // (L141-145)
                // Y3: the human's man on a rival's racket marks the shop 2 (L146-L148).
                if (gang_is_local(world_, g)) set_gang_nibble(*keeper, g, 2);
                return true;   // a rival's racket: no effect (result 1)
            }
            keeper->order_flags |= 0x10;    // (L132-135)
            const auto G = static_cast<std::size_t>(g);
            const int h = static_cast<int>(keeper->occ_hostility[G]) - 32;
            const int f = static_cast<int>(keeper->occ_fear[G]) + 32;
            keeper->occ_hostility[G] = static_cast<std::uint8_t>(h < 0 ? 0 : h);
            keeper->occ_fear[G] = static_cast<std::uint8_t>(f > 255 ? 255 : f);
            // Re-installing our own racket is a net no-op of the setter.
            if (keeper->racket_gang < 0)
                install_racket(world_, *keeper, g, "intimidated");
            set_gang_nibble(*keeper, g, 0);   // Y3: L137, vt+0xA4(g, 0) for any gang
            return true;
        }
        case 16: {
            if (!world_.justice || person_index1 == 0) return true;
            auto& crimes = world_.justice->crimes_mutable();
            const auto lists = [](const CrimeEvent& c, std::uint32_t idx1) {
                return std::find(c.witnesses.begin(), c.witnesses.end(),
                                 idx1) != c.witnesses.end();
            };
            bool witness = false;
            for (const CrimeEvent& c : crimes)
                if (lists(c, person_index1)) {
                    witness = true;
                    break;
                }
            if (!witness) {   // fear +10 (0x5A2BB0 @0x4DE2CE)
                if (victim) person_add_fear(*victim, g, 10);
                return true;
            }
            const auto actor1 = static_cast<std::uint32_t>(s.entity_index) + 1;
            CrimeEvent* hit = nullptr;
            for (std::uint8_t docket = 0; docket < 2 && !hit; ++docket)
                for (CrimeEvent& c : crimes)
                    if (c.owner == docket && lists(c, actor1)) {
                        hit = &c;
                        break;
                    }
            if (!hit) return true;
            const auto it = std::find(hit->witnesses.begin(),
                                      hit->witnesses.end(), person_index1);
            if (it == hit->witnesses.end()) return true;
            hit->witnesses.erase(it);
            hit->suspicion += hit->suspicion / -5;
            return true;
        }
        case 24:
        case 25:
        case 35:
            if (victim) person_add_fear(*victim, g, 10);   // @0x4DE2E7
            return true;   // result 1
        default:
            // The victim's home cell (+0x3E/+0x3F, types 1..10)
            // flags |= 4 (L172-183).
            if (victim && victim->has_home && world_.grid) {
                Cell* hc = world_.grid->at_mutable(victim->home_col, victim->home_row);
                if (hc && (hc->master_col != 0xFFFF || hc->master_row != 0xFFFF))
                    hc = world_.grid->at_mutable(hc->master_col, hc->master_row);
                if (hc && hc->type >= 1 && hc->type <= 10) hc->order_flags |= 4;
            }
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return false;   // result 0
    }
}

// Collect protection (0x07, exec 0x4CD730): ph0 routes to a stand
// position beside the order's cell (0x4D8950's nearest standable ring; the
// shared chase stands within 2), ph1/ph2 the walk goal + the 0x665A90 entry,
// and ph3's FIRST tick (its timer still equal to CrimeTime[7] @0x4CD985)
// serves EVERY racket cell of the block's inner 3x3 in ONE pass from the
// stand — types 3/9 (@0x4CD9FB/0x4CDA06), masters, racketed by us and not
// run by us; then the timer counts CrimeTime[7] (Crime.xtx row 7, stock
// 166 — reloaded @0x4CDD26) down by the game speed (@0x4CDD4E) and the
// order ends (ph0 at the stand -> ph4 done). The old port walked to every
// racket cell and paused Stop(160) at each — no 0x40124E(0,160) exists in
// this exec. Per cell: a class-15 keeper at resistance < 180 (@0x4CDA9C)
// pays the demand + backlog lanes (0x626EE0 modes 1/2 @0x4CDABF/0x4CDACE)
// or, short, books the backlog and squeals; any other counter takes the
// else arm (+16 on a live occupier). One collector line per sweep
// (@0x4CDD07): the paid voice unless some till came up short.
// Recode reductions: the stand cell is the chase's ring cell, not
// 0x4D8950's (so retail's "already standing on it -> done unserved" ph0
// edge has no counterpart).  the cell flag
// word is live (paid |= 1 @0x4CDBC6, short or refused |= 8; a served cell
// is skipped), the keeper arm needs the 0x4DD1B0 check, and the order works
// its area: ph0 takes the nearest 0x4D8EA0 kind-7 candidate, the wait
// returns to ph0 and the order ends when none is left.
bool OrderSystem::execute_collect(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    if (!world_.grid || e.gang < 0 || e.gang > 3 || o.dest_col == 0xFFFF)
        return true;
    // The exec steps once per person update (OrderSystem::tick's
    // person-update gate), so ph3's CrimeTime[7] timer is 166 updates, 332 ticks at speed
    // 1, the unit the tour planner prices it in (0x5679E0 case 7: CrimeTime[7] + 400 a
    // block, 48 a fine cell on foot, against city+0x86E8 = 12,000 = the week).
    // Bit 31 of the sweep scratch marks "a sweep of this order
    // already ran" (the area loop's later passes end silently).
    constexpr std::uint32_t kSweptOnce = 0x80000000u;
    // S34: after a dwell (kSweptOnce) ph3 leaves the walk out of the shop in the
    // wait word for ph1 (see ph3's end).
    std::uint16_t walk_out = 0;
    if (o.phase() == 0) {   // fresh sweep: clear stale slot scratch
        if (s.served_mask & kSweptOnce) walk_out = s.wait_ticks;
        s.served_mask &= kSweptOnce;
        s.wait_ticks = 0;
        s.scan_count = 0;
        // ph0 takes the nearest area candidate (0x4D8950 over
        // 0x4D8EA0 kind 7: a block of blob A, type 3/9, our racket, a
        // class-15 keeper, flags & (1|8|2) clear) as the sweep's cell.
        seed_area(o);
        std::uint16_t nc = 0, nr = 0;
        if (!o.area.empty() && nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
            o.dest_col = nc;
            o.dest_row = nr;
        } else if (!o.area.empty() && (s.served_mask & kSweptOnce)) {
            s.served_mask = 0;
            return true;   // the area ran dry: ph4, done
        }
    }
    std::uint32_t bx = o.dest_col / 5u, by = o.dest_row / 5u;

    // The serviceable set: inner-3x3 masters racketed by my gang (§4 sweep).
    const auto cell_at = [&](int sub) -> Cell* {
        return world_.grid->at_mutable(bx * 5 + static_cast<std::uint32_t>(sub / 5),
                                       by * 5 + static_cast<std::uint32_t>(sub % 5));
    };
    const auto serviceable = [&](int sub) -> Cell* {
        if ((s.served_mask >> sub) & 1u) return nullptr;
        Cell* c = cell_at(sub);
        if (!c || !c->is_business()) return nullptr;
        if (c->order_flags & 1) return nullptr;   // Served this week
        if (c->type != 3 && c->type != 9) return nullptr;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF) return nullptr;
        if (c->racket_gang != e.gang) return nullptr;
        if (c->runner_gang == e.gang) return nullptr;   // never mulct our own
        const int a = sub / 5, b = sub % 5;
        if (a < 1 || a > 3 || b < 1 || b > 3) return nullptr;
        return c;
    };
    int next_sub = -1;
    for (int sub = 0; sub < 25 && next_sub < 0; ++sub)
        if (serviceable(sub)) next_sub = sub;

    // One counter of the ph3 pass; returns false when the till came up
    // short (the v38 speech flag).
    const auto serve = [&](Cell* c) -> bool {
        const CellOccupier occ = cell_occupier(*c, entities);
        const int res = (static_cast<int>(c->occ_hostility[e.gang]) -
                         static_cast<int>(c->occ_fear[e.gang]) + 256) >> 1;
        int protection = 20;
        if (world_.econ && c->biz_kind < world_.econ->records.size())
            protection = world_.econ->records[c->biz_kind].protection;
        const int demand =
            protection * (c->racket_level ? c->racket_level : 2) / 2;
        // The keeper arm also needs the 0x4DD1B0 check at the shop
        // (@0x4CDAAB); paid -> flags |= 1 (@0x4CDBC6), short -> |= 8, the
        // else arm -> |= 8 (the human status marker vt+0xA4 is unmodeled).
        if (occ.cls == 15 && res < 180 &&
            squad_proceeds(e, o, c->fine_col, c->fine_row, entities)) {
            bool refused = false;
            long long take = 0;
            if (c->biz_till >= demand) {
                c->biz_till -= demand;
                e.till += demand;
                take += demand;
            } else {
                c->biz_backlog = static_cast<std::uint16_t>(
                    std::min<int>(65535, c->biz_backlog + demand));
                refused = true;
            }
            if (!refused && c->biz_backlog > 0 &&
                c->biz_till >= c->biz_backlog) {
                c->biz_till -= c->biz_backlog;
                e.till += c->biz_backlog;
                take += c->biz_backlog;
                c->biz_backlog = 0;
            }
            if (world_.telemetry) {
                if (refused)
                    world_.telemetry->count_collect_refusal();
                else
                    world_.telemetry->count_collect_serve(take);
            }
            if (refused) mark_local_refusal(world_, *c, e.gang);   // Y3: 0x4CD730 L205-L207
            else if (gang_is_local(world_, e.gang))
                set_gang_nibble(*c, e.gang, 0);   // Y3: 0x4CD730 L188-L193
            if (refused) {
                // The till-short arm (v21 < 0, 0x4CD730 ~l.191-213:
                // cell flags |= 8 + the human marker) books NO attitude -
                // the +16 (occupier vt+0x6C @0x4CDBEE) is the else arm's
                // alone; it only squeals: the crime files when the
                // keeper's +0x20 channel runs over 200 (sub_407BBC; the
                // occ_hostility proxy, the extort precedent).
                c->order_flags |= 8;
                // S40: a filed crime marks the keeper for the gang (0x4CD730
                // @0x4CDB88: 0x5A4780 on the occupier after the filing).
                if (c->occ_hostility[e.gang] > 200 && world_.justice &&
                    world_.justice->file_tipped_crime(
                        static_cast<int>(o.kind), entities, s.entity_index,
                        0, c->fine_col, c->fine_row, world_.grid, rng) != 0)
                    c->occ_tip_marks |=
                        static_cast<std::uint8_t>(1u << static_cast<unsigned>(e.gang));
                return false;
            }
            c->order_flags |= 1;
            return true;
        }
        c->order_flags |= 8;
        mark_local_refusal(world_, *c, e.gang);   // Y3: 0x4CD730 L234-L237
        // The else arm (a hot keeper at resistance >= 180, or a counter
        // without a class-15 keeper): refused outright, unserved; a live
        // occupier takes vt+0x6C(gang, 16) @0x4CDBEE — the keeper's
        // channel, the tag-30 gang host's OWN raw add on its book (the
        // GangCommand reading); a tag-28 front's person attitude is
        // not modeled.
        if (occ.cls == 15) {
            const int h = static_cast<int>(c->occ_hostility[e.gang]) + 16;
            c->occ_hostility[e.gang] =
                static_cast<std::uint8_t>(h > 255 ? 255 : h);
        } else if (occ.cls == 30 && world_.gangs) {
            gang_hostility_raw_add(*world_.gangs, occ.gang, e.gang, 16,
                                   "collector refused");
        }
        return true;   // the else arm leaves the speech flag alone
    };

    switch (o.phase()) {
        case 0: {
            if (next_sub < 0) {
                // Nothing to serve: the refusal default. Report
                // UNCONDITIONALLY — the old flags-5&7 gate let a player
                // sweep whose racket vanished mid-walk (the only human
                // route here; staging requires a racket) complete as
                // plain success. Retail's default arm barks the refusal
                // and never claims completion; within the recode's watch
                // model the honest wire is the failure line (the
                // mid-walk-breach convention). The booked block
                // cell rides along so the NotPaying refusal bark speaks
                // in the counterpart's voice at the block.
                push_feedback(s.entity_index, o.kind, kRefusalNone,
                              o.dest_col, o.dest_row);
                return true;
            }
            // S34 (.1 / C16.3 / S34): ph0 walks to the block's door. A
            // building target (0x6064C0) moves R+0x14 to its door point
            // (0x607530 = CivilianDirector::gang_door: the first side with a door
            // onto pavement, the point just outside it); 0x4C5810 pushes the walk
            // (a GoTo leg, 0x568870 / 0x564060) and R+0x14 goes back to the
            // business cell. The exec is idle while the walk runs (Person_Tick
            // 0x4C3DD0 calls it on an empty goal stack only). A target that is no
            // building is walked to itself. Recode reduction: with no door point
            // the walk takes the door cell every approach leg walks to
            // (door_distance). The old leg stopped within 2 cells of the target.
            int dc = o.dest_col, dr = o.dest_row, dsx = 48, dsy = 48;
            const Cell* tc = world_.grid->at(o.dest_col, o.dest_row);
            const bool building = tc && tc->type >= 1 && tc->type <= 13;
            if (building) {
                CivilianDirector::DoorPoint d;
                if (world_.civilians &&
                    world_.civilians->gang_door(o.dest_col, o.dest_row, e.gang, movement, rng, d)) {
                    dc = d.col;
                    dr = d.row;
                    dsx = d.sub_x;
                    dsy = d.sub_y;
                } else if (door_distance(movement, o.dest_col, o.dest_row, &dc, &dr) < 0) {
                    dc = o.dest_col;
                    dr = o.dest_row;
                }
            }
            s.chase_col = static_cast<std::uint16_t>(dc);
            s.chase_row = static_cast<std::uint16_t>(dr);
            o.dest_sub_x = static_cast<std::int8_t>(dsx);   // the door point's subs
            o.dest_sub_y = static_cast<std::int8_t>(dsy);
            s.leg_active = false;
            s.scan_count = 0;          // ph1: the walk not yet issued
            s.wait_ticks = walk_out;   // ph1 first walks him out of the last shop
            o.set_phase(1);
            return false;
        }
        case 1: {
            // S34: retail's walk starts on the last business cell (C16: the
            // runner walks back out through its door). The recode's man stood at
            // the door, so the walk out is that walk-in's time again, ahead of
            // the walk. A tour with no cell left ends at ph0 inside, as retail's.
            if (waiting(s.wait_ticks)) return false;
            if (s.scan_count == 0) {
                s.scan_count = 1;
                if (e.fine_col != s.chase_col || e.fine_row != s.chase_row) {
                    movement.ensure_agent(s.entity_index);
                    if (movement.order_goto(s.entity_index, s.chase_col, s.chase_row)) {
                        movement.set_dest_sub(s.entity_index, o.dest_sub_x, o.dest_sub_y);
                        s.leg_active = true;
                    }
                    return false;
                }
            }
            // ph1: the walk is spent. 0x609F40 (thunk 0x4046A6): the door was
            // reached; then 0x4C56E0(0) walks him onto the business cell R+0x14
            // and ph2. Recode reductions: a walk that gave up ends the order as
            // the approach legs do (chase_gave_up; retail's
            // 0x411E80 is a no-op OR and its ph0 would pick the same cell again).
            // The recode's walkers do not enter built cells, so the
            // walk onto the business cell is his stand at the door for the time
            // that walk takes at the Walk stride: the Pos6 distance, axis by
            // axis as 0x565120's L leg walks it, at 2 px a person update times
            // the speed byte (5.2; PeopleSprites Walk strides 2).
            if (s.leg_active && !movement.goto_done(s.entity_index)) return false;
            if (s.leg_active && !movement.goto_arrived(s.entity_index)) {
                s.leg_active = false;
                s.chase_gave_up = true;
                s.chase_gave_up_gen = s.q.generation();
                return false;
            }
            s.leg_active = false;
            movement.cancel_goto(s.entity_index);
            reveal_arrival(e, o.dest_col, o.dest_row);
            const int px = std::abs(96 * (static_cast<int>(o.dest_col) - e.fine_col) + 48 - e.sub_x) +
                           std::abs(96 * (static_cast<int>(o.dest_row) - e.fine_row) + 48 - e.sub_y);
            s.wait_ticks = static_cast<std::uint16_t>(std::min(px / 2, 0xFFFF));
            o.set_phase(2);
            return false;
        }
        case 2:
            // ph2: one person update once the walk-in is spent (-> ph3, then
            // 0x665A90 on the target cell: no goal, C16's 809 of 809 calls).
            if (waiting(s.wait_ticks)) return false;
            s.scan_count = 0;   // ph3's first call serves
            o.set_phase(3);
            return false;
        case 3: {
            if (s.scan_count == 0) {
                // The one-pass serve (ph3's first tick), from the stand.
                bool all_paid = true;   // v38
                Cell* voiced = nullptr;
                for (int sub = 0; sub < 25; ++sub) {
                    Cell* c = serviceable(sub);
                    if (!c) continue;
                    if (!serve(c)) all_paid = false;
                    s.served_mask |= 1u << sub;
                    if (!voiced) voiced = c;
                }
                // One collector line per sweep (@0x4CDD07: OkWeak paid /
                // NotPaying when a till came up short), carried on the
                // exchange lane at the first counter served.
                if (voiced)
                    push_exchange(static_cast<std::uint32_t>(s.entity_index),
                                  o.kind, !all_paid, voiced->fine_col,
                                  voiced->fine_row);
                s.scan_count = 1;
                s.wait_ticks = static_cast<std::uint16_t>(
                    crime_time(OrderKind::CollectProtection, 166));
            }
            if (waiting(s.wait_ticks)) return false;
            // The CrimeTime[7] wait ran out -> ph0, the next
            // area candidate (none left -> done). S34: the wait word carries
            // the walk out of this shop to ph1 (the walk-in's distance).
            s.served_mask = kSweptOnce;
            s.scan_count = 0;
            s.wait_ticks = static_cast<std::uint16_t>(std::min(
                (std::abs(96 * (static_cast<int>(o.dest_col) - e.fine_col) + 48 - e.sub_x) +
                 std::abs(96 * (static_cast<int>(o.dest_row) - e.fine_row) + 48 - e.sub_y)) /
                    2,
                0xFFFF));
            o.set_phase(0);
            return false;
        }
        default:
            s.served_mask = 0;
            s.scan_count = 0;
            return true;
    }
}

// Watch/scout (0x0C kind 12 — goal dispatcher case 12 ->
// PersonGoal_WatchScoutStep 0x4CE760, Round-3 W2/W3): the scout
// works the destination BLOCK cell-by-cell behind a per-order visited
// plane (retail: the BitGrid inline at order+0x38 — per-ORDER bookkeeping,
// NOT gang grid D; recode: Slot::served_mask over the 25 block sub-cells,
// the same serialized executor scratch the collect sweep uses, so a
// mid-scout save round-trips through GOCS v13 unchanged). Per step:
//   Corrects (which read case 3 alone): ph0 takes the nearest
//   candidate (0x4D8950 over 0x4D8EA0: type 1..11, unknown to my gang, flags & 2
//   clear), routes to it, ph1 runs the door and danger checks (fail: flags |= 2,
//   next), ph2 enters, ph3 waits the CrimeTime[0xC] word (city+0x16F8 + 32 * kind)
//   and reveals:
//     * the walker's OWN cell, types 1..11;
//     * W3 rival-HQ front-door spot check (0x4C63E0, called ONLY from this step):
//       the current block's centre master must be a TYPE-2 Building, the walker
//       must stand at its authored ANCHOR/front-door cell (the +0x56 tile record:
//       +86 == *a2 && +88 == a2[1], an exact match), and the gate is authored
//       PROMINENCE (+0x44) + stealth (+0xB0 "streetwise") > 60. Recode
//       adaptation: retail walkers stand ON the cell they entered (ph2's
//       vt+0x8C); the recode's cell-level walkability keeps scouts on pavement,
//       so the walker's position is the cell he came to (the order's position,
//       as case 2's reveal takes it). The old Chebyshev <= 1 widening of
//       the walker's own cell named an HQ to a scout who only worked a building
//       beside its front.
// The order completes when no candidate is left. EXPLORE-DRAW: the one draw is
// 0x609CF0's rand(0x13) % 4 in the candidate search (area_candidate case 0xC).
namespace {
constexpr std::uint16_t kWatchStepTicks = 120;
}  // namespace

bool OrderSystem::execute_explore(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement, EntityStore& entities,
                                  IRng& rng) {
    if (!world_.grid || e.gang < 0 || e.gang > 3 || o.dest_col == 0xFFFF)
        return true;
    seed_area(o);
    // The block-centre HQ of the block of the cell the walker came to.
    const auto block_hq = [&]() -> Cell* {
        const std::uint32_t cc = (o.dest_col / 5u) * 5u + 2u;
        const std::uint32_t cr = (o.dest_row / 5u) * 5u + 2u;
        Cell* bc = world_.grid->at_mutable(cc, cr);
        if (bc && (bc->master_col != 0xFFFF || bc->master_row != 0xFFFF))
            bc = world_.grid->at_mutable(bc->master_col, bc->master_row);
        if (bc && (bc->type == 2 || bc->type == 4) && bc->premises &&
            bc->premises->tile_col != 0xFFFF)
            return bc;
        return nullptr;
    };
    // The reveal pair of one expired dwell (0x4CE760 case 3).
    const auto watch_reveals = [&]() {
        // Own cell (GetType(cellAt(pos)) in 1..11) with the
        // occupier-identity rider (a scouted building names its installed runner
        // to the scout's gang). Through the tracked writer so a fresh flip feeds
        // the UX10-01(c) toast.
        mark_occupier_identity(
            reveal_tracked(e.fine_col, e.fine_row, e.gang), e.gang);
        // W3 rival-HQ front-door check (0x4C63E0): the walker stands on the HQ's
        // front cell itself (+0x56 / +0x58 == his position, the cell he came to).
        Cell* bc = block_hq();
        if (!bc) return;
        if (o.dest_col == bc->premises->tile_col && o.dest_row == bc->premises->tile_row) {
            if (static_cast<int>(bc->premises->suspicion) +
                    static_cast<int>(e.stealth) > 60) {
                // The HQ spot check is part of the watch-step pair: its fresh
                // flip toasts too (same feed, same bound).
                if (!bc->known_to(e.gang) && reveal_flips_.size() < 64)
                    reveal_flips_.push_back(
                        {bc->fine_col, bc->fine_row,
                         static_cast<std::int8_t>(e.gang)});
                bc->known_mask |= static_cast<std::uint8_t>(
                    1u << static_cast<unsigned>(e.gang));
            } else if (bc->premises->owner_gang >= 0) {
                // Retail's visited plane (order+0x38, 0x405420 at the end of case
                // 3) stops him re-walking to this door for the rest of the order.
                s.served_mask |= 1u << static_cast<unsigned>(bc->premises->owner_gang & 3);
            }
        }
    };
    switch (o.phase()) {
        case 0:
            s.served_mask = 0;   // fresh plane (order+0x38 ctor)
            s.wait_ticks = 0;
            s.leg_active = false;
            o.set_phase(1);
            return false;
        case 1: {
            // Indoor scouts step out via the pavement ring first (the civilian
            // director's exit model, same snippet as the walk-family executor:
            // chase_target cannot path from an unwalkable start cell).
            // S39 (.2): unless the door scan finds the building's door,
            // which the walk's plan leaves by (MovementSystem::door_start).
            if (!movement.walkable(e.fine_col, e.fine_row) &&
                !movement.door_start(e.fine_col, e.fine_row)) {
                bool out = false;
                for (int radius = 1; radius <= 2 && !out; ++radius) {
                    for (int dy = -radius; dy <= radius && !out; ++dy) {
                        for (int dx = -radius; dx <= radius && !out; ++dx) {
                            const int mm = std::max(dx < 0 ? -dx : dx,
                                                    dy < 0 ? -dy : dy);
                            if (mm != radius) continue;
                            if (!movement.walkable(e.fine_col + dx,
                                                   e.fine_row + dy))
                                continue;
                            e.fine_col =
                                static_cast<std::uint16_t>(e.fine_col + dx);
                            e.fine_row =
                                static_cast<std::uint16_t>(e.fine_row + dy);
                            e.sub_x = 48;
                            e.sub_y = 48;
                            out = true;
                        }
                    }
                }
                if (!out) {
                    // A scout sealed at the start reveals NOTHING:
                    // report instead of claiming completion (retail's exec
                    // re-plans forever and never completes; the failure line is
                    // the recode's honest non-wedge wire).
                    push_feedback(s.entity_index, o.kind, kRefusalNone);
                    return true;
                }
            }
            // ph0: dest := the nearest candidate (0x4D8950 over 0x4D8EA0 kind 0xC:
            // an unknown building of the area); none -> ph4, done.
            // EXPLORE-DRAW: the search passes the scout's movement and the exec's rng, so
            // case 0xC's 0x609CF0 takes its rand(0x13) % 4 on every cell past its front gate.
            std::uint16_t nc = 0, nr = 0;
            explore_skip_ = s.served_mask;
            const bool found = nearest_area_cell(e, o, nc, nr, &movement, &rng);
            explore_skip_ = 0;
            if (!found) {
                s.served_mask = 0;
                return true;
            }
            // 0x609F40: the door of a block-centre type-2 building is its front
            // tile (+0x56 / +0x58). A walker never stands in the HQ itself, so
            // only the W3 check can name it.
            const Cell* tgt = world_.grid->at(nc, nr);
            if (tgt && (tgt->master_col != 0xFFFF || tgt->master_row != 0xFFFF))
                tgt = world_.grid->at(tgt->master_col, tgt->master_row);
            if (tgt && (tgt->type == 2 || tgt->type == 4) && tgt->premises &&
                tgt->premises->tile_col != 0xFFFF) {
                nc = tgt->premises->tile_col;
                nr = tgt->premises->tile_row;
            }
            o.dest_col = nc;
            o.dest_row = nr;
            s.leg_active = false;
            o.set_phase(2);
            return false;
        }
        case 2: {
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities))
                return false;
            Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
            if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                c = world_.grid->at_mutable(c->master_col, c->master_row);
            // ph1's 0x609F40 / 0x40764E fail arm: the cell's flag word |= 2 and the
            // walk goes on to the next candidate.
            if (!leg_reached(movement, s.entity_index, e, o.dest_col, o.dest_row, 2) ||
                !squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) {
                if (c && c->type >= 1 && c->type <= 11) c->order_flags |= 2;
                o.set_phase(1);
                return false;
            }
            // The recode cannot stand in a building, so the walker's own cell of
            // case 3 is the one he came to.
            mark_occupier_identity(reveal_tracked(o.dest_col, o.dest_row, e.gang), e.gang);
            s.wait_ticks = static_cast<std::uint16_t>(
                crime_time(OrderKind::Explore, kWatchStepTicks));   // goal+8 reload
            o.set_phase(3);
            return false;
        }
        case 3:
            if (waiting(s.wait_ticks)) return false;
            watch_reveals();
            sim_log("knownness: scout g%d watch-step at %u,%u (stealth %u)",
                    e.gang, static_cast<unsigned>(e.fine_col),
                    static_cast<unsigned>(e.fine_row),
                    static_cast<unsigned>(e.stealth));
            o.set_phase(1);
            return false;
        default:
            s.served_mask = 0;
            return true;
    }
}

// Executor travel leg toward a (possibly sealed) building cell — the
// dispatch's shared walk/drive pattern (pavement-anchor resolve, indoor
// step-out, the ai_Person_BeginTravel 0x4BFE00 driving hook, then the walk).
// Returns TRUE when movement for this leg is over — standing within 1 cell
// (arrived) or the leg cannot progress (sealed target/start, no route, walk
// gave up); callers re-check the distance and fail honestly. FALSE = still
// walking or riding.
bool OrderSystem::travel_leg(Slot& s, Entity& e, std::uint16_t dc,
                             std::uint16_t dr, MovementSystem& movement,
                             EntityStore& entities) {
    const int here = std::max(std::abs(static_cast<int>(dc) - e.fine_col),
                              std::abs(static_cast<int>(dr) - e.fine_row));
    if (here <= 1) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        // W1 (0x4DD1B0): a completed leg into the destination reveals
        // it to the walker's gang.
        reveal_arrival(e, dc, dr);
        return true;
    }
    // Built destinations are unwalkable: aim at the nearest pavement anchor.
    std::uint16_t wc = dc, wr = dr;
    if (!movement.walkable(dc, dr)) {
        bool found = false;
        for (int radius = 1; radius <= 2 && !found; ++radius)
            for (int dy = -radius; dy <= radius && !found; ++dy)
                for (int dx = -radius; dx <= radius && !found; ++dx) {
                    const int m = std::max(dx < 0 ? -dx : dx,
                                           dy < 0 ? -dy : dy);
                    if (m != radius) continue;
                    if (movement.walkable(dc + dx, dr + dy)) {
                        wc = static_cast<std::uint16_t>(dc + dx);
                        wr = static_cast<std::uint16_t>(dr + dy);
                        found = true;
                    }
                }
        if (!found) return true;   // sealed destination: give up
    }
    // Travel-mode decision (0x4BFE00): far legs ride a gang car; the walk
    // resumes from the parked position when the journey ends.
    if (!s.leg_active && world_.driving) {
        if (world_.driving->riding(s.entity_index) &&
            !world_.driving->cancel_stale_fetch(s.entity_index, wc, wr,
                                                entities, movement))
            return false;   // committed ride / this leg's own fetch
        if (world_.driving->maybe_start_journey(entities, s.entity_index,
                                                wc, wr, movement))
            return false;
    }
    if (!s.leg_active) {
        // Indoor start: step out via the pavement ring first (the civilian
        // director's exit model — same as the dispatch's business family).
        // S39 (.2): a building whose door the scan finds is left by that
        // door: the walk's plan sets him down at the door point (0x564060 -> 0x6071E0,
        // MovementSystem::door_start); the ring stays for a building with none.
        if (!movement.walkable(e.fine_col, e.fine_row) &&
            !movement.door_start(e.fine_col, e.fine_row)) {
            bool out = false;
            for (int radius = 1; radius <= 2 && !out; ++radius)
                for (int dy = -radius; dy <= radius && !out; ++dy)
                    for (int dx = -radius; dx <= radius && !out; ++dx) {
                        const int mm = std::max(dx < 0 ? -dx : dx,
                                                dy < 0 ? -dy : dy);
                        if (mm != radius) continue;
                        if (!movement.walkable(e.fine_col + dx,
                                               e.fine_row + dy))
                            continue;
                        e.fine_col =
                            static_cast<std::uint16_t>(e.fine_col + dx);
                        e.fine_row =
                            static_cast<std::uint16_t>(e.fine_row + dy);
                        e.sub_x = 48;
                        e.sub_y = 48;
                        out = true;
                    }
            if (!out) return true;   // sealed start: give up
        }
        movement.ensure_agent(s.entity_index);
        // S39: the walk (0x4C5810 / 0x568870 -> 0x407068 = 0x564060) ends at a built
        // destination's door point when the scan finds it (walk_to_door); the car's
        // decision above keeps the ring anchor (CHOICE).
        int gc = wc, gr = wr;
        walk_to_door(movement, dc, dr, gc, gr);
        if (!movement.order_goto(s.entity_index, gc, gr))
            return true;   // no agent/route: give up
        s.leg_active = true;
        return false;
    }
    if (movement.goto_done(s.entity_index)) {
        s.leg_active = false;
        if (movement.goto_arrived(s.entity_index)) reveal_arrival(e, wc, wr);
        return true;   // arrived — or the walk gave up; caller re-checks
    }
    return false;
}

// Recruit (0x0F, exec 0x4CF0A0 — the UX8-01/SG8-03 adjudication; the prior
// "CombatAtDestination" port is dead, the retail body holds no combat).
// Retail machine: with a person target (OTGT+24/+28), tail the target and
// make the OFFER — refusal gate `fear_of_gang (content_get_gang_fear
// 0x5A2AB0) + (gang member ? loyalty(+0x9C) : 0) >= recruiter(+0x80)/2 +
// 128`, NoRecruit barks (67/68) + Msg_OrderFailed on refusal; acceptance
// (OkNormal 49-51) pool-inserts (gang+0x27C with the 5->2 MRU trim) and
// re-factions the target. Destination form (case 3): at the staged
// building, offer to up to FIVE tag-26/27/29 civilians (faction 15) — a
// hire writes MY faction into their +0x84, moves them off the city
// "up for recruitment" list (+0x124) into my pool, and bumps the order's
// hired counter; case 4 then waits the +0x16F8 interval and re-sweeps
// forever. Recode deviation (documented): ONE sweep then complete (a book
// order must not stand as an unkillable loop). Every gang's hires go on its
// +0x27C list (S23 the AI's, for the weekly hire; the human's, for his
// hire screen); the join arms below are for a gang past slot 3 only. The
// +0x80 recruiter byte is his Intelligence. Stand-in (the
// targeted poach only; S25 ports the sweep's own gates below): the
// candidate fear
// byte -> the dest cell's occ_fear[gang] (the tag-15 attitude stream —
// the same fear channel, cell-hosted); hires debit the +0x518 AI budget
// exactly like ai_recruit (retail "funds -= wage"; wages bill weekly).
// The join stands in for the pool insert AND the
// weekly hire 0x6D7080 makes from that pool, and every such hire goes
// through the register 0x6D8D10: gang into +0x84 (L26), the 0x460A20 quote
// (L32, thunk 0x404A16) and +0x7E := +0x9A (L34). So the join stamps the
// register's pair, demand = the quote and wage = demand, for a free man and
// a poached one alike. (It drew 24 + 8 * rand(4) for a wage-0 man and kept
// the demand at 0: the first weekly reset 0x460300 L131-L135 raised the
// demand to the quote, and the man, paid a quarter to two thirds of it,
// lost 8 to 32 loyalty a week and walked out with his till.) Not stamped here: the
// register's home (L29-L31) and gun stock add (L36-L60).
static void stamp_hire_register(Entity& t) {
    t.age_base = 100;   // S25: L33 (@0x6D8D8B) +0x9D := 100; the joins stamp joined_week
    t.wage_demand = static_cast<std::uint16_t>(wage_quote(t));
    t.wage = t.wage_demand;
}

bool OrderSystem::execute_recruit(Slot& s, Entity& e, Order& o,
                                  MovementSystem& movement,
                                  EntityStore& entities, IRng& rng) {
    (void)rng;   // The staged wage draw was its only use
    if (e.gang < 0 || !world_.gangs ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size()) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    const int my_gang = e.gang;
    // Candidate fear of my gang: the dest/target cell's occupier-attitude
    // fear byte (0x5A2AB0's per-gang fear read, cell-hosted).
    const auto fear_at = [&](std::uint16_t c, std::uint16_t r) -> int {
        if (!world_.grid || my_gang < 0 || my_gang >= 4) return 128;
        const Cell* cell = world_.grid->at(c, r);
        if (cell && (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF))
            cell = world_.grid->at(cell->master_col, cell->master_row);
        return cell ? cell->occ_fear[my_gang] : 128;
    };
    const int gate = static_cast<int>(e.intelligence) / 2 + 128;   // +0x80
    // S23: an AI gang's accepted man goes on its +0x27C list, the people
    // up for recruitment (0x4CF0A0 L209-L260 / L730-L866; his faction bits L862), and joins
    // only when the weekly hire 0x6D7080 takes him (World::ai_recruit), which culls the list
    // and hires under its cap and three clauses. The Recruit order is the list's only
    // writer. 0x4CF0A0 has no human arm, so the human's man
    // goes on the human's list too and waits for the hire screen (cmd 15 / 16 / 26 / 47,
    // World::hire_listed) or the next Begin, which frees him (0x6D6860 @0x6D6A28). The
    // recode joined him at once.
    std::vector<std::uint32_t>* list =
        (world_.recruit_lists && my_gang >= 0 && my_gang < 4)
            ? &(*world_.recruit_lists)[static_cast<std::size_t>(my_gang)]
            : nullptr;
    // His faction bits are the recruiter's once listed, so no other gang's sweep (faction
    // 15 only, L602) and no second offer of mine takes him.
    // S26: a man the sweep accepts leaves the city's reserve city+0x124 (0x4CF0A0 L632-L720;
    // the AI's listing and the human's join). The person arm (L209-L260) does not touch it.
    const auto unreserve = [&](std::uint32_t i1) {
        if (!world_.reserve_list || i1 == 0) return;
        auto& r = *world_.reserve_list;
        r.erase(std::remove(r.begin(), r.end(), i1), r.end());
    };
    const auto listed = [&](std::uint32_t i1) {
        if (!world_.recruit_lists) return false;
        for (const auto& l : *world_.recruit_lists)
            if (std::find(l.begin(), l.end(), i1) != l.end()) return true;
        return false;
    };

    // ---- targeted poach (retail phase 0/1 with a person target) ----------
    if (o.target_index1 != 0 || o.target_id != 0) {
        std::uint32_t ti1 = 0;
        Entity* t = find_target(o, entities, &ti1);
        if (!t || !t->alive || !t->on_map() || t->arrested || t->custody ||
            t->gang == my_gang) {
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        if (!chase_target(s, e, *t, movement, 1)) return false;
        const int block = t->gang >= 0 ? t->loyalty : 0;
        if (block + fear_at(t->fine_col, t->fine_row) >= gate) {
            // The offer refused (NoRecruit pair + Msg_OrderFailed arm).
            push_feedback(s.entity_index, o.kind, kRefusalNone);
            return true;
        }
        // The accepted offer, 0x4CF0A0 L348-L350 `+0x84 |= 0x100000;
        // &= ~0x200000`: he stays on his old gang's lists and walks out at its next reset
        // (World::run_weekly_crew_morale), and that release reads him as settled again
        // (L106 sets the bit first). CHOICE: the bit is written for a man with a gang only;
        // a free man's +0x84 is left alone, as the recode runs no reset for the free men
        // that would clear it (whether retail's does is not read).
        if (t->gang >= 0) {
            t->leaving = true;
            t->settled = false;
        }
        if (list) {   // S23: L209-L260, the list (once)
            if (ti1 != 0 && !listed(ti1)) list->push_back(ti1);
            sim_log("recruit: g%d listed tag-%u at (%u,%u)", my_gang, t->raw_tag,
                    t->fine_col, t->fine_row);
            return true;
        }
        t->gang = my_gang;
        // The human's join stands for the old gang's reset release and the hire
        // at once (the reduction above), so the walk-out bit is spent here; `settled`
        // stays clear (L350; no hire path writes it) until his first reset with us.
        t->leaving = false;
        if (world_.week) t->joined_week = *world_.week + 1;
        stamp_hire_register(*t);   // 0x6D8D10 L26-L34
        gd.ledger.ai_budget -= t->wage;
        sim_log("recruit: g%d poached tag-%u at (%u,%u) wage %u", my_gang,
                t->raw_tag, t->fine_col, t->fine_row, t->wage);
        return true;
    }

    // ---- destination sweep ------------------------------------------------
    // The offer at a spot (retail ph3, up to five of the building's tag-26/27/29 free men);
    // returns how many took it.
    // S25: ph3 (0x4CF0A0 L553-L861, 0x4CFA01..) sweeps the occupant chain of the building
    // 0x402851 finds at the order's cell (vt+0x20 type 1..10, chain head +0x20, next
    // +0x14), not the cells around it: the recode's building is the cell's master. For each
    // tag-26 / 27 / 29 man with bits 15 (L586-L592) the offer is refused when
    //  - his own attitude byte 0x5A2AB0(recruiter's gang) (+0x18 + g, the hostility the
    //    recode keeps) exceeds the recruiter's Intelligence +0x80 / 2 + 128 (L596-L598);
    //  - he is a tag 29 whose vt+0x110 (top) exceeds (Constants[135] 40 + Intelligence) / 4
    //    (dword_902908, L600-L604);
    //  - otherwise his vt+0x10C (mean) exceeds 0x6D8B80(gang) + Constants[136] 36
    //    (dword_902728) or his top exceeds 0x6D8B80(gang) + Constants[137] 45 (dword_902AA8,
    //    L607-L614).
    // The 3 x 3 cells and the cell's occupier fear the recode read instead listed men of
    // the businesses next door (an L5 hood beside an L6 cell, the 26 / 27s beside a hood
    // cell) and none of these refusals. CHOICE: the chain's order is the store's.
    const int k_int_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitIntelligenceAdd, 40));
    const int k_mean_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitSizeAddAvg, 36));
    const int k_top_add = static_cast<int>(
        data::constant_or(world_.constants, data::GameConstants::kRecruitSizeAddHigh, 45));
    const auto building_of = [&](int c, int r) -> long long {
        const Cell* cell = world_.grid ? world_.grid->at(static_cast<std::uint32_t>(c),
                                                         static_cast<std::uint32_t>(r))
                                       : nullptr;
        if (cell && (cell->master_col != 0xFFFF || cell->master_row != 0xFFFF)) {
            c = cell->master_col;
            r = cell->master_row;
        }
        // A municipal building has no master word: its cells of one sub-kind in the block
        // are the one object (0x5C4A60's sibling rule).
        if (cell && cell->type == 8)
            return (1LL << 40) |
                   (static_cast<long long>(world_.grid->cell_index_of(*cell) / 25) << 8) |
                   static_cast<long long>(cell->civic_kind);
        return (static_cast<long long>(r) << 16) | static_cast<long long>(c);
    };
    const auto sweep = [&](std::uint16_t gc, std::uint16_t gr) {
        const long long site = building_of(gc, gr);
        const int strength = gang_list_strength_of(entities.all(), my_gang);
        int hired = 0;
        // L555-L563: no building there (vt+0x20 outside 1..10) and the sweep finds nobody.
        const Cell* spot = world_.grid ? world_.grid->at(gc, gr) : nullptr;
        if (spot && (spot->type < 1 || spot->type > 10)) return 0;
        auto& all = entities.all_mutable();
        for (std::size_t i = 0; i < all.size() && hired < 5; ++i) {
            Entity& t = all[i];
            if (t.kind != EntityKind::Person || !t.alive || !t.on_map())
                continue;
            if (t.gang >= 0 || t.arrested || t.custody) continue;
            if (t.raw_tag != 26 && t.raw_tag != 27 && t.raw_tag != 29)
                continue;
            if (building_of(t.fine_col, t.fine_row) != site) continue;
            const auto i1 = static_cast<std::uint32_t>(i) + 1;
            if (listed(i1)) continue;              // S23: faction no longer 15
            const int host =
                (my_gang >= 0 && my_gang < 4)
                    ? t.attitude_hostility[static_cast<std::size_t>(my_gang)]
                    : 0;
            if (host > gate) continue;             // L598: the offer refused
            const int top = person_stat_top(t);
            if (t.raw_tag == 29 && top > (k_int_add + static_cast<int>(e.intelligence)) / 4)
                continue;                          // L600-L604
            if (person_stat_mean(t) > strength + k_mean_add || top > strength + k_top_add)
                continue;                          // L607-L614
            if (list) {
                // S23: L730-L866, appended to my list; no wage and no budget read
                // here (0x6D7080's hire debits +0x518, L292).
                list->push_back(i1);
                unreserve(i1);
                ++hired;
                sim_log("recruit: g%d listed tag-%u at (%u,%u)", my_gang, t.raw_tag,
                        t.fine_col, t.fine_row);
                continue;
            }
            if (gd.ledger.ai_budget <= 0) break;   // hire budget spent
            unreserve(i1);
            t.gang = my_gang;
            if (world_.week) t.joined_week = *world_.week + 1;
            stamp_hire_register(t);   // 0x6D8D10 L26-L34
            gd.ledger.ai_budget -= t.wage;
            ++hired;
            sim_log("recruit: g%d hired tag-%u at (%u,%u) wage %u",
                    my_gang, t.raw_tag, t.fine_col, t.fine_row, t.wage);
        }
        return hired;
    };
    // S24: the area form, an AI gang's order with no person (task 30's
    // batch, ai_recruit_batch, and the one-cell areas seed_area gives the others). 0x4CF0A0
    // without a target: ph0 0x4D8950 (thunk 0x403143) takes the nearest cell of the area
    // that 0x4D8EA0's kind-15 arm accepts (a type 3 / 9 building with a door; a type-8
    // Exchange task 30 marked never passes) and routes there (0x400), or, none left, ends
    // (0x1400 | 1); ph3 is the offer; ph4 waits CrimeTime[15] (+0x16F8 + 32 * 15) and then
    // clears the cell from the area (0x411EC0) and goes back to ph0. S23's AI orders held
    // one site each and ended after its sweep. Reduction (as the Extort area's): a building
    // the walk cannot reach is cleared and skipped.
    if (list && !o.area.empty() && area_cell_kind(o)) {
        switch (o.phase()) {
            case 0: {
                std::uint16_t nc = 0, nr = 0;
                if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
                    o.set_phase(4);
                    return true;   // no candidate left: done
                }
                o.dest_col = nc;
                o.dest_row = nr;
                s.leg_active = false;
                o.set_phase(1);
                return false;
            }
            case 1: {
                if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities)) return false;
                if (leg_reached(movement, s.entity_index, e, o.dest_col, o.dest_row, 2))
                    (void)sweep(o.dest_col, o.dest_row);   // 0x40764E: the building reached
                s.wait_ticks = static_cast<std::uint16_t>(crime_time(OrderKind::Recruit, 166));
                o.set_phase(3);
                return false;
            }
            case 3:
                if (waiting(s.wait_ticks)) return false;
                o.area.clear_bit(o.dest_col, o.dest_row);
                o.set_phase(0);
                return false;
            default:
                return true;
        }
    }
    const std::uint16_t gc = o.dest_col != 0xFFFF ? o.dest_col : s.anchor_col;
    const std::uint16_t gr = o.dest_row != 0xFFFF ? o.dest_row : s.anchor_row;
    switch (o.phase()) {
        case 0:
            if (!travel_leg(s, e, gc, gr, movement, entities)) return false;
            if (!leg_reached(movement, s.entity_index, e, gc, gr, 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // spot unreachable: Msg_OrderFailed wire
            }
            o.set_phase(1);
            return false;
        default: {
            const int hired = sweep(gc, gr);
            // (the roll-anywhere "local pool" fallback that minted
            // hoods at ANY destination is retired — the free agents exist
            // only where the weekly supply 0x661160 stations them: gyms /
            // pool halls / docks / the Employment Exchange for hoods, the
            // Courthouse and law firms for lawyers, accountancies.)
            if (hired == 0) {
                // NoRecruit refusal pair; the honest wire is the plain
                // order-failed report (retail loops on its revisit
                // interval instead — deviation noted above).
                push_feedback(s.entity_index, o.kind, kRefusalNone);
            }
            return true;
        }
    }
}

// Export goods (0x1F, exec 0x4CB340 — SG8-02; the dispatch-default false
// "completed" wire is dead). Retail machine: ph0 gates the staged cell on
// the WAREHOUSE class (vtbl+32 == 6) and begins travel; ph1 (arrived)
// attaches the depot supply-contract node for the building
// (OrderQueue_FindDstBySrc 0x41FBD0 on city+0x84A4+0x8C·g; node+0x54 |= 4
// in-transit) and TRUCKS the load out (vtbl+0xE8 ride); ph2 delivers
// (OrderQueue_TickAgentDelivery 0x41FD70) — barks GetLoaded(20)/Unload(21),
// Msg_OrderFailed on every failure arm.
// sale-flagged crates land in the depot +0x7C FOR-SALE pool — "how carted
// crates leave the depot" — and the weekly liquidation (§7.3 = the Export
// Ratio band) books the cash into the +0x4F8 sales ledger.
// Recode shape (the player-facing slice; the contract QUEUE itself stays
// the weekly cart abstraction): ph0 travel to the staged SOURCE — a
// gang-run warehouse (retail's class-6 gate) extended to any owned
// premises/legal front holding contraband stock (player rackets are the
// live stock hosts) — ph1 LOAD whole cases out of the cell stocks
// (visible decrement; Slot::served_mask carries the 3 case counts), ph2
// truck the load to the gang depot anchor, ph3 unload into the depot
// for-sale pools; the weekly liquidation prices it per the Export Ratio
// band. Failure arms refund in-transit cases to the depot FRESH pool
// (§7.4's refund branch) and report plain order-failed — no false success.
bool OrderSystem::execute_export(Slot& s, Entity& e, Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities, IRng& rng) {
    (void)rng;
    if (!world_.grid || !world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size() ||
        o.dest_col == 0xFFFF) {
        push_feedback(s.entity_index, o.kind, kRefusalNone);
        return true;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    // Source cell (master redirect) + its per-commodity stock words.
    const auto source_cell = [&]() -> Cell* {
        Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
            c = world_.grid->at_mutable(c->master_col, c->master_row);
        return c;
    };
    const auto stock_words = [&](Cell* c,
                                 std::uint16_t* w[3]) -> bool {
        w[0] = w[1] = w[2] = nullptr;
        if (!c) return false;
        if (c->premises && c->premises->owner_gang == e.gang) {
            // Owned racket/premises: the +0x68/6A/6C stock words.
            w[0] = &c->premises->liquor;
            w[1] = &c->premises->stolen;
            w[2] = &c->premises->cfeit;
            return true;
        }
        if ((c->type == 6 || c->is_business()) &&
            c->runner_gang == e.gang) {
            // Gang-run warehouse (retail's class-6 gate) / legal front.
            w[0] = &c->biz_stock_liquor;
            w[1] = &c->biz_stock_stolen;
            w[2] = &c->biz_stock_cfeit;
            return true;
        }
        return false;
    };
    // Depot anchor (section-5 L4 / generator HQ park); HQ as fallback.
    std::uint16_t dep_c = gd.depot.col, dep_r = gd.depot.row;
    if (dep_c == 0xFFFF && gd.hq_col >= 0) {
        dep_c = static_cast<std::uint16_t>(gd.hq_col);
        dep_r = static_cast<std::uint16_t>(gd.hq_row);
    }
    const auto cases_of = [&](int k) {
        return static_cast<int>((s.served_mask >> (8 * k)) & 0xFFu);
    };

    switch (o.phase()) {
        case 0: {
            std::uint16_t* w[3];
            Cell* src = source_cell();
            if (!stock_words(src, w) || dep_c == 0xFFFF) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // not an exportable source / no depot
            }
            if (*w[0] < 100 && *w[1] < 100 && *w[2] < 100) {
                // Less than one whole case anywhere: nothing to cart.
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement,
                            entities))
                return false;
            if (!leg_reached(movement, s.entity_index, e, o.dest_col, o.dest_row, 1)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // source unreachable
            }
            o.set_phase(1);
            return false;
        }
        case 1: {
            // LOAD whole cases (u8 per commodity — the §7.4 node's
            // caseCount width) out of the source stocks.
            std::uint16_t* w[3];
            Cell* src = source_cell();
            if (!stock_words(src, w)) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // source flipped while walking
            }
            s.served_mask = 0;
            int total = 0;
            for (int k = 0; k < 3; ++k) {
                int cases = *w[k] / 100;
                if (cases > 255) cases = 255;
                if (cases <= 0) continue;
                *w[k] = static_cast<std::uint16_t>(*w[k] - 100 * cases);
                s.served_mask |= static_cast<std::uint32_t>(cases)
                                 << (8 * k);
                total += cases;
            }
            if (total == 0) {
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;   // stock drained while walking
            }
            sim_log("export: g%d loaded %d/%d/%d cases at (%u,%u)", e.gang,
                    cases_of(0), cases_of(1), cases_of(2), src->fine_col,
                    src->fine_row);
            o.set_phase(2);
            return false;
        }
        case 2:
            // Truck route to the depot (far legs ride a gang car — the
            // journey is the visible truck run).
            if (!travel_leg(s, e, dep_c, dep_r, movement, entities))
                return false;
            if (!leg_reached(movement, s.entity_index, e, dep_c, dep_r, 1)) {
                // Depot unreachable: refund the in-transit cases to the
                // FRESH pool (§7.4's refund branch) and fail honestly.
                for (int k = 0; k < 3; ++k)
                    gd.depot.fresh[static_cast<std::size_t>(k)] +=
                        100 * cases_of(k);
                s.served_mask = 0;
                push_feedback(s.entity_index, o.kind, kRefusalNone);
                return true;
            }
            o.set_phase(3);
            return false;
        default: {
            // Unload into the FOR-SALE pools (§7.4 sale lane); the weekly
            // liquidation books the Export Ratio price into +0x4F8.
            const int c0 = cases_of(0), c1 = cases_of(1), c2 = cases_of(2);
            for (int k = 0; k < 3; ++k)
                gd.depot.for_sale[static_cast<std::size_t>(k)] +=
                    100 * cases_of(k);
            s.served_mask = 0;
            sim_log("export: g%d unloaded %d/%d/%d cases at the depot "
                    "(%u,%u) — for sale at the export ratio",
                    e.gang, c0, c1, c2, dep_c, dep_r);
            return true;
        }
    }
}

// Buy premises (0x06 -> 0x4CC8F0 settle): treasury pays Order.money; the
// buyer person becomes the stationed runner (cell attach vtbl+0xAC). Closed
// premises: the GANG owns the shell, the buyer leaves (spec §1.1).
//
// (wave-15): the acceptance set is the SHARED settlement contract
// core::buy_target_class (city_grid.h) — the same predicate the stage gate
// runs, so a booked order always resolves here. Every refusal arm now
// reports: plain-fail feedback -> the tick watch's Msg_OrderFailed telegram
// ("%s order failed." 0x481290 — the retail failure surface; the gang-run
// case is retail's exec-level Msg_OrderFailed at 0x4CC470 ln 150-173, the
// funds/wrong-state cases are the sweep's fail-code report to the gang sink
// 0x6D9CA0). NOTHING returns silently any more.
void OrderSystem::settle_buy(std::size_t buyer_index, EntityStore& entities,
                             const Order& o) {
    if (!world_.grid || !world_.gangs) return;
    Entity& e = entities.all_mutable()[buyer_index];
    if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= world_.gangs->size())
        return;
    const auto fail = [&](const char* why) {
        sim_log("buy: g%d FAILED at (%u,%u) - %s", e.gang, o.dest_col,
                o.dest_row, why);
        push_feedback(static_cast<std::uint32_t>(buyer_index), o.kind,
                      kRefusalNone);
    };
    Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c->master_col, c->master_row);
    if (!c) {
        fail("no cell");
        return;
    }
    const BuyTarget bt =
        buy_target_class(*world_.grid, o.dest_col, o.dest_row);
    if (bt == BuyTarget::No) {
        // Stage-side contract breach (rival bought it mid-walk, premises
        // installed, ...): retail's exec rival-check arm — order failed.
        fail(c->runner_gang >= 0 ? "already gang-run" : "not purchasable");
        return;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    // Price: the booked Order.money when the card carried one, else the
    // retail quote for the branch (Property_QuoteOrderPrice 0x5271C0:
    // type-7 charity (band+15)*SetupCost/15, type-6 warehouse band arm;
    // business keeps the recode's standing 500 floor).
    // S21: an AI card pays its own word and nothing else. 0x4CC8F0 charges
    // a2+0x1C (L286-L288, L325-L327) and the debrief 0x49B700 case 6 gates it on the
    // treasury reaching that word (L157-L160); task 6 / task 3 leave it 0 (0x566900 L28), so
    // the AI takes the shop for nothing. The quote fallback stays for the book's cards.
    const bool ai_card = (o.flags & kOrderAutoIssued) != 0;
    std::int32_t price = o.money;
    if (price <= 0 && !ai_card) {
        switch (bt) {
            case BuyTarget::Kitchen:
                price = world_.economy
                            ? world_.economy->quote_order_money(
                                  7, 0, c->land_value)
                            : 120;
                break;
            case BuyTarget::Warehouse:
                price = world_.economy
                            ? world_.economy->quote_order_money(
                                  6, 0, c->land_value)
                            : 1700;
                break;
            case BuyTarget::Lot:   // vt+0xE0 on a lot: 0x527530, 6 * ELC[band] / 5
                price = world_.economy ? world_.economy->quote_empty_land(c->land_value) : 48;
                break;
            default:
                price = 500;
                break;
        }
    }
    if (price < 0 || (price == 0 && !ai_card)) {
        fail("no price quote");
        return;
    }
    if (gd.cash < price) {   // sweep funds gate (0x49B700 ln 157-162)
        fail("not enough money");
        return;
    }
    gd.cash -= price;
    gd.ledger.setup_paid += price;   // +0x508 lane (0x4CC8F0)
    // A vacant cell (vt+0xDC, 0x4CC8F0 L78 / L310-L318) takes the vacant arm: the
    // raze 0x557AF0, then vt+0xD8(1) and the command's install on the cell at the master's
    // position (World::buy_vacant). The occupied arms (types 3 / 9 / 6 / 7) install the man.
    // Reduction: without the World hooks the shell is hosted in place, as before.
    if (bt == BuyTarget::ClosedShell && world_.biz_ops) {
        const std::uint16_t mc = c->fine_col, mr = c->fine_row;
        world_.biz_ops->buy_vacant(mc, mr, e.gang);
        sim_log("buy: g%d bought vacant (%u,%u) for $%d", e.gang, mc, mr, price);
        return;
    }
    set_gang_host(*world_.grid, *c, e.gang);   // S36: the 0x525710 install arm's claim step
    // Installing our unit as the occupier reveals the cell to the
    // owning gang (the 28/31 install arm @00525F97).
    c->known_mask |=
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(e.gang & 3));
    // (1): 0x4CC8F0 L90-131 (disasm 0x4CCB22-0x4CCB48) — buying a
    // Newspaper (kind 139, vt+0x12C == 0x8B) wins over the city+0x44 org
    // whose office (+0xCC/+0xCE) is this master cell: setHostility(g,
    // (u8)hostility(g) >> 1) and fear(g) -= 64 (clamped at 0). The key
    // compares org+0xCC/+0xCE with the master's +4/+5 fine col/row (§3 —
    // settled): stock offices are authored stale; only Scene3 x2 /
    // Scene10 x1 match, as in retail; a generated city's offices are the
    // step-18 scan (World::load_generated) and all match.
    if (c->biz_kind == 139 && world_.newspaper_orgs) {
        const int g = e.gang & 3;
        for (NewspaperOrg& org : *world_.newspaper_orgs) {
            if (org.office_col != static_cast<std::int16_t>(c->fine_col) ||
                org.office_row != static_cast<std::int16_t>(c->fine_row))
                continue;
            const auto gi = static_cast<std::size_t>(g);
            org.hostility[gi] = static_cast<std::uint8_t>(org.hostility[gi] >> 1);
            const int f = static_cast<int>(org.fear[gi]) - 64;
            org.fear[gi] = static_cast<std::uint8_t>(f < 0 ? 0 : f);
            break;
        }
    }
    if (bt == BuyTarget::ClosedShell || bt == BuyTarget::Lot) {
        // Closed shell: gang-owned, no stationed runner; buyer walks away
        // (0x4CC8F0 ln 319-329 attaches the GANG object).
        c->runner_entity = 0;
    } else {
        c->runner_entity = static_cast<std::uint32_t>(buyer_index) + 1;
    }
    sim_log("buy: g%d bought %s (%u,%u) for $%d%s", e.gang,
            bt == BuyTarget::Lot         ? "lot"
            : bt == BuyTarget::Kitchen   ? "soup kitchen"
            : bt == BuyTarget::Warehouse ? "warehouse"
            : bt == BuyTarget::ClosedShell ? "closed shell"
                                           : "business",
            c->fine_col, c->fine_row, price,
            bt == BuyTarget::ClosedShell ? " (no runner)" : "");
    book_lot_news(13, *c, e.gang);   // 0x439050
}

// AI-BUY-SETTLE (V4.1, C24.1): the rollover's settle of the AI Buys. Retail runs
// it inside each lieutenant's weekly 0x48E140, whose first call vt+0x160 = 0x49B700 walks
// (1) the members +0x1C0, each one's vt+0x160 = 0x4C7DE0 reporting his current order: case 6
// (@0x4C7EDB) settles through 0x4CC8F0 (thunk 0x408A44) when the order stands at phase 4 and
// the treasury +0x514 covers the order's +0x1C (L78-L81, else LABEL_7: the failed report);
// (2) the +0x258 book, whose case 6 (@0x49B8B5, ecx = the lieutenant) takes the same gate
// (L157-L161). The book is then emptied (0x48E140 L215-L247), and a man's own weekly
// 0x4C3AA0 deletes his order after the report (L22-L27).
// REDUCTIONS: the member walk is every live gang person holding a Buy, in roster order
// (an AI order always goes to a bound team man, 0x6D4690 / 0x6DBFE0, so he sits on a
// lieutenant's +0x1C0; the recode's AI binding keeps no crew link to say whose), then the
// book in its booking order. A record's lieutenant is the buyer's crew head, else the buyer
// himself; a record whose lieutenant is gone is dropped (his weekly no longer runs). The
// settle is settle_buy (its funds gate is the +0x514 >= +0x1C test).
// HUMAN-BUY-SETTLE: the human's Buys take the same walk (C24.4 saw g0's 0x48E140); his men's
// weekly delete follows it (World::delete_human_week_orders).
void OrderSystem::settle_week_buys(EntityStore& entities) {
    auto& all = entities.all_mutable();
    for (Slot& s : slots_) {
        if (s.entity_index >= all.size()) continue;
        const Entity& e = all[s.entity_index];
        if (e.kind != EntityKind::Person || !e.alive || e.gang < 0) continue;
        Order* o = s.q.current_mutable();
        if (!o || o->kind != OrderKind::BuyPremises || o->phase() != 4) continue;
        const Order settled = *o;
        settle_buy(s.entity_index, entities, settled);
        s.q.complete_current();   // 0x4C3AA0 L22-L27: the reported order is deleted
        s.leg_active = false;
        s.wait_ticks = 0;
    }
    std::vector<BuyBookEntry> book;
    book.swap(buy_book_);
    for (const BuyBookEntry& b : book) {
        if (b.settler_index1 == 0 || b.settler_index1 > all.size()) continue;
        const Entity& l = all[b.settler_index1 - 1];
        if (l.kind != EntityKind::Person || !l.alive || l.gang < 0) continue;
        if (b.order.phase() != 4) continue;
        settle_buy(b.settler_index1 - 1, entities, b.order);
    }
}

// Run business (0x02 -> 0x4CC360): manager swap on an ALREADY gang-run cell.
// The wrong-state arms (not a business any more / not our cell)
// report — retail 0x4CC070 carries the 0x40818E Msg_OrderFailed wire; the
// recode completed them as plain success with no manager installed.
void OrderSystem::settle_run(std::size_t runner_index, EntityStore& entities,
                             const Order& o) {
    if (!world_.grid) return;
    Entity& e = entities.all_mutable()[runner_index];
    const auto fail = [&](const char* why) {
        sim_log("run: g%d FAILED at (%u,%u) - %s", e.gang, o.dest_col,
                o.dest_row, why);
        push_feedback(static_cast<std::uint32_t>(runner_index), o.kind,
                      kRefusalNone);
    };
    Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
    if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
        c = world_.grid->at_mutable(c->master_col, c->master_row);
    // 0x4CC360 installs the man (vt+0xAC) on any type 1..11 cell owned by his gang
    // (vt+0x58) whose occupier is class 28 or 30: a premises its gang owns and a warehouse /
    // soup kitchen it runs as well as a business (Assets' 0x4B5AF0 lists premises sites).
    // Reduced: a held Lot (type 1) or a type-4 / 5 / 8 / 10 / 11 cell is still refused.
    const bool premises_ours = c && c->premises && c->premises->ill_type <= 14 &&
                               c->premises->owner_gang == e.gang;
    if (!c || (!c->is_business() && c->type != 6 && c->type != 7 && !premises_ours)) {
        fail("not a business");
        return;
    }
    if (c->runner_gang != e.gang && !premises_ours) {   // only cells we already run
        fail("not our business");
        return;
    }
    c->runner_entity = static_cast<std::uint32_t>(runner_index) + 1;
}

// Deliver/donate money (0x08 -> 0x4CE3A0 settle): treasury -> donations;
// heat relief (x0.95 own members' suspicion), local goodwill: +16 land value
// on the 11x11 block window and -30 occupier hostility on civilian cells.
void OrderSystem::settle_deliver(Entity& e, EntityStore& entities,
                                 const Order& o) {
    if (!world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size())
        return;
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    // S30: an unset amount takes the quote both of retail's producers stamp (the order
    // page 0x5B8920 L83-L100 and the AI's Donate task 0x4B35F0 L48): 0x4038DC = 0x55EC80,
    // Economy::quote_corner_lot on the target cell's block land value (was a flat $500).
    std::int32_t amount = o.money;
    if (amount <= 0) {
        const Cell* dc = world_.grid ? world_.grid->at(o.dest_col, o.dest_row) : nullptr;
        amount = Economy::quote_corner_lot(dc ? dc->land_value : 0);
    }
    gd.cash -= amount;   // no funds check: donations may run the till negative
    // The type-12 press record {u8 gang, i32 $} (0x438F60).
    {
        NewsEvent ev;
        ev.type = 12;
        ev.gang = static_cast<std::uint8_t>(e.gang);
        ev.amount = amount;
        book_news_event(ev);
    }
    // +0x504 lane (donations book with protection/election spend — 05 §8.0;
    // rebooked from the invented purchases lane).
    gd.ledger.protection_paid += amount;
    for (Entity& m : entities.all_mutable())
        if (m.gang == e.gang && m.suspicion > 0)
            m.suspicion = static_cast<std::int16_t>(m.suspicion * 95 / 100);
    // Chain 4 (14 / p3):
    // donations relieve the MAYOR channel x0.95 and every OFFICIAL's favor
    // book x0.90 toward the donor's gang.
    if (e.gang >= 0 && e.gang < 4) {
        const auto dg = static_cast<std::size_t>(e.gang);
        if (world_.mayor)
            world_.mayor->hostility[dg] = static_cast<std::uint8_t>(
                world_.mayor->hostility[dg] * 95 / 100);
        for (Entity& m : entities.all_mutable())
            if (m.kind == EntityKind::Person && m.alive &&
                (m.raw_tag == 21 || m.raw_tag == 22) &&
                m.official_favor[dg] > 0)
                m.official_favor[dg] = static_cast<std::uint8_t>(
                    m.official_favor[dg] * 90 / 100);
    }
    if (!world_.grid || e.gang > 3) return;
    const int bx0 = o.dest_col / 5, by0 = o.dest_row / 5;
    for (int by = by0 - 5; by <= by0 + 5; ++by) {
        for (int bx = bx0 - 5; bx <= bx0 + 5; ++bx) {
            if (bx < 0 || by < 0 ||
                bx >= static_cast<int>(world_.grid->width()) ||
                by >= static_cast<int>(world_.grid->height()))
                continue;
            for (int sc = 0; sc < 5; ++sc)
                for (int sr = 0; sr < 5; ++sr) {
                    Cell* c = world_.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sc),
                        static_cast<std::uint32_t>(by * 5 + sr));
                    if (!c) continue;
                    const int lv = c->land_value + 16;
                    c->land_value = static_cast<std::uint8_t>(lv > 255 ? 255 : lv);
                    if (c->is_business() && c->racket_gang != e.gang) {
                        const int h =
                            static_cast<int>(c->occ_hostility[e.gang]) - 30;
                        c->occ_hostility[e.gang] =
                            static_cast<std::uint8_t>(h < 0 ? 0 : h);
                    }
                }
        }
    }
}

// Set up business (0x09 -> 0x4CD2E0): mode 2 = illegal convert (premises
// install), mode 3 = legal build on a Lot; treasury-gated on Order.money.
// Every failure arm reports — retail 0x4CCEF0 carries the 0x40818E
// Msg_OrderFailed wire and the funds gate is the -7 refusal voice class;
// the recode completed a failed build as plain success (the "(void)ok"
// silent-partial the probe hunted).
void OrderSystem::settle_setup(std::size_t builder_index,
                               EntityStore& entities, const Order& o) {
    Entity& e = entities.all_mutable()[builder_index];
    if (!world_.biz_ops || !world_.gangs || e.gang < 0 ||
        static_cast<std::size_t>(e.gang) >= world_.gangs->size()) {
        push_feedback(static_cast<std::uint32_t>(builder_index), o.kind,
                      kRefusalNone);
        return;
    }
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
    if (gd.cash < o.money) {                      // weekly funds gate (§3)
        // The retail money refusal (-7 NotEnoughMoney, 0x5BBEE0): the
        // reasoned voice; the tick watch suppresses the completed line.
        push_feedback(static_cast<std::uint32_t>(builder_index), o.kind,
                      kRefusalNotEnoughMoney);
        return;
    }
    bool ok = false;
    if (o.setup_mode == 2) {
        // UI-SETUP-B (2): 0x4CD2E0 case 2 hands the record's mode / kind to
        // 0x556110, which takes the Lot at the destination only (0 = fail),
        // and copies the front (+70) into the new premises cell.
        ok = world_.biz_ops->install_illegal(o.dest_col, o.dest_row, o.bkind, e.gang,
                                             o.money, o.front_col, o.front_row,
                                             builder_index);
    } else if (o.setup_mode == 6 || o.setup_mode == 7) {
        // S40 (.3): 0x556110 cases 6 / 7 take the kind inside its group
        // (case 6 reads only the first warehouse row; case 7 the charity row
        // grp5start + kind).
        ok = world_.biz_ops->build_civic(o.setup_mode, o.dest_col, o.dest_row, o.bkind,
                                         e.gang, o.money);
    } else if (o.setup_mode != 3) {
        // S40: 0x556110 switches on modes 2..7 only (@0x5561BD `sub eax, 2`, six
        // cases; 4 / 5 and anything past 7, mode 9 included, take the default arm,
        // return 0), so 0x4CD2E0 fails the settle (`if (!v7) return 0`).
        ok = false;
    } else {
        // Mode 3 (0x556110 case 3): the kind is the Economics row itself (U9,.
        // 1; modes 6 / 7 count inside their group and settle above).
        ok = world_.biz_ops->build_legal(o.dest_col, o.dest_row, o.bkind, e.gang, o.money);
    }
    if (!ok) {
        sim_log("setup: g%d FAILED at (%u,%u) - site refused the build",
                e.gang, o.dest_col, o.dest_row);
        push_feedback(static_cast<std::uint32_t>(builder_index), o.kind,
                      kRefusalNone);
    } else if (world_.grid) {
        // 0x439260.
        if (const Cell* sc = world_.grid->at(o.dest_col, o.dest_row))
            book_lot_news(14, *sc, e.gang);
    }
}

// The shared filter of the 0x439050 / 0x439260 producers: a type-3
// cell of kind (vt+0x12C, +0x54) {0x1F, 0x43, 0x44, 0x4F, 0x66, 0x67, 0x6E,
// 0x8B, 0x8E}, or a type-7 cell whose 0x55EBD0 sub-kind is 0.
void OrderSystem::book_lot_news(std::uint8_t type, const Cell& c, int gang) {
    bool keep = false;
    if (c.type == 3) {
        switch (c.biz_kind) {
            case 0x1F: case 0x43: case 0x44: case 0x4F: case 0x66:
            case 0x67: case 0x6E: case 0x8B: case 0x8E:
                keep = true;
                break;
            default:
                break;
        }
    } else if (c.type == 7 && world_.grid) {
        keep = world_.grid->charity_subkind(c.fine_col, c.fine_row) == 0;
    }
    if (!keep) return;
    NewsEvent ev;
    ev.type = type;
    ev.col = c.fine_col;
    ev.row = c.fine_row;
    ev.gang = static_cast<std::uint8_t>(gang);
    book_news_event(ev);
}

// (The single-shot collect_block_sweep was superseded by execute_collect —
// the 0x4CD730 phase machine walks the block cell by cell with Stop(160)
// pauses instead of draining the whole 3x3 at arrival.)

// Adjust protection (0x05, the lieutenant self-command 0x4C9820): instant.
// Stamps the per-gang block level byte over the order's area and re-stamps
// the racket demand (Protection x level / 2) on our racketed cells there.
// The area is the order's blob A, as retail walks it
// (04C/004C9820.txt: every city block, the ones set in the blob by
// 0x401CC1, block +121 + gang := the level). The recode ignored the blob and
// stamped the 3 x 3 blocks round dest / 5 with no test for an unset
// destination: the job card issues the order as retail does, destination
// unset and the picked blocks in the area, so 0xFFFF / 5 named block 13107,
// nothing was stamped and the order reported completed. An order that names
// one cell and no area has the 0x5B8DC0 one-block record of that cell
// (seed_area, at assign), and stamps that block.
// The demand (0x4C9820 L40-L64): the walk
// visits the block's cells at rows 1..3 x columns 0..3 only (block +20, three
// rows of four cell pointers, the row stride 20 bytes); a type 3 / 9 cell
// whose occupier (vt+0xA8) is a class-15 keeper and whose racket (vt+0xB0) is
// the order-giver's employer (+0x74) gets vt+0x138 := 50 * Protection
// (Economics +58) * level / 100, a SET (a lower level lowers it). The recode
// walked all 25 cells of ours, keeper or not, and only raised the demand. The
// occupier and racket ride the footprint master in the recode, so a cell is
// read through it (struck_business_master, as Bomb / Torch read theirs).
// The per-cell racket_level copy of the block byte (no retail counterpart:
// 0x4C9820 writes none) is still stamped on all of the block's cells of ours:
// the weekly re-accrual and the attitude drift read it.
void OrderSystem::apply_protection_level(Entity& e, const Order& o) {
    if (!world_.grid || e.gang < 0 || e.gang > 3) return;
    const int level = o.money >= 0 && o.money <= 4 ? o.money : 2;
    const int bw = static_cast<int>(world_.grid->width());
    const int bh = static_cast<int>(world_.grid->height());
    for (int by = 0; by < bh; ++by) {
        for (int bx = 0; bx < bw; ++bx) {
            if (!o.area.test(bx, by)) continue;
            auto* tiers = world_.grid->block_prot_levels_mutable(
                static_cast<std::uint32_t>(bx), static_cast<std::uint32_t>(by));
            if (tiers)
                (*tiers)[static_cast<std::size_t>(e.gang)] =
                    static_cast<std::uint8_t>(level);
            for (int sc = 0; sc < 5; ++sc)
                for (int sr = 0; sr < 5; ++sr) {
                    Cell* c = world_.grid->at_mutable(
                        static_cast<std::uint32_t>(bx * 5 + sc),
                        static_cast<std::uint32_t>(by * 5 + sr));
                    if (!c || c->racket_gang != e.gang) continue;
                    c->racket_level = static_cast<std::uint8_t>(level);
                }
            for (int row = 1; row <= 3; ++row)
                for (int col = 0; col <= 3; ++col) {
                    Cell* m = struck_business_master(
                        *world_.grid, static_cast<std::uint16_t>(bx * 5 + col),
                        static_cast<std::uint16_t>(by * 5 + row));
                    if (!m || m->racket_gang != e.gang) continue;
                    if (world_.store && cell_occupier(*m, *world_.store).cls != 15)
                        continue;
                    int protection = 20;
                    if (world_.econ && m->biz_kind < world_.econ->records.size())
                        protection = world_.econ->records[m->biz_kind].protection;
                    m->biz_prot_demand =
                        static_cast<std::uint32_t>(50 * protection * level / 100);
                }
        }
    }
}

// ---- crew and group squad orders -------
// byte_79D538[kind], the order's squad tier: the PickMember
// tier of the 0x48FF60 assembly and the 0x4DD1B0 override (tier 2 = no
// danger check).
int OrderSystem::order_tier(OrderKind k) {
    switch (static_cast<int>(k)) {
        case 0x07: case 0x11: case 0x12: case 0x13: case 0x16: case 0x1E:
            return 1;
        case 0x0E: case 0x14: case 0x15: case 0x17: case 0x18: case 0x19:
        case 0x1A: case 0x1B: case 0x1C: case 0x1F:
            return 2;
        default:
            return 0;
    }
}

// 0x4DE030 v24 = self[+0xB2] + Σ member[+0xB2] (the live members of the
// +0x114 list; @0x4DE0FA..0x4DE107).
int OrderSystem::squad_intimidation(const Entity& actor,
                                    const EntityStore& entities) {
    int v = actor.intimidation;
    const auto& all = entities.all();
    for (const std::uint32_t m1 : actor.squad)
        if (m1 > 0 && m1 <= all.size() && all[m1 - 1].alive)
            v += all[m1 - 1].intimidation;
    return v;
}

// 0x4C5F70 (gangster vt+0xD0): 1 iff every member is parked. A member with
// no order, or an order of kind 4, counts as gathered (psL31); any other
// order needs a Stop top goal with the wait byte +10 (psL37-39) — the
// recode's walking clone has a Walk on top, so it never qualifies. The
// Tail-over-Stop / Meeting / CC-defend ph7 rows have no recode member
// state; the kidnap-captive clause (psL81-132) is not modeled (the
// abduction record holds the captive).
bool OrderSystem::squad_gathered(const Entity& leader) const {
    for (const std::uint32_t m1 : leader.squad) {
        const Slot* ms = m1 > 0 ? slot_for(m1 - 1) : nullptr;
        if (!ms || !ms->q.has_current()) continue;
        if (ms->q.current()->kind != OrderKind::Stand) return false;
    }
    return true;
}

// 0x48FF60 member loop (@0x491305) + the 0x4D7B90 clone: each member joins
// the leader's +0x114 list, names him at +0xBC, and takes a copy of the
// leader's current order, which it runs goals-only (0x6F22D0, never the
// kind exec). A member already in a squad, the leader himself and dead or
// off-map persons are skipped (a short pool leaves the squad short —
// @0x4909F7, nothing aborts).
void OrderSystem::form_squad(std::size_t leader_index,
                             const std::vector<std::uint32_t>& members1,
                             EntityStore& entities) {
    auto& all = entities.all_mutable();
    if (leader_index >= all.size()) return;
    Slot* ls = slot_for(leader_index);
    if (!ls) return;
    const auto l1 = static_cast<std::uint32_t>(leader_index) + 1;
    for (const std::uint32_t m1 : members1) {
        if (m1 == 0 || m1 > all.size() || m1 == l1) continue;
        Entity& m = all[m1 - 1];
        Entity& L = all[leader_index];
        if (m.kind != EntityKind::Person || !m.on_map() || m.squad_leader1 != 0 ||
            !m.squad.empty() || !slot_for(m1 - 1))
            continue;
        if (std::find(L.squad.begin(), L.squad.end(), m1) != L.squad.end())
            continue;
        L.squad.push_back(m1);
        m.squad_leader1 = l1;
        m.head_index1 = l1;   // ROSTER-LINKS: @0x491362 writes +0xBC
    }
    all[leader_index].squad_released = false;
    ls->squad_gen = ls->q.generation();
    clone_to_squad(leader_index, entities);
}

// 0x4D7B90 (gangster vt+0xC8): every member gets a copy of the leader's
// current order (0x568CF0) re-rooted at its own position (0x565F00). The
// copy is auto-issued (no member report: the exec-begin Msg_OrderStarting
// rides the leader's exec only).
void OrderSystem::clone_to_squad(std::size_t leader_index,
                                 EntityStore& entities) {
    auto& all = entities.all_mutable();
    const Slot* ls = slot_for(leader_index);
    if (!ls || !ls->q.has_current() || leader_index >= all.size()) return;
    Order c = *ls->q.current();
    c.flags = static_cast<std::uint16_t>(c.flags | kOrderAutoIssued |
                                         kOrderNoDistract);
    c.set_phase(0);
    for (const std::uint32_t m1 : all[leader_index].squad) {
        if (m1 == 0 || m1 > all.size()) continue;
        // (the queue only; clear() would take him out of the squad.)
        if (Slot* ms = slot_for(m1 - 1)) {
            reset_slot(*ms);
            ms->q.assign(c);
        }
    }
}

// The 0x4DD1B0 danger check (T:0x40764E, 17 exec callers) at the goal cell
// (col,row). TRUE = proceed. known[g] = OR over the actor and his squad of
// 0x461600(g) (+0x84 bits 8-11); an occupant of type 28/29/31 of another
// real gang (not 15) is danger when known[his gang] (we are known to him),
// he is known to my gang and my stance byte toward his gang (gang+0x4BB)
// is above 1. byte_79D538[kind] == 2 or AGGRESSIVE bit1 clears it
// (psL100-102). The reveal rider (vt+0x94 + the 28/30 occupier mark,
// psL88-98) is the callers' reveal_arrival. Recode: the cell's occupants
// are the persons standing on it (no per-cell occupant index).
bool OrderSystem::squad_proceeds(const Entity& actor, const Order& o,
                                 std::uint16_t col, std::uint16_t row,
                                 const EntityStore& entities) const {
    if (order_tier(o.kind) == 2 || (o.flags & kOrderAggressive)) return true;
    const int g = actor.gang;
    if (g < 0 || g > 3 || !world_.gangs ||
        static_cast<std::size_t>(g) >= world_.gangs->size())
        return true;
    const auto& all = entities.all();
    std::array<bool, 4> known{};
    const auto fold = [&](const Entity& p) {
        for (int k = 0; k < 4; ++k)
            if (p.identity_known_to(k)) known[static_cast<std::size_t>(k)] = true;
    };
    fold(actor);
    for (const std::uint32_t m1 : actor.squad)
        if (m1 > 0 && m1 <= all.size()) fold(all[m1 - 1]);
    const GangDef& mine = (*world_.gangs)[static_cast<std::size_t>(g)];
    for (std::size_t pi = 0; pi < all.size(); ++pi) {
        const Entity& p = all[pi];
        if (p.kind != EntityKind::Person || !p.on_map()) continue;
        if (p.fine_col != col || p.fine_row != row) continue;
        // CLASS30-READERS: 0x4DD1B0 compares 1Dh / 1Ch / 1Fh (@0x4DD2A1-@0x4DD2A9); the
        // boss (class 30, the recode's raw_tag 31) is no danger on the cell.
        if (!field_class(person_class(p, static_cast<std::uint32_t>(pi) + 1,
                                      world_.gang_command)))
            continue;
        const int h = p.gang;
        if (h < 0 || h > 3 || h == g) continue;
        if (known[static_cast<std::size_t>(h)] && p.identity_known_to(g) &&
            mine.stance[static_cast<std::size_t>(h)] > 1)
            return false;
    }
    return true;
}

// A member's goals-only walk (the cloned Walk legs): path to (tc,tr),
// standing within `range`. No arrival reveal — the 0x4DD1B0 rider belongs
// to the exec callers, which members never run. True = within range.
bool OrderSystem::squad_walk(Slot& s, const Entity& me, int tc, int tr,
                             MovementSystem& movement, int range) {
    const int d = std::max(std::abs(tc - static_cast<int>(me.fine_col)),
                           std::abs(tr - static_cast<int>(me.fine_row)));
    // Where the walk can end: the cell itself, or the nearest walkable cell
    // of its radius 1..2 ring (a leader indoors is met at the door).
    int gc = tc, gr = tr;
    bool found = movement.walkable(gc, gr);
    for (int r = 1; r <= 2 && !found; ++r)
        for (int dy = -r; dy <= r && !found; ++dy)
            for (int dx = -r; dx <= r && !found; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (movement.walkable(tc + dx, tr + dy)) {
                    gc = tc + dx;
                    gr = tr + dy;
                    found = true;
                }
            }
    // That cell is as near as he gets. With the pavement two cells
    // out (a leader on a block-centre cell with all eight neighbours built)
    // the walk arrived and `range` 1 was never met: the arrived leg was
    // ordered again every tick and the squad never gathered. The recode's
    // reduction of retail's "members stand on the leader's cell" (s5): its
    // walkers do not enter built cells.
    const int reach = found ? std::max(range, std::max(std::abs(gc - tc), std::abs(gr - tr)))
                            : range;
    if (d <= reach) {
        if (s.leg_active) movement.cancel_goto(s.entity_index);
        s.leg_active = false;
        return true;
    }
    const int drift = std::max(std::abs(tc - static_cast<int>(s.chase_col)),
                               std::abs(tr - static_cast<int>(s.chase_row)));
    if (!s.leg_active || movement.goto_done(s.entity_index) || drift >= 2) {
        if (!found) return false;
        movement.ensure_agent(s.entity_index);
        if (movement.order_goto(s.entity_index, gc, gr)) {
            s.leg_active = true;
            s.chase_col = static_cast<std::uint16_t>(tc);
            s.chase_row = static_cast<std::uint16_t>(tr);
        }
    }
    return false;
}

// A squad member's tick (0x6F22D0 — goals only). Returns true when the
// member was handled (the kind switch is skipped).
//   * The leader fell, dropped me, or his order queue ran dry (0x4C5D70
//     completion marks every member +0xB8 |= 2): leave the squad; a cloned
//     order is dropped (the member is done for the week).
//   * A non-auto order on the member (the player re-tasked him): leave the
//     squad and run that order.
//   * Pre-release: walk the cloned leg to the leader; on arrival park on the
//     wait-forever Stop under order kind 4 (kind 4, goal type 1,
//     +10 = 1, phase 0, on the leader's cell).
//   * Released: stay with the leader (the cloned legs follow his route;
//     members ride his car, tactical §4 — the members within
//     reach of the car when he boards ride along (DrivingSystem::
//     board_passengers); the others walk to his order's destination).
bool OrderSystem::run_squad_member(Slot& s, Entity& e, MovementSystem& movement,
                                   EntityStore& entities) {
    auto& all = entities.all_mutable();
    const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    const std::uint32_t l1 = e.squad_leader1;
    Entity* L = l1 > 0 && l1 <= all.size() ? &all[l1 - 1] : nullptr;
    const Slot* ls = L ? slot_for(l1 - 1) : nullptr;
    const bool listed =
        L && std::find(L->squad.begin(), L->squad.end(), me1) != L->squad.end();
    const Order* o = s.q.current();
    const Order* lo = ls ? ls->q.current() : nullptr;
    const bool automatic = o && (o->flags & kOrderAutoIssued) != 0;
    // SQUAD-HEAD-FALL: a burning leader has not fallen yet - his order waits under goal 9
    // and his vt+0x30 at the run's end hands it and his men on (hand_over_team).
    if (!L || (!L->alive && !L->burning) || L->custody || !listed || !lo || !automatic) {
        if (listed)
            L->squad.erase(std::remove(L->squad.begin(), L->squad.end(), me1),
                           L->squad.end());
        e.squad_leader1 = 0;
        if (automatic) {
            movement.cancel_goto(s.entity_index);
            reset_slot(s);
        }
        return automatic;
    }
    // A reactive goal pushed on top (the auto Shoot host, 0x6F7360) runs
    // through the normal dispatch; the member stays in the squad and is not
    // parked meanwhile (0x4C5F70 sees a non-Stop top goal).
    if (o->kind != OrderKind::Stand && o->kind != lo->kind) return false;
    // Riding the leader's car (goal 10 — DrivingSystem boards and
    // drops him); nothing to run while aboard.
    if (e.aboard) return true;
    // His walk to the leader gave up (no route to where the leader
    // stands, who has not moved since): he leaves the squad and his copy of
    // the order goes. squad_walk ordered the same leg again on every tick,
    // and before the release the leader waited on a gathering that could
    // not happen. CHOICE: what pushes a member's parking Stop in retail is
    // open, so his failed walk is not read; this is the end the
    // chase and the Guard take (0x4CBD00 phase 1), without the report: a
    // member's copy files none.
    const auto walk_gave_up = [&](int tc, int tr) {
        const int drift = std::max(std::abs(tc - static_cast<int>(s.chase_col)),
                                   std::abs(tr - static_cast<int>(s.chase_row)));
        return s.leg_active && drift < 2 && movement.goto_done(s.entity_index) &&
               !movement.goto_arrived(s.entity_index);
    };
    const auto drop_out = [&] {
        L->squad.erase(std::remove(L->squad.begin(), L->squad.end(), me1), L->squad.end());
        e.squad_leader1 = 0;
        movement.cancel_goto(s.entity_index);
        reset_slot(s);
        return true;
    };
    if (!L->squad_released) {
        if (o->kind == OrderKind::Stand) return true;   // parked
        if (walk_gave_up(L->fine_col, L->fine_row)) return drop_out();
        if (squad_walk(s, e, L->fine_col, L->fine_row, movement, 1)) {
            Order park;
            park.kind = OrderKind::Stand;
            park.flags = kOrderAutoIssued | kOrderNoDistract;
            reset_slot(s);
            s.q.assign(park);
        }
        return true;
    }
    int tc = L->fine_col, tr = L->fine_row;
    if (!L->on_map()) {
        if (lo->dest_col != 0xFFFF) {
            tc = lo->dest_col;
            tr = lo->dest_row;
        }
    }
    if (walk_gave_up(tc, tr)) return drop_out();
    squad_walk(s, e, tc, tr, movement, 1);
    return true;
}

// The leader's side of the squad (gangster tick 0x4C3DD0 + the exec
// phase-0/1 gate). Prunes members that died, were arrested or left; on a
// new current order (the queue moved on) re-clones it to the squad
// (0x4D7B90) and re-gathers when it is a crew order; while the squad has
// not gathered the leader holds on the wait-forever Stop (`Stop(1,0)` +
// vt+0x80 in every multi-phase exec's ph0/ph1); 0x4C5F70 true releases it
// (0x4C3DD0 case 1: goal+8 := 1). Returns true while holding.
// Recode reduction: the gate runs until the first release of each order,
// not at every later ph1 arrival — the members ride along after the
// release instead of re-walking cloned legs, so they stay gathered.
bool OrderSystem::hold_for_squad(Slot& s, Entity& e, const Order& o,
                                 MovementSystem& movement,
                                 EntityStore& entities) {
    auto& all = entities.all_mutable();
    const auto me1 = static_cast<std::uint32_t>(s.entity_index) + 1;
    e.squad.erase(
        std::remove_if(e.squad.begin(), e.squad.end(),
                       [&](std::uint32_t m1) {
                           if (m1 == 0 || m1 > all.size()) return true;
                           Entity& m = all[m1 - 1];
                           // A member riding the leader's car stays.
                           if (m.squad_leader1 == me1 &&
                               (m.on_map() || (m.aboard && m.alive && !m.custody)))
                               return false;
                           if (m.squad_leader1 == me1) m.squad_leader1 = 0;
                           return true;
                       }),
        e.squad.end());
    if (e.squad.empty()) {
        e.squad_released = false;
        return false;
    }
    if (s.q.generation() != s.squad_gen) {
        s.squad_gen = s.q.generation();
        if (o.crew > 1) {
            e.squad_released = false;
            clone_to_squad(s.entity_index, entities);
        }
    }
    if (e.squad_released || o.crew <= 1) return false;
    if (squad_gathered(e)) {
        e.squad_released = true;
        return false;
    }
    if (s.leg_active) {
        movement.cancel_goto(s.entity_index);
        s.leg_active = false;
    }
    return true;
}

// ---- area bound-box orders -------------
// The block-mode kinds (0x5B8DC0 block-reduces the selection into a 40x32
// blob A: 5 AdjustProtection, 7 Collect, 0xC Explore, 0xE Patrol, 0x17
// Ambush, 0x26 EmployPolice) and the cell-mode kinds (0x12 Extort copies
// the raw 200x160 cell bitmap; 0xF Recruit / 0x13 Intimidate when no
// person is picked).
bool OrderSystem::area_block_kind(OrderKind k) {
    switch (k) {
        case OrderKind::AdjustProtection: case OrderKind::CollectProtection:
        case OrderKind::Explore: case OrderKind::Patrol: case OrderKind::Ambush:
        case OrderKind::EmployPolice:
            return true;
        default:
            return false;
    }
}
bool OrderSystem::area_cell_kind(const Order& o) {
    if (o.kind == OrderKind::ExtortBusiness) return true;
    return (o.kind == OrderKind::Recruit || o.kind == OrderKind::IntimidatePerson) &&
           o.target_index1 == 0 && o.target_id == 0;
}

// An order that arrives without a picked area (the AI planners and the
// single-cell job card name one destination) gets the 0x5B8DC0 record of
// that one point: its block in block mode, its cell in cell mode.
void OrderSystem::seed_area(Order& o) const {
    if (!o.area.empty() || o.dest_col == 0xFFFF || !world_.grid) return;
    const auto bw = static_cast<std::uint16_t>(world_.grid->width());
    const auto bh = static_cast<std::uint16_t>(world_.grid->height());
    if (area_block_kind(o.kind)) {
        o.area.resize(bw, bh);
        o.area.set(o.dest_col / 5, o.dest_row / 5);
    } else if (area_cell_kind(o)) {
        o.area.resize(static_cast<std::uint16_t>(bw * 5),
                      static_cast<std::uint16_t>(bh * 5));
        o.area.set(o.dest_col, o.dest_row);
    }
}

// 0x4D8EA0 (T:0x408576) — the per-kind area candidate test at fine cell
// (x,y). Every arm reads blob A and needs 0x609CF0 (a type 1..10 building
// with a usable door). The cell flag word (vt+0x88/0x8C) is the master's
// Cell::order_flags. AREA-DOOR-PROBE: the exec's search passes `probe` (its
// movement) and its rng; the door probe then runs in full in every arm.
bool OrderSystem::area_candidate(const Entity& e, Order& o, int x, int y,
                                 const MovementSystem* probe, IRng* rng) {
    if (!world_.grid || x < 0 || y < 0) return false;
    Cell* c = world_.grid->at_mutable(static_cast<std::uint32_t>(x),
                                      static_cast<std::uint32_t>(y));
    if (!c) return false;
    Cell* m = c;
    if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
        m = world_.grid->at_mutable(c->master_col, c->master_row);
    if (!m) return false;
    const int t = c->type;
    // 0x609CF0 (thunk 0x408C33, ecx = the point): a type 1..10 cell whose flag word
    // (vt+0x88) has neither 0x80 nor 0x400 set and whose works state (vt+0xC8 = 0x5268B0,
    // +0x38 & 7: a fire's damage 1..3, a build 4) is 0; a part forwards both to its master
    // (0x6B7660 / 0x6B7940). S41 (SHOP-VACATE): so an Extort on a burning shop ends at ph4
    // without the 0x4DD9C0 roll (C18d's phase-4 exits on bombed, vacant shops). The flag
    // 0x80 is the booked Shut Down (0x686610: flags & ~0x100 | 0xC0) or a raid (0x584940).
    // No code in the image sets 0x400 (no vt+0x8C write carries it, no raw +0x38
    // 0x2000 write); it arrives only in a cell pack's bytes 6..7 (0x5243B0) and every weekly
    // clears it, so the test reads the loaded word.
    const bool door = t >= 1 && t <= 10 && m->works_state == 0 &&
                      (m->order_flags & 0x480) == 0;
    // AREA-DOOR-PROBE (.4): the rest of 0x609CF0 in 0x4D8EA0's cases 7 / 0xF /
    // 0x12 / 0x13 (each calls 0x408C33 with ecx = the point, @0x4D8F49 / @0x4D90F3 /
    // @0x4D915A / @0x4D9203, after its type 3 / 9 test): a block-centre point passes only
    // as a type-2 office (so a type 3 / 9 centre always fails), then rand(0x13) % 4 picks
    // the start side and any side of the template's door table that opens onto a pavement
    // cell (type 0, attr bit 0, the quadrant table) passes: CivilianDirector::site_gate,
    // whose one draw runs only past the front gate, as retail's. Run after `door`, which
    // is 0x609CF0's front gate.
    const auto door_probe = [&]() {
        return !probe || !world_.civilians || world_.civilians->site_gate(x, y, *probe, rng);
    };
    const int g = e.gang;
    switch (o.kind) {
        case OrderKind::CollectProtection: {
            if (!o.area.test(x / 5, y / 5)) return false;
            if ((t != 3 && t != 9) || !door || !door_probe()) return false;
            if (m->racket_gang != g) return false;          // vt+0xB0
            if (world_.store &&
                cell_occupier(*m, *world_.store).cls != 15)  // vt+0xA8
                return false;
            return (m->order_flags & (1 | 8 | 2)) == 0;
        }
        case OrderKind::Explore:
            if (!o.area.test(x / 5, y / 5)) return false;
            if (t < 1 || t >= 12 || !door) return false;
            // 0x4D8EA0 case 0xC's 0x408C33 = 0x609CF0 in full (@0x4D9059, ecx =
            // the point, after the type 1..11 test and before the known / flag tests): a
            // block-centre point must be a type-2 office and is tested at its front
            // (+0x56 / +0x58); any other centre fails; the building's template must open
            // a door onto a pedestrian street cell (CivilianDirector::site_gate).
            // EXPLORE-DRAW: its rand(0x13) % 4 start side (0x408D96, the sim stream) is
            // drawn on `rng` past the front gate, as in the other four arms; the side only
            // orders the scan (any side passes), so the draw moves the stream, not the
            // answer.
            if (!door_probe()) return false;
            // The HQ door this scout has already stood at (the visited plane).
            if ((m->type == 2 || m->type == 4) && m->premises &&
                m->premises->owner_gang >= 0 &&
                ((explore_skip_ >> (m->premises->owner_gang & 3)) & 1u) != 0)
                return false;
            return !(g >= 0 && m->known_to(g)) && (m->order_flags & 2) == 0;
        case OrderKind::Recruit:
            return o.area.test(x, y) && (t == 3 || t == 9) && door && door_probe();
        case OrderKind::ExtortBusiness:
            if (!o.area.test(x, y) || (t != 3 && t != 9) || !door || !door_probe())
                return false;
            if (m->racket_gang == g) {   // ours already: |= 4, reject
                m->order_flags |= 4;
                return false;
            }
            return (m->order_flags & (4 | 2)) == 0;
        case OrderKind::IntimidatePerson:
            return o.area.test(x, y) && (t == 3 || t == 9) && door && door_probe() &&
                   (m->order_flags & (4 | 2 | 0x10)) == 0;
        default:
            return false;
    }
}

// 0x4D8950 (T:0x403143) — the nearest candidate: rings r = 1, 2, ... around
// the actor's cell in retail's probe order (the 4 axis cells, then the ring
// edges k = 1..r-1 in 8 mirrored probes, then the 4 corners); the own cell
// is never tested. When the ring has left the city on all four sides the
// actor's own position comes back (= no candidate; 0x609130 then reports
// "no different cell" and the exec ends, ph4).
bool OrderSystem::nearest_area_cell(const Entity& e, Order& o, std::uint16_t& oc,
                                    std::uint16_t& orow, const MovementSystem* probe,
                                    IRng* rng) {
    if (!world_.grid) return false;
    const int W = static_cast<int>(world_.grid->width()) * 5;
    const int H = static_cast<int>(world_.grid->height()) * 5;
    const int x = e.fine_col, y = e.fine_row;
    const auto hit = [&](int cx, int cy) {
        if (!area_candidate(e, o, cx, cy, probe, rng)) return false;
        oc = static_cast<std::uint16_t>(cx);
        orow = static_cast<std::uint16_t>(cy);
        return true;
    };
    for (int r = 1;; ++r) {
        if (x - r < 0 && x + r >= W && y + r >= H && y - r < 0) return false;
        if (hit(x, y + r) || hit(x, y - r) || hit(x + r, y) || hit(x - r, y))
            return true;
        for (int k = 1; k < r; ++k)
            if (hit(x + k, y + r) || hit(x + k, y - r) || hit(x - k, y + r) ||
                hit(x - k, y - r) || hit(x + r, y + k) || hit(x + r, y - k) ||
                hit(x - r, y + k) || hit(x - r, y - k))
                return true;
        if (hit(x + r, y + r) || hit(x + r, y - r) || hit(x - r, y + r) ||
            hit(x - r, y - r))
            return true;
    }
}

// 0x4D9280 (T:0x40617C) — a random point of a block area (Patrol 0x4CEF70
// psL46, Ambush 0x4D2840 psL49): rejection-sample a block (% blocksW / %
// blocksH) until its blob-A bit is set, then a cell (+ rnd % 5) until it is
// walkable. Retail has no retry cap (an unwalkable set hangs); the recode
// caps the block draw at 8192 tries and the cell draw at 64 (a sparse
// 40x32 set needs ~1280/n block draws) and retries next tick. False = no
// point.
bool OrderSystem::random_area_point(const Order& o, MovementSystem& movement,
                                    IRng& rng, int& oc, int& orow) {
    if (o.area.empty() || o.area.count() == 0) return false;
    for (int tries = 0; tries < 8192; ++tries) {
        const int bc = static_cast<int>(rng.next_u32() % o.area.w);
        const int br = static_cast<int>(rng.next_u32() % o.area.h);
        if (!o.area.test(bc, br)) continue;
        for (int k = 0; k < 64; ++k) {
            const int tc = bc * 5 + static_cast<int>(rng.next_u32() % 5u);
            const int tr = br * 5 + static_cast<int>(rng.next_u32() % 5u);
            if (!movement.walkable(tc, tr)) continue;
            oc = tc;
            orow = tr;
            return true;
        }
    }
    return false;
}

// Extort (0x12, exec 0x4D0B10): the cell-area machine.
//   flags bit0 (done) -> complete.
//   ph0 (squad gathered): dest := the nearest candidate
//     (0x4D8950 over 0x4D8EA0 kind 0x12); a different cell -> route, ph1;
//     none -> ph4 (0x1000) -> done.
//   ph1 at the stand: 0x609F40(gang) && the 0x4DD1B0 danger check -> ph2
//     (the enter-building goal vt+0x8C(dest, 11, 3)); danger -> the 4/5 bark
//     for the player's gang, dest cell flags |= 4 (types 1..10), ph0.
//   ph2 -> ph3 + 0x665A90.
//   ph3: the FIRST tick (word +8 == game+0x1938) sets blob B at the actor's
//     cell and rolls 0x4DD9C0 (bark 25..28 + OkWeak 52..55 / NotPaying
//     56..58); the word then counts down by the game speed (game+0x16D8)
//     and reloads at <= 0 -> ph0, the next building.
// game+0x1938 = game+0x16F8 + 32*0x12 = CrimeTime[0x12] (Crime.xtx row 18's
// order time — the capture's constant 166, which is why no
// writer of the offset itself turned up). Every 0x4DD9C0 fail arm sets the
// shop's flag word |= 4, and a success makes it ours (the candidate test
// then flags it), so the area runs dry and the order ends.
// Recode reductions: blob B (OTGT+0x34, a 200x160 bitmap with no located
// reader) is not kept; the roll runs from the stand beside the shop (the
// ph2 enter-building resolver and the ph1 bit8 commit arm 0x4DC130 are not
// modeled for Extort); a shop the walk cannot reach is flagged |= 4 and
// skipped (retail re-plans the route).
bool OrderSystem::execute_extort_area(Slot& s, Entity& e, Order& o,
                                      MovementSystem& movement,
                                      EntityStore& entities, IRng& rng) {
    if (o.flags & kOrderDone) return true;
    if (!world_.grid || e.gang < 0 || e.gang > 3) return true;
    seed_area(o);
    const auto flag_dest = [&](std::uint8_t bit) {
        Cell* c = world_.grid->at_mutable(o.dest_col, o.dest_row);
        if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
            c = world_.grid->at_mutable(c->master_col, c->master_row);
        if (c && c->type >= 1 && c->type <= 10) c->order_flags |= bit;
    };
    switch (o.phase()) {
        case 0: {
            std::uint16_t nc = 0, nr = 0;
            if (!nearest_area_cell(e, o, nc, nr, &movement, &rng)) {
                o.set_phase(4);
                return true;   // no candidate left: ph4, done
            }
            o.dest_col = nc;
            o.dest_row = nr;
            s.leg_active = false;
            o.set_phase(1);
            return false;
        }
        case 1: {
            if (!travel_leg(s, e, o.dest_col, o.dest_row, movement, entities))
                return false;
            if (!leg_reached(movement, s.entity_index, e, o.dest_col, o.dest_row, 2)) {
                // unreachable shop: skipped (reduction)
                flag_dest(4);
                o.set_phase(0);
                return false;
            }
            reveal_arrival(e, o.dest_col, o.dest_row);   // 0x4DD1B0 rider
            if (!squad_proceeds(e, o, o.dest_col, o.dest_row, entities)) {
                flag_dest(4);
                o.set_phase(0);
                return false;
            }
            // ph2 -> ph3: the first dwell tick rolls the shop.
            if (!execute_extort(s.entity_index, entities, o, rng)) {
                flag_dest(4);
                // The refused extortion reports at the shop (the
                // 0x4DD9C0 fail arms' Msg_OrderFailed; NotPaying is the
                // owner's line, voiced at the business).
                push_feedback(static_cast<std::uint32_t>(s.entity_index),
                              o.kind, kRefusalNone, o.dest_col, o.dest_row);
            }
            s.wait_ticks = static_cast<std::uint16_t>(
                crime_time(OrderKind::ExtortBusiness, 166));
            o.set_phase(3);
            return false;
        }
        case 3:
            if (waiting(s.wait_ticks)) return false;
            o.set_phase(0);   // the word reloads at <= 0: the next building
            return false;
        default:
            return true;
    }
}

// 0x5DBF30 — the flee goal pushed over the
// current order (the order's phase bits cleared, &= 0xFFFF83FF). The
// recode carries the goal as an auto-issued GoTo PREEMPTING the queue (the
// goal-stack contract: the interrupted order resumes after it) toward a
// point 11 cells straight away from the threat (0x4056BE away direction);
// tick_choreography ends it at 10 cells (960 px) or when the walk stops (a
// blocked step re-routes and zeroes the timer, L2364-2373). FLEE-SPEED (lane
// M1): the walk steps at retail's speed class 4 (4 px a person update, action
// 3, MovementSystem::kFleeStepPx / walk_action). Reduction: it walks legs to
// that point, not retail's straight 0x60A970 heading.
void OrderSystem::flee_dest(const Entity& e, const Entity& t, int& col, int& row) const {
    int sx = static_cast<int>(e.fine_col) - t.fine_col;
    int sy = static_cast<int>(e.fine_row) - t.fine_row;
    sx = sx > 0 ? 1 : (sx < 0 ? -1 : 0);
    sy = sy > 0 ? 1 : (sy < 0 ? -1 : 0);
    if (sx == 0 && sy == 0) sx = 1;
    const int maxc = world_.grid ? static_cast<int>(world_.grid->fine_width()) - 1 : 199;
    const int maxr = world_.grid ? static_cast<int>(world_.grid->fine_height()) - 1 : 159;
    col = std::clamp(static_cast<int>(e.fine_col) + 11 * sx, 0, maxc);
    row = std::clamp(static_cast<int>(e.fine_row) + 11 * sy, 0, maxr);
}

bool OrderSystem::start_flee(std::size_t victim, std::size_t threat,
                             EntityStore& entities, MovementSystem& movement) {
    auto& all = entities.all_mutable();
    if (victim >= all.size() || threat >= all.size() || victim == threat) return false;
    Entity& e = all[victim];
    const Entity& t = all[threat];
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    if (e.flee_from1 != 0) return false;   // running (0x20000) / already goal 5
    if (world_.grid) {                     // 0x6064C0: not inside a building
        const Cell* c = world_.grid->at(e.fine_col, e.fine_row);
        if (c && c->type >= 1 && c->type <= 11) return false;
    }
    Slot* sl = slot_for(victim);
    if (!sl) return false;
    if (Order* cur = sl->q.current_mutable()) cur->set_phase(0);
    int dc = 0, dr = 0;
    flee_dest(e, t, dc, dr);
    Order o;
    o.kind = OrderKind::GoTo;
    o.flags = kOrderAutoIssued | kOrderNoDistract;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    sl->q.preempt(o);
    sl->leg_active = false;
    // 0x5DBF30 @0x5DBF8D: 0x5631B0 empties the order's goal list (+0x54) before goal 5 is
    // pushed, so the walk in hand stops here; the flee's own walk is planned by the GoTo.
    movement.cancel_goto(victim);
    e.flee_from1 = static_cast<std::uint32_t>(threat) + 1;
    return true;
}

void OrderSystem::tick_choreography(EntityStore& entities, MovementSystem& movement,
                                    IRng& rng) {
    // The effect list ages every tick (+0x0C life, 32 ticks).
    std::size_t out = 0;
    for (ImpactPuff& p : impact_puffs_) {
        p.life = static_cast<std::int16_t>(p.life - tick_scale_);
        if (p.life > 0) impact_puffs_[out++] = p;
    }
    impact_puffs_.resize(out);
    std::vector<std::pair<std::size_t, std::size_t>> req;
    req.swap(flee_requests_);
    for (const auto& [v, t] : req) start_flee(v, t, entities, movement);
    // Person updates ride the heavy phase (every other base tick). CHOREO-PARITY:
    // the flee (0x5D2740 case 5) and burning (case 9) goals, the fall and goal 13's bouts are
    // person goals: 0x5D2740 runs from 0x5D26C0 (thunk 0x402A4F, the person vt+0x4C slot at
    // 0x77E744 / 0x77EE4C / 0x77F44C / 0x78040C), the hood's 0x6F22D0 from vt+0x4C too, and
    // 0x663EF0 walks vt+0x4C only while city+0x86F8 is set. So they step on the World's heavy
    // tick, the one the walkers and the order execs take (set_person_update), not on an
    // alternator of their own that ran on the other tick. choreo_heavy_ keeps the flag (the
    // GOCS v60 byte).
    choreo_heavy_ = person_update_;
    if (!choreo_heavy_) return;
    auto& all = entities.all_mutable();
    // SQUAD-HEAD-FALL: a burning man's death is his vt+0x30 (0x5D2740 case 9, @0x5D4D65 /
    // @0x5D4DA8 / @0x5D4DB4); 0x496FF0's gate takes the burning state 0x20000000, so a head
    // who burns out hands his order and team on here.
    // BURN-DEATH-KILL: the Die then books the death (Msg_Dead 0x496FF0 L614 /
    // the fall's end, the 0x43AB60 record), with no killer to credit.
    std::vector<std::size_t> burnt;
    tick_burning(all, world_.grid, tick_scale_, &burnt);
    for (const std::size_t b : burnt) {
        hand_over_team(b, entities, nullptr);
        book_die(b);
    }
    // . BURN-DEATH-KILL: a fall's end (0x5D2740 case 4) books the death: Msg_Dead
    // (L1712-L1713) and the record 0x43AB60(this, 2) (L1715-L1716), but on the animSet-12
    // arm Msg_Dead alone (L892-L915).
    std::vector<std::size_t> fell;
    tick_falling(all, tick_scale_, &fell);
    for (const std::size_t f : fell) book_die(f, all[f].anim_set != 12);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.flee_from1 == 0) continue;
        Slot* sl = slot_for(i);
        const Order* cur = sl ? sl->q.current() : nullptr;
        const bool on_goal = cur && cur->kind == OrderKind::GoTo &&
                             (cur->flags & kOrderAutoIssued) != 0;
        bool done = !e.alive || !on_goal || e.flee_from1 > all.size();
        if (!done) done = flee_far_enough(e, all[e.flee_from1 - 1]);
        if (!done) continue;
        if (on_goal && sl) {   // pop the goal (sub_4030D5) -> vt+0x80
            movement.cancel_goto(i);
            // CANCEL-GOTO-REVIEW: 0x563150 pops the flee goal off the stack
            // 0x5DBF30 emptied under it, and the step is the goal's own (0x5D2740 case 5),
            // so nothing finishes it: he stands where the flee ended.
            movement.halt_walk(e, i, rng);
            sl->leg_active = false;
            sl->q.complete_current();
        }
        e.flee_from1 = 0;
    }
}

// Order_HandBackTarget 0x495770 (049/00495770.txt L41-63),
// ecx = the person's crew head (+0xC0), a3 = the person. Kinds 7 / 18:
// head +0x180 += person +0x134, person +0x134 := 0, then gang(head)+0x838
// += head +0x134 (read AFTER the move: the head's own carried till, 0 when
// the head ran the order himself); kind 21 the same into +0x83C. The rest
// of 0x495770 (the +0x258 book's target-word update) has no recode state.
void OrderSystem::order_target_handback(std::size_t person, OrderKind kind) {
    if (kind != OrderKind::CollectProtection &&
        kind != OrderKind::ExtortBusiness && kind != OrderKind::Raid)
        return;
    if (!world_.store) return;
    auto& all = world_.store->all_mutable();
    if (person >= all.size()) return;
    const std::uint32_t h1 =
        crew_head_of(all, static_cast<std::uint32_t>(person) + 1);
    if (h1 == 0) return;   // the +0xC0 == 0 gate
    Entity& p = all[person];
    Entity& head = all[h1 - 1];
    head.team_box += p.till;
    p.till = 0;
    if (!world_.gangs || head.gang < 0 ||
        static_cast<std::size_t>(head.gang) >= world_.gangs->size())
        return;
    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(head.gang)];
    if (kind == OrderKind::Raid) gd.week_raid_take += head.till;
    else gd.week_protection_take += head.till;
}

void OrderSystem::tick(MovementSystem& movement, EntityStore& entities, IRng& rng,
                       int tick_scale) {
    tick_scale_ = tick_scale > 0 ? tick_scale : 1;
    post_men_built_ = false;   // The post squads' men, rebuilt on first use
    step_fight_emitters();   // The city+0x184 stepper slot
    tick_choreography(entities, movement, rng);
    if (choreo_heavy_) tick_bouts(movement, rng);   // Person updates
    // The cell order-flag words clear once per week. FLAG-100:
    // retail's clear is 0x663A00 (rollover L760), `flags & 0x1C0` on every type 1..10
    // cell: 0x40 / 0x80 / 0x100 survive (the recode runs it at the order system's first
    // tick of the new week, as before).
    if (world_.week && world_.grid && *world_.week != flags_week_) {
        for (Cell& c : world_.grid->cells_mutable())
            c.order_flags = static_cast<std::uint16_t>(c.order_flags & 0x1C0);
        flags_week_ = *world_.week;
    }
    // rider: self-drain the feedback surface each tick (headless
    // hosts never called clear_feedback, so the 256-entry cap filled and
    // silently swallowed every later Msg_OrderFailed — the report watch
    // below scans only this tick's window anyway; frame order keeps the
    // vector readable by the UI until the next sim tick).
    feedback_.clear();
    auto& all = entities.all_mutable();
    // Escort-link consistency (city+0x2A8 list upkeep). Two regimes
    // An IN-FLIGHT grab (held=false) rides the captor's live
    // Kidnap order — cancel/arrest/death releases the captive; REGISTERED
    // custody (held=true, the retail gang+0x17C prisoner record — the
    // order is complete) persists until the weekly prisoner-choice layer
    // resolves it, and only a dead/off-map captor or a dead captive frees
    // the prisoner early (the escort anchor is gone).
    for (std::size_t a = 0; a < abductions_.size();) {
        const Abduction& ab = abductions_[a];
        // A closed record has freed its captive already and stays for
        // the Prisoners card until the rollover drops it.
        if (ab.status != 0) {
            ++a;
            continue;
        }
        const bool captor_ok = ab.captor_index1 > 0 &&
                               ab.captor_index1 - 1 < all.size() &&
                               all[ab.captor_index1 - 1].on_map();
        const bool captive_ok = ab.captive_index1 > 0 &&
                                ab.captive_index1 - 1 < all.size() &&
                                all[ab.captive_index1 - 1].alive;
        bool live = captor_ok && captive_ok;
        if (live && !ab.held) {
            // The grab rides the captor's Kidnap ORDER, wherever it
            // stands in his queue. A reactive Shoot is a host order pushed
            // over the current one (retail: a goal on top of the same order,
            // 0x6F7360; the victim's +0xA4 still names the captor), so the
            // Kidnap of a captor under fire sits one place down. Testing the
            // current order alone freed his captive on the next tick.
            const Slot* cs = slot_for(ab.captor_index1 - 1);
            live = false;
            if (cs && cs->q.has_current()) {
                live = cs->q.current()->kind == OrderKind::Kidnap;
                for (const Order& p : cs->q.pending())
                    if (p.kind == OrderKind::Kidnap &&
                        (p.target_index1 == ab.captive_index1 ||
                         p.target_index1 == 0))   // 0: addressed by id
                        live = true;
            }
        }
        if (live) {
            ++a;
            continue;
        }
        if (ab.captive_index1 > 0 && ab.captive_index1 <= all.size()) {
            Entity& v = all[ab.captive_index1 - 1];
            v.arrested = false;
            v.escort_officer = 0;
            movement.set_controlled(ab.captive_index1 - 1, false);
        }
        abductions_.erase(abductions_.begin() +
                          static_cast<std::ptrdiff_t>(a));
    }
    // The arrest-escort link upkeep (the abduction upkeep's mirror).
    // A cuffed suspect (arrested, not yet banked) rides his officer's live
    // ArrestEscort order; once that officer is dead or off the map, or no
    // longer runs an ArrestEscort on HIM (his queue cleared — e.g. a blast
    // ToughReaction's orders clear, or the dead-slot path), the captive is
    // released instead of staying frozen and arrested for ever (the
    // prisoner pass only scans custody). Kidnap captives ride the abduction
    // list above and are skipped here.
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& p = all[i];
        if (!p.arrested || p.custody || p.escort_officer == 0) continue;
        const auto me1 = static_cast<std::uint32_t>(i) + 1;
        bool kidnapped = false;
        for (const Abduction& ab : abductions_)
            if (ab.captive_index1 == me1) kidnapped = true;
        if (kidnapped) continue;
        const std::uint32_t off1 = p.escort_officer;
        bool live = off1 <= all.size() && all[off1 - 1].on_map();
        if (live) {
            const Slot* os = slot_for(off1 - 1);
            const Order* oo = os && os->q.has_current() ? os->q.current() : nullptr;
            live = oo && oo->kind == OrderKind::ArrestEscort &&
                   ((os->phase == 1 && oo->target_index1 == me1) ||
                    // RAID-CREW-HOLD: a crew man the detail's submit held
                    // (hold_detail_crew) rides the escort of his head from the submit on,
                    // while he is still on the head's +0x114 list (the deliveries' walk).
                    ((oo->flags & kOrderFbiDetail) != 0 && oo->target_index1 != me1 &&
                     oo->target_index1 != 0 && oo->target_index1 <= all.size() &&
                     detail_crew_head(all[oo->target_index1 - 1]) &&
                     std::find(all[oo->target_index1 - 1].squad.begin(),
                               all[oo->target_index1 - 1].squad.end(),
                               me1) != all[oo->target_index1 - 1].squad.end()));
        }
        if (live) continue;
        p.arrested = false;
        p.escort_officer = 0;
        movement.set_controlled(i, false);
    }
    for (std::size_t slot_i = 0; slot_i < slots_.size(); ++slot_i) {
        Slot& s = slots_[slot_i];
        // Order-report watch, out-of-tick half: an assign that
        // made an idle member's order CURRENT (plan release / player issue
        // between ticks) is the retail Msg_OrderStarting moment ("I'm about
        // to start the %s order." — 0x481670's exec-begin site).
        if (slot_i < gen_shadow_.size() &&
            s.q.generation() != gen_shadow_[slot_i]) {
            // obs-1a: only a LIVING sender reports (dead slots clear below).
            if (s.entity_index < all.size() && all[s.entity_index].alive &&
                s.q.has_current() &&
                telegram_order_reportable(*s.q.current()))
                telegram_event(TelegramKind::OrderStarting,
                               s.entity_index + 1,
                               static_cast<std::uint8_t>(s.q.current()->kind));
            gen_shadow_[slot_i] = s.q.generation();
        }
        Order* o = s.q.current_mutable();
        if (!o) continue;
        if (s.entity_index >= all.size()) { s.q.clear(); continue; }
        Entity& e = all[s.entity_index];
        // SQUAD-HEAD-FALL: a burning man (life state 4) executes nothing, but his order
        // stays: 0x5DC080 pushes goal 9 over his +0x54 order (and makes one when he has
        // none, L38-L48), and the vt+0x30 at the run's end (0x496FF0 / 0x4C7700, whose gate
        // takes the state 0x20000000) still copies it to his heir (0x4C8450). The order
        // goes with the corpse once tick_burning has dropped him.
        if (e.burning) continue;
        // Life-state gate (Person_Update: dead/dying actors execute
        // nothing; the goal stack is released with the corpse). Relevant
        // since reactive combat: shooters can now die mid-order.
        if (!e.alive) {
            // 0x4C7DE0 for a dead reporter (+0x24 & 0x38000000)
            // reports the current order with code 4 ("I lost some hood")
            // and then every queued order but ReturnToBase (kind 16, the
            // L120 loop) with the same v2 = 4.
            if (telegram_order_reportable(*o))
                log_order_result(s.entity_index, e, o->kind, o->dest_col,
                                 o->dest_row, kResultReporterDead, {},
                                 o->target_index1);
            for (const Order& p : s.q.pending())
                if (p.kind != OrderKind::ReturnToBase &&
                    telegram_order_reportable(p))
                    log_order_result(s.entity_index, e, p.kind, p.dest_col,
                                     p.dest_row, kResultReporterDead, {},
                                     p.target_index1);
            s.q.clear();
            s.leg_active = false;
            s.phase = 0;   // The arrest stage dies with the officer
            e.squad.clear();   // The members leave at their tick
            e.squad_released = false;
            if (slot_i < gen_shadow_.size())
                gen_shadow_[slot_i] = s.q.generation();
            continue;
        }
        // S32 (.1): the person-update cadence. Every order exec runs inside a
        // person's Update, vt+0x4C: Person_Tick 0x4C3DD0 for class 28 (vtable 0x77EF60
        // +0x4C = 0x405FB5) and through 0x496DF0 for class 31 (0x77E848 +0x4C = 0x401A5A,
        // the head's own exec, then his members' vt+0x4C); tag 26 0x4BF5D0 (0x77EC80 +0x4C
        // = 0x407C25), tag 27 0x75E0E0 (0x782568 +0x4C = 0x404660) and the hood's goal
        // runner 0x6F22D0 (0x781878 +0x4C = 0x4066C7) sit in the same slot. 0x663EF0 walks
        // the vt+0x4C lists only while city+0x86F8 is set and clears it; a tick with it
        // clear only sets it (L322-L830). So the execs, their timers (the order +8 words,
        // less the speed byte per call: waiting / cooling here), the squad members' goal
        // runs and the leader's hold step once per person update, every other tick. Person_Tick
        // runs the goal runner 0x6F22D0 in the same call (L163, L952), so the exec steps on the
        // tick the World's movement does (person_update_, the World's heavy flag; not the
        // choreography's alternator, which sits on the other tick). The dead reporter's report
        // above stays on every tick (the recode's list upkeep).
        if (!person_update_) continue;
        // Goal 13 sits on top of the order, which waits under it.
        if (bout_holds_orders(s.entity_index)) continue;
        // A squad member runs goals only (0x6F22D0); a leader
        // whose squad has not gathered holds on the wait-forever Stop.
        if (e.squad_leader1 != 0 && run_squad_member(s, e, movement, entities))
            continue;
        if (!e.squad.empty() && hold_for_squad(s, e, *o, movement, entities))
            continue;
        // A chase whose leg gave up last tick (chase_target): the approach-fail
        // completion, Msg_OrderFailed and done. Tail ends without the message:
        // its executor 0x4D4460 has no approach test and no failed arm, it sets
        // the done bit when its Tail goal has popped. What pops that goal on a
        // route no walk completes is not settled; ending the
        // order with the leg is the recode's choice.
        if (s.chase_gave_up) {
            s.chase_gave_up = false;
            if (s.chase_gave_up_gen == s.q.generation()) {
                if (o->kind != OrderKind::TailPerson)
                    push_feedback(s.entity_index, o->kind, kRefusalNone);
                movement.cancel_goto(s.entity_index);
                s.leg_active = false;
                s.q.complete_current();
                continue;
            }
        }
        // Dispatch snapshot for the in-tick half of the report watch: the
        // current order's kind + report eligibility + the feedback mark.
        const OrderKind kind_before = o->kind;
        const std::uint16_t dc_before = o->dest_col, dr_before = o->dest_row;
        const std::uint32_t target_before = o->target_index1;
        const std::int32_t money_before = o->money;
        const bool reportable_before = telegram_order_reportable(*o);
        const std::size_t fb_mark = feedback_.size();
        // The queue as the executor finds it (see the watch below).
        const std::uint32_t gen_dispatch = s.q.generation();
        const std::size_t pend_dispatch = s.q.pending_count();

        switch (o->kind) {
            case OrderKind::AdjustProtection:
                // Kind 5 executes instantly at the lieutenant (spec §5).
                seed_area(*o);   // The one-block record, if not yet set
                apply_protection_level(e, *o);
                s.q.complete_current();
                break;
            case OrderKind::GoTo:
            case OrderKind::ReturnToBase:
            case OrderKind::BuyPremises:
            case OrderKind::RunBusiness:
            case OrderKind::WorkAtBusiness:
            case OrderKind::DeliverMoney:
            case OrderKind::SetUpBusiness: {
                // (VACANT-B 1): the Buy exec's 500-tick stand on a vacant site
                // (0x4CC470 phase 3, below). The exec runs on an empty goal stack, so the
                // done-bit arm (0x4C5D70, the next order) waits for the Stop to pop.
                if (o->kind == OrderKind::BuyPremises && o->phase() == 4) {
                    // AI-BUY-SETTLE / HUMAN-BUY-SETTLE: a posted buyer (the done bit, see the
                    // arrival) stands until the rollover's report settles his order (0x4CC470
                    // @0x4CC8A4: 0x565C30(1, 0) and vt+0x80, the done path never taken).
                    if ((o->flags & kOrderDone) != 0) break;
                    if (waiting(s.wait_ticks)) break;
                    // AI-BUY-SETTLE / HUMAN-BUY-SETTLE: the vacant site's Stop ends and the
                    // done path 0x4C5D70 runs; its record waits on the lieutenant's +0x258
                    // book (0x4C5D70 L73-L76 -> 0x495770) for the rollover's walk (0x49B700
                    // case 6, @0x49B8B5). The exec and the walk are the same for every gang.
                    {
                        const std::uint32_t self1 = static_cast<std::uint32_t>(s.entity_index) + 1;
                        BuyBookEntry b;
                        b.settler_index1 = crew_head_of(entities.all(), self1);
                        if (b.settler_index1 == 0) b.settler_index1 = self1;
                        b.buyer_index1 = self1;
                        b.order = *o;
                        buy_book_.push_back(b);
                    }
                    s.q.complete_current();
                    break;
                }
                std::uint16_t dc = o->dest_col, dr = o->dest_row;
                if (o->kind == OrderKind::ReturnToBase) {
                    dc = s.anchor_col;
                    dr = s.anchor_row;
                    // WATCH-SCATTER: the ReturnToBase execs of classes 26 / 27 / 28
                    // (0x4BF5D0 L457, 0x75E0E0 L526, 0x4CED60 L74) scatter the order's target
                    // +0x14 by 0x60B040(25) at phase 0 when the man's +0x84 holds 0x800000
                    // (a watched AI rival, Entity::watch_scatter), then walk to it; phase 1
                    // keeps the scattered cell. Others walk home as before.
                    if (o->phase() == 1) {
                        dc = o->dest_col;
                        dr = o->dest_row;
                    } else if (o->phase() == 0 && e.watch_scatter && e.raw_tag >= 26 &&
                               e.raw_tag <= 28 && dc != 0xFFFF) {
                        int sc = dc, sr = dr;
                        if (watch_scatter_point(world_.grid, world_.civilians, movement, rng, sc,
                                                sr)) {
                            dc = static_cast<std::uint16_t>(sc);
                            dr = static_cast<std::uint16_t>(sr);
                            o->dest_col = dc;
                            o->dest_row = dr;
                            o->dest_sub_x = 48;
                            o->dest_sub_y = 48;
                            o->set_phase(1);
                        }
                    }
                    // Return-to-base 0x4E0AB0 calls SetWeapon(0)
                    // on the person the gun goes home.
                    e.weapon = 0;
                }
                // (wave-15, Buy) extended by the wave-16 partial-effect
                // probe to the WHOLE family: every kind here either claims
                // an effect at the destination (Extort/Buy/Run/Deliver/
                // SetUp) or IS the walk (GoTo/Return/Work) — a leg that
                // ends short of the destination must report the retail
                // exec's route/door-fail Msg_OrderFailed arm (0x40818E
                // wires in 0x4CB870 GoTo / 0x4CC470 Buy / 0x4CC070 Run /
                // 0x4CE040 Donate / 0x4CCEF0 SetUp; retail Return/Work
                // carry no fail arm because their execs RE-PLAN forever —
                // the recode completes instead of wedging, so the honest
                // wire is the failure line, never a false "completed").
                const auto fail_unsettled = [&](const char* why) {
                    sim_log("orders: g%d '%s' FAILED short of (%u,%u) - %s",
                            e.gang, order_name(o->kind), dc, dr, why);
                    push_feedback(static_cast<std::uint32_t>(s.entity_index),
                                  o->kind, kRefusalNone);
                };
                if (dc == 0xFFFF) {              // spec: no dest -> complete now
                    s.q.complete_current();
                    s.leg_active = false;
                    break;
                }
                // DOOR-ANCHOR-B: the GoTo exec 0x4CB870 (phase 0, L176-L192 /
                // L208-L215, @0x4CBA2B-@0x4CBA7F) converts a destination inside a building
                // (0x6064C0) IN PLACE with 0x607530 (CivilianDirector::gang_door, gang =
                // +0x84 & 0x1F), then 0x4C5810 decides the car against that point and pushes
                // the walk to it (0x568870 -> 0x564060, which finds no building there), then
                // restores +0x14. The point is kept on the order (Order::door_col, GOCS v83)
                // so the car's fetch and the walk after the ride keep it. No door found: the
                // walk keeps 0x564060's own door arm (walk_to_door below).
                bool door_pt = false;
                if (o->kind == OrderKind::GoTo) {
                    const bool riding_now =
                        world_.driving && world_.driving->riding(s.entity_index);
                    if (o->door_col == 0xFFFF && !s.leg_active && !riding_now && world_.grid &&
                        world_.civilians) {
                        const Cell* bc = world_.grid->at(dc, dr);
                        if (bc && bc->type >= 1 && bc->type <= 11) {
                            CivilianDirector::DoorPoint d;
                            const int gang = (e.gang >= 0 && e.gang < 4) ? e.gang : 15;
                            if (world_.civilians->gang_door(dc, dr, gang, movement, rng, d)) {
                                o->door_col = static_cast<std::uint16_t>(d.col);
                                o->door_row = static_cast<std::uint16_t>(d.row);
                                o->door_sx = static_cast<std::int8_t>(d.sub_x);
                                o->door_sy = static_cast<std::int8_t>(d.sub_y);
                            } else {
                                o->door_col = 0xFFFE;
                            }
                        }
                    }
                    door_pt = o->door_col < 0xFFFE;
                }
                // Business destinations are built cells: walk to the nearest
                // pavement anchor around them instead.
                std::uint16_t wc = dc, wr = dr;
                if (door_pt) {
                    wc = o->door_col;
                    wr = o->door_row;
                } else if (!movement.walkable(dc, dr)) {
                    bool found = false;
                    for (int radius = 1; radius <= 2 && !found; ++radius) {
                        for (int dy = -radius; dy <= radius && !found; ++dy) {
                            for (int dx = -radius; dx <= radius && !found; ++dx) {
                                const int m = std::max(dx < 0 ? -dx : dx,
                                                       dy < 0 ? -dy : dy);
                                if (m != radius) continue;
                                if (movement.walkable(dc + dx, dr + dy)) {
                                    wc = static_cast<std::uint16_t>(dc + dx);
                                    wr = static_cast<std::uint16_t>(dr + dy);
                                    found = true;
                                }
                            }
                        }
                    }
                    if (!found) {
                        fail_unsettled("no pavement anchor");
                        s.q.complete_current();  // unreachable premises
                        break;
                    }
                }
                // Travel-mode decision (ai_Person_BeginTravel 0x4BFE00):
                // with a gang car reachable and the destination far, the
                // person drives — the driving system walks them to the car,
                // hides them aboard, drives, parks, and lets them out near
                // the destination; the walk leg below resumes from there.
                if (!s.leg_active && world_.driving) {
                    if (world_.driving->riding(s.entity_index) &&
                        !world_.driving->cancel_stale_fetch(
                            s.entity_index, wc, wr, entities, movement))
                        break;   // committed ride / this order's own fetch
                    if (world_.driving->maybe_start_journey(
                            entities, s.entity_index, wc, wr, movement))
                        break;
                }
                if (!s.leg_active) {
                    // Indoor units step out via the pavement ring first (the
                    // civilian director's exit model), then walk. S39 (C18.2): a
                    // building whose door the scan finds is left by that door
                    // (0x564060 -> 0x6071E0; the walk's plan sets him down there,
                    // MovementSystem::door_start).
                    if (!movement.walkable(e.fine_col, e.fine_row) &&
                        !movement.door_start(e.fine_col, e.fine_row)) {
                        bool out = false;
                        for (int radius = 1; radius <= 2 && !out; ++radius) {
                            for (int dy = -radius; dy <= radius && !out; ++dy) {
                                for (int dx = -radius; dx <= radius && !out; ++dx) {
                                    const int mm = std::max(dx < 0 ? -dx : dx,
                                                            dy < 0 ? -dy : dy);
                                    if (mm != radius) continue;
                                    if (!movement.walkable(e.fine_col + dx,
                                                           e.fine_row + dy))
                                        continue;
                                    e.fine_col = static_cast<std::uint16_t>(
                                        e.fine_col + dx);
                                    e.fine_row = static_cast<std::uint16_t>(
                                        e.fine_row + dy);
                                    e.sub_x = 48;
                                    e.sub_y = 48;
                                    out = true;
                                }
                            }
                        }
                        if (!out) {
                            fail_unsettled("sealed start building");
                            s.q.complete_current();   // sealed building
                            break;
                        }
                    }
                    movement.ensure_agent(s.entity_index);
                    // S39: the GoTo family's walk (0x4CB870 -> 0x568870 -> 0x407068 =
                    // 0x564060) ends at a built destination's door point when the scan
                    // finds it (walk_to_door); the car's decision above keeps the ring
                    // anchor (CHOICE).
                    int gc = wc, gr = wr;
                    // DOOR-ANCHOR-B: a converted GoTo walks to its 0x607530 point (REDUCTION:
                    // the cell, not its sub bytes).
                    if (!door_pt) walk_to_door(movement, dc, dr, gc, gr);
                    if (!movement.order_goto(s.entity_index, gc, gr)) {
                        fail_unsettled("no route");
                        s.q.complete_current();
                        break;
                    }
                    s.leg_active = true;
                } else if (movement.goto_done(s.entity_index)) {
                    const bool arrived = movement.goto_arrived(s.entity_index);
                    s.leg_active = false;
                    bool stand = false;   // The Buy's 500-tick stand
                    if (!arrived) fail_unsettled("walk gave up");
                    // VACANT-B (2): 0x4CC470 phase 1 (L71-L134) runs 0x4046A6 = 0x609F40 on the
                    // order's position (ecx = order +0x14, a2 = the gang +0x84 & 0x1F,
                    // @0x4CC574-@0x4CC587) when the walk is spent (the exec runs on an empty
                    // goal stack), before 0x40764E = 0x4DD1B0: a site it refuses ends the order
                    // (the local gang's 4 + rand() % 2 bark, Msg_OrderFailed 0x40818E for flags
                    // & 0xA0, the done bit) with no arrival work. REDUCTION: the recode's
                    // arrival stands for the phase-1 tick (its walk-gave-up arm stays its own).
                    if (arrived && o->kind == OrderKind::BuyPremises && world_.civilians &&
                        !world_.civilians->buy_site_gate(o->dest_col, o->dest_row,
                                                         (e.gang >= 0 && e.gang < 4) ? e.gang
                                                                                     : 15,
                                                         movement, rng)) {
                        fail_unsettled("0x609F40 refused the site");
                    } else if (arrived) {
                        // W1 (0x4DD1B0): completing the movement leg
                        // into the order's destination cell reveals it to
                        // the walker's gang — the workhorse writer (goto /
                        // visit / business-call arrivals).
                        reveal_arrival(e, dc, dr);
                        switch (o->kind) {
                            case OrderKind::BuyPremises: {
                                // (VACANT-B 1): 0x4CC470 phase 3 (L161-L185): on a
                                // site no gang holds (vt+0x58(0..3)), a vacant cell
                                // (vt+0xDC) plants 0x40124E = 0x565C30(0, 500), a timed
                                // Stop on the man, where an occupied one sets his +0x150
                                // bit 0 (the posted runner); then phase 4 and the done bit.
                                // The recode's settle runs here (its arrival reduction),
                                // so the site is read before it: a vacant non-Lot
                                // (ClosedShell) or a Lot (every Lot is vacant, 0x5274F0).
                                const BuyTarget pre =
                                    world_.grid ? buy_target_class(*world_.grid, o->dest_col,
                                                                   o->dest_row)
                                                : BuyTarget::No;
                                // AI-BUY-SETTLE (V4.1, C24.1) / HUMAN-BUY-SETTLE
                                // (C24.4: g0's 0x48E140 runs the same walk): no Buy is settled
                                // here, the human's included. The exec 0x4CC470 never calls the
                                // settle: at phase 3 it sets phase 4 (@0x4CC7F7) and the done
                                // bit, a vacant site takes the Stop(0, 500) and any other site
                                // posts the man (+0x150 |= 1, @0x4CC7D2), whose done branch
                                // then stands on 0x565C30(1, 0) and vt+0x80 with the order
                                // alive (@0x4CC8A4). The settle 0x4CC8F0 runs at the rollover
                                // (settle_week_buys). The posted mark is the order's done bit
                                // (REDUCTION: retail keeps it on the man). A site a gang
                                // holds (No) fails here (the exec's rival arm, settle_buy's).
                                if (pre != BuyTarget::No) {
                                    o->set_phase(4);
                                    if (pre == BuyTarget::ClosedShell || pre == BuyTarget::Lot)
                                        s.wait_ticks = 500;
                                    else
                                        o->flags = static_cast<std::uint16_t>(o->flags |
                                                                              kOrderDone);
                                    stand = true;
                                    break;
                                }
                                settle_buy(s.entity_index, entities, *o);
                                break;
                            }
                            case OrderKind::RunBusiness:
                                settle_run(s.entity_index, entities, *o);
                                break;
                            case OrderKind::DeliverMoney:
                                settle_deliver(e, entities, *o);
                                break;
                            case OrderKind::SetUpBusiness:
                                settle_setup(s.entity_index, entities, *o);
                                break;
                            default:
                                break;   // GoTo/ReturnToBase/Work: walk only
                        }
                    }
                    if (!stand) s.q.complete_current();   // arrived or gave up
                }
                break;
            }
            case OrderKind::ExtortBusiness:
                // The 0x4D0B10 cell-area machine (was a GoTo-
                // family walk + one 0x4DD9C0 roll at arrival).
                if (execute_extort_area(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Patrol: {
                // A backup squad's man walks his head's leg (0x576F50's
                // member +0x88). With the head gone he keeps
                // walking the whole-city area below.
                if (o->money != 0 && o->target_index1 == 0) {
                    movement.ensure_agent(s.entity_index);
                    break;   // a backup squad's head: pump_police_backup owns his legs
                }
                if (o->target_index1 != 0) {
                    const std::size_t head = o->target_index1 - 1;
                    const auto& roster = entities.all();
                    if (head < roster.size() && roster[head].alive && !roster[head].custody) {
                        movement.ensure_agent(s.entity_index);
                        const auto hp = movement.walk_probe(head);
                        if (hp.has_agent && hp.directed && !hp.done) {
                            const auto mp = movement.walk_probe(s.entity_index);
                            const bool same = mp.has_agent && mp.directed && !mp.done &&
                                              mp.dest_col == hp.dest_col &&
                                              mp.dest_row == hp.dest_row;
                            if (!same &&
                                movement.order_goto(s.entity_index, hp.dest_col, hp.dest_row))
                                s.leg_active = true;
                        } else if (s.leg_active && movement.goto_done(s.entity_index)) {
                            s.leg_active = false;
                        }
                        break;
                    }
                }
                // Beat legs: when the sergeant carries a section-15 area
                // bitmap, pick a random walkable cell inside a SET block of
                // that beat (the authentic 40x32 territory); otherwise fall
                // back to the anchor-radius approximation.
                if (!s.leg_active) {
                    // Constables spawn INSIDE their station buildings (built
                    // cells are never walkable): give them an agent like every
                    // other executor — the goto's pocket-ring/door step-out
                    // walks them onto the pavement for the first leg.
                    movement.ensure_agent(s.entity_index);
                    bool picked = false;
                    const Entity::PatrolArea* pa = e.patrol_area.get();
                    if (pa && !pa->bits.empty()) {
                        for (int tries = 0; tries < 16 && !picked; ++tries) {
                            const int bc = static_cast<int>(
                                rng.next_u32() % (pa->w ? pa->w : 1));
                            const int br = static_cast<int>(
                                rng.next_u32() % (pa->h ? pa->h : 1));
                            if (!pa->has(bc, br)) continue;
                            const int tc = bc * 5 + static_cast<int>(rng.next_u32() % 5u);
                            const int tr = br * 5 + static_cast<int>(rng.next_u32() % 5u);
                            if (!movement.walkable(tc, tr)) continue;
                            if (movement.order_goto(s.entity_index, tc, tr)) {
                                s.leg_active = true;
                                picked = true;
                            }
                        }
                    }
                    // An order area (blob A) — the 0x4D9280
                    // random area point of the Patrol exec 0x4CEF70.
                    if (!picked && (!pa || pa->bits.empty())) seed_area(*o);
                    if (!picked && (!pa || pa->bits.empty()) && !o->area.empty()) {
                        int tc = 0, tr = 0;
                        if (random_area_point(*o, movement, rng, tc, tr) &&
                            movement.order_goto(s.entity_index, tc, tr)) {
                            s.leg_active = true;
                        }
                        picked = true;   // the area owns the leg (retry next tick)
                    }
                    if (!picked) {
                        const int r = o->patrol_radius > 0 ? o->patrol_radius : 4;
                        for (int tries = 0; tries < 8; ++tries) {
                            const int dc = static_cast<int>(rng.next_u32() % (2u * r + 1)) - r;
                            const int dr = static_cast<int>(rng.next_u32() % (2u * r + 1)) - r;
                            const int tc = s.anchor_col + dc, tr = s.anchor_row + dr;
                            if (!movement.walkable(tc, tr)) continue;
                            if (movement.order_goto(s.entity_index, tc, tr))
                                s.leg_active = true;
                            break;
                        }
                    }
                    if (!s.leg_active && !movement.walkable(e.fine_col, e.fine_row)) {
                        s.q.complete_current();  // indoors patrol: drop
                    }
                } else if (movement.goto_done(s.entity_index)) {
                    s.leg_active = false;        // next leg picked next tick
                }
                break;
            }
            case OrderKind::Stand:
                // wait-forever (Stop goal); stays current. A police
                // officer on a door post keeps it (an agent is rebuilt
                // uncontrolled by MovementSystem::bind, and the ambient wander
                // walked him off).
                if (e.raw_tag >= 17 && e.raw_tag <= 20) {
                    movement.ensure_agent(s.entity_index);
                    movement.set_controlled(s.entity_index, true);
                }
                break;
            case OrderKind::KillPerson:
                if (execute_kill(s, e, *o, movement, entities, rng)) {
                    // The mission debrief (0x49B700 case 0x1A ->
                    // 0x4D79E0) - a target still alive takes the cascade at
                    // 50; settled at completion (the kidnap convention).
                    // S18 / C9: only an order that reached the done path
                    // (0x4C5D70 -> 0x495770 sets the record's +0x50) is settled;
                    // one retail's reset deletes unreported is not.
                    if (Entity* t = find_target(*o, entities, nullptr);
                        t && t->alive && o->phase() != kOrderPhaseUnreported)
                        person_cascade(world_, e.gang, 50, *t, *o);
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::ArrestEscort:
                if (execute_arrest(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Shoot:
                if (execute_shoot(s, e, *o, movement, entities, rng, false)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Recruit:
                // 0x4CF0A0 (adjudicated RECRUIT this wave): destination
                // sweep or targeted poach — both live in the executor.
                if (execute_recruit(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::ExportGoods:
                // 0x4CB340 (SG8-02): the truck-route/unload chain — the
                // dispatch-default false "completed" wire is gone.
                if (execute_export(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::AssaultPerson:
                if (bout_ready() ? execute_assault_bout(s, e, *o, movement, entities, rng)
                                  : execute_assault(s, e, *o, movement, entities, rng)) {
                    // The mission debrief (0x49B700 case 0x18 ->
                    // 0x4D7AD0) - the (always surviving) victim takes the
                    // cascade at 50 on top of ph5's 100 (S18 / C9: a reported order only).
                    if (Entity* t = find_target(*o, entities, nullptr);
                        t && t->alive && o->phase() != kOrderPhaseUnreported)
                        person_cascade(world_, e.gang, 50, *t, *o);
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::IntimidatePerson:
                if (execute_intimidate(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Kidnap:
                if (execute_kidnap(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::CollectProtection:
                if (execute_collect(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Explore:
                // Kind 12 confirmed as the retail watch/scout order
                // (Round-3 W2) — the area-reveal executor.
                if (execute_explore(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::TailPerson:
                if (execute_tail(s, e, *o, movement, entities)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::GuardLocation:
            case OrderKind::GuardPosition:
                if (police_post_order(e, *o)) {   // The squad's 0x747290
                    execute_police_post(s, e, *o, movement, entities, rng);
                    break;
                }
                if (execute_guard(s, e, *o, movement, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Ambush:
                if (execute_ambush(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::Raid:
            case OrderKind::SmashUpBusiness:
                if (execute_sabotage(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::BombBusiness:
                if (execute_bomb(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::TorchBusiness:
                if (execute_torch(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            // ---- politics/legitimacy family (A6): money + flag orders ----
            case OrderKind::BribeOfficial: {
                // / S16: an AI lawyer's proposal to the police chief (Bribe
                // 36's kind-41 order, planted auto-issued) runs 0x75F940.
                if ((o->flags & kOrderAutoIssued) && world_.chief) {
                    if (execute_chief_bribe(s, e, *o, movement)) {
                        s.leg_active = false;
                        s.q.complete_current();
                    }
                    break;
                }
                // Pay to make the oldest live case on our gang go away. The
                // default quote is the Constants attorney-with-case formula
                // (0x4FBF20: base + mult*((favor-fear+256)/2 + caseWeight)/510)
                // at the neutral favor-fear midpoint.
                // Both no-effect arms report — the funds gate is
                // the retail -7 money-refusal voice class; a bribe with no
                // live case to drop bought nothing ("%s order failed.").
                // The old body completed both as plain success.
                if (world_.justice && world_.gangs && e.gang >= 0 &&
                    static_cast<std::size_t>(e.gang) < world_.gangs->size()) {
                    const data::GameConstants* k = world_.constants;
                    const std::int64_t quote =
                        data::constant_or(k, data::GameConstants::kAttorneyCaseBribeBase, 5000) +
                        data::constant_or(k, data::GameConstants::kAttorneyCaseBribeMult, 3000) *
                            128 / 510;
                    const std::int64_t price = o->money > 0 ? o->money : quote;
                    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                    if (gd.cash < price) {
                        push_feedback(s.entity_index, o->kind,
                                      kRefusalNotEnoughMoney);
                    } else {
                        bool dropped = false;
                        for (auto& c : world_.justice->crimes_mutable()) {
                            if (c.gang != e.gang) continue;
                            if (c.state == CrimeState::Deleting ||
                                c.state == CrimeState::Dropped)
                                continue;
                            c.state = CrimeState::Dropped;
                            gd.cash -= price;
                            gd.ledger.purchases_paid += price;   // bribe lane
                            dropped = true;
                            break;
                        }
                        if (!dropped)
                            push_feedback(s.entity_index, o->kind,
                                          kRefusalNone);
                    }
                }
                s.q.complete_current();
                break;
            }
            case OrderKind::BribePerson:
                // 0x4D0060 phase machine + the resolved 0x4DD6A0 roll.
                if (execute_bribe(s, e, *o, movement, entities, rng)) {
                    s.leg_active = false;
                    s.q.complete_current();
                }
                break;
            case OrderKind::EmployPolice: {
                // EMPLOY-POLICE-AREA: an order with page 0x1A's block area
                // (OTGT+0x24) is retail's area machine; the named-officer
                // path below stays for an order that carries none.
                if (!o->area.empty()) {
                    if (!execute_employ_police_area(s, e, *o, movement, entities, rng)) {
                        push_feedback(s.entity_index, o->kind, kRefusalNone);
                        s.leg_active = false;
                        s.q.complete_current();
                    }
                    break;
                }
                // 0x75FFF0, the lawyer's Employ Police order on a
                // named officer: phase 0 walks to him, phase 1 puts him on
                // the lawyer's payroll (0x75D3B0: weekly fee (resistance >>
                // 1) + 50, his hostility toward the gang halved, flag A set;
                // no money moves now — the weekly 0x75DA90 retainer pays).
                // Retail touches no member's wanted flag (the old flat-fee
                // wanted-clear had no basis). Reduction: a tag-18 squad's
                // +0x98 members are not enlisted with him (no squad member
                // lists in the recode); the vt+0x5C notify / bark are not
                // modeled. A non-police target or an officer already on the
                // gang's payroll enlists nothing (0x75D3B0's early return).
                std::uint32_t ti1 = 0;
                Entity* target = find_target(*o, entities, &ti1);
                if (!target || !target->on_map() || ti1 == 0 ||
                    (target->raw_tag != 17 && target->raw_tag != 18)) {
                    push_feedback(s.entity_index, o->kind, kRefusalNone);
                    s.q.complete_current();
                    break;
                }
                if (!chase_target(s, e, *target, movement, 1)) {
                    if (o->phase() == 0) o->set_phase(1);
                    break;
                }
                if (!payroll_enlist(e, ti1 - 1, entities))
                    push_feedback(s.entity_index, o->kind, kRefusalNone);
                if (world_.politics && e.gang >= 0 && e.gang < 4)
                    world_.politics->employed_police[static_cast<std::size_t>(e.gang)] =
                        static_cast<std::int32_t>(e.payroll.size());
                s.leg_active = false;
                s.q.complete_current();
                break;
            }
            case OrderKind::Audit: {
                // Settle the books: pay all accrued tax now. A
                // cash-short PARTIAL payment voices the retail -7 money
                // refusal (tax stays due) instead of reading as a full
                // "completed" settlement.
                if (world_.politics && world_.gangs && e.gang >= 0 &&
                    e.gang < 4) {
                    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                    auto& due = world_.politics->tax_due[static_cast<std::size_t>(e.gang)];
                    // Never a negative payment. With the treasury
                    // in debt min(due, cash) is the cash: the "payment"
                    // moved the debt into tax_due, raised the treasury to 0
                    // and booked a negative tax paid.
                    const std::int64_t pay =
                        std::max<std::int64_t>(0, due < gd.cash ? due : gd.cash);
                    gd.cash -= pay;
                    due -= pay;
                    world_.politics->tax_paid[static_cast<std::size_t>(e.gang)] += pay;
                    if (due > 0)
                        push_feedback(s.entity_index, o->kind,
                                      kRefusalNotEnoughMoney);
                }
                s.q.complete_current();
                break;
            }
            case OrderKind::EvadeTax:
                if (world_.politics && e.gang >= 0 && e.gang < 4)
                    world_.politics->tax_evading[static_cast<std::size_t>(e.gang)] = true;
                s.q.complete_current();
                break;
            case OrderKind::GoStraight:
                if (world_.politics && e.gang >= 0 && e.gang < 4)
                    world_.politics->straight[static_cast<std::size_t>(e.gang)] = true;
                s.q.complete_current();
                break;
            case OrderKind::ResumeCrime:
                if (world_.politics && e.gang >= 0 && e.gang < 4)
                    world_.politics->straight[static_cast<std::size_t>(e.gang)] = false;
                s.q.complete_current();
                break;
            case OrderKind::RunForOffice:
                // The lawyer's order gate 0x760880 case 0x28
                // (election::office_gate — race running, phase <= 4,
                // min blocks, cash >= the weekly campaign cost; no entry
                // fee) then the 0x75E0E0 exec (+1227 = 1 + 0x4BC040 for a
                // gang not yet standing). Retail refuses at order time; the
                // recode's executor voices the same codes: -7 = the cash
                // voice, the rest = "%s order failed.".
                if (world_.politics && world_.gangs && e.gang >= 0 && e.gang < 4) {
                    GangDef& gd = (*world_.gangs)[static_cast<std::size_t>(e.gang)];
                    const int gate = election::office_gate(
                        *world_.politics, world_.grid, e.gang, gd.cash,
                        data::constant_or(world_.constants,
                                          data::GameConstants::kElectionMinBlocks,
                                          100),
                        data::constant_or(world_.constants,
                                          data::GameConstants::kElectionCostDivisor,
                                          4));
                    if (gate == 1) {
                        if (election::slot_of(*world_.politics, e.gang) == 0) {
                            world_.politics->campaigning[static_cast<std::size_t>(e.gang)] =
                                true;
                            election::add_participant(*world_.politics, e.gang);
                        }
                    } else {
                        push_feedback(s.entity_index, o->kind,
                                      gate == -7 ? kRefusalNotEnoughMoney
                                                 : kRefusalNone);
                    }
                }
                s.q.complete_current();
                break;
            case OrderKind::WithdrawCampaign:
                // The withdraw exec (0x75E0E0 case 0x2B) acts only on
                // a STANDING gang (+1227 = 0, 0x4BC0A0).
                if (world_.politics && e.gang >= 0 && e.gang < 4 &&
                    election::slot_of(*world_.politics, e.gang) != 0) {
                    world_.politics->campaigning[static_cast<std::size_t>(e.gang)] = false;
                    election::remove_participant(*world_.politics, e.gang);
                }
                s.q.complete_current();
                break;
            default:
                // Executors pending: original dispatch-default completes.
                s.q.complete_current();
                break;
        }
        (void)e;
        // SG10-01 (wave-10 adjudicated shape (b)
        // mode 0): retail's order pump actively manages idle gang members
        // (ReturnHome re-issue when standing off-home; meeting anchors
        // perturb to walkable cells) — idle men never camp the
        // carriageway. The recode's minimal port fires at the go-idle
        // seam: a gang field unit whose queue just emptied while standing
        // on a drivable road cell is re-berthed OFF the traffic bands.
        // The street grid mostly has NO stand-clear CELLS (pavement is a
        // walk QUADRANT of the road cell, not its own cell — the wk-4
        // capture's holders were ped_safe yet inside the park-band
        // corridor), so the placement is sub-cell: snap to the OUTER
        // CORNER (sub 8/88) of the nearest walkable quadrant. Corners
        // clear every car corridor by construction — lane points 24/72
        // and park bands 44/52 with the footprint across-half 14 never
        // reach within 16 px of a corner. A rad-1..2 stand-clear cell
        // (courtyard geometry, the SG5-01 meeting idiom) is the fallback
        // when the cell has no walkable quadrant at all. Deterministic,
        // no RNG. Shape (a) held-threshold re-berth was RULED OUT as
        // retail-unfaithful: retail journey cars have no pedestrian
        // interaction at all (the ped-hold is the recode's USER-PED
        // safety), so a drive-side re-berth would extend an invented
        // mechanism instead of porting the retail behavior.
        if (!s.q.has_current() && s.entity_index < all.size()) {
            Entity& idle = all[s.entity_index];
            const auto corner = [](int sub) { return sub < 48 ? 8 : 88; };
            // RAID-RECLASS stage 3: a command held standing keeps his own goals
            // (0x4616D0 skips class 30) and stands like a free man.
            if (idle.kind == EntityKind::Person && idle.alive &&
                idle.on_map() && !idle.aboard && !idle.custody &&
                (!idle.arrested || idle.held_standing) && idle.gang >= 0 &&
                idle.gang <= 3 &&
                (idle.raw_tag == 28 || idle.raw_tag == 29 ||
                 idle.raw_tag == 31) &&
                movement.walkable(idle.fine_col, idle.fine_row) &&
                !movement.stand_clear_of_traffic(idle.fine_col,
                                                 idle.fine_row)) {
                const int cx = corner(idle.sub_x), cy = corner(idle.sub_y);
                const bool parked_clear =
                    idle.sub_x == cx && idle.sub_y == cy &&
                    movement.ped_safe_at(idle.fine_col, idle.fine_row, cx,
                                         cy);
                bool moved = parked_clear;
                // Tier A: the nearest walkable quadrant's outer corner —
                // own quadrant first, then the fixed quadrant order.
                if (!moved) {
                    const int qx[4] = {cx, cx, 96 - cx, 96 - cx};
                    const int qy[4] = {cy, 96 - cy, cy, 96 - cy};
                    for (int k = 0; k < 4 && !moved; ++k) {
                        if (!movement.ped_safe_at(idle.fine_col,
                                                  idle.fine_row, qx[k],
                                                  qy[k]))
                            continue;
                        movement.cancel_goto(s.entity_index);
                        idle.sub_x = static_cast<std::int8_t>(qx[k]);
                        idle.sub_y = static_cast<std::int8_t>(qy[k]);
                        moved = true;
                    }
                }
                // Tier B: no walkable quadrant here — the SG5-01 ring
                // step to a stand-clear cell (rare geometry).
                for (int r = 1; r <= 2 && !moved; ++r)
                    for (int dy = -r; dy <= r && !moved; ++dy)
                        for (int dx = -r; dx <= r && !moved; ++dx) {
                            if (std::max(dx < 0 ? -dx : dx,
                                         dy < 0 ? -dy : dy) != r)
                                continue;
                            if (movement.stand_clear_of_traffic(
                                    idle.fine_col + dx, idle.fine_row + dy)) {
                                movement.cancel_goto(s.entity_index);
                                idle.fine_col = static_cast<std::uint16_t>(
                                    idle.fine_col + dx);
                                idle.fine_row = static_cast<std::uint16_t>(
                                    idle.fine_row + dy);
                                idle.sub_x = 48;
                                idle.sub_y = 48;
                                moved = true;
                            }
                        }
            }
        }
        // Order-report watch, in-tick half: the dispatch advanced
        // the queue. A plain-failure feedback in the window is the retail
        // Msg_OrderFailed ("%s order failed." — 0x481290; reasoned refusals
        // stay speech-only barks); otherwise Msg_OrderCompleted ("I've
        // completed the %s order." — 0x481860). A pending order popping in
        // behind it reports Msg_OrderStarting (0x481670).
        // Round-8 soak obs-1a: the sender must have SURVIVED the dispatch —
        // an attacker cut down by the defender roll mid-order used to wire
        // "I've completed the Kill person order" from his own corpse
        // (retail: a dead person's exec never reaches the 0x4C5D70
        // completion site; Msg_Dead is the only report). The generation
        // shadow still syncs so the corpse's queue never re-reports later.
        // Re-read the store: executor-spawned hires (Recruit) may have
        // moved the buffer, so the dispatch-time reference is stale.
        const bool sender_alive = s.entity_index < all.size() &&
                                  all[s.entity_index].alive;
        // The executor pushed a reactive Shoot over its OWN order
        // (engage() on its own slot: Assault 0x4D6060 L502-521 and Kidnap
        // 0x4D45B0, the victim shot and the man shoots back). In retail that
        // is a goal on top of the same order: nothing ended and 0x4C5D70 did
        // not run. Here it is a host order at the front of the queue, so the
        // generation stepped with the old order one place down: that step is
        // the push, not an end, and the watch below must not read it as one
        // (it filed "I've completed the %s order", the result-log node, the
        // handback and the +0xB8 bit for an order still in the queue).
        if (s.q.generation() != gen_dispatch &&
            s.q.pending_count() == pend_dispatch + 1 && s.q.has_current() &&
            s.q.current()->kind == OrderKind::Shoot &&
            (s.q.current()->flags & kOrderAutoIssued) != 0 &&
            slot_i < gen_shadow_.size())
            gen_shadow_[slot_i] = s.q.generation();
        if (slot_i < gen_shadow_.size() &&
            s.q.generation() != gen_shadow_[slot_i]) {
            if (reportable_before && sender_alive) {
                bool plain_fail = false, reasoned = false;
                for (std::size_t f = fb_mark; f < feedback_.size(); ++f) {
                    if (feedback_[f].entity_index != s.entity_index) continue;
                    if (feedback_[f].reason == kRefusalNone) plain_fail = true;
                    else reasoned = true;
                }
                if (plain_fail)
                    telegram_event(TelegramKind::OrderFailed,
                                   s.entity_index + 1,
                                   static_cast<std::uint8_t>(kind_before));
                else if (!reasoned)
                    telegram_event(TelegramKind::OrderCompleted,
                                   s.entity_index + 1,
                                   static_cast<std::uint8_t>(kind_before));
                // 0x4C5D70, a person's current order ending: the world turns
                // it into the area stimulus 20 for a boss or a lieutenant's.
                if (ended_orders_.size() < 256) {
                    EndedOrder eo;
                    eo.entity_index = static_cast<std::uint32_t>(s.entity_index);
                    eo.kind = kind_before;
                    eo.dest_col = dc_before;
                    eo.dest_row = dr_before;
                    eo.target_index1 = target_before;
                    eo.money = money_before;
                    ended_orders_.push_back(eo);
                }
                // The same end into the order-result log —
                // 0x4C7DE0's failure arm (LABEL_7) is v2 = 7 for an
                // arrested reporter (+0x84 & 0x80), else 2; a completion is
                // 1. The reasoned refusals file no node (speech-only).
                // Recorded reduction: retail's per-kind arms (the 0/1 test
                // results, 0x49B700's 8 / 0x4BEF30 / 0x75C870 site codes and
                // the sweep reporters' 5 / 11 person lists) have no recode
                // producer; every other end reports through this pair.
                if (plain_fail || !reasoned)
                    log_order_result(
                        s.entity_index, all[s.entity_index], kind_before,
                        dc_before, dr_before,
                        !plain_fail ? std::uint8_t{kResultCompleted}
                        : all[s.entity_index].arrested
                            ? std::uint8_t{kResultArrested}
                            : std::uint8_t{kResultOutOfTime},
                        {}, target_before);
            }
            // The 0x4C5D70 completion hands the OrderTarget
            // back through 0x495770 iff (!bit7 || bit15) && +0xC0 (§6 psL75): kinds 7 /
            // 18 / 21 move the till into the crew
            // head's +0x180 box and add the HEAD's own +0x134 to his gang's
            // +0x838 (7/18) / +0x83C (21). Recode reduction: every end of
            // the current order inside its dispatch takes this gate (the
            // 0x4DBF10 / 0x4E0AB0 / 0x4CB870 handbacks have no separate
            // recode site); bit15 (0x8000) is not carried by the 16-bit
            // recode flags.
            // / (.4 / S34): kOrderAutoIssued is
            // the recode's planted-order marker, not retail's bit 7. Retail's AI
            // Collect reaches its runner without 0x80: C16's capture read the
            // runners' order words as 0x20, 0x420, 0x1021, ... (never 0x80) and
            // logged 29 hand-ins 0x4C5D70 -> 0x495770 of AI Collects in one week.
            // S34b (.3): AI Extorts are the same. C18 read the flag word 0 at
            // the bind for every kind-7 and kind-0x12 order and 0x1021 at every
            // Extort's end (51, run by class-28 heads and team records), and 0x495770
            // ran for every ended Extort and Collect, the team record's +0x180 rising by
            // the take. The AI's orders reach their men through 0x48FF60 -> 0x4C8BB0,
            // which ORs no 0x80 (C17.2; 0x6DA6D0, where 0x80 is ORed, had 0 calls). So
            // the planted marker is not read as bit 7 for any kind; the recode carries no
            // order with retail's 0x80 (the human's book orders do not set it).
            if (sender_alive) order_target_handback(s.entity_index, kind_before);
            // The same 0x4C5D70 sets +0xB8 bit 1 on him and each of his
            // men (04C/004C5D70.txt L29-38); goal 13's set pick reads it.
            if (sender_alive) {
                all[s.entity_index].order_ended = true;
                const std::vector<std::uint32_t> men = all[s.entity_index].squad;
                for (std::uint32_t f : men)
                    if (f != 0 && f <= all.size()) all[f - 1].order_ended = true;
            }
            if (sender_alive && s.q.has_current() &&
                telegram_order_reportable(*s.q.current()))
                telegram_event(TelegramKind::OrderStarting,
                               s.entity_index + 1,
                               static_cast<std::uint8_t>(s.q.current()->kind));
            gen_shadow_[slot_i] = s.q.generation();
        }
    }
    // Reactive combat: the under-fire events this tick's shots queued host
    // auto Shoot responses (victim + nearby same-side armed persons).
    apply_reactions(entities);
}

}  // namespace goc::core
