// Traffic tests: ambient tag-13 cars drive the directed lane net continuously
// — population scales with the road net, cars stay on drivable cells with
// lane-legal facings, one car per cell, edge recycling keeps the flow, and a
// seeded RNG makes the whole system deterministic.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

// (sec. 8): a stock scene's road traffic is its section-14 cars
// and vans; these pins used to watch the spawn_ambient top-up, gone there.
bool lane_stock(const goc::core::Entity& e) {
    if (e.raw_tag != 12 && e.raw_tag != 13) return false;   // section 14 has the trams too
    return e.source_section == 14 || e.source_section == goc::core::TrafficSystem::kAmbientSource;
}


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

bool lane_legal_facing(std::uint8_t f) {
    return f == 0 || f == 4 || f == 8 || f == 12;
}

// Roadway whitelist pinned INDEPENDENTLY of TrafficSystem::drivable: directed
// lanes 0-3/8-11, junction corners 4..19, boulevard through lane 54. Cars on
// kerb bulbs (20), medians (37/38), alleys (41) or pavement/forecourt cells
// (>= 0x38) — or any non-type-0 cell — are regressions (QA: "cars on
// footpaths / through buildings").
bool roadway_cell(const goc::core::Cell* c) {
    if (!c || c->type != 0 || c->shape == 0xFF) return false;
    return c->shape <= 19 || c->shape == 54;
}

// Facing must point along the motion axis per the furniture-bank facing order
// (empirical contact sheet: f0=NW, f4=NE, f8=SE, f12=SW; screen +col=NE,
// +row=SE). QA: "cars are driving backwards".
bool facing_matches_motion(std::uint8_t facing, int dcol, int drow) {
    if (dcol > 0) return facing == 4;
    if (dcol < 0) return facing == 12;
    if (drow > 0) return facing == 8;
    if (drow < 0) return facing == 0;
    return true;   // no net motion this sample: any lane facing is fine
}

// ---- wide-road (avenue/boulevard) lane model, pinned INDEPENDENTLY of
// TrafficSystem (the Scene1
// anatomy probe):
//   avenue bands are 5-cell one-way half bands — vertical x%5 =
//   [8 kerb S | 54 S | 38 median | 54 N | 9 kerb N], horizontal y%5 =
//   [10 W | 54 W | 37 median | 54 E | 11 E]; corner shapes carry a
//   position-independent two-direction entry pair (Route_scanForTurn sets).
enum : std::uint8_t { kE = 1, kW = 2, kS = 4, kN = 8 };

// Band membership derived from the median shapes (38 = vertical-band median
// column, 37 = horizontal-band median row).
struct BandSets {
    std::vector<char> vcol, hrow;
};

BandSets derive_bands(const goc::core::CityGrid& g) {
    BandSets b;
    b.vcol.assign((g.fine_width() + 4) / 5, 0);
    b.hrow.assign((g.fine_height() + 4) / 5, 0);
    for (const auto& c : g.cells()) {
        if (c.type != 0) continue;
        if (c.shape == 38) b.vcol[c.fine_col / 5] = 1;
        if (c.shape == 37) b.hrow[c.fine_row / 5] = 1;
    }
    return b;
}

// (0x5F6880: the cell test 005F6880.txt:277-283 admits 54 and the
// medians, the merge rows :289-375): a street crosses an avenue band on its
// lane rows. A vertical band's 54 / 38 cells on y%5 == 4 also take W and on
// y%5 == 0 E (a row band's 54 / 37 on x%5 == 4 S, x%5 == 0 N), where the
// street's lane meets the band's entry edge. Avenue x avenue cells excluded.
std::uint8_t crossing_dirs(const goc::core::CityGrid& g, const goc::core::Cell* c,
                           const BandSets& b) {
    if (!c || c->type != 0) return 0;
    const int x = c->fine_col, y = c->fine_row;
    const bool v = b.vcol[static_cast<std::size_t>(x / 5)] != 0;
    const bool h = b.hrow[static_cast<std::size_t>(y / 5)] != 0;
    if (v == h) return 0;
    const auto road = [&](int cx, int cy) {
        if (cx < 0 || cy < 0) return false;
        const goc::core::Cell* e =
            g.at(static_cast<std::uint32_t>(cx), static_cast<std::uint32_t>(cy));
        return e && e->type == 0 && (e->shape <= 19 || e->shape == 54);
    };
    if (v && x % 5 >= 1 && x % 5 <= 3 && (c->shape == 54 || c->shape == 38)) {
        const int x0 = x - x % 5;
        if (y % 5 == 4 && road(x0 + 4, y)) return kW;
        if (y % 5 == 0 && road(x0, y)) return kE;
    }
    if (h && y % 5 >= 1 && y % 5 <= 3 && (c->shape == 54 || c->shape == 37)) {
        const int y0 = y - y % 5;
        if (x % 5 == 4 && road(x, y0)) return kS;
        if (x % 5 == 0 && road(x, y0 + 4)) return kN;
    }
    return 0;
}

// Legal ENTRY directions for a cell; 0 = ambient cars must never enter
// (medians 37/38/39 off the street crossings, kerb bulbs 20, alleys 41,
// pavements, built cells).
std::uint8_t entry_dirs(const goc::core::CityGrid& g, const goc::core::Cell* c,
                        const BandSets& b) {
    if (!c || c->type != 0) return 0;
    const std::uint8_t cross = crossing_dirs(g, c, b);
    switch (c->shape) {
        case 0: case 8: return kS;
        case 1: case 9: return kN;
        case 2: case 10: return kW;
        case 3: case 11: return kE;
        case 4: case 12: case 16: return kS | kE;
        case 5: case 13: case 17: return kN | kE;
        case 6: case 14: case 18: return kN | kW;
        case 7: case 15: case 19: return kS | kW;
        case 54: {
            std::uint8_t f = 0;
            if (b.vcol[c->fine_col / 5]) f |= (c->fine_col % 5 < 2) ? kS : kN;
            if (b.hrow[c->fine_row / 5]) f |= (c->fine_row % 5 < 2) ? kW : kE;
            return static_cast<std::uint8_t>(f | cross);
        }
        case 37: case 38: return cross;
        default: return 0;
    }
}

