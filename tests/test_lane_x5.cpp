// (wave 35): the police leftovers. SOUND-LABEL (the kind-0x1E bark row),
// RAID-TICK (the police squad's raid order 0x7477D0), EMPLOY-POLICE-AREA (the
// lawyer's area order 0x26) and LANE-CHAIN (the in-cell lane chain).
// "X5".
#include <algorithm>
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

#include "core/police/payroll.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/sound_events.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::RaidSquad;
using goc::core::RaidSquadPhase;
using goc::core::Telegram;
using goc::data::Bytes;
using goc::game::OrderBarks;
using goc::game::order_barks;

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

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// test_police_squads.cpp's site: an operational type-12 premises 8..24 cells
// from a precinct stack (4+ officers in one cell).
Cell* install_operational_premises(goc::core::World& w, int gang) {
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

void seed_racket_case(goc::core::World& w, const Cell& host, int gang) {
    goc::core::CrimeEvent c;
    c.serial = w.justice().next_serial();
    w.justice().set_next_serial(c.serial + 1);
    c.order_type = 57;   // 0x4F7750: illegal type 12 -> row 57
    c.state = goc::core::CrimeState::Solved;
    c.owner = 1;
    c.gang = gang;
    c.suspicion = 100;
    c.col = static_cast<std::uint16_t>(host.fine_col);
    c.row = static_cast<std::uint16_t>(host.fine_row);
    w.justice().crimes_mutable().push_back(c);
}

int count_raid_telegrams(goc::core::World& w) {
    int n = 0;
    for (const Telegram& t : w.telegram_feed().composed())
        // X6 (main's approval): the FBI detail's notify 22 is 0x480C60 (0x4C9A60 case 22).
        if (t.message == "The F.B.I. are raiding my site!") ++n;
    w.telegram_feed().composed().clear();
    return n;
}

}  // namespace

// SOUND-LABEL: retail's kind-0x1E executors (the gang man's 0x4CB0C0, the
// police squad's 0x747290) never call 0x401F32, so a guard leaving his post is
// silent. Sound 12 (Raid2) belongs to the raid ticks 0x7477D0 / 0x584940. The
// issue ack (Uh-Huh / Ah-Ah) stays.
GOC_TEST(x5_guard_position_has_no_completion_bark) {
    const OrderBarks* ob = order_barks(0x1E);
    EXPECT(ob != nullptr);
    if (ob == nullptr) return;
    EXPECT(!ob->complete.valid());
    EXPECT(!ob->fail.valid());
    EXPECT_EQ(static_cast<int>(ob->issue.base), 8);
    EXPECT_EQ(static_cast<int>(ob->issue.count), 2);
}

// RAID-TICK: the gathered squad starts the Raid order's phase 3 (0x7477D0): the
// notify-22 telegram and sound 12 at once, then the +8 word (CrimeTime[0x15] =
// 500) counts down by the speed byte, and only then does 0x748C20 (the site's
// work: the teardown, the wanted flags, the arrests) run. At base the work ran
// on the tick the squad gathered.
GOC_TEST(x5_raid_squad_dwells_crime_time_before_the_site_work) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang(*w);
    Cell* host = install_operational_premises(*w, hg);
    EXPECT(host != nullptr);
    if (!host) return;
    w->debug_run_ticks(2);
    (void)count_raid_telegrams(*w);
    (void)w->take_raid_barks();
    seed_racket_case(*w, *host, hg);
    w->debug_run_police_raids();
    EXPECT_EQ(w->raid_squads().squads().size(), 1u);
    if (w->raid_squads().squads().empty()) return;

    // Travel until the squad stands gathered (phase 3 starts).
    int t = 0;
    for (; t < 12000; ++t) {
        w->debug_run_ticks(1);
        const auto& sqs = w->raid_squads().squads();
        if (sqs.empty() || sqs.front().phase != RaidSquadPhase::Travel) break;
    }
    const auto& sqs = w->raid_squads().squads();
    EXPECT(!sqs.empty());
    if (sqs.empty()) return;
    std::printf("  gathered after %d ticks, phase %u\n", t,
                static_cast<unsigned>(sqs.front().phase));
    EXPECT(sqs.front().phase == RaidSquadPhase::Execute);
    // The work has not run yet: the site stands, nobody is led away.
    EXPECT(host->premises.has_value());
    // The entry's notify 22 (Msg_FbiRaid for the human's site, X6.1) and sound 12
    // at the squad's leader.
    const auto barks = w->take_raid_barks();
    EXPECT_EQ(barks.size(), 1u);
    if (!barks.empty()) {
        EXPECT_EQ(static_cast<int>(barks.front().bark), 12);
        EXPECT_EQ(barks.front().entity_index + 1, sqs.front().members.front().index1);
    }
    w->debug_run_ticks(1);   // the composer's drain
    EXPECT_EQ(count_raid_telegrams(*w), 1);
    // The dwell: 500 ticks at speed 1 (the entry tick, then +8 -= 1 while
    // > 0, the work on the tick after it reaches 0).
    // X6 (main's approval): the work books window bit 0x80 (0x584940) and the
    // weekly pass razes the cell, so the dwell runs from phase 3 to the booking.
    int dwell = 1;
    while (host->pending_disposal() != 1 && dwell < 2000) {
        w->debug_run_ticks(1);
        ++dwell;
    }
    std::printf("  site work %d ticks after the phase-3 entry\n", dwell);
    EXPECT_EQ(dwell, 501);
    EXPECT(host->premises.has_value() && host->pending_disposal() == 1);
    EXPECT_EQ(static_cast<int>(host->pending_disposal()), 1);
    // One telegram per raid: the work files none of its own.
    w->debug_run_ticks(1);
    EXPECT_EQ(count_raid_telegrams(*w), 0);
    EXPECT(w->take_raid_barks().empty());
}

