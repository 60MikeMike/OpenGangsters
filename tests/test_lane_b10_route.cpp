// (batch 2, 2026-11-04): the System A pedestrian router
// (core/move/ped_router.h: 0x564060 / 0x5642C0 / 0x563DB0 / 0x564850 /
// 0x5643A0 / 0x565120).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/move/ped_router.h"
#include "core/move/river_course.h"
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

std::optional<goc::core::World> world_of(const std::string& scene) {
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

}  // namespace

// --- the System A router (0x564060 / 0x5642C0 / 0x564850) ---------
namespace {

struct RouteFixture {
    std::optional<goc::core::World> w;
    goc::core::RiverCourse rc;
    bool ok = false;
};

RouteFixture route_fixture() {
    RouteFixture f;
    f.w = world_of("Scene1");
    if (!f.w || !f.w->grid()) return f;
    f.rc = goc::core::RiverCourse::from_grid(*f.w->grid());
    f.ok = true;
    return f;
}

// A run of n pavement cells along a row, all on one river bank.
bool pavement_run(const goc::core::PedRouter& r, const goc::core::CityGrid& g,
                  int n, int& col, int& row) {
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    for (int y = 2; y < fh - 2; ++y)
        for (int x = 2; x < fw - 2 - n; ++x) {
            bool ok = r.side(x, y) != 0;
            for (int k = 0; k < n && ok; ++k)
                ok = r.pavement(x + k, y) && r.side(x + k, y) == r.side(x, y);
            if (ok) { col = x; row = y; return true; }
        }
    return false;
}

}  // namespace

// A straight pavement run: the crawler walks back from T along x (the
// first-axis probe finds pavement behind T), reaches F level and done —
// one goal plus the degenerate L connector; the chain is the run itself.
GOC_TEST(sim1b_pavement_leg_straight_run) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 1u);
    int col = 0, row = 0;
    EXPECT(pavement_run(r, g, 7, col, row));
    EXPECT(r.route(col, row, col + 6, row, 0));
    const auto chain = r.cells(col, row);
    EXPECT_EQ(chain.size(), 6u);
    for (std::size_t k = 0; k < chain.size(); ++k) {
        EXPECT_EQ(static_cast<int>(chain[k] & 0xFFFF), col + 1 + static_cast<int>(k));
        EXPECT_EQ(static_cast<int>(chain[k] >> 16), row);
    }
}

// The crawler's step test is 0x606700(a6): every interior cell of a
// same-bank route is a type-0 cell with shape <= 0x36 and the pavement or
// (a6 = 0) the road-net bit; with a6 = 1 the pavement bit alone. The
// chain is 4-connected and ends on T.
GOC_TEST(sim1b_route_cells_pass_the_step_test) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 7u);
    int c0 = 0, r0 = 0;
    EXPECT(pavement_run(r, g, 2, c0, r0));
    int c1 = -1, r1 = -1;
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    for (int y = r0 + 8; y < fh - 2 && c1 < 0; ++y)
        for (int x = c0 + 8; x < fw - 2 && c1 < 0; ++x)
            if (r.pavement(x, y) && r.side(x, y) == r.side(c0, r0)) { c1 = x; r1 = y; }
    EXPECT(c1 >= 0);
    if (c1 < 0) return;
    int routed = 0;
    for (int a6 = 0; a6 <= 1; ++a6) {
        if (!r.route(c0, r0, c1, r1, a6)) continue;
        ++routed;
        const auto chain = r.cells(c0, r0);
        EXPECT(!chain.empty());
        if (chain.empty()) continue;
        int px = c0, py = r0;
        bool ok = true;
        for (std::size_t k = 0; k < chain.size(); ++k) {
            const int x = static_cast<int>(chain[k] & 0xFFFF);
            const int y = static_cast<int>(chain[k] >> 16);
            ok = ok && std::abs(x - px) + std::abs(y - py) == 1;
            if (k + 1 < chain.size()) ok = ok && r.crossable(x, y, a6);
            px = x;
            py = y;
        }
        EXPECT(ok);
        EXPECT_EQ(px, c1);
        EXPECT_EQ(py, r1);
    }
    EXPECT(routed >= 1);
}

// 0x5643A0: the bridge waypoint is cell(5c or 5c + 4, 5r + 2) on a straight
// column whose block at the river row is content 37.
GOC_TEST(sim1b_bridge_waypoint) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    RouteFixture f = route_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    const auto& g = *f.w->grid();
    goc::core::PedRouter r(g, f.rc, 3u);
    int mx = 0, my = 0;
    if (!r.find_bridge(0, 10, 0, mx, my)) {
        std::printf("  (skipped: no river bridge in Scene1)\n");
        return;
    }
    const int bc = (mx % 5 == 4 ? mx - 4 : mx) / 5;
    const int br = f.rc.row[static_cast<std::size_t>(bc)];
    EXPECT_EQ(my, 5 * br + 2);
    EXPECT_EQ(static_cast<int>(g.block_zone(static_cast<std::size_t>(br) * g.width() +
                                            static_cast<std::size_t>(bc))),
              37);
}
