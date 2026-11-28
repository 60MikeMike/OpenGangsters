// (wave 45): RAID-CREW-HOLD and ESCORT-CUFF-SOLVE.
//  - 0x4D9FB0 / 0x49A530 LABEL_102 (a class 28 / 31 submits to the F.B.I. detail): his gun goes
//    (0x6F8F90's non-29 arm -> 0x6F8D70), every man of his +0x114 list gets +0x84 |= 0x80 and
//    drops his gun (0x6F8D70), loses his goals (0x5631B0) and walks to the detail's spot over a
//    12000-tick goal 12 on the detail (0x565790 / 0x564060).
//  - 0x583DC0 case 3 (the detail's goal 32 at the station): for a class 28 / 31 captive the
//    detail waits for his crew (his vt+0xD0, 0x4C5F70), then appends every +0x114 man and him
//    to the force's +0xF8 list and books the F.B.I. docket's press record (0x4F7FC0 ->
//    0x438C80, @0x5843C7-@0x5843D8); nothing is solved.
//  - 0x580360 (the detail's weekly): the crew are delivered with him (with the case: list,
//    0x723A10, press, setPos).
//  - The street constable's escort keeps the cuff's insert (mark_suspect_captured).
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

// test_lane_t3.cpp's site: an operational type-12 premises 8..24 cells from a precinct stack.
Cell* e3_install_premises(goc::core::World& w, int gang) {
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

// A seeded racket case (F.B.I. docket, Solved) and its detail run to the Execute phase.
Cell* e3_raid_to_phase3(goc::core::World& w, std::uint32_t& case_serial) {
    const int hg = human_gang(w);
    Cell* host = e3_install_premises(w, hg);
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
    c.grace = w.justice().crime_window(57);   // the ctor 0x722DF0's +0x28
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

// The human's free field men (not the boss), up to n.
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

bool names(const goc::core::CrimeEvent* c, std::size_t i) {
    return c && std::find(c->suspects.begin(), c->suspects.end(), i1(i)) != c->suspects.end();
}

std::uint32_t press_serial_of(const goc::core::World& w, std::size_t i) {
    for (const auto& a : w.justice().news_arrests())
        if (a.person_index1 == i1(i)) return a.crime_serial;
    return 0;
}

// A class-28 head of the human gang alone on the raided site while the dwell runs, with two
// hoods on his +0x114 list three cells off it: crew[0] carries a gun, crew[1] none, so he and
// his crew are not armed (0x4E0950: 1 of 3 is not more than half) and he submits (161).
// `police_crime` files a Pending police crime naming him before the raid runs; `head_on_case`
// names him on the detail's case.
struct Raided {
    std::size_t man = 0;
    std::size_t crew[2] = {0, 0};
    std::uint32_t case_serial = 0;
    std::uint32_t police_serial = 0;
    Cell* host = nullptr;
};

std::optional<Raided> e3_raid_a_head_with_crew(goc::core::World& w, bool police_crime,
                                               bool head_on_case) {
    Raided r;
    r.host = e3_raid_to_phase3(w, r.case_serial);
    if (!r.host) return std::nullopt;
    std::vector<std::size_t> men = human_men(w, 3);
    if (men.size() < 3) return std::nullopt;
    r.man = men[0];
    r.crew[0] = men[1];
    r.crew[1] = men[2];
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.gang < 0 || i == r.man) continue;
        if (e.fine_col == r.host->fine_col && e.fine_row == r.host->fine_row)
            e.fine_col = static_cast<std::uint16_t>(e.fine_col + 3);
    }
    for (std::size_t i : {r.man, r.crew[0], r.crew[1]}) {
        w.orders().clear(i);
        all[i].squad.clear();
        all[i].squad_leader1 = 0;
    }
    Entity& head = all[r.man];
    head.raw_tag = 28;
    head.type_index = 28;
    head.weapon = 0;
    for (int k = 0; k < 2; ++k) {
        Entity& c = all[r.crew[k]];
        c.raw_tag = 29;
        c.type_index = 29;
        c.weapon = k == 0 ? 1 : 0;
        c.head_index1 = i1(r.man);
        c.squad_leader1 = i1(r.man);
        c.fine_col = static_cast<std::uint16_t>(r.host->fine_col + 3 + k);
        c.fine_row = static_cast<std::uint16_t>(r.host->fine_row);
        head.squad.push_back(i1(r.crew[k]));
    }
    if (head_on_case)
        for (goc::core::CrimeEvent& c : w.justice().crimes_mutable())
            if (c.serial == r.case_serial) c.suspects.push_back(i1(r.man));
    if (police_crime) {
        goc::core::CrimeEvent pc;
        pc.serial = w.justice().next_serial();
        w.justice().set_next_serial(pc.serial + 1);
        pc.order_type = 20;
        pc.state = goc::core::CrimeState::Pending;
        pc.owner = 0;
        pc.gang = human_gang(w);
        pc.suspicion = 50;
        pc.suspects.push_back(i1(r.man));
        r.police_serial = pc.serial;
        w.justice().crimes_mutable().push_back(pc);
    }
    for (int t = 0; t < 3000; ++t) {
        all[r.man].fine_col = static_cast<std::uint16_t>(r.host->fine_col);
        all[r.man].fine_row = static_cast<std::uint16_t>(r.host->fine_row);
        w.debug_run_ticks(1);
        const auto& sqs = w.raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Execute) return r;
    }
    return std::nullopt;
}

}  // namespace

