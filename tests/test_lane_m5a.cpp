// (wave 41): ROSTER-LINKS, stage 1 of RAID-RECLASS. Retail keeps two roster links
// per man: +0xC0, his team (the class-31 0x284 lieutenant whose pool +0x1A0 he is on;
// written by the team join 0x48DE90 @0x48DEBF), and +0xBC, his crew head (written by the
// meeting check-in 0x5226D0 five times, which only reads +0xC0; by the assembly 0x48FF60
// @0x491362). The recode's crew_leader_index1 took both writes; it is now the +0xC0 team
// and Entity::head_index1 is +0xBC (GOCS v97)..1 / M5a.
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
#include "core/sim/meetings.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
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

EntityStore& store_of(goc::core::World& w) { return const_cast<EntityStore&>(w.entities()); }

int ai_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (!w.gangs()[g].human) return static_cast<int>(g);
    return 1;
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A walkable gang person near (c, r), bound to the movement and order systems (the
// meeting tests' idiom, test_lane_r3.cpp).
std::size_t spawn(goc::core::World& w, int gang, std::uint8_t tag, std::uint8_t type, int c,
                  int r) {
    EntityStore& ents = store_of(w);
    Entity e;
    e.id = 0xEE5A0000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.type_index = type;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    e.sub_x = 48;
    e.sub_y = 48;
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

std::uint32_t i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

}  // namespace

// 0x5226D0 case 29 (@0x522A11 et seq.): a hood checking in at a hosted meeting takes +0xBC :=
// the host; +0xC0 is only read there, so his team stays the lieutenant he was drafted to.
// Before the split crew_leader_index1 became the host and his team was lost.
GOC_TEST(m5a_checkin_writes_the_head_and_keeps_the_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang(*w);
    const std::size_t host = spawn(*w, g, 28, 31, 100, 80);   // a lieutenant record
    const std::size_t team = spawn(*w, g, 28, 31, 100, 80);   // another one, his team
    const std::size_t hood = spawn(*w, g, 29, 29, 100, 80);
    EXPECT(host != SIZE_MAX && team != SIZE_MAX && hood != SIZE_MAX);
    if (host == SIZE_MAX || team == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[hood].crew_leader_index1 = i1(team);
    goc::core::DefaultRng rng(41);
    const std::uint32_t mid = w->meetings().create(g, i1(host), {i1(hood)}, {}, store_of(*w),
                                                   w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const auto& m = w->meetings().meetings().back();
    stand_at(all[host], m.anchor_col, m.anchor_row);
    stand_at(all[team], static_cast<std::uint16_t>(m.anchor_col + 30), m.anchor_row);
    pump_meetings(*w, 32);   // the host checks in first
    stand_at(all[hood], m.anchor_col, m.anchor_row);
    pump_meetings(*w, 32);
    std::printf("  hood: +0xBC %u (host %u), +0xC0 %u (team %u)\n", all[hood].head_index1,
                i1(host), all[hood].crew_leader_index1, i1(team));
    EXPECT_EQ(all[hood].head_index1, i1(host));
    EXPECT_EQ(all[hood].crew_leader_index1, i1(team));
}

// 0x5226D0 case 28: a second class-28 head arriving is copied into a hood by 0x6F8B60,
// which keeps +0xC0 (this[48] = a2[48]), and takes +0xBC := the host; his +0x114 men (+0xBC
// = him) take +0xBC := the host. Neither man's team moves.
GOC_TEST(m5a_second_head_demoted_keeps_his_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang(*w);
    const std::size_t host = spawn(*w, g, 28, 31, 100, 80);
    const std::size_t team = spawn(*w, g, 28, 31, 100, 80);
    const std::size_t head = spawn(*w, g, 28, 28, 100, 80);   // a class-28 head record
    const std::size_t man = spawn(*w, g, 29, 29, 100, 80);    // on his +0x114, not here
    EXPECT(host != SIZE_MAX && team != SIZE_MAX && head != SIZE_MAX && man != SIZE_MAX);
    if (host == SIZE_MAX || team == SIZE_MAX || head == SIZE_MAX || man == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[head].crew_leader_index1 = i1(team);
    all[man].crew_leader_index1 = i1(team);
    all[man].head_index1 = i1(head);
    goc::core::DefaultRng rng(42);
    const std::uint32_t mid = w->meetings().create(g, i1(host), {i1(head)}, {}, store_of(*w),
                                                   w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const auto& m = w->meetings().meetings().back();
    stand_at(all[host], m.anchor_col, m.anchor_row);
    for (std::size_t u : {team, man})
        stand_at(all[u], static_cast<std::uint16_t>(m.anchor_col + 30), m.anchor_row);
    pump_meetings(*w, 32);
    stand_at(all[head], m.anchor_col, m.anchor_row);
    pump_meetings(*w, 32);
    EXPECT_EQ(static_cast<int>(all[head].raw_tag), 29);
    EXPECT_EQ(all[head].head_index1, i1(host));
    EXPECT_EQ(all[head].crew_leader_index1, i1(team));
    EXPECT_EQ(all[man].head_index1, i1(host));
    EXPECT_EQ(all[man].crew_leader_index1, i1(team));
}

// 0x5226D0's no-host arm: a lone hood is copied into a new class-28 head by 0x4D9C20, whose
// base copy 0x6F8A70 takes +0xC0 and +0xBC before the +0xBC := 0 store. So the new head keeps
// his team. Before the split the promotion zeroed crew_leader_index1.
GOC_TEST(m5a_lone_hood_promotion_keeps_his_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang(*w);
    const std::size_t team = spawn(*w, g, 28, 31, 100, 80);
    const std::size_t old_head = spawn(*w, g, 28, 28, 100, 80);
    const std::size_t hood = spawn(*w, g, 29, 29, 100, 80);
    EXPECT(team != SIZE_MAX && old_head != SIZE_MAX && hood != SIZE_MAX);
    if (team == SIZE_MAX || old_head == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[hood].crew_leader_index1 = i1(team);
    all[hood].head_index1 = i1(old_head);
    goc::core::DefaultRng rng(43);
    const std::uint32_t mid = w->meetings().create(g, /*host=*/0, {i1(hood)}, {}, store_of(*w),
                                                   w->orders(), w->movement(), rng);
    EXPECT(mid != 0);
    if (mid == 0) return;
    const auto& m = w->meetings().meetings().back();
    stand_at(all[team], static_cast<std::uint16_t>(m.anchor_col + 30), m.anchor_row);
    stand_at(all[old_head], static_cast<std::uint16_t>(m.anchor_col + 30), m.anchor_row);
    stand_at(all[hood], m.anchor_col, m.anchor_row);
    pump_meetings(*w, 64);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[hood].type_index), 28);
    EXPECT_EQ(all[hood].head_index1, 0u);
    EXPECT_EQ(all[hood].crew_leader_index1, i1(team));
}

// 0x4DB700 walks the perpetrator's +0x114 list (@0x4DB71D / @0x4DB7C4): the men whose +0xBC
// names him. The suspicion add lands on a man whose head he is, not on a man of his team
// (+0xC0) who never checked in under him.
GOC_TEST(m5a_suspicion_team_list_is_the_head_link) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(ct.has_value());
    if (!ct) return;
    using namespace goc::core;
    EntityStore ents;
    const auto person = [&](std::uint8_t tag, std::uint32_t team1, std::uint32_t head1) {
        Entity e;
        e.id = 7100u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = tag;
        e.gang = 0;
        e.crew_leader_index1 = team1;
        e.head_index1 = head1;
        e.alive = true;
        e.fine_col = 50;
        e.fine_row = 50;
        ents.add(e);
        return ents.size() - 1;
    };
    const std::size_t perp = person(28, 0, 0);
    const std::size_t staff = person(29, 0, 1);   // +0xBC = perp
    const std::size_t teamman = person(29, 1, 0);   // +0xC0 = perp only
    JusticeSystem js;
    js.set_crime_table(&*ct);
    DefaultRng rng(7);
    js.file_crime(0x14, ents, perp, 0u, 50, 50, nullptr, rng);   // kidnap, 60
    const auto& all = ents.all();
    std::printf("  perp %d, +0xBC man %d, +0xC0 man %d\n", static_cast<int>(all[perp].suspicion),
                static_cast<int>(all[staff].suspicion), static_cast<int>(all[teamman].suspicion));
    EXPECT_EQ(static_cast<int>(all[perp].suspicion), 60);
    EXPECT_EQ(static_cast<int>(all[staff].suspicion), 60);
    EXPECT_EQ(static_cast<int>(all[teamman].suspicion), 0);
}

// GOCS v97: the +0xBC head rides the save apart from the +0xC0 team.
GOC_TEST(m5a_save_keeps_head_and_team_apart) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = ai_gang(*w);
    const std::size_t team = spawn(*w, g, 28, 31, 100, 80);
    const std::size_t head = spawn(*w, g, 28, 28, 100, 80);
    const std::size_t hood = spawn(*w, g, 29, 29, 100, 80);
    EXPECT(team != SIZE_MAX && head != SIZE_MAX && hood != SIZE_MAX);
    if (team == SIZE_MAX || head == SIZE_MAX || hood == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[hood].crew_leader_index1 = i1(team);
    all[hood].head_index1 = i1(head);
    const std::string tmp = goctest::temp_fixture("goc_lane_m5a_v97");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& b = w2->entities().all();
    EXPECT(hood < b.size());
    if (hood < b.size()) {
        EXPECT_EQ(b[hood].crew_leader_index1, i1(team));
        EXPECT_EQ(b[hood].head_index1, i1(head));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- the raid (X6.1) ---------------------------------------------------------------------

namespace {

// test_lane_x6.cpp's site and phase-3 walk (an operational type-12 premises 8..24 cells from
// a precinct stack; a seeded racket case; the detail run to its Execute phase).
Cell* m5a_install_premises(goc::core::World& w, int gang) {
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

Cell* m5a_raid_to_phase3(goc::core::World& w) {
    const int hg = human_gang(w);
    Cell* host = m5a_install_premises(w, hg);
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

bool m5a_run_site_work(goc::core::World& w, const Cell& host, const std::vector<std::size_t>& ids) {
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

}  // namespace

// 0x585CB0's tag-29 arm asks the man's +0xBC (0x6F8F90 @0x6F8FBD: `(+0xBC)->vt+0x104`), not
// his +0xC0 team: a hood on the raided cell whose head and team differ is answered for by his
// head, who becomes the detail's captive. Before the split the raid read crew_leader_index1,
// the team.
GOC_TEST(m5a_raid_asks_the_hoods_head_not_his_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    Cell* host = m5a_raid_to_phase3(*w);
    EXPECT(host != nullptr);
    if (!host) return;
    const int hg = human_gang(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 3; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.gang != hg || e.raw_tag == 31 ||
            e.raw_tag < 26 || e.arrested)
            continue;
        men.push_back(i);
    }
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    const std::size_t head = men[0], team = men[1], hood = men[2];
    all[head].raw_tag = 28;
    all[head].type_index = 28;
    all[team].raw_tag = 28;
    all[team].type_index = 31;
    all[hood].raw_tag = 29;
    all[hood].type_index = 29;
    for (const std::size_t i : men) {
        all[i].weapon = 0;
        all[i].squad.clear();
    }
    all[hood].crew_leader_index1 = i1(team);
    all[hood].head_index1 = i1(head);
    EXPECT(m5a_run_site_work(*w, *host, {hood}));
    std::uint32_t target1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w->orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort)
            target1 = q->current()->target_index1;
    }
    std::printf("  escort target %u (head %u, team %u)\n", target1, i1(head), i1(team));
    EXPECT_EQ(target1, i1(head));
}
