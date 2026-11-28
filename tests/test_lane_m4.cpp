// (wave 41, 2026-11-22): LONG-ROUTE-B - the end snap of the person route 0x564060
// (0x4083F0 = 0x608140, with 0x608090 / 0x608B00 / 0x609060), its short hop (0x60C3C0) and
// its flagged connector legs (0x565120 a5 = 1, which 0x565F00 / 0x562990 do not roll), for
// every directed walk through PedRouter::route (.5 / M4).
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/movement.h"
#include "core/move/ped_router.h"
#include "core/move/river_course.h"
#include "core/move/walk_quads.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::PedPos;
using goc::core::PedRouter;

namespace {

bool m4_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> m4_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

const Cell* m4_cell(const CityGrid& g, int x, int y) {
    if (x < 0 || y < 0) return nullptr;
    return g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
}

// 0x609060: a street cell (vt+0x20 == 0) with +0x28 bit 0, shape != 54 and a walkable
// quadrant in the city+4640 plane.
bool m4_lane_cell(const CityGrid& g, int x, int y) {
    const Cell* c = m4_cell(g, x, y);
    return c && c->type == 0 && (c->attr & 1u) != 0 && c->shape != 54 &&
           goc::core::stock_quad_walkable(c->shape);
}

// 0x606450 on a Pos6.
bool m4_quad(const CityGrid& g, int x, int y, int sx, int sy) {
    const Cell* c = m4_cell(g, x, y);
    if (!c || c->type != 0 || c->shape >= goc::core::kWalkQuadShapes) return false;
    return ((goc::core::kStockQuadRows[c->shape] >> (2 * (sx / 48) + sy / 48)) & 1u) != 0;
}

// A sub pair on a walkable quadrant of (x, y), or false.
bool m4_quad_sub(const CityGrid& g, int x, int y, int& sx, int& sy) {
    for (int qx = 0; qx < 2; ++qx)
        for (int qy = 0; qy < 2; ++qy)
            if (m4_quad(g, x, y, 24 + 48 * qx, 24 + 48 * qy)) {
                sx = 24 + 48 * qx;
                sy = 24 + 48 * qy;
                return true;
            }
    return false;
}

// 0x608B00's ring order round (x, y): the axis points, then per v3 < r the eight points of
// the ring's sides, then the corners; the first 0x609060 cell.
bool m4_ring(const CityGrid& g, int x, int y, int& ox, int& oy) {
    const auto hit = [&](int c, int r) {
        if (!m4_lane_cell(g, c, r)) return false;
        ox = c;
        oy = r;
        return true;
    };
    for (int v = 0; v < 400; ++v) {
        if (hit(x, y + v) || hit(x, y - v) || hit(x + v, y) || hit(x - v, y)) return true;
        for (int t = 1; t < v; ++t)
            if (hit(x + t, y + v) || hit(x + t, y - v) || hit(x - t, y + v) || hit(x - t, y - v) ||
                hit(x + v, y + t) || hit(x + v, y - t) || hit(x - v, y + t) || hit(x - v, y - t))
                return true;
        if (hit(x + v, y + v) || hit(x + v, y - v) || hit(x - v, y + v) || hit(x - v, y - v))
            return true;
    }
    return false;
}

struct M4Fixture {
    std::optional<goc::core::World> w;
    goc::core::RiverCourse rc;
    bool ok = false;
};

M4Fixture m4_fixture() {
    M4Fixture f;
    f.w = m4_world("Scene1");
    if (!f.w || !f.w->grid()) return f;
    f.rc = goc::core::RiverCourse::from_grid(*f.w->grid());
    f.ok = true;
    return f;
}

// The walk-order goals (the last pushed walks first).
std::vector<goc::core::PedGoal> m4_walk(const PedRouter& r) {
    return std::vector<goc::core::PedGoal>(r.goals().rbegin(), r.goals().rend());
}

// A destination off its quadrant on a shape-0 (x+ lane) pavement cell: (72, 48) is quadrant
// (1, 1), which shape 0's row (3) does not have. `far` asks for a start beyond the short hop
// (6+ cells east of the anchor), else within it (1-4 cells, the box all street cells).
struct M4Case {
    int dx = 0, dy = 0;   // the destination cell
    int ex = 0;           // 0x608140's anchor column (the first 0x609060 cell east, same row)
    int sx = 0, sy = 0, ssx = 0, ssy = 0;   // the start Pos6 (on a walkable quadrant)
    bool ok = false;
};

M4Case m4_case(const CityGrid& g, const PedRouter& r, bool far) {
    M4Case k;
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    for (int y = 3; y < fh - 3 && !k.ok; ++y)
        for (int x = 3; x < fw - 12 && !k.ok; ++x) {
            const Cell* c = m4_cell(g, x, y);
            if (!c || c->type != 0 || (c->attr & 1u) == 0 || c->shape != 0) continue;
            if (r.side(x, y) == 0) continue;
            int ex = x + 1;
            while (ex < x + 8 && !m4_lane_cell(g, ex, y)) ++ex;
            if (ex >= x + 8 || r.side(ex, y) != r.side(x, y)) continue;
            // The start: east of the anchor on its row band, on a walkable quadrant.
            const int lo = far ? ex + 6 : x + 1, hi = far ? ex + 9 : x + 4;
            for (int sx = lo; sx <= hi && !k.ok; ++sx)
                for (int sy = y - (far ? 3 : 0); sy <= y + (far ? 3 : 2) && !k.ok; ++sy) {
                    if (sx == x && sy == y) continue;
                    if (!r.pavement(sx, sy) || r.side(sx, sy) != r.side(x, y)) continue;
                    int qsx = 0, qsy = 0;
                    if (!m4_quad_sub(g, sx, sy, qsx, qsy)) continue;
                    if (!far) {
                        bool box = true;
                        for (int bx = x; bx <= sx && box; ++bx)
                            for (int by = std::min(y, sy); by <= std::max(y, sy) && box; ++by) {
                                const Cell* b = m4_cell(g, bx, by);
                                box = b && b->type == 0 && b->shape <= 0x36;
                            }
                        if (!box) continue;
                    }
                    k.dx = x;
                    k.dy = y;
                    k.ex = ex;
                    k.sx = sx;
                    k.sy = sy;
                    k.ssx = qsx;
                    k.ssy = qsy;
                    k.ok = true;
                }
        }
    return k;
}

}  // namespace

