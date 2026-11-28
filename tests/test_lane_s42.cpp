// (2026-11-19): the AI rows (g1's blocks), (the Scene1 pacing gaps),
// (the idle game's end week) and -B (the reset lists).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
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

bool s42_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s42_scene1() {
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

int s42_env_int(const char* name, int def) {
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

// Q1's idle set-up (test_lane_q1.cpp q1_idle).
std::optional<World> s42_idle(int burn) {
    auto w = s42_scene1();
    if (!w || !w->grid()) return std::nullopt;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    return w;
}

}  // namespace

// Reader (GOC_S42_READ=1; GOC_S42_STREAMS, default 1; GOC_S42_FIRST, default 0; GOC_S42_WEEKS,
// default 10): Q1's idle game, at each week's first tick each gang's blocks, rackets and
// members, and the week's racket changes of hand (from -> to; -1 = nobody), sampled every
// 20 calls of advance(0.25). For (retail's g1: 27 / 44 / 64 / 90 blocks at the starts
// of counters 1-4, C5; 59-72 at counter 4-5 and 50-59 from counter 8, C8).
GOC_TEST(s42_read_idle_racket_flow_by_week) {
    if (s42_env_int("GOC_S42_READ", 0) == 0) { std::printf("  (skipped: GOC_S42_READ unset)\n"); return; }
    if (!s42_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const int streams = std::max(1, s42_env_int("GOC_S42_STREAMS", 1));
    const int first = std::max(0, s42_env_int("GOC_S42_FIRST", 0));
    const int weeks = std::max(1, s42_env_int("GOC_S42_WEEKS", 10));
    for (int k = first; k < first + streams; ++k) {
        auto w = s42_idle(11 * k);
        EXPECT(w.has_value());
        if (!w) return;
        std::vector<std::size_t> masters;
        const auto& cells = w->grid()->cells();
        for (std::size_t i = 0; i < cells.size(); ++i)
            if (cells[i].is_business() && cells[i].master_col == 0xFFFF &&
                cells[i].master_row == 0xFFFF)
                masters.push_back(i);
        std::vector<int> held(masters.size());
        for (std::size_t m = 0; m < masters.size(); ++m) held[m] = cells[masters[m]].racket_gang;
        std::array<std::array<int, 5>, 5> flow{};   // [from + 1][to + 1]
        const auto row = [&](std::uint32_t wk) {
            std::array<int, 4> rackets{}, members{};
            for (std::size_t m = 0; m < masters.size(); ++m) {
                const int g = w->grid()->cells()[masters[m]].racket_gang;
                if (g >= 0 && g <= 3) ++rackets[static_cast<std::size_t>(g)];
            }
            for (const Entity& e : w->entities().all())
                if (e.kind == EntityKind::Person && e.alive && !e.custody && e.gang >= 0 &&
                    e.gang <= 3)
                    ++members[static_cast<std::size_t>(e.gang)];
            std::printf("  s%d wk %2u: blocks", k, wk);
            for (int g = 0; g < 4; ++g) std::printf(" %d", w->grid()->claimed_blocks(g));
            std::printf(" | rackets");
            for (int g = 0; g < 4; ++g) std::printf(" %d", rackets[static_cast<std::size_t>(g)]);
            std::printf(" | members");
            for (int g = 0; g < 4; ++g) std::printf(" %d", members[static_cast<std::size_t>(g)]);
            std::printf(" | cash g0 %lld\n", static_cast<long long>(w->gangs()[0].cash));
            if (wk > 0) {
                std::printf("        last week's flow (from>to:n):");
                for (int a = 0; a < 5; ++a)
                    for (int b = 0; b < 5; ++b)
                        if (flow[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] != 0)
                            std::printf(" %d>%d:%d", a - 1, b - 1,
                                        flow[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)]);
                std::printf("\n");
            }
            flow = {};
        };
        row(w->week());
        int guard = 0;
        while (w->week() < static_cast<std::uint32_t>(weeks) &&
               w->outcome() == goc::core::Outcome::None && ++guard < 600000) {
            const std::uint32_t wk = w->week();
            w->advance(0.25);
            if (guard % 20 == 0 || w->week() != wk) {
                for (std::size_t m = 0; m < masters.size(); ++m) {
                    const int g = w->grid()->cells()[masters[m]].racket_gang;
                    if (g != held[m]) {
                        const int a = std::clamp(held[m], -1, 3) + 1, b = std::clamp(g, -1, 3) + 1;
                        ++flow[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)];
                        held[m] = g;
                    }
                }
            }
            if (w->week() != wk) row(w->week());
        }
        std::printf("  s%d ended wk %u outcome %d\n", k, w->week(),
                    static_cast<int>(w->outcome()));
    }
}