bool is_median(const goc::core::Cell* c) {
    return c && c->type == 0 &&
           (c->shape == 37 || c->shape == 38 || c->shape == 39);
}

// Direction bit for a unit step (matches TrafficSystem's flow mask).
std::uint8_t dir_bit_of(int dx, int dy) {
    if (dx > 0) return kE;
    if (dx < 0) return kW;
    return dy > 0 ? kS : kN;
}

// SG9-02 lane-graph legality census: a "dead-end feeder" is a straight
// directed-lane cell (shapes 0-3/8-11) whose only continuation for a car
// arriving along its flow is ILLEGAL — none of straight / right-turn /
// left-turn lands on a cell whose entry mask admits that direction (reverse
// is excluded: a U-turn into oncoming, blocked in practice by the car
// behind). These are exactly the cells the SG8-01 capture named at (129,119)
// — an eastbound lane pressing into a westbound shape-10 lane. They exist on
// authored nets too (retail recycles the cars that reach them —
// replaceOnRoute); the census counts them so the fix's scope is pinned.
std::size_t count_deadend_feeders(const goc::core::CityGrid& g,
                                  const BandSets& bands) {
    std::size_t n = 0;
    for (const auto& c : g.cells()) {
        if (c.type != 0) continue;
        const std::uint8_t s = c.shape & 0x7F;
        int dx = 0, dy = 0;
        if (s == 0 || s == 8) dy = 1;
        else if (s == 1 || s == 9) dy = -1;
        else if (s == 2 || s == 10) dx = -1;
        else if (s == 3 || s == 11) dx = 1;
        else continue;   // corners/54: not single-flow feeders
        // straight, right (cw: -dy,dx), left (dy,-dx).
        const int cand[3][2] = {{dx, dy}, {-dy, dx}, {dy, -dx}};
        bool exit_ok = false;
        for (const auto& k : cand) {
            const goc::core::Cell* t =
                g.at(static_cast<std::uint32_t>(c.fine_col + k[0]),
                     static_cast<std::uint32_t>(c.fine_row + k[1]));
            if (t && (entry_dirs(g, t, bands) & dir_bit_of(k[0], k[1]))) {
                exit_ok = true;
                break;
            }
        }
        if (!exit_ok) ++n;
    }
    return n;
}

// Ambient cars that NEVER move over a 3-week (10X) horizon = permanent
// fossils. Standalone TrafficSystem census (the carriageway-half pattern):
// toggles the SG9-02 recycle to measure before/after.
int count_frozen_ambient(goc::core::World& w, bool recycle) {
    auto& store = const_cast<goc::core::EntityStore&>(w.entities());
    goc::core::TrafficSystem ts;
    ts.bind(store, *w.grid());
    ts.set_fossil_recycle(recycle);
    goc::core::DefaultRng rng(0x59020902u);
    struct Track { std::size_t idx; std::uint32_t cell; bool moved; };
    std::vector<Track> cars;
    const auto& all = store.all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.gang >= 0) continue;
        if (!lane_stock(e)) continue;
        // A car with the placement stop bit stands by design.
        if (e.pcore_suppressed) continue;
        cars.push_back({i, (static_cast<std::uint32_t>(e.fine_row) << 16) |
                               e.fine_col,
                        false});
    }
    for (int t = 0; t < 7200; ++t) {
        ts.tick(store, rng, 10);
        if ((t % 600) == 0 || t == 7199)
            for (Track& c : cars) {
                const auto& e = all[c.idx];
                const std::uint32_t cell =
                    (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
                if (cell != c.cell) c.moved = true;
            }
    }
    int frozen = 0;
    for (const Track& c : cars)
        if (!c.moved) ++frozen;
    return frozen;
}

}  // namespace

GOC_TEST(traffic_population_scales_with_road_net) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Straight directed lane cells drive the density target.
    std::size_t lanes = 0;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 0) continue;
        const std::uint8_t s = c.shape & 0x7F;
        if (s <= 3 || (s >= 8 && s <= 11)) ++lanes;
    }
    std::size_t stock = 0, ambient = 0, vans = 0;
    for (const auto& e : w->entities().all()) {
        // (sec. 3): the section-14 tag-12 vans drive the lanes too.
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 12) ++vans;
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.gang >= 0) continue;   // gang garage cars: the driving system's
                                     // fleet, not road-net traffic agents
        if (e.source_section == goc::core::TrafficSystem::kPoliceSource)
            continue;   // raid-squad police fleet: squad-driven
                        // scenery, not ambient road traffic
        if (e.source_section == goc::core::TrafficSystem::kAmbientSource)
            ++ambient;
        else
            ++stock;
    }
    std::printf("  lanes=%zu stock=%zu ambient=%zu agents=%zu driving=%zu\n",
                lanes, stock, ambient, w->traffic().vehicle_count(),
                w->traffic().driving_count());
    // Baked stock = the s15 sedan + the section-14 typed-car pool (now wired
    // as source-14 entities; the ambient top-up counts them instead of
    // replacing them — 18_scenario_files §14).
    const std::size_t baked_s14 =
        w->scenario_extras().traffic.vehicles.size();
    EXPECT_EQ(stock, 1u + baked_s14);
    EXPECT_EQ(vans, w->scenario_extras().traffic.civilians.size());
    EXPECT_EQ(ambient, 0u);        // 0x450F80 runs no top-up (sec. 8)
    EXPECT_EQ(stock + vans, 151u);   // Scene1: the s15 sedan, 70 cars, 80 vans
    EXPECT(ambient <= goc::core::TrafficSystem::kMaxCars);
    EXPECT_EQ(w->traffic().vehicle_count(), stock + ambient + vans);
    // Every AMBIENT car spawns on a straight lane cell = a driving agent;
    // baked cars may sit on junction/parking cells (parked agents).
    EXPECT(w->traffic().driving_count() >= ambient);
    EXPECT(w->traffic().driving_count() <= stock + ambient + vans);
    const std::size_t driving_at_load = w->traffic().driving_count();

    // The population stays pinned (despawn = recycle-in-place, no add/remove):
    // save/load validates entity counts positionally, so this must hold.
    const std::size_t entities_before = w->entities().all().size();
    w->debug_run_ticks(2000);
    EXPECT_EQ(w->entities().all().size(), entities_before);
    EXPECT_EQ(w->traffic().vehicle_count(), stock + ambient + vans);
    EXPECT_EQ(w->traffic().driving_count(), driving_at_load);
    // Diagnostic: a few cars per facing at t=2000 (deterministic seed — useful
    // for focusing --dump-frame captures on live traffic in each direction).
    int seen[16] = {};
    for (const auto& e : w->entities().all()) {
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13) continue;
        if (e.facing < 16 && seen[e.facing] < 3) {
            ++seen[e.facing];
            std::printf("  facing %2u car at (%u,%u) sprite %u\n", e.facing,
                        e.fine_col, e.fine_row, e.sprite_row);
        }
    }
}

