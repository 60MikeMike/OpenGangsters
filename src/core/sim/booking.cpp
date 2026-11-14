// The planning book's order-cost refusal gates — World glue
// over core/orders/group_time (0x4917D0 GroupTime for team orders) and the
// lawyer's 0x760880 order gate.
#include "core/orders/group_time.h"
#include "core/sim/election.h"
#include "core/sim/world.h"

namespace goc::core {

namespace {

bool is_crew_head(const Entity& e) {
    return e.kind == EntityKind::Person && e.alive &&
           (e.raw_tag == 28 || e.raw_tag == 31);
}

bool money_kind(OrderKind k) {
    return k == OrderKind::BuyPremises || k == OrderKind::DeliverMoney ||
           k == OrderKind::SetUpBusiness || k == OrderKind::BribePerson;
}

}  // namespace

bool World::group_time_team(std::size_t g, std::size_t unit_index, GroupTimeTeam& team,
                            std::vector<Order>& held) const {
    if (g >= gangs_.size()) return false;
    const auto& all = entities_.all();
    if (unit_index >= all.size()) return false;
    // The team: the booked person's crew head (a lieutenant / boss books on
    // his own team; a member's order runs under his head's team, the
    // retail book's team granularity). No head = no team object to price.
    const std::uint32_t u1 = static_cast<std::uint32_t>(unit_index) + 1;
    const std::uint32_t head1 = is_crew_head(all[unit_index]) ? u1 : top_crew_head(u1);
    if (head1 == 0) return false;
    const Entity& head = all[head1 - 1];

    team.cash = gangs_[g].cash;
    team.ai_gang = !gangs_[g].human;   // 0x46C4B0
    for (int i = 0; i < 5; ++i) team.guns += head.lt_armory[static_cast<std::size_t>(i)];
    team.bombs = head.lt_armory[5];
    for (const std::int32_t v : head.lt_vehicles)
        if (v > 0) team.car = true;
    // team +0x250: the team's position = the head's fine cell (reduction:
    // the retail team object's own position word is not modeled; retail's
    // pass 3 leaves +0x250 at the last packed order's start, the recode
    // re-reads the head every run).
    team.from_col = head.fine_col;
    team.from_row = head.fine_row;
    team.from_sub_x = head.sub_x;
    team.from_sub_y = head.sub_y;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& m = all[i];
        if (m.kind == EntityKind::Person && m.alive && i + 1 != head1 &&
            m.crew_leader_index1 == head1)
            ++team.people;   // the +0x1A0 member list count
    }
    // In planning the team's list holds its booked entries (any member's),
    // in booking order (the +0x68 counter); live bookings replace the
    // unit's queue (route_order), so the new order is the whole list.
    held.clear();
    if (planning() && g < week_plans_.size()) {
        for (const CapturedOrder& c : week_plans_[g].entries) {
            if (c.unit_index1 == 0 || c.unit_index1 > all.size()) continue;
            const std::uint32_t h =
                is_crew_head(all[c.unit_index1 - 1]) ? c.unit_index1
                                                     : top_crew_head(c.unit_index1);
            if (h == head1)
                held.push_back(c.order);
            else if (money_kind(c.order.kind))
                team.others_money += c.order.money;   // the other teams' lists
        }
    }
    return true;
}

void World::group_time_env(OrderTimeEnv& env, bool draw) const {
    env.grid = grid_ ? &*grid_ : nullptr;
    env.entities = &entities_;
    env.crimes = crime_table_;
    // The 0x4A1FB0 list sorts draw the shared LCG at booking.
    env.rng = draw ? rng_.get() : nullptr;
    // 0x609060: type 0, +0x28 bit 0, shape != 54, a walkable quadrant row.
    const CityGrid* grid = env.grid;
    const MovementSystem* mv = &movement_;
    env.walkable = [grid, mv](int c, int r) {
        if (!grid || c < 0 || r < 0) return false;
        const Cell* cl = grid->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        if (!cl || cl->type != 0 || !(cl->attr & 1u) || cl->shape == 54) return false;
        const auto& quads = mv->walk_quad_rows();
        return cl->shape < quads.size() && quads[cl->shape] != 0;
    };
}