// -B (.4): a class-31 lieutenant held (+0x84 bit 7) at his weekly 0x48E140
// is re-made as a class-29 hood on the gang's +0x15C list (the tail's held arm, @0x48F3FD):
// his men go to the pool and his arms to the gang's stock (vt+0x158 -> 0x48D8F0). While he
// is held each reset leaves him there with no vt+0x50 (0x6CFB30 L1080-L1084); once freed the
// next reset moves him to the pool +0x13C and resets him (L1085-L1089). 0x6CFB30 runs for
// the human's slot too (0x65FA00 @0x660073), so the pin uses g0. Red before: he stayed a
// rank-28 lieutenant with his crew.
GOC_TEST(s42_held_lieutenant_is_parked_on_15c_until_freed) {
    if (!s42_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s42_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t head = all.size();
    for (std::size_t i = 0; i < all.size() && head == all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 0 || e.custody) continue;
        if (e.raw_tag != 28 || e.type_index != 31 || e.source_section == 15) continue;
        bool posted = false;
        for (const Cell& c : w->grid()->cells()) posted = posted || c.runner_entity == i + 1;
        if (!posted) head = i;
    }
    EXPECT(head < all.size());
    if (head >= all.size()) return;
    std::size_t man = all.size();
    for (std::size_t i = 0; i < all.size() && man == all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 29 && !all[i].custody)
            man = i;
    EXPECT(man < all.size());
    if (man >= all.size()) return;
    all[man].crew_leader_index1 = static_cast<std::uint32_t>(head + 1);
    Entity& h = all[head];
    h.arrested = true;
    h.team_box = 500;
    h.age_base = 10;
    const std::uint16_t wage = h.wage;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(h.raw_tag), 29);
    EXPECT_EQ(static_cast<int>(h.type_index), 29);
    EXPECT(h.parked);
    EXPECT_EQ(h.crew_leader_index1, 0u);
    EXPECT_EQ(all[man].crew_leader_index1, 0u);
    EXPECT_EQ(h.team_box, 0);
    EXPECT_EQ(h.wage, wage);
    EXPECT_EQ(static_cast<int>(h.age_base), 11);   // his own reset ran before the tail
    EXPECT_EQ(h.gang, 0);
    // On +0x15C: walked after the pool and before the lieutenants.
    {
        const std::vector<std::size_t> order = w->weekly_reset_order(0);
        const auto pos = [&](std::size_t i) {
            return std::find(order.begin(), order.end(), i) - order.begin();
        };
        EXPECT(pos(man) < pos(head));
        std::size_t lt = all.size();
        for (std::size_t i = 0; i < all.size() && lt == all.size(); ++i)
            if (i != head && all[i].alive && all[i].gang == 0 && all[i].raw_tag == 28 &&
                all[i].source_section != 15)
                lt = i;
        if (lt < all.size() && std::find(order.begin(), order.end(), lt) != order.end())
            EXPECT(pos(head) < pos(lt));
    }
    // Still held: no reset.
    w->debug_run_weekly_crew_morale();
    EXPECT(h.parked);
    EXPECT_EQ(static_cast<int>(h.age_base), 11);
    // Freed: the next reset puts him in the pool and resets him.
    h.arrested = false;
    w->debug_run_weekly_crew_morale();
    EXPECT(!h.parked);
    EXPECT_EQ(h.crew_leader_index1, 0u);
    EXPECT_EQ(static_cast<int>(h.age_base), 12);
    EXPECT_EQ(h.gang, 0);
}

