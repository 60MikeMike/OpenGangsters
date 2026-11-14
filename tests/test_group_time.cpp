// The booking-time order-cost refusal producers — 0x4917D0
// GroupTime (team orders), 0x5679E0 order time, 0x492E80 / 0x413A50 "only
// this much", and the lawyer's 0x760880 gate (core/orders/group_time.h,
// core/sim/booking.cpp).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using namespace goc::core;

namespace {

Order make(OrderKind k, int dc = 0xFFFF, int dr = 0xFFFF, int crew = 1) {
    Order o;
    o.kind = k;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    o.crew = static_cast<std::uint8_t>(crew);
    return o;
}

GroupTimeTeam team_of(std::vector<const Order*> os) {
    GroupTimeTeam t;
    t.orders = std::move(os);
    t.cash = 100000;
    t.people = 4;
    t.guns = 4;
    t.bombs = 1;
    t.from_col = 100;
    t.from_row = 80;
    return t;
}

}  // namespace

// 0x5679E0: the point-travel terms (48 / 24 with flag bit 4 / 16 by car per
// fine cell of |dx|+|dy|), the GoTo whole-budget rule and the CT-only kinds.
GOC_TEST(regrade41_order_time_cost_travel_terms) {
    const OrderTimeEnv env;   // no crime table: CT = 0
    Order raid = make(OrderKind::Raid, 110, 85);
    EXPECT_EQ(order_time_cost(raid, 100, 80, false, env), 48 * 15);
    EXPECT_EQ(order_time_cost(raid, 100, 80, true, env), 16 * 15);
    raid.flags |= kOrderPlanned;   // (+0xC & 0x10) >> 4 == 1
    EXPECT_EQ(order_time_cost(raid, 100, 80, false, env), 24 * 15);
    // GoTo: all of the 12000 budget when reachable, -1 beyond it.
    EXPECT_EQ(order_time_cost(make(OrderKind::GoTo, 110, 85), 100, 80, false, env),
              kGroupTimeBudget);
    EXPECT_EQ(order_time_cost(make(OrderKind::GoTo, 199, 159), 0, 0, false, env), -1);
    EXPECT_EQ(order_time_cost(make(OrderKind::GoTo, 199, 159), 0, 0, true, env),
              kGroupTimeBudget);
    // A default kind (Stand) costs its crime time alone, no travel.
    EXPECT_EQ(order_time_cost(make(OrderKind::Stand, 190, 150), 0, 0, false, env), 0);
}

// 0x5679E0 kind 7: the 0x60AD60 nearest-block tour, 480·|Δ|/2 per block
// step on foot (/4 by car) plus CT + 400 per visited block.
GOC_TEST(regrade41_collect_area_tour) {
    const OrderTimeEnv env;
    Order c = make(OrderKind::CollectProtection);
    c.area.resize(40, 32);
    c.area.set(20, 16);   // the start block: no travel
    c.area.set(22, 16);   // 2 blocks east
    c.area.set(22, 13);   // then 3 north
    // from fine (100, 80) = block (20, 16)
    EXPECT_EQ(order_time_cost(c, 100, 80, false, env), 3 * 400 + 240 * 2 + 240 * 3);
    EXPECT_EQ(order_time_cost(c, 100, 80, true, env), 3 * 400 + 120 * 2 + 120 * 3);
}

// 0x4917D0 pass 1: crew 0 -> -2, money kinds vs cash -> -7 (other teams'
// money counts), guns on a human Kill/Ambush -> -12, a second Bomb past the
// team's one bomb -> -6, a far GoTo -> -1.
GOC_TEST(regrade41_group_time_pass1_codes) {
    const OrderTimeEnv env;
    {
        Order o = make(OrderKind::Stand, 0xFFFF, 0xFFFF, 0);
        EXPECT_EQ(group_time_check(team_of({&o}), env), kRefusalNotEnoughPeople);
    }
    {
        Order buy = make(OrderKind::BuyPremises, 100, 80);
        buy.money = 60000;
        auto t = team_of({&buy});
        // Success returns +0x174 = 1 cell of 24 x 5 rows -> 100.
        EXPECT_EQ(group_time_check(t, env), 100);
        t.others_money = 50000;   // the gang's other teams' bookings
        EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughMoney);
    }
    {
        Order kill = make(OrderKind::KillPerson, 0xFFFF, 0xFFFF, 3);
        auto t = team_of({&kill});
        t.guns = 2;
        EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughGuns);
        t.ai_gang = true;   // 0x46C4B0: an AI team skips the gun count
        EXPECT_EQ(group_time_check(t, env), 300);   // 3 crew rows x 1 slot
    }
    {
        Order b1 = make(OrderKind::BombBusiness, 100, 80);
        Order b2 = make(OrderKind::BombBusiness, 100, 80);
        EXPECT_EQ(group_time_check(team_of({&b1}), env), 100);
        EXPECT_EQ(group_time_check(team_of({&b1, &b2}), env), kRefusalNotEnoughBombs);
    }
    {
        Order far = make(OrderKind::GoTo, 199, 159);
        auto t = team_of({&far});
        t.from_col = 0;
        t.from_row = 0;
        EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughTime);
    }
}

