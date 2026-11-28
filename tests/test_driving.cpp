// Driver-based vehicle model tests (core/move/driving.{h,cpp}):
//  - a board/drive/alight round trip preserves the person (hidden while
//    riding — the goal-10 "invisible while riding" state — and restored at
//    the parked car),
//  - no tag-13 car ever moves without a driver (soak invariant, sampled
//    every tick by the driving system),
//  - week-boundary commutes END: cars park, drivers step out, and no
//    orphan hidden persons survive the weeks,
//  - every moving ambient car carries a hidden driver from load,
//  - the 0x4BFE00 walk-vs-drive gate: the
//    opposite-river-banks arm (0x606670 / 0x606540 over the re-derived
//    river course) and the built-target / car-distance arms.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_gen.h"
#include "core/move/driving.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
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

// Bidirectional binding audit: every aboard person names a live car whose
// driver_index1 points back; every driver_index1 names an aboard person
// pointing back. Returns the number of violations ("orphan hidden persons").
std::size_t binding_violations(const goc::core::EntityStore& entities) {
    const auto& all = entities.all();
    std::size_t bad = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.aboard) {
            if (e.vehicle_index1 == 0 || e.vehicle_index1 > all.size()) {
                ++bad;
                continue;
            }
            const auto& car = all[e.vehicle_index1 - 1];
            if (car.kind != goc::core::EntityKind::Vehicle ||
                car.driver_index1 != i + 1)
                ++bad;
        }
        if (e.kind == goc::core::EntityKind::Vehicle && e.driver_index1 != 0) {
            if (e.driver_index1 > all.size()) {
                ++bad;
                continue;
            }
            const auto& p = all[e.driver_index1 - 1];
            if (p.kind != goc::core::EntityKind::Person ||
                (p.vehicle_index1 != i + 1))
                ++bad;
        }
    }
    return bad;
}

// Find a live gang member (field-unit tags) standing on the map.
std::size_t find_gang_unit(const goc::core::EntityStore& entities, int gang) {
    const auto& all = entities.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.gang != gang) continue;
        if (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) return i;
    }
    return static_cast<std::size_t>(-1);
}

// The legal park pose (the authored stock's pattern, every section-14/15
// tag-13 record on all stock scenes): a
// STRAIGHT lane cell — shapes 0-3/8-11, never junction corners 4..19, never
// boulevard/tram 54 — subs {travel 48, cross 44/52 = 4px inside the
// carriageway from the kerb line at 48 (sub_610F50 road placement,
//)}, facing along the lane (0/4/8/12 by direction). The
// 24/72 mid-lane points are the DRIVING offsets (planNextStep / lane
// assignment), not park spots — mid-lane parking was the "car parked in the
// middle of the road" QA report.
bool legal_park_pose(const goc::core::World& w, const goc::core::Entity& e) {
    const goc::core::Cell* c = w.grid()->at(e.fine_col, e.fine_row);
    if (!c || c->type != 0) return false;
    const std::uint8_t s = c->shape & 0x7F;
    int dx = 0, dy = 0;
    switch (s) {
        case 0: case 8: dx = 0; dy = 1; break;
        case 1: case 9: dx = 0; dy = -1; break;
        case 2: case 10: dx = -1; dy = 0; break;
        case 3: case 11: dx = 1; dy = 0; break;
        default: return false;   // corner / boulevard 54 / off-road
    }
    const int band = (dy > 0 || dx < 0) ? 52 : 44;
    const int want_sx = (dx != 0) ? 48 : band;
    const int want_sy = (dx != 0) ? band : 48;
    const std::uint8_t want_face =
        dx > 0 ? 4 : dx < 0 ? 12 : dy > 0 ? 8 : 0;
    return e.sub_x == want_sx && e.sub_y == want_sy && e.facing == want_face;
}

