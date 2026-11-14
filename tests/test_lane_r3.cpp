// (2026-11-11): row the driving, civilian, meetings and
// news findings of the read-only sweep: D1, D5,
// C6, C8, C10's first item, and C9, which retail rejects (the pin below
// holds retail's shape).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/choreo.h"
#include "core/move/driving.h"
#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/sim/meetings.h"
#include "core/sim/news_digest.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CourtCase;
using goc::core::CrimeEvent;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Meeting;
using goc::core::NewsDigestFeed;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderQueue;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

EntityStore& store_of(goc::core::World& w) {
    return const_cast<EntityStore&>(w.entities());
}

int cheb(int c0, int r0, int c1, int r1) {
    return std::max(std::abs(c0 - c1), std::abs(r0 - r1));
}

// A person nobody has bound: no movement agent, no order slot.
Entity loose_person(std::uint32_t id, std::uint8_t tag, int gang, int c, int r) {
    Entity e;
    e.id = id;
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFE;
    e.gang = gang;
    e.fine_col = static_cast<std::uint16_t>(c);
    e.fine_row = static_cast<std::uint16_t>(r);
    e.sub_x = 48;
    e.sub_y = 48;
    return e;
}

// A walkable gang person near (c, r), bound to the movement and order
// systems (the squad and meeting tests' idiom).
std::size_t spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = store_of(w);
    Entity e = loose_person(0xEE300000u + static_cast<std::uint32_t>(ents.size()), tag,
                            gang, c, r);
    e.source_section = 0xFF;
    e.loyalty = 200;
    bool ok = false;
    for (int rad = 0; rad <= 8 && !ok; ++rad)
        for (int dy = -rad; dy <= rad && !ok; ++dy)
            for (int dx = -rad; dx <= rad && !ok; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    ok = true;
                }
            }
    if (!ok) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

}  // namespace

// ---- D1: every rider of the car is set down when it parks -----------------
// Retail releases riders by the car, not by the squad: the car's arrival
// (0x6121F0 case 2) sends code 6 down its own occupant list (+0x28), the
// receivers (0x4C0610 / 0x75F7D0 / 0x4C9A60 case 6) put their vehicle goal on
// phase 3, and each rider then steps out under his own goal 10 (0x460AE0 /
// 0x6F22D0 case 0xA phase 3). The recode's alight read squad_leader1, which
// OrderSystem::run_squad_member zeroes when a member leaves the squad aboard.
GOC_TEST(rev2_d1_alight_sets_down_a_rider_who_left_the_squad) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    EntityStore& es = store_of(*w);
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < es.size(); ++i)
        if (es.all()[i].kind == EntityKind::Vehicle && es.all()[i].raw_tag == 13 &&
            es.all()[i].driver_index1 == 0) {
            car = i;
            break;
        }
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    const Entity cv = es.all()[car];
    const auto car1 = static_cast<std::uint32_t>(car + 1);
    const std::size_t L = es.size();
    const auto l1 = static_cast<std::uint32_t>(L + 1);
    es.add(loose_person(0xDD100001u, 28, 1, cv.fine_col, cv.fine_row));
    Entity member = loose_person(0xDD100002u, 29, 1, cv.fine_col + 1, cv.fine_row);
    member.squad_leader1 = l1;
    es.add(member);
    // A police squad's hidden rider: World puts him aboard and sets him down
    // (disembark_raid_squad / pump_police_backup), never the crew's alight.
    Entity cop = loose_person(0xDD100003u, 17, -1, cv.fine_col, cv.fine_row);
    cop.aboard = true;
    cop.vehicle_index1 = car1;
    es.add(cop);
    auto& mv = w->movement();
    auto& dr = w->driving();
    EXPECT_EQ(dr.board_passengers(car1, l1, es, mv), 1);
    EXPECT(es.all()[L + 1].aboard);
    // He leaves the squad mid-ride (the leader's queue ran dry).
    es.all_mutable()[L + 1].squad_leader1 = 0;
    dr.alight_passengers(car1, l1, cv.fine_col, cv.fine_row, es, mv);
    const Entity& m = es.all()[L + 1];
    EXPECT(!m.aboard);
    EXPECT(m.on_map());
    EXPECT_EQ(m.vehicle_index1, 0u);
    EXPECT(cheb(m.fine_col, m.fine_row, cv.fine_col, cv.fine_row) <= 1);
    EXPECT(es.all()[L + 2].aboard);
    EXPECT_EQ(es.all()[L + 2].vehicle_index1, car1);
}

