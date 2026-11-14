// Pedestrian/vehicle road-crossing interaction (USER-PED).
//
// Retail adjudication (gangsters.exe, IDA decompile — movement.cpp carries
// the full citation block): PEDESTRIANS WAIT FOR CARS, cars never brake for
// big-family persons. The Walk goal executor (0x5D2740 case 2) gates every
// pavement->roadway quadrant-boundary crossing on the approach scan
// 0x5DC8C0 (own cell + up to 7 along the crossing axis, testing the
// per-direction vehicle-approach counters cell+44 bits 8..23 that every
// driving vehicle projects 5 cells ahead — 9 near junctions — via
// 0x6144D0/0x6145C0); a hit pushes a 16-tick Stop goal and the step is not
// applied. The recode port holds at the kerb under the same geometry and
// re-probes every heavy tick; the car-side last-metre hold and the
// footprint backstop are recode extensions so the sprites can never
// overlap (retail tolerated brief overlaps in the races its heuristic
// missed).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/movement.h"
#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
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

// A straight street segment on stock Scene1 geometry: a SOUTHBOUND shape-0
// column C running junction-free for rows [R-8, R+4] (the approach track
// for both the near and the far-control car), with the NORTHBOUND shape-1
// cell right of the crossing row R (the northbound column interleaves
// corner cells at block mouths, so only the crossing row itself needs the
// plain lane). Diagnoses run lengths when nothing matches.
bool find_street_pair(const goc::core::CityGrid& g, int& out_c, int& out_r) {
    const int w = static_cast<int>(g.fine_width());
    const int h = static_cast<int>(g.fine_height());
    auto sh = [&](int c, int r) -> int {
        if (c < 0 || r < 0 || c >= w || r >= h) return -1;
        const goc::core::Cell* x = g.at(static_cast<std::uint32_t>(c),
                                        static_cast<std::uint32_t>(r));
        return (x && x->type == 0) ? x->shape : -1;
    };
    int best_run = 0;
    for (int c = 1; c + 1 < w; ++c) {
        int run = 0;
        for (int r = 0; r < h; ++r) {
            run = (sh(c, r) == 0) ? run + 1 : 0;
            if (run > best_run) best_run = run;
            if (run < 13) continue;
            // run covers [r-12, r]; crossing row = r - 4 (8 clear above,
            // 4 below); the northbound lane cell must sit beside it.
            const int cross_r = r - 4;
            if (sh(c + 1, cross_r) == 1) {
                out_c = c;
                out_r = cross_r;
                return true;
            }
        }
    }
    std::printf("  (street finder: longest shape-0 run=%d)\n", best_run);
    return false;
}

// Park every ambient traffic agent by dropping its entity onto a non-road
// cell far away (anchor() marks it parked; it stops moving and sweeping).
void quiesce_ambient_traffic(goc::core::World& w) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    const auto& grid = *w.grid();
    // A built cell is never drivable.
    int bc = -1, br = -1;
    for (const goc::core::Cell& c : grid.cells())
        if (c.type != 0) { bc = c.fine_col; br = c.fine_row; break; }
    if (bc < 0) return;
    for (auto& e : all) {
        if (e.kind != goc::core::EntityKind::Vehicle ||
            (e.raw_tag != 13 && e.raw_tag != 12))   // The tag-12 vans drive too
            continue;
        e.fine_col = static_cast<std::uint16_t>(bc);
        e.fine_row = static_cast<std::uint16_t>(br);
        e.sub_x = 48;
        e.sub_y = 48;
    }
}

struct Pt {
    int wx = 0, wy = 0;
};
inline Pt world_of(const goc::core::Entity& e) {
    return Pt{e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y};
}

}  // namespace

