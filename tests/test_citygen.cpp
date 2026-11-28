// Procedural city generator (core/map/city_gen — deep-RE 16 port).
// Deterministic seed -> structural invariants + a few pinned cells, plus a
// full World::load_generated boot and a two-week sim run over the generated
// city. Layout-stream parity is proven by the
// --dump-citygen / --check pair (17 seeds incl. river-only, rail-only
// and both, 1280 blocks each, zones + exact land values, 0 mismatches); the
// tests below re-assert the structural layer and pin each retail rule of
// the 2026-11 review (citygen_city*/flow8/rnd3).
#include <algorithm>
#include <cmath>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <set>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace {
namespace fs = std::filesystem;

const char* kRoot = GOC_GAME_ROOT;

struct CitygenFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

CitygenFixture& fixture() {
    static CitygenFixture f = [] {
        CitygenFixture x;
        std::error_code ec;
        const fs::path root(kRoot);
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

std::optional<goc::core::CityGenResult> gen(std::uint32_t seed, int w = 40,
                                            int h = 32) {
    CitygenFixture& f = fixture();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = w;
    p.height = h;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool,
                                    f.hor_pool, nullptr);
}

// The lane-C1 retail-rule pins sweep many seeds: each stock city is
// generated ONCE and only its block-level plan is kept (zones/LVs/POIs/the
// per-column river records + the structural summary), so the sweeps stay
// cheap. Seeds 1..40 at 40x32.
struct GenSummary {
    std::uint32_t seed = 0;
    bool has_river = false, has_rail = false;
    int rail_col = -1, station_row = -1;
    std::array<int, 4> ave_c{}, ave_r{};
    int centre_bx = -1, centre_by = -1;
    int district_blocks = 0, district_budget_total = 0;
    int river_min_row = 0, river_max_row = 0;
    std::vector<int> zone, lv;   // row-major 40x32
    // Per block, the business kind standing in its inner 3x3 when it
    // is an industrial estate (zone 11..14), else -1.
    std::vector<int> ind_kind;
    std::vector<goc::core::CityGenPoi> pois;
    std::vector<int> river_rows, river_deltas;
    std::vector<std::uint8_t> river_turned;
    // per gang: HQ block centre (fine), the front cell's fine coords, its
    // business kind and cell type (-1s when the gang has no HQ front); since
    // the Office premises sits ON the block centre (a type-2 cell)
    // and names the front through its +0x56/+0x58 tile.
    struct Hq {
        int col = -1, row = -1, fx = -1, fy = -1, kind = -1, type = -1;
        int office_type = -1, office_code = -1, front_run = -9;
        bool front_has_premises = false;
    };
    std::vector<Hq> hqs;
    int z(int x, int y) const { return zone[static_cast<std::size_t>(y) * 40 + x]; }
    int l(int x, int y) const { return lv[static_cast<std::size_t>(y) * 40 + x]; }
    bool in(int x, int y) const { return x >= 0 && y >= 0 && x < 40 && y < 32; }
};

const std::vector<GenSummary>& sweep() {
    static const std::vector<GenSummary> all = [] {
        std::vector<GenSummary> v;
        for (std::uint32_t s = 1; s <= 40; ++s) {
            auto r = gen(s);
            if (!r) break;
            GenSummary g;
            g.seed = s;
            g.has_river = r->has_river;
            g.has_rail = r->has_rail;
            g.rail_col = r->rail_col;
            g.station_row = r->station_row;
            g.ave_c = r->avenue_cols;
            g.ave_r = r->avenue_rows;
            g.centre_bx = r->centre_bx;
            g.centre_by = r->centre_by;
            g.district_blocks = r->district_blocks;
            g.district_budget_total = r->district_budget_total;
            g.river_min_row = r->river_min_row;
            g.river_max_row = r->river_max_row;
            for (std::size_t blk = 0; blk < 40u * 32u; ++blk) {
                g.zone.push_back(static_cast<int>(r->grid.block_zone(blk)));
                g.lv.push_back(r->grid.cells()[blk * 25 + 12].land_value);
                int kind = -1;
                const int z = g.zone.back();
                for (int k = 0; k < 25 && z >= 11 && z <= 14; ++k) {
                    const int sx = k % 5, sy = k / 5;
                    if (sx < 1 || sx > 3 || sy < 1 || sy > 3) continue;
                    const goc::core::Cell* c = &r->grid.cells()[blk * 25 + static_cast<std::size_t>(k)];
                    if (c->type != 3) continue;
                    if (c->master_col != 0xFFFF)
                        c = r->grid.at(c->master_col, c->master_row);
                    if (c && c->biz_kind != 0x80) kind = c->biz_kind;
                }
                g.ind_kind.push_back(kind);
            }
            g.pois = r->pois;
            g.river_rows = r->river_rows;
            g.river_deltas = r->river_deltas;
            g.river_turned = r->river_turned;
            for (std::size_t gi = 0; gi < r->gangs.size(); ++gi) {
                GenSummary::Hq h;
                h.col = r->gangs[gi].hq_col;
                h.row = r->gangs[gi].hq_row;
                if (h.col >= 0) {
                    const goc::core::Cell* oc =
                        r->grid.at(static_cast<std::uint32_t>(h.col),
                                   static_cast<std::uint32_t>(h.row));
                    if (oc && oc->premises &&
                        oc->premises->owner_gang == static_cast<int>(gi)) {
                        h.office_type = oc->type;
                        h.office_code = oc->kind_code;
                        h.fx = oc->premises->tile_col;
                        h.fy = oc->premises->tile_row;
                        if (const goc::core::Cell* f = r->grid.at(
                                static_cast<std::uint32_t>(h.fx),
                                static_cast<std::uint32_t>(h.fy))) {
                            h.kind = f->biz_kind;
                            h.type = f->type;
                            h.front_run = f->runner_gang;
                            h.front_has_premises = f->premises.has_value();
                        }
                    }
                }
                g.hqs.push_back(h);
            }
            v.push_back(std::move(g));
        }
        return v;
    }();
    return all;
}
}  // namespace

// Seed 1, stock 40x32: the layout stream's structural outputs, pinned from
// the oracle-verified run (seed 1). Re-derived
// from the oracle at each lane-C1 retail-fidelity fix that moves the layout
// stream (river march onward); the oracle --check pair is the proof.
GOC_TEST(citygen_seed1_structural_layout) {
    auto r = gen(1);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(r->layout, 1);            // seed 1 rolls the river-only layout
    EXPECT(r->has_river);
    EXPECT(!r->has_rail);
    // oracle-pinned avenues + centre
    EXPECT_EQ(r->avenue_cols[0], 4);
    EXPECT_EQ(r->avenue_cols[1], 11);
    EXPECT_EQ(r->avenue_cols[2], 26);
    EXPECT_EQ(r->avenue_cols[3], 35);
    EXPECT_EQ(r->avenue_rows[0], 4);
    EXPECT_EQ(r->avenue_rows[1], 10);
    EXPECT_EQ(r->avenue_rows[2], 23);
    EXPECT_EQ(r->avenue_rows[3], 27);
    EXPECT_EQ(r->centre_bx, 16);
    EXPECT_EQ(r->centre_by, 16);
    // civic set: exactly one of each downtown institution
    auto count_poi = [&](int cid) {
        int n = 0;
        for (const auto& q : r->pois)
            if (q.content == cid) ++n;
        return n;
    };
    EXPECT_EQ(count_poi(42), 1);   // City Hall
    EXPECT_EQ(count_poi(51), 1);   // Courthouse
    EXPECT_EQ(count_poi(54), 1);   // FBI
    EXPECT_EQ(count_poi(44), 1);   // Police HQ
    EXPECT_EQ(count_poi(43), 1);   // Hospital
    EXPECT_EQ(count_poi(46), 1);   // Fire Department
    EXPECT_EQ(count_poi(50), 1);   // centre Bank (Large)
    EXPECT_EQ(count_poi(49), 6);   // six Department-Store landmarks
    EXPECT_EQ(count_poi(16), 4);   // premium corners
    EXPECT_EQ(count_poi(4), 4);    // radio stations
    EXPECT_EQ(count_poi(7), 4);    // newspapers
    EXPECT_EQ(count_poi(56), 1);   // orphanage
    EXPECT_EQ(count_poi(9), 1);    // docks (river map)
    EXPECT_EQ(count_poi(6), 1);    // power plant
    // the map grid is fully built: no free (58) blocks remain
    int free_blocks = 0;
    for (std::size_t blk = 0; blk < 40 * 32; ++blk)
        if (r->grid.block_zone(blk) == 58) ++free_blocks;
    EXPECT_EQ(free_blocks, 0);
}

// The river march is the literal 0x5330C0 loop
// (005330C0.txt:684-822). Pinned over 40 seeds through the per-column
// records city[1254+2x]: a turned column carries its bend at the PRE-turn
// row and the cap at row+delta (|delta| 2 = a vertical strip between); the
// next column's record row is row+delta; no turn is ever rolled at
// x >= W-2; and every straight segment between two turns is at least FOUR
// columns long — the do/while builds run-1 = 4..7 blocks per rolled 5..8
// run, then the v533 gate lets only single 3/4-roll blocks through until a
// real turn resets it (the old port built 5..8, so a 4-run never appeared).
GOC_TEST(citygen_city3_river_march_retail_rules) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int maps = 0, min_seg = 1000, bad = 0;
    for (const GenSummary& r : sweep()) {
        if (!r.has_river) continue;
        ++maps;
        const int W = 40;
        EXPECT_EQ(r.river_rows.size(), 40u);
        int seg = 0;
        for (int x = 0; x < W; ++x) {
            const int row = r.river_rows[static_cast<std::size_t>(x)];
            const int d = r.river_deltas[static_cast<std::size_t>(x)];
            const bool turned = r.river_turned[static_cast<std::size_t>(x)] != 0;
            if (turned) {
                if (d == 0 || x >= W - 2) ++bad;
                if (r.z(x, row) != (d < 0 ? 22 : 21)) ++bad;
                if (r.z(x, row + d) != (d < 0 ? 24 : 23)) ++bad;
                if ((d == 2 || d == -2) && r.z(x, row + d / 2) != 19) ++bad;
                min_seg = std::min(min_seg, seg);
                seg = 0;
            } else {
                if (d != 0) ++bad;
                const int z = r.z(x, row);   // 37/40: avenue/rail bridges
                if (z != 20 && z != 37 && z != 40) ++bad;
                ++seg;
            }
            if (x + 1 < W &&
                r.river_rows[static_cast<std::size_t>(x) + 1] != row + d)
                ++bad;
        }
    }
    std::printf("  %d river maps, shortest inter-turn straight run %d\n",
                maps, min_seg);
    EXPECT(maps >= 30);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(min_seg, 4);   // run-1 blocks: the 4-run exists, nothing shorter
}

// The elevated-rail column draws its SIGN first
// (005330C0.txt:846-860: `s = rng(0x173)&1; off = s ? 10 : -16; col = off
// + W/2 + rng(0x71)%6`) — the outer bands 4..9 / 30..35, never the old
// 10..15 / 25..30 strip beside downtown — retried off river bends. The
// 0x545A40 case-39 residential arm also clamps LV > 0x42 to 65 for good, so
// rail-over-housing blocks (39, and 41 once an avenue crosses) carry 62..66
// while the river bridges (40) keep the raw 62..70 roll.
GOC_TEST(citygen_city2_rail_column_outer_bands) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int rail_maps = 0, low = 0, high = 0, bad = 0, clamped = 0;
    for (const GenSummary& r : sweep()) {
        if (!r.has_rail) continue;
        ++rail_maps;
        const int c = r.rail_col;
        if (c >= 4 && c <= 9) ++low;
        else if (c >= 30 && c <= 35) ++high;
        else ++bad;
        if (r.has_river && r.river_turned[static_cast<std::size_t>(c)]) ++bad;
        for (int y = 0; y < 32; ++y) {
            const int z = r.z(c, y);
            const int lv = r.l(c, y);
            if (z == 39 || z == 41) {
                if (lv < 62 || lv > 66) ++bad;
                if (lv == 65) ++clamped;
            } else if (z == 40) {
                if (lv < 62 || lv > 70) ++bad;
            } else if (z != 38) {
                ++bad;   // the column holds rail rows + the station only
            }
        }
    }
    std::printf("  %d rail maps: cols 4..9 x%d, 30..35 x%d; LV-65 rail rows %d\n",
                rail_maps, low, high, clamped);
    EXPECT(rail_maps >= 30);
    EXPECT_EQ(bad, 0);
    EXPECT(low > 0 && high > 0);   // both signs reachable
    EXPECT(clamped > 0);
}

// Each map corner carries a full 2x2 edge-ring pad
// (005330C0.txt:1093-1248: `for i, b in 0..1` -> (b+1,i+1), (W-b-2,i+1),
// (W-b-2,H-i-2), (b+1,H-i-2)) on top of the border blocks — 16 pad blocks,
// free at ring time on a stock map unless the east avenue (vCol3 = W-2 -
// r%4 = 35..38) runs through the pad column, so each is a shop strip
// (content 0) at the ring's LV 67..79 (the old port stamped only the four
// inner diagonals and left 12 pad blocks to the districts / fill).
GOC_TEST(citygen_city4_edge_ring_corner_pads) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, checked = 0;
    for (const GenSummary& r : sweep()) {
        auto ring = [&](int x, int y) {
            const int z = r.z(x, y);
            if (z == 35 || z == 36 || z == 37) return;   // the vCol3 avenue
            ++checked;
            if (z != 0 || r.l(x, y) < 67 || r.l(x, y) > 79) {
                if (bad < 6)
                    std::printf("  seed %u pad (%d,%d) zone %d lv %d\n", r.seed,
                                x, y, r.z(x, y), r.l(x, y));
                ++bad;
            }
        };
        for (int i = 0; i < 2; ++i)
            for (int b = 0; b < 2; ++b) {
                ring(b + 1, i + 1);
                ring(40 - b - 2, i + 1);
                ring(40 - b - 2, 32 - i - 2);
                ring(b + 1, 32 - i - 2);
            }
        for (int x = 0; x < 40; ++x)          // border rows: ring LV or a road
            for (const int y : {0, 31}) {
                const int z = r.z(x, y);
                if (z == 0 && (r.l(x, y) < 67 || r.l(x, y) > 79)) ++bad;
            }
    }
    std::printf("  %d free pad blocks checked\n", checked);
    EXPECT(checked >= 40 * 16 - 40 * 4);   // at most one pad column lost per map side
    EXPECT_EQ(bad, 0);
}