GOC_TEST(traffic_car_drives_the_lane_net) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Locate the stock car (scenario-sourced tag 13).
    std::size_t car = static_cast<std::size_t>(-1);
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].raw_tag == 13 && all[i].source_section == 15)
            car = i;
    EXPECT(car != static_cast<std::size_t>(-1));
    if (car == static_cast<std::size_t>(-1)) return;

    // Drive for a while, sampling every 50 ticks.
    const BandSets bands = derive_bands(*w->grid());
    std::size_t distinct = 0, off_road = 0, bad_facing = 0;
    std::vector<std::uint32_t> visited;
    for (int t = 0; t < 4000; t += 50) {
        w->debug_run_ticks(50);
        const auto& e = w->entities().all()[car];
        const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
        if (!goc::core::TrafficSystem::drivable(c) && crossing_dirs(*w->grid(), c, bands) == 0)
            ++off_road;
        if (!lane_legal_facing(e.facing)) ++bad_facing;
        const std::uint32_t key =
            (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
        bool seen = false;
        for (std::uint32_t v : visited)
            if (v == key) { seen = true; break; }
        if (!seen) {
            visited.push_back(key);
            ++distinct;
        }
    }
    std::printf("  car: %zu distinct cells, off_road=%zu bad_facing=%zu\n",
                distinct, off_road, bad_facing);
    EXPECT(distinct >= 20u);      // keeps moving through the net
    EXPECT_EQ(off_road, 0u);      // never leaves the drivable lanes
    EXPECT_EQ(bad_facing, 0u);    // axis-aligned lane headings only
}

GOC_TEST(traffic_ambient_cars_stay_on_lanes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Phase 1 — placement invariants across 2000 ticks: every ambient car is
    // always on a ROADWAY cell (never sidewalks/medians/lots/buildings),
    // lane-legal facing, sane subs.
    const BandSets bands = derive_bands(*w->grid());
    std::size_t samples = 0, off_road = 0, bad_facing = 0, bad_sub = 0;
    std::size_t moved = 0;
    std::vector<std::uint32_t> start;
    const auto& all = w->entities().all();
    for (const auto& e : all)
        start.push_back((static_cast<std::uint32_t>(e.fine_row) << 16) |
                        e.fine_col);
    for (int slice = 0; slice < 10; ++slice) {
        w->debug_run_ticks(200);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle) continue;
            if (e.gang >= 0) continue;   // garage cars park off the roadway
            if (!lane_stock(e)) continue;
            ++samples;
            const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
            if (!roadway_cell(c) && crossing_dirs(*w->grid(), c, bands) == 0) ++off_road;
            if (!lane_legal_facing(e.facing)) ++bad_facing;
            if (e.sub_x < 0 || e.sub_x > 95 || e.sub_y < 0 || e.sub_y > 95)
                ++bad_sub;
            if (slice == 9) {
                const std::uint32_t key =
                    (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
                if (key != start[i]) ++moved;
            }
        }
    }
    std::printf("  samples=%zu off_road=%zu bad_facing=%zu bad_sub=%zu moved=%zu\n",
                samples, off_road, bad_facing, bad_sub, moved);
    EXPECT(samples > 0u);
    EXPECT_EQ(off_road, 0u);
    EXPECT_EQ(bad_facing, 0u);
    EXPECT_EQ(bad_sub, 0u);
    EXPECT(moved > 0u);   // the fleet actually flows

    // Phase 2 — no backwards driving (QA regression): per-TICK world-px
    // displacement. A tick that moves a car along exactly ONE axis must carry
    // the facing of that axis+sign (empirical furniture facing order). Turn /
    // lane-converge ticks move both axes (heading step + cross-axis nudge)
    // and are skipped; steady lane driving after the warmup is pure-axis.
    std::size_t pure = 0, backwards = 0;
    std::vector<std::int64_t> px(all.size(), 0), py(all.size(), 0);
    std::vector<std::uint8_t> pf(all.size(), 0xFF);
    auto world_px = [&](const goc::core::Entity& e, std::int64_t& x,
                        std::int64_t& y) {
        x = static_cast<std::int64_t>(e.fine_col) * 96 + e.sub_x;
        y = static_cast<std::int64_t>(e.fine_row) * 96 + e.sub_y;
    };
    for (std::size_t i = 0; i < all.size(); ++i) {
        world_px(all[i], px[i], py[i]);
        pf[i] = all[i].facing;
    }
    // 240 ticks of 150 vehicles for the old 60 of 500, the same coverage.
    for (int t = 0; t < 240; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle) continue;
            if (!lane_stock(e)) continue;
            std::int64_t x = 0, y = 0;
            world_px(e, x, y);
            const std::int64_t dx = x - px[i], dy = y - py[i];
            const bool turned = (e.facing != pf[i]);
            px[i] = x;
            py[i] = y;
            pf[i] = e.facing;
            // Turn ticks mix the old heading's motion with the new facing —
            // skip them (a REAL backwards bug keeps a constant wrong facing
            // over steady motion, which this still catches en masse). Edge
            // respawns teleport the car; skip those jumps too.
            if (turned) continue;
            if (std::abs(dx) + std::abs(dy) > 48) continue;
            // |d| >= 2 excludes the 1-px cross-axis lane nudge of a car that
            // is momentarily blocked (its heading axis contributes 0 then).
            if (std::abs(dx) >= 2 && dy == 0) {
                ++pure;
                if (!facing_matches_motion(e.facing, dx > 0 ? 1 : -1, 0))
                    ++backwards;
            } else if (std::abs(dy) >= 2 && dx == 0) {
                ++pure;
                if (!facing_matches_motion(e.facing, 0, dy > 0 ? 1 : -1))
                    ++backwards;
            }
        }
    }
    std::printf("  pure-axis tick samples=%zu backwards=%zu\n", pure, backwards);
    EXPECT(pure > 1000u);        // the check has real coverage
    EXPECT_EQ(backwards, 0u);    // sprite points along the motion, always
}

