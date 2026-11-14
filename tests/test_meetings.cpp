// Week-order meeting/rendezvous tests (deep-RE 13 §1.2): check-in roster
// transfers (lone-hood PROMOTION, second-lieutenant DEMOTION with crew
// hand-over), captured-order release to the assembled crew, the crew-size
// order prune feeding the gang failure mask, and the week-order completion
// banking with the local-tolerance cut (Person_WeekOrderComplete 0x4C3AA0).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/meetings.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

// Park an entity on the nearest walkable cell to (c,r).
bool park_walkable(goc::core::World& w, goc::core::Entity& e, int c, int r) {
    auto& mv = w.movement();
    for (int rad = 0; rad <= 8; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (mv.walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    return true;
                }
            }
    return false;
}

// Stock scenes ship gang HOODS as roster data (sections 6-9), not placed
// entities — synthesize a walkable tag-29 hood for the meeting machine.
std::size_t spawn_hood(goc::core::World& w, int gang) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    goc::core::Entity e;
    e.id = 0xEE000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    if (!park_walkable(w, e, 100, 80)) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

// First active AI gang (the human gang gets no automatic week orders).
int ai_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human)
            return static_cast<int>(g);
    return 0;
}

// Pump ONLY the meeting system (no movement: members are pre-parked at the
// anchor, so check-in triggers on the distance test).
void pump_meetings(goc::core::World& w, int times) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (int i = 0; i < times; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid(),
                          w.ticks_per_week());
}

}  // namespace

// A booked week order on a LEADERLESS crew turns the first arriving hood
// into a lieutenant (0x5226D0 lone-hood arm), and the captured order is
// released to the crew when everyone checked in.
GOC_TEST(meetings_lone_hood_promotion_and_release) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());

    // Two hoods of one AI gang, parked together on a walkable cell.
    const int g = ai_gang_of(*w);
    const std::size_t h1 = spawn_hood(*w, g);
    const std::size_t h2 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX && h2 != SIZE_MAX);
    if (h1 == SIZE_MAX || h2 == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[h2].fine_col = all[h1].fine_col;
    all[h2].fine_row = all[h1].fine_row;

    goc::core::DefaultRng rng(5);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(h2) + 1;
        c.order.kind = goc::core::OrderKind::Explore;
        c.order.crew = 1;
        c.order.dest_col = all[h1].fine_col;
        c.order.dest_row = all[h1].fine_row;
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(
        g, /*host=*/0,
        {static_cast<std::uint32_t>(h1) + 1, static_cast<std::uint32_t>(h2) + 1},
        std::move(captured), ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    EXPECT_EQ(static_cast<int>(all[h1].week_order_mode),
              static_cast<int>(goc::core::kModeGoingToMeeting));

    // Park the members at the ACTUAL anchor (create may nudge it off the
    // carriageway, SG5-01) so check-in triggers on the distance test —
    // this test pins the roster transfer, not the walk.
    {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        for (std::size_t u : {h1, h2}) {
            all[u].fine_col = m.anchor_col;
            all[u].fine_row = m.anchor_row;
        }
    }
    // Members already stand at the anchor: check-ins + finish within the
    // staggered update budget.
    pump_meetings(*w, 64);
    EXPECT(w->meetings().promotions >= 1);   // first hood took the crew
    const bool one_leads = all[h1].raw_tag == 28 || all[h2].raw_tag == 28;
    EXPECT(one_leads);
    EXPECT_EQ(w->meetings().meetings().size(), 0u);   // finished + reaped
    // The captured order reached a crew member's queue.
    const auto* q1 = w->orders().queue(h1);
    const auto* q2 = w->orders().queue(h2);
    const bool released = (q1 && q1->has_current()) || (q2 && q2->has_current());
    EXPECT(released);
    EXPECT(w->meetings().releases >= 1);
    std::printf("  promotions=%d releases=%d (h1 tag %u, h2 tag %u)\n",
                w->meetings().promotions, w->meetings().releases,
                all[h1].raw_tag, all[h2].raw_tag);
}

// A SECOND lieutenant arriving at a hosted meeting is demoted to a hood and
// his crew transfers to the host (0x5226D0 kind-28 arm).
GOC_TEST(meetings_second_lieutenant_demoted_crew_handover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());

    // Three units of one AI gang: host lieutenant, rival lieutenant, and a
    // hood in the rival's crew.
    const int g = ai_gang_of(*w);
    const std::size_t host = spawn_hood(*w, g);
    const std::size_t rival = spawn_hood(*w, g);
    const std::size_t hood = spawn_hood(*w, g);
    EXPECT(host != SIZE_MAX && rival != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || rival == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[host].raw_tag = 28;
    all[rival].raw_tag = 28;
    all[hood].crew_leader_index1 = static_cast<std::uint32_t>(rival) + 1;
    for (std::size_t u : {rival, hood}) {
        all[u].fine_col = all[host].fine_col;
        all[u].fine_row = all[host].fine_row;
    }

    goc::core::DefaultRng rng(6);
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(host) + 1,
        {static_cast<std::uint32_t>(rival) + 1,
         static_cast<std::uint32_t>(hood) + 1},
        {}, ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    // Stand everyone at the ACTUAL anchor (create may nudge it clear of
    // the roadway) so check-in triggers on the distance test.
    {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        for (std::size_t u : {host, rival, hood}) {
            all[u].fine_col = m.anchor_col;
            all[u].fine_row = m.anchor_row;
        }
    }
    pump_meetings(*w, 64);

    EXPECT_EQ(all[rival].raw_tag, 29u);   // demoted back to a hood
    EXPECT_EQ(all[rival].crew_leader_index1,
              static_cast<std::uint32_t>(host) + 1);
    EXPECT_EQ(all[hood].crew_leader_index1,
              static_cast<std::uint32_t>(host) + 1);   // crew handed over
    EXPECT(w->meetings().demotions >= 1);
    std::printf("  demotions=%d handovers=%d\n", w->meetings().demotions,
                w->meetings().handovers);
}

// Orders whose crew requirement exceeds the assembled capacity are pruned
// at the finish (Meeting_Update step 2) and the failure mask learns the
// kind — the skill-targeted recruiting hook (03 §7.2).
GOC_TEST(meetings_crew_prune_feeds_failure_mask) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    goc::core::DefaultRng rng(7);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(h1) + 1;
        c.order.kind = goc::core::OrderKind::Kidnap;   // kind 0x14 = bit 20
        c.order.crew = 5;                              // > capacity (1)
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(
        g, /*host=*/0, {static_cast<std::uint32_t>(h1) + 1},
        std::move(captured), ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        all[h1].fine_col = m.anchor_col;
        all[h1].fine_row = m.anchor_row;
    }
    pump_meetings(*w, 64);

    const std::uint32_t mask = gangs[static_cast<std::size_t>(g)].failed_kinds;
    std::printf("  failure mask after prune: 0x%08x (expect bit 0x14)\n", mask);
    EXPECT((mask & (1u << 0x14)) != 0);
    // The pruned order was NOT released.
    const auto* q = w->orders().queue(h1);
    EXPECT(!(q && q->has_current() &&
             q->current()->kind == goc::core::OrderKind::Kidnap));
}

