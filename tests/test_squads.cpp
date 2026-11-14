//  crew and group squad orders. The squad assembly member loop (0x48FF60
//  @0x491305:
// leader +0x114 list, member +0xBC backref), the member clone (0x4D7B90),
// the gathered predicate (gangster vt+0xD0 = 0x4C5F70), the leader's
// wait-forever Stop release (0x4C3DD0 case 1), the squad muscle sum
// (0x4DE030 v24), the danger check (0x4DD1B0) and the GOCS v40 ladder.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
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

std::vector<char> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

int rival_of(const goc::core::World& w, int me) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (static_cast<int>(g) != me && w.gangs()[g].active)
            return static_cast<int>(g);
    return me == 0 ? 1 : 0;
}

// A synthetic walkable person of gang g near (c, r) (the stock scenes ship
// hoods as roster data; the meeting tests use the same idiom).
std::size_t spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity e;
    e.id = 0xEE100000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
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

int cheb(const Entity& a, const Entity& b) {
    return std::max(std::abs(static_cast<int>(a.fine_col) - b.fine_col),
                    std::abs(static_cast<int>(a.fine_row) - b.fine_row));
}

// A walkable cell ~d cells east of e (for a GoTo leg).
bool walkable_near(goc::core::World& w, const Entity& e, int d, int& oc, int& orow) {
    for (int dc = d; dc >= d - 4; --dc)
        for (int dr = -3; dr <= 3; ++dr)
            if (w.movement().walkable(e.fine_col + dc, e.fine_row + dr)) {
                oc = e.fine_col + dc;
                orow = e.fine_row + dr;
                return true;
            }
    return false;
}

}  // namespace

// 0x48FF60 + 0x4D7B90 + 0x4C5F70 + 0x4C3DD0: a crew-3 order holds its
// leader on the wait-forever Stop while the cloned members walk to him;
// each arrival parks on a kind-4 Stop (order kind 4, goal type
// 1, +10 = 1, on the leader's cell); the last park releases the leader, who
// then runs the order with the squad in tow; the completion (0x4C5D70)
// hands the members back.
GOC_TEST(sweep13_squad_gathers_then_releases_the_leader) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const std::size_t lead = spawn(*w, g, 28, 100, 80);
    EXPECT(lead != SIZE_MAX);
    if (lead == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t m1 = spawn(*w, g, 29, all[lead].fine_col + 5, all[lead].fine_row);
    const std::size_t m2 = spawn(*w, g, 29, all[lead].fine_col, all[lead].fine_row + 4);
    EXPECT(m1 != SIZE_MAX && m2 != SIZE_MAX);
    if (m1 == SIZE_MAX || m2 == SIZE_MAX) return;
    auto& all2 = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int dc = 0, dr = 0;
    EXPECT(walkable_near(*w, all2[lead], 12, dc, dr));

    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 3;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().assign(lead, o);
    w->orders().form_squad(lead,
                           {static_cast<std::uint32_t>(m1) + 1,
                            static_cast<std::uint32_t>(m2) + 1},
                           const_cast<goc::core::EntityStore&>(w->entities()));
    const Entity& L = w->entities().all()[lead];
    EXPECT_EQ(L.squad.size(), 2u);
    EXPECT_EQ(w->entities().all()[m1].squad_leader1,
              static_cast<std::uint32_t>(lead) + 1);
    // The 0x4D7B90 clone: the member carries the leader's order (kind kept
    // while walking - "members still walking show kind 1").
    const auto* q1 = w->orders().queue(m1);
    EXPECT(q1 && q1->has_current());
    if (q1 && q1->has_current()) EXPECT(q1->current()->kind == OrderKind::GoTo);
    EXPECT(!w->orders().squad_gathered(L));

    const std::uint16_t c0 = L.fine_col, r0 = L.fine_row;
    w->debug_run_ticks(4);
    // Held on the wait-forever Stop while the squad walks in.
    if (!w->entities().all()[lead].squad_released) {
        EXPECT_EQ(w->entities().all()[lead].fine_col, c0);
        EXPECT_EQ(w->entities().all()[lead].fine_row, r0);
    }
    int t = 0;
    while (!w->entities().all()[lead].squad_released && t < 4000) {
        w->debug_run_ticks(10);
        t += 10;
    }
    EXPECT(w->entities().all()[lead].squad_released);
    // Up to the release the leader never left his spot.
    for (std::size_t m : {m1, m2}) {
        const auto* q = w->orders().queue(m);
        EXPECT(q && q->has_current());
        if (q && q->has_current()) {
            // Parked (kind 4) on the leader, or already riding along.
            EXPECT(cheb(w->entities().all()[m], w->entities().all()[lead]) <= 2);
        }
    }
    std::printf("  squad gathered after %d ticks\n", t);
    // The leader runs the order to completion; the squad is handed back.
    t = 0;
    while (w->orders().queue(lead)->has_current() && t < 6000) {
        w->debug_run_ticks(10);
        t += 10;
    }
    EXPECT(!w->orders().queue(lead)->has_current());
    w->debug_run_ticks(4);
    for (std::size_t m : {m1, m2}) {
        EXPECT_EQ(w->entities().all()[m].squad_leader1, 0u);
        const auto* q = w->orders().queue(m);
        EXPECT(!(q && q->has_current()));
    }
}