// LABEL_102: the head's gun and his crew's go; the crew are held (+0x84 bit 0x80) by the
// detail's escort, not banked, their orders gone.
GOC_TEST(e3_submit_holds_the_crew_and_drops_their_guns) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = e3_raid_a_head_with_crew(*w, false, false);
    EXPECT(r.has_value());
    if (!r) return;
    const std::uint32_t off1 = escort_officer_of(*w);
    EXPECT(off1 != 0);
    if (off1 == 0) return;
    EXPECT_EQ(w->orders().queue(off1 - 1)->current()->target_index1, i1(r->man));
    const auto& all = w->entities().all();
    EXPECT_EQ(static_cast<int>(all[r->man].weapon), 0);
    for (std::size_t c : r->crew) {
        const Entity& m = all[c];
        const goc::core::OrderQueue* q = w->orders().queue(c);
        std::printf("  crew %u: arrested %d custody %d escort %u weapon %u orders %d at (%u,%u)\n",
                    i1(c), m.arrested ? 1 : 0, m.custody ? 1 : 0, m.escort_officer, m.weapon,
                    q && q->has_current() ? 1 : 0, m.fine_col, m.fine_row);
        EXPECT(m.arrested);
        EXPECT(!m.custody);
        EXPECT_EQ(m.escort_officer, off1);
        EXPECT_EQ(static_cast<int>(m.weapon), 0);
        EXPECT(!(q && q->has_current()));
    }
}

// 0x583DC0 case 3: while a held crew man is still walking (his walk goal on top, 0x4C5F70
// false) the detail stands at the station; once he is done it banks the head and appends
// every +0x114 man ahead of him to the F.B.I.'s list.
GOC_TEST(e3_station_waits_for_the_crew_then_banks_them_on_the_fbi_list) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = e3_raid_a_head_with_crew(*w, false, false);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    const std::size_t walker = r->crew[1];
    // Keep crew[1] walking (a far leg re-issued every tick) for 8000 ticks.
    const int far_col = all[walker].fine_col > 60 ? 2 : 120;
    bool banked_while_walking = false;
    for (int t = 0; t < 8000; ++t) {
        if (!all[walker].custody)
            w->movement().order_goto(walker, far_col, all[walker].fine_row);
        w->debug_run_ticks(1);
        if (all[r->man].custody) {
            banked_while_walking = true;
            break;
        }
    }
    std::printf("  head %u banked while crew %u walked: %d (escort %u)\n", i1(r->man),
                i1(walker), banked_while_walking ? 1 : 0, escort_officer_of(*w));
    EXPECT(!banked_while_walking);
    EXPECT(escort_officer_of(*w) != 0);
    for (int t = 0; t < 20000 && !all[r->man].custody; ++t) w->debug_run_ticks(1);
    EXPECT(all[r->man].custody);
    EXPECT(on_fbi_list(*w, r->man));
    for (std::size_t c : r->crew) {
        std::printf("  crew %u: custody %d list %d escort %u\n", i1(c),
                    all[c].custody ? 1 : 0, on_fbi_list(*w, c) ? 1 : 0, all[c].escort_officer);
        EXPECT(all[c].custody);
        EXPECT(all[c].arrested);
        EXPECT(on_fbi_list(*w, c));
        EXPECT_EQ(all[c].escort_officer, 0u);
    }
    // The crew go on first (@0x58438A), then the head (@0x5843A4).
    const auto& l = w->justice().fbi_custody();
    const auto at = [&](std::size_t i) { return std::find(l.begin(), l.end(), i1(i)) - l.begin(); };
    EXPECT(at(r->crew[0]) < at(r->man));
    EXPECT(at(r->crew[1]) < at(r->man));
}