// 0x4917D0 pass 3: whole-week orders (time == 12000) each hold their crew;
// free = people - Σcrew + 1 < 0 -> -2.
GOC_TEST(regrade41_group_time_whole_week_people) {
    const OrderTimeEnv env;
    Order g1 = make(OrderKind::GoTo, 101, 80, 1);
    Order g2 = make(OrderKind::GoTo, 102, 80, 1);
    auto t = team_of({&g1, &g2});
    t.people = 1;   // 1 member + the head (the "+ 1")
    // Both rows held all week -> +0x174 = 12000 (the full dial).
    EXPECT_EQ(group_time_check(t, env), kGroupTimeBudget);
    t.people = 0;
    EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughPeople);
}

// (0x493230): a lone lieutenant (people 0 -> one row of 24 slots of
// 500 ms). Two 4080 ms Raids take 9 slots each (time/500 + 1) -> +0x174 =
// 18 * 12000 / 24; a third cannot be placed without stranding the last one
// (0x493730 finds no free cell with 9 slots left) -> -1 at r == 0.
GOC_TEST(sweep18_bin_packer_slots_and_overflow) {
    const OrderTimeEnv env;
    Order a = make(OrderKind::Raid, 85, 0);   // 48 * 85 = 4080 ms on foot
    Order b = make(OrderKind::Raid, 85, 0);
    Order c = make(OrderKind::Raid, 85, 0);
    auto t = team_of({&a, &b});
    t.people = 0;
    t.from_col = 0;
    t.from_row = 0;
    EXPECT_EQ(group_time_check(t, env), 9000);
    t.orders.push_back(&c);
    EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughTime);
    // Two rows: two Raids fill slots 0-8 of both; at slot 9 the rows stand
    // at the Raid site (the slot-8 occupant's location), the 0x499B80
    // start is there and the third Raid costs 0 ms = 1 slot:
    // (9 + 9 + 1) * 12000 / 48.
    t.people = 1;
    EXPECT_EQ(group_time_check(t, env), 4750);
}

// 0x608B00's ring order (centre, the 4 axis cells, the edge
// pairs, the 4 corners) and its off-map stop.
GOC_TEST(sweep18_snap_walkable_ring) {
    OrderTimeEnv env;
    env.walkable = [](int c, int r) { return (c == 12 && r == 11) || (c == 13 && r == 8); };
    int col = 10, row = 10;
    EXPECT(snap_walkable(col, row, env));
    EXPECT_EQ(col, 12);   // ring 2: (12, 11) is an edge pair before (13, 8)
    EXPECT_EQ(row, 11);
    env.walkable = [](int, int) { return false; };
    col = -1;
    row = -1;
    EXPECT(!snap_walkable(col, row, env));
    EXPECT_EQ(col, -1);
}
// 0x413A50: the farthest bounding-box edge peels first (top/bottom/left/
// right first max), one set bit per step.
GOC_TEST(regrade41_trim_area_nearest_peels_far_edge) {
    OrderArea a;
    a.resize(40, 32);
    for (int x = 10; x <= 14; ++x) a.set(x, 10);   // a row of 5 at y 10
    trim_area_nearest(a, 2, 10, 10);                // keep the 2 nearest x
    EXPECT_EQ(a.count(), 2);
    EXPECT(a.test(10, 10));
    EXPECT(a.test(11, 10));
    EXPECT(!a.test(14, 10));
    trim_area_nearest(a, 0, 10, 10);
    EXPECT_EQ(a.count(), 0);
}

