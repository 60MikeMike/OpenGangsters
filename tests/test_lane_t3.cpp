// (wave 44): ESCORT-CAPTIVE-FBI-LIST - the F.B.I. detail's escorted captive goes on the
// F.B.I.'s custody list.
//  - 0x583DC0 case 3 (the detail's goal 32 at the station): the captive is appended to the
//    force's +0xF8 list (= the F.B.I.'s +0xB0, JusticeSystem::fbi_custody; 0x434960 skips a man
//    already on it), so the F.B.I. weekly 0x4F4340 (its docket only) decides his release.
//  - 0x580360 (the detail's weekly, run by 0x4F4340 before its custody walk): a captive still
//    held is delivered: goal deleted, onto the list, 0x723A10 (a suspect of the detail's case
//    +0xBC), the press record 0x438C80 and a setPos to the station.
//  - A street constable's arrest (not a detail) is the police pass's, as before.
// Before this lane the raid escort's bank handed every captive to the police pass's custody.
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
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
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

// test_lane_n1.cpp's site: an operational type-12 premises 8..24 cells from a precinct stack.
Cell* t3_install_premises(goc::core::World& w, int gang) {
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

// A seeded racket case (F.B.I. docket, Solved, naming nobody) and its detail run to the
// Execute phase. `case_serial` is the case's serial.
Cell* t3_raid_to_phase3(goc::core::World& w, std::uint32_t& case_serial) {
    const int hg = human_gang(w);
    Cell* host = t3_install_premises(w, hg);
    if (!host) return nullptr;
    w.debug_run_ticks(2);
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
    case_serial = c.serial;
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

// The officer running an ArrestEscort (entity index + 1), 0 = none.
std::uint32_t escort_officer_of(goc::core::World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort)
            return i1(i);
    }
    return 0;
}

bool on_fbi_list(const goc::core::World& w, std::size_t i) {
    const auto& l = w.justice().fbi_custody();
    return std::find(l.begin(), l.end(), i1(i)) != l.end();
}

const goc::core::CrimeEvent* crime_of(const goc::core::World& w, std::uint32_t serial) {
    for (const goc::core::CrimeEvent& c : w.justice().crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

// A class-28 head of the human gang, unarmed with no crew (0x4D9FB0: vt+0x148 false -> 161,
// he submits), alone on the raided site while the dwell runs: he becomes the detail's captive.
struct Raided {
    std::size_t man = 0;
    std::uint32_t case_serial = 0;
    Cell* host = nullptr;
};

std::optional<Raided> t3_raid_a_head(goc::core::World& w) {
    Raided r;
    r.host = t3_raid_to_phase3(w, r.case_serial);
    if (!r.host) return std::nullopt;
    std::vector<std::size_t> men = human_men(w, 1);
    if (men.empty()) return std::nullopt;
    r.man = men[0];
    auto& all = w.entities_mutable().all_mutable();
    all[r.man].raw_tag = 28;
    all[r.man].type_index = 28;
    all[r.man].weapon = 0;
    all[r.man].squad.clear();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang < 0 || i == r.man) continue;
        if (e.fine_col == r.host->fine_col && e.fine_row == r.host->fine_row)
            e.fine_col = static_cast<std::uint16_t>(e.fine_col + 3);
    }
    for (int t = 0; t < 3000; ++t) {
        all[r.man].fine_col = static_cast<std::uint16_t>(r.host->fine_col);
        all[r.man].fine_row = static_cast<std::uint16_t>(r.host->fine_row);
        w.orders().clear(r.man);
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return r;
    }
    return std::nullopt;
}

}  // namespace

// The raid's escort is the F.B.I. detail's goal 32 with its case +0xBC (0x4F6ED0 @0x4F719B):
// the escort order carries the F.B.I. mark and the case's serial.
GOC_TEST(t3_raid_escort_is_the_fbi_detail_with_its_case) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = t3_raid_a_head(*w);
    EXPECT(r.has_value());
    if (!r) return;
    const std::uint32_t off1 = escort_officer_of(*w);
    EXPECT(off1 != 0);
    if (off1 == 0) return;
    const Order* o = w->orders().queue(off1 - 1)->current();
    std::printf("  escort of %u: target %u flags 0x%04X money %d case %u\n", off1,
                o->target_index1, o->flags, o->money, r->case_serial);
    EXPECT_EQ(o->target_index1, i1(r->man));
    EXPECT((o->flags & goc::core::kOrderFbiDetail) != 0);
    EXPECT_EQ(static_cast<std::uint32_t>(o->money), r->case_serial);
}

// 0x583DC0 case 3: the captive banked at the station goes on the F.B.I.'s list.
GOC_TEST(t3_station_bank_puts_the_captive_on_the_fbi_list) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = t3_raid_a_head(*w);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    for (int t = 0; t < 20000 && !all[r->man].custody; ++t) w->debug_run_ticks(1);
    std::printf("  man %u: custody %d arrested %d list %d escort %u\n", i1(r->man),
                all[r->man].custody ? 1 : 0, all[r->man].arrested ? 1 : 0,
                on_fbi_list(*w, r->man) ? 1 : 0, escort_officer_of(*w));
    EXPECT(all[r->man].custody);
    EXPECT(on_fbi_list(*w, r->man));
    EXPECT_EQ(escort_officer_of(*w), 0u);
}