// 0x4C5F70 exact: a member with no order or a kind-4 order counts as
// gathered; any other order needs a parked Stop top goal (the recode's
// walking clone never qualifies).
GOC_TEST(sweep13_gathered_predicate_rows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const std::size_t lead = spawn(*w, g, 28, 100, 80);
    const std::size_t m1 = spawn(*w, g, 29, 104, 80);
    EXPECT(lead != SIZE_MAX && m1 != SIZE_MAX);
    if (lead == SIZE_MAX || m1 == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    Order o;
    o.kind = OrderKind::Explore;
    o.crew = 2;
    o.dest_col = ents.all()[lead].fine_col;
    o.dest_row = ents.all()[lead].fine_row;
    w->orders().assign(lead, o);
    w->orders().form_squad(lead, {static_cast<std::uint32_t>(m1) + 1}, ents);
    EXPECT(!w->orders().squad_gathered(ents.all()[lead]));   // walking clone
    Order park;
    park.kind = OrderKind::Stand;
    park.flags = goc::core::kOrderAutoIssued;
    w->orders().clear(m1);
    w->orders().assign(m1, park);
    EXPECT(w->orders().squad_gathered(ents.all()[lead]));    // kind 4
    w->orders().clear(m1);
    EXPECT(w->orders().squad_gathered(ents.all()[lead]));    // no order
}

// 0x4DE030 v24: the intimidate muscle is the actor's +0xB2 plus every
// squad member's (@0x4DE0FA..0x4DE107).
GOC_TEST(sweep13_squad_intimidation_sum) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const std::size_t lead = spawn(*w, g, 28, 100, 80);
    const std::size_t m1 = spawn(*w, g, 29, 101, 80);
    const std::size_t m2 = spawn(*w, g, 29, 102, 80);
    EXPECT(lead != SIZE_MAX && m1 != SIZE_MAX && m2 != SIZE_MAX);
    if (lead == SIZE_MAX || m1 == SIZE_MAX || m2 == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    all[lead].intimidation = 40;
    all[m1].intimidation = 25;
    all[m2].intimidation = 7;
    EXPECT_EQ(goc::core::OrderSystem::squad_intimidation(all[lead], ents), 40);
    Order o;
    o.kind = OrderKind::IntimidatePerson;
    o.crew = 3;
    w->orders().assign(lead, o);
    w->orders().form_squad(lead,
                           {static_cast<std::uint32_t>(m1) + 1,
                            static_cast<std::uint32_t>(m2) + 1},
                           ents);
    EXPECT_EQ(goc::core::OrderSystem::squad_intimidation(ents.all()[lead], ents), 72);
    ents.all_mutable()[m2].alive = false;   // a dead member adds nothing
    EXPECT_EQ(goc::core::OrderSystem::squad_intimidation(ents.all()[lead], ents), 65);
}

// 0x4DD1B0: a rival made man at the goal cell is danger iff the squad is
// known to his gang, he is known to mine and my stance toward his gang is
// above Peace (> 1); tier-2 kinds (byte_79D538 == 2) and AGGRESSIVE bit1
// override.
GOC_TEST(sweep13_danger_check_4dd1b0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const int r = rival_of(*w, g);
    const std::size_t me = spawn(*w, g, 29, 100, 80);
    const std::size_t them = spawn(*w, r, 29, 110, 80);
    EXPECT(me != SIZE_MAX && them != SIZE_MAX);
    if (me == SIZE_MAX || them == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[static_cast<std::size_t>(g)].stance[static_cast<std::size_t>(r)] =
        goc::core::kStanceWar;
    all[me].identity_known_mask = static_cast<std::uint8_t>(1u << r);
    all[them].identity_known_mask = static_cast<std::uint8_t>(1u << g);
    w->debug_tick_orders();   // binds the order world context (gangs)
    Order o;
    o.kind = OrderKind::IntimidatePerson;   // tier 1
    const std::uint16_t c = all[them].fine_col, rr = all[them].fine_row;
    EXPECT(!w->orders().squad_proceeds(all[me], o, c, rr, ents));
    Order agg = o;
    agg.flags = goc::core::kOrderAggressive;
    EXPECT(w->orders().squad_proceeds(all[me], agg, c, rr, ents));
    Order kill = o;
    kill.kind = OrderKind::KillPerson;      // tier 2
    EXPECT(w->orders().squad_proceeds(all[me], kill, c, rr, ents));
    gangs[static_cast<std::size_t>(g)].stance[static_cast<std::size_t>(r)] =
        goc::core::kStancePeace;
    EXPECT(w->orders().squad_proceeds(all[me], o, c, rr, ents));
    gangs[static_cast<std::size_t>(g)].stance[static_cast<std::size_t>(r)] =
        goc::core::kStanceCeaseFire;        // 2 > 1: danger again
    EXPECT(!w->orders().squad_proceeds(all[me], o, c, rr, ents));
    all[me].identity_known_mask = 0;        // they don't know my squad
    EXPECT(w->orders().squad_proceeds(all[me], o, c, rr, ents));
    EXPECT_EQ(goc::core::OrderSystem::order_tier(OrderKind::ExtortBusiness), 1);
    EXPECT_EQ(goc::core::OrderSystem::order_tier(OrderKind::Kidnap), 2);
    EXPECT_EQ(goc::core::OrderSystem::order_tier(OrderKind::GoTo), 0);
}

// ---- GOCS v40 ladder: (a) squads -------------------------
GOC_TEST(savestate_v40_sweep13_squad_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const std::size_t lead = spawn(*w, g, 28, 100, 80);
    const std::size_t m1 = spawn(*w, g, 29, 101, 80);
    EXPECT(lead != SIZE_MAX && m1 != SIZE_MAX);
    if (lead == SIZE_MAX || m1 == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 2;
    o.dest_col = ents.all()[lead].fine_col;
    o.dest_row = ents.all()[lead].fine_row;
    w->orders().assign(lead, o);
    w->orders().form_squad(lead, {static_cast<std::uint32_t>(m1) + 1}, ents);
    ents.all_mutable()[lead].squad_released = true;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v40_b2");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e39 = 0, e40 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v39") e39 = end;
            if (name == "v40") e40 = end;
        }
        EXPECT(e39 > 0 && e39 < e40 && e40 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        if (lead < w2->entities().all().size()) {
            const Entity& L = w2->entities().all()[lead];
            EXPECT_EQ(L.squad.size(), 1u);
            if (!L.squad.empty())
                EXPECT_EQ(L.squad[0], static_cast<std::uint32_t>(m1) + 1);
            EXPECT(L.squad_released);
            EXPECT_EQ(w2->entities().all()[m1].squad_leader1,
                      static_cast<std::uint32_t>(lead) + 1);
        }
    }
    EXPECT(restamp(tmp, 39));   // a v39 file: no squads
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (const Entity& e : w3->entities().all()) {
            EXPECT(e.squad.empty());
            EXPECT_EQ(e.squad_leader1, 0u);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
