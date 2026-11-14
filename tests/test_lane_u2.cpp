// (user report 2026-11-12): "the sidewalk is covering the road" on a
// street beside the water in a generated city.
//
// The spot is the east bank of an UP-BEND river block (content 22) and the
// east edge of the cap above it (content 24). The generator kept one stock
// sample of each block, and both samples stood WEST OF AN AVENUE: their east
// column already carried what the avenue's seam join (0x5382B0 pass 1) and
// the bridge builder (0x545A40 case 35 over a river) write there - junction
// pavement 0x14 down the bend's bank street, bridge ramps 0x57/0x55/0x59 on
// the cap. Away from an avenue that put four pavement cells across the bank
// street (cars see no lane: TrafficSystem::drivable) and three ramp cells in
// the open river.
//
// Retail builds the two blocks the same way everywhere (0x545A40 cases 22 /
// 24, the ring helper 0x54AB00 with masks 28 / 67, every write through
// 0x711AE0) and the joins come afterwards:
//   22 col 4 = 0x24 x4 (bank street, code 0, attr 3) + corner 7
//   24 col 4 = 0x23 (code 3), 0x46 quay, 0x54 water, 0x53 quay end, 0x13
// The stock scenes carry both forms (Scene1: plain (22,24) / (14,23), beside
// the avenue (34,22) / (34,21)); the tests pin each against them.
#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/move/traffic.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "stock_install.h"
#include "test_framework.h"

