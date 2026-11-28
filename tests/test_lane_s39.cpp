// (2026-11-18): the AI's free pool grows (AI-HIRE), the weekly reset's walk order
// Task 6's one plant a kind and g3's HQ door.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool s39_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s39_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int s39_env_int(const char* name, int def) {
#ifdef _MSC_VER
    char buf[16];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
    return def;
#else
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
#endif
}

}  // namespace

// Probe (GOC_S39_PROBE=1; GOC_S39_CHARGEN=1 wires the Character Generation table; GOC_S39_WEEKS,
// default 6): at each rollover, each AI gang's free men, its +0x27C list and its members, and
// the free tag-29 men of the reserve by source and top stat.
GOC_TEST(s39_probe_ai_free_pool_by_week) {
    if (s39_env_int("GOC_S39_PROBE", 0) == 0) { std::printf("  (skipped: GOC_S39_PROBE unset)\n"); return; }
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    if (s39_env_int("GOC_S39_CHARGEN", 0) != 0) wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    const int weeks = s39_env_int("GOC_S39_WEEKS", 6);
    int guard = 0;
    for (int wk = 0; wk <= weeks; ++wk) {
        while (w->week() < static_cast<std::uint32_t>(wk) && ++guard < 400000) w->advance(0.25);
        const auto& all = w->entities().all();
        std::printf("  wk %u:", w->week());
        for (int g = 1; g <= 3; ++g) {
            int members = 0, free_men = 0;
            for (const Entity& e : all) {
                if (e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
                ++members;
                if (e.raw_tag == 29 && e.crew_leader_index1 == 0) ++free_men;
            }
            std::printf(" g%d mem %d hoods %d list %zu;", g, members, free_men,
                        w->recruit_list(static_cast<std::size_t>(g)).size());
        }
        int res = 0, res_hi = 0, res_src5 = 0, res_mint = 0, mint_hi = 0;
        for (const std::uint32_t i1 : w->reserve_list()) {
            if (i1 == 0 || i1 > all.size()) continue;
            const Entity& e = all[i1 - 1];
            if (!e.alive || e.raw_tag != 29 || e.gang >= 0) continue;
            ++res;
            const bool hi = goc::core::person_stat_top(e) > 70;
            res_hi += hi;
            if (e.source_section == 0xFE) { ++res_mint; mint_hi += hi; } else { ++res_src5; }
        }
        std::printf(" | reserve hoods %d (top>70 %d), file %d, minted %d (top>70 %d)\n", res,
                    res_hi, res_src5, res_mint, mint_hi);
    }
}

// AI-HIRE (b.5, C18.5, S39): the supply 0x661160 mints its hoods through 0x6F1BE0 ->
// 0x4F2730, which draws the ten skills from the Character Generation table (0..63 in the stock
// file); retail always has the table loaded and the app wires it in Session::inject_tables. A
// set-up with no table wired keeps the Entity's 128 on every skill of a minted hood, so his top
// (max(Int / 4, best skill), 0x6F9620) reads 128 and every Recruit sweep refuses him at
// 0x4CF0A0 L600-L604 ((40 + the recruiter's Int) / 4, 70-73 for the quota heads): s2's set-up
// had none, and its AI free pool stopped growing from week 1 (S34b.5). With the table, the
// week-1 mints all pass that gate.
GOC_TEST(s39_minted_hoods_pass_the_recruit_top_gate_with_the_table) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_chargen_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    int guard = 0;
    while (w->week() < 1 && ++guard < 400000) w->advance(0.25);
    int minted = 0, over = 0, top_max = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || e.source_section != 0xFE || e.raw_tag != 29) continue;
        ++minted;
        const int top = goc::core::person_stat_top(e);
        top_max = std::max(top_max, top);
        for (const std::uint8_t s : e.hood_skills()) over += s > 63 ? 1 : 0;
    }
    std::printf("  minted hoods %d, skills over 63 %d, top max %d\n", minted, over, top_max);
    EXPECT(minted > 0);
    EXPECT_EQ(over, 0);
    EXPECT(top_max <= 63);
    EXPECT(top_max <= (40 + 243) / 4);   // under the quota heads' gate (Constants[135] 40)
}