// 0x580360 at the F.B.I. weekly: with the case, each crew man is delivered as the head is: on
// the list, a suspect of the case (0x723A10), the press record on the case. SK01-ORDER:
// the custody walk (0x4F4340 @0x4F4710) then sends the crew men home, not wanted, before the
// crime loop's case 4 (@0x4F4A06) marks the case's suspects wanted.
GOC_TEST(e3_fbi_weekly_delivers_the_crew_to_the_case) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = e3_raid_a_head_with_crew(*w, false, false);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    EXPECT(!all[r->man].custody);
    EXPECT(escort_officer_of(*w) != 0);
    w->debug_run_justice_weekly();
    const goc::core::CrimeEvent* c = crime_of(*w, r->case_serial);
    EXPECT(all[r->man].custody);
    EXPECT(names(c, r->man));
    for (std::size_t m : r->crew) {
        std::printf("  crew %u: custody %d list %d suspect %d press %u\n", i1(m),
                    all[m].custody ? 1 : 0, on_fbi_list(*w, m) ? 1 : 0, names(c, m) ? 1 : 0,
                    press_serial_of(*w, m));
        EXPECT(!all[m].custody);
        EXPECT(!on_fbi_list(*w, m));
        EXPECT(all[m].wanted);
        EXPECT(names(c, m));
        EXPECT_EQ(press_serial_of(*w, m), r->case_serial);
    }
}

// ESCORT-CUFF-SOLVE: the detail's cuff solves no police crime naming the head and books no
// press record; at the station the press record is the F.B.I. docket's (0x4F7FC0).
GOC_TEST(e3_detail_cuff_solves_nothing_and_the_station_books_the_fbi_press) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto r = e3_raid_a_head_with_crew(*w, true, true);
    EXPECT(r.has_value());
    if (!r) return;
    const auto& all = w->entities().all();
    for (int t = 0; t < 200 && !all[r->man].arrested; ++t) w->debug_run_ticks(1);
    EXPECT(all[r->man].arrested);
    const goc::core::CrimeEvent* pc = crime_of(*w, r->police_serial);
    EXPECT(pc != nullptr);
    if (!pc) return;
    std::printf("  cuffed: police crime state %d press %u\n", static_cast<int>(pc->state),
                press_serial_of(*w, r->man));
    EXPECT(pc->state == goc::core::CrimeState::Pending);
    EXPECT_EQ(press_serial_of(*w, r->man), 0u);
    for (int t = 0; t < 20000 && !all[r->man].custody; ++t) w->debug_run_ticks(1);
    EXPECT(all[r->man].custody);
    pc = crime_of(*w, r->police_serial);
    std::printf("  banked: police crime state %d press %u (case %u)\n",
                pc ? static_cast<int>(pc->state) : -1, press_serial_of(*w, r->man),
                r->case_serial);
    EXPECT(pc && pc->state == goc::core::CrimeState::Pending);
    EXPECT_EQ(press_serial_of(*w, r->man), r->case_serial);
}

// The street escort's cuff solves nothing and books nothing; its bank books the police press
// (0x746950 case 3).
GOC_TEST(e3_constable_cuff_keeps_the_insert) {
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
    goc::core::CrimeEvent pc;
    pc.serial = w->justice().next_serial();
    w->justice().set_next_serial(pc.serial + 1);
    pc.order_type = 20;
    pc.state = goc::core::CrimeState::Pending;
    pc.owner = 0;
    pc.gang = human_gang(*w);
    pc.suspicion = 50;
    pc.suspects.push_back(i1(man));
    const std::uint32_t serial = pc.serial;
    w->justice().crimes_mutable().push_back(pc);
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
    for (int t = 0; t < 200 && !all[man].arrested; ++t) {
        w->debug_run_ticks(1);
        if (!all[man].arrested) {
            all[man].fine_col = all[cop].fine_col;
            all[man].fine_row = all[cop].fine_row;
        }
    }
    const goc::core::CrimeEvent* c = crime_of(*w, serial);
    std::printf("  man %u: arrested %d crime state %d press %u\n", i1(man),
                all[man].arrested ? 1 : 0, c ? static_cast<int>(c->state) : -1,
                press_serial_of(*w, man));
    EXPECT(all[man].arrested);
    EXPECT(c && c->state == goc::core::CrimeState::Pending);
    EXPECT_EQ(press_serial_of(*w, man), 0u);
}