// Capacity semantics: Meeting_Update 0x522EA0 counts LIST A (members
// still en route) as crew — a watchdog finish with a slow walker must NOT
// prune an order the full group can staff (the straggler's job hands over
// to the host on release anyway).
GOC_TEST(meetings_capacity_counts_en_route_stragglers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t host = spawn_hood(*w, g);
    const std::size_t slow = spawn_hood(*w, g);
    EXPECT(host != SIZE_MAX && slow != SIZE_MAX);
    if (host == SIZE_MAX || slow == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[host].raw_tag = 28;
    all[slow].crew_leader_index1 = static_cast<std::uint32_t>(host) + 1;
    // Park the straggler far from the anchor (it will never arrive: this
    // test pumps ONLY the meeting system, no movement).
    park_walkable(*w, all[slow], 30, 20);
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    w->set_ticks_per_week(64);   // watchdog = max(60, tpw/4) = 60 ticks
    goc::core::DefaultRng rng(9);
    std::vector<goc::core::CapturedOrder> captured;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(host) + 1;
        c.order.kind = goc::core::OrderKind::CollectProtection;
        c.order.crew = 2;   // == full group (host + straggler)
        c.order.dest_col = all[host].fine_col;
        c.order.dest_row = all[host].fine_row;
        captured.push_back(c);
    }
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(host) + 1,
        {static_cast<std::uint32_t>(host) + 1,
         static_cast<std::uint32_t>(slow) + 1},
        std::move(captured), ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    // Stand the host at the ACTUAL anchor (create may nudge it off the
    // roadway) so he checks in; the straggler stays parked far away.
    {
        const goc::core::Meeting& m = w->meetings().meetings().back();
        all[host].fine_col = m.anchor_col;
        all[host].fine_row = m.anchor_row;
    }
    pump_meetings(*w, 200);   // straggler still walking -> watchdog finish

    EXPECT_EQ(w->meetings().meetings().size(), 0u);   // finished + reaped
    const std::uint32_t mask = gangs[static_cast<std::size_t>(g)].failed_kinds;
    EXPECT_EQ(mask & (1u << 0x07), 0u);   // crew-2 NOT pruned
    const auto* q = w->orders().queue(host);
    const bool released = q && q->has_current() &&
                          q->current()->kind ==
                              goc::core::OrderKind::CollectProtection;
    std::printf("  watchdog finish: released=%d mask=0x%08x\n",
                released ? 1 : 0, mask);
    EXPECT(released);
}