GOC_TEST(traffic_occupancy_one_car_per_cell) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // At load and after every slice: no two road-driving tag-13 cars share a
    // cell (parked/off-road scenario vehicles are exempt from the guarantee).
    std::size_t clashes = 0;
    for (int slice = 0; slice < 8; ++slice) {
        if (slice) w->debug_run_ticks(250);
        std::set<std::uint32_t> cells;
        for (const auto& e : w->entities().all()) {
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
                continue;
            if (e.gang >= 0) continue;
            if (e.source_section == goc::core::TrafficSystem::kPoliceSource)
                continue;   // raid-squad fleet: not an ambient traffic agent
            // A stopped car sits on the kerb band, off the lane.
            if (e.pcore_suppressed) continue;
            if (!goc::core::TrafficSystem::drivable(
                    w->grid()->at(e.fine_col, e.fine_row)))
                continue;
            const std::uint32_t key =
                (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
            if (!cells.insert(key).second) ++clashes;
        }
    }
    std::printf("  cell clashes across 8 samples: %zu\n", clashes);
    EXPECT_EQ(clashes, 0u);
}

GOC_TEST(traffic_edge_respawn_recycles_the_car) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    // Find a border lane cell whose direction points OFF the map; teleport an
    // ambient car onto it. The tick re-anchors the agent to the lane under it,
    // it drives off the edge, and the recycler must respawn it on an inbound
    // border lane elsewhere (entity count must not change).
    const auto* grid = w->grid();
    const int fw = static_cast<int>(grid->fine_width());
    const int fh = static_cast<int>(grid->fine_height());
    int bc = -1, br = -1;
    for (const auto& c : grid->cells()) {
        if (c.type != 0) continue;
        const std::uint8_t s = c.shape & 0x7F;
        int dx = 0, dy = 0;
        if (s == 0 || s == 8) dx = 1;
        else if (s == 1 || s == 9) dx = -1;
        else if (s == 2 || s == 10) dy = -1;
        else if (s == 3 || s == 11) dy = 1;
        else continue;
        const bool outbound =
            (c.fine_col == 0 && dx < 0) ||
            (static_cast<int>(c.fine_col) == fw - 1 && dx > 0) ||
            (c.fine_row == 0 && dy < 0) ||
            (static_cast<int>(c.fine_row) == fh - 1 && dy > 0);
        if (outbound) { bc = c.fine_col; br = c.fine_row; break; }
    }
    if (bc < 0) { std::printf("  (skipped: no outbound border lane)\n"); return; }

    std::size_t car = static_cast<std::size_t>(-1);
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].gang < 0 && all[i].raw_tag == 13 && lane_stock(all[i]) &&
            !all[i].pcore_suppressed) {
            car = i;
            break;
        }
    EXPECT(car != static_cast<std::size_t>(-1));
    if (car == static_cast<std::size_t>(-1)) return;

    const std::size_t entities_before = all.size();
    all[car].fine_col = static_cast<std::uint16_t>(bc);
    all[car].fine_row = static_cast<std::uint16_t>(br);
    all[car].sub_x = 48;
    all[car].sub_y = 48;
    w->debug_run_ticks(200);   // plenty to cross the border cell and recycle

    const auto& e = w->entities().all()[car];
    EXPECT_EQ(w->entities().all().size(), entities_before);
    EXPECT(goc::core::TrafficSystem::drivable(
        w->grid()->at(e.fine_col, e.fine_row)));
    const int dist = std::abs(static_cast<int>(e.fine_col) - bc) +
                     std::abs(static_cast<int>(e.fine_row) - br);
    std::printf("  teleported to border (%d,%d); now (%u,%u), dist=%d\n", bc, br,
                e.fine_col, e.fine_row, dist);
    EXPECT(dist > 4);   // recycled to a fresh edge, not idling at the border
}

