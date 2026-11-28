// (wave 42): RAID-RECLASS stage 2. 0x585CB0 asks each gang occupant of the raided cell
// for his consent through vt+0x104; a class-29 hood's is 0x6F8F90 (.2 / N1):
//  - +0xBC (his crew head) set: the head answers (@0x6F8FBD);
//  - else +0xC0 (his team) set: he is re-made a 0x160 class-28 head (0x4C3760, copied by
//    0x4D9C20: class byte 28, +0xBC := 0, the team and the wage kept), appended to the team's
//    +0x1C0 list (0x45C970 @0x6F9027) and unlinked from its +0x1A0 pool;
//  - else +0x74 (his gang) set: he is re-made a 0x284 class-31 lieutenant (0x48C950, copied by
//    0x499F80: class byte 31, the team name), appended to the gang's second list +0x11C
//    (0x68BE60 @0x6F9239) and removed from the pool +0x13C (@0x6F9247);
// and the new object answers (class 28: 0x4D9FB0 case 0x14; class 31: 0x49A530 case 0x14).
// The re-class is permanent. Before this lane the recode ran the head test on the hood and
// kept him a hood.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/orders/order_system.h"
#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/command_tabs.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::OrderKind;
using goc::core::RaidSquadPhase;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

std::uint32_t i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

// test_lane_x6.cpp's site and phase-3 walk, as test_lane_m5a.cpp has it (an operational
// type-12 premises 8..24 cells from a precinct stack; a seeded racket case; the detail run to
// its Execute phase).
Cell* n1_install_premises(goc::core::World& w, int gang) {
    std::vector<std::pair<int, int>> stacks;
    std::vector<int> counts;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20) continue;
        const std::pair<int, int> key{e.fine_col, e.fine_row};
        const auto it = std::find(stacks.begin(), stacks.end(), key);
        if (it == stacks.end()) {
            stacks.push_back(key);
            counts.push_back(1);
        } else {
            ++counts[static_cast<std::size_t>(it - stacks.begin())];
        }
    }
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    for (int pass = 0; pass < 2; ++pass)
        for (Cell& c : grid.cells_mutable()) {
            if (!c.is_business() || c.premises) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.closed_weeks != 0) continue;
            bool near = false;
            for (std::size_t i = 0; i < stacks.size(); ++i) {
                if (counts[i] < 4) continue;
                const int d = std::max(std::abs(stacks[i].first - static_cast<int>(c.fine_col)),
                                       std::abs(stacks[i].second - static_cast<int>(c.fine_row)));
                if (d >= 8 && d <= 24) near = true;
            }
            if (pass == 0 && !near) continue;
            if (!w.install_premises(c.fine_col, c.fine_row, 12, gang, 500)) continue;
            c.premises->status = 0;
            return &c;
        }
    return nullptr;
}

Cell* n1_raid_to_phase3(goc::core::World& w) {
    const int hg = human_gang(w);
    Cell* host = n1_install_premises(w, hg);
    if (!host) return nullptr;
    w.debug_run_ticks(2);
    w.telegram_feed().composed().clear();
    (void)w.take_raid_barks();
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = hg;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host->fine_col);
    c.row = static_cast<std::uint16_t>(host->fine_row);
    w.justice().crimes_mutable().push_back(c);
    w.debug_run_police_raids();
    if (w.raid_squads().squads().size() != 1) return nullptr;
    for (int t = 0; t < 12000; ++t) {
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Travel) break;
    }
    const auto& sqs = w.raid_squads().squads();
    if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return nullptr;
    return host;
}

// Holds `ids` on the site cell (orders cleared) until the dwell ends and the walk has run.
bool n1_run_site_work(goc::core::World& w, const Cell& host, const std::vector<std::size_t>& ids) {
    auto& all = w.entities_mutable().all_mutable();
    for (int t = 0; t < 3000; ++t) {
        for (const std::size_t i : ids) {
            all[i].fine_col = static_cast<std::uint16_t>(host.fine_col);
            all[i].fine_row = static_cast<std::uint16_t>(host.fine_row);
            w.orders().clear(i);
        }
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return true;
    }
    return false;
}

// The human's free field men (not the boss, not a specialist), up to n.
std::vector<std::size_t> human_men(goc::core::World& w, std::size_t n) {
    const int hg = human_gang(w);
    const auto& all = w.entities().all();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < n; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang != hg || e.raw_tag == 31 ||
            e.raw_tag < 28 || e.arrested)
            continue;
        men.push_back(i);
    }
    return men;
}

std::uint32_t escort_target(goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort)
            return q->current()->target_index1;
    }
    return 0;
}

// Nobody else of a gang stands on the site: the walk takes the first consent only.
void clear_site(goc::core::World& w, const Cell& host, const std::vector<std::size_t>& keep) {
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang < 0) continue;
        if (std::find(keep.begin(), keep.end(), i) != keep.end()) continue;
        if (e.fine_col == host.fine_col && e.fine_row == host.fine_row)
            e.fine_col = static_cast<std::uint16_t>(e.fine_col + 3);
    }
}

}  // namespace