// The whole scenario of the finding: a crew of two rides to a far order, the
// player stops the leader mid-ride, the member leaves the squad aboard, the
// car drives on and parks.
GOC_TEST(rev2_d1_stop_on_the_leader_mid_ride_sets_the_squad_down) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const auto& all = w->entities().all();
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].raw_tag == 13 && all[i].alive &&
            all[i].gang >= 0 && all[i].driver_index1 == 0) {
            car = i;
            break;
        }
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    const int gang = all[car].gang;
    const int cc = all[car].fine_col, cr = all[car].fine_row;
    // A rival's HQ 40..120 cells off (driving_board_alight_round_trip's commute).
    int dest_c = -1, dest_r = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = cheb(gd.hq_col, gd.hq_row, cc, cr);
        if (d >= 40 && d <= 120) {
            dest_c = gd.hq_col;
            dest_r = gd.hq_row;
            break;
        }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    const std::size_t lead = spawn(*w, gang, 28, cc, cr);
    const std::size_t mem = spawn(*w, gang, 29, cc, cr);
    EXPECT(lead != SIZE_MAX && mem != SIZE_MAX);
    if (lead == SIZE_MAX || mem == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 2;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(lead, o);
    w->orders().form_squad(lead, {static_cast<std::uint32_t>(mem) + 1}, store_of(*w));
    int t = 0;
    while (!all[mem].aboard && t < 6000) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  member aboard after %d ticks (leader aboard %d)\n", t,
                all[lead].aboard ? 1 : 0);
    EXPECT(all[mem].aboard);
    EXPECT(all[lead].aboard);
    if (!all[mem].aboard) return;
    const std::uint32_t car1 = all[mem].vehicle_index1;
    EXPECT(car1 != 0 && car1 <= all.size());
    // The Stop on the leader, mid-ride: his queue empties, the member's next
    // tick takes him out of the squad, the journey drives on.
    w->orders().clear(lead);
    w->debug_run_ticks(4);
    EXPECT_EQ(all[mem].squad_leader1, 0u);
    EXPECT(all[mem].aboard);
    t = 0;
    while (w->driving().riding(lead) && t < 30000) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  car parked after %d more ticks\n", t);
    EXPECT(!w->driving().riding(lead));
    EXPECT(!all[lead].aboard);
    EXPECT(!all[mem].aboard);
    EXPECT(all[mem].on_map());
    EXPECT_EQ(all[mem].vehicle_index1, 0u);
    if (car1 != 0 && car1 <= all.size())
        EXPECT(cheb(all[mem].fine_col, all[mem].fine_row, all[car1 - 1].fine_col,
                    all[car1 - 1].fine_row) <= 3);
}

namespace {

// A civilian out on an errand walk the director issued: on the street, no
// order, a directed walk in flight.
std::size_t walking_civilian(goc::core::World& w, std::size_t from = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = from; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16 || !e.on_map()) continue;
        if (!w.movement().goto_active(i)) continue;
        if (!w.movement().walkable(e.fine_col, e.fine_row)) continue;
        const Cell* c = w.grid()->at(e.fine_col, e.fine_row);
        if (!c || c->type != 0) continue;
        const OrderQueue* q = w.orders().queue(i);
        if (!q || q->has_current()) continue;
        return i;
    }
    return SIZE_MAX;
}

}  // namespace