GOC_TEST(traffic_wide_roads_hold_lanes_and_medians) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    const BandSets bands = derive_bands(*grid);
    // Scene1 carries the stock 4+4 avenue lattice; the invariant needs it.
    std::size_t vbands = 0, hbands = 0;
    for (char v : bands.vcol) vbands += v ? 1u : 0u;
    for (char h : bands.hrow) hbands += h ? 1u : 0u;
    EXPECT_EQ(vbands, 4u);
    EXPECT_EQ(hbands, 4u);

    // Boulevard-following invariant: EVERY tick over 2200 ticks, EVERY
    // driving neutral tag-13 car sits on a whitelisted roadway cell — zero
    // median cells (37/38/39: the grass/lamp strips), zero kerb bulbs /
    // alleys / pavements / built cells ("cars on footpaths"). Baked cars
    // parked off-road at load are exempt scenery, but once a car has been
    // seen ON the roadway it may never leave it. On one-way band-half 54
    // cells the facing must match the half's flow (direction adherence:
    // west half of a vertical avenue drives south = facing 8, east half
    // north = 0; north half of a horizontal one west = 12, south east = 4).
    std::size_t samples = 0, escaped = 0, on_median = 0;
    std::size_t on_54 = 0, bad_54_facing = 0;
    std::set<std::uint32_t> band54_cells;   // distinct through-lane cells used
    const auto& all = w->entities().all();
    std::vector<char> was_driving(all.size(), 0);
    for (int t = 0; t < 2200; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
                continue;
            if (e.gang >= 0) continue;   // garage cars: the driving system's
            const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
            const bool ambient = lane_stock(e);
            if (!roadway_cell(c) && crossing_dirs(*grid, c, bands) == 0) {
                if (is_median(c)) ++on_median;
                if (ambient || was_driving[i]) ++escaped;
                continue;
            }
            was_driving[i] = 1;
            ++samples;
            if (c->shape == 54) {
                ++on_54;
                const std::uint8_t f = entry_dirs(*grid, c, bands);
                std::uint8_t expect_facing = 0xFF;
                if (f == kS) expect_facing = 8;
                else if (f == kN) expect_facing = 0;
                else if (f == kW) expect_facing = 12;
                else if (f == kE) expect_facing = 4;
                if (expect_facing != 0xFF && e.facing != expect_facing)
                    ++bad_54_facing;
                band54_cells.insert(
                    (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col);
            }
        }
    }
    std::printf("  samples=%zu escaped=%zu on_median=%zu on_54=%zu "
                "(distinct cells %zu) bad_54_facing=%zu\n",
                samples, escaped, on_median, on_54, band54_cells.size(),
                bad_54_facing);
    // Deterministic QA dump: a few in-band cars at t=2200 with the numbers
    // that pin lane discipline (cell, cross-axis offset within the band,
    // sub point, facing) — cross-checkable against --dump-frame shots.
    int shown = 0;
    for (const auto& e : all) {
        if (shown >= 6) break;
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.gang >= 0) continue;
        const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
        if (!roadway_cell(c)) continue;
        const bool v = bands.vcol[e.fine_col / 5] != 0;
        const bool h = bands.hrow[e.fine_row / 5] != 0;
        if (!v && !h) continue;
        std::printf("  band car at (%u,%u) shape %u %s%%5=%u sub=(%d,%d) "
                    "facing %u\n",
                    e.fine_col, e.fine_row, c->shape, v ? "x" : "y",
                    v ? e.fine_col % 5 : e.fine_row % 5, e.sub_x, e.sub_y,
                    e.facing);
        ++shown;
    }
    EXPECT(samples > 100000u);        // real coverage
    EXPECT_EQ(on_median, 0u);         // never on the grass/lamp strips
    EXPECT_EQ(escaped, 0u);           // driving cars never leave the roadway
    EXPECT_EQ(bad_54_facing, 0u);     // one-way through lanes: flow only
    EXPECT(on_54 > 2000u);            // avenues actually carry traffic
    EXPECT(band54_cells.size() > 100u);   // spread across the bands
}

GOC_TEST(traffic_cell_entries_lane_legal) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    const BandSets bands = derive_bands(*grid);

    // Every single-cell step of every neutral tag-13 car must enter the new
    // cell along one of its legal entry directions (the scanForTurn table +
    // band flow) — this covers junction-turn legality on wide crossings
    // (corners 12..15 only along their pair), one-way adherence on lanes AND
    // 54 through lanes, and proves medians/pavements are never entered
    // (their entry mask is 0). Edge-respawn teleports (multi-cell jumps) are
    // skipped.
    const auto& all = w->entities().all();
    std::vector<std::uint32_t> prev(all.size(), 0xFFFFFFFFu);
    auto key_of = [](const goc::core::Entity& e) {
        return (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
    };
    for (std::size_t i = 0; i < all.size(); ++i) prev[i] = key_of(all[i]);
    std::size_t steps = 0, illegal = 0;
    std::size_t corner_entries = 0, blvd_corner_entries = 0, entries_54 = 0;
    // 150 vehicles over 8000 ticks for the old 500 over 2200.
    for (int t = 0; t < 8000; ++t) {
        w->debug_run_ticks(1);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle ||
                (e.raw_tag != 13 && e.raw_tag != 12))
                continue;
            if (e.gang >= 0) continue;
            const std::uint32_t k = key_of(e);
            const std::uint32_t p = prev[i];
            prev[i] = k;
            if (p == 0xFFFFFFFFu || k == p) continue;
            const int pc = static_cast<int>(p & 0xFFFF);
            const int pr = static_cast<int>(p >> 16);
            const int dc = static_cast<int>(e.fine_col) - pc;
            const int dr = static_cast<int>(e.fine_row) - pr;
            if (std::abs(dc) + std::abs(dr) != 1) continue;   // respawn jump
            ++steps;
            const goc::core::Cell* c = grid->at(e.fine_col, e.fine_row);
            const std::uint8_t legal = entry_dirs(*grid, c, bands);
            const std::uint8_t bit = dc > 0   ? kE
                                     : dc < 0 ? kW
                                     : dr > 0 ? kS
                                              : kN;
            if (!(legal & bit)) {
                if (illegal < 5 && c)
                    std::printf("  ILLEGAL entry (%d,%d)->(%u,%u) shape %u "
                                "dir %u\n",
                                pc, pr, e.fine_col, e.fine_row, c->shape, bit);
                ++illegal;
            }
            if (c && c->type == 0) {
                if (c->shape >= 12 && c->shape <= 15) ++blvd_corner_entries;
                else if (c->shape >= 4 && c->shape <= 7) ++corner_entries;
                else if (c->shape == 54) ++entries_54;
            }
        }
    }
    std::printf("  steps=%zu illegal=%zu corner=%zu blvd_corner=%zu "
                "on54=%zu\n",
                steps, illegal, corner_entries, blvd_corner_entries,
                entries_54);
    // ~150 vehicles crossing a 96-px cell every ~32 ticks over 8000 ticks.
    EXPECT(steps > 20000u);
    EXPECT_EQ(illegal, 0u);
    // Coverage guards: minor-junction turns, WIDE-crossing turns (boulevard
    // corners 12..15), and through-lane driving all actually exercised.
    EXPECT(corner_entries > 1000u);
    EXPECT(blvd_corner_entries > 200u);
    EXPECT(entries_54 > 1000u);
}

