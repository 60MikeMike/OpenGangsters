// (wave 39): movement / traffic rows.
//
// PED-MEDIAN-KERB: retail's Walk goal (0x5D2740 case 2) runs the
// kerb scan 0x5DC8C0 (thunk 0x405083) only inside one cell, when the step
// crosses a quadrant line (005D2740.txt:627-635), and only through the switch
// on the cell's shape byte +0x6C (:652-768: cases 0..15). A step into another
// cell takes the else arm (:769-795), which re-reads +0x6C from the new cell and
// runs no scan. So a man stepping off a median refuge (37 / 38) onto the band
// 54, or across 54, never waits there. The recode gated any pavement ->
// roadway step: the P2 officer was held on the median (87,70) of Scene1's
// north-south boulevard (columns 85..89) by the cars of column 86.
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

std::optional<goc::core::World> y2_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int y2_shape(const goc::core::CityGrid& g, int c, int r) {
    if (c < 0 || r < 0 || c >= static_cast<int>(g.fine_width()) ||
        r >= static_cast<int>(g.fine_height()))
        return -1;
    const goc::core::Cell* x = g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    return (x && x->type == 0) ? x->shape : -1;
}

}  // namespace

// A walker on the median refuge (87,70) bound west across the band cell (86,70)
// while a car stands on column 86 three rows north, its 5-cell approach sweep
// covering (86,70). Retail: the step (87,70) -> (86,70) is a cell change, no
// scan, so he crosses. The recode before: held on the median for as long as
// the car's sweep stood there.
GOC_TEST(y2_ped_median_step_onto_band_runs_no_kerb_scan_0x5D2740) {
    auto w = y2_scene1();
    if (!w) return;
    const auto& grid = *w->grid();
    // The boulevard row: (89,70) 13, (88,70) 54, (87,70) 38,
    // (86,70) 54, (85,70) 12.
    EXPECT(y2_shape(grid, 87, 70) == 38);
    EXPECT(y2_shape(grid, 86, 70) == 54);
    EXPECT(y2_shape(grid, 85, 70) == 12);
    if (y2_shape(grid, 87, 70) != 38 || y2_shape(grid, 86, 70) != 54) return;
    auto& mv = w->movement();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // Park every ambient car on a built cell (no sweep), as test_crossing does.
    int bc = -1, br = -1;
    for (const goc::core::Cell& c : grid.cells())
        if (c.type != 0) {
            bc = c.fine_col;
            br = c.fine_row;
            break;
        }
    std::size_t car_i = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Vehicle || (e.raw_tag != 13 && e.raw_tag != 12))
            continue;
        if (car_i == SIZE_MAX && e.raw_tag == 13 && e.gang < 0) car_i = i;
        e.fine_col = static_cast<std::uint16_t>(bc);
        e.fine_row = static_cast<std::uint16_t>(br);
        e.sub_x = 48;
        e.sub_y = 48;
    }
    EXPECT(car_i != SIZE_MAX);
    if (car_i == SIZE_MAX) return;
    // The car: column 86 (the band's west half, southbound), three rows up.
    all[car_i].fine_col = 86;
    all[car_i].fine_row = 67;
    all[car_i].sub_x = 48;
    all[car_i].sub_y = 48;
    all[car_i].facing = 8;
    w->traffic_mutable().bind(const_cast<goc::core::EntityStore&>(w->entities()), grid);

    goc::core::Entity probe;
    probe.id = 0xFFF0B201u;
    probe.kind = goc::core::EntityKind::Person;
    probe.fine_col = 87;
    probe.fine_row = 70;
    probe.sub_x = 8;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);
    EXPECT(mv.walkable(86, 70));
    EXPECT(mv.walkable(85, 70));
    EXPECT(mv.order_goto(pi, 85, 70));

    goc::core::Msvc1998Rng rng(7u);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    int held = 0;
    bool crossed = false;
    for (int t = 0; t < 200 && !crossed; ++t) {
        mv.tick(store, rng, 1);   // cars frozen: the sweep is rebuilt from the standing car
        const auto& p = all[pi];
        if (p.fine_col == 87 && p.action == 2) ++held;
        if (p.fine_col <= 86) crossed = true;
    }
    std::printf("  median walker: held %d ticks, at (%u,%u) sub %d,%d, crossed=%d\n", held,
                all[pi].fine_col, all[pi].fine_row, all[pi].sub_x, all[pi].sub_y,
                crossed ? 1 : 0);
    EXPECT(crossed);
    mv.cancel_goto(pi);
}

// POST-DOOR-STEP: 0x5D2740 case 2 clamps a Walk goal's overshoot onto the goal
// in world position, cell included (005D2740.txt:609-620; the sign helpers 0x609B30 / 0x609B70).
// A post man's lane goal (73,89) on signs (-1,+1) from (95,51,81,81), at speed 4's stride of
// 20 px: retail ends the goal on (95,51,73,89). The recode clamped only inside the goal's cell,
// so the 20 px step took him to (95,52,61,5), past both bytes and into the next cell (Scene1
// man 2026 on the kerb stream then ran his last goal from row 52 and stood on (95,53)).
GOC_TEST(y2_lane_goal_overshoot_clamps_across_the_cell_edge_0x5D2740) {
    auto w = y2_scene1();
    if (!w) return;
    auto& mv = w->movement();
    goc::core::Entity cop;
    cop.id = 0xFFF0B202u;
    cop.kind = goc::core::EntityKind::Person;
    cop.raw_tag = 17;
    cop.fine_col = 95;
    cop.fine_row = 51;
    cop.sub_x = 81;
    cop.sub_y = 81;
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    store.add(cop);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);
    EXPECT(mv.order_goto(pi, 95, 51));
    mv.set_dest_sub(pi, 73, 89);
    goc::core::MovementSystem::LaneGoal g;
    g.sx = 73;
    g.sy = 89;
    g.gx = -1;
    g.gy = 1;
    mv.set_lane(pi, {g});
    goc::core::Msvc1998Rng rng(5u);
    const auto& p = w->entities().all()[pi];
    bool left = false;
    for (int t = 0; t < 12; ++t) {
        mv.tick(store, rng, 10);
        if (p.fine_col != 95 || p.fine_row != 51) left = true;
    }
    std::printf("  lane walker at (%u,%u,%d,%d), left the cell %d\n", p.fine_col, p.fine_row, p.sub_x,
                p.sub_y, left ? 1 : 0);
    EXPECT(!left);
    EXPECT(p.fine_col == 95 && p.fine_row == 51 && p.sub_x == 73 && p.sub_y == 89);
    mv.cancel_goto(pi);
}