// Muster drafting: an AI lieutenant whose captured orders demand more
// heads than his crew carries drafts idle order-less hoods from sibling
// crews (team build) — the crew-4 kill order survives the
// meeting instead of being cancelled weekly.
GOC_TEST(muster_drafts_order_crew_from_roster) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = ai_gang_of(*w);

    // Synthetic two-crew roster: lieutenant A alone, lieutenant B with 3
    // idle hoods.
    const std::size_t ltA = spawn_hood(*w, g);
    const std::size_t ltB = spawn_hood(*w, g);
    const std::size_t h1 = spawn_hood(*w, g);
    const std::size_t h2 = spawn_hood(*w, g);
    const std::size_t h3 = spawn_hood(*w, g);
    EXPECT(ltA != SIZE_MAX && ltB != SIZE_MAX && h1 != SIZE_MAX &&
           h2 != SIZE_MAX && h3 != SIZE_MAX);
    if (h3 == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[ltA].raw_tag = 28;
    all[ltB].raw_tag = 28;
    for (std::size_t h : {h1, h2, h3})
        all[h].crew_leader_index1 = static_cast<std::uint32_t>(ltB) + 1;
    // Busy-out every OTHER idle unit of the gang (authored roster) so the
    // synthetic crews are the whole muster pool.
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == ltA || i == ltB || i == h1 || i == h2 || i == h3) continue;
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.gang != g) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 &&
            e.source_section != 0xFF)
            continue;
        goc::core::Order busy;
        busy.kind = goc::core::OrderKind::Stand;
        w->orders().assign(i, busy);
    }
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    // A crew-4 kill for lieutenant A (his crew is just himself).
    std::vector<goc::core::CapturedOrder> planned;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(ltA) + 1;
        c.order.kind = goc::core::OrderKind::KillPerson;
        c.order.crew = 4;
        c.order.target_index1 = static_cast<std::uint32_t>(ltB) + 1;
        planned.push_back(c);
    }
    w->muster_gang_orders(static_cast<std::size_t>(g), std::move(planned));

    // Lieutenant A's meeting formed with 4 heads (3 hoods drafted over).
    // The host slot latches at CHECK-IN (0x5226D0), so find the meeting by
    // membership: lieutenant A is summoned en route at creation.
    std::size_t crewA = 0;
    bool meeting_found = false;
    for (const goc::core::Meeting& m : w->meetings().meetings()) {
        const bool has_ltA =
            std::find(m.en_route.begin(), m.en_route.end(),
                      static_cast<std::uint32_t>(ltA) + 1) !=
                m.en_route.end() ||
            std::find(m.arrived.begin(), m.arrived.end(),
                      static_cast<std::uint32_t>(ltA) + 1) !=
                m.arrived.end();
        if (has_ltA) {
            meeting_found = true;
            crewA = m.en_route.size() + m.arrived.size();
        }
    }
    int drafted = 0;
    for (std::size_t h : {h1, h2, h3})
        if (all[h].crew_leader_index1 == static_cast<std::uint32_t>(ltA) + 1)
            ++drafted;
    std::printf("  meeting=%d crewA=%zu drafted=%d drops=%d\n",
                meeting_found ? 1 : 0, crewA, drafted,
                w->telemetry().wk_crew_drops);
    EXPECT(meeting_found);
    EXPECT_EQ(crewA, 4u);
    EXPECT_EQ(drafted, 3);
    EXPECT_EQ(w->telemetry().wk_crew_drops, 0);
    EXPECT_EQ(gangs[static_cast<std::size_t>(g)].failed_kinds &
                  (1u << 0x1A),
              0u);   // kill order NOT destroyed
}