// Carriageway-half discipline (the "cars drive on the sidewalk" QA report):
// the section-11 walk-quadrant plane (city+0x1220, u8[94][2][2], 1 = raised
// pavement quadrant) encodes which HALF of every lane cell is kerb/pavement
// art vs asphalt — e.g. shape 0 (southbound column) = [1,1,0,0]: subX<48 is
// the pavement strip, subX>=48 the carriageway. A correctly driven car may
// NEVER have its anchor (sub_x, sub_y) inside a pavement quadrant of a
// directed lane / kerb lane / junction corner cell — through corners the
// original follows the inserted turn nodes around the inside-kerb quadrant
// (Route_insertTurnNodes 0x5F31E0), and its lane offsets are tickScale-
// scaled like every other per-tick distance. Bridge
// ramps 16..19 are excluded (their plane marks the raised DECK, which is
// shared road+walk surface). Checked at 1X (world loop) and 10X (standalone
// TrafficSystem at tick_scale 10 — the user report was at 10X).
namespace {

std::size_t pavement_violations(const goc::core::CityGrid& grid,
                                const std::array<std::uint8_t, 376>& plane,
                                const goc::core::EntityStore& entities,
                                std::size_t* samples, std::size_t* corner_bucket,
                                bool print_first) {
    std::size_t bad = 0;
    for (const auto& e : entities.all()) {
        if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
            continue;
        if (e.gang >= 0) continue;
        const goc::core::Cell* c = grid.at(e.fine_col, e.fine_row);
        if (!c || c->type != 0) continue;
        if (c->shape > 15) continue;   // 16..19 bridge ramps / 54 all-road
        if (samples) ++*samples;
        const int q = 2 * (e.sub_x >= 48 ? 1 : 0) + (e.sub_y >= 48 ? 1 : 0);
        if (plane[4u * c->shape + static_cast<unsigned>(q)] == 0) continue;
        ++bad;
        if (corner_bucket && c->shape >= 4 && (c->shape & 0x7F) != 8 &&
            (c->shape & 0x7F) != 9 && (c->shape & 0x7F) != 10 &&
            (c->shape & 0x7F) != 11)
            ++*corner_bucket;
        if (print_first && bad <= 4)
            std::printf("  PAVEMENT car id=%08X at (%u,%u) shape %u "
                        "sub=(%d,%d) facing %u\n",
                        e.id, e.fine_col, e.fine_row, c->shape, e.sub_x,
                        e.sub_y, e.facing);
    }
    return bad;
}

}  // namespace

GOC_TEST(traffic_cars_ride_the_carriageway_half) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->scenario_extras().quadrants_ok);
    if (!w->scenario_extras().quadrants_ok) return;
    const auto& plane = w->scenario_extras().quadrants;

    // 1X: the full world loop (turns at minor corners, boulevard corners,
    // band crossings all happen within 2400 ticks).
    std::size_t samples = 0, corner = 0, bad_1x = 0;
    for (int t = 0; t < 2400; ++t) {
        w->debug_run_ticks(1);
        bad_1x += pavement_violations(*w->grid(), plane, w->entities(),
                                      &samples, &corner, bad_1x == 0);
    }
    std::printf("  1X: samples=%zu violations=%zu (corner-cell %zu)\n",
                samples, bad_1x, corner);

    // 10X: fast-forward is where the old 1px-per-TICK cross-axis nudge left
    // cars riding the pavement half for a dozen cells after every turn.
    auto w10 = load_world("Scene1");
    EXPECT(w10.has_value());
    if (!w10) return;
    auto& store = const_cast<goc::core::EntityStore&>(w10->entities());
    goc::core::TrafficSystem ts;
    ts.bind(store, *w10->grid());
    goc::core::DefaultRng rng(1234);
    std::size_t samples10 = 0, corner10 = 0, bad_10x = 0;
    for (int t = 0; t < 240; ++t) {
        ts.tick(store, rng, 10);
        bad_10x += pavement_violations(*w10->grid(), plane, w10->entities(),
                                       &samples10, &corner10, bad_10x == 0);
    }
    std::printf("  10X: samples=%zu violations=%zu (corner-cell %zu)\n",
                samples10, bad_10x, corner10);

    EXPECT(samples > 100000u);
    EXPECT(samples10 > 10000u);
    EXPECT_EQ(bad_1x, 0u);
    EXPECT_EQ(bad_10x, 0u);
}