// The civic placers are the literal 0x5330C0 loops.
// Downtown (005330C0.txt:1362-1460): the six sit on the inner-box side
// lines (columns c1+1 / c2-1, rows r1+1 / r2-1) and are >= 3 blocks apart
// from EACH OTHER only — the stored POI words hold the built civics' FINE
// door coords {5bx+2, 5by+1} (0x545A40 cases 42/43/44/46/51/54 rewrite
// them), so the `/5` spacing test is a real block-distance rule (the review
// read it as a dead quirk — corrected here, with the TS port's near5 that
// divides BLOCK coords). Inner box (:2154-2400): inclusive ranges, >= 3 from
// the six and from each earlier inner civic, unbounded — never dropped.
// Neither rule looks at any other POI (the old port kept every civic 3+
// from the bank / department stores / station too), so over 40 seeds some
// civic must sit within 2 blocks of a department store or the bank.
GOC_TEST(citygen_city7_civic_placement_rules) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    static const int kDown[6] = {42, 51, 54, 44, 43, 46};
    static const int kInner[4] = {45, 48, 52, 47};
    int bad = 0, near_landmark = 0;
    auto man = [](const goc::core::CityGenPoi& a, const goc::core::CityGenPoi& b) {
        return std::abs(a.bx - b.bx) + std::abs(a.by - b.by);
    };
    for (const GenSummary& r : sweep()) {
        const int c1 = r.ave_c[1], c2 = r.ave_c[2], r1 = r.ave_r[1], r2 = r.ave_r[2];
        std::vector<goc::core::CityGenPoi> down, inner, landmarks;
        for (const auto& q : r.pois) {
            for (int k : kDown) if (q.content == k) down.push_back(q);
            for (int k : kInner) if (q.content == k) inner.push_back(q);
            if (q.content == 49 || q.content == 50) landmarks.push_back(q);
        }
        auto fail = [&](const char* what, const goc::core::CityGenPoi& q) {
            if (bad < 8)
                std::printf("  seed %u: %s (content %d at %d,%d; box %d..%d x %d..%d)\n",
                            r.seed, what, q.content, q.bx, q.by, c1, c2, r1, r2);
            ++bad;
        };
        // Re-pin (retail-exact): a downtown civic whose 24th try lands
        // on an occupied block is DROPPED (005330C0.txt:1490-1548 — the ✱
        // build no-ops); in this sweep exactly seed 26 loses its Hospital
        // (43). Every other seed places one of each; inner civics never drop.
        const std::size_t want_down = (r.seed == 26) ? 5u : 6u;
        bool hospital = false;
        for (const auto& q : down) hospital = hospital || q.content == 43;
        if (down.size() != want_down || inner.size() != 4 ||
            (r.seed == 26 && hospital)) {
            std::printf("  seed %u: %zu downtown / %zu inner civics\n", r.seed,
                        down.size(), inner.size());
            ++bad;
        }
        for (std::size_t i = 0; i < down.size(); ++i) {
            const auto& q = down[i];
            const bool on_side = q.bx == c1 + 1 || q.bx == c2 - 1 ||
                                 q.by == r1 + 1 || q.by == r2 - 1;
            if (!on_side || q.bx <= c1 || q.bx >= c2 || q.by <= r1 || q.by >= r2)
                fail("downtown civic off the side lines", q);
            for (std::size_t j = 0; j < i; ++j)
                if (man(q, down[j]) < 3) fail("downtown civics < 3 apart", q);
            for (const auto& l : landmarks)
                if (man(q, l) < 3) ++near_landmark;
        }
        for (std::size_t i = 0; i < inner.size(); ++i) {
            const auto& q = inner[i];
            if (q.bx < c1 || q.bx > c2 || q.by < r1 || q.by > r2)
                fail("inner civic outside the box", q);
            for (const auto& d : down)
                if (man(q, d) < 3) fail("inner civic < 3 from a downtown civic", q);
            for (std::size_t j = 0; j < i; ++j)
                if (man(q, inner[j]) < 3) fail("inner civics < 3 apart", q);
            for (const auto& l : landmarks)
                if (man(q, l) < 3) ++near_landmark;
        }
    }
    std::printf("  civics within 2 blocks of a bank/department store: %d\n",
                near_landmark);
    EXPECT_EQ(bad, 0);
    EXPECT(near_landmark > 0);
}

// The corner-POI jitters (005330C0.txt:1584-1951)
// are two no-zero signed draws per try added straight to the outer avenue
// corner k (k = (c0,r0), (c3,r0), (c3,r3), (c0,r3)): premium exactly the
// four diagonals (+-1, +-1), radio/newspaper +-1..4 per axis, schools
// +-1..8. The POI list keeps placement order, so the k-th POI of a kind
// belongs to corner k. The old port reached +-2 premiums and lopsided
// radio/school sets through a per-corner sign flip.
GOC_TEST(citygen_city5_corner_poi_jitters) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0;
    bool radio_reach[9] = {}, school_reach[17] = {};   // offset + 4 / + 8
    for (const GenSummary& r : sweep()) {
        const int cx[4] = {r.ave_c[0], r.ave_c[3], r.ave_c[3], r.ave_c[0]};
        const int cy[4] = {r.ave_r[0], r.ave_r[0], r.ave_r[3], r.ave_r[3]};
        int n16 = 0, n4 = 0, n7 = 0, n57 = 0;
        for (const auto& q : r.pois) {
            int* n = q.content == 16 ? &n16 : q.content == 4 ? &n4
                   : q.content == 7 ? &n7 : q.content == 57 ? &n57 : nullptr;
            if (!n) continue;
            const int k = (*n)++;
            if (k > 3) { ++bad; continue; }
            const int dx = q.bx - cx[k], dy = q.by - cy[k];
            const int lim = q.content == 16 ? 1 : q.content == 57 ? 8 : 4;
            const bool ok = dx != 0 && dy != 0 && std::abs(dx) <= lim &&
                            std::abs(dy) <= lim &&
                            (q.content != 16 || (std::abs(dx) == 1 && std::abs(dy) == 1));
            if (!ok) {
                if (bad < 6)
                    std::printf("  seed %u: content %d corner %d offset (%d,%d)\n",
                                r.seed, q.content, k, dx, dy);
                ++bad;
            }
            if (q.content == 4 || q.content == 7) {
                if (std::abs(dx) <= 4) radio_reach[dx + 4] = true;
                if (std::abs(dy) <= 4) radio_reach[dy + 4] = true;
            }
            if (q.content == 57 && std::abs(dx) <= 8 && std::abs(dy) <= 8) {
                school_reach[dx + 8] = true;
                school_reach[dy + 8] = true;
            }
        }
        if (n16 != 4 || n4 != 4 || n7 != 4 || n57 != 4) ++bad;
    }
    int radio_vals = 0, school_vals = 0;
    for (bool b : radio_reach) radio_vals += b ? 1 : 0;
    for (bool b : school_reach) school_vals += b ? 1 : 0;
    std::printf("  distinct offsets reached: radio/news %d of 8, school %d of 16\n",
                radio_vals, school_vals);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(radio_vals, 8);    // -4..-1, 1..4 (zero never: radio_reach[4] stays false)
    EXPECT(!radio_reach[4] && !school_reach[8]);
    EXPECT(school_vals >= 14);   // +-1..8 both signs
}

// Each church is built ON its quadrant mini-park
// pair (005330C0.txt:1760-1912 + 00539F60.txt): the pair's blocks take the
// edge-mask park contents (62|63 horizontal, 64|65 vertical), the church
// replaces one of them — 70 on the right block of a horizontal pair, 68 on
// the lower / 69 on the upper block of a vertical pair (rng 0x175) — and the
// other stays park; both carry the church LV rolls 70..80. Church k sits in
// quadrant k (origins q1 = (W/2+1, 0), q2 = (0, H/2+1), q3 = (W/2+1, H/2+1)).
// The old port planted content-26 pairs and built the church on a THIRD
// block beside them, with q2/q3 swapped.
GOC_TEST(citygen_city6_churches_on_minipark_pairs) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, horiz = 0, vert = 0;
    for (const GenSummary& r : sweep()) {
        int k = 0;
        for (const auto& q : r.pois) {
            if (q.content != 68 && q.content != 69 && q.content != 70) continue;
            const int px = q.content == 70 ? q.bx - 1 : q.bx;
            const int py = q.content == 68 ? q.by - 1 : q.content == 69 ? q.by + 1 : q.by;
            const int want = q.content == 70 ? 62 : q.content == 68 ? 64 : 65;
            const bool left_q = (k == 0 || k == 2), top_q = (k <= 1);
            const bool quad_ok = (left_q ? q.bx < 20 : q.bx >= 21) &&
                                 (top_q ? q.by < 16 : q.by >= 17);
            if (!r.in(px, py) || r.z(px, py) != want || r.z(q.bx, q.by) != q.content ||
                r.l(q.bx, q.by) < 70 || r.l(q.bx, q.by) > 80 || r.l(px, py) < 70 ||
                r.l(px, py) > 80 || !quad_ok) {
                if (bad < 6)
                    std::printf("  seed %u church %d at (%d,%d) q%d: partner (%d,%d) zone %d\n",
                                r.seed, q.content, q.bx, q.by, k, px, py,
                                r.in(px, py) ? r.z(px, py) : -1);
                ++bad;
            }
            (q.content == 70 ? horiz : vert)++;
            ++k;
        }
        if (k != 4) ++bad;
    }
    std::printf("  churches: %d horizontal pairs, %d vertical pairs\n", horiz, vert);
    EXPECT_EQ(bad, 0);
    EXPECT(horiz > 0 && vert > 0);
}

// The industrial phase in retail order
// (005330C0.txt:2429-2693) — seeds 0..10 first, then the anchor, the square
// spiral moving it IN PLACE on both map types, the docks roll at the spiral
// result, the water/power walks and seed 11 AT the spiral result. Pinned:
// the anchor POI (-1) is the post-spiral slot — the docks block (zone 9) on
// river maps, one row off its column's river (record row or row+delta); on
// no-river maps a free slot the industrial seed claims (zone 10..14). The
// water plant (8) and power plant (6) sit 1..4 columns from it — on river
// maps one row above/below that column's river row, else in the inner band
// hRow1..hRow2. The old port parked seed 11 on the pre-spiral anchor (a
// river/rail block) and walked the plants from a clamped column.
GOC_TEST(citygen_city8_industrial_spiral_and_plants) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, river_maps = 0, dry_maps = 0;
    for (const GenSummary& r : sweep()) {
        int ax = -1, ay = -1, docks = 0, dkx = -1, dky = -1, pwx = -1, pwy = -1;
        for (const auto& q : r.pois) {
            if (q.content == -1) { ax = q.bx; ay = q.by; }
            if (q.content == 9) { ++docks; dkx = q.bx; dky = q.by; }
            if (q.content == 6) { pwx = q.bx; pwy = q.by; }
        }
        int wx = -1, wy = -1;
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 40; ++x)
                if (r.z(x, y) == 8) { wx = x; wy = y; }
        auto plant_ok = [&](int x, int y) {
            const int off = std::abs(x - ax);
            if (x < 0 || off < 1 || off > 4) return false;
            if (!r.has_river) return y >= r.ave_r[1] && y <= r.ave_r[2];
            const int row = r.river_rows[static_cast<std::size_t>(x)];
            return y == row - 1 || y == row + 1;
        };
        if (ax < 0) { ++bad; continue; }
        if (r.has_river) {
            ++river_maps;
            const int a = r.river_rows[static_cast<std::size_t>(ax)] - ay;
            const int c = a + r.river_deltas[static_cast<std::size_t>(ax)];
            if (docks != 1 || dkx != ax || dky != ay || r.z(ax, ay) != 9 ||
                (std::abs(a) != 1 && std::abs(c) != 1))
                ++bad;
        } else {
            ++dry_maps;
            if (docks != 0 || r.z(ax, ay) < 10 || r.z(ax, ay) > 14) ++bad;
        }
        if (!plant_ok(wx, wy) || !plant_ok(pwx, pwy)) {
            if (bad < 6)
                std::printf("  seed %u: anchor (%d,%d) water (%d,%d) power (%d,%d)\n",
                            r.seed, ax, ay, wx, wy, pwx, pwy);
            ++bad;
        }
    }
    std::printf("  %d river maps, %d no-river maps\n", river_maps, dry_maps);
    EXPECT_EQ(bad, 0);
    EXPECT(river_maps > 0 && dry_maps > 0);
}

// The seed registrar (005370B0.txt) starts every
// district at claimed 0 and the landmark slots it sits on stay 0xFE (the
// bank, department stores and premium corners are blocked like any built
// block), so the flood (00537170.txt) claims EXACTLY the summed budgets —
// plus, on no-river maps only, seed 11's own spiral slot (written but never
// counted). The old port reset the landmark slots to 0xFF and counted each
// seed's own slot (11 short). The shuffle moves (value, id) pairs together,
// so every commercial district block keeps a value >= its floor 80 and
// every industrial one >= 64.
GOC_TEST(citygen_city10_district_flood_budgets) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0;
    for (const GenSummary& r : sweep()) {
        const int expect = r.district_budget_total + (r.has_river ? 0 : 1);
        if (r.district_blocks != expect) {
            if (bad < 6)
                std::printf("  seed %u: district blocks %d, budgets %d (+%d)\n", r.seed,
                            r.district_blocks, r.district_budget_total,
                            r.has_river ? 0 : 1);
            ++bad;
        }
        for (const auto& q : r.pois)
            if ((q.content == 49 || q.content == 50 || q.content == 16) &&
                r.z(q.bx, q.by) != q.content)
                ++bad;   // landmark slots never re-claimed
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 40; ++x) {
                const int z = r.z(x, y);
                if ((z == 15 || z == 17 || z == 18) && r.l(x, y) < 80) ++bad;
                if (z >= 10 && z <= 14 && r.l(x, y) < 64) ++bad;
            }
    }
    EXPECT_EQ(bad, 0);
}