// shortfall: a crew demand the whole roster cannot field destroys the
// order at the muster and latches the recruit flag (03 §6.1 step 6) —
// observable, not the old silent weekly meeting-prune loop.
GOC_TEST(muster_shortfall_drops_order_and_sets_recruit_flag) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = ai_gang_of(*w);

    const std::size_t ltA = spawn_hood(*w, g);
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(ltA != SIZE_MAX && h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[ltA].raw_tag = 28;
    all[h1].crew_leader_index1 = static_cast<std::uint32_t>(ltA) + 1;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == ltA || i == h1) continue;
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.gang != g) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31 &&
            e.source_section != 0xFF)
            continue;
        goc::core::Order busy;
        busy.kind = goc::core::OrderKind::Stand;
        w->orders().assign(i, busy);
    }
    gangs[static_cast<std::size_t>(g)].failed_kinds = 0;

    std::vector<goc::core::CapturedOrder> planned;
    {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(ltA) + 1;
        c.order.kind = goc::core::OrderKind::KillPerson;   // 0x1A
        c.order.crew = 4;   // roster caps at 2
        planned.push_back(c);
    }
    const int drops0 = w->telemetry().wk_crew_drops;
    w->muster_gang_orders(static_cast<std::size_t>(g), std::move(planned));

    const std::uint32_t mask = gangs[static_cast<std::size_t>(g)].failed_kinds;
    std::printf("  mask=0x%08x drops=%d meetings=%zu\n", mask,
                w->telemetry().wk_crew_drops - drops0,
                w->meetings().meetings().size());
    EXPECT((mask & (1u << 0x1A)) != 0);   // kill kind learned
    EXPECT((mask & (1u << 0x0F)) != 0);   // recruit-wave bit latched
    EXPECT(w->telemetry().wk_crew_drops > drops0);
    // The unstaffable order never entered a meeting nor a queue.
    for (const goc::core::Meeting& m : w->meetings().meetings())
        EXPECT(m.captured.empty());
    const auto* q = w->orders().queue(ltA);
    EXPECT(!(q && q->has_current() &&
             q->current()->kind == goc::core::OrderKind::KillPerson));
}