// 0x564060 (00564060.txt:79-82): the destination copy off its walkable quadrant (0x606450
// false) is snapped by 0x4083F0 = 0x608140 towards the start (`push esi`): on a shape-0 cell
// with the start east of it (v3 = 1) the copy walks east a cell at a time to the first
// 0x609060 cell and 0x607E80 snaps it there, so the street route ends on that anchor and the
// flag-1 connector 0x565120 walks from it to the destination. The old port snapped inside the
// destination cell (0x607E80 alone), so no goal ended on the anchor.
GOC_TEST(m4_off_quadrant_dest_snaps_along_the_lane_to_the_anchor) {
    if (!m4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    M4Fixture f = m4_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    PedRouter r(g, f.rc, 11u);
    const M4Case k = m4_case(g, r, true);
    EXPECT(k.ok);
    if (!k.ok) return;
    const bool routed = r.route(PedPos{k.sx, k.sy, k.ssx, k.ssy}, PedPos{k.dx, k.dy, 72, 48}, 0);
    EXPECT(routed);
    if (!routed) return;
    const auto walk = m4_walk(r);
    // The street route ends on the anchor and the connector's goals walk from it: one goal ends
    // on the destination cell (the connector's x goal), the goal before it on the anchor's cell.
    // The in-cell snap ended the street route inside the destination cell as well.
    int on_dest = 0;
    for (const auto& gl : walk)
        if (gl.x == k.dx && gl.y == k.dy) ++on_dest;
    const bool on_anchor = walk.size() >= 2u && walk[walk.size() - 2].x == k.ex &&
                           walk[walk.size() - 2].y == k.dy;
    std::printf("  dest (%d,%d) sub (72,48), anchor (%d,%d), start (%d,%d) sub (%d,%d): %zu goals,"
                " last (%d,%d) sub (%d,%d)\n",
                k.dx, k.dy, k.ex, k.dy, k.sx, k.sy, k.ssx, k.ssy, walk.size(),
                walk.empty() ? -1 : walk.back().x, walk.empty() ? -1 : walk.back().y,
                walk.empty() ? -1 : walk.back().sx, walk.empty() ? -1 : walk.back().sy);
    EXPECT(on_anchor);
    EXPECT_EQ(on_dest, 1);
    EXPECT(!walk.empty());
    if (walk.empty()) return;
    EXPECT_EQ(walk.back().x, k.dx);
    EXPECT_EQ(walk.back().y, k.dy);
    EXPECT_EQ(walk.back().sx, 72);
    EXPECT_EQ(walk.back().sy, 48);
}

// 0x564060 (00564060.txt:84-92): with neither end in a building, one end snapped, both deltas
// under 480 px and 0x60C3C0 holding (every cell of the box between the two ends a street cell
// of shape <= 0x36), the route is one 0x565120 from the start to the destination (flag 0): at
// most two goals, an L. The old port always took the anchor's connector and the street route.
GOC_TEST(m4_short_hop_is_one_leg_across) {
    if (!m4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    M4Fixture f = m4_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    PedRouter r(g, f.rc, 5u);
    const M4Case k = m4_case(g, r, false);
    EXPECT(k.ok);
    if (!k.ok) return;
    const bool routed = r.route(PedPos{k.sx, k.sy, k.ssx, k.ssy}, PedPos{k.dx, k.dy, 72, 48}, 0);
    EXPECT(routed);
    if (!routed) return;
    const auto walk = m4_walk(r);
    std::printf("  start (%d,%d) sub (%d,%d) -> dest (%d,%d) sub (72,48): %zu goals\n", k.sx, k.sy,
                k.ssx, k.ssy, k.dx, k.dy, walk.size());
    EXPECT(!walk.empty());
    EXPECT(walk.size() <= 2u);
    if (walk.empty()) return;
    EXPECT_EQ(walk.back().x, k.dx);
    EXPECT_EQ(walk.back().y, k.dy);
    EXPECT_EQ(walk.back().sx, 72);
    EXPECT_EQ(walk.back().sy, 48);
    if (walk.size() == 2u) {
        // The corner is level with one end on each axis: (start x, dest y) or (dest x, start y).
        const auto& c = walk.front();
        const bool y_first = c.x == k.sx && c.y == k.dy && c.dx == 0;
        const bool x_first = c.x == k.dx && c.y == k.sy && c.dy == 0;
        EXPECT(y_first || x_first);
    }
}

// 0x608140's default arm (and a building / null cell): 0x608B00's square spiral from the copy,
// axis points first, then the ring's sides, then the corners, to the first 0x609060 cell, which
// 0x607E80 snaps from sub (48, 48). A destination on a ground cell (shape >= 0x37, no walkable
// quadrant) therefore routes to the nearest lane cell in that order; the old port left such an
// end where it was (0x607E80 does nothing off a pavement cell).
GOC_TEST(m4_off_quadrant_dest_on_a_ground_cell_spirals_to_a_lane_cell) {
    if (!m4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    M4Fixture f = m4_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    PedRouter r(g, f.rc, 3u);
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    int found = 0, checked = 0;
    for (int y = 3; y < fh - 3 && checked < 4; ++y)
        for (int x = 3; x < fw - 3 && checked < 4; ++x) {
            const Cell* c = m4_cell(g, x, y);
            if (!c || c->type != 0 || c->shape < 0x37 || c->shape > 0x43) continue;
            if (r.side(x, y) == 0) continue;
            int ex = 0, ey = 0;
            if (!m4_ring(g, x, y, ex, ey) || (ex == x && ey == y)) continue;
            if (r.side(ex, ey) != r.side(x, y)) continue;
            // A start 7+ cells away on the same bank, on a walkable quadrant.
            int sx = -1, sy = -1, ssx = 0, ssy = 0;
            for (int d = 7; d < 14 && sx < 0; ++d)
                for (const int cand : {x + d, x - d})
                    if (sx < 0 && r.pavement(cand, y) && r.side(cand, y) == r.side(x, y) &&
                        m4_quad_sub(g, cand, y, ssx, ssy)) {
                        sx = cand;
                        sy = y;
                    }
            if (sx < 0) continue;
            PedRouter rr(g, f.rc, 3u);
            if (!rr.route(PedPos{sx, sy, ssx, ssy}, PedPos{x, y, 48, 48}, 0)) continue;
            ++checked;
            const auto walk = m4_walk(rr);
            bool via = false;
            for (const auto& gl : walk)
                if (gl.x == ex && gl.y == ey) via = true;
            std::printf("  ground (%d,%d) shape %u: ring anchor (%d,%d), start (%d,%d): %zu goals, "
                        "via the anchor %d\n",
                        x, y, static_cast<unsigned>(c->shape), ex, ey, sx, sy, walk.size(),
                        via ? 1 : 0);
            if (via && !walk.empty() && walk.back().x == x && walk.back().y == y) ++found;
        }
    EXPECT(checked > 0);
    EXPECT_EQ(found, checked);
}

// 0x565120 (00565120.txt @0x5651A7-@0x5652AF): with the destination on a walkable quadrant and
// the start off its own (0x606450 true / false) the axis comes from the start's block kind
// (block +100): '"' / ')' walk y first (v6 = 1: the x goal pushed first), '#' / '%' x first;
// the other way round with the start walkable and the destination not. The old port took
// |dy| <= |dx| for every leg. New API (PedRouter::leg): this does not build at base.
GOC_TEST(m4_leg_axis_follows_the_start_block_kind_on_a_mixed_leg) {
    if (!m4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    M4Fixture f = m4_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    PedRouter r(g, f.rc, 9u);
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    int checked = 0;
    for (int y = 3; y < fh - 6 && checked < 6; ++y)
        for (int x = 3; x < fw - 6 && checked < 6; ++x) {
            const Cell* c = m4_cell(g, x, y);
            if (!c || c->type != 0) continue;
            const int kind = r.block_kind(x, y);
            if (kind != '"' && kind != ')' && kind != '#' && kind != '%') continue;
            // The start off its quadrant (row 0 shapes have none), the destination on a walkable
            // quadrant two cells away on the axis the default rule would not walk first.
            PedPos from{x, y, 48, 48};
            if (r.quad_walkable(from)) continue;
            const bool y_rule = kind == '"' || kind == ')';   // v6 = 1
            // Default rule v6 = |dy| <= |dx|; put the destination so it says the opposite.
            const int tx = y_rule ? x : x + 3, ty = y_rule ? y + 3 : y;
            int tsx = 0, tsy = 0;
            if (!m4_quad_sub(g, tx, ty, tsx, tsy)) continue;
            const PedPos to{tx, ty, tsx, tsy};
            const int ddx = 96 * (to.x - from.x) + to.sx - from.sx;
            const int ddy = 96 * (to.y - from.y) + to.sy - from.sy;
            if (ddx == 0 || ddy == 0) continue;
            if ((std::abs(ddy) <= std::abs(ddx)) == y_rule) continue;
            const auto legs = r.leg(from, to, true);
            EXPECT_EQ(legs.size(), 2u);
            if (legs.size() != 2u) continue;
            ++checked;
            // v6: the x goal (ending at `to`) pushed first, so the y goal walks first.
            EXPECT_EQ(legs[0].dx != 0, y_rule);
            EXPECT_EQ(legs[0].x, to.x);
            EXPECT_EQ(legs[0].y, to.y);
            EXPECT(legs[0].flag && legs[1].flag);
            std::printf("  (%d,%d) kind '%c' -> (%d,%d): %s first\n", x, y, kind, tx, ty,
                        y_rule ? "y" : "x");
        }
    if (checked == 0) std::printf("  (no kind 34 / 35 / 37 / 41 block with a street cell)\n");
    EXPECT(checked > 0);
}

// 0x565F00 (00565F00.txt): a flagged goal that is first, or follows an unflagged one, is
// replaced by 0x565120 from the point before it to its end (flag 1), a flagged goal after a
// flagged one is left as it is (0x562990 returns at once on +4 bit 0), and only the unflagged
// goals take 0x562990's rolls (two draws a try). New API: this does not build at base.
GOC_TEST(m4_lane_chain_remakes_flagged_goals_and_rolls_the_rest) {
    using goc::core::MovementSystem;
    struct CountRng final : goc::core::IRng {
        std::uint32_t draws = 0;
        std::uint32_t next_u32() override {
            ++draws;
            return 0;   // rand % 2 = 0 (down), rand % 4 = 0: a roll of 0 that holds at once
        }
        void seed(std::uint32_t) override {}
    } rng;
    std::vector<MovementSystem::WorldGoal> l;
    l.push_back({300, 100, 1, 0, false, true});    // flagged, first: re-made from (100, 100)
    l.push_back({300, 400, 0, 1, false, true});    // flagged after flagged: kept
    l.push_back({600, 400, 1, 0, false, false});   // unflagged: rolled
    int calls = 0, fx = -1, fy = -1;
    const auto leg = [&](int px, int py, int x, int y) {
        ++calls;
        fx = px;
        fy = py;
        std::vector<MovementSystem::WorldGoal> s;
        s.push_back({x, py, x > px ? 1 : -1, 0, false, false});
        if (y != py) s.push_back({x, y, 0, y > py ? 1 : -1, false, false});
        return s;
    };
    const auto quad = [](int, int) { return true; };
    const auto k = MovementSystem::lane_chain(100, 100, l, rng, quad, leg);
    std::printf("  %d leg calls from (%d,%d), %u draws, %zu goals\n", calls, fx, fy, rng.draws,
                k.size());
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(fx, 100);
    EXPECT_EQ(fy, 100);
    EXPECT_EQ(rng.draws, 2u);   // one try for the one unflagged goal
    EXPECT(!k.empty());
    if (k.empty()) return;
    EXPECT_EQ(k.back().x, 600);
    EXPECT_EQ(k.back().y, 400);
    EXPECT(!k.back().flag);
    // The flagged goal after the flagged one keeps its end column (0x563670's cut may move its
    // end byte along its own axis) and its flag.
    bool kept = false;
    for (const auto& q : k)
        if (q.x == 300 && q.gy == 1 && q.flag) kept = true;
    EXPECT(kept);
}

// 0x608140's block-kind arm (@0x6088F1-@0x6089E6): a copy on a shape 0x25..0x27 / 0x2A..0x36
// cell reads its block's kind (block +100): '"' / ')' walk y (v11, or + when level), '#' / '%'
// walk x (v3, or +), '$' both; the copy lands on the first 0x609060 cell that way. New API
// (PedRouter::snap): this does not build at base.
GOC_TEST(m4_snap_block_kind_arm_walks_the_kind_axis) {
    if (!m4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    M4Fixture f = m4_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    PedRouter r(g, f.rc, 4u);
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    int checked = 0;
    for (int y = 3; y < fh - 3 && checked < 8; ++y)
        for (int x = 3; x < fw - 3 && checked < 8; ++x) {
            const Cell* c = m4_cell(g, x, y);
            if (!c || c->type != 0) continue;
            const bool in_arm = (c->shape >= 0x25 && c->shape <= 0x27) ||
                                (c->shape >= 0x2A && c->shape <= 0x36);
            if (!in_arm) continue;
            const int kind = r.block_kind(x, y);
            int dx = 0, dy = 0;
            if (kind == '"' || kind == ')') dy = 1;
            else if (kind == '#' || kind == '%') dx = 1;
            else if (kind == '$') dx = dy = 1;
            else continue;
            // The other end down-right of the copy: v3 = v11 = 1.
            PedPos p{x, y, 48, 48};
            const PedPos o{x + 20, y + 20, 48, 48};
            int ex = x + dx, ey = y + dy;
            while (ex < 200 && ey < 160 && !m4_lane_cell(g, ex, ey)) {
                ex += dx;
                ey += dy;
            }
            if (ex >= 200 || ey >= 160) continue;
            r.snap(p, o);
            ++checked;
            EXPECT_EQ(p.x, ex);
            EXPECT_EQ(p.y, ey);
            EXPECT(m4_quad(g, p.x, p.y, p.sx, p.sy));
            std::printf("  (%d,%d) shape %u kind '%c' -> (%d,%d) sub (%d,%d)\n", x, y,
                        static_cast<unsigned>(c->shape), kind, p.x, p.y, p.sx, p.sy);
        }
    if (checked == 0) std::printf("  (no block-kind cell in Scene1)\n");
    EXPECT(checked > 0);
}