// ---- D5: the director's yield leaves an order's own walk alone ------------
// Retail's flee (0x5DBF30) empties the civilian's goal stack (0x5631B0: the
// errand's walk goals go), zeroes the errand machine's mode bits (order +0xC
// &= 0xFFFF83FF) and pushes the flee goal on top; nothing takes that goal off
// again but its own end. The recode's director cancelled whatever walk was
// live the first time it saw an order on the civilian - one tick after the
// order's executor had issued the flee walk, since a flee starts inside
// OrderSystem::tick and the director runs ahead of it.
GOC_TEST(rev2_d5_fleeing_civilian_keeps_his_walk_past_the_directors_yield) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1200);   // the stock civilians are out (bind's stagger)
    EntityStore& ents = store_of(*w);
    auto& mv = w->movement();
    auto& orders = w->orders();
    // A walking civilian with a clear run of eleven cells away from where
    // the threat will stand.
    static const int kDir[8][2] = {{1, 0}, {-1, 0}, {0, 1},  {0, -1},
                                   {1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
    std::size_t civ = SIZE_MAX;
    int tc = 0, tr = 0;
    for (std::size_t i = walking_civilian(*w); i != SIZE_MAX && civ == SIZE_MAX;
         i = walking_civilian(*w, i + 1)) {
        const Entity& e = ents.all()[i];
        for (const auto& d : kDir) {
            const int c = e.fine_col - d[0], r = e.fine_row - d[1];
            if (c < 0 || r < 0) continue;
            const Entity probe = loose_person(0, 16, -1, c, r);
            int dc = 0, dr = 0;
            orders.flee_dest(e, probe, dc, dr);
            if (cheb(dc, dr, e.fine_col, e.fine_row) < 11) continue;   // map edge
            if (!mv.walkable(dc, dr) || !mv.reachable(e.fine_col, e.fine_row, dc, dr))
                continue;
            civ = i;
            tc = c;
            tr = r;
            break;
        }
    }
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    ents.add(loose_person(0xEE300001u, 16, -1, tc, tr));   // nobody moves him
    const std::size_t thr = ents.size() - 1;
    const int c0 = ents.all()[civ].fine_col, r0 = ents.all()[civ].fine_row;
    // What OrderSystem::tick does with a queued under-fire notify: the flee
    // goal goes on at the top of the tick (tick_choreography), then the slot
    // loop's executor issues its walk.
    EXPECT(orders.start_flee(civ, thr, ents, mv));
    w->debug_tick_orders();
    EXPECT(orders.leg_active_of(civ));
    EXPECT(mv.goto_active(civ));
    // The director's next heavy tick sees the order for the first time.
    w->debug_run_ticks(4);
    EXPECT(mv.goto_active(civ));
    int t = 0;
    while (ents.all()[civ].flee_from1 != 0 && t < 8000) {
        w->debug_run_ticks(8);
        t += 8;
    }
    const Entity& e = ents.all()[civ];
    std::printf("  flee %s after %d ticks, %d cells from the start\n",
                e.flee_from1 == 0 ? "ended" : "STILL ON", t,
                cheb(e.fine_col, e.fine_row, c0, r0));
    EXPECT_EQ(e.flee_from1, 0u);
    EXPECT(goc::core::flee_far_enough(e, ents.all()[thr]));
}

// The other half: an order booked between ticks finds the errand walk still
// in flight, and that one is the director's to drop (retail's order install
// replaces the goal stack the errand's walk goals sat on).
GOC_TEST(rev2_d5_director_still_drops_its_own_errand_walk) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1200);
    const std::size_t civ = walking_civilian(*w);
    EXPECT(civ != SIZE_MAX);
    if (civ == SIZE_MAX) return;
    Order hold;
    hold.kind = OrderKind::Stand;
    hold.flags = goc::core::kOrderAutoIssued | goc::core::kOrderNoDistract;
    w->orders().assign(civ, hold);
    w->debug_run_ticks(4);
    EXPECT(!w->movement().goto_active(civ));
    const Entity at = w->entities().all()[civ];
    w->debug_run_ticks(60);
    EXPECT_EQ(w->entities().all()[civ].fine_col, at.fine_col);
    EXPECT_EQ(w->entities().all()[civ].fine_row, at.fine_row);
}