// SG5-01: musters gather OFF the carriageway. Retail crews cluster "on a
// sidewalk spot Monday morning" (the 0x60BAB0 rendezvous
// perturbation re-rolls until walkable) and retail cars drove through any
// crowd anyway; the recode's car-side hold turns an on-road muster into a
// lane wall (the round-5 8% journey-abort cluster at HQ-approach kerbs).
// Host parked ON a drivable lane cell -> the anchor must land on a
// walkable cell CLEAR of the roadway, every member GoTo must target one,
// and a member checked in while standing on the lane must be stepped off.
GOC_TEST(meetings_muster_anchors_clear_of_roadway) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& mv = w->movement();

    // A drivable-but-walkable road cell with pavement in reach (any
    // straight lane on the stock grid qualifies).
    int road_c = -1, road_r = -1;
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (!goc::core::TrafficSystem::drivable(&c)) continue;
        if (!mv.walkable(c.fine_col, c.fine_row)) continue;
        bool clear_near = false;
        for (int dy = -2; dy <= 2 && !clear_near; ++dy)
            for (int dx = -2; dx <= 2 && !clear_near; ++dx)
                if (mv.stand_clear_of_traffic(c.fine_col + dx,
                                              c.fine_row + dy))
                    clear_near = true;
        if (!clear_near) continue;
        road_c = c.fine_col;
        road_r = c.fine_row;
        break;
    }
    EXPECT(road_c >= 0);
    if (road_c < 0) return;

    const int g = ai_gang_of(*w);
    const std::size_t host = spawn_hood(*w, g);
    const std::size_t hood = spawn_hood(*w, g);
    EXPECT(host != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[host].raw_tag = 28;
    for (std::size_t u : {host, hood}) {
        all[u].fine_col = static_cast<std::uint16_t>(road_c);
        all[u].fine_row = static_cast<std::uint16_t>(road_r);
        all[u].sub_x = 48;
        all[u].sub_y = 48;
    }

    goc::core::DefaultRng rng(11);
    const std::uint32_t mid = w->meetings().create(
        g, static_cast<std::uint32_t>(host) + 1,
        {static_cast<std::uint32_t>(host) + 1,
         static_cast<std::uint32_t>(hood) + 1},
        {}, ents, w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;

    const goc::core::Meeting& m = w->meetings().meetings().back();
    std::printf("  host on lane (%d,%d) -> anchor (%u,%u) clear=%d\n",
                road_c, road_r, m.anchor_col, m.anchor_row,
                mv.stand_clear_of_traffic(m.anchor_col, m.anchor_row) ? 1
                                                                      : 0);
    EXPECT(mv.stand_clear_of_traffic(m.anchor_col, m.anchor_row));
    // Every summoned member walks to a stand-clear spot (the ±1 scatter
    // may not seat anyone back on the asphalt).
    for (std::size_t u : {host, hood}) {
        const auto* q = w->orders().queue(u);
        EXPECT(q && q->has_current());
        if (q && q->has_current()) {
            EXPECT(mv.stand_clear_of_traffic(q->current()->dest_col,
                                             q->current()->dest_row));
        }
    }
    // Check-in off the asphalt: park the hood back ON the lane cell and
    // let the meeting pump check it in — the arrival must step clear.
    all[hood].fine_col = static_cast<std::uint16_t>(road_c);
    all[hood].fine_row = static_cast<std::uint16_t>(road_r);
    all[host].fine_col = m.anchor_col;
    all[host].fine_row = m.anchor_row;
    // Both within cheb 1 of the anchor? The hood may be farther — force
    // the distance gate by anchoring it beside the anchor's cell instead:
    // the pump checks in on d <= 1 of the ANCHOR.
    if (std::max(std::abs(static_cast<int>(all[hood].fine_col) -
                          static_cast<int>(m.anchor_col)),
                 std::abs(static_cast<int>(all[hood].fine_row) -
                          static_cast<int>(m.anchor_row))) > 1) {
        // The lane cell is not adjacent to the anchor: stand the hood on
        // the nearest drivable cell within cheb 1 of the anchor if one
        // exists, else skip the check-in half (anchor half already pinned).
        bool placed = false;
        for (int dy = -1; dy <= 1 && !placed; ++dy)
            for (int dx = -1; dx <= 1 && !placed; ++dx) {
                const int cc = static_cast<int>(m.anchor_col) + dx;
                const int rr = static_cast<int>(m.anchor_row) + dy;
                const goc::core::Cell* cell = w->grid()->at(
                    static_cast<std::uint32_t>(cc),
                    static_cast<std::uint32_t>(rr));
                if (goc::core::TrafficSystem::drivable(cell) &&
                    mv.walkable(cc, rr)) {
                    all[hood].fine_col = static_cast<std::uint16_t>(cc);
                    all[hood].fine_row = static_cast<std::uint16_t>(rr);
                    placed = true;
                }
            }
        if (!placed) {
            std::printf("  (no lane cell adjacent to the anchor: check-in "
                        "leg skipped)\n");
            return;
        }
    }
    pump_meetings(*w, 64);
    EXPECT(mv.stand_clear_of_traffic(all[hood].fine_col,
                                     all[hood].fine_row));
    std::printf("  checked-in hood stands at (%u,%u) clear=%d\n",
                all[hood].fine_col, all[hood].fine_row,
                mv.stand_clear_of_traffic(all[hood].fine_col,
                                          all[hood].fine_row)
                    ? 1
                    : 0);
}

// Week-order completion banks the carried take into the gang treasury +
// weekly income lane. RE-PINNED (was
// meetings_bank_income_with_tolerance_cut, which pinned an ungated
// cell-attitude cut — "street default tolerance 128 = half"): retail
// 0x4C3AA0 cuts only a disgruntled AND underpaid member, so a content hood
// (loyalty 200) banks the WHOLE till.
GOC_TEST(meetings_bank_income_full_take_when_content) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());

    const int g = ai_gang_of(*w);
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();

    w->orders().clear(h1);
    all[h1].till = 500;
    all[h1].week_order_mode = goc::core::kModeInWeekOrder;
    const std::int64_t cash0 = gangs[static_cast<std::size_t>(g)].cash;
    const std::int64_t lane0 =
        gangs[static_cast<std::size_t>(g)].ledger.legal_income;
    pump_meetings(*w, 4);

    const std::int64_t banked = gangs[static_cast<std::size_t>(g)].cash - cash0;
    std::printf("  banked %lld of 500 (content member: no cut)\n",
                static_cast<long long>(banked));
    EXPECT_EQ(banked, 500);   // No cut off a content member
    EXPECT_EQ(all[h1].till, 0);
    EXPECT_EQ(all[h1].skim_kept, 0);
    EXPECT_EQ(static_cast<int>(all[h1].week_order_mode),
              static_cast<int>(goc::core::kModeNormal));
    // Remainder re-pin: the lane follows the HOME cell
    // type (2 illegal / 3-9 legal); a runtime hire has no authored home, so
    // the take banks as cash with no lane (retail home (0,0) = a road).
    EXPECT_EQ(gangs[static_cast<std::size_t>(g)].ledger.legal_income - lane0,
              0);
}