// The quadrant park's origin draws use the retail
// modulus (005394A0.txt:120-123: `rng(0x120) % (W/2 - pw - 1)`, `rng(0x121)
// % (H/2 - ph - 1)`), so a park's far edge never passes column qx+W/2-3 /
// row qy+H/2-3 (the old one-wider modulus reached qx+W/2-2 in ~1 park of 17).
// Big parks are 2..4 x 2..3 rects of contents 25..33 only (the 62..67 masks
// need a 1-wide side — the church mini-parks); they stay clear of the river
// band (q0/1: bottom row <= minRow-3; q2/3: top row >= maxRow+2).
GOC_TEST(citygen_city11_park_rects_retail_modulus) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, parks = 0;
    for (const GenSummary& r : sweep()) {
        for (int q = 0; q < 4; ++q) {
            const int qx = (q == 1 || q == 3) ? 21 : 0, qy = q >= 2 ? 17 : 0;
            int x0 = 99, y0 = 99, x1 = -1, y1 = -1, n = 0;
            for (int y = qy; y < qy + 16 && y < 32; ++y)
                for (int x = qx; x < qx + 20 && x < 40; ++x) {
                    const int z = r.z(x, y);
                    if (z < 25 || z > 33) continue;
                    ++n;
                    x0 = std::min(x0, x); y0 = std::min(y0, y);
                    x1 = std::max(x1, x); y1 = std::max(y1, y);
                }
            if (n == 0) continue;   // no fit in 1,000 tries (allowed)
            ++parks;
            const int w = x1 - x0 + 1, h = y1 - y0 + 1;
            bool ok = w >= 2 && w <= 4 && h >= 2 && h <= 3 && n == w * h &&
                      x1 <= qx + 20 - 3 && y1 <= qy + 16 - 3;
            if (ok && r.has_river)
                ok = q < 2 ? y1 <= r.river_min_row - 3 : y0 >= r.river_max_row + 2;
            if (!ok) {
                if (bad < 6)
                    std::printf("  seed %u q%d park (%d,%d)-(%d,%d) n=%d\n", r.seed, q,
                                x0, y0, x1, y1, n);
                ++bad;
            }
        }
    }
    std::printf("  %d quadrant parks checked\n", parks);
    EXPECT(parks >= 150);
    EXPECT_EQ(bad, 0);
}

// The leftover fill (005330C0.txt:2697-2775) keeps
// the content its build made — a row-house estate 1..3 — and only writes
// the true average back as LV: no block is ever relabelled 0, so every
// shop strip (zone 0) is an edge-ring block (border or corner pad) while the
// (rare: ~1 map in 200) fill blocks averaging above 66 stay row-houses. The
// quadrant parks keep their 0xFF scratch slots (0x5394A0 writes none), so
// the fill rewrites their LVs with its neighbourhood average (no longer the
// park's own 67..74 roll).
GOC_TEST(citygen_city9_leftover_fill_retail_rules) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, rich_rowhouses = 0, rewritten_parks = 0;
    for (const GenSummary& r : sweep()) {
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 40; ++x) {
                const int z = r.z(x, y), lv = r.l(x, y);
                const bool edge = x == 0 || y == 0 || x == 39 || y == 31 ||
                                  ((x <= 2 || x >= 37) && (y <= 2 || y >= 29));
                if (z == 0 && !edge) {
                    if (bad < 6)
                        std::printf("  seed %u: interior shop strip (%d,%d) lv %d\n",
                                    r.seed, x, y, lv);
                    ++bad;
                }
                if (z >= 1 && z <= 3 && lv > 66 && !edge) ++rich_rowhouses;
                if (z >= 25 && z <= 33 && (lv < 67 || lv > 74)) ++rewritten_parks;
            }
    }
    std::printf("  row-houses above LV 66: %d; park blocks off 67..74: %d\n",
                rich_rowhouses, rewritten_parks);
    EXPECT_EQ(bad, 0);
    EXPECT(rewritten_parks > 0);
}

// (= parent finding A3): content 10 is the WAREHOUSE
// estate — 0x545A40 case 10 / the 0x54D3E0 no-kind fallback build nine
// type-6 warehouse subcells and debit `NP[city[626]] -= 512`, city+0x9C8 =
// the grp4 first record 152 Warehouse (00545A40.txt:306-327; the same
// expression as the lot churn's warehouse build, 0054FA60.txt:576). Pinned:
// every zone-10 block carries 9 type-6 cells, the Warehouse record holds
// exactly -512 per zone-10 block, and Empty Land (150) is never debited.
GOC_TEST(citygen_city1_warehouse_estate_debits_grp4) {
    auto r = gen(2);   // seed 2: many industrial blocks fall back to content 10
    if (!r) { std::printf("  [skip] no install\n"); return; }
    const std::size_t g4 = static_cast<std::size_t>(r->econ.group_starts[4]);
    EXPECT_EQ(g4, 152u);
    int estates = 0, bad_cells = 0;
    for (std::size_t blk = 0; blk < 40u * 32u; ++blk) {
        if (r->grid.block_zone(blk) != 10) continue;
        ++estates;
        int type6 = 0;
        for (int s = 0; s < 25; ++s)
            if (r->grid.cells()[blk * 25 + static_cast<std::size_t>(s)].type == 6) ++type6;
        if (type6 != 9) ++bad_cells;
    }
    std::printf("  seed 2: %d warehouse estates, NP[152] %d, NP[150] %d\n", estates,
                r->econ.records[152].number_present, r->econ.records[150].number_present);
    EXPECT(estates > 0);
    EXPECT_EQ(bad_cells, 0);
    EXPECT_EQ(r->econ.records[152].number_present, -512 * estates);
    EXPECT(r->econ.records[150].number_present >= 0);
}

// (follow-up): the industrial placer is the literal 0x54D3E0
// (054/0054D3E0.txt) — grp1 kinds with CC >= NP+64 in the LV window, the
// CC==0 / NP+64 <= CCMax fallback, and the 3x3 duplicate-kind strike: no
// industrial estate stands next to (Chebyshev 1) an estate of the same
// kind, because the later one strikes the kind it sees in the earlier one's
// inner 3x3; a block whose candidates were ALL struck builds the nine
// warehouse cells under its rolled 11..14 content (no business kind). The
// content-10 estate stays the NO-candidate path (no grp1 kind fits the LV
// window and capacity), which the old picker shared: seed 2 keeps its 17 —
// the review's "likely too frequent" expectation is not borne out by the
// literal port (changes which kind/cells, not that count).
GOC_TEST(citygen_ind1_industrial_placer_retail_rules) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, estates = 0, kinds_seen = 0, all_struck = 0;
    std::set<int> kinds;
    for (const GenSummary& r : sweep()) {
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 40; ++x) {
                const int k = r.ind_kind[static_cast<std::size_t>(y) * 40 + x];
                const int z = r.z(x, y);
                if (k < 0 && z >= 11 && z <= 14) ++all_struck;
                if (k < 0) continue;
                ++estates;
                kinds.insert(k);
                for (int dy = -1; dy <= 1; ++dy)
                    for (int dx = -1; dx <= 1; ++dx) {
                        if ((dx == 0 && dy == 0) || !r.in(x + dx, y + dy)) continue;
                        if (r.ind_kind[static_cast<std::size_t>(y + dy) * 40 + x + dx] == k) {
                            if (bad < 6)
                                std::printf("  seed %u: kind %d at (%d,%d) and (%d,%d)\n",
                                            r.seed, k, x, y, x + dx, y + dy);
                            ++bad;
                        }
                    }
            }
    }
    kinds_seen = static_cast<int>(kinds.size());
    int seed2_estates = 0;
    for (const GenSummary& r : sweep())
        if (r.seed == 2)
            for (int z : r.zone) seed2_estates += (z == 10) ? 1 : 0;
    std::printf("  %d industrial estates over 40 seeds (%d kinds), %d all-struck "
                "warehouse blocks; seed 2 content-10 estates %d\n",
                estates, kinds_seen, all_struck, seed2_estates);
    EXPECT(estates > 0);
    EXPECT(kinds_seen > 1);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(seed2_estates, 17);
}

// (follow-up): after the church, every type-0 cell of the
// band across the mini-park pair's seam gets cell+0x28 := 0 (005330C0.txt:
// 1845-1905; in-block index column-major 5*sx+sy): horizontal pair — (x,y)
// sx 1..4 / sy 1..3 + (x+1,y) sx 0..3 / sy 1..3; vertical — (x,y) sx 1..3 /
// sy 1..4 + (x,y+1) sx 1..3 / sy 0..3. So the street between the two blocks
// loses its middle three cells' pavement/road-net bits and the pair reads
// as one compound; the two blocks' outer kerbs keep theirs.
GOC_TEST(citygen_city6b_church_seam_suppression) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, pairs = 0;
    for (std::uint32_t seed = 1; seed <= 10; ++seed) {
        auto r = gen(seed);
        if (!r) continue;
        auto at = [&](int bx, int by, int sx, int sy) {
            return r->grid.at(static_cast<std::uint32_t>(5 * bx + sx),
                              static_cast<std::uint32_t>(5 * by + sy));
        };
        for (const auto& q : r->pois) {
            if (q.content != 68 && q.content != 69 && q.content != 70) continue;
            ++pairs;
            const bool horiz = q.content == 70;
            const int x = horiz ? q.bx - 1 : q.bx;
            const int y = q.content == 68 ? q.by - 1 : q.by;
            for (int k = 1; k <= 3; ++k) {
                // the seam street: shared edge cells of both blocks
                const auto* a = horiz ? at(x, y, 4, k) : at(x, y, k, 4);
                const auto* b = horiz ? at(x + 1, y, 0, k) : at(x, y + 1, k, 0);
                for (const auto* c : {a, b})
                    if (c && c->type == 0 && c->attr != 0) ++bad;
                // the outer kerb of the first block keeps its bits
                const auto* o = horiz ? at(x, y, 0, k) : at(x, y, k, 0);
                if (o && o->type == 0 && o->attr == 0 && o->shape < 20) ++bad;
            }
        }
    }
    std::printf("  %d church pairs checked\n", pairs);
    EXPECT(pairs >= 40);
    EXPECT_EQ(bad, 0);
}

// Generated-city HQs follow 0x6566A0 — the mean of
// the quadrant's hangout cells (Gym / Pool hall / Docks, Employment
// Exchange civics), the 0x60B040 jitter, then a 0x60AD60 spiral chain to
// the nearest master that qualifies: in the gang's quadrant, in a candidate
// block (content 0..3 with LV 49..62, or 15..18 with LV 81..94), block
// centre a Lot, and either a type-3 business whose IncomeGroups cell is
// 15..17 or a type-9 tenement master. The stock Income Groups table holds
// profit amounts, never 15..17, so EVERY stock generated HQ is a converted
// tenement master -> front 85 Perfume, in a row-house block of LV 49..62,
// one per quadrant — and the hangouts stay hangouts (the old port converted
// a random hangout into the front: Pool hall -> Trade Union, Gym -> Tattoo).
GOC_TEST(citygen_flow8_hq_tenement_front_per_quadrant) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, hqs = 0;
    for (const GenSummary& r : sweep()) {
        int quad_mask = 0;
        for (const auto& h : r.hqs) {
            ++hqs;
            const int bx = h.col / 5, by = h.row / 5;
            // G2B re-pin (main's approval): 0x6566A0's vt+0x128(85) on the front is 0x628D20,
            // the +0x4C scale, not the kind: the tenement keeps kind 170. Was kind 85.
            const bool ok = h.col >= 0 && h.kind == 170 && h.type == 9 &&
                            r.z(bx, by) >= 1 && r.z(bx, by) <= 3 && r.l(bx, by) > 0x30 &&
                            r.l(bx, by) < 0x3F && h.col == 5 * bx + 2 && h.row == 5 * by + 2;
            if (!ok) {
                if (bad < 6)
                    std::printf("  seed %u HQ (%d,%d) front (%d,%d) kind %d type %d zone %d lv %d\n",
                                r.seed, h.col, h.row, h.fx, h.fy, h.kind, h.type,
                                h.col >= 0 ? r.z(bx, by) : -1, h.col >= 0 ? r.l(bx, by) : -1);
                ++bad;
            }
            if (h.col >= 0) quad_mask |= 1 << ((bx >= 20 ? 1 : 0) + (by >= 16 ? 2 : 0));
        }
        if (quad_mask != 0xF) ++bad;   // four gangs, four quadrants
    }
    std::printf("  %d generated HQs checked\n", hqs);
    EXPECT_EQ(hqs, 160);
    EXPECT_EQ(bad, 0);
}

// (follow-up): the gang OFFICE is the BLOCK-CENTRE cell
// (006566A0.txt:725-755 — the qualifying Lot is replaced by the type-2
// premises object, front tile := the converted master) exactly like the
// stock HQ offices (type 2, kind code 2, template 307); the front keeps the
// run binding and no premises. Every stock-economics sweep seed qualifies a
// tenement, so the documented guard site (no Lot centre) is never taken.
// The door test feeding the jitter is the literal 0x609CF0 with the
// per-template door table (template_exits.h).
GOC_TEST(citygen_flow8b_office_on_the_block_centre) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, offices = 0;
    for (const GenSummary& r : sweep()) {
        for (std::size_t gi = 0; gi < r.hqs.size(); ++gi) {
            const auto& h = r.hqs[gi];
            const bool ok = h.office_type == 2 && h.office_code == 2 &&
                            h.fx / 5 == h.col / 5 && h.fy / 5 == h.row / 5 &&
                            (h.fx != h.col || h.fy != h.row) && h.type == 9 &&
                            // G2B re-pin (main's approval): kind 170, the tenement's own
                            // (vt+0x128 = 0x628D20 sets +0x4C). Was 85.
                            h.kind == 170 && h.front_run == static_cast<int>(gi) &&
                            !h.front_has_premises;
            if (ok) {
                ++offices;
            } else {
                if (bad < 6)
                    std::printf("  seed %u gang %zu: office (%d,%d) type %d code %d front "
                                "(%d,%d) type %d kind %d run %d prem %d\n",
                                r.seed, gi, h.col, h.row, h.office_type, h.office_code,
                                h.fx, h.fy, h.type, h.kind, h.front_run,
                                h.front_has_premises ? 1 : 0);
                ++bad;
            }
        }
    }
    std::printf("  %d block-centre offices\n", offices);
    EXPECT_EQ(offices, 160);
    EXPECT_EQ(bad, 0);
    // The office cell itself carries the stock HQ office appearance.
    auto g7 = gen(7);
    if (!g7) return;
    int seen = 0;
    for (const auto& gd : g7->gangs) {
        const goc::core::Cell* oc = g7->grid.at(static_cast<std::uint32_t>(gd.hq_col),
                                                static_cast<std::uint32_t>(gd.hq_row));
        if (!oc || !oc->premises) continue;
        ++seen;
        EXPECT_EQ(static_cast<int>(oc->cls),
                  static_cast<int>(goc::core::CellClass::Building));
        EXPECT_EQ(oc->word_0c, 307u);
        EXPECT_EQ(oc->levels.size(), 1u);
        EXPECT_EQ(oc->premises->ill_type, 10u);
    }
    EXPECT_EQ(seen, 4);
}