// Unit-level pin of the retail kerb-wait: a pedestrian about to cross a
// two-lane street HOLDS at the kerb line (the pavement->asphalt quadrant
// boundary) while a car approaches within the retail projection reach,
// resumes the moment the car has passed, and completes the crossing; a car
// beyond the 5-cell approach window never causes a hold. The waiting
// pedestrian on the kerb half must not stall the car (throughput).
GOC_TEST(crossing_ped_holds_at_kerb_for_approaching_car) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& grid = *w->grid();
    auto& mv = w->movement();
    auto& tf = w->traffic_mutable();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    int C = -1, R = -1;
    EXPECT(find_street_pair(grid, C, R));
    if (C < 0) return;
    quiesce_ambient_traffic(*w);

    // Test walker on the kerb half (west, walkable quadrant of shape 0) —
    // goal: cross east over both lanes.
    goc::core::Entity probe;
    probe.id = 0xFFF0C001u;
    probe.kind = goc::core::EntityKind::Person;
    probe.fine_col = static_cast<std::uint16_t>(C);
    probe.fine_row = static_cast<std::uint16_t>(R);
    probe.sub_x = 40;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);

    // Repurpose one quiesced ambient car as the approaching vehicle: on the
    // southbound lane (sub_x 72 = the east half the pedestrian must cross),
    // 3 cells upstream of the walker's row.
    std::size_t car_i = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].raw_tag == 13 && all[i].gang < 0) {
            car_i = i;
            break;
        }
    EXPECT(car_i != SIZE_MAX);
    if (car_i == SIZE_MAX) return;
    auto place_car = [&](int row) {
        all[car_i].fine_col = static_cast<std::uint16_t>(C);
        all[car_i].fine_row = static_cast<std::uint16_t>(row);
        all[car_i].sub_x = 72;
        all[car_i].sub_y = 48;
        all[car_i].facing = 8;   // +row (southbound)
    };
    place_car(R - 3);

    goc::core::Msvc1998Rng rng(11u);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());

    // Cross east to the far (northbound) lane cell — a 1-cell straight-east
    // leg, so the BFS cannot route around and the walker MUST take the kerb
    // line into the southbound drive half the car is sweeping.
    const int dest_c = C + 1, dest_r = R;
    EXPECT(mv.walkable(dest_c, dest_r));
    EXPECT(mv.order_goto(pi, dest_c, dest_r));

    int held_ticks = 0;
    int min_car_gap = 1 << 30;
    bool stepped_in_front = false;
    bool crossed = false;
    const int car_start_row = R - 3;
    int max_car_rows = 0;
    for (int t = 0; t < 900 && !crossed; ++t) {
        mv.tick(store, rng, 1);       // heavy phase
        tf.tick(store, rng, 1);       // base tick 1
        tf.tick(store, rng, 1);       // base tick 2 (cars run 2x movement)
        const auto& ped = all[pi];
        const auto& car = all[car_i];
        if (car.fine_row - car_start_row > max_car_rows)
            max_car_rows = car.fine_row - car_start_row;
        // The kerb wait: ped standing (stand action) on the west kerb half.
        if (ped.fine_col == C && ped.sub_x < 48 && ped.action == 2)
            ++held_ticks;
        // The retail rule under test: the ped must never be IN the
        // southbound drive half (col C, east half) while the car bears
        // down on it — strictly upstream on the same column within the
        // 5-cell approach projection. (Crossing BEHIND the car is the
        // correct release and allowed.)
        const bool ped_in_south_lane = ped.fine_col == C && ped.sub_x >= 48;
        const bool car_bearing_down =
            car.fine_col == C &&
            static_cast<int>(car.fine_row) < static_cast<int>(ped.fine_row) &&
            static_cast<int>(ped.fine_row) - static_cast<int>(car.fine_row) <=
                5;
        if (ped_in_south_lane && car_bearing_down) stepped_in_front = true;
        const Pt pw = world_of(ped), cw = world_of(car);
        const int gap = std::abs(pw.wx - cw.wx) + std::abs(pw.wy - cw.wy);
        if (gap < min_car_gap) min_car_gap = gap;
        EXPECT(!goc::core::TrafficSystem::point_in_box(pw.wx, pw.wy, cw.wx,
                                                       cw.wy, 0, 1));
        if (mv.goto_arrived(pi)) crossed = true;
    }
    std::printf("  held=%d ticks, minGap=%d px, maxCarRows=%d, crossed=%d, "
                "steppedInFront=%d\n",
                held_ticks, min_car_gap, max_car_rows, crossed ? 1 : 0,
                stepped_in_front ? 1 : 0);
    EXPECT(held_ticks > 0);            // the kerb wait actually happened
    EXPECT(!stepped_in_front);         // never in front of the coming car
    EXPECT(crossed);                   // resumed and completed (no deadlock)
    EXPECT(max_car_rows > 6);          // the waiting ped never stalled the car

    // Control: a car OUTSIDE the retail projection reach (8 cells upstream,
    // straight street = 5-cell window) must not hold the walker at all.
    all[pi].fine_col = static_cast<std::uint16_t>(C);
    all[pi].fine_row = static_cast<std::uint16_t>(R);
    all[pi].sub_x = 40;
    all[pi].sub_y = 48;
    place_car(R - 8);
    EXPECT(mv.order_goto(pi, dest_c, dest_r));
    bool held_any = false;
    for (int t = 0; t < 40; ++t) {
        mv.tick(store, rng, 1);
        // Cars frozen this pass (no traffic tick): sweeps rebuilt from the
        // stationary car each movement tick.
        const auto& ped = all[pi];
        if (t > 4 && ped.fine_col == C && ped.sub_x < 48 &&
            ped.action == 2 /* stand = held */)
            held_any = true;
    }
    std::printf("  far-car control: heldAny=%d, ped sub_x=%d col=%u\n",
                held_any ? 1 : 0, all[pi].sub_x, all[pi].fine_col);
    EXPECT(!held_any);
    mv.cancel_goto(pi);
}