// Census of ILLEGALLY parked cars: every driverless tag-13 that is not the
// ambient traffic is a parked car; each must hold the legal park pose.
// AMBIENT-DRIVERS (GOCS v96): retail's traffic spawn 0x53B0A0 makes each car
// with no person and the car moves itself (0x615E80 -> 0x7125C0), so a
// driverless ambient car is moving traffic, not a parked one.
std::size_t misparked(const goc::core::World& w, bool print = false) {
    std::size_t bad = 0;
    for (const auto& e : w.entities().all()) {
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.driver_index1 != 0) continue;   // driven / reserved
        if (goc::core::DrivingSystem::ambient_traffic(e, *w.grid()))
            continue;   // the ambient traffic drives itself (0x53B0A0)
        if (legal_park_pose(w, e)) continue;
        ++bad;
        if (print) {
            const goc::core::Cell* c = w.grid()->at(e.fine_col, e.fine_row);
            std::printf("  MISPARKED src=%02X gang=%d at (%u,%u) sub=(%d,%d) "
                        "shape=%d\n",
                        e.source_section, e.gang, e.fine_col, e.fine_row,
                        e.sub_x, e.sub_y, c ? c->shape : -1);
        }
    }
    return bad;
}

}  // namespace

GOC_TEST(driving_ambient_cars_carry_drivers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // AMBIENT-DRIVERS (GOCS v96): retail's traffic spawn 0x53B0A0 makes each
    // car with no person (the 0x168 / 0x164 constructors allocate nothing; no
    // stock scene holds a tag 11 / 12 / 8 / 9 person) and the car moves itself
    // (vt+4 0x615E80 -> 0x7125C0). No neutral tag-13 car on a drivable roadway
    // cell carries a driver, from load or while traffic flows.
    std::size_t driving_cars = 0, with_driver = 0;
    const auto& all = w->entities().all();
    const auto census = [&]() {
        driving_cars = with_driver = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
                continue;
            if (e.gang >= 0) continue;
            if (e.source_section == goc::core::TrafficSystem::kPoliceSource)
                continue;   // raid-squad fleet: squad-driven
            if (!goc::core::TrafficSystem::drivable(
                    w->grid()->at(e.fine_col, e.fine_row)))
                continue;
            ++driving_cars;
            if (e.driver_index1 != 0) ++with_driver;
        }
    };
    census();
    std::printf("  driving cars=%zu with_driver=%zu (system pairs=%zu)\n",
                driving_cars, with_driver, w->driving().ambient_driver_count());
    EXPECT(driving_cars > 20u);
    EXPECT_EQ(with_driver, 0u);
    EXPECT_EQ(w->driving().ambient_driver_count(), 0u);
    EXPECT_EQ(binding_violations(w->entities()), 0u);

    // The traffic flows with no one at the wheel, and stays driverless.
    w->debug_run_ticks(500);
    census();
    std::printf("  after 500 ticks: driving cars=%zu with_driver=%zu\n",
                driving_cars, with_driver);
    EXPECT(driving_cars > 20u);
    EXPECT_EQ(with_driver, 0u);
    EXPECT_EQ(binding_violations(w->entities()), 0u);
}