int World::team_time_used(std::size_t g, std::size_t unit_index) const {
    GroupTimeTeam team;
    std::vector<Order> held;
    if (!group_time_team(g, unit_index, team, held) || held.empty()) return 0;
    for (const Order& h : held) team.orders.push_back(&h);
    OrderTimeEnv env;
    group_time_env(env, false);
    const int r = group_time_check(team, env);
    return r > 0 ? r : 0;
}

int World::booking_refusal(std::size_t g, std::size_t unit_index, Order& o) const {
    GroupTimeTeam team;
    std::vector<Order> held;
    if (!group_time_team(g, unit_index, team, held)) return kRefusalNone;
    for (const Order& h : held) team.orders.push_back(&h);
    team.orders.push_back(&o);

    OrderTimeEnv env;
    group_time_env(env, true);
    int r = group_time_check(team, env);
    // 0x5B9C00: a -1/-2 on an area order runs the 0x492E80 trim.
    if (r == kRefusalNotEnoughTime || r == kRefusalNotEnoughPeople) {
        switch (o.kind) {
            case OrderKind::Explore: case OrderKind::ExtortBusiness:
            case OrderKind::CollectProtection: case OrderKind::IntimidatePerson:
            case OrderKind::Recruit:
                r = only_this_much(team, &o, env);
                break;
            default:
                break;
        }
    }
    return r >= 0 ? kRefusalNone : r;
}

int World::plan_assign(std::size_t g, std::size_t unit_index, const Order& o,
                       Order* trimmed) {
    if (g >= week_plans_.size()) return kRefusalNone;
    Order probe = o;
    const int r = booking_refusal(g, unit_index, probe);
    if (r != kRefusalNone) {
        // 0x48FAE0 removes the order again; -10 hands the trimmed area back.
        if (trimmed && r == kRefusalOnlyThisMuch) *trimmed = probe;
        return r;
    }
    plan_append(g, unit_index, o);
    return kRefusalNone;
}

// 0x760880 — the lawyer's order-list gate, per order (the recode's lawyer
// verbs apply one at a time, so the list time sum Σ CrimeTime > 12000 -> -1
// has no list to sum).
int World::lawyer_order_refusal(std::size_t g, OrderKind kind,
                                std::int64_t amount) const {
    if (g >= gangs_.size() || g > 3) return kRefusalNone;
    switch (kind) {
        case OrderKind::EmployPolice: case OrderKind::WithdrawCampaign:
        case OrderKind::ResumeCrime:
            return kRefusalNone;   // cases 0x26 / 0x2A / 0x2B
        case OrderKind::GoStraight:   // case 0x27 -> 0x761B00
            if (politics_.straight[g]) return kRefusalNone;
            switch (go_straight_gate(g)) {
                case StraightGate::kLawyerHeld:
                case StraightGate::kAssets: return kRefusalNotEnoughMoney;    // -7
                case StraightGate::kCases:
                case StraightGate::kIllegal: return kRefusalCrimesPending;    // -11
                default: return kRefusalNone;
            }
        case OrderKind::RunForOffice: {   // case 0x28
            const int min_blocks = data::constant_or(
                constants_, data::GameConstants::kElectionMinBlocks, 100);
            const int divisor = data::constant_or(
                constants_, data::GameConstants::kElectionCostDivisor, 4);
            const int r = election::office_gate(politics_, grid_ ? &*grid_ : nullptr,
                                                static_cast<int>(g), gangs_[g].cash,
                                                min_blocks, divisor);
            return r < 0 ? r : kRefusalNone;
        }
        case OrderKind::BribeOfficial:   // case 0x29: cash >= order+0x20
            return gangs_[g].cash >= amount ? kRefusalNone : kRefusalNotEnoughMoney;
        default:
            return kRefusalNotEnoughTime;   // default -> -1
    }
}

}  // namespace goc::core