// The 0x4C3AA0 cut gate, arm by arm (@0x4C3C4A..0x4C3D29). The
// member's OWN attitude decides (proxy hostility - fear := 128 - loyalty
// until person channels land), never the cell he stands on:
//  (a) disgruntled (loyalty 0 -> d 128 > 64) AND underpaid (last pay
//      ladder short of full): cut = Resistance (d+256)>>1 = 192 * till >> 8
//      lands in his +0x13C box, the gang banks the rest;
//  (b) disgruntled but PAID: the store is skipped, +0x13C keeps its value
//      (here a 50 remit skim) and THAT comes off the till;
//  (c) content (loyalty 200), underpaid, on a maximally hostile cell:
//      +0x13C = 0, the whole till banks;
//  (d) content with an EMPTY till: the gate still runs and zeroes the box.
GOC_TEST(meetings_bank_cut_flow3_disgruntled_and_underpaid) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = ai_gang_of(*w);
    auto& gd = gangs[static_cast<std::size_t>(g)];
    const std::size_t h1 = spawn_hood(*w, g);
    EXPECT(h1 != SIZE_MAX);
    if (h1 == SIZE_MAX) return;
    auto& all = ents.all_mutable();

    struct Arm {
        const char* name;
        std::uint8_t loyalty;
        std::uint8_t pay_level;
        std::int32_t till;
        std::int32_t box_before;   // +0x13C going in
        std::int64_t expect_take;
        std::int32_t expect_box;
    };
    const Arm arms[4] = {
        {"disgruntled+underpaid", 0, 1, 500, 0, 500 - 375, 375},
        {"disgruntled+paid (box kept)", 0, 2, 400, 50, 350, 50},
        {"content+underpaid", 200, 0, 300, 77, 300, 0},
        // The gate runs on an EMPTY till too (no early-out in 0x4C3AA0).
        {"content, empty till", 200, 2, 0, 9, 0, 0},
    };
    for (const Arm& a : arms) {
        auto& p = all[h1];
        w->orders().clear(h1);
        p.loyalty = a.loyalty;
        // Remainder re-pin: d = his own hostility[g] - fear[g] (the
        // pair), no longer 128 - loyalty — the arm's loyalty maps to
        // the same d (0 -> 128, 200 -> -72).
        {
            const int d = 128 - static_cast<int>(a.loyalty);
            const auto gi = static_cast<std::size_t>(g);
            p.attitude_fear[gi] = 127;
            p.attitude_hostility[gi] = static_cast<std::uint8_t>(127 + d);
        }
        p.till = a.till;
        p.skim_kept = a.box_before;
        p.week_order_mode = goc::core::kModeInWeekOrder;
        gd.ledger.pay_level = a.pay_level;
        // Re-pin: underpaid is the member's own
        // +0x7E < +0x9A, not the gang pay ladder — the arm's short ladder
        // becomes a demand one dollar over his wage.
        p.wage_demand = static_cast<std::uint16_t>(
            a.pay_level < 2 ? p.paid_wage() + 1 : 0);
        if (auto* c = const_cast<goc::core::CityGrid*>(w->grid())
                          ->at_mutable(p.fine_col, p.fine_row)) {
            // The old port's input: irrelevant now.
            c->occ_hostility[static_cast<std::size_t>(g)] = 255;
            c->occ_fear[static_cast<std::size_t>(g)] = 0;
        }
        const std::int64_t cash0 = gd.cash;
        const std::int64_t lane0 = gd.ledger.legal_income;
        pump_meetings(*w, 4);
        const std::int64_t take = gd.cash - cash0;
        std::printf("  %s: banked %lld of %d, box %d\n", a.name,
                    static_cast<long long>(take), a.till, p.skim_kept);
        EXPECT_EQ(take, a.expect_take);
        EXPECT_EQ(gd.ledger.legal_income - lane0, 0);   // homeless: no lane
        EXPECT_EQ(p.skim_kept, a.expect_box);
        EXPECT_EQ(p.till, 0);
        EXPECT_EQ(static_cast<int>(p.week_order_mode),
                  static_cast<int>(goc::core::kModeNormal));
    }
}
