// (2026-11-15): the remainder.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

bool s29_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s29_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// remainder: a task handler appends every order its rules give
// (0x73F0F0's site waves, L169-L263 / L480-L531: one per known site up to 27); the
// binding mans what it can. The staged crew budget (free men / 2 + 1) was the
// recode's. g1 with six men: its Bomb wave holds an order for every known site.
GOC_TEST(s29_ai21_a_site_wave_plants_past_the_crew) {
    if (!s29_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s29_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    int kept = 0;
    auto& all = const_cast<std::vector<Entity>&>(w->entities().all());
    for (Entity& e : all) {
        if (e.kind != EntityKind::Person || e.gang != 1 || !e.on_map()) continue;
        if (++kept > 6) e.custody = true;
    }
    // g2 runs twelve more shops, all of them known to g1, and runs for mayor
    // (0x73F0F0 L272's arm; rng % 3 == 2 bombs every known site).
    const std::size_t target = 2;
    int given = 0;
    for (Cell& c : const_cast<CityGrid*>(w->grid())->cells_mutable()) {
        c.known_mask |= 2;
        if (given < 12 && c.type == 3 && c.is_business() && c.runner_gang < 0 &&
            c.master_col == 0xFFFF && c.master_row == 0xFFFF && (c.fine_col % 5) != 0 &&
            (c.fine_row % 5) != 0 && (c.fine_col % 5) != 4 && (c.fine_row % 5) != 4) {
            c.runner_gang = 2;
            ++given;
        }
    }
    w->debug_rebuild_intel(1, target);
    std::size_t sites = w->intel(1, target).legal.size() + w->intel(1, target).illegal.size();
    if (sites > 27) sites = 27;
    w->politics().campaigning[target] = true;
    int waves = 0;
    for (int run = 0; run < 48; ++run) {
        int bombs = 0;
        for (const auto& n : w->debug_plan_attack(1, target, 59))
            if (n.kind == OrderKind::BombBusiness) ++bombs;
        if (bombs == 0) continue;
        ++waves;
        if (waves == 1)
            std::printf("  g1, six men, on g2 with %zu known sites: a Bomb wave of %d\n", sites, bombs);
        EXPECT_EQ(static_cast<std::size_t>(bombs), sites);
    }
    EXPECT(sites > 4);
    EXPECT(waves > 0);
}