namespace {

// A street officer of Scene1 (tag 17 / 18 on a type-0 cell, once the beats walk), and a lawyer of gang g on his
// cell with an Employ Police order over the constable's block (page 0x1A's
// 40x32 bitmap).
struct EmployRig {
    std::size_t cop = SIZE_MAX;
    std::size_t law = SIZE_MAX;
    int g = -1;
};

EmployRig employ_rig(goc::core::World& w) {
    EmployRig r;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human) {
            r.g = static_cast<int>(g);
            break;
        }
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const goc::core::CityGrid& grid = *w.grid();
    for (std::size_t i = 0; i < ents.all().size() && r.cop == SIZE_MAX; ++i) {
        const Entity& p = ents.all()[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() ||
            (p.raw_tag != 17 && p.raw_tag != 18))
            continue;
        const Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) r.cop = i;
    }
    if (r.cop == SIZE_MAX || r.g < 0) return r;
    Entity law;
    law.id = 0xEE500000u + static_cast<std::uint32_t>(ents.size());
    law.kind = EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = r.g;
    law.loyalty = 200;
    law.fine_col = ents.all()[r.cop].fine_col;
    law.fine_row = ents.all()[r.cop].fine_row;
    ents.add(law);
    r.law = ents.size() - 1;
    w.orders().bind(ents, true);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()),
                  static_cast<std::uint16_t>(grid.height()));
    o.area.set(law.fine_col / 5, law.fine_row / 5);
    w.orders().clear(r.law);
    w.orders().assign(r.law, o);
    return r;
}

}  // namespace

// EMPLOY-POLICE-AREA: the area order (0x75FFF0 + 0x75E0E0). The lawyer walks to
// pavement points of the set blocks (0x760560); on the walk the ring search
// (0x7607C0 / 0x760690) finds an officer not on the gang's payroll, who
// consents when hostility - fear <= the lawyer's +0x80 (0x74A090); the lawyer
// runs to him, waits 160..319 ticks and enlists him (0x75D3B0), then walks on:
// the order never ends by itself. At base an order with an area and no named
// officer failed at once.
GOC_TEST(x5_employ_police_area_order_finds_and_enlists_an_officer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    const EmployRig r = employ_rig(*w);
    EXPECT(r.cop != SIZE_MAX && r.law != SIZE_MAX);
    if (r.cop == SIZE_MAX || r.law == SIZE_MAX) return;
    const auto G = static_cast<std::size_t>(r.g);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (Entity& p : all)
        if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
            p.attitude_hostility[G] = 128;   // hostility - fear = 0 <= +0x80
            p.attitude_fear[G] = 128;
        }
    bool enlisted = false;
    int t = 0;
    for (; t < 3000 && !enlisted; ++t) {
        w->debug_run_ticks(1);
        enlisted = !w->entities().all()[r.law].payroll.empty();
    }
    std::printf("  first officer enlisted after %d ticks\n", t);
    EXPECT(enlisted);
    const goc::core::OrderQueue* q = w->orders().queue(r.law);
    EXPECT(q != nullptr && q->has_current());
    if (q != nullptr && q->has_current()) {
        EXPECT(q->current()->kind == goc::core::OrderKind::EmployPolice);
        EXPECT_EQ(static_cast<int>(q->current()->phase()), 0);   // walks on
    }
    if (enlisted) {
        const std::uint32_t o1 = w->entities().all()[r.law].payroll.front().officer_index1;
        EXPECT(o1 > 0 && o1 <= all.size());
        if (o1 > 0 && o1 <= all.size())
            EXPECT(goc::core::on_payroll_of(all[o1 - 1], r.g));
    }
}