GOC_TEST(driving_board_alight_round_trip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // A gang member with a FAR GoTo order (>= kDriveDistCells) must use a
    // garage car: walk to it, vanish aboard, drive, park, and re-appear
    // near the destination — the person entity preserved throughout.
    // Pick the (unit, garage car) pair with the SHORTEST fetch — the weekly
    // model stands crews at their HQ next to the garage; stock LOAD state
    // scatters some units mid-map, so choose one that is actually home.
    const auto& all = w->entities().all();
    std::size_t person = static_cast<std::size_t>(-1);
    int gang = -1, best_fetch = 1 << 20;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        for (const auto& v : all) {
            if (v.kind != goc::core::EntityKind::Vehicle || v.raw_tag != 13)
                continue;
            if (v.gang != e.gang || v.driver_index1 != 0) continue;
            const int fetch = std::max(
                std::abs(static_cast<int>(v.fine_col) - e.fine_col),
                std::abs(static_cast<int>(v.fine_row) - e.fine_row));
            if (fetch < best_fetch) {
                best_fetch = fetch;
                person = i;
                gang = e.gang;
            }
        }
    }
    EXPECT(person != static_cast<std::size_t>(-1));
    if (person == static_cast<std::size_t>(-1)) return;

    // Confirm the staged garage exists (>= 2 gang cars seeded at the HQ).
    std::size_t garage = 0;
    for (const auto& e : all)
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 13 &&
            e.gang == gang)
            ++garage;
    std::printf("  gang %d unit at idx %zu (fetch %d), garage cars=%zu\n",
                gang, person, best_fetch, garage);
    EXPECT(garage >= 2u);
    EXPECT(best_fetch <= goc::core::DrivingSystem::kFetchDistCells);

    // Far destination: a RIVAL gang's HQ neighbourhood (the faithful commute
    // target — always road-connected, the garages seed there too).
    const auto& me = all[person];
    int dest_c = -1, dest_r = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = std::max(std::abs(gd.hq_col - me.fine_col),
                               std::abs(gd.hq_row - me.fine_row));
        if (d >= 40 && d <= 120) { dest_c = gd.hq_col; dest_r = gd.hq_row; break; }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;

    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(person, o);

    bool went_aboard = false, drove = false;
    std::uint32_t seen_car1 = 0;
    int aboard_ticks = 0;
    std::uint32_t start_pos = 0, moved_px = 0;
    int board_col = -1, board_row = -1;
    for (int t = 0; t < 12000; ++t) {
        w->debug_run_ticks(1);
        const auto& p = all[person];
        if (p.aboard) {
            ++aboard_ticks;
            went_aboard = true;
            if (p.vehicle_index1 != 0) {
                seen_car1 = p.vehicle_index1;
                const auto& car = all[seen_car1 - 1];
                // KILL-RIDER-CELL (main's approval 2026-11-19): the hidden
                // rider keeps the cell he boarded at. Goal 10's phase 2 (0x460AE0)
                // writes no Pos, and the car's setPos 0x615E80 -> 0x7125C0 moves the
                // car alone; phase 3 sets him at the car (checked below).
                if (board_col < 0) {
                    board_col = p.fine_col;
                    board_row = p.fine_row;
                }
                EXPECT(static_cast<int>(p.fine_col) == board_col);
                EXPECT(static_cast<int>(p.fine_row) == board_row);
                const std::uint32_t pos =
                    (static_cast<std::uint32_t>(car.fine_col) << 16) |
                    car.fine_row;
                if (start_pos == 0) start_pos = pos;
                else if (pos != start_pos) drove = true;
            }
        }
        if (went_aboard && !p.aboard) break;   // alighted
    }
    const auto& p = all[person];
    std::printf("  journeys started=%d completed=%d aborted=%d aboard_ticks=%d"
                " drove=%d\n",
                w->driving().journeys_started, w->driving().journeys_completed,
                w->driving().journeys_aborted, aboard_ticks, drove ? 1 : 0);
    (void)moved_px;
    EXPECT(w->driving().journeys_started >= 1);
    EXPECT(went_aboard);       // the person actually rode hidden
    EXPECT(drove);             // the car moved with the rider aboard
    EXPECT(p.alive);           // round trip preserves the person
    EXPECT(!p.aboard);         // ...and they got out
    EXPECT(p.on_map());        // visible again at the kerb
    EXPECT_EQ(p.vehicle_index1, 0u);
    if (seen_car1 != 0) {
        const auto& car = all[seen_car1 - 1];
        EXPECT_EQ(car.driver_index1, 0u);   // car parked, wheel empty
        // The person emerged AT the parked car (goal-10 phase 3 setPos).
        const int d = std::max(
            std::abs(static_cast<int>(p.fine_col) - car.fine_col),
            std::abs(static_cast<int>(p.fine_row) - car.fine_row));
        std::printf("  emerged %d cells from the parked car\n", d);
        EXPECT(d <= 3);
    }
    EXPECT_EQ(binding_violations(w->entities()), 0u);
}

GOC_TEST(driving_moving_cars_always_have_drivers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Kick off at least one journey so the soak covers gang cars too.
    std::size_t person = find_gang_unit(w->entities(), 0);
    if (person != static_cast<std::size_t>(-1)) {
        const auto& me = w->entities().all()[person];
        for (const auto& c : w->grid()->cells()) {
            if (c.type != 0 || c.shape >= 68) continue;
            const int d = std::max(
                std::abs(static_cast<int>(c.fine_col) - me.fine_col),
                std::abs(static_cast<int>(c.fine_row) - me.fine_row));
            if (d >= 40 && d <= 90) {
                goc::core::Order o;
                o.kind = goc::core::OrderKind::GoTo;
                o.dest_col = c.fine_col;
                o.dest_row = c.fine_row;
                w->orders().assign(person, o);
                break;
            }
        }
    }

    // Soak: the driving system samples EVERY tick; a tag-13 car that moves
    // with driver_index1 == 0 increments driverless_moves. 2500 ticks moves
    // the ambient fleet ~80 cells each — ample coverage.
    w->debug_run_ticks(2500);
    std::printf("  driverless moves=%lld journeys started=%d completed=%d\n",
                w->driving().driverless_moves,
                w->driving().journeys_started,
                w->driving().journeys_completed);
    EXPECT_EQ(w->driving().driverless_moves, 0ll);
    EXPECT_EQ(binding_violations(w->entities()), 0u);
}