// QA7-01 — the cell-bucketed road-ped index (pedhead_/pednext_ chains)
// answers the car-side last-metre probe IDENTICALLY to the flat whole-list
// scan it replaced. The probe's hit predicate is the public point_in_box
// (|along| < 24, |across| < 14, strict), and a hit at 24 px reach can only
// come from the 3x3 cell neighbourhood — so the reference here recomputes
// the OLD semantics (any hit over ALL indexed persons) and every probe must
// agree, including exact-border points (on-the-line touches do not block)
// and map-edge neighbourhoods. Guards the fix's determinism claim: same
// booleans per pixel = same sim decisions = byte-identical digests.
GOC_TEST(traffic_ped_index_neighbourhood_identity) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    const auto& grid = *w->grid();
    goc::core::TrafficSystem ts;
    ts.bind(store, grid);
    goc::core::DefaultRng rng(0xA7101u);
    ts.tick(store, rng, 1);   // builds this tick's road-ped index

    // Reference: the flat scan's candidate list (all on-map persons inside
    // the grid) under the exact rebuild_road_peds predicate.
    struct P {
        int wx, wy;
    };
    std::vector<P> peds;
    for (const auto& e : store.all()) {
        if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
        if (e.fine_col >= grid.fine_width() || e.fine_row >= grid.fine_height())
            continue;
        peds.push_back(P{e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y});
    }
    EXPECT(peds.size() > 1000u);   // stock Scene1 street population
    auto reference = [&](int wx, int wy, int dx, int dy) {
        for (const P& p : peds)
            if (goc::core::TrafficSystem::point_in_box(p.wx, p.wy, wx, wy, dx,
                                                       dy))
                return true;
        return false;
    };

    // Probe battery: around every 16th person, the exact box borders on
    // both axes (23/24/25 along, 13/14/15 across — strictness pinned), the
    // centre, and both travel orientations; plus a lattice of far probes
    // (empty neighbourhoods) across the map.
    const int off[7] = {-25, -24, -23, 0, 23, 24, 25};
    std::size_t probes = 0, hits = 0, mismatches = 0;
    for (std::size_t i = 0; i < peds.size(); i += 16) {
        for (int a : off) {
            for (int b : off) {
                for (int o = 0; o < 2; ++o) {
                    const int dx = o == 0 ? 1 : 0, dy = o == 0 ? 0 : 1;
                    const int wx = peds[i].wx + a, wy = peds[i].wy + b;
                    if (wx < 0 || wy < 0) continue;   // probes stay on-map
                    const bool got = ts.ped_blocks_car_at(wx, wy, dx, dy);
                    const bool want = reference(wx, wy, dx, dy);
                    ++probes;
                    hits += want ? 1u : 0u;
                    if (got != want && ++mismatches <= 4)
                        std::printf("  MISMATCH probe (%d,%d) dir (%d,%d): "
                                    "bucketed %d flat %d\n",
                                    wx, wy, dx, dy, got, want);
                }
            }
        }
    }
    for (int r = 1; r < static_cast<int>(grid.fine_height()); r += 17) {
        for (int c = 1; c < static_cast<int>(grid.fine_width()); c += 13) {
            const int wx = c * 96 + 48, wy = r * 96 + 48;
            const bool got = ts.ped_blocks_car_at(wx, wy, 1, 0);
            const bool want = reference(wx, wy, 1, 0);
            ++probes;
            hits += want ? 1u : 0u;
            if (got != want && ++mismatches <= 4)
                std::printf("  MISMATCH lattice (%d,%d): bucketed %d flat "
                            "%d\n",
                            wx, wy, got, want);
        }
    }
    std::printf("  peds=%zu probes=%zu hits=%zu mismatches=%zu\n",
                peds.size(), probes, hits, mismatches);
    EXPECT(probes > 10000u);
    EXPECT(hits > 100u);            // the battery exercises real positives
    EXPECT(hits < probes);          // ... and real negatives
    EXPECT_EQ(mismatches, 0u);
}

// QA7-01 re-pin (GOC_SOAK=1) — tutorial-map traffic workload stays FLAT and
// SMALL to week 9 at the app's exact 10X week math. Asserts DETERMINISTIC
// work volumes (ped_in_path box tests via the [tperf] counters, forced on
// through the test hook), not wall time — this box never goes quiet during
// review swarms (round-7 ledger-21), so time-based pins would flap. Before
// the fix the same ladder read ~43-52 BILLION tests/week (~18-21M per tick,
// the whole 30-78 ms trf cliff, monotonic +18% over 9 weeks); the bucketed
// index answers identical booleans in ~thousands per tick. Bounds are set
// ~50x above the fixed cost and ~100x below the broken cost.
GOC_TEST(traffic_soak_tutorial_map_workload_flat) {
    {
#if defined(_MSC_VER)
        std::size_t len = 0;
        if (getenv_s(&len, nullptr, 0, "GOC_SOAK") != 0 || len == 0) {
            std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
            return;
        }
        len = 0;
        getenv_s(&len, nullptr, 0, "GOC_TPERF");
        const bool env_dump = len != 0;
#else
        if (!std::getenv("GOC_SOAK")) {
            std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
            return;
        }
        const bool env_dump = std::getenv("GOC_TPERF") != nullptr;
#endif
        if (env_dump) {
            // The weekly world dump RESETS the counters mid-ladder; the
            // pin owns its own snapshot/reset windows.
            std::printf("  (skipped: unset GOC_TPERF — the world dump owns "
                        "the counters)\n");
            return;
        }
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Tutorials" / "Tutorial1.dat",
                    std::ios::binary);
    if (!f) { std::printf("  (skipped: no Tutorial1.dat)\n"); return; }
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    EXPECT(w.load(secs, /*save_dialect=*/true));   // tutorials fingerprint
    if (!w.grid()) return;                         // as saves (18 §5.4)
    w.set_ticks_per_week(24000);        // the app's stock week
    w.scheduler().set_speed_level(4);   // 10X — the cliff's repro speed
    goc::core::TrafficSystem::force_perf(true);
    w.traffic().reset_perf_counters();
    // Authored wages are paid now, and an idle human would go broke
    // before the windows end. This test measures traffic, not his treasury.
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) w.debug_set_gang_cash(g, 200000);

    // 9 week-length windows of 2400 master ticks (24000 scaled units),
    // snapshotting + resetting the counters per window.
    // (the user's ruling of 2026-11-26): the windows run past a latched outcome.
    // Tutorial1's game end moves with the AI economy (week 9 -> 7 at S32, -> 6 at wave 43:
    // + O3 together), and this test measures traffic.
    std::vector<long long> tests, px;
    std::vector<double> ms;
    while (tests.size() < 9) {
        const auto t0 = std::chrono::steady_clock::now();
        long long base = w.traffic().perf_counters().ticks;
        int guard = 0;
        while (w.traffic().perf_counters().ticks - base < 2400 && ++guard < 30000)
            w.advance(0.25);
        if (guard >= 30000) break;
        const auto& tc = w.traffic().perf_counters();
        tests.push_back(tc.pip_tests);
        px.push_back(tc.px_applied);
        ms.push_back(std::chrono::duration<double>(
                         std::chrono::steady_clock::now() - t0)
                         .count() *
                     1000.0 / (tc.ticks ? tc.ticks : 1));
        std::printf("  wk %zu: pip tests %lld (%.0f/tick) px %lld | "
                    "%.2f ms/tick wall (advisory)\n",
                    tests.size(), tc.pip_tests,
                    static_cast<double>(tc.pip_tests) / 2400.0,
                    tc.px_applied, ms.back());
        w.traffic().reset_perf_counters();
    }
    goc::core::TrafficSystem::force_perf(false);
    // S32 / P9: all nine windows, whatever week the game ends (WinEliminate at week 6 at
    // 3d288b31); the pip tests per tick stay flat over every window.
    EXPECT_EQ(tests.size(), 9u);
    if (tests.empty()) return;
    for (std::size_t i = 0; i < tests.size(); ++i) {
        // Absolute: the neighbourhood cost class (pre-fix: ~20M/tick).
        EXPECT(tests[i] / 2400 < 200000);
        // Traffic actually flowed all week (the pin is not vacuous).
        EXPECT(px[i] > 1000000);
    }
    // Flat: no monotonic accumulation class (pre-fix: +18% over the run
    // with the ms cliff on top; a re-introduced global scan would also
    // blow the absolute bound by ~100x).
    EXPECT(tests.back() < tests.front() * 2);
}