// EMPLOY-POLICE-AREA: 0x74A090 refuses when hostility - fear beats the lawyer's
// +0x80; the refusal raises the officer's hostility by 16 (vt+0x6C), and he is
// asked again on the next search. Nobody is enlisted.
GOC_TEST(x5_employ_police_refusal_raises_hostility) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    const EmployRig r = employ_rig(*w);
    EXPECT(r.cop != SIZE_MAX && r.law != SIZE_MAX);
    if (r.cop == SIZE_MAX || r.law == SIZE_MAX) return;
    const auto G = static_cast<std::size_t>(r.g);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (Entity& p : all)
        if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
            p.attitude_hostility[G] = 200;   // 200 - 0 > 128
            p.attitude_fear[G] = 0;
            p.attitude_crime[G] = 0;         // no 0x7615F0 file
        }
    // The asked officer holds his cell, so the lawyer's search 0x7607C0 (his own cell
    // first) reaches him on every tick of the walk leg, whatever his patrol leg draws.
    w->movement().set_pinned(r.cop, true);
    for (int t = 0; t < 400; ++t) w->debug_run_ticks(1);
    EXPECT(w->entities().all()[r.law].payroll.empty());
    int raised = 0;
    for (const Entity& p : w->entities().all())
        if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18) &&
            p.attitude_hostility[G] > 200)
            ++raised;
    std::printf("  officers whose hostility rose: %d\n", raised);
    EXPECT(raised >= 1);
    EXPECT_EQ(static_cast<int>(w->entities().all()[r.cop].attitude_hostility[G]), 255);
    const goc::core::OrderQueue* q = w->orders().queue(r.law);
    EXPECT(q != nullptr && q->has_current());
}

// SIM6-BACKUP (main's row, lane/s34's sim6 stand of 3,040 ticks): the car route
// BFS 0x5F6880 (L266-273) refuses only buildings and shapes 20, 41, >= 0x38, so
// retail's cars cross a boulevard over its median where the road runs (shape
// 37..39 with the road-net bit). The recode's router fenced the medians out and
// every east-west road stopped at Scene1's boulevard columns 157 and 177: a
// police car sent from the HQ to (179,50) parked 25 cells short at (154,45).
GOC_TEST(x5_police_ride_crosses_the_boulevards) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(2);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    std::size_t car = SIZE_MAX, cop = SIZE_MAX;
    for (std::size_t i = 0; i < ents.all().size(); ++i) {
        const Entity& e = ents.all()[i];
        if (car == SIZE_MAX && e.kind == EntityKind::Vehicle && (e.id >> 24) == 0xFCu &&
            e.alive && e.driver_index1 == 0)
            car = i;   // a precinct fleet car (seed_police_cars)
        if (cop == SIZE_MAX && e.kind == EntityKind::Person && e.alive && e.on_map() &&
            e.raw_tag == 17)
            cop = i;
    }
    EXPECT(car != SIZE_MAX && cop != SIZE_MAX);
    if (car == SIZE_MAX || cop == SIZE_MAX) return;
    w->orders().clear(cop);
    Entity& p = ents.all_mutable()[cop];
    p.fine_col = ents.all()[car].fine_col;
    p.fine_row = ents.all()[car].fine_row;
    std::printf("  car %zu at (%u,%u)\n", car, ents.all()[car].fine_col, ents.all()[car].fine_row);
    EXPECT(w->driving().start_squad_ride(ents, cop, car, 179, 50, w->movement()));
    for (int t = 0; t < 24000 && w->driving().riding(cop); ++t) w->debug_run_ticks(1);
    const Entity& c = ents.all()[car];
    const int d = std::max(std::abs(static_cast<int>(c.fine_col) - 179),
                           std::abs(static_cast<int>(c.fine_row) - 50));
    std::printf("  parked at (%u,%u), %d cells from (179,50)\n", c.fine_col, c.fine_row, d);
    EXPECT(c.fine_col > 177);   // across both boulevards
    EXPECT(d <= 2);
}

// SIM6-BACKUP: 0x744A70 (disasm 0x744A84..0x744B0C), the squad's move: the car
// only when it stands more than 1800 (0x708) fine units from the point on an axis,
// or across the river; else the squad walks. The same gate as 0x4BFE00.
GOC_TEST(x5_squad_move_takes_the_car_beyond_1800_units) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    Entity p, car;
    p.kind = EntityKind::Person;
    car.kind = EntityKind::Vehicle;
    p.fine_col = car.fine_col = 100;
    p.fine_row = car.fine_row = 50;
    p.sub_x = car.sub_x = 48;
    p.sub_y = car.sub_y = 48;
    // Along one row (one bank): 18 cells (1728 units) walks, 19 (1824) drives.
    EXPECT(!w->driving().vehicle_wanted(p, car, 118, 50));
    EXPECT(w->driving().vehicle_wanted(p, car, 119, 50));
    EXPECT(!w->driving().vehicle_wanted(p, car, 82, 50));
    EXPECT(w->driving().vehicle_wanted(p, car, 81, 50));
}