namespace {

// First active AI gang.
int ai_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

}  // namespace

// ---- C6: a rebase seeds the whole snapshot --------------------------------
// Retail keeps no session snapshot to lose: the campaign stories are the
// week's own press events (0x596640 walks event classes 15 and 17 into
// 0x59AD30 / 0x59B270), and the result story compares the winner with the
// incumbent the game state holds (0x599780), under the election-this-week
// flag. A load must therefore not turn a seated mayor or a running campaign
// into this week's news.
GOC_TEST(rev2_c6_rebase_seeds_the_mayor_and_campaign_snapshot) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& pol = w->politics();
    pol.mayor_gang = 2;          // seated for weeks
    pol.campaigning[1] = true;   // entered weeks ago
    pol.race_active = true;
    pol.race_by_death = false;
    NewsDigestFeed feed;
    feed.rebase(*w);             // the load
    feed.rollover(*w);           // a quiet week
    EXPECT(!feed.digest().mayor_new);
    EXPECT_EQ(static_cast<int>(feed.digest().camp_in), 0);
    EXPECT_EQ(static_cast<int>(feed.digest().camp_out), 0);
    EXPECT_EQ(feed.digest().race_begun, 0);
    // Loaded again; election day falls before the next rollover and the
    // sitting gang holds: re-elected, not a new mayor.
    feed.rebase(*w);
    pol.race_active = false;
    pol.campaigning[1] = false;
    feed.rollover(*w);
    EXPECT_EQ(feed.digest().election_result, 2);
    EXPECT(!feed.digest().mayor_new);
    // A change after the load is still a change.
    feed.rebase(*w);
    pol.mayor_gang = 3;
    pol.campaigning[0] = true;
    feed.rollover(*w);
    EXPECT(feed.digest().mayor_new);
    EXPECT_EQ(static_cast<int>(feed.digest().camp_in), 0x1);
}

// The same through a real save and load: the first paper after it.
GOC_TEST(rev2_c6_first_paper_after_a_load_carries_no_old_news) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang_of(*w);
    w->politics().mayor_gang = g;
    w->politics().race_active = true;
    w->politics().campaigning[static_cast<std::size_t>(g)] = true;
    // The remainder (GOCS v62): the save now carries the
    // donor's digest snapshot, so the donor's digest must have seen the mayor
    // and the campaign for this test's premise ("seated for weeks") to hold.
    // State poked in behind it is next week's news in the donor too, and the
    // loaded game prints what the donor would. (A pre-v62 file has no
    // snapshot and takes the load's rebase, as before.)
    w->rebase_news_digest();
    const std::string tmp = goctest::temp_fixture("goc_lane_r3_c6");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->politics().mayor_gang, g);
    EXPECT(w2->politics().campaigning[static_cast<std::size_t>(g)]);
    w2->debug_close_front_page();
    EXPECT(!w2->news_digest().mayor_new);
    EXPECT_EQ(static_cast<int>(w2->news_digest().camp_in), 0);
    EXPECT(w2->news_front_page().headline != "MOB BOSS RUNS FOR OFFICE");
    std::error_code ec;
    fs::remove(tmp, ec);
}

namespace {

// The meeting system alone (no movement: a member arrives when the test
// stands him on the anchor).
void pump_meetings(goc::core::World& w, int times) {
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (int i = 0; i < times; ++i)
        w.meetings().tick(store_of(w), w.orders(), w.movement(), gangs, w.grid(),
                          w.ticks_per_week());
}

void stand_at(Entity& e, std::uint16_t c, std::uint16_t r) {
    e.fine_col = c;
    e.fine_row = r;
}

}  // namespace