// 0x580360 at the F.B.I. weekly: a captive still under escort is delivered at once - his goal
// gone, on the list, a suspect of the case (0x723A10), at the station (custody), the escort
// over - and the custody walk that follows keeps him (wanted, named on the F.B.I. docket).
GOC_TEST(t3_fbi_weekly_delivers_the_escorted_captive_to_its_case) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = t3_raid_a_head(*w);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    for (int t = 0; t < 200 && !all[r->man].arrested; ++t) w->debug_run_ticks(1);
    EXPECT(all[r->man].arrested);
    EXPECT(!all[r->man].custody);
    const std::uint32_t off1 = escort_officer_of(*w);
    EXPECT(off1 != 0);
    if (off1 == 0) return;
    w->debug_run_justice_weekly();
    const Entity& m = all[r->man];
    const goc::core::CrimeEvent* c = crime_of(*w, r->case_serial);
    const bool suspect = c && std::find(c->suspects.begin(), c->suspects.end(), i1(r->man)) !=
                                  c->suspects.end();
    std::printf("  man %u: custody %d arrested %d wanted %d list %d suspect %d escort %u\n",
                i1(r->man), m.custody ? 1 : 0, m.arrested ? 1 : 0, m.wanted ? 1 : 0,
                on_fbi_list(*w, r->man) ? 1 : 0, suspect ? 1 : 0, escort_officer_of(*w));
    EXPECT(m.custody);
    EXPECT(m.arrested);
    EXPECT(m.wanted);
    EXPECT(on_fbi_list(*w, r->man));
    EXPECT(suspect);
    EXPECT_EQ(m.escort_officer, 0u);
    EXPECT_EQ(escort_officer_of(*w), 0u);
}

// The F.B.I. walk decides a station-banked captive by its docket alone: a police crime naming
// him no longer holds him (the police pass skips the F.B.I.'s men); with no F.B.I. crime he is
// released home and leaves the list.
GOC_TEST(t3_fbi_walk_releases_a_banked_captive_named_on_the_police_docket_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = t3_raid_a_head(*w);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    for (int t = 0; t < 20000 && !all[r->man].custody; ++t) w->debug_run_ticks(1);
    EXPECT(all[r->man].custody);
    EXPECT(on_fbi_list(*w, r->man));
    // Nobody on the F.B.I. docket names him; a police crime does.
    for (goc::core::CrimeEvent& c : w->justice().crimes_mutable())
        if (c.owner == 1)
            c.suspects.erase(std::remove(c.suspects.begin(), c.suspects.end(), i1(r->man)),
                             c.suspects.end());
    goc::core::CrimeEvent pc;
    pc.serial = w->justice().next_serial();
    w->justice().set_next_serial(pc.serial + 1);
    pc.order_type = 20;
    pc.state = goc::core::CrimeState::Investigating;
    pc.owner = 0;
    pc.gang = human_gang(*w);
    pc.suspicion = 50;
    pc.suspects.push_back(i1(r->man));
    w->justice().crimes_mutable().push_back(pc);
    w->entities_mutable().all_mutable()[r->man].wanted = true;
    w->debug_run_justice_weekly();
    const goc::core::GangDef& gd = w->gangs()[static_cast<std::size_t>(human_gang(*w))];
    const Entity& m = all[r->man];
    std::printf("  man %u: custody %d arrested %d wanted %d list %d at (%u,%u) hq (%d,%d)\n",
                i1(r->man), m.custody ? 1 : 0, m.arrested ? 1 : 0, m.wanted ? 1 : 0,
                on_fbi_list(*w, r->man) ? 1 : 0, m.fine_col, m.fine_row, gd.hq_col, gd.hq_row);
    EXPECT(!m.custody);
    EXPECT(!m.arrested);
    EXPECT(!m.wanted);
    EXPECT(!on_fbi_list(*w, r->man));
    EXPECT_EQ(static_cast<int>(m.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(m.fine_row), gd.hq_row);
}

// A street constable's arrest is no detail's: banked into the police pass's custody, never on
// the F.B.I.'s list.
GOC_TEST(t3_constable_arrest_stays_off_the_fbi_list) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::vector<std::size_t> men = human_men(*w, 1);
    EXPECT(!men.empty());
    if (men.empty()) return;
    const std::size_t man = men[0];
    auto& all = w->entities_mutable().all_mutable();
    std::size_t cop = all.size();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map() && all[i].raw_tag == 17) {
            cop = i;
            break;
        }
    EXPECT(cop < all.size());
    if (cop >= all.size()) return;
    all[man].fine_col = all[cop].fine_col;
    all[man].fine_row = all[cop].fine_row;
    all[man].wanted = true;
    w->orders().clear(cop);
    w->orders().clear(man);
    Order o;
    o.kind = OrderKind::ArrestEscort;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_id = all[man].id;
    o.target_index1 = i1(man);
    w->orders().assign(cop, o);
    for (int t = 0; t < 20000 && !all[man].custody; ++t) {
        w->debug_run_ticks(1);
        if (!all[man].custody && !all[man].arrested) {
            all[man].fine_col = all[cop].fine_col;
            all[man].fine_row = all[cop].fine_row;
        }
    }
    std::printf("  man %u: custody %d list %d\n", i1(man), all[man].custody ? 1 : 0,
                on_fbi_list(*w, man) ? 1 : 0);
    EXPECT(all[man].custody);
    EXPECT(!on_fbi_list(*w, man));
}

// GOCS v102: a live squad's case survives a save / load.
GOC_TEST(t3_save_keeps_the_squad_case) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::uint32_t case_serial = 0;
    Cell* host = t3_raid_to_phase3(*w, case_serial);
    EXPECT(host != nullptr);
    if (!host) return;
    EXPECT_EQ(w->raid_squads().squads().front().case_serial, case_serial);
    const std::string tmp = goctest::temp_fixture("goc_lane_t3_v102");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->raid_squads().squads().size(), 1u);
    if (w2->raid_squads().squads().size() == 1)
        EXPECT_EQ(w2->raid_squads().squads().front().case_serial, case_serial);
    std::error_code ec;
    fs::remove(tmp, ec);
}