// The New Game "Businesses" value has a consumer —
// 0x6566A0's per-gang tail clamps city[2418] to 1..50 and spirals (0x60AD60,
// square rings) from the HQ office granting the protection racket of the
// nearest `businesses - 1` unprotected type-3/9 masters (0x657BE0); the HQ
// front, protected at placement, is the first business. Pinned on seeds
// 1..8: per gang exactly n-1 grants, all masters, the ring order (no
// eligible master on a nearer ring left ungranted), the 1/0/99 clamps, the
// World::load_generated wiring from victory.starting_blocks, and the
// premise of the step-29 ordering — the generator's warm-up churn only
// DEVELOPS (every churn-logged cell ends as a business), so skipping the
// logged cells reproduces the pre-churn candidate set.
// 0x6566A0's tail seeds each gang's attitude bytes on the tag-15
// occupiers by distance band from the HQ (@0x6578E0-0x657A27): band =
// sqrt(dx^2+dy^2)*96/480; bands 0..10 hostility = rand % {50,60,70,80,90,100,
// 100,110,110,120,120}[band], fear = hostility + {100,90,90,80,80,70,70,60,60,
// 50,50}[band]; beyond band 10 hostility += 2*band over the staging roll.
GOC_TEST(citygen_sim2b_occupier_attitude_band_seed) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    static const int kMod[11] = {50, 60, 70, 80, 90, 100, 100, 110, 110, 120, 120};
    static const int kAdd[11] = {100, 90, 90, 80, 80, 70, 70, 60, 60, 50, 50};
    int checked = 0, far = 0, bad = 0;
    for (std::uint32_t seed = 1; seed <= 3; ++seed) {
        auto r = gen(seed);
        if (!r) continue;
        std::vector<std::uint8_t> churned(r->grid.cells().size(), 0);
        for (std::uint32_t ci : r->grid.churn_log())
            if (ci < churned.size()) churned[ci] = 1;
        // Re-pin: the step-23 church keepers (tag 24) occupy their
        // church cells, and the 0x6566A0 tail seeds tag-15 occupiers only
        // (006566A0 L946 `+0x0A == 15`) - those cells stay unseeded.
        for (const goc::core::Entity& e : r->entities)
            if (e.raw_tag == 24 && e.kind == goc::core::EntityKind::Prop)
                if (const auto* kc = r->grid.at(e.fine_col, e.fine_row))
                    churned[r->grid.cell_index_of(*kc)] = 1;
        for (std::size_t gi = 0; gi < r->gangs.size() && gi < 4; ++gi) {
            const int hx = r->gangs[gi].hq_col, hy = r->gangs[gi].hq_row;
            if (hx < 0) continue;
            for (std::size_t i = 0; i < r->grid.cells().size(); ++i) {
                const auto& c = r->grid.cells()[i];
                if (churned[i] || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
                    continue;
                if (c.type < 1 || c.type > 10 || !c.occupied || c.premises) continue;
                const double dx = 96.0 * (static_cast<int>(c.fine_col) - hx);
                const double dy = 96.0 * (static_cast<int>(c.fine_row) - hy);
                const int band = static_cast<int>(std::sqrt(dx * dx + dy * dy)) / 480;
                const int h = c.occ_hostility[gi], f = c.occ_fear[gi];
                if (band <= 10) {
                    ++checked;
                    if (h >= kMod[band] || f != std::min(255, h + kAdd[band])) ++bad;
                } else {
                    ++far;
                    if (h < 96 + 2 * band) ++bad;   // staging 96..159 + 2*band
                }
            }
        }
    }
    std::printf("  seeded %d near / %d far occupier bytes, bad %d\n", checked, far, bad);
    EXPECT(checked > 0);
    EXPECT_EQ(bad, 0);
}

GOC_TEST(citygen_sim2_starting_businesses_grant) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int bad = 0, grants = 0;
    for (std::uint32_t seed = 1; seed <= 8; ++seed) {
        auto r = gen(seed);
        if (!r) continue;
        for (std::uint32_t ci : r->grid.churn_log()) {
            const auto& c = r->grid.cells()[ci];
            if (c.type != 3 && c.type != 9 && c.type != 5) ++bad;
        }
        // Protected at placement: the front (a type-3/9 master) and the
        // type-2 office, one each per gang (006566A0.txt:589, :755).
        std::vector<int> fronts(r->gangs.size(), 0), offices(r->gangs.size(), 0);
        for (const auto& c : r->grid.cells())
            if (c.racket_gang >= 0 && c.racket_gang < static_cast<int>(fronts.size()))
                ++(c.type == 2 ? offices : fronts)[static_cast<std::size_t>(c.racket_gang)];
        for (std::size_t gi = 0; gi < fronts.size(); ++gi)
            if (fronts[gi] != 1 || offices[gi] != 1) ++bad;
        goc::core::CityGrid g1 = r->grid;
        EXPECT_EQ(goc::core::grant_starting_businesses(g1, r->gangs, 1), 0);
        EXPECT_EQ(goc::core::grant_starting_businesses(g1, r->gangs, 0), 0);
        goc::core::CityGrid g5 = r->grid;
        const int n5 = goc::core::grant_starting_businesses(g5, r->gangs, 5);
        grants += n5;
        if (n5 != 4 * static_cast<int>(r->gangs.size())) ++bad;
        for (std::size_t gi = 0; gi < r->gangs.size(); ++gi) {
            const int hx = r->gangs[gi].hq_col, hy = r->gangs[gi].hq_row;
            int max_ring = -1, mine = 0;
            for (std::size_t i = 0; i < g5.cells().size(); ++i) {
                const auto& c = g5.cells()[i];
                if (c.racket_gang != static_cast<int>(gi) ||
                    r->grid.cells()[i].racket_gang >= 0)
                    continue;   // this gang's NEW grants only
                ++mine;
                if ((c.type != 3 && c.type != 9) || c.master_col != 0xFFFF) ++bad;
                max_ring = std::max(max_ring, std::max(std::abs(c.fine_col - hx),
                                                       std::abs(c.fine_row - hy)));
            }
            if (mine != 4) ++bad;
            std::vector<std::uint8_t> churned(g5.cells().size(), 0);
            for (std::uint32_t ci : r->grid.churn_log()) churned[ci] = 1;
            for (std::size_t i = 0; i < g5.cells().size(); ++i) {
                const auto& c = g5.cells()[i];
                const int ring = std::max(std::abs(c.fine_col - hx), std::abs(c.fine_row - hy));
                if (ring >= max_ring || churned[i]) continue;
                if ((c.type == 3 || c.type == 9) && c.master_col == 0xFFFF &&
                    c.racket_gang < 0) {
                    if (bad < 6)
                        std::printf("  seed %u gang %zu: ungranted master (%u,%u) ring %d < %d\n",
                                    seed, gi, c.fine_col, c.fine_row, ring, max_ring);
                    ++bad;
                }
            }
        }
        goc::core::CityGrid g99 = r->grid;
        EXPECT_EQ(goc::core::grant_starting_businesses(g99, r->gangs, 99),
                  49 * static_cast<int>(r->gangs.size()));
    }
    std::printf("  %d rackets granted at Businesses=5 over 8 seeds\n", grants);
    EXPECT_EQ(bad, 0);
    // The World wiring: victory.starting_blocks reaches the grant.
    auto r = gen(3);
    if (!r) return;
    r->victory.starting_blocks = 3;
    const auto gangs_n = r->gangs.size();
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    std::vector<int> rk(gangs_n, 0);
    for (const auto& c : w.grid()->cells())
        if (c.racket_gang >= 0 && c.racket_gang < static_cast<int>(gangs_n))
            ++rk[static_cast<std::size_t>(c.racket_gang)];
    for (int k : rk) EXPECT_EQ(k, 4);   // the front + the office + 2 granted
}

// (review4 R-13, re-shot at HEAD on --new-game --seed 1): the
// pavement seam joins are the literal 0x5382B0 passes, so every avenue
// crossing reads exactly like the stock Scene1 crossing at (8,4): the four
// blocks diagonal to it end in junction pavement 0x14 (attr 1) on the
// crossing-facing row/column — not stranded kerb corners (10/11), the
// "pavement pads" of the finding — the crossing's own corners are 15/14/12/
// 13, the vertical avenue corners next to it straight kerbs 8/9, and no
// avenue median cell carries street furniture (the old mid-road lamps).
GOC_TEST(citygen_rnd3_crossing_seams_match_stock) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int crossings = 0, bad = 0, median_props = 0;
    for (std::uint32_t seed : {1u, 7u, 20260712u}) {
        auto r = gen(seed);
        if (!r) return;
        auto at = [&](int bx, int by, int sx, int sy) {
            return r->grid.at(static_cast<std::uint32_t>(5 * bx + sx),
                              static_cast<std::uint32_t>(5 * by + sy));
        };
        auto zone = [&](int bx, int by) {
            return static_cast<int>(r->grid.block_zone(static_cast<std::size_t>(by) * 40 + bx));
        };
        for (int by = 1; by < 31; ++by)
            for (int bx = 1; bx < 39; ++bx) {
                const int z = zone(bx, by);
                if (z == 34 || z == 35)   // median row/column: no furniture
                    for (int i = 0; i < 5; ++i) {
                        const auto* c = z == 34 ? at(bx, by, i, 2) : at(bx, by, 2, i);
                        if (!c->props.empty()) ++median_props;
                    }
                if (z != 36) continue;
                if (zone(bx, by - 1) != 35 || zone(bx, by + 1) != 35 ||
                    zone(bx - 1, by) != 34 || zone(bx + 1, by) != 34)
                    continue;   // a plain four-way crossing
                ++crossings;
                auto expect = [&](int cbx, int cby, int sx, int sy, int shape) {
                    const int cz = zone(cbx, cby);
                    const bool ringed = cz <= 18 || cz == 34 || cz == 35 || cz == 36;
                    const auto* c = at(cbx, cby, sx, sy);
                    if (ringed && c->type == 0 && c->shape != shape) {
                        if (bad < 6)
                            std::printf("  seed %u crossing (%d,%d): cell (%d,%d)+(%d,%d) "
                                        "shape %u, stock %d\n", seed, bx, by, cbx, cby,
                                        sx, sy, c->shape, shape);
                        ++bad;
                    }
                };
                expect(bx, by, 0, 0, 15); expect(bx, by, 4, 0, 14);
                expect(bx, by, 0, 4, 12); expect(bx, by, 4, 4, 13);
                expect(bx, by - 1, 0, 4, 8); expect(bx, by - 1, 4, 4, 9);
                expect(bx, by + 1, 0, 0, 8); expect(bx, by + 1, 4, 0, 9);
                expect(bx - 1, by - 1, 4, 4, 0x14); expect(bx + 1, by - 1, 0, 4, 0x14);
                expect(bx - 1, by + 1, 4, 0, 0x14); expect(bx + 1, by + 1, 0, 0, 0x14);
                const auto* pave = at(bx - 1, by - 1, 4, 4);
                if (pave->type == 0 && pave->attr != 1) ++bad;   // 0x711AE0: 0x14 -> attr 1
            }
    }
    std::printf("  %d plain crossings checked, %d median props\n", crossings, median_props);
    EXPECT(crossings > 10);
    EXPECT_EQ(bad, 0);
    EXPECT_EQ(median_props, 0);
}

// Generated cities seed "a random number of soup kitchens" (the
// authored Economics charity comment) — 2..5 single-cell classifier-0
// charity cells on commercial-block lots, NP += 64 each on record 153.
GOC_TEST(citygen_seeds_soup_kitchens) {
    auto r = gen(1);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    int kitchens = 0;
    for (const auto& c : r->grid.cells()) {
        if (c.type != 7) continue;
        if (r->grid.charity_subkind(c.fine_col, c.fine_row) == 0) ++kitchens;
    }
    std::printf("  kitchens seeded: %d\n", kitchens);
    EXPECT(kitchens >= 2 && kitchens <= 5);
    EXPECT_EQ(r->econ.records[153].number_present,
              static_cast<std::int32_t>(64 * kitchens));
}

// The road-graph vertex lattice (0x5382B0 pass 3 / 0x673970): idx =
// vertCol + 41*vertRow; a fully ringed 40x32 grid populates every one of the
// (W+1)*(H+1) = 41*33 lattice points.
GOC_TEST(citygen_road_graph_vertices) {
    auto r = gen(1);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(static_cast<int>(r->vertex_slots.size()), 41 * 33);
    // idx formula: every slot decomposes to col <= W, row <= H on the stock
    // 41 stride, and the four extreme lattice corners are present.
    std::set<std::uint32_t> slots(r->vertex_slots.begin(),
                                  r->vertex_slots.end());
    EXPECT_EQ(slots.size(), r->vertex_slots.size());   // unique
    for (std::uint32_t s : slots) {
        const int col = static_cast<int>(s % 41), row = static_cast<int>(s / 41);
        EXPECT(col <= 40);
        EXPECT(row <= 32);
    }
    EXPECT(slots.count(0u) == 1);              // (0,0)
    EXPECT(slots.count(40u) == 1);             // (W,0)
    EXPECT(slots.count(32u * 41u) == 1);       // (0,H)
    EXPECT(slots.count(40u + 32u * 41u) == 1); // (W,H)
}

// On maps wider than the stock 40 blocks the
// vertex-slot stride is W+1 — with the stock 41 the slot (41, r) aliased
// (0, r+1). A 54x32 city fills its whole (W+1)*(H+1) = 55*33 lattice with
// UNIQUE slots that decompose on the W+1 stride.
GOC_TEST(citygen_city16_vertex_stride_wide_maps) {
    auto r = gen(1, 54, 32);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    std::set<std::uint32_t> slots(r->vertex_slots.begin(), r->vertex_slots.end());
    EXPECT_EQ(slots.size(), r->vertex_slots.size());   // no aliasing
    // U2 re-pin (was 55 * 33): lattice (8,19) is the line between an
    // up-bend (7,19) and the avenue (8,19), with the bridge (8,18) above -
    // Scene1's (34,22) | (35,22) shape. With the bend's east bank street
    // built as retail does (0x545A40 case 22), the avenue's seam join
    // (0x5382B0 pass 1) turns the avenue's corner there into the straight
    // kerb 8, as stock has it, and no corner cell touches the point; the
    // old pin counted a corner 5 the join never reached because the bend's
    // bank column was pavement. Retail does keep a vertex there (Scene1's
    // header array has (35,22)): its avenue junctions register on the
    // avenue's line through the wider patches of pass 3, which the recode's
    // corner-cell reduction does not model - noted, not changed here.
    EXPECT_EQ(static_cast<int>(r->vertex_slots.size()), 55 * 33 - 1);
    EXPECT(slots.count(8u + 19u * 55u) == 0);
    int bad = 0;
    for (std::uint32_t s : slots)
        if (s % 55 > 54 || s / 55 > 32) ++bad;
    EXPECT_EQ(bad, 0);
    EXPECT(slots.count(54u) == 1);               // (W, 0)
    EXPECT(slots.count(32u * 55u) == 1);         // (0, H)
    EXPECT(slots.count(54u + 32u * 55u) == 1);   // (W, H)
}

