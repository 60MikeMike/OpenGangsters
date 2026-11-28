// (wave 39, 2026-11-21): GEN-ROSTER-B (3) - a generated city's starting car parked
// as 0x6CC190 parks it (vt+0x3C with the command's +0x2D0 -> 0x614E10 -> 0x6161E0's spiral),
// the junction patches' vertex gate (0x5382B0 pass 3) and GOCS v93.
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

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/move/driving.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

struct Y4GenFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

Y4GenFixture& y4_gen_fixture() {
    static Y4GenFixture f = [] {
        Y4GenFixture x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = x.names.has_value();
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> y4_gen(const goc::core::CityGenParams& p) {
    Y4GenFixture& f = y4_gen_fixture();
    if (!f.ok) return std::nullopt;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                    f.ver_pool, f.hor_pool, nullptr);
}

bool y4_install(World& w, const goc::core::CityGenParams& p) {
    auto r = y4_gen(p);
    if (!r) return false;
    w.set_names(&*y4_gen_fixture().names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

// The gang's seeded starting car (DrivingSystem::seed_gang_garages: tag 13, source 0xFD).
const Entity* y4_starting_car(const World& w, int g) {
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13 && e.gang == g &&
            e.source_section == goc::core::DrivingSystem::kSeedSource)
            return &e;
    return nullptr;
}

// 0x6161E0 LABEL_109 as read (.1), written out on its own: the spiral from the
// HQ cell, north first, then east / south / west, runs 1, 1, 2, 2, ...; the cell must sit
// inside the 5-cell margin, be type 0, carry no vehicle, no vertex gate and a lane code
// 0/8 (partner x + 1), 1/9 (x - 1), 2/A (y + 1) or 3/B (y - 1), the partner a type-0 cell
// with no vehicle. `cars` are the cells holding a vehicle when the car was built.
bool y4_retail_spiral(const CityGrid& grid, const std::vector<std::pair<int, int>>& cars,
                      int hx, int hy, int& ox, int& oy) {
    auto has_car = [&](int x, int y) {
        for (const auto& c : cars)
            if (c.first == x && c.second == y) return true;
        return false;
    };
    auto road = [&](int x, int y) -> const Cell* {
        if (x < 0 || y < 0) return nullptr;
        const Cell* c = grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
        return (c && c->type == 0) ? c : nullptr;
    };
    const int xs = static_cast<int>(grid.fine_width()) - 5;
    const int ys = static_cast<int>(grid.fine_height()) - 5;
    const int dirs[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
    int x = hx, y = hy, d = 0, len = 1, n = 0;
    while (n < 10000) {
        for (int rep = 0; rep < 2; ++rep) {
            for (int s = 0; s < len && n < 10000; ++s, ++n) {
                x += dirs[d][0];
                y += dirs[d][1];
                if ((x == hx && y == hy) || x < 5 || y < 5 || x >= xs || y >= ys) continue;
                const Cell* c = road(x, y);
                if (!c || has_car(x, y) || c->vertex_gate) continue;
                int px = x, py = y;
                if (c->shape == 0 || c->shape == 8) ++px;
                else if (c->shape == 1 || c->shape == 9) --px;
                else if (c->shape == 2 || c->shape == 10) ++py;
                else if (c->shape == 3 || c->shape == 11) --py;
                else continue;
                if (!road(px, py) || has_car(px, py)) continue;
                ox = x;
                oy = y;
                return true;
            }
            d = (d + 1) % 4;
        }
        ++len;
    }
    return false;
}

}  // namespace

// GEN-ROSTER-B (3): 0x6CC190's first loop parks each starting car through vt+0x3C (0x5FA380
// -> 0x614E10) with the command's +0x2D0, the HQ position: 0x6161E0's spiral from it picks
// the first free two-lane cell, and 0x614E10 sets the subs and +0x4A by the lane code
// (0/8 (52, 48) 8, 1/9 (44, 48) 0, 2/A (48, 52) 12, 3/B (48, 44) 4). Red before: the cars
// stood on the recode's lane berth (the first drivable straight lane of a square ring).
GOC_TEST(y4_starting_car_parks_by_the_hq_spiral) {
    for (const std::uint32_t seed : {7u, 20260715u, 424242u}) {
        goc::core::CityGenParams p;
        p.seed = seed;
        World w;
        if (!y4_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
        std::vector<std::pair<int, int>> cars;   // the ambient cars, then each gang's
        for (const Entity& e : w.entities().all())
            if (e.kind == EntityKind::Vehicle && e.gang < 0)
                cars.emplace_back(e.fine_col, e.fine_row);
        int checked = 0;
        for (std::size_t g = 0; g < w.gangs().size(); ++g) {
            const auto& gd = w.gangs()[g];
            if (!gd.active || gd.hq_col < 0) continue;
            const Entity* car = y4_starting_car(w, static_cast<int>(g));
            EXPECT(car != nullptr);
            if (!car) continue;
            int ex = -1, ey = -1;
            EXPECT(y4_retail_spiral(*w.grid(), cars, gd.hq_col, gd.hq_row, ex, ey));
            std::printf("  seed %u g%zu HQ (%d,%d): car (%u,%u) sub (%d,%d) f%u, spiral (%d,%d)\n",
                        seed, g, gd.hq_col, gd.hq_row, car->fine_col, car->fine_row,
                        car->sub_x, car->sub_y, car->facing, ex, ey);
            EXPECT_EQ(static_cast<int>(car->fine_col), ex);
            EXPECT_EQ(static_cast<int>(car->fine_row), ey);
            const Cell* c = w.grid()->at(car->fine_col, car->fine_row);
            EXPECT(c != nullptr);
            if (c) {
                const int sh = c->shape & 0x7;
                const int sx = sh == 0 ? 52 : sh == 1 ? 44 : 48;
                const int sy = sh == 2 ? 52 : sh == 3 ? 44 : 48;
                const int f = sh == 0 ? 8 : sh == 1 ? 0 : sh == 2 ? 12 : 4;
                EXPECT_EQ(static_cast<int>(car->sub_x), sx);
                EXPECT_EQ(static_cast<int>(car->sub_y), sy);
                EXPECT_EQ(static_cast<int>(car->facing), f);
            }
            cars.emplace_back(car->fine_col, car->fine_row);
            ++checked;
        }
        EXPECT(checked >= 2);
    }
}

// GEN-ROSTER-B (3): 0x5382B0 pass 3 replaces each junction patch with 0x6737A0 cells (+0x2C
// bit 0x10). A minor x minor crossing's 2 x 2 is gated and the lane cells beside it are
// not; an avenue crossing's strips are gated across the avenue. Red before: no gate.
GOC_TEST(y4_generated_junction_patches_carry_the_vertex_gate) {
    goc::core::CityGenParams p;
    p.seed = 7;
    auto r = y4_gen(p);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = r->grid;
    int gated = 0, gated_lanes = 0, corners = 0, corners_gated = 0;
    for (std::uint32_t y = 0; y < g.fine_height(); ++y)
        for (std::uint32_t x = 0; x < g.fine_width(); ++x) {
            const Cell* c = g.at(x, y);
            if (!c || c->type != 0) continue;
            const int sh = c->shape;
            const bool corner = (sh >= 4 && sh <= 7) || (sh >= 12 && sh <= 15);
            if (corner) {
                ++corners;
                if (c->vertex_gate) ++corners_gated;
            }
            if (c->vertex_gate) {
                ++gated;
                if (sh <= 3 || (sh >= 8 && sh <= 11)) ++gated_lanes;
            }
        }
    std::printf("  seed 7: %d gated cells (%d straight lanes), corners %d / %d gated\n", gated,
                gated_lanes, corners_gated, corners);
    // Every corner piece ends up inside a patch (the scan stops only on ungated corners).
    EXPECT_EQ(corners_gated, corners);
    EXPECT(gated > corners);
    EXPECT(gated_lanes > 0);   // the avenue strips cross the avenue's lanes
    // A pre-v93 generator still marks the gate (it is the city's state; only the parking
    // reads it).
    goc::core::CityGenParams p0 = p;
    p0.generator_pre_v93 = true;
    auto r0 = y4_gen(p0);
    EXPECT(r0.has_value());
    if (!r0) return;
    int gated0 = 0;
    for (const Cell& c : r0->grid.cells())
        if (c.vertex_gate) ++gated0;
    EXPECT_EQ(gated0, gated);
}

// GOCS v93: the pre-v93 generator keeps the lane berth (the old placement), so a save it wrote
// regenerates its own city. Red before: no pre-v93 arm.
GOC_TEST(y4_pre_v93_generator_keeps_the_lane_berth) {
    goc::core::CityGenParams p;
    p.seed = 7;
    p.generator_pre_v93 = true;
    World w0;
    if (!y4_install(w0, p)) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p1;
    p1.seed = 7;
    World w1;
    EXPECT(y4_install(w1, p1));
    int moved = 0, cars = 0;
    for (std::size_t g = 0; g < w0.gangs().size(); ++g) {
        const Entity* a = y4_starting_car(w0, static_cast<int>(g));
        const Entity* b = y4_starting_car(w1, static_cast<int>(g));
        EXPECT_EQ(a != nullptr, b != nullptr);
        if (!a || !b) continue;
        ++cars;
        // The berth: a drivable straight lane within the HQ's ring 12 (the old search).
        const auto& gd = w0.gangs()[g];
        const int cheb = std::max(std::abs(a->fine_col - gd.hq_col), std::abs(a->fine_row - gd.hq_row));
        EXPECT(cheb >= 1 && cheb <= 12);
        if (a->fine_col != b->fine_col || a->fine_row != b->fine_row) ++moved;
        std::printf("  g%zu: pre-v93 (%u,%u), v93 (%u,%u)\n", g, a->fine_col, a->fine_row,
                    b->fine_col, b->fine_row);
    }
    EXPECT(cars >= 2);
    EXPECT(moved > 0);
    EXPECT_EQ(w0.entities().size(), w1.entities().size());
}

// GOCS v93: a "New City" save stamped v91 / v92 reads as the pre-v93 generator's
// (regen_pre_v93; not pre-v91) and loads onto that generator's city; a v93 save does not.
GOC_TEST(y4_v92_generated_city_save_loads) {
    goc::core::CityGenParams p;
    p.seed = 4244;
    p.generator_pre_v93 = true;
    World w;
    if (!y4_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const std::string tmp = goctest::temp_fixture("goc_y4_v92_city");
    for (const std::uint32_t v : {91u, 92u}) {
        EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
        {
            std::ifstream f(tmp, std::ios::binary);
            std::vector<char> b{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
            f.close();
            EXPECT(goctest::downgrade_gocs_image(b, v));
            std::ofstream(tmp, std::ios::binary | std::ios::trunc)
                .write(b.data(), static_cast<std::streamsize>(b.size()));
        }
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT_EQ(gi.version, v);
        EXPECT(goc::core::regen_pre_v93(gi));
        EXPECT(!goc::core::regen_pre_v91(gi));
        goc::core::CityGenParams p2;
        p2.seed = 4244;
        p2.generator_pre_v88 = goc::core::regen_pre_v88(gi);
        p2.generator_pre_v91 = goc::core::regen_pre_v91(gi);
        p2.generator_pre_v93 = goc::core::regen_pre_v93(gi);
        World w2;
        EXPECT(y4_install(w2, p2));
        w2.set_ticks_per_week(400);
        EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
        const Entity* a = y4_starting_car(w, 0);
        const Entity* b = y4_starting_car(w2, 0);
        EXPECT(a != nullptr && b != nullptr);
        if (a && b) {
            std::printf("  v%u: loaded, g0 car (%u,%u)\n", v, b->fine_col, b->fine_row);
            EXPECT_EQ(a->fine_col, b->fine_col);
            EXPECT_EQ(a->fine_row, b->fine_row);
        }
    }
    goc::core::CityGenParams p3;
    p3.seed = 4244;
    World w3;
    EXPECT(y4_install(w3, p3));
    w3.set_ticks_per_week(400);
    EXPECT(goc::core::save_world_state(w3, "New City #4244", tmp));
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, goc::core::current_save_version());
    EXPECT(!goc::core::regen_pre_v93(gi));
    std::error_code ec;
    fs::remove(tmp, ec);
}