namespace {
namespace fs = std::filesystem;

struct U2Fixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

U2Fixture& u2_fixture() {
    static U2Fixture f = [] {
        U2Fixture x;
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
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool,
                                     x.hor_pool);
        x.names = goc::data::NamesDat::load(
            (root / "Data" / "Names" / "Names.dat").string());
        x.ok = true;
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> u2_gen(std::uint32_t seed) {
    U2Fixture& f = u2_fixture();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool,
                                    f.hor_pool, nullptr);
}

// The stock Scene1 grid (40x32), or nullopt without a stock install.
std::optional<goc::core::CityGrid> u2_scene1() {
    const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat";
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    const goc::data::Bytes raw((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
    if (!goctest::scene_is_stock("Scene1.dat", raw)) return std::nullopt;
    const auto dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

// What the street compose and the traffic grid read from a type-0 cell: the
// ground template, the lane code (cell+0x29) and the attr byte (cell+0x28).
struct Ground {
    int type = -1, tpl = -1, shape = -1, attr = -1;
    bool operator==(const Ground&) const = default;
};

Ground ground(const goc::core::CityGrid& g, int bx, int by, int sx, int sy) {
    const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(5 * bx + sx),
                                    static_cast<std::uint32_t>(5 * by + sy));
    Ground o;
    if (!c) return o;
    o.type = c->type;
    o.tpl = c->levels.empty() ? -1 : c->levels[0];
    o.shape = c->shape;
    o.attr = c->attr;
    return o;
}

int zone_of(const goc::core::CityGrid& g, int bx, int by) {
    if (bx < 0 || by < 0 || bx >= 40 || by >= 32) return -1;
    return static_cast<int>(
        g.block_zone(static_cast<std::size_t>(by) * 40 + bx));
}

bool is_h_avenue(int z) { return z == 34 || z == 36 || z == 41; }
bool is_v_avenue(int z) { return z == 35 || z == 36 || z == 37; }

// Seeds 1..24 at 40x32: enough river maps to hold every form below.
constexpr std::uint32_t kSeedLo = 1, kSeedHi = 24;
}  // namespace

// The east column of an up-bend (22) and of its cap (24), by what stands to
// the east. Retail: 0x545A40 cases 22/24 + 0x54AB00, then the avenue joins.
GOC_TEST(u2_citygen_up_bend_east_bank_is_a_street) {
    if (!u2_fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bends_plain = 0, bends_avenue = 0, caps_river = 0, caps_bridge = 0;
    int bad = 0;
    auto want = [&](std::uint32_t seed, const goc::core::CityGrid& g, int bx,
                    int by, int sx, int sy, Ground w) {
        const Ground got = ground(g, bx, by, sx, sy);
        if (got == w) return;
        if (bad < 12)
            std::printf("  seed %u block (%d,%d) zone %d cell (%d,%d): type %d "
                        "tpl %d shape %d attr %d, retail tpl %d shape %d attr "
                        "%d\n", seed, bx, by, zone_of(g, bx, by), sx, sy,
                        got.type, got.tpl, got.shape, got.attr, w.tpl, w.shape,
                        w.attr);
        ++bad;
    };
    for (std::uint32_t seed = kSeedLo; seed <= kSeedHi; ++seed) {
        auto r = u2_gen(seed);
        if (!r) return;
        const goc::core::CityGrid& g = r->grid;
        for (int by = 0; by < 32; ++by)
            for (int bx = 0; bx < 39; ++bx) {
                const int z = zone_of(g, bx, by);
                const int east = zone_of(g, bx + 1, by);
                if (z == 22 && !is_h_avenue(zone_of(g, bx, by + 1))) {
                    if (east == 35) {
                        // Scene1 (34,22) | (35,22): junction pavement down
                        // the bank, the avenue's own kerb line 8 / 0xF.
                        ++bends_avenue;
                        for (int sy = 0; sy < 4; ++sy) {
                            want(seed, g, bx, by, 4, sy, {0, 20, 20, 1});
                            want(seed, g, bx + 1, by, 0, sy, {0, 8, 8, 3});
                        }
                        want(seed, g, bx, by, 4, 4, {0, 10, 10, 3});
                        want(seed, g, bx + 1, by, 0, 4, {0, 15, 15, 3});
                    } else if (!is_v_avenue(east)) {
                        // Scene1 (22,24): the bank street runs through.
                        ++bends_plain;
                        for (int sy = 0; sy < 4; ++sy) {
                            want(seed, g, bx, by, 4, sy, {0, 36, 0, 3});
                            const goc::core::Cell* c =
                                g.at(static_cast<std::uint32_t>(5 * bx + 4),
                                     static_cast<std::uint32_t>(5 * by + sy));
                            // (c) of the report: the cars' lane is there.
                            EXPECT(goc::core::TrafficSystem::drivable(c));
                        }
                        want(seed, g, bx, by, 4, 4, {0, 7, 7, 3});
                    }
                }
                if (z == 24 && !is_h_avenue(zone_of(g, bx, by - 1))) {
                    if (east == 37) {
                        // Scene1 (34,21): the bridge's west ramps + joins.
                        ++caps_bridge;
                        want(seed, g, bx, by, 4, 0, {0, 11, 11, 3});
                        want(seed, g, bx, by, 4, 1, {0, 87, 87, 0});
                        want(seed, g, bx, by, 4, 2, {0, 85, 85, 0});
                        want(seed, g, bx, by, 4, 3, {0, 89, 89, 0});
                        want(seed, g, bx, by, 4, 4, {0, 20, 20, 1});
                    } else {
                        // Scene1 (14,23): the river runs on east.
                        ++caps_river;
                        want(seed, g, bx, by, 4, 0, {0, 35, 3, 3});
                        want(seed, g, bx, by, 4, 1, {0, 70, 70, 0});
                        want(seed, g, bx, by, 4, 2, {0, 84, 84, 16});
                        want(seed, g, bx, by, 4, 3, {0, 83, 83, 0});
                        want(seed, g, bx, by, 4, 4, {0, 19, 19, 3});
                    }
                }
            }
    }
    std::printf("  up-bends: %d plain, %d beside an avenue; caps: %d river "
                "east, %d bridge east; %d cell(s) off retail\n", bends_plain,
                bends_avenue, caps_river, caps_bridge, bad);
    EXPECT(bends_plain > 0);
    EXPECT(bends_avenue > 0);
    EXPECT(caps_river > 0);
    EXPECT(caps_bridge > 0);
    EXPECT_EQ(bad, 0);
}

// The bridge's bank ramps (0x545A40 case 35 over a river, 00545A40.txt:978-
// 988: 0x57/0x55/0x59 on the west neighbour's column 4, 0x58/0x56/0x5A on
// the east neighbour's column 0) go through 0x711AE0 like every other write,
// whose default arm clears the attr byte - so the middle ramp does not keep
// the water attr 16 of the cell it lands on. Stock: Scene1 (16,23) west of
// a bridge, (36,21) east of one. With the cap's table corrected its middle
// ramp lands on water too, which is how this showed.
GOC_TEST(u2_citygen_bridge_ramps_clear_the_water_attr) {
    if (!u2_fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int banks = 0, bad = 0;
    for (std::uint32_t seed = kSeedLo; seed <= kSeedHi; ++seed) {
        auto r = u2_gen(seed);
        if (!r) return;
        const goc::core::CityGrid& g = r->grid;
        auto want = [&](int bx, int by, int sx, int sy, Ground w) {
            const Ground got = ground(g, bx, by, sx, sy);
            if (got == w) return;
            if (bad < 8)
                std::printf("  seed %u block (%d,%d) cell (%d,%d): tpl %d shape "
                            "%d attr %d, retail tpl %d shape %d attr %d\n",
                            seed, bx, by, sx, sy, got.tpl, got.shape, got.attr,
                            w.tpl, w.shape, w.attr);
            ++bad;
        };
        for (int by = 0; by < 32; ++by)
            for (int bx = 1; bx < 39; ++bx) {
                if (zone_of(g, bx, by) != 37) continue;
                const int west = zone_of(g, bx - 1, by);
                const int east = zone_of(g, bx + 1, by);
                if (west >= 19 && west <= 24) {
                    ++banks;
                    want(bx - 1, by, 4, 1, {0, 87, 87, 0});
                    want(bx - 1, by, 4, 2, {0, 85, 85, 0});
                    want(bx - 1, by, 4, 3, {0, 89, 89, 0});
                }
                if (east >= 19 && east <= 24) {
                    ++banks;
                    want(bx + 1, by, 0, 1, {0, 88, 88, 0});
                    want(bx + 1, by, 0, 2, {0, 86, 86, 0});
                    want(bx + 1, by, 0, 3, {0, 90, 90, 0});
                }
            }
    }
    std::printf("  %d bridge banks checked, %d ramp cell(s) off retail\n",
                banks, bad);
    EXPECT(banks > 20);
    EXPECT_EQ(bad, 0);
}

// A generated up-bend / cap in a plain neighbourhood is the stock block cell
// for cell (the scenes were baked by the same generator): Scene1 (22,24) and
// (14,23), template + lane code + attr of all 25 cells.
GOC_TEST(u2_citygen_up_bend_blocks_match_stock_scene1) {
    if (!u2_fixture().ok) { std::printf("  [skip] no install\n"); return; }
    auto stock = u2_scene1();
    if (!stock) { std::printf("  [skip] no stock Scene1\n"); return; }
    EXPECT_EQ(zone_of(*stock, 22, 24), 22);
    EXPECT_EQ(zone_of(*stock, 14, 23), 24);
    int bends = 0, caps = 0, bad = 0;
    auto same_block = [&](std::uint32_t seed, const goc::core::CityGrid& g,
                          int bx, int by, int sbx, int sby) {
        for (int sy = 0; sy < 5; ++sy)
            for (int sx = 0; sx < 5; ++sx) {
                const Ground got = ground(g, bx, by, sx, sy);
                const Ground st = ground(*stock, sbx, sby, sx, sy);
                if (got == st) continue;
                if (bad < 12)
                    std::printf("  seed %u block (%d,%d) cell (%d,%d): tpl %d "
                                "shape %d attr %d, Scene1 (%d,%d) tpl %d shape "
                                "%d attr %d\n", seed, bx, by, sx, sy, got.tpl,
                                got.shape, got.attr, sbx, sby, st.tpl, st.shape,
                                st.attr);
                ++bad;
            }
    };
    for (std::uint32_t seed = kSeedLo; seed <= kSeedHi; ++seed) {
        auto r = u2_gen(seed);
        if (!r) return;
        const goc::core::CityGrid& g = r->grid;
        for (int by = 1; by < 31; ++by)
            for (int bx = 1; bx < 39; ++bx) {
                const int z = zone_of(g, bx, by);
                const int n = zone_of(g, bx, by - 1), s = zone_of(g, bx, by + 1);
                const int w = zone_of(g, bx - 1, by), e = zone_of(g, bx + 1, by);
                if (z == 22 && w == 20 && !is_v_avenue(e) && !is_h_avenue(s)) {
                    ++bends;
                    same_block(seed, g, bx, by, 22, 24);
                }
                if (z == 24 && e == 20 && !is_v_avenue(w) && !is_h_avenue(n)) {
                    ++caps;
                    same_block(seed, g, bx, by, 14, 23);
                }
            }
    }
    std::printf("  %d up-bends and %d caps compared with Scene1, %d cell(s) "
                "differ\n", bends, caps, bad);
    EXPECT(bends > 0);
    EXPECT(caps > 0);
    EXPECT_EQ(bad, 0);
}