// 0x6CFB30 resets the pool +0x13C (L936-L977) before the
// lieutenants on +0xFC, each of whom resets his own men (0x48E140 L302-L327) before himself.
// So a crew man who walks out costs the pool men (already walked) nothing this week, where
// the store's index order walked him first: his release's toll (0x6D87A0 L38-L39, -2 to
// every list person) put a pool man of 17 under 16 before his leave test (0x460300 L201).
GOC_TEST(s39_reset_walks_the_pool_before_the_crews) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> pool;
    std::size_t head = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.custody) continue;
        if (e.raw_tag == 29 && e.source_section == 6 && e.wage > 0 && e.crew_leader_index1 == 0)
            pool.push_back(i);
        if (e.raw_tag == 28 && e.source_section != 15 && head == all.size()) {
            bool posted = false;   // a cell's runner is a +0x1BC man, not a lieutenant
            for (const Cell& c : w->grid()->cells()) posted = posted || c.runner_entity == i + 1;
            if (!posted) head = i;
        }
    }
    EXPECT(pool.size() >= 2);
    EXPECT(head < all.size());
    if (pool.size() < 2 || head >= all.size()) return;
    const std::size_t crew = pool[0], victim = pool[1];   // crew's index is the lower
    const auto plain = [](Entity& e, int wage, int demand, int loyalty) {
        e.intelligence = 0;
        e.stealth = e.intimidation = e.firearms = e.business = e.organisation = 0;
        e.skills_aux = {0, 0, 0, 0, 0};
        e.attitude_hostility[0] = 0;
        e.attitude_fear[0] = 0;
        e.arrested = false;
        e.wage = static_cast<std::uint16_t>(wage);
        e.wage_demand = static_cast<std::uint16_t>(demand);
        e.loyalty = static_cast<std::uint8_t>(loyalty);
    };
    plain(all[crew], 600, 600, 128);
    all[crew].crew_leader_index1 = static_cast<std::uint32_t>(head + 1);
    all[crew].leaving = true;                 // 0x4CF0A0 L348: he walks out at this reset
    plain(all[victim], 100, 115, 17);         // short by 15: a step of 0
    const std::vector<std::size_t> order = w->weekly_reset_order(0);
    const auto pos = [&](std::size_t i) {
        return std::find(order.begin(), order.end(), i) - order.begin();
    };
    EXPECT(pos(victim) < pos(crew));
    EXPECT(pos(crew) < pos(head));
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[crew].gang, -1);                               // he walked out
    EXPECT_EQ(all[victim].gang, 0);                              // walked before the toll
    EXPECT_EQ(static_cast<int>(all[victim].loyalty), 15);        // 17, the step 0, then -2
}

// S39 (.2): a man walking out of g3's HQ (82,67) steps first onto (80,67), the
// door point of the door scan 0x6071E0 that the route entry 0x564060 runs on a start inside a
// building (@0x5640E4): the HQ, a type-2 premises at a block centre, links to its front tile
// (81,67) (+0x56 / +0x58), whose west door opens onto (80,67). C18.2: 24 of 24 departures from (81,67) straight onto (80,67). The
// recode's walk left by the first walkable cell of its radius-2 ring, (80,65).
GOC_TEST(s39_g3_men_leave_the_hq_by_its_door) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto& gd = w->gangs()[3];
    EXPECT_EQ(gd.hq_col, 82);
    EXPECT_EQ(gd.hq_row, 67);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 4; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == 3 && e.raw_tag == 29 &&
            e.on_map())
            men.push_back(i);
    }
    EXPECT_EQ(men.size(), 4u);
    // Ends north, south, east and west of the HQ, so each man's route leaves by the door.
    const int ends[4][2] = {{80, 74}, {85, 65}, {89, 65}, {79, 64}};
    for (std::size_t k = 0; k < men.size(); ++k) {
        const std::size_t i = men[k];
        w->orders().clear(i);
        w->movement().cancel_goto(i);
        all[i].fine_col = static_cast<std::uint16_t>(gd.hq_col);
        all[i].fine_row = static_cast<std::uint16_t>(gd.hq_row);
        all[i].sub_x = 48;
        all[i].sub_y = 48;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        o.dest_col = static_cast<std::uint16_t>(ends[k][0]);
        o.dest_row = static_cast<std::uint16_t>(ends[k][1]);
        w->orders().assign(i, o);
    }
    std::vector<std::pair<int, int>> first(men.size(), {-1, -1});
    for (int t = 0; t < 400; ++t) {
        w->advance(w->scheduler().tick_seconds());
        for (std::size_t k = 0; k < men.size(); ++k) {
            const Entity& e = w->entities().all()[men[k]];
            if (first[k].first < 0 && w->movement().walkable(e.fine_col, e.fine_row))
                first[k] = {e.fine_col, e.fine_row};
        }
    }
    for (std::size_t k = 0; k < men.size(); ++k) {
        std::printf("  man %zu: first cell outside (%d,%d)\n", men[k], first[k].first,
                    first[k].second);
        EXPECT_EQ(first[k].first, 80);
        EXPECT_EQ(first[k].second, 67);
    }
}