// ---- C10 (first item): a host index out of range ---------------------------
// A save can hand in any host index (the load-side check is another lane's);
// check_in indexed the entity vector with it.
GOC_TEST(rev2_c10_checkin_reads_an_out_of_range_host_as_none) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang_of(*w);
    const std::size_t hood = spawn(*w, g, 29, 100, 80);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    goc::core::DefaultRng rng(13);
    const std::uint32_t mid =
        w->meetings().create(g, /*host=*/0, {static_cast<std::uint32_t>(hood) + 1}, {},
                             store_of(*w), w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const auto bogus = static_cast<std::uint32_t>(all.size()) + 1000u;
    Meeting& m = const_cast<Meeting&>(w->meetings().meetings().back());
    m.host_index1 = bogus;
    stand_at(all[hood], m.anchor_col, m.anchor_row);
    pump_meetings(*w, 64);
    EXPECT(all[hood].crew_leader_index1 != bogus);
    EXPECT_EQ(all[hood].crew_leader_index1, 0u);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);   // the no-host arm
}

// ---- C8: a lost host -------------------------------------------------------
// Retail seats the host at check-in (0x5226D0 writes +0x68; the ctor
// 0x521F90 zeroes it and 0x522EA0's purge only unlinks list A), so a leader
// who dies on the way never hosted: the first arrival did, a lone hood by
// promotion. The recode names the host at creation and kept him after the
// purge: later arrivals joined a corpse and the orders handed over to him
// fell at finish().
GOC_TEST(rev2_c8_host_lost_en_route_is_succeeded_by_the_first_arrival) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang_of(*w);
    const std::size_t host = spawn(*w, g, 28, 100, 80);
    const std::size_t h1 = spawn(*w, g, 29, 100, 80);
    const std::size_t h2 = spawn(*w, g, 29, 100, 80);
    EXPECT(host != SIZE_MAX && h1 != SIZE_MAX && h2 != SIZE_MAX);
    if (host == SIZE_MAX || h1 == SIZE_MAX || h2 == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    const auto host1 = static_cast<std::uint32_t>(host) + 1;
    const auto h1_1 = static_cast<std::uint32_t>(h1) + 1;
    const auto h2_1 = static_cast<std::uint32_t>(h2) + 1;
    goc::core::DefaultRng rng(11);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;   // the week's job, planned for the leader
        c.unit_index1 = host1;
        c.order.kind = OrderKind::Explore;
        c.order.crew = 1;
        c.order.dest_col = all[host].fine_col;
        c.order.dest_row = all[host].fine_row;
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(g, host1, {h1_1, h2_1},
                                                   std::move(captured), store_of(*w),
                                                   w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const std::uint16_t ac = w->meetings().meetings().back().anchor_col;
    const std::uint16_t ar = w->meetings().meetings().back().anchor_row;
    // The first hood is at the rendezvous; the leader and the second hood
    // are still far off.
    stand_at(all[h1], ac, ar);
    stand_at(all[host], static_cast<std::uint16_t>(ac + 30), ar);
    stand_at(all[h2], static_cast<std::uint16_t>(ac + 30), ar);
    pump_meetings(*w, 32);
    EXPECT_EQ(w->meetings().meetings().size(), std::size_t{1});
    EXPECT_EQ(all[h1].crew_leader_index1, host1);
    // The leader dies on the way.
    all[host].alive = false;
    all[host].action = 13;
    pump_meetings(*w, 32);
    EXPECT_EQ(w->meetings().meetings().size(), std::size_t{1});
    if (w->meetings().meetings().size() != 1) return;
    EXPECT_EQ(w->meetings().meetings().back().host_index1, h1_1);
    EXPECT_EQ(static_cast<int>(all[h1].raw_tag), 28);
    EXPECT_EQ(all[h1].crew_leader_index1, 0u);
    // The second hood arrives: he joins the new host, not the corpse.
    stand_at(all[h2], ac, ar);
    pump_meetings(*w, 64);
    EXPECT_EQ(all[h2].crew_leader_index1, h1_1);
    EXPECT_EQ(w->meetings().meetings().size(), std::size_t{0});
    // The lost leader's job handed over with the crew.
    const OrderQueue* q = w->orders().queue(h1);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::Explore);
    EXPECT(w->meetings().releases >= 1);
}