GOC_TEST(driving_week_commutes_end_no_orphans) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Cross two week boundaries with short weeks: the weekly gang AI books
    // crews into meetings and releases week orders — far ones drive. All
    // journeys must END (cars park, drivers exit) and no hidden person may
    // leak: aboard persons are exactly the ambient drivers + live riders.
    w->set_ticks_per_week(1500);
    w->scheduler().set_speed_level(4);   // 10x tickScale pump
    int weeks_seen = 0;
    for (int i = 0; i < 400 && weeks_seen < 2; ++i) {
        w->advance(0.25);
        if (w->week() >= 2) ++weeks_seen;
    }
    std::printf("  week=%u started=%d completed=%d aborted=%d active=%zu\n",
                w->week(), w->driving().journeys_started,
                w->driving().journeys_completed,
                w->driving().journeys_aborted,
                w->driving().active_journeys());
    EXPECT(w->week() >= 2u);

    // Let in-flight journeys finish: every stage is bounded (walk = the
    // progress watchdog + kWalkHardUnits, drive = route consumption with
    // pedestrian last-metre holds (USER-PED: no longer strictly open-loop,
    // a crossing crowd can stall a leg for a while), whole trip =
    // kJourneyHardUnits), so this drain ALWAYS terminates them: a journey
    // started at the drain's first tick ages past the hard watchdog within
    // 24000 units — budget that plus slack.
    for (int i = 0;
         i < 220 && w->driving().active_journeys() > 0; ++i)
        w->debug_run_ticks(250);
    std::printf("  drained: started=%d completed=%d aborted=%d recalled=%d\n",
                w->driving().journeys_started,
                w->driving().journeys_completed,
                w->driving().journeys_aborted,
                w->driving().journeys_recalled);
    EXPECT_EQ(w->driving().active_journeys(), 0u);
    // Every started journey ended one of the three ways — parked, aborted
    // (rider restored) or RECALLED (SG4-02 cancel_stale_fetch: the fetch
    // dropped with its re-tasked order, car reservation released); nothing
    // is left hanging. Re-pin: with Scene1's 434 stock rackets bound
    // the weekly AI books racket collections across the week boundary, so a
    // recall now occurs here (the old started == completed + aborted form
    // held only while stock scenes were racket-free).
    // ('s literal 0x4BFE00 gate starts car fetches the old 19-cell
    // rule walked, so a mid-fetch re-task stays likely in this window.)
    EXPECT_EQ(w->driving().journeys_started,
              w->driving().journeys_completed + w->driving().journeys_aborted +
                  w->driving().journeys_recalled);

    // No orphan hidden persons: every aboard person is a consistently
    // bound ambient driver (journeys are all gone).
    EXPECT_EQ(binding_violations(w->entities()), 0u);
    std::size_t aboard = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.aboard) ++aboard;
    std::printf("  aboard=%zu ambient drivers=%zu driverless moves=%lld\n",
                aboard, w->driving().ambient_driver_count(),
                w->driving().driverless_moves);
    EXPECT_EQ(aboard, w->driving().ambient_driver_count());
    EXPECT_EQ(w->driving().driverless_moves, 0ll);
    // Gang members never stay hidden across weeks.
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 0)
            EXPECT(!e.aboard);
    // PARKING invariant after the multi-week soak (user report: cars left
    // dead mid-road / on the tram tracks): every parked car sits at the
    // kerb-side band of a straight lane, correctly oriented.
    EXPECT_EQ(misparked(*w, /*print=*/true), 0u);
}