// 0x492E80: a Collect whose tour overruns the budget is trimmed to the
// largest nearest-first block set GroupTime accepts -> -10 (the trim kept);
// a set whose single nearest block still overruns -> -2.
GOC_TEST(regrade41_only_this_much_trims_collect) {
    const OrderTimeEnv env;
    Order c = make(OrderKind::CollectProtection);
    c.area.resize(40, 32);
    for (int x = 0; x < 40; ++x) c.area.set(x, 16);   // 40 blocks, one row
    auto t = team_of({&c});
    t.from_col = 0;
    t.from_row = 80;   // block (0, 16)
    // 40 blocks · 400 + 39 · 240 travel > 12000.
    EXPECT_EQ(group_time_check(t, env), kRefusalNotEnoughTime);
    EXPECT_EQ(only_this_much(t, &c, env), kRefusalOnlyThisMuch);
    // n blocks cost 400n + 240(n-1) <= 12000 -> n = 19.
    EXPECT_EQ(c.area.count(), 19);
    EXPECT(c.area.test(0, 16));
    EXPECT(!c.area.test(39, 16));
    // 11920 ms = 24 slots of one of 5 rows -> +0x174 = 24 * 12000 / 120.
    EXPECT_EQ(group_time_check(t, env), 2400);
    // Not an area kind: -1 passes through.
    Order r = make(OrderKind::Raid, 199, 159);
    auto t2 = team_of({&r});
    EXPECT_EQ(only_this_much(t2, &r, env), -1);
}

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> load_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// World::plan_assign: a lieutenant's Kill with no armory guns is refused
// (-12) and not booked; after Give Weapon it books. A crewless BuyPremises
// beyond the treasury is refused -7.
GOC_TEST(regrade41_plan_assign_refuses_and_keeps_plan) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    int hg = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) hg = static_cast<int>(g);
    auto& ents = const_cast<EntityStore&>(w->entities());
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < ents.size(); ++i) {
        const Entity& e = ents.all()[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == hg && e.raw_tag == 28) {
            lt = i;
            break;
        }
    }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    Entity& L = ents.all_mutable()[lt];
    L.lt_armory = {};
    w->enter_planning();
    const std::size_t before = w->week_plan(static_cast<std::size_t>(hg)).entries.size();
    Order kill = make(OrderKind::KillPerson, L.fine_col, L.fine_row, 1);
    EXPECT_EQ(w->plan_assign(static_cast<std::size_t>(hg), lt, kill), kRefusalNotEnoughGuns);
    EXPECT_EQ(w->week_plan(static_cast<std::size_t>(hg)).entries.size(), before);
    L.lt_armory[1] = 1;   // one pistol on the team
    EXPECT_EQ(w->plan_assign(static_cast<std::size_t>(hg), lt, kill), kRefusalNone);
    // The booked Kill now holds some of the team's week grid.
    EXPECT(w->team_time_used(static_cast<std::size_t>(hg), lt) > 0);
    EXPECT_EQ(w->week_plan(static_cast<std::size_t>(hg)).entries.size(), before + 1);
    Order buy = make(OrderKind::BuyPremises, L.fine_col, L.fine_row, 1);
    buy.money = static_cast<std::int32_t>(w->gangs()[static_cast<std::size_t>(hg)].cash + 1);
    EXPECT_EQ(w->plan_assign(static_cast<std::size_t>(hg), lt, buy), kRefusalNotEnoughMoney);
    // 0x760880 case 0x29: a bribe beyond the cash is -7; default kinds -1.
    EXPECT_EQ(w->lawyer_order_refusal(static_cast<std::size_t>(hg), OrderKind::BribeOfficial,
                                      w->gangs()[static_cast<std::size_t>(hg)].cash + 1),
              kRefusalNotEnoughMoney);
    EXPECT_EQ(w->lawyer_order_refusal(static_cast<std::size_t>(hg), OrderKind::EmployPolice),
              kRefusalNone);
    EXPECT_EQ(w->lawyer_order_refusal(static_cast<std::size_t>(hg), OrderKind::Raid),
              kRefusalNotEnoughTime);
}
