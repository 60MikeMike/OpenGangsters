// P2 simulation-skeleton tests: fixed-step scheduler determinism + speed levels, and
// the World loading a stock scenario (grid parses) and advancing weeks.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/pal/palette.h"

#include "assets/tyl/tyl.h"
#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {
std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

GOC_TEST(scheduler_fixed_step_counts) {
    goc::core::Scheduler s(1000.0 / 30.0);  // 30 ms tick
    s.set_speed_level(0);                    // multiplier 1
    // 1 second of real time -> ~33 ticks at 30 ms.
    int total = 0;
    for (int i = 0; i < 100; ++i) total += s.pump(0.01);  // 100 x 10 ms = 1 s
    EXPECT(total >= 32 && total <= 34);
    EXPECT_EQ(s.tick_count(), static_cast<std::uint64_t>(total));
}

GOC_TEST(scheduler_speed_multiplier) {
    EXPECT_EQ(goc::core::Scheduler::speed_multiplier(0), 1);
    EXPECT_EQ(goc::core::Scheduler::speed_multiplier(4), 10);
    // Original speed model: fast-forward keeps the tick RATE constant and
    // scales TIME per tick (tick_count += multiplier). 0.1 s at a 10 ms tick
    // is 10 base ticks; at 10x they credit 100 scaled time units.
    goc::core::Scheduler s(100.0);  // 10 ms tick
    s.set_speed_level(4);            // 10x
    EXPECT_EQ(s.tick_scale(), 10);
    int n = 0;
    for (int i = 0; i < 10; ++i) n += s.pump(0.01);
    EXPECT(n >= 9 && n <= 11);                  // base ticks, NOT multiplied
    EXPECT(s.tick_count() >= 90u && s.tick_count() <= 110u);  // scaled units
}

GOC_TEST(scheduler_paused_runs_nothing) {
    goc::core::Scheduler s;
    s.set_paused(true);
    EXPECT_EQ(s.pump(1.0), 0);
}

GOC_TEST(world_loads_scene_and_advances_weeks) {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(dir / "Scene1.dat");
    if (!raw) { std::printf("  [skip] no Scene1.dat\n"); return; }
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);

    goc::core::World world;
    EXPECT(world.load(secs));
    if (!world.grid()) return;
    EXPECT_EQ(world.grid()->width(), 40u);
    EXPECT_EQ(world.grid()->height(), 32u);
    EXPECT_EQ(world.week(), 0u);

    // Gangs parsed from sections 6-9 (ground truth for Scene1).
    EXPECT_EQ(world.gangs().size(), 4u);
    if (world.gangs().size() == 4) {
        const auto& g = world.gangs();
        int humans = 0;
        for (const auto& gd : g) if (gd.human) ++humans;
        EXPECT_EQ(humans, 1);
        // Gang 3 = "A. Spitz", cash 30000, HQ (82,67) — byte-validated in the spec.
        EXPECT(g[3].cash == 30000);
        EXPECT(g[3].hq_col == 82 && g[3].hq_row == 67);
        std::printf("  gangs: g0 hq=(%d,%d) human=%d | g3 name=\"%s\" cash=%lld\n",
                    g[0].hq_col, g[0].hq_row, g[0].human ? 1 : 0,
                    g[3].name.c_str(), static_cast<long long>(g[3].cash));
    }
    // Victory objective (section 25) parsed into a sane range.
    EXPECT(world.victory().type >= 0 && world.victory().type <= 3);
    EXPECT(world.victory().economy_strength <= 2);

    // Section 5: exactly 4 building entities per stock scene + ambient civilians.
    std::size_t buildings = world.entities().count(goc::core::EntityKind::Building);
    std::size_t people = world.entities().count(goc::core::EntityKind::Person);
    EXPECT_EQ(buildings, 4u);
    EXPECT(people > 100u);  // ~1996 ambient civilian walkers in Scene1
    std::printf("  section5: %zu buildings, %zu civilians\n", buildings, people);

    // Drive past a week boundary at max speed and confirm the counter advances.
    // (Short-week override for runtime — the real default is 24000 units/week,
    // pinned by test_p2_scheduler; this check is structural.)
    world.scheduler().set_speed_level(4);  // 10x
    world.set_ticks_per_week(12000);
    for (int i = 0; i < 4000; ++i) world.advance(0.01);  // ~1333 ticks * 10 = 13333 units
    EXPECT(world.week() >= 1u);
    EXPECT(world.sim_ticks() > 0u);
}

GOC_TEST(iso_screen_to_cell_roundtrip) {
    // A synthetic grid isn't needed: verify the projection inverse is self-consistent
    // by mapping a fine cell to iso, then back through screen_to_cell at identity cam.
    // (Uses a real scene so the grid bounds are valid.)
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { std::printf("  [skip] no install\n"); return; }
    auto raw = read_file(dir / "Scene1.dat");
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : secs) if (s.id == 2) s2 = &s;
    auto grid = goc::core::CityGrid::from_section2(s2->data);
    EXPECT(grid.has_value());
    if (!grid) return;

    auto palp = fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal";
    auto pal = goc::assets::Palette::load_jasc(palp.string());
    if (!pal) { std::printf("  [skip] no palette\n"); return; }
    goc::assets::TileBank empty;      // screen_to_cell doesn't touch tiles
    goc::assets::LocationsDat notpl;  // ... nor templates
    goc::present::IsoView view(*grid, empty, notpl);

    goc::present::Framebuffer fb;
    fb.w = 800; fb.h = 600;
    goc::present::Camera cam;
    // Focus the camera on a known cell's diamond centre
    // (IsoView::cell_centre_view, retail 0x7380D0; it was anchor +
    // (48,16),
    // 48 px left of and 65 px below it).
    int tcol = 100, trow = 80;
    float sx = 0.0f, sy = 0.0f;
    goc::present::IsoView::cell_centre_view(tcol, trow, sx, sy);
    cam.pan(sx, sy);
    // Screen centre should map back to (tcol,trow) within a cell or two.
    int gc = -1, gr = -1;
    bool ok = view.screen_to_cell(fb.w * 0.5f, fb.h * 0.5f, fb, cam, gc, gr);
    EXPECT(ok);
    if (ok) {
        EXPECT(std::abs(gc - tcol) <= 1);
        EXPECT(std::abs(gr - trow) <= 1);
    }
}