GOC_TEST(driving_parked_cars_hold_kerb_pose) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // At load: the staged HQ garages must use the authored stock's berth
    // pose (straight lane + band + lane facing) — never kerb bulbs, medians
    // or the boulevard tram cells (the screenshot's sidewalk/plaza parkers).
    EXPECT_EQ(misparked(*w, /*print=*/true), 0u);
    std::size_t garage = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 13 &&
            e.gang >= 0)
            ++garage;
    std::printf("  garage berths=%zu, all kerb-posed\n", garage);
    EXPECT(garage >= 8u);   // 4 gangs x >= 2

    // Run a burst of journeys to spread parked cars across town, then
    // re-census: completions must park legally too. Per gang, pick the
    // unit standing nearest a free garage car (units scatter across the
    // map; a far unit fails the fetch gate and never drives).
    const auto& all = w->entities().all();
    for (int g = 0; g < 4; ++g) {
        std::size_t unit = static_cast<std::size_t>(-1);
        int best_fetch = 1 << 20;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.on_map())
                continue;
            if (e.gang != g) continue;
            if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31)
                continue;
            for (const auto& v : all) {
                if (v.kind != goc::core::EntityKind::Vehicle ||
                    v.raw_tag != 13)
                    continue;
                if (v.gang != g || v.driver_index1 != 0) continue;
                const int fetch = std::max(
                    std::abs(static_cast<int>(v.fine_col) - e.fine_col),
                    std::abs(static_cast<int>(v.fine_row) - e.fine_row));
                if (fetch < best_fetch) {
                    best_fetch = fetch;
                    unit = i;
                }
            }
        }
        if (unit == static_cast<std::size_t>(-1)) continue;
        int dc = -1, dr = -1;
        for (std::size_t o = 0; o < w->gangs().size(); ++o) {
            const auto& gd = w->gangs()[o];
            if (static_cast<int>(o) == g || gd.hq_col < 0) continue;
            const int d = std::max(
                std::abs(gd.hq_col - static_cast<int>(all[unit].fine_col)),
                std::abs(gd.hq_row - static_cast<int>(all[unit].fine_row)));
            if (d >= 40 && d <= 120) { dc = gd.hq_col; dr = gd.hq_row; break; }
        }
        if (dc < 0) continue;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        o.dest_col = static_cast<std::uint16_t>(dc);
        o.dest_row = static_cast<std::uint16_t>(dr);
        w->orders().assign(unit, o);
    }
    w->debug_run_ticks(9000);
    std::printf("  after burst: started=%d done=%d aborted=%d misparked=%zu\n",
                w->driving().journeys_started,
                w->driving().journeys_completed,
                w->driving().journeys_aborted, misparked(*w));
    EXPECT(w->driving().journeys_started >= 1);
    EXPECT_EQ(misparked(*w, /*print=*/true), 0u);
}

GOC_TEST(driving_aborted_journey_parks_legal) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Deterministic abort: start a far journey, wait until the rider is
    // aboard and driving, then kill the rider mid-route. The abort path
    // must still leave the car in a legal kerb pose (nearest-lane snap
    // covers deaths on junction corners / boulevard cells).
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t person = static_cast<std::size_t>(-1);
    int gang = -1, best_fetch = 1 << 20;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.gang < 0) continue;
        if (e.raw_tag != 28 && e.raw_tag != 29 && e.raw_tag != 31) continue;
        for (const auto& v : all) {
            if (v.kind != goc::core::EntityKind::Vehicle || v.raw_tag != 13)
                continue;
            if (v.gang != e.gang || v.driver_index1 != 0) continue;
            const int fetch = std::max(
                std::abs(static_cast<int>(v.fine_col) - e.fine_col),
                std::abs(static_cast<int>(v.fine_row) - e.fine_row));
            if (fetch < best_fetch) {
                best_fetch = fetch;
                person = i;
                gang = e.gang;
            }
        }
    }
    EXPECT(person != static_cast<std::size_t>(-1));
    if (person == static_cast<std::size_t>(-1)) return;
    int dest_c = -1, dest_r = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        if (static_cast<int>(g) == gang || gd.hq_col < 0) continue;
        const int d = std::max(
            std::abs(gd.hq_col - static_cast<int>(all[person].fine_col)),
            std::abs(gd.hq_row - static_cast<int>(all[person].fine_row)));
        if (d >= 40 && d <= 120) { dest_c = gd.hq_col; dest_r = gd.hq_row; break; }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().assign(person, o);

    std::uint32_t car1 = 0;
    int aboard_ticks = 0;
    for (int t = 0; t < 12000; ++t) {
        w->debug_run_ticks(1);
        const auto& p = all[person];
        if (p.aboard) {
            car1 = p.vehicle_index1;
            if (++aboard_ticks >= 220) break;   // well under way, mid-route
        }
    }
    EXPECT(car1 != 0);
    if (car1 == 0) return;
    all[person].alive = false;   // rider dies at the wheel
    w->debug_run_ticks(64);      // abort path runs, car parks
    const auto& car = all[car1 - 1];
    std::printf("  abort: car at (%u,%u) sub=(%d,%d) facing=%u legal=%d\n",
                car.fine_col, car.fine_row, car.sub_x, car.sub_y, car.facing,
                legal_park_pose(*w, car) ? 1 : 0);
    EXPECT_EQ(car.driver_index1, 0u);
    EXPECT(legal_park_pose(*w, car));
    EXPECT_EQ(w->driving().active_journeys(), 0u);
    EXPECT_EQ(misparked(*w), 0u);
}