// Recode-extension pin (the car side): a car never advances its footprint
// over a person standing in its lane — it queues at the last metre like
// behind a stopped car, and flows again once the person clears (junction
// queues keep draining).
GOC_TEST(crossing_car_holds_last_metre_before_sweeping_a_ped) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& grid = *w->grid();
    auto& tf = w->traffic_mutable();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    int C = -1, R = -1;
    EXPECT(find_street_pair(grid, C, R));
    if (C < 0) return;
    quiesce_ambient_traffic(*w);

    // A person standing mid-lane (southbound lane half, sub_x 72).
    goc::core::Entity blocker;
    blocker.id = 0xFFF0C002u;
    blocker.kind = goc::core::EntityKind::Person;
    blocker.fine_col = static_cast<std::uint16_t>(C);
    blocker.fine_row = static_cast<std::uint16_t>(R);
    blocker.sub_x = 72;
    blocker.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(blocker);
    const std::size_t bi = w->entities().size() - 1;

    std::size_t car_i = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].raw_tag == 13 && all[i].gang < 0) {
            car_i = i;
            break;
        }
    EXPECT(car_i != SIZE_MAX);
    if (car_i == SIZE_MAX) return;
    all[car_i].fine_col = static_cast<std::uint16_t>(C);
    all[car_i].fine_row = static_cast<std::uint16_t>(R - 4);
    all[car_i].sub_x = 72;
    all[car_i].sub_y = 48;
    all[car_i].facing = 8;

    goc::core::Msvc1998Rng rng(13u);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    bool overlapped = false;
    for (int t = 0; t < 400; ++t) {
        tf.tick(store, rng, 1);
        const Pt pw = world_of(all[bi]), cw = world_of(all[car_i]);
        if (goc::core::TrafficSystem::point_in_box(pw.wx, pw.wy, cw.wx, cw.wy,
                                                   0, 1))
            overlapped = true;
    }
    const int car_row_held = all[car_i].fine_row;
    // The car queued short of the person (may have jam-broken elsewhere
    // after 64 blocked ticks, which is also acceptable drain behaviour —
    // either way it never overlapped).
    std::printf("  car row after hold window: %d (ped at %d), overlapped=%d\n",
                car_row_held, R, overlapped ? 1 : 0);
    EXPECT(!overlapped);

    // Clear the person off the lane: traffic flows again through the cell.
    all[bi].sub_x = 20;   // back to the kerb half
    all[car_i].fine_col = static_cast<std::uint16_t>(C);
    all[car_i].fine_row = static_cast<std::uint16_t>(R - 4);
    all[car_i].sub_x = 72;
    all[car_i].sub_y = 48;
    all[car_i].facing = 8;
    for (int t = 0; t < 300; ++t) tf.tick(store, rng, 1);
    std::printf("  after clear: car row=%u\n", all[car_i].fine_row);
    EXPECT(static_cast<int>(all[car_i].fine_row) > R);   // drained past
}