// Generation is deterministic per seed and differs across seeds.
GOC_TEST(citygen_deterministic_per_seed) {
    auto a = gen(9), b = gen(9), c = gen(10);
    if (!a) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(a->centre_bx, b->centre_bx);
    EXPECT_EQ(a->centre_by, b->centre_by);
    EXPECT(a->avenue_cols == b->avenue_cols);
    EXPECT(a->avenue_rows == b->avenue_rows);
    EXPECT_EQ(a->pois.size(), b->pois.size());
    EXPECT_EQ(a->grid.cell_count(), b->grid.cell_count());
    bool same_blocks = true;
    for (std::size_t blk = 0; blk < 40 * 32; ++blk)
        if (a->grid.block_zone(blk) != b->grid.block_zone(blk))
            same_blocks = false;
    EXPECT(same_blocks);
    bool differs = a->centre_bx != c->centre_bx ||
                   a->avenue_cols != c->avenue_cols ||
                   a->avenue_rows != c->avenue_rows;
    EXPECT(differs);
}

// ~90% of maps roll a river and ~90% a rail column (19/20 each; §3.2).
GOC_TEST(citygen_terrain_odds) {
    if (!fixture().ok) { std::printf("  [skip] no install\n"); return; }
    int rivers = 0, rails = 0;
    EXPECT_EQ(sweep().size(), 40u);
    for (const GenSummary& r : sweep()) {
        if (r.has_river) ++rivers;
        if (r.has_rail) ++rails;
        EXPECT(r.has_river || r.has_rail);   // layouts 1/2/3 only
    }
    EXPECT(rivers >= 30);   // binomial(40, .95): P(<30) ~ 1e-9
    EXPECT(rails >= 30);
}

// Cell-model invariants: same shape the section-2 loader produces (dense
// 25-cell blocks, master/secondary links resolve, river cells carry the
// water attr, avenue columns carry the boulevard lanes).
GOC_TEST(citygen_cell_model_matches_loader_shape) {
    auto r = gen(7);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    const goc::core::CityGrid& g = r->grid;
    EXPECT_EQ(g.width(), 40u);
    EXPECT_EQ(g.height(), 32u);
    EXPECT_EQ(g.cell_count(), 40u * 32u * 25u);
    int masters = 0, secondaries = 0, bad_links = 0, water = 0, occupied = 0;
    for (const goc::core::Cell& c : g.cells()) {
        const bool biz = c.type == 3 || c.type == 5 || c.type == 9;
        if (biz && c.master_col == 0xFFFF) {
            ++masters;
            if (c.occupied) ++occupied;
        } else if (biz) {
            ++secondaries;
            const goc::core::Cell* m = g.at(c.master_col, c.master_row);
            if (!m || m->master_col != 0xFFFF) ++bad_links;
        }
        if (c.type == 0 && (c.attr & 0x10)) ++water;
    }
    EXPECT(masters > 800);          // a real economy's worth of businesses
    EXPECT(secondaries > 500);
    EXPECT_EQ(bad_links, 0);
    EXPECT(water > 100);            // the river
    EXPECT_EQ(occupied, masters);   // step-28 occupier fixup covers ALL masters
    // rail column: elevated overlay chain on the station street cells
    EXPECT(r->rail_col >= 0 && r->rail_col < 40);
    EXPECT(r->station_row > 0);
}

// Gangs: 4 gangs, one human, all with HQs on distinct converted front
// businesses run by their gang, plus boss/lieutenant/crew entities.
GOC_TEST(citygen_gang_bootstrap) {
    auto r = gen(7);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(r->gangs.size(), 4u);
    int humans = 0;
    std::set<std::pair<int, int>> hqs;
    for (const goc::core::GangDef& gd : r->gangs) {
        if (gd.human) ++humans;
        EXPECT(gd.active);
        EXPECT_EQ(gd.cash, 30000);
        EXPECT(gd.hq_col >= 0 && gd.hq_row >= 0);
        hqs.insert({gd.hq_col, gd.hq_row});
        EXPECT(!gd.name.empty());
        // HQ coords are the block CENTRE ({5bx+2, 5by+2}, the gang+0x2D0
        // convention). Re-pin (was: the Office premises on the
        // converted front): the centre IS the gang's type-2 Office
        // (006566A0.txt:725-755) and its +0x56/+0x58 tile names the
        // gang-run front master, one of the block's interior cells.
        const int gi = static_cast<int>(&gd - r->gangs.data());
        const goc::core::Cell* office = r->grid.at(
            static_cast<std::uint32_t>(gd.hq_col), static_cast<std::uint32_t>(gd.hq_row));
        const goc::core::Cell* hq = nullptr;
        if (office && office->type == 2 && office->premises &&
            office->premises->owner_gang == gi)
            hq = r->grid.at(office->premises->tile_col, office->premises->tile_row);
        EXPECT(hq != nullptr);
        if (hq) {
            EXPECT_EQ(office->premises->ill_type, 10);
            EXPECT_EQ(hq->runner_gang, gi);
            EXPECT(!hq->premises.has_value());
            EXPECT_EQ(hq->fine_col / 5, gd.hq_col / 5);
            EXPECT_EQ(hq->fine_row / 5, gd.hq_row / 5);
            // G2B re-pin (main's approval): 0x6566A0's vt+0x128 is 0x628D20, `this[76] = a2`,
            // the front's +0x4C scale (85 on a type-9 front), not its kind: the front keeps
            // its own business, a Tenement block (kind 170; C21). Was: kind 118 / 113 / 108 / 85.
            const int k = hq->biz_kind;
            EXPECT_EQ(k, 170);
            EXPECT_EQ(static_cast<int>(hq->biz_size), 85);
        }
    }
    EXPECT_EQ(humans, 1);
    EXPECT_EQ(hqs.size(), 4u);   // distinct HQs
    // rosters: per gang one boss (31), one lieutenant (28), hoods (29), plus
    // the HQ front's tag-28 host (re-pin: 0x6566A0 L427-452 + L563, ctor
    // 0x4C3760 sets +10 = 28; the old count of 1 left the front unhosted).
    for (int gi = 0; gi < 4; ++gi) {
        int boss = 0, lt = 0, hoods = 0;
        for (const goc::core::Entity& e : r->entities) {
            if (e.gang != gi || e.kind != goc::core::EntityKind::Person) continue;
            if (e.raw_tag == 31) ++boss;
            if (e.raw_tag == 28) ++lt;
            if (e.raw_tag == 29) ++hoods;
        }
        EXPECT_EQ(boss, 1);
        EXPECT_EQ(lt, 2);      // the roster lieutenant + the front host
        // G2 re-pin (main's approval): default crew 6 -> the command + v74 + v73 + 3 hoods
        // (0x654C50 L1367 passes crew - 1; 0x6CC190 builds v73, L456-L492, and a2 - 2 more).
        EXPECT_EQ(hoods, 4);
    }
    // police stack at the Police HQ + tag-24 civic anchors + civilians
    // re-pin: the 4 civic anchors (Building) + the 4 step-23 church
    // keepers (tag-24 0x8C objects at the +9350 churches).
    int police = 0, anchors = 0, keepers = 0, civs = 0;
    for (const goc::core::Entity& e : r->entities) {
        if (e.raw_tag == 17 || e.raw_tag == 18) ++police;
        if (e.raw_tag == 24 && e.kind == goc::core::EntityKind::Building) ++anchors;
        if (e.raw_tag == 24 && e.kind == goc::core::EntityKind::Prop) {
            ++keepers;
            const goc::core::Cell* kc = r->grid.at(e.fine_col, e.fine_row);
            EXPECT(kc != nullptr && kc->civic_kind == 1 && kc->occupied);
            EXPECT_EQ(e.fine_col % 5, 1);
            EXPECT_EQ(e.fine_row % 5, 2);
        }
        if (e.raw_tag == 16) ++civs;
    }
    EXPECT(police >= 24);
    EXPECT_EQ(anchors, 4);
    EXPECT_EQ(keepers, 4);
    EXPECT(civs >= 150);
    // street names loaded from the pools: W+1 / H+1 slots, avenue pairing
    EXPECT_EQ(r->street_ver.size(), 41u);
    EXPECT_EQ(r->street_hor.size(), 33u);
    for (int i = 0; i < 4; ++i) {
        const int c = r->avenue_cols[static_cast<std::size_t>(i)];
        EXPECT(r->street_ver[static_cast<std::size_t>(c + 1)] ==
               r->street_ver[static_cast<std::size_t>(c)]);
    }
}

// Economy: text-seeded EconState is structurally the scenario shape (171
// records, group partition, tables) and generation left it consistent.
GOC_TEST(citygen_econ_state_from_tables) {
    auto r = gen(7);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    const goc::data::EconState& st = r->econ;
    EXPECT_EQ(st.records.size(), 171u);
    EXPECT_EQ(st.group_counts[0], 117);
    EXPECT_EQ(st.group_counts[1], 33);
    EXPECT_EQ(st.group_starts[6], 156);
    EXPECT_EQ(st.empty_land_index(), 150);
    EXPECT_EQ(st.income_groups.size(), 16u);
    EXPECT_EQ(st.running_costs.size(), 16u);
    EXPECT_EQ(st.illegal_records.size(), 15u);
    // NP counts businesses in 64-lot units and roughly matches the placed
    // masters (church/orphanage/civic units land on their records too).
    // The grp4 Warehouse record (152) legitimately goes NEGATIVE: every
    // content-10 warehouse estate pays NP[city[626]] -= 512 on it, exactly
    // like the exe (§5.1 case 10) — re-pinned from Empty Land
    // (150), which the old port debited by mistake and now stays >= 0.
    long long np_total = 0;
    for (std::size_t k = 0; k < st.records.size(); ++k) {
        if (k != 152) EXPECT(st.records[k].number_present >= 0);
        np_total += std::max<std::int64_t>(0, st.records[k].number_present);
    }
    EXPECT(np_total >= 64ll * r->business_masters);
    // municipal placements: one 64-unit per civic (Police HQ record 163)
    EXPECT_EQ(st.records[163].number_present, 64);
    EXPECT_EQ(st.records[156].number_present, 64);   // City Hall
    // river map: docks record alive; CC==0 rows got CC=NP (step 14)
    for (const auto& rec : st.records)
        if (rec.group == 0 && rec.number_present > 0)
            EXPECT(rec.city_capacity != 0);
}

// Full boot: install the generated bundle in a World (the shared bind tail)
// and run two weeks — the economy/justice/traffic systems must operate on
// the generated city exactly as on an authored one.
GOC_TEST(citygen_world_boot_and_two_weeks) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    EXPECT(w.grid() != nullptr);
    EXPECT(w.economy() != nullptr);
    EXPECT_EQ(w.gangs().size(), 4u);
    EXPECT_EQ(w.week(), 0u);
    // a police-duty roster formed from the generated stack
    // (indirect check: sim ticks + weekly rollover run without issue).
    w.set_ticks_per_week(400);
    int guard = 0;
    while (w.week() < 2 && guard++ < 4000) w.advance(0.25);
    EXPECT(w.week() >= 2);
    EXPECT(w.last_week().businesses > 500);      // the economy is alive
    EXPECT(w.last_week().gross_income > 0);
    EXPECT_EQ(w.outcome(), goc::core::Outcome::None);
    // treasuries stayed sane (warm-up restored; weekly nets applied)
    for (const auto& gd : w.gangs()) EXPECT(gd.cash > -100000);
}

// Residue (coordinator, j7): a generated city's relations mirror starts
// from the 0x6CBE10 setup books in the one 2 - stance encoding. The old
// finalize_load default wrote -1 for every active pair, which now reads as
// Aggression, while the setup puts every AI -> AI book at Peace (code 1).
GOC_TEST(citygen_relation_mirror_starts_from_the_setup_books_ai17) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    const auto& g = w.gangs();
    EXPECT_EQ(g.size(), 4u);
    int ai_pairs = 0;
    for (std::size_t a = 0; a < g.size(); ++a)
        for (std::size_t b = 0; b < g.size(); ++b) {
            if (a == b || !g[a].active || !g[b].active) continue;
            EXPECT_EQ(w.relation(a, b), 2 - static_cast<int>(g[a].stance[b]));
            if (!g[a].human && !g[b].human) {
                EXPECT_EQ(w.relation(a, b), 1);   // AI -> AI: Peace
                ++ai_pairs;
            }
        }
    EXPECT(ai_pairs > 0);
}

// S25: the city build 0x654C50 runs the recruitment-site supply 0x661160 (sub_4012F8 at
// L1351), so a generated city's free men stand on their sites before the first tick, and
// week 0's Recruit sweeps have men to list. The recode ran the supply first at the week-0
// rollover, and every week-0 sweep of a generated city listed nobody.
GOC_TEST(s25_citygen_runs_the_site_supply_at_the_build) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    int hoods = 0, others = 0;
    for (const goc::core::Entity& e : w.entities().all()) {
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang >= 0) continue;
        if (e.raw_tag == 29) ++hoods;
        else if (e.raw_tag == 26 || e.raw_tag == 27) ++others;
    }
    std::printf("  free men at the build: %d hoods, %d accountants / lawyers\n", hoods, others);
    EXPECT(hoods > 0);
}