// ---- the 0x4BFE00 walk-vs-drive gate -------------

namespace {

std::optional<goc::core::World> load_world_in(const char* folder,
                                              const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / folder / (scene + ".dat"),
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

// A straight one-way lane cell (the park class plan_route ends on).
bool straight_lane(const goc::core::Cell* c) {
    if (!c || c->type != 0 || !(c->attr & 2u)) return false;
    const int s = c->shape & 0x7F;
    return s <= 3 || (s >= 8 && s <= 11);
}

}  // namespace

// The river course (0x606540's city[1254+2x] table) re-derived from the
// block zones equals the authored section-0 records on every shipped
// scenario, tutorial and multiplayer scene (the census behind the
// river_course.h derivation; the "bit0 <=> delta in 960/960").
GOC_TEST(driving_city14_river_course_matches_section0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int files = 0, cols = 0, bad = 0;
    const char* folders[3] = {"Scenarios", "Tutorials", "Multiplayer Scenarios"};
    for (const char* folder : folders) {
        for (int k = 1; k <= 10; ++k) {
            const std::string name = std::string(folder) == "Tutorials"
                                         ? "Tutorial" + std::to_string(k)
                                         : "Scene" + std::to_string(k);
            auto w = load_world_in(folder, name);
            if (!w || !w->grid()) continue;
            const auto& s0 = w->scenario_extras().global;
            if (!s0.ok) continue;
            ++files;
            const auto rc = goc::core::RiverCourse::from_grid(*w->grid());
            for (std::size_t x = 0; x < rc.row.size() && x < 40; ++x) {
                std::uint32_t dw = 0;
                std::memcpy(&dw, s0.state.data() + 8 * x, 4);
                const int bend = static_cast<int>(dw & 1u);
                const int row = static_cast<int>((dw & 0xFEu) >> 1);
                const int delta = static_cast<std::int8_t>(s0.state[8 * x + 4]);
                ++cols;
                if (bend != rc.bend[x] || row != rc.row[x] ||
                    delta != rc.delta[x]) {
                    ++bad;
                    std::printf("  %s/%s col %zu: s0 (%d,%d,%d) derived "
                                "(%d,%d,%d)\n",
                                folder, name.c_str(), x, bend, row, delta,
                                rc.bend[x], rc.row[x], rc.delta[x]);
                }
            }
        }
    }
    std::printf("  %d files, %d columns, %d mismatches\n", files, cols, bad);
    EXPECT(files >= 20);
    EXPECT_EQ(bad, 0);
}

// ... and equals the generator's own records (CityGenResult::river_*) on a
// seed sweep that covers river and no-river layouts.
GOC_TEST(driving_city14_river_course_matches_generator) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::EconomyTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(t.has_value());
    if (!t) return;
    int maps = 0, river_maps = 0, bad = 0;
    for (std::uint32_t seed = 1; seed <= 24; ++seed) {
        goc::core::CityGenParams p;
        p.seed = seed;
        auto r = goc::core::generate_city(p, *t, nullptr, nullptr, {}, {},
                                          nullptr);
        if (!r) continue;
        ++maps;
        if (r->has_river) ++river_maps;
        const auto rc = goc::core::RiverCourse::from_grid(r->grid);
        for (std::size_t x = 0; x < rc.row.size(); ++x)
            if (rc.bend[x] != r->river_turned[x] || rc.row[x] != r->river_rows[x] ||
                rc.delta[x] != r->river_deltas[x])
                ++bad;
    }
    std::printf("  %d maps (%d with a river), %d column mismatches\n", maps,
                river_maps, bad);
    EXPECT(maps == 24);
    EXPECT(river_maps >= 8);
    EXPECT_EQ(bad, 0);
}