// THE permanent assertion loop (user bug report): N ticks of stock Scene1
// at 1X and at 10X — ZERO frames with a pedestrian inside a MOVING
// vehicle's footprint (footprint = the draw-box reduction shared with the
// sim: TrafficSystem::kBoxAlongHalf/kBoxAcrossHalf around the sprite
// anchor, oriented by the motion axis). The BEFORE pass (interaction
// switched off = the pre-fix behaviour) must show violations — proving the
// repro — and the AFTER pass (defaults) must show none.
GOC_TEST(crossing_no_ped_inside_moving_car_footprint_scene1) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    struct Pass {
        int speed_level;   // scheduler speed (0 = 1X, 4 = 10X)
        bool fix_on;
        long long violations = 0;
        long long moving_samples = 0;
    };
    Pass passes[4] = {
        {0, false}, {4, false}, {0, true}, {4, true}};
    const int kTicks = 1400;   // ~42 sim-seconds at 1X, ~7 minutes at 10X
    for (Pass& p : passes) {
        auto w = load_world("Scene1");
        EXPECT(w.has_value());
        if (!w) return;
        w->begin_working_week();   // release the planning gate: sim runs
        w->movement().set_crossing_checks(p.fix_on);
        w->traffic_mutable().set_ped_yield(p.fix_on);
        w->scheduler().set_speed_level(p.speed_level);
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        std::vector<Pt> prev(all.size());
        for (std::size_t i = 0; i < all.size(); ++i) prev[i] = world_of(all[i]);
        for (int t = 0; t < kTicks; ++t) {
            w->advance(0.0334);   // one master tick (tick_scale = 1 or 10)
            if (all.size() > prev.size()) prev.resize(all.size());
            // Sample the frame: every moving tag-13 vehicle vs every
            // on-map person.
            for (std::size_t vi = 0; vi < all.size(); ++vi) {
                const auto& v = all[vi];
                if (v.kind != goc::core::EntityKind::Vehicle ||
                    v.raw_tag != 13)
                    continue;
                const Pt now = world_of(v);
                const int mdx = now.wx - prev[vi].wx;
                const int mdy = now.wy - prev[vi].wy;
                if (mdx == 0 && mdy == 0) { prev[vi] = now; continue; }
                ++p.moving_samples;
                // Footprint orientation = the sprite's facing quartet (the
                // drawn pose; both movers keep it on the live heading —
                // a mid-tick TURNER's dominant displacement axis can
                // mismatch its end-of-frame pose).
                const int adx =
                    (v.facing == 4) ? 1 : (v.facing == 12) ? -1 : 0;
                for (std::size_t pi2 = 0; pi2 < all.size(); ++pi2) {
                    const auto& e = all[pi2];
                    if (e.kind != goc::core::EntityKind::Person || !e.on_map())
                        continue;
                    const Pt pw = world_of(e);
                    if (goc::core::TrafficSystem::point_in_box(
                            pw.wx, pw.wy, now.wx, now.wy, adx, adx ? 0 : 1)) {
                        ++p.violations;
                        if (p.fix_on && p.violations <= 6)
                            std::printf("  [viol] t=%d car(gang=%d src=%u "
                                        "id=%08X drv=%u) w(%d,%d)<-prev(%d,%d)"
                                        " d=(%d,%d) ped id=%08X w(%d,%d)\n",
                                        t, v.gang, v.source_section, v.id,
                                        v.driver_index1, now.wx, now.wy,
                                        now.wx - mdx, now.wy - mdy, mdx, mdy,
                                        e.id, pw.wx, pw.wy);
                    }
                }
                prev[vi] = now;
            }
            for (std::size_t i = 0; i < all.size(); ++i)
                if (all[i].kind == goc::core::EntityKind::Person)
                    prev[i] = world_of(all[i]);
        }
        std::printf("  %s @%s: violations=%lld over %d ticks (%lld moving "
                    "car-samples)\n",
                    p.fix_on ? "FIX " : "BASE", p.speed_level ? "10X" : "1X",
                    p.violations, kTicks, p.moving_samples);
    }
    // The repro exists (pre-fix behaviour overlaps somewhere at each speed)…
    EXPECT(passes[0].violations + passes[1].violations > 0);
    // …and the fix eliminates it completely at both speeds.
    EXPECT_EQ(passes[2].violations, 0LL);
    EXPECT_EQ(passes[3].violations, 0LL);
}