// GOCS v84: the +0x15C members round-trip.
GOC_TEST(s42_v84_parked_round_trip) {
    if (!s42_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s42_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t p = all.size();
    for (std::size_t i = 0; i < all.size() && p == all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang == 1 && all[i].raw_tag == 29) p = i;
    EXPECT(p < all.size());
    if (p >= all.size()) return;
    all[p].parked = true;
    const std::string path = (fs::temp_directory_path() / "s42_v84.gocs").string();
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = s42_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    std::size_t n = 0;
    for (const Entity& e : w2->entities().all()) n += e.parked ? 1u : 0u;
    EXPECT_EQ(n, std::size_t{1});
    EXPECT(w2->entities().all()[p].parked);
    fs::remove(path);
}

// C19 follow-up 1 (.6): Assets' staff pay 0x4B4D40 (0x4B3C50 L129) sets every list
// man's wage +0x7E to his demand +0x9A while the budget +0x518 covers the difference. C19
// read wage == demand on retail's g3 box holders at every counter (16267: 174 / 174, then
// 224 / 224 once the reset had raised his demand). Red before: the wages stayed where they
// were and the underpaid cut fired on every box from week 2.
GOC_TEST(s42_assets_pays_each_man_his_demand) {
    if (!s42_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s42_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t g = 1; g <= 3; ++g) {
        w->debug_set_gang_budget(g, 1000000);
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
            if (e.raw_tag != 28 && e.raw_tag != 29) continue;
            if (e.source_section == 15 || e.wage == 0) continue;
            e.wage_demand = static_cast<std::uint16_t>(e.wage + 50);   // the reset's raise
            men.push_back(i);
        }
    }
    EXPECT(men.size() > 20u);
    w->debug_run_gang_ai();
    int raised = 0, short_paid = 0;
    for (const std::size_t i : men) {
        const Entity& e = all[i];
        if (!e.alive || e.gang < 1) continue;
        if (e.wage == e.wage_demand) ++raised;
        else ++short_paid;
    }
    std::printf("  %zu men: raised %d, short %d\n", men.size(), raised, short_paid);
    EXPECT(raised > 20);
    EXPECT_EQ(short_paid, 0);
}

// C19 follow-up 2 (B.6): at the rollover 0x6D1410 remakes each class-28
// head as a new class-29 record on the pool at the gang's HQ (C19 4a: g1's four heads at
// (107,47)), carrying nothing of the old object (+0x184..+0x198 are no arm words); the new
// command is a fresh 0x844 object whose ctor 0x6CAB20 zeroes +0x4CB (L406), so it is not
// campaigning even in the old slot. Red before: the head kept his place, his stock, box and
// team name, and slot 3 kept campaigning.
GOC_TEST(s42_sim16b_heads_remade_at_the_hq_and_the_command_not_campaigning) {
    if (!s42_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s42_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t b1 = w->designated_boss_index1(g);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    all[b1 - 1].alive = false;
    w->debug_set_gang_cash(g, 100000);
    std::vector<std::size_t> hoods;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag != 29 && !(e.raw_tag == 28 && e.type_index != 31 && e.source_section != 15))
            continue;
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        if (e.raw_tag == 29 && !e.custody && !e.aboard && e.on_map()) hoods.push_back(i);
    }
    EXPECT(hoods.size() >= 3u);
    if (hoods.size() < 3u) return;
    all[hoods[0]].intelligence = 250;   // the heir
    Entity& head = all[hoods[1]];
    head.raw_tag = 28;
    head.type_index = 28;
    head.crew_leader_index1 = 0;
    head.lt_armory[0] = 3;
    head.team_box = 500;
    head.team_name = "S42 Team";
    const int hq_c = w->gangs()[g].hq_col, hq_r = w->gangs()[g].hq_row;
    head.fine_col = static_cast<std::uint16_t>(hq_c + 12);
    head.fine_row = static_cast<std::uint16_t>(hq_r);
    auto& pol = const_cast<goc::core::PoliticsState&>(w->politics());
    pol.campaigning[g] = true;
    w->debug_run_succession();
    EXPECT(w->gangs()[g].active);
    EXPECT_EQ(static_cast<int>(head.raw_tag), 29);
    EXPECT_EQ(static_cast<int>(head.type_index), 29);
    EXPECT_EQ(static_cast<int>(head.fine_col), hq_c);
    EXPECT_EQ(static_cast<int>(head.fine_row), hq_r);
    EXPECT_EQ(head.lt_armory[0], 0);
    EXPECT_EQ(head.team_box, 0);
    EXPECT(head.team_name.empty());
    EXPECT(!w->politics().campaigning[g]);
}