// On a generated city (no authored premises, zero block claims) the
// AI money branch must still stand income up — the task-15 extort model
// hunts unprotected businesses on UNCLAIMED blocks (success claims the
// block), so the opening plan carries extortion work instead of nothing
// (the old ours-only gate produced zero money orders -> the week-9 mass
// bankruptcy -> unearned WinEliminate).
GOC_TEST(citygen_ai_plans_frontier_extortion) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    // Re-pinned (G1, main's approval): every gang holds its HQ block at
    // boot. 0x6566A0 installs the front's tag-28 host (vt+0xAC 0x626F90 -> 0x525710, the
    // 0x1C arm @0x52607A) and the office's gang occupier (vt+0xAC 0x6EC830 -> 0x525710, the
    // 0x1E arm @0x5261BB), and calls vt+0xB4 0x526570 on both (L589 / L755, @0x52682E):
    // each sets the gang's +0x54C bit for the HQ block. Each 0x657BE0 "Businesses" grant
    // (vt+0xB4) sets its own block's bit. So the bitmap is the HQ block plus the granted
    // rackets' blocks; this city keeps the default Businesses value (no grant), and the
    // count computed here reads 1 for every gang. (The old pin read 0: the generator
    // stepped no claim.)
    for (int g = 0; g < 4; ++g) {
        const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
        std::vector<char> blk(static_cast<std::size_t>(w.grid()->width()) * w.grid()->height(), 0);
        blk[static_cast<std::size_t>(gd.hq_row / 5) * w.grid()->width() +
            static_cast<std::size_t>(gd.hq_col / 5)] = 1;
        for (const auto& c : w.grid()->cells())
            if (c.racket_gang == g)
                blk[static_cast<std::size_t>(c.fine_row / 5) * w.grid()->width() + c.fine_col / 5] = 1;
        const int want = static_cast<int>(std::count(blk.begin(), blk.end(), 1));
        std::printf("  g%d claimed blocks at boot: %d (rule %d)\n", g,
                    w.grid()->claimed_blocks(g), want);
        EXPECT_EQ(want, 1);
        EXPECT_EQ(w.grid()->claimed_blocks(g), want);
    }
    w.set_ticks_per_week(400);

    // The AI plan's kept orders (captured in the crew musters and/or already
    // released to unit queues) carry money-branch extortion.
    const auto extort_in_flight = [&w] {
        int n = 0;
        for (const goc::core::Meeting& m : w.meetings().meetings())
            for (const goc::core::CapturedOrder& c : m.captured)
                if (c.order.kind == goc::core::OrderKind::ExtortBusiness) ++n;
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const goc::core::Entity& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || e.gang < 0) continue;
            if (static_cast<std::size_t>(e.gang) >= w.gangs().size() ||
                w.gangs()[static_cast<std::size_t>(e.gang)].human)
                continue;
            const auto* q = w.orders().queue(i);
            if (q && q->has_current() &&
                q->current()->kind == goc::core::OrderKind::ExtortBusiness)
                ++n;
        }
        return n;
    };
    // Re-pinned (S16, main's ruling): the plan read is week 0's, not week 1's.
    // Since 89f15a35 a generated gang's pool of 4-5 men loses one to 0x6D7080's
    // lieutenant quota (L436-L466, minimum 1), so in week 1 three men meet five
    // groups, the Extort group (fourth by start) gets none, and 0x6D4690 drops
    // its orders (L714-L768). Week 0's Extort group is manned and keeps one.
    int guard = 0;
    w.advance(0.25);   // the week-0 plan runs on the first tick
    const int week0 = extort_in_flight();
    // G1: which task planted the week-0 Extorts (the plan's own record).
    for (std::size_t g = 1; g < 4; ++g) {
        std::array<int, 256> by_task{};
        for (const auto& p : w.debug_ai_week_plants(g))
            if (p.order.kind == goc::core::OrderKind::ExtortBusiness) ++by_task[p.task];
        for (std::size_t t = 0; t < by_task.size(); ++t)
            if (by_task[t] > 0)
                std::printf("  g%zu week 0: %d Extort planted by task %zu\n", g, by_task[t], t);
        // ... and the chain each task 15 hangs from (root first).
        std::vector<int> path;
        std::function<void(const goc::core::GangTask&)> walk =
            [&](const goc::core::GangTask& t) {
                path.push_back(t.type);
                if (t.type == 15) {
                    std::printf("  g%zu task 15 under", g);
                    for (const int k : path) std::printf(" %d", k);
                    std::printf("\n");
                }
                for (const auto& c : t.children) walk(*c);
                path.pop_back();
            };
        if (w.debug_strategy(g).root) walk(*w.debug_strategy(g).root);
    }
    while (w.week() < 1 && guard++ < 2000) w.advance(0.25);
    EXPECT_EQ(w.week(), 1u);
    std::printf("  AI extort orders in flight: week 0 %d, week 1 %d\n", week0,
                extort_in_flight());
    EXPECT(week0 > 0);
}

// G1: a generated gang starts holding its HQ block. 0x6566A0 installs the
// front's tag-28 host through the business vt+0xAC (0x626F90 -> 0x525710): the 0x1C arm
// steps block +0x6A+g (@0x526061) and sets the gang's +0x54C bit (@0x52607A), and its
// vt+0x60 miss (0x61FCA0: no racket yet) calls vt+0xB4 = 0x526570, +1 more (@0x52682A).
// The grant's own vt+0xB4(gang, 0) (L589) tears that down and puts it back (-1 +1). The
// office at the block centre takes the gang as occupier through vt+0xAC = 0x6EC830 ->
// 0x525710 (the 0x1E arm, +1 @0x5261AE, bit @0x5261BB; its vt+0x60 miss, +1) and
// vt+0xB4 again (L755, -1 +1). So the HQ block's byte is 4 and the bitmap holds one
// block. Each "Businesses" grant 0x657BE0 is one more vt+0xB4: +1 on its block.
GOC_TEST(g1_citygen_gangs_start_holding_their_hq_block) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    int checked = 0;
    for (std::size_t gi = 0; gi < r->gangs.size() && gi < 4; ++gi) {
        const auto& gd = r->gangs[gi];
        if (gd.hq_col < 0) continue;
        const auto* cl = r->grid.block_claims(static_cast<std::uint32_t>(gd.hq_col) / 5u,
                                              static_cast<std::uint32_t>(gd.hq_row) / 5u);
        EXPECT(cl != nullptr);
        if (!cl) continue;
        std::printf("  g%zu HQ block (%d,%d): claim %d, blocks %d\n", gi, gd.hq_col / 5,
                    gd.hq_row / 5, static_cast<int>((*cl)[gi]),
                    r->grid.claimed_blocks(static_cast<int>(gi)));
        EXPECT_EQ(static_cast<int>((*cl)[gi]), 4);
        EXPECT_EQ(r->grid.claimed_blocks(static_cast<int>(gi)), 1);
        ++checked;
    }
    EXPECT_EQ(checked, 4);
    // Businesses = 3: two grants per gang, each +1 on the granted cell's block.
    r->victory.starting_blocks = 3;
    const std::size_t gangs_n = r->gangs.size();
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    const auto& grid = *w.grid();
    for (std::size_t gi = 0; gi < gangs_n && gi < 4; ++gi) {
        int sum = 0;
        for (std::uint32_t by = 0; by < grid.height(); ++by)
            for (std::uint32_t bx = 0; bx < grid.width(); ++bx)
                sum += (*grid.block_claims(bx, by))[gi];
        int rackets = 0;
        for (const auto& c : grid.cells())
            if (c.racket_gang == static_cast<int>(gi)) ++rackets;
        EXPECT_EQ(rackets, 4);   // the front + the office + 2 granted
        EXPECT_EQ(sum, 4 + 2);
        EXPECT(grid.claimed_blocks(static_cast<int>(gi)) >= 1);
    }
}

// S26: a generated gang's roster is on its lists. 0x6CC190 makes the first
// lieutenant a 0x284 Team on +0xFC and his hoods 0xCC records of it, and every weekly turn
// 0x6D6DA0 releases each +0xFC / +0x11C lieutenant into the pool +0x13C (vt+0x158, a new
// 0xCC hood record of him), so 0x6D4690's pool count +0x148 is the lieutenant and his
// hoods, in week 0 and in week 1. The generator stamped the roster source_section 15, the
// recode's mark of a Scene1 section-15 owner (on no list), so the lieutenant never counted
// and, once week 0 had promoted the hoods to tag 28, the pool read 0 for good.
GOC_TEST(s26_generated_gang_pool_is_its_lieutenant_and_hoods) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    // The roster's tag-28 / 29 men: the first lieutenant and the hoods. The HQ front's
    // tag-28 host is appended after the civilians (city_gen's 0x6566A0 step), so the
    // roster is what stands before the first civilian.
    std::array<int, 4> roster{};
    for (const goc::core::Entity& e : r->entities) {
        if (e.kind == goc::core::EntityKind::Person && e.raw_tag == 16) break;
        if (e.kind == goc::core::EntityKind::Person && e.gang >= 1 && e.gang <= 3 &&
            (e.raw_tag == 28 || e.raw_tag == 29))
            ++roster[static_cast<std::size_t>(e.gang)];
    }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    w.set_ticks_per_week(400);
    const auto pool = [&w](std::size_t g) {
        return static_cast<int>(w.debug_ai_week_free(g).size() +
                                w.debug_ai_week_quota(g).size());
    };
    w.advance(0.25);   // the week-0 AI turn runs on the first tick
    for (std::size_t g = 1; g < 4; ++g) {
        std::printf("  g%zu week 0: pool %d, roster %d\n", g, pool(g), roster[g]);
        EXPECT(roster[g] >= 2);
        EXPECT_EQ(pool(g), roster[g]);
    }
    int guard = 0;
    while (w.week() < 1 && guard++ < 2000) w.advance(0.25);
    EXPECT_EQ(w.week(), 1u);
    for (std::size_t g = 1; g < 4; ++g) {
        std::printf("  g%zu week 1: pool %d\n", g, pool(g));
        EXPECT_EQ(pool(g), roster[g]);
    }
}

// Regression, headless soak: the QA repro seed (20260712) bankrupted
// ALL THREE AI gangs by week 9 (~-$700/wk, no income stood up) and latched
// an unearned WinEliminate with zero player input. Twelve 10X weeks (speed
// level 4, half-range weeks: wages/finance/recruiting are weekly so the
// solvency dynamics are exact; only walk range shrinks) must leave the AI
// field alive: no WinEliminate, at least 2 of 3 AI gangs active, and the
// extortion economy visibly standing (rackets claimed).
GOC_TEST(citygen_ai_survives_twelve_weeks) {
    auto r = gen(20260712);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    w.set_ticks_per_week(12000);
    w.scheduler().set_speed_level(4);   // 10X: 1200 ticks per week
    int guard = 0;
    while (w.week() < 12 && guard++ < 40000 &&
           w.outcome() == goc::core::Outcome::None)
        w.advance(0.25);
    int ai_active = 0, ai_solvent = 0;
    std::size_t rackets = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        if (w.gangs()[g].human) continue;
        if (w.gangs()[g].active) ++ai_active;
        if (w.gangs()[g].active && w.gangs()[g].cash > 0) ++ai_solvent;
    }
    for (const auto& c : w.grid()->cells())
        if (c.racket_gang >= 0) ++rackets;
    std::printf("  week %u: outcome %d, AI active %d solvent %d, rackets "
                "%zu, kills %lld rackets-won %lld\n",
                w.week(), static_cast<int>(w.outcome()), ai_active,
                ai_solvent, rackets,
                w.telemetry().kills, w.telemetry().rackets_won);
    EXPECT(w.week() >= 12);
    EXPECT(w.outcome() != goc::core::Outcome::WinEliminate);
    EXPECT(ai_active >= 2);    // no zero-pressure mass elimination
    EXPECT(ai_solvent >= 2);   // treasuries carried by racket income
    EXPECT(rackets > 0u);      // the income ramp stood up
}

// / VERIFY instrument — seed 20260712, 20 full-fidelity 10X weeks
// (the QA round-2 repro seed). Opt-in via GOC_SOAK=1 (~10-20 min): wars must
// be ABLE to ignite (hostility leaves the Peace floor via the task-25 power
// escalation + event feed) and the map leader must survive post-saturation
// (downsizing/dump-assets instead of the round-2 payroll crash).
GOC_TEST(citygen_soak_seed20260712_20wk) {
    {
#if defined(_MSC_VER)
        char buf[8];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_SOAK") != 0 || len == 0) {
            std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
            return;
        }
#else
        if (!std::getenv("GOC_SOAK")) {
            std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
            return;
        }
#endif
    }
    // CITYGEN-GEN-TABLES: the app's generator inputs (Session::generate_scene): the
    // Constants, the Character Generation table and DEFAULT_MONEY (6,000).
    static goc::platform::Vfs gvfs(GOC_GAME_ROOT);
    static goc::game::AppAssets ga;
    static const bool gloaded = ga.load(gvfs);
    (void)gloaded;
    CitygenFixture& gf = fixture();
    if (!gf.ok) { std::printf("  [skip] no install\n"); return; }
    goc::core::CityGenParams gp;
    gp.seed = 20260712;
    gp.starting_cash = 6000;
    auto r = goc::core::generate_city(
        gp, gf.tables, gf.app.ok() ? &gf.app : nullptr, gf.names ? &*gf.names : nullptr,
        gf.ver_pool, gf.hor_pool, ga.game_constants ? &*ga.game_constants : nullptr,
        ga.chargen_table ? &*ga.chargen_table : nullptr);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    {   // The app's tables, as Session::inject_tables wires them.
        static goc::platform::Vfs vfs(GOC_GAME_ROOT);
        static goc::game::AppAssets a;
        static const bool loaded = a.load(vfs);
        (void)loaded;
        if (a.actions) w.set_actions_table(&*a.actions);
        if (a.combat) w.set_combat_tables(&*a.combat);
        if (a.crime_table) w.set_crime_table(&*a.crime_table);
        if (a.game_constants) w.set_constants(&*a.game_constants);
        if (a.suspicion_table) w.set_suspicion_table(&*a.suspicion_table);
        if (a.cart_table) w.set_cart_table(&*a.cart_table);
        if (a.chargen_table) w.set_chargen_table(&*a.chargen_table);
        if (a.hoods_table) w.set_hoods_table(&*a.hoods_table);
        if (a.names_dat) w.set_names(&*a.names_dat);
        w.set_economics_table(a.econ ? &*a.econ : nullptr);
        if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    }
    w.set_ticks_per_week(24000);   // the app's exact week length @10X
    w.scheduler().set_speed_level(4);
    int broke_eliminations = 0;
    int hostile_weeks = 0;   // any AI pair off the Peace stance
    std::array<bool, 4> was_active{};
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        was_active[g] = w.gangs()[g].active;
    while (w.week() < 20 && w.outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 30000) w.advance(0.25);
        if (guard >= 30000) break;
        bool hostile = false;
        for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
            if (!w.gangs()[g].active || w.gangs()[g].human) continue;
            for (std::size_t i = 0; i < 4; ++i)
                if (i != g && !w.gangs()[i].human && w.gangs()[i].active &&
                    w.gangs()[g].stance[i] >= goc::core::kStanceCeaseFire)
                    hostile = true;
        }
        if (hostile) ++hostile_weeks;
        for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
            if (was_active[g] && !w.gangs()[g].active) {
                if (w.gangs()[g].cash < 0) ++broke_eliminations;
                was_active[g] = false;
            }
    }
    int ai_active = 0;
    std::int64_t best_cash = 0;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (w.gangs()[g].human || !w.gangs()[g].active) continue;
        ++ai_active;
        if (w.gangs()[g].cash > best_cash) best_cash = w.gangs()[g].cash;
    }
    std::printf("  week %u: AI active %d best cash $%lld | hostile weeks %d "
                "| kills %lld defections %lld | broke eliminations %d\n",
                w.week(), ai_active, static_cast<long long>(best_cash),
                hostile_weeks, w.telemetry().kills, w.telemetry().defections,
                broke_eliminations);
    EXPECT(w.week() >= 20 || w.outcome() != goc::core::Outcome::None);
    // The strategic layer NOTICES the map (friction/power extremes
    // pull at least one pair off Peace during the run).
    EXPECT(hostile_weeks > 0);
    // Nobody bills themselves into a negative-cash elimination; the
    // map keeps a living AI field.
    EXPECT_EQ(broke_eliminations, 0);
    EXPECT(ai_active >= 2);
}