// 0x5226D0 L170-179: every check-in first tests the host's life state
// (+0x24 & 0x38000000) and zeroes +0x68 when he is no longer alive; the
// arrival then takes the no-host arms. Here the host dies at the rendezvous.
GOC_TEST(rev2_c8_checkin_drops_a_host_who_died_at_the_rendezvous) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang_of(*w);
    const std::size_t host = spawn(*w, g, 28, 100, 80);
    const std::size_t hood = spawn(*w, g, 29, 100, 80);
    EXPECT(host != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    const auto host1 = static_cast<std::uint32_t>(host) + 1;
    goc::core::DefaultRng rng(12);
    const std::uint32_t mid =
        w->meetings().create(g, host1, {static_cast<std::uint32_t>(hood) + 1}, {},
                             store_of(*w), w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const std::uint16_t ac = w->meetings().meetings().back().anchor_col;
    const std::uint16_t ar = w->meetings().meetings().back().anchor_row;
    stand_at(all[host], ac, ar);
    stand_at(all[hood], static_cast<std::uint16_t>(ac + 30), ar);
    pump_meetings(*w, 32);
    EXPECT_EQ(w->meetings().meetings().size(), std::size_t{1});
    if (w->meetings().meetings().size() != 1) return;
    EXPECT_EQ(w->meetings().meetings().back().arrived.size(), std::size_t{1});
    all[host].alive = false;
    all[host].action = 13;
    const int promotions_before = w->meetings().promotions;
    stand_at(all[hood], ac, ar);
    pump_meetings(*w, 64);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
    EXPECT_EQ(all[hood].crew_leader_index1, 0u);
    EXPECT_EQ(w->meetings().promotions, promotions_before + 1);
}

namespace {

CrimeEvent crime_of(std::uint8_t type, std::uint32_t serial) {
    CrimeEvent c;
    c.serial = serial;
    c.order_type = type;
    c.col = 40;
    c.row = 40;
    return c;
}

}  // namespace

// ---- C9: REJECTED - the verdict lead has no photo subject in retail --------
// 0x5987A0 (the court-verdict story) writes the lead's headline (+0x3BE8)
// and subline (+0x3BEC) and nothing else; the arrest story 0x5983D0 is the
// one that also writes the photo subject (+0x3BCC = +15308, L138). The
// recode's verdict lead leaves subject_index1 at 0 and that is retail's shape.
GOC_TEST(rev2_c9_verdict_lead_carries_no_photo_subject) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t boss = w->designated_boss_index1(1);
    EXPECT(boss != 0);
    if (boss == 0) return;
    auto& jus = w->justice();
    CrimeEvent tax = crime_of(0x25, 9401);
    tax.suspects.push_back(boss);
    jus.crimes_mutable().push_back(tax);
    CourtCase cc;
    cc.state = 3;
    cc.verdict = 2;
    cc.crime_serial = 9401;
    jus.court_cases_mutable().push_back(cc);
    w->debug_close_front_page();
    EXPECT(w->news_front_page().headline == "MOBSTER CONVICTED!");
    EXPECT(w->news_front_page().subline.find(" SENT DOWN!") != std::string::npos);
    EXPECT_EQ(w->news_front_page().subject_index1, 0u);
}