// Reader (GOC_S39_BLOCKS=1; GOC_S39_STREAMS, default 3; GOC_S39_WEEKS, default 14): the idle
// game of Q1's idle reader (the app's tables, week 24000, scenario byte 0, speed 4), each AI
// gang's claimed blocks and the human's cash at weeks 5 / 10 / 14, streams burning 11 * k.
// For (retail's g1 holds 50 blocks at week 10) and.
GOC_TEST(s39_read_idle_blocks_by_gang) {
    if (s39_env_int("GOC_S39_BLOCKS", 0) == 0) { std::printf("  (skipped: GOC_S39_BLOCKS unset)\n"); return; }
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int streams = std::max(1, s39_env_int("GOC_S39_STREAMS", 3));
    const int weeks = std::max(1, s39_env_int("GOC_S39_WEEKS", 14));
    for (int k = 0; k < streams; ++k) {
        auto w = s39_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        w->set_suspicion_table(suspicion_table_for_tests());
        wire_app_combat_tables(*w);
        wire_app_chargen_table(*w);
        wire_app_crime_table(*w);
        wire_app_economics_table(*w);
        wire_app_people_bank(*w);
        w->set_ticks_per_week(24000);
        w->set_opponents_ai(0);
        w->scheduler().set_speed_level(4);
        if (k != 0) w->debug_burn_rng(11 * k);
        int guard = 0;
        for (int wk = 1; wk <= weeks; ++wk) {
            while (w->week() < static_cast<std::uint32_t>(wk) &&
                   w->outcome() == goc::core::Outcome::None && ++guard < 600000)
                w->advance(0.25);
            if (w->week() < static_cast<std::uint32_t>(wk)) break;
            if (wk != 3 && wk != 5 && wk != 8 && wk != 10 && wk != 14) continue;
            std::printf("  stream %d wk %d: blocks g1 %d g2 %d g3 %d; human cash %lld\n", k, wk,
                        w->grid()->claimed_blocks(1), w->grid()->claimed_blocks(2),
                        w->grid()->claimed_blocks(3),
                        static_cast<long long>(w->gangs()[0].cash));
        }
    }
}

// S39 (main's ruling): the destination arm of 0x564060 (@0x564159 onward). A walk whose
// destination is inside a building ends at that building's 0x6071E0 door point, as its start
// does: a g3 man sent from the street to g3's HQ (82,67) stops on (80,67), the door C18.2's
// departures use. The recode walked to the first walkable cell of the radius-2 ring, (80,65).
GOC_TEST(s39_a_walk_to_the_hq_ends_at_its_door) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t man = all.size();
    for (std::size_t i = 0; i < all.size() && man == all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 3 &&
            all[i].raw_tag == 29 && all[i].on_map())
            man = i;
    EXPECT(man < all.size());
    if (man >= all.size()) return;
    w->orders().clear(man);
    w->movement().cancel_goto(man);
    all[man].fine_col = 80;   // on the street north of the HQ
    all[man].fine_row = 63;
    all[man].sub_x = 48;
    all[man].sub_y = 48;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = 82;
    o.dest_row = 67;
    w->orders().assign(man, o);
    int col = -1, row = -1;
    for (int t = 0; t < 2000; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const goc::core::OrderQueue* q = w->orders().queue(man);
        if (!q || !q->has_current()) {
            col = w->entities().all()[man].fine_col;
            row = w->entities().all()[man].fine_row;
            break;
        }
    }
    std::printf("  the walk ended on (%d,%d)\n", col, row);
    EXPECT_EQ(col, 80);
    EXPECT_EQ(row, 67);
}