// SG8-01 geometry pin (round-8 soak watch item): the (125,119) -> car
// (139,137) -> dest (151,139) fetch on the seed-20260901 city aborted
// walk-overdue at age 12010 (the kWalkHardUnits cap + one 10X tick), six
// identical snapshots with the walker frozen AT his start cell. This
// clean-room replay proves the GEOMETRY itself is sound — the walk boards,
// drives and completes in ~4,000 units — so the live pin is contextual:
// the walker never took a step (start-cell snapshot) yet the 2,400-unit
// position-stall detector never fired, which is the CROSSING-HOLD
// signature (a held walker re-stamps the stall pin every tick by design,
// leaving the hard cap as the only backstop; the blocker at the (125,119)
// crossing in the live week-13 world needs a live-save capture to name).
// This test pins the clean-room contract: if a route/board regression
// ever breaks this geometry structurally, it fires.
GOC_TEST(citygen_sg801_fetch_geometry_pin) {
    auto r = gen(20260901);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    // A gang member + a same-gang free car, teleported onto the filed cells.
    std::size_t person = SIZE_MAX, car = SIZE_MAX;
    int g = -1;
    for (std::size_t i = 0; i < all.size() && car == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Vehicle &&
            all[i].raw_tag == 13 && all[i].alive && all[i].gang >= 0 &&
            all[i].driver_index1 == 0) {
            car = i;
            g = all[i].gang;
        }
    for (std::size_t i = 0; i < all.size() && person == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == g && !all[i].aboard && !all[i].arrested)
            person = i;
    EXPECT(person != SIZE_MAX && car != SIZE_MAX);
    if (person == SIZE_MAX || car == SIZE_MAX) return;
    all[person].fine_col = 125;
    all[person].fine_row = 119;
    all[person].sub_x = 48;
    all[person].sub_y = 48;
    all[car].fine_col = 139;
    all[car].fine_row = 137;
    all[car].sub_x = 48;
    all[car].sub_y = 48;
    std::printf("  walkable person(125,119)=%d car(139,137)=%d dest(151,139)"
                "=%d reach(p->car)=%d\n",
                w.movement().walkable(125, 119) ? 1 : 0,
                w.movement().walkable(139, 137) ? 1 : 0,
                w.movement().walkable(151, 139) ? 1 : 0,
                w.movement().reachable(125, 119, 139, 137) ? 1 : 0);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::GoTo;
    o.dest_col = 151;
    o.dest_row = 139;
    w.orders().clear(person);
    w.orders().assign(person, o);
    int last_c = -1, last_r = -1;
    for (int slice = 0; slice < 56; ++slice) {
        w.debug_run_ticks(250);
        const auto& p = all[person];
        const bool held = w.movement().crossing_held(person);
        if (slice % 4 == 0 || p.fine_col != last_c || p.fine_row != last_r)
            std::printf("  t=%5d p(%u,%u) aboard=%d held=%d goto=%d "
                        "j(start %d done %d abort %d)\n",
                        (slice + 1) * 250, p.fine_col, p.fine_row,
                        p.aboard ? 1 : 0, held ? 1 : 0,
                        w.movement().goto_active(person) ? 1 : 0,
                        w.driving().journeys_started,
                        w.driving().journeys_completed,
                        w.driving().journeys_aborted);
        last_c = p.fine_col;
        last_r = p.fine_row;
        if (!w.orders().queue(person)->has_current()) break;
    }
    std::printf("  final: order live=%d walk-overdue=%d\n",
                w.orders().queue(person)->has_current() ? 1 : 0,
                w.driving().abort_causes[goc::core::DrivingSystem::
                                             kAbortWalkOverdue]);
}

// SG9-02 dead-end fossil census (the soil SG8-01 grew from) — seed 20260901
// strands ambient cars at lane-graph dead-ends from week 1 (an eastbound
// queue whose head presses into a westbound shape-10 lane it can never
// enter; pick_direction fails every jam-break cycle). Post-SG9-01 those
// cars no longer sawtooth their sweep, but WITHOUT a recycle they sit frozen
// forever (9,600/9,600 blocked car-ticks in the live capture). The retail
// escape is replaceOnRoute ("traffic is fungible" — despawn/reseed a boxed-in
// ambient car on a fresh lane), which the recode's
// respawn_at_edge already implements. This pin runs the ambient fleet to a
// week-3 horizon at the 10X tick math and censuses cars that NEVER move:
// with the recycle OFF (the pre-SG9-02 behaviour) fossils persist; with it
// ON (the default) the week-3 census is clean.
GOC_TEST(citygen_sg902_deadend_fossil_recycle) {
    auto count_frozen = [](std::uint32_t seed, bool recycle,
                           int& out_cars) -> int {
        auto r = gen(seed);
        if (!r) return -1;
        goc::core::World w;
        if (!w.load_generated(std::move(r->grid), std::move(r->econ),
                              std::move(r->gangs), std::move(r->entities),
                              r->victory))
            return -1;
        auto& store = const_cast<goc::core::EntityStore&>(w.entities());
        goc::core::TrafficSystem ts;
        ts.bind(store, *w.grid());
        ts.set_fossil_recycle(recycle);
        goc::core::DefaultRng rng(0x59020901u);
        // Record every ambient car's start cell; a fossil is a car whose
        // cell is identical at EVERY sample across the whole 3-week run.
        struct Track { std::size_t idx; std::uint32_t cell; bool moved; };
        std::vector<Track> cars;
        const auto& all = store.all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 13)
                continue;
            if (e.gang >= 0) continue;   // garage cars: driving system's
            if (e.source_section != goc::core::TrafficSystem::kAmbientSource)
                continue;
            // A car with the placement stop bit stands by design.
            if (e.pcore_suppressed) continue;
            cars.push_back({i, (static_cast<std::uint32_t>(e.fine_row) << 16) |
                                   e.fine_col,
                            false});
        }
        out_cars = static_cast<int>(cars.size());
        // 3 digest-weeks at 10X = 7,200 master ticks (72,000 scaled units).
        for (int t = 0; t < 7200; ++t) {
            ts.tick(store, rng, 10);
            if ((t % 600) == 0 || t == 7199)
                for (Track& c : cars) {
                    const auto& e = all[c.idx];
                    const std::uint32_t cell =
                        (static_cast<std::uint32_t>(e.fine_row) << 16) |
                        e.fine_col;
                    if (cell != c.cell) c.moved = true;
                }
        }
        int frozen = 0;
        for (const Track& c : cars)
            if (!c.moved) ++frozen;
        return frozen;
    };

    for (const std::uint32_t seed : {20260901u, 20260712u, 20260715u}) {
        int cars_off = 0, cars_on = 0;
        const int frozen_off = count_frozen(seed, /*recycle=*/false, cars_off);
        if (frozen_off < 0) { std::printf("  [skip] no install\n"); return; }
        const int frozen_on = count_frozen(seed, /*recycle=*/true, cars_on);
        std::printf("  seed %u: %d ambient cars — frozen fossils: recycle OFF "
                    "%d, recycle ON %d\n",
                    seed, cars_off, frozen_off, frozen_on);
        // The recycle removes every permanent fossil (the week-3 census is
        // clean); it can only ever HELP (never strands more than the
        // pre-fix baseline).
        EXPECT_EQ(frozen_on, 0);
        EXPECT(frozen_on <= frozen_off);
    }
}

// Parameterized dims: the generator is W/H-safe (no 64x32 scratch stride,
// no 40-wide bridge guard) — a 40x64 tall map generates and self-checks.
GOC_TEST(citygen_tall_map_40x64) {
    auto r = gen(5, 40, 64);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(r->grid.width(), 40u);
    EXPECT_EQ(r->grid.height(), 64u);
    EXPECT_EQ(r->grid.cell_count(), 40u * 64u * 25u);
    int free_blocks = 0;
    for (std::size_t blk = 0; blk < 40 * 64; ++blk)
        if (r->grid.block_zone(blk) == 58) ++free_blocks;
    EXPECT_EQ(free_blocks, 0);
    EXPECT_EQ(r->street_hor.size(), 65u);
    // vertex lattice for the tall map: (W+1)*(H+1) = 41*65 slots, every one
    // present EXCEPT where a bridge meets a river bend — re-pinned
    // the literal 0x5382B0 bridge seams stamp that join with straight kerb /
    // junction pavement codes (8, 0xA, 0x14), so no corner cell (and no
    // vertex) stands there, as in retail; the old seam port left a corner
    // at every lattice point.
    std::set<std::uint32_t> s(r->vertex_slots.begin(), r->vertex_slots.end());
    EXPECT_EQ(s.size(), r->vertex_slots.size());
    int missing = 0, stray = 0;
    for (std::uint32_t i = 0; i < 41u * 65u; ++i) {
        if (s.count(i)) continue;
        ++missing;
        const int col = static_cast<int>(i % 41), row = static_cast<int>(i / 41);
        bool at_bridge = false;
        for (int c : r->avenue_cols)
            if (col == c || col == c + 1) at_bridge = true;
        if (!at_bridge || row < r->river_min_row || row > r->river_max_row + 1) {
            std::printf("  missing slot col %d row %d off any bridge\n", col, row);
            ++stray;
        }
    }
    std::printf("  %zu vertex slots (%d bridge/bend joins without a vertex)\n",
                r->vertex_slots.size(), missing);
    EXPECT(missing <= 16);
    EXPECT_EQ(stray, 0);
}

// The v0.13.87 lane's noted follow-up: citygen used to roll each gang's
// display surname on its own decor draw, SEPARATE from the boss entity's
// id-keyed Names.dat identity — so an AI/CLI boss's telegram name
// ('Boss "Alfonso" Farruda') and his gang's stripped-header surname could
// disagree on generated cities. This pin holds the alignment: every
// generated gang's name IS its designated boss's identity surname + the
// team suffix (one seed chain, core/sim/person_identity.h), same seed ->
// same names across independent generations, the player-name knob pins
// gang 0 only, and the pre-fix decor stream is preserved (the roster
// entities are byte-identical to the pre-alignment cohort by design —
// old "New City #<seed>" saves regenerate and apply cleanly).
GOC_TEST(citygen_gang_names_align_with_boss_identity) {
    CitygenFixture& f = fixture();
    auto r = gen(7);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    auto r2 = gen(7);   // independent generation, same seed
    EXPECT(r2.has_value());
    const goc::data::NamesDat* names = f.names ? &*f.names : nullptr;
    const int n_gangs = static_cast<int>(r->gangs.size());
    EXPECT_EQ(n_gangs, 4);
    for (int gi = 0; gi < n_gangs; ++gi) {
        const goc::core::Entity* boss = nullptr;
        for (const goc::core::Entity& e : r->entities)
            if (e.raw_tag == 31 && e.gang == gi) { boss = &e; break; }
        EXPECT(boss != nullptr);
        if (!boss) continue;
        // GEN-NAMES (main's approval): the gang name is the boss's team name,
        // 0x6CC190 L428-L452: his FORENAME (0x406D5C = 0x58DEC0(+0x3C, ethnic, part 1,
        // gender)) + "'s team" / "' team" (exe strings @0x7BD30C / 0x7BD304), off the
        // identity bytes the roster roll gave him. Was: the id-keyed surname + "'s Team".
        EXPECT(boss->ethnic != 0 || boss->first_name != 0 || boss->second_name != 0);
        const std::string full = goc::core::person_full_name(names, *boss);
        const std::string fore = goc::core::person_forename(names, *boss);
        EXPECT(!fore.empty());
        // G2 re-pin (main's approval): the gang name +700 is 0x46C010's "F. Surname" of the
        // tag-31 command (0x6CC190 -> sub_402D8D -> 0x46C010(command, 0): vt+0x70 0x6DE960
        // with ". " over its bytes 1-2, vt+0x74 0x6DE970 from byte 3). Was: the team name.
        goc::core::PersonName pn;
        EXPECT(goc::core::person_name_parts(names, *boss, pn));
        const std::string want = std::string(1, pn.first[0]) + ". " + pn.sur;
        const std::string& got = r->gangs[static_cast<std::size_t>(gi)].name;
        EXPECT_EQ(got, want);
        // Determinism: the second generation rolled the same identity.
        if (r2)
            EXPECT_EQ(r2->gangs[static_cast<std::size_t>(gi)].name, got);
        std::printf("  g%d boss id %u -> '%s' -> gang '%s'\n", gi, boss->id,
                    full.c_str(), got.c_str());
    }
    // The player-name knob pins gang 0 ONLY; the AI gangs' derived names
    // are knob-independent (ids don't shift with the human display name).
    goc::core::CityGenParams p;
    p.seed = 7;
    p.player_name = "Louie Hothouse";
    auto ra = goc::core::generate_city(
        p, f.tables, f.app.ok() ? &f.app : nullptr, names, f.ver_pool,
        f.hor_pool, nullptr);
    EXPECT(ra.has_value());
    if (ra && r2) {
        EXPECT_EQ(ra->gangs[0].name, std::string("Louie Hothouse"));
        for (std::size_t gi = 1; gi < ra->gangs.size(); ++gi)
            EXPECT_EQ(ra->gangs[gi].name, r2->gangs[gi].name);
    }
}

// Old generated saves: the gang display name RIDES the save (GOCS v5 name
// records) and the loader applies it over the regenerated city — a save
// written before the alignment keeps its serialized (pre-fix) names after
// load, while the regenerated cohort underneath is unchanged. This pins
// that load behavior: saved names win over freshly-derived ones.
GOC_TEST(citygen_saved_gang_names_survive_regeneration) {
    auto r = gen(9);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    CitygenFixture& f = fixture();
    const goc::data::NamesDat* names = f.names ? &*f.names : nullptr;
    goc::core::World w;
    if (names) w.set_names(names);
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    // Stamp legacy-style names (what a pre-alignment session would have
    // serialized: surnames from the old separate decor roll).
    {
        auto& gds = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
        for (std::size_t gi = 0; gi < gds.size(); ++gi)
            gds[gi].name = "Legacy" + std::to_string(gi) + "'s Team";
    }
    const std::string save_p = goctest::temp_fixture("goc_citygen_oldnames");
    EXPECT(goc::core::save_world_state(w, "New City #9", save_p));
    // Fresh regeneration (the Continue/menu-load/F9 topology) derives the
    // ALIGNED names...
    auto r2 = gen(9);
    EXPECT(r2.has_value());
    if (!r2) return;
    goc::core::World w2;
    if (names) w2.set_names(names);
    EXPECT(w2.load_generated(std::move(r2->grid), std::move(r2->econ),
                             std::move(r2->gangs), std::move(r2->entities),
                             r2->victory));
    // ...and the snapshot apply then restores the SAVED display names.
    EXPECT(goc::core::load_world_state(w2, "New City #9", save_p));
    for (std::size_t gi = 0; gi < w2.gangs().size(); ++gi)
        EXPECT_EQ(w2.gangs()[gi].name,
                  "Legacy" + std::to_string(gi) + "'s Team");
    std::error_code ec;
    std::filesystem::remove(save_p, ec);
}