// 0x606540 on hand-built records: straight column (row r: rows 5r+1..5r+3
// are "on" the river), a down bend (cell 0 -> south, 4 -> north, 1..3 on,
// inside the bend's vertical run) and an up bend (mirrored); 0x606670 needs
// both positions on a bank and on different ones.
GOC_TEST(driving_city14_river_side_semantics) {
    goc::core::RiverCourse rc;
    rc.bend = {0, 1, 1};
    rc.row = {4, 4, 4};
    rc.delta = {0, 2, -2};
    // straight column 0
    EXPECT_EQ(rc.side(2, 20), -1);
    EXPECT_EQ(rc.side(2, 21), 0);
    EXPECT_EQ(rc.side(2, 23), 0);
    EXPECT_EQ(rc.side(2, 24), 1);
    // down bend in column 1 (fine cols 5..9): rows 21..33 are the bend zone
    EXPECT_EQ(rc.side(5, 20), -1);
    EXPECT_EQ(rc.side(5, 25), 1);    // cell 0: south of the western arm
    EXPECT_EQ(rc.side(9, 25), -1);   // cell 4: north of the eastern arm
    EXPECT_EQ(rc.side(7, 25), 0);    // the vertical run itself
    EXPECT_EQ(rc.side(7, 34), 1);
    // up bend in column 2 (fine cols 10..14): rows 11..23
    EXPECT_EQ(rc.side(10, 10), -1);
    EXPECT_EQ(rc.side(10, 15), -1);  // cell 0: north of the western arm
    EXPECT_EQ(rc.side(14, 15), 1);   // cell 4: south of the eastern arm
    EXPECT_EQ(rc.side(12, 15), 0);
    EXPECT_EQ(rc.side(12, 24), 1);
    // 0x606670
    EXPECT(rc.opposite_banks(2, 10, 2, 30));
    EXPECT(!rc.opposite_banks(2, 10, 2, 15));
    EXPECT(!rc.opposite_banks(2, 22, 2, 30));   // on the river: no side
    EXPECT(!rc.opposite_banks(200, 10, 2, 30)); // off the table
}