// SG9-02 dead-end fossil audit — the lane-graph legality census across the
// authored nets + the recycle census on the nets that carry dead-ends. The
// generated-seed half (seed 20260901, the SG8-01 city, + two more) lives
// beside its clean-room geometry pin in test_citygen.cpp
// (citygen_sg902_deadend_fossil_recycle). This half enumerates dead-end
// feeder cells on EVERY authored .dat in the install (the full Scenarios
// directory — 30 on the QA box, stock + the Scene2 derivative family — plus
// the 4 Tutorials; unloadable derivatives are skipped and counted), and —
// on the nets that HAVE dead-ends — pins the retail recycle
// (replaceOnRoute): with the recycle ON (the default) a week-3 census of
// permanently frozen ambient cars reads ZERO.
GOC_TEST(traffic_deadend_fossil_audit) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<fs::path> dats;
    for (const char* sub : {"Scenarios", "Tutorials"}) {
        std::error_code ec;
        fs::directory_iterator it(fs::path(GOC_GAME_ROOT) / sub, ec), end;
        if (ec) continue;
        for (; it != end; ++it)
            if (it->path().extension() == ".dat") dats.push_back(it->path());
    }
    std::sort(dats.begin(), dats.end());
    std::size_t audited = 0, skipped = 0, with_deadends = 0, total_deadends = 0;
    // Census every authored net's static lane graph; run the recycle
    // before/after pin on the first few that actually carry dead-ends
    // (the full ambient run is ~7,200 ticks/net — bound the always-on cost).
    int recycle_pins = 0;
    for (const fs::path& dat : dats) {
        std::ifstream f(dat, std::ios::binary);
        if (!f) { ++skipped; continue; }
        Bytes raw{std::istreambuf_iterator<char>(f),
                  std::istreambuf_iterator<char>()};
        Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        const bool tutorial =
            dat.parent_path().filename() == fs::path("Tutorials");
        goc::core::World w;
        if (!w.load(secs, /*save_dialect=*/tutorial) || !w.grid()) {
            std::printf("  %-28s UNLOADABLE (skipped)\n",
                        dat.stem().string().c_str());
            ++skipped;
            continue;
        }
        ++audited;
        const BandSets bands = derive_bands(*w.grid());
        const std::size_t dead = count_deadend_feeders(*w.grid(), bands);
        total_deadends += dead;
        std::printf("  %-28s dead-end feeders=%zu\n",
                    dat.stem().string().c_str(), dead);
        if (dead == 0) continue;
        ++with_deadends;
        // Recycle pin on the first two dead-end-bearing nets (bound cost).
        if (recycle_pins < 2) {
            ++recycle_pins;
            const int frozen_on = count_frozen_ambient(w, /*recycle=*/true);
            std::printf("    %-26s week-3 frozen fossils (recycle ON) = %d\n",
                        dat.stem().string().c_str(), frozen_on);
            EXPECT_EQ(frozen_on, 0);
        }
    }
    std::printf("  audited %zu authored nets (%zu skipped); %zu carry "
                "dead-end feeders (%zu total feeder cells)\n",
                audited, skipped, with_deadends, total_deadends);
    EXPECT(audited > 0u);
}

GOC_TEST(traffic_deterministic_with_seeded_rng) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto a = load_world("Scene1");
    auto b = load_world("Scene1");
    EXPECT(a.has_value() && b.has_value());
    if (!a || !b) return;

    a->debug_run_ticks(600);
    b->debug_run_ticks(600);
    const auto& ea = a->entities().all();
    const auto& eb = b->entities().all();
    EXPECT_EQ(ea.size(), eb.size());
    std::size_t mismatches = 0, cars = 0;
    for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
        if (ea[i].kind != goc::core::EntityKind::Vehicle) continue;
        if (ea[i].raw_tag != 13) continue;
        ++cars;
        if (ea[i].fine_col != eb[i].fine_col || ea[i].fine_row != eb[i].fine_row ||
            ea[i].sub_x != eb[i].sub_x || ea[i].sub_y != eb[i].sub_y ||
            ea[i].facing != eb[i].facing)
            ++mismatches;
    }
    std::printf("  cars=%zu mismatches=%zu after 600 ticks\n", cars, mismatches);
    EXPECT(cars > 20u);
    EXPECT_EQ(mismatches, 0u);   // same seed -> identical traffic
}