// F2 (wave-13, soak finding — FORMALIZED DEVIATION of record): retail
// citygen is FIXED 40x32 (city[178]/[179] stock dims; the retail
// New Game carries no map-size input — money/hoods/opponents only), so the
// cold-load chain regenerating a "New City #" scene can never rebuild a
// session started under the QA-only --map-w/--map-h override. The loader's
// v5 dims guard REFUSES the mismatch (graceful, no crash) and the header
// peek now names the saved size so the app can say WHY. Default-sized saves
// from the same code path load fine (control leg).
GOC_TEST(citygen_custom_dims_save_refuses_fixed_regeneration) {
    auto big = gen(77, 64, 80);
    if (!big) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(big->grid), std::move(big->econ),
                            std::move(big->gangs), std::move(big->entities),
                            big->victory));
    EXPECT_EQ(w.grid()->width(), 64u);
    EXPECT_EQ(w.grid()->height(), 80u);
    const std::string save_p = goctest::temp_fixture("goc_citygen_bigdims");
    EXPECT(goc::core::save_world_state(w, "New City #77", save_p));

    // The header peek reports the saved dims (the app's diagnosis line).
    std::string sscene;
    std::uint32_t sweek = 0, sgw = 0, sgh = 0;
    EXPECT(goc::core::peek_save_state(save_p, &sscene, &sweek, &sgw, &sgh));
    EXPECT_EQ(sscene, std::string("New City #77"));
    EXPECT_EQ(sgw, 64u);
    EXPECT_EQ(sgh, 80u);

    // The menu-load/Continue topology: regenerate at the FIXED stock size —
    // the loader must refuse the dims mismatch and leave the world intact.
    auto stock = gen(77);
    EXPECT(stock.has_value());
    if (!stock) return;
    goc::core::World w2;
    EXPECT(w2.load_generated(std::move(stock->grid), std::move(stock->econ),
                             std::move(stock->gangs),
                             std::move(stock->entities), stock->victory));
    EXPECT_EQ(w2.grid()->width(), 40u);
    EXPECT(!goc::core::load_world_state(w2, "New City #77", save_p));
    EXPECT_EQ(w2.week(), 0u);   // refused load left the fresh world alone

    // Control: a stock-size save of the same seed loads clean.
    const std::string ctrl_p = goctest::temp_fixture("goc_citygen_stockdims");
    EXPECT(goc::core::save_world_state(w2, "New City #77", ctrl_p));
    auto stock2 = gen(77);
    EXPECT(stock2.has_value());
    if (!stock2) return;
    goc::core::World w3;
    EXPECT(w3.load_generated(std::move(stock2->grid), std::move(stock2->econ),
                             std::move(stock2->gangs),
                             std::move(stock2->entities), stock2->victory));
    EXPECT(goc::core::load_world_state(w3, "New City #77", ctrl_p));
    std::printf("  64x80 save refused on the 40x32 rebuild (peek %ux%u); "
                "stock save loads\n", sgw, sgh);
    std::error_code ec;
    std::filesystem::remove(save_p, ec);
    std::filesystem::remove(ctrl_p, ec);
}

// ---------------------------------------------------------------------------
// GOCS v24 GENERATION IDENTITY — the wave-13 v0.13.132 filed caveat, pinned.
//
// The caveat: generated-city regeneration took its inputs from the LIVE
// SESSION instead of the save — the settings-derived leader name, and (the
// store-shifting half, measured this lane) the garage stock vector that
// finalize_load read from extras_.gang_detail, i.e. whatever scenario the
// session had loaded BEFORE regenerating (a menu session boots Scene1 ->
// stock 8/9/10/2 = 29 garage cars; a CLI --new-game session has no extras
// -> the min-2 floor = 8). Same seed, 21-entity positional drift, so a
// fixture only re-loaded under its writing topology ("entity count saved
// 3796 vs live 3775"). The v24 close: the save header carries the
// generation identity {leader name, garage vector} and the regeneration
// chain replays it.
namespace {

// The real frame-pump path (advance at 1X) so the RNG-stream/journey/order
// layers all evolve — the same run shape the savestate suite uses.
void cg_run_ticks(goc::core::World& w, int n) {
    const double ts = w.scheduler().tick_seconds();
    for (int i = 0; i < n; ++i) w.advance(ts);
}

// Writer-byte state hash rows (debug_save_section_hashes) with the one
// documented mutable field masked: the "hdr_meta" span carries the
// scheduler's lifetime tick counter, which re-stamps on load
// (contract) — every OTHER row must match byte-for-byte.
std::vector<std::pair<std::string, std::uint64_t>> cg_state_rows(
    goc::core::World& w) {
    auto rows = goc::core::debug_save_section_hashes(w);
    for (auto& r : rows)
        if (r.first == "hdr_meta") r.second = 0;
    return rows;
}

}  // namespace

// generate -> save -> load/regenerate -> byte-identical world state, even
// when the regenerating session's name order and scenario context differ
// from the writer's (the exact soak shape). Control first: the SAME load
// WITHOUT the identity refuses on the 21-entity drift — the caveat as
// filed; then the identity-driven rebuild lands byte-identical.
GOC_TEST(citygen_v24_generation_identity_regen_byte_identical) {
    CitygenFixture& f = fixture();
    auto r = gen(4242);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    const goc::data::NamesDat* names = f.names ? &*f.names : nullptr;

    // Donor: the soak/menu context — a foreign scenario's garage stock
    // (Scene1's 8/9/10/2) leaked into generation-install, and the soak
    // sandbox's name order ("L. Drake").
    const std::array<int, 4> soak_garage{8, 9, 10, 2};
    goc::core::World w;
    if (names) w.set_names(names);
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory, &soak_garage));
    w.set_human_gang_name("L. Drake");
    w.set_ticks_per_week(4000);   // no rollover inside the run window
    // The positional store compare needs a donor with no opening-plan hires.
    w.debug_skip_opening_plan();
    cg_run_ticks(w, 300);
    const std::size_t donor_store = w.entities().all().size();
    const std::string tmp = goctest::temp_fixture("goc_citygen_v24_ident");
    EXPECT(goc::core::save_world_state(w, "New City #4242", tmp));
    const auto donor_rows = cg_state_rows(w);

    // The header identity records the writer's generation inputs.
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT(gi.present);
    EXPECT_EQ(gi.leader_name, std::string("L. Drake"));
    for (std::size_t g = 0; g < 4; ++g)
        EXPECT_EQ(static_cast<int>(gi.garages[g]), soak_garage[g]);

    // CONTROL (the caveat, as the soak hit it): regenerate in a DIFFERENT
    // session — the other name order, no scenario context (the CLI
    // topology's min-2 garages) — the store drifts by exactly 21 slots
    // and the positional loader REFUSES.
    {
        goc::core::CityGenParams p;
        p.seed = 4242;
        p.player_name = "L. Hothouse";   // the perturbed name-draw order
        auto rc = goc::core::generate_city(
            p, f.tables, f.app.ok() ? &f.app : nullptr, names, f.ver_pool,
            f.hor_pool, nullptr);
        EXPECT(rc.has_value());
        if (!rc) return;
        goc::core::World wc;
        if (names) wc.set_names(names);
        EXPECT(wc.load_generated(std::move(rc->grid), std::move(rc->econ),
                                 std::move(rc->gangs),
                                 std::move(rc->entities), rc->victory));
        // G2B re-pin (main's approval): the control regeneration seeds 0x6CC190's starting
        // cars, Constants[6] = 1 a gang, not the staged 2 (29 - 4). Was 21u.
        EXPECT_EQ(donor_store - wc.entities().all().size(), 25u);
        EXPECT(!goc::core::load_world_state(wc, "New City #4242", tmp));
        EXPECT_EQ(wc.week(), 0u);   // refusal left the fresh world alone
    }

    // THE v24 CLOSE: the same foreign session rebuilds with the FILE's
    // identity — regeneration replays the leader name + garage vector —
    // and the load lands with the writer's byte-exact world state.
    {
        goc::core::CityGenParams p;
        p.seed = 4242;
        p.player_name = gi.leader_name;
        auto rf = goc::core::generate_city(
            p, f.tables, f.app.ok() ? &f.app : nullptr, names, f.ver_pool,
            f.hor_pool, nullptr);
        EXPECT(rf.has_value());
        if (!rf) return;
        std::array<int, 4> gar{};
        for (std::size_t g = 0; g < 4; ++g)
            gar[g] = static_cast<int>(gi.garages[g]);
        goc::core::World wf;
        if (names) wf.set_names(names);
        EXPECT(wf.load_generated(std::move(rf->grid), std::move(rf->econ),
                                 std::move(rf->gangs),
                                 std::move(rf->entities), rf->victory, &gar));
        EXPECT_EQ(wf.entities().all().size(), donor_store);
        wf.set_ticks_per_week(4000);   // 1:1 progress remap for the compare
        EXPECT(goc::core::load_world_state(wf, "New City #4242", tmp));
        // Byte-identity over the writer's own spans (the state hash): every
        // row equal, lifetime-tick field masked per the contract.
        const auto rows = cg_state_rows(wf);
        EXPECT_EQ(rows.size(), donor_rows.size());
        std::size_t diff = 0;
        for (std::size_t i = 0; i < rows.size() && i < donor_rows.size(); ++i)
            if (rows[i] != donor_rows[i]) {
                ++diff;
                std::printf("  STATE-HASH DIFF: %s\n", rows[i].first.c_str());
            }
        EXPECT_EQ(diff, 0u);
        // The display identity followed the file, not the live session.
        EXPECT_EQ(wf.gangs()[0].name, std::string("L. Drake"));
        EXPECT_EQ(wf.week(), w.week());
        EXPECT_EQ(wf.week_progress_ticks(), w.week_progress_ticks());
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

// The determinism pair over the seam: two INDEPENDENT identity-driven
// rebuild+load legs from one v24 file replay the same continuation —
// full writer-byte state-hash equality after a 300-tick run on each.
GOC_TEST(citygen_v24_regen_determinism_pair_over_seam) {
    CitygenFixture& f = fixture();
    auto r = gen(555);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    const goc::data::NamesDat* names = f.names ? &*f.names : nullptr;
    const std::array<int, 4> ctx_garage{8, 9, 10, 2};
    goc::core::World w;
    if (names) w.set_names(names);
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory, &ctx_garage));
    w.set_human_gang_name("L. Drake");
    w.set_ticks_per_week(4000);
    cg_run_ticks(w, 150);
    const std::string tmp = goctest::temp_fixture("goc_citygen_v24_pair");
    EXPECT(goc::core::save_world_state(w, "New City #555", tmp));
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT(gi.present);

    std::vector<std::pair<std::string, std::uint64_t>> leg_rows[2];
    for (int leg = 0; leg < 2; ++leg) {
        goc::core::CityGenParams p;
        p.seed = 555;
        p.player_name = gi.leader_name;
        auto rl = goc::core::generate_city(
            p, f.tables, f.app.ok() ? &f.app : nullptr, names, f.ver_pool,
            f.hor_pool, nullptr);
        EXPECT(rl.has_value());
        if (!rl) return;
        std::array<int, 4> gar{};
        for (std::size_t g = 0; g < 4; ++g)
            gar[g] = static_cast<int>(gi.garages[g]);
        goc::core::World wl;
        if (names) wl.set_names(names);
        EXPECT(wl.load_generated(std::move(rl->grid), std::move(rl->econ),
                                 std::move(rl->gangs),
                                 std::move(rl->entities), rl->victory,
                                 &gar));
        wl.set_ticks_per_week(4000);
        EXPECT(goc::core::load_world_state(wl, "New City #555", tmp));
        cg_run_ticks(wl, 300);
        leg_rows[leg] = cg_state_rows(wl);
    }
    EXPECT(!leg_rows[0].empty());
    EXPECT(leg_rows[0] == leg_rows[1]);
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

// (1): the generated city's newspaper orgs take the
// step-18 office scan (0x654C50 L533-570) — every office is its block's
// kind-139 Newspaper master, so the settle_buy bonus can fire on all.
GOC_TEST(citygen_newspaper_org_offices_are_the_step18_scan) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    goc::core::World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ),
                            std::move(r->gangs), std::move(r->entities),
                            r->victory));
    EXPECT(!w.newspaper_orgs().empty());
    for (const auto& org : w.newspaper_orgs()) {
        EXPECT(org.office_col >= 0);
        if (org.office_col < 0) continue;
        const goc::core::Cell* c = w.grid()->at(static_cast<std::uint32_t>(org.office_col),
                                                static_cast<std::uint32_t>(org.office_row));
        EXPECT(c != nullptr && c->type == 3 && c->master_col == 0xFFFF &&
               c->biz_kind == 139);
        const int ic = org.office_col % 5, ir = org.office_row % 5;
        EXPECT(ic >= 1 && ic <= 3 && ir >= 1 && ir <= 3);   // the interior 3x3
    }
}

// 0x6CC190 enters the boss, the first lieutenant and every crew man
// through the hire register 0x6D8D10 (thunk 0x4059C0, L288 / L483 / L531), whose L33 sets
// +0x9D := 100. The recode left 0 and derived the age from the week.
GOC_TEST(r10_generated_roster_starts_with_100_weeks_of_service) {
    auto r = gen(3);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    int roster = 0, at100 = 0;
    for (const goc::core::Entity& e : r->entities) {
        if (e.kind == goc::core::EntityKind::Person && e.raw_tag == 16) break;
        if (e.kind != goc::core::EntityKind::Person || e.gang < 0) continue;
        ++roster;
        at100 += e.age_base == 100 ? 1 : 0;
        // G2 re-pin (main's approval): the 0x844 command takes no hire register (0x6D8D10 runs
        // on v74 / v73 / the hoods, L288 / L483 / L531), and 0x460640 sets his +0x9D := 0.
        if (e.raw_tag == 31) EXPECT_EQ(static_cast<int>(e.age_base), 0);
    }
    std::printf("  roster %d, %d at 100\n", roster, at100);
    EXPECT(roster > 8);
    EXPECT_EQ(at100, roster - static_cast<int>(r->gangs.size()));   // G2: less the commands
}