// fix39: a Kill's target who boards a car is not lost. Boarding only detaches the rider from his
// cell chain (0x712810: no state change), and the pursuit goal 0x5DF4C0 gives up only
// on a target whose +0x24 holds the 0x38000000 dead / held mask; 0x4D6E40 tests only that a
// target is set. The recode failed the Kill (Msg_OrderFailed) the tick its target boarded.
GOC_TEST(s39_kill_keeps_a_target_who_boards_a_car) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t hunter = all.size(), target = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang == 0 && hunter == all.size()) hunter = i;
        if (e.gang == 2 && target == all.size()) target = i;
    }
    EXPECT(hunter < all.size() && target < all.size());
    if (hunter >= all.size() || target >= all.size()) return;
    wire_app_combat_tables(*w);                  // the Kill runs on the hit tables
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());   // the order system's world is set
    all[hunter].weapon = 9;                      // a pistol: the Kill stays a Kill
    goc::core::Order o;
    o.kind = goc::core::OrderKind::KillPerson;
    o.target_index1 = static_cast<std::uint32_t>(target) + 1;
    o.target_id = all[target].id;
    w->orders().clear_feedback();
    w->orders().set_order(hunter, o);
    all[target].aboard = true;                   // he rides a car
    bool failed = false;
    for (int t = 0; t < 20; ++t) {
        w->advance(w->scheduler().tick_seconds());
        for (const auto& fb : w->orders().feedback())
            if (fb.kind == goc::core::OrderKind::KillPerson && fb.entity_index == hunter) failed = true;
    }
    const goc::core::OrderQueue* q = w->orders().queue(hunter);
    const bool live = q && q->current() && q->current()->kind == goc::core::OrderKind::KillPerson;
    std::printf("  order live %d, failed message %d\n", live ? 1 : 0, failed ? 1 : 0);
    EXPECT(live);
    EXPECT(!failed);
}

// fix39b: a head's +0x180 box is banked in his own weekly 0x48E140 (L262-L290) before its
// tail reaches his base reset 0x460300 (L1312), so the cut's gate (Block > 64 and wage +0x7E <
// demand +0x9A) reads the demand as it stood before the ratchet. A head paid his demand, whose
// role figure is more than $20 above it and whose own gang he resents, banks his whole box. The
// recode banked it after the ratchet had raised his demand, and cut 7/8 of it.
GOC_TEST(s39_a_heads_box_is_banked_before_his_reset) {
    if (!s39_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s39_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t head = all.size();
    for (std::size_t i = 0; i < all.size() && head == all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 3 &&
            all[i].raw_tag == 29 && all[i].on_map() && all[i].wage > 0)
            head = i;
    EXPECT(head < all.size());
    if (head >= all.size()) return;
    Entity& e = all[head];
    e.raw_tag = 28;
    e.wage = 100;
    e.wage_demand = 100;          // paid his demand at the rollover
    e.attitude_hostility[3] = 230;
    e.attitude_fear[3] = 10;      // Block 220 > 64
    e.intelligence = 255;         // his role figure is far above 120
    e.team_box = 10000;
    EXPECT(goc::core::wage_quote(e) > 120);
    const std::int64_t cash0 = w->gangs()[3].cash;
    w->debug_run_weekly_crew_morale();
    std::printf("  box %d, cash +%lld, demand now %u\n", static_cast<int>(e.team_box),
                static_cast<long long>(w->gangs()[3].cash - cash0), e.wage_demand);
    EXPECT_EQ(e.team_box, 0);
    EXPECT_EQ(w->gangs()[3].cash - cash0, 10000);
    EXPECT(e.wage_demand > 120);  // the ratchet still ran, after the bank
}
