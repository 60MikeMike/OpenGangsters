// (wave 41, 2026-11-22): PLANNER-5F2F60 part (a), the car planners' plumbing. The
// avenue records city+800 / +1072 (section 2's header, 0x657D90 L707-L716), the river band
// bytes city+5336 / +5337 (section 0) carried to the move systems with the 0x5F2F60 band
// test, and retail's car target (0x4C3DD0 -> 0x617010 -> 0x617090 -> 0x6161E0). Nothing
// routes differently yet
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/map/city_gen.h"
#include "core/move/driving.h"
#include "core/move/movement.h"
#include "core/move/river_course.h"
#include "core/move/traffic.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

std::optional<World> m3a_load(const char* folder, const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / folder / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// A scripted IRng that counts its draws.
class M3aRng final : public goc::core::IRng {
public:
    explicit M3aRng(std::vector<std::uint32_t> v) : v_(std::move(v)) {}
    std::uint32_t next_u32() override {
        ++draws;
        const std::uint32_t r = v_.empty() ? 0u : v_[i_ % v_.size()];
        ++i_;
        return r;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::vector<std::uint32_t> v_;
    std::size_t i_ = 0;
};

// 0x6161E0 LABEL_109 as read, written out on its own: the square spiral from (hx, hy) whose
// first step is `d0` (0 north, 1 east, 2 south, 3 west); it turns clockwise (an x run to y
// by its sign, a y run to x against it), runs 1, 1, 2, 2, ...; the cell must sit inside the
// 5-cell margin, not be the start, be type 0 with no claim and no vertex gate, carry a lane
// code 0/8 (partner x + 1), 1/9 (x - 1), 2/A (y + 1) or 3/B (y - 1), the partner a type-0
// cell with no claim. At most 10,000 steps.
bool m3a_spiral(const CityGrid& grid, const std::vector<std::pair<int, int>>& claims, int hx,
                int hy, int d0, int& ox, int& oy) {
    auto claimed = [&](int x, int y) {
        for (const auto& c : claims)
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
    int x = hx, y = hy, d = d0, len = 1, n = 0;
    while (n < 10000) {
        for (int rep = 0; rep < 2; ++rep) {
            for (int s = 0; s < len && n < 10000; ++s, ++n) {
                x += dirs[d][0];
                y += dirs[d][1];
                if ((x == hx && y == hy) || x < 5 || y < 5 || x >= xs || y >= ys) continue;
                const Cell* c = road(x, y);
                if (!c || claimed(x, y) || c->vertex_gate) continue;
                int px = x, py = y;
                if (c->shape == 0 || c->shape == 8) ++px;
                else if (c->shape == 1 || c->shape == 9) --px;
                else if (c->shape == 2 || c->shape == 10) ++py;
                else if (c->shape == 3 || c->shape == 11) --py;
                else continue;
                if (!road(px, py) || claimed(px, py)) continue;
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

bool m3a_lane(const Cell* c) {
    if (!c || c->type != 0) return false;
    return c->shape <= 3 || (c->shape >= 8 && c->shape <= 11);
}

}  // namespace

// Scene1's avenue records and river band as the install holds them (section 2's header at
// stream +70..+101, 0x657D90 L707-L716; section 0's bytes 320 / 321, L645-L650). Red
// before: CityGrid carried neither (the recode derived the bands from the median shapes and
// left section 0's bytes in the scenario capture).
GOC_TEST(m3a_scene1_avenue_records_and_river_band) {
    auto w = m3a_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    const int cols[4] = {8, 17, 31, 35};
    const int rows[4] = {4, 8, 19, 27};
    for (int i = 0; i < 4; ++i) {
        EXPECT_EQ(g.avenue_col(i), cols[i]);
        EXPECT_EQ(g.avenue_row(i), rows[i]);
    }
    EXPECT_EQ(g.avenue_col(4), -1);   // only four records
    EXPECT_EQ(static_cast<int>(g.river_band_top()), 105);
    EXPECT_EQ(static_cast<int>(g.river_band_bottom()), 129);
    // The boulevard columns driving.cpp names (fine 157 / 177) are records 2 and 3.
    EXPECT_EQ(157 / 5, g.avenue_col(2));
    EXPECT_EQ(177 / 5, g.avenue_col(3));
}

// The census over every shipped scenario, tutorial and multiplayer scene: the grid holds
// section 2's records and section 0's band bytes; each record matches the median shapes the
// recode's TrafficSystem derives its bands from (38 in a vertical record's block column, 37
// in a horizontal record's block row, and no median outside the records); and 0x654AD0's
// name copy holds (an avenue's two flanking street-name slots carry one name).
GOC_TEST(m3a_avenue_records_census) {
    int files = 0, bad_band = 0, bad_median = 0, bad_names = 0;
    const char* folders[3] = {"Scenarios", "Tutorials", "Multiplayer Scenarios"};
    for (const char* folder : folders) {
        for (int k = 1; k <= 10; ++k) {
            const std::string name = std::string(folder) == "Tutorials"
                                         ? "Tutorial" + std::to_string(k)
                                         : "Scene" + std::to_string(k);
            auto w = m3a_load(folder, name);
            if (!w || !w->grid()) continue;
            ++files;
            const CityGrid& g = *w->grid();
            const auto& s0 = w->scenario_extras().global;
            if (!s0.ok || g.river_band_top() != s0.b5336 || g.river_band_bottom() != s0.b5337)
                ++bad_band;
            std::vector<int> vmed(g.width(), 0), hmed(g.height(), 0);
            for (const Cell& c : g.cells()) {
                if (c.type != 0) continue;
                if (c.shape == 38) vmed[c.fine_col / 5] = 1;
                if (c.shape == 37) hmed[c.fine_row / 5] = 1;
            }
            std::vector<int> vrec(g.width(), 0), hrec(g.height(), 0);
            for (int i = 0; i < 4; ++i) {
                const int c = g.avenue_col(i), r = g.avenue_row(i);
                if (c >= 0 && c < static_cast<int>(g.width())) vrec[static_cast<std::size_t>(c)] = 1;
                if (r >= 0 && r < static_cast<int>(g.height())) hrec[static_cast<std::size_t>(r)] = 1;
                const auto& sv = g.street_names_vertical();
                const auto& sh = g.street_names_horizontal();
                if (c < 0 || static_cast<std::size_t>(c) + 1 >= sv.size() ||
                    sv[static_cast<std::size_t>(c)] != sv[static_cast<std::size_t>(c) + 1])
                    ++bad_names;
                if (r < 0 || static_cast<std::size_t>(r) + 1 >= sh.size() ||
                    sh[static_cast<std::size_t>(r)] != sh[static_cast<std::size_t>(r) + 1])
                    ++bad_names;
            }
            if (vmed != vrec || hmed != hrec) {
                ++bad_median;
                std::printf("  %s/%s: the medians differ from the records\n", folder,
                            name.c_str());
            }
        }
    }
    std::printf("  %d files: band %d, median %d, names %d mismatches\n", files, bad_band,
                bad_median, bad_names);
    EXPECT(files >= 20);
    EXPECT_EQ(bad_band, 0);
    EXPECT_EQ(bad_median, 0);
    EXPECT_EQ(bad_names, 0);
}

// A generated city's grid carries the generator's records and band (0x5330C0: 5 * min row
// and 5 * max row + 4; no river 5H and H + 4), byte-wide. Red before: zeros / -1.
GOC_TEST(m3a_generated_city_carries_records_and_band) {
    auto t = goc::data::EconomyTables::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    if (!t) { std::printf("  (skipped: no install)\n"); return; }
    int maps = 0, river = 0, dry = 0;
    for (std::uint32_t seed = 1; seed <= 24; ++seed) {
        goc::core::CityGenParams p;
        p.seed = seed;
        auto r = goc::core::generate_city(p, *t, nullptr, nullptr, {}, {}, nullptr);
        if (!r) continue;
        ++maps;
        for (int i = 0; i < 4; ++i) {
            EXPECT_EQ(r->grid.avenue_col(i), r->avenue_cols[static_cast<std::size_t>(i)]);
            EXPECT_EQ(r->grid.avenue_row(i), r->avenue_rows[static_cast<std::size_t>(i)]);
        }
        const int H = static_cast<int>(r->grid.height());
        if (r->has_river) {
            ++river;
            EXPECT_EQ(static_cast<int>(r->grid.river_band_top()), 5 * r->river_min_row);
            EXPECT_EQ(static_cast<int>(r->grid.river_band_bottom()), 5 * r->river_max_row + 4);
        } else {
            ++dry;
            EXPECT_EQ(static_cast<int>(r->grid.river_band_top()), 5 * H);
            EXPECT_EQ(static_cast<int>(r->grid.river_band_bottom()), H + 4);
        }
    }
    std::printf("  %d maps: %d with a river, %d without\n", maps, river, dry);
    EXPECT_EQ(maps, 24);
    EXPECT(river >= 8);
    EXPECT(dry >= 1);
}

// The band reaches the movement, driving and traffic systems (RiverCourse), and 0x5F2F60's
// test reads it as retail does: strictly inside (top - 5, bottom + 5) - Scene1 rows 101..133
// - on either end. Red before: no band on any move system.
GOC_TEST(m3a_move_systems_carry_the_river_band) {
    auto w = m3a_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    goc::core::MovementSystem ms;
    ms.set_grid(&g);
    goc::core::DrivingSystem ds;
    ds.set_grid(&g);
    goc::core::TrafficSystem ts;
    ts.set_grid(&g);
    const goc::core::RiverCourse* rcs[3] = {&ms.river_course(), &ds.river_course(),
                                            &ts.river_course()};
    for (const goc::core::RiverCourse* rc : rcs) {
        EXPECT_EQ(rc->band_top, 105);
        EXPECT_EQ(rc->band_bottom, 129);
        EXPECT(!rc->near_band(100));
        EXPECT(rc->near_band(101));
        EXPECT(rc->near_band(133));
        EXPECT(!rc->near_band(134));
        EXPECT(!rc->same_bank_floods(40, 60));     // north bank, away: the tracer 0x5F4E70
        EXPECT(rc->same_bank_floods(40, 101));     // the to-end near the band: the flood
        EXPECT(rc->same_bank_floods(133, 40));     // the from-end near the band
        EXPECT(!rc->same_bank_floods(150, 134));   // south bank, away
    }
    // A zero band (a city without section 0): top - 5 < row < bottom + 5 is rows -4..4.
    goc::core::RiverCourse z;
    EXPECT(z.near_band(4));
    EXPECT(!z.near_band(5));
    EXPECT(z.near_band(-4));
    EXPECT(!z.near_band(-5));
}

// Retail's car target for a parked journey car (0x617090 -> 0x6161E0 with no route): the
// parking spiral from the destination, its first step from the car's facing +0x4A (0 north,
// 4 east, 8 south, 12 west), the subs by the found cell's code, two 0x607B10 draws. Facing 0
// equals Y4's hq_parking_cell spiral. Another facing takes the car cell's code. A car off the
// lane codes gets no target. Red before: no such function.
GOC_TEST(m3a_retail_car_target_is_the_parking_spiral_from_the_destination) {
    auto w = m3a_load("Scenarios", "Scene1");
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const CityGrid& g = *w->grid();
    goc::core::EntityStore es = w->entities();
    goc::core::DrivingSystem ds;
    ds.bind(es, g);
    auto& all = es.all_mutable();
    std::size_t car = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Vehicle && all[i].gang >= 0 &&
            m3a_lane(g.at(all[i].fine_col, all[i].fine_row))) {
            car = i;
            break;
        }
    EXPECT(car != static_cast<std::size_t>(-1));
    if (car == static_cast<std::size_t>(-1)) return;
    std::vector<std::pair<int, int>> claims;
    for (const Entity& e : all)
        if (e.kind == EntityKind::Vehicle) claims.emplace_back(e.fine_col, e.fine_row);
    const auto& gd = w->gangs()[0];
    const int dests[3][2] = {{gd.hq_col, gd.hq_row}, {100, 60}, {60, 140}};
    for (const auto& d : dests) {
        const int faces[4] = {0, 4, 8, 12};
        for (int k = 0; k < 4; ++k) {
            all[car].facing = static_cast<std::uint8_t>(faces[k]);
            M3aRng rng({0u});
            goc::core::DrivingSystem::CarTarget t;
            EXPECT(ds.retail_car_target(es, car, d[0], d[1], rng, t));
            int ex = -1, ey = -1;
            EXPECT(m3a_spiral(g, claims, d[0], d[1], k, ex, ey));
            std::printf("  dest (%d,%d) facing %d: target (%d,%d) sub (%d,%d), read (%d,%d)\n",
                        d[0], d[1], faces[k], t.col, t.row, t.sub_x, t.sub_y, ex, ey);
            EXPECT(t.found);
            EXPECT_EQ(t.col, ex);
            EXPECT_EQ(t.row, ey);
            EXPECT_EQ(rng.draws, 2);   // rand(0x275), rand(0x276)
            const Cell* c = g.at(static_cast<std::uint32_t>(t.col), static_cast<std::uint32_t>(t.row));
            EXPECT(m3a_lane(c));
            if (c) {
                const int sh = c->shape & 0x7;
                EXPECT_EQ(static_cast<int>(t.sub_x), (sh == 0 || sh == 2) ? 72 : 24);
                EXPECT_EQ(static_cast<int>(t.sub_y), (sh == 1 || sh == 2) ? 72 : 24);
            }
            if (k == 0) {
                int hx = -1, hy = -1;
                EXPECT(goc::core::DrivingSystem::hq_parking_cell(es, g, d[0], d[1], hx, hy));
                EXPECT_EQ(t.col, hx);
                EXPECT_EQ(t.row, hy);
            }
        }
        // An off-quartet facing: the first step from the car cell's code (0/8 south,
        // 1/9 north, 2/A east, 3/B west).
        all[car].facing = 2;
        const Cell* cc = g.at(all[car].fine_col, all[car].fine_row);
        const int sh = cc->shape & 0x7;
        const int d0 = sh == 0 ? 2 : sh == 1 ? 0 : sh == 2 ? 1 : 3;
        M3aRng rng({0u});
        goc::core::DrivingSystem::CarTarget t;
        EXPECT(ds.retail_car_target(es, car, d[0], d[1], rng, t));
        int ex = -1, ey = -1;
        EXPECT(m3a_spiral(g, claims, d[0], d[1], d0, ex, ey));
        EXPECT_EQ(t.col, ex);
        EXPECT_EQ(t.row, ey);
        EXPECT_EQ(rng.draws, 2);
    }
    // Code 0x36 with an off-quartet facing draws the axis (rand(0x2F5) & 1) and the sign
    // (rand(0x2F6) / rand(0x2F7) & 1, 0 -> -1): script 1 then 0 = x, -1 = west.
    const auto home = std::make_pair(all[car].fine_col, all[car].fine_row);
    bool placed = false;
    for (std::uint32_t r = 5; r + 5 < g.fine_height() && !placed; ++r)
        for (std::uint32_t c = 5; c + 5 < g.fine_width() && !placed; ++c) {
            const Cell* p = g.at(c, r);
            if (p && p->type == 0 && p->shape == 0x36) {
                all[car].fine_col = static_cast<std::uint16_t>(c);
                all[car].fine_row = static_cast<std::uint16_t>(r);
                placed = true;
            }
        }
    EXPECT(placed);
    if (placed) {
        std::vector<std::pair<int, int>> moved;
        for (const Entity& e : all)
            if (e.kind == EntityKind::Vehicle) moved.emplace_back(e.fine_col, e.fine_row);
        all[car].facing = 2;
        M3aRng rng({1u, 0u, 0u, 0u});
        goc::core::DrivingSystem::CarTarget t;
        EXPECT(ds.retail_car_target(es, car, 100, 60, rng, t));
        int ex = -1, ey = -1;
        EXPECT(m3a_spiral(g, moved, 100, 60, 3, ex, ey));
        EXPECT_EQ(t.col, ex);
        EXPECT_EQ(t.row, ey);
        EXPECT_EQ(rng.draws, 4);
    }
    // A car standing on a junction corner (codes 4..7): 0x617090's off-road arm, no target.
    bool corner = false;
    for (std::uint32_t r = 5; r + 5 < g.fine_height() && !corner; ++r)
        for (std::uint32_t c = 5; c + 5 < g.fine_width() && !corner; ++c) {
            const Cell* p = g.at(c, r);
            if (p && p->type == 0 && p->shape >= 4 && p->shape <= 7) {
                all[car].fine_col = static_cast<std::uint16_t>(c);
                all[car].fine_row = static_cast<std::uint16_t>(r);
                corner = true;
            }
        }
    EXPECT(corner);
    if (corner) {
        M3aRng rng({0u});
        goc::core::DrivingSystem::CarTarget t;
        EXPECT(!ds.retail_car_target(es, car, 100, 60, rng, t));
        EXPECT_EQ(rng.draws, 0);
    }
    all[car].fine_col = home.first;
    all[car].fine_row = home.second;
}