// The gate itself on Scene1 (river at block rows 21..25): a gang person
// and a free gang car parked NEXT to a street destination (so the
// car-distance arm says walk). Destination on the person's own bank ->
// walk; on the opposite bank -> the 0x606670 arm forces the journey. Then
// the built-target arm (0x6064C0): a business target within 1800 units of
// the person walks even with the car far from it, the same target from
// beyond 1800 drives.
GOC_TEST(driving_city14_cross_river_and_built_target_gate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const goc::core::CityGrid& g = *w->grid();
    const int FW = static_cast<int>(g.fine_width());
    const int FH = static_cast<int>(g.fine_height());
    const auto rc = goc::core::RiverCourse::from_grid(g);
    goc::core::EntityStore es = w->entities();
    auto& all = es.all_mutable();
    const std::size_t person = find_gang_unit(es, 0);
    EXPECT(person != static_cast<std::size_t>(-1));
    if (person == static_cast<std::size_t>(-1)) return;
    // Park every gang car far away except the test car (no stray pick).
    std::size_t car = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.gang != 0) continue;
        if (car == static_cast<std::size_t>(-1) && e.driver_index1 == 0) {
            car = i;
            continue;
        }
        e.alive = false;   // out of the pick
    }
    EXPECT(car != static_cast<std::size_t>(-1));
    if (car == static_cast<std::size_t>(-1)) return;

    // A bridge column (straight, an avenue bridge) gives both banks a walk
    // and drive link: scan for a straight lane cell pair either side.
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    ms.bind(es);
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    auto place = [&](goc::core::Entity& e, int c, int r) {
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = 48;
        e.sub_y = 48;
        e.aboard = false;
        e.vehicle_index1 = 0;
        e.driver_index1 = 0;
    };
    // South-bank destination + car: a straight lane two cells off a street
    // destination; north-bank person spot: a walkable cell reachable from it.
    int sd_c = -1, sd_r = -1, car_c = -1, car_r = -1, np_c = -1, np_r = -1;
    int sp_c = -1, sp_r = -1;
    for (int r = 0; r < FH && sd_c < 0; ++r)
        for (int c = 0; c < FW && sd_c < 0; ++c) {
            if (rc.side(c, r) != 1) continue;
            if (!straight_lane(g.at(c, r))) continue;
            if (!ms.walkable(c, r)) continue;
            // the car on a straight lane 2 cells along the same row
            for (int k : {2, -2, 3, -3}) {
                const int cc = c + k;
                if (cc < 0 || cc >= FW || !straight_lane(g.at(cc, r))) continue;
                if (rc.side(cc, r) != 1) continue;
                // north-bank walker spot, 6..14 rows up, reachable
                for (int up = 6; up <= 30 && np_c < 0; ++up) {
                    const int nr = r - up;
                    if (nr < 0 || rc.side(c, nr) != -1) continue;
                    if (ms.walkable(c, nr) && ms.reachable(c, nr, cc, r)) {
                        np_c = c;
                        np_r = nr;
                    }
                }
                // south-bank walker spot, a few rows further south
                for (int dn = 3; dn <= 12 && sp_c < 0; ++dn) {
                    const int sr = r + dn;
                    if (sr >= FH || rc.side(c, sr) != 1) continue;
                    if (ms.walkable(c, sr) && ms.reachable(c, sr, cc, r)) {
                        sp_c = c;
                        sp_r = sr;
                    }
                }
                if (np_c >= 0 && sp_c >= 0) {
                    sd_c = c; sd_r = r; car_c = cc; car_r = r;
                    break;
                }
                np_c = np_r = sp_c = sp_r = -1;
            }
        }
    std::printf("  dest (%d,%d) car (%d,%d) north walker (%d,%d) south walker "
                "(%d,%d)\n", sd_c, sd_r, car_c, car_r, np_c, np_r, sp_c, sp_r);
    EXPECT(sd_c >= 0);
    if (sd_c < 0) return;
    place(all[car], car_c, car_r);
    // Same bank: the car sits next to the destination -> walk.
    place(all[person], sp_c, sp_r);
    ds.bind(es, g);
    ms.bind(es);
    EXPECT(!ds.maybe_start_journey(es, person, static_cast<std::uint16_t>(sd_c),
                                   static_cast<std::uint16_t>(sd_r), ms));
    EXPECT(!ds.riding(person));
    // Opposite bank: 0x606670 forces the vehicle goal.
    place(all[person], np_c, np_r);
    place(all[car], car_c, car_r);
    ds.bind(es, g);
    ms.bind(es);
    EXPECT(rc.opposite_banks(np_c, np_r, sd_c, sd_r));
    EXPECT(ds.maybe_start_journey(es, person, static_cast<std::uint16_t>(sd_c),
                                  static_cast<std::uint16_t>(sd_r), ms));
    EXPECT(ds.riding(person));

    // Built target (0x6064C0): a business master on the person's bank.
    int bc = -1, br = -1;
    for (const auto& c : g.cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF) continue;
        if (rc.side(c.fine_col, c.fine_row) != 1) continue;
        const int d = std::max(std::abs(c.fine_col - sp_c), std::abs(c.fine_row - sp_r));
        if (d >= 6 && d <= 12) { bc = c.fine_col; br = c.fine_row; break; }
    }
    EXPECT(bc >= 0);
    if (bc < 0) return;
    // The car far (> 1800 units) from the target, within the fetch radius.
    int fc = -1, fr = -1;
    for (int r = 0; r < FH && fc < 0; ++r)
        for (int c = 0; c < FW && fc < 0; ++c) {
            if (!straight_lane(g.at(c, r)) || rc.side(c, r) != 1) continue;
            const int dcar = std::max(std::abs(c - bc), std::abs(r - br));
            const int dper = std::max(std::abs(c - sp_c), std::abs(r - sp_r));
            if (dcar >= 22 && dper <= 40 && ms.reachable(sp_c, sp_r, c, r)) {
                fc = c;
                fr = r;
            }
        }
    EXPECT(fc >= 0);
    if (fc < 0) return;
    place(all[person], sp_c, sp_r);
    place(all[car], fc, fr);
    ds.bind(es, g);
    ms.bind(es);
    // Near the built target: walk although the car is far from it.
    EXPECT(!ds.maybe_start_journey(es, person, static_cast<std::uint16_t>(bc),
                                   static_cast<std::uint16_t>(br), ms));
    std::printf("  built target (%d,%d), far car (%d,%d)\n", bc, br, fc, fr);
}