// 0x6F8F90's +0xC0 arm: a hood with a team and no head is re-made a class-28 head under that
// team (0x4D9C20: +0xBC := 0, +0xC0 and the wage kept) and, unarmed (vt+0x148 false: 161),
// submits as the head and is the detail's captive.
GOC_TEST(n1_raid_reclass_team_hood_becomes_a_head) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = n1_raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    std::vector<std::size_t> men = human_men(*w, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    auto& all = w->entities_mutable().all_mutable();
    const std::size_t team = men[0], hood = men[1];
    all[team].raw_tag = 28;
    all[team].type_index = 31;
    all[hood].raw_tag = 29;
    all[hood].type_index = 29;
    all[hood].weapon = 0;
    all[hood].squad.clear();
    all[hood].crew_leader_index1 = i1(team);
    all[hood].head_index1 = 0;
    all[hood].wage = 77;
    all[hood].wage_demand = 81;
    clear_site(*w, *host, {hood});
    EXPECT(n1_run_site_work(*w, *host, {hood}));
    std::printf("  hood %u: raw %u type %u team %u head %u wage %u demand %u; escort %u\n",
                i1(hood), all[hood].raw_tag, all[hood].type_index, all[hood].crew_leader_index1,
                all[hood].head_index1, all[hood].wage, all[hood].wage_demand, escort_target(*w));
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[hood].type_index), 28);
    EXPECT_EQ(all[hood].crew_leader_index1, i1(team));
    EXPECT_EQ(all[hood].head_index1, 0u);
    EXPECT(!all[hood].second_list);
    EXPECT_EQ(static_cast<int>(all[hood].wage), 77);
    EXPECT_EQ(static_cast<int>(all[hood].wage_demand), 81);
    EXPECT_EQ(escort_target(*w), i1(hood));
}

// 0x6F8F90's +0x74 arm: a pool hood (no head, no team) is re-made a class-31 lieutenant on the
// gang's second list +0x11C (not a +0xFC page tab), with his team name (0x499F80), wage kept
// (no 0x460870 re-quote in 0x6F8F90), and answers as the lieutenant.
GOC_TEST(n1_raid_reclass_pool_hood_becomes_a_lieutenant) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = n1_raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    std::vector<std::size_t> men = human_men(*w, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.size() != 1) return;
    auto& all = w->entities_mutable().all_mutable();
    const std::size_t hood = men[0];
    const int hg = human_gang(*w);
    all[hood].raw_tag = 29;
    all[hood].type_index = 29;
    all[hood].weapon = 0;
    all[hood].squad.clear();
    all[hood].crew_leader_index1 = 0;
    all[hood].head_index1 = 0;
    all[hood].team_name.clear();
    all[hood].wage = 77;
    all[hood].wage_demand = 81;
    clear_site(*w, *host, {hood});
    EXPECT(n1_run_site_work(*w, *host, {hood}));
    std::printf("  hood %u: raw %u type %u team %u head %u second %d name '%s' tab %d; escort %u\n",
                i1(hood), all[hood].raw_tag, all[hood].type_index, all[hood].crew_leader_index1,
                all[hood].head_index1, all[hood].second_list ? 1 : 0,
                all[hood].team_name.c_str(),
                goc::core::is_command_tab(*w, hg, hood) ? 1 : 0, escort_target(*w));
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[hood].type_index), 31);
    EXPECT_EQ(all[hood].crew_leader_index1, 0u);
    EXPECT_EQ(all[hood].head_index1, 0u);
    EXPECT(all[hood].second_list);
    EXPECT_EQ(all[hood].team_name, w->default_team_name(all[hood]));
    EXPECT(!goc::core::is_command_tab(*w, hg, hood));
    EXPECT_EQ(static_cast<int>(all[hood].wage), 77);
    EXPECT_EQ(static_cast<int>(all[hood].wage_demand), 81);
    EXPECT_EQ(escort_target(*w), i1(hood));
}

// 0x6F8F90 @0x6F8FBD: a hood with a live head forwards to him and is not re-made.
GOC_TEST(n1_raid_hood_with_a_head_keeps_his_class) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = n1_raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    std::vector<std::size_t> men = human_men(*w, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    auto& all = w->entities_mutable().all_mutable();
    const std::size_t head = men[0], hood = men[1];
    all[head].raw_tag = 28;
    all[head].type_index = 28;
    all[head].weapon = 0;
    all[head].squad.clear();
    all[hood].raw_tag = 29;
    all[hood].type_index = 29;
    all[hood].weapon = 0;
    all[hood].crew_leader_index1 = 0;
    all[hood].head_index1 = i1(head);
    clear_site(*w, *host, {hood});
    EXPECT(n1_run_site_work(*w, *host, {hood}));
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 29);
    EXPECT_EQ(static_cast<int>(all[hood].type_index), 29);
    EXPECT(!all[hood].second_list);
    EXPECT_EQ(escort_target(*w), i1(head));
}

// GOCS v98: the run-time +0x11C mark rides the save; the page tabs read it after the load.
GOC_TEST(n1_save_keeps_the_second_list_mark) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, hg);
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    const std::size_t lt = tabs.front();
    auto& all = w->entities_mutable().all_mutable();
    all[lt].second_list = true;
    EXPECT(!goc::core::is_command_tab(*w, hg, lt));
    const std::string tmp = goctest::temp_fixture("goc_lane_n1_v98");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& b = w2->entities().all();
    EXPECT(lt < b.size());
    if (lt < b.size()) {
        EXPECT(b[lt].second_list);
        EXPECT(!goc::core::is_command_tab(*w2, hg, lt));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The human's Demote (0x67D3D0) makes a new 0xCC hood: he leaves the list and the mark goes.
GOC_TEST(n1_demote_drops_the_second_list_mark) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, hg);
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    const std::size_t lt = tabs.front();
    auto& all = w->entities_mutable().all_mutable();
    all[lt].second_list = true;
    EXPECT(w->demote_lieutenant(lt) >= 0);
    EXPECT_EQ(static_cast<int>(all[lt].raw_tag), 29);
    EXPECT(!all[lt].second_list);
}
