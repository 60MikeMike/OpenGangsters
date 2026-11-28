// Fire-system tests (17 §4.13/§4.14): the projectile
// fuse table, the shared cell violence event formulas, weekly footprint
// spread determinism, ruins conversion, the state-3 completion appearance
// re-roll (0x726670 port over the real locations.dat registry), and the
// before/after frame dumps for the visual verification.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/economy/lot_churn.h"
#include "core/fire/appearance_gen.h"
#include "core/fire/fire_system.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"
#include "util/png.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::optional<goc::core::AppearanceRegistry> locations_registry() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Graphics" / "Map Graphics" /
                        "locations.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return goc::core::AppearanceRegistry::parse_locations(bytes);
}

// A 3..5-level master business cell (the re-roll body guard window).
goc::core::Cell* find_tall_master(goc::core::World& w, int min_lv = 3,
                                  bool gang_run = false) {
    for (auto& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.levels.size() < static_cast<std::size_t>(min_lv) ||
            c.levels.size() > 5)
            continue;
        if (c.works_weeks > 0) continue;
        if (gang_run && c.runner_gang < 0) continue;
        if (!gang_run && c.runner_gang >= 0) continue;
        return &c;
    }
    return nullptr;
}

goc::core::FireContext fire_ctx(goc::core::World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

}  // namespace

// ---- registry + 0x726670 re-roll -------------------------------------------

GOC_TEST(fire_registry_parses_locations_dat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto reg = locations_registry();
    EXPECT(reg.has_value());
    if (!reg) return;
    // Probe ground truth (probe_rec20_rec24.py): 308 templates, 18 groups,
    // LUT A = [541..544], LUT B = [545..548], base_tile == index identity.
    EXPECT_EQ(reg->templates.size(), 308u);
    EXPECT_EQ(reg->groups.size(), 18u);
    EXPECT_EQ(reg->lut_a.size(), 4u);
    EXPECT_EQ(reg->lut_b.size(), 4u);
    if (reg->lut_a.size() == 4) {
        EXPECT_EQ(reg->lut_a[0], 541);
        EXPECT_EQ(reg->lut_a[3], 544);
    }
    if (reg->lut_b.size() == 4) {
        EXPECT_EQ(reg->lut_b[0], 545);
        EXPECT_EQ(reg->lut_b[3], 548);
    }
    int identity = 0;
    for (std::size_t i = 0; i < reg->templates.size(); ++i)
        if (reg->templates[i].base == i) ++identity;
    EXPECT_EQ(identity, 308);
    // Terraced strip check from the probe: templates 212..244 carry
    // variant group 4 = {tab0=[357], tab2=[358]}.
    if (reg->templates.size() > 212 && reg->groups.size() > 4) {
        EXPECT(!reg->templates[212].variants.empty());
        if (!reg->templates[212].variants.empty())
            EXPECT_EQ(reg->templates[212].variants[0], 4);
        EXPECT_EQ(reg->groups[4].tab0.size(), 1u);
        if (!reg->groups[4].tab0.empty()) EXPECT_EQ(reg->groups[4].tab0[0], 357);
        if (!reg->groups[4].tab2.empty()) EXPECT_EQ(reg->groups[4].tab2[0], 358);
    }
}

GOC_TEST(fire_regen_level_stack_rules) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto reg = locations_registry();
    auto ctx = scene1();
    EXPECT(reg.has_value() && ctx != nullptr);
    if (!reg || !ctx) return;

    goc::core::Cell* c = find_tall_master(ctx->w, 3, false);
    EXPECT(c != nullptr);
    if (!c) return;
    const auto before = c->levels;
    const std::size_t n = before.size();

    // State != 3: mask cleared, zero RNG spend, stack untouched.
    c->tile_skip_mask = 0x1F;
    goc::core::DefaultRng rng_idle(42);
    EXPECT(!goc::core::regen_level_stack(*c, 2, *reg, rng_idle));
    EXPECT_EQ(static_cast<int>(c->tile_skip_mask), 0);
    EXPECT(c->levels == before);

    // State 3: full body re-roll reusing the level count.
    goc::core::DefaultRng rng_a(1234);
    const bool rolled = goc::core::regen_level_stack(*c, 3, *reg, rng_a);
    EXPECT(rolled);
    EXPECT_EQ(c->levels.size(), n);
    // Ground keeps the template base; lifts follow 0, 2i, .., 2n-2.
    EXPECT_EQ(c->level_lifts[0], 0);
    for (std::size_t i = 1; i + 1 < n; ++i)
        EXPECT_EQ(static_cast<int>(c->level_lifts[i]), static_cast<int>(2 * i));
    EXPECT_EQ(static_cast<int>(c->level_lifts[n - 1]), static_cast<int>(2 * n - 2));
    // defLo/defHi drawn from the LUT pools with index 0 unreachable.
    bool lo_ok = false, hi_ok = false;
    for (std::size_t k = 1; k < reg->lut_a.size(); ++k)
        if (c->def_tile_lo == reg->lut_a[k]) lo_ok = true;
    for (std::size_t k = 1; k < reg->lut_b.size(); ++k)
        if (c->def_tile_hi == reg->lut_b[k]) hi_ok = true;
    EXPECT(lo_ok);
    EXPECT(hi_ok);

    // Determinism: the same seed reproduces the same stack.
    auto rolled_levels = c->levels;
    c->levels = before;
    c->level_lifts.assign(n, 0);
    goc::core::DefaultRng rng_b(1234);
    EXPECT(goc::core::regen_level_stack(*c, 3, *reg, rng_b));
    EXPECT(c->levels == rolled_levels);
    std::printf("  re-roll: n=%zu levels [%u %u %u ...] -> [%u %u %u ...]\n", n,
                before[0], before[1], before[2], c->levels[0], c->levels[1],
                c->levels[2]);
}

// ---- projectile layer --------------------------------------------------------

GOC_TEST(fire_projectile_fuse_table) {
    goc::core::FireSystem fire;
    goc::core::DefaultRng rng(7);
    fire.spawn_projectile(3, 10, 10, 1, rng);   // planted bomb
    fire.spawn_projectile(0, 11, 10, 1, rng);   // molotov
    fire.spawn_projectile(1, 12, 10, 1, rng);   // incendiary
    EXPECT_EQ(fire.projectiles().size(), 3u);
    for (const auto& p : fire.projectiles()) {
        EXPECT_EQ(p.fuse, 166);
        EXPECT_EQ(p.elapsed, 0);
        EXPECT(p.armed);
        EXPECT_EQ(p.vel_x, 0);   // untargeted: at rest
        EXPECT_EQ(p.vel_y, 0);
        EXPECT_EQ(p.frame, 0);
    }
    // RE-PIN (the old table gave the incendiary record 11): 0x721AC0's
    // untargeted branch sets +0x0C for kinds 0/2/3 only (@0x721C5D..0x721C87
    // — no case for 1), so kind 1 keeps the root ctor's 0 (0x712580).
    EXPECT_EQ(fire.projectiles()[0].sprite, 11);
    EXPECT_EQ(fire.projectiles()[1].sprite, 10);
    EXPECT_EQ(fire.projectiles()[2].sprite, 0);
    // Scatter bomblets (RE-PIN to the ctor's RNG walk 0x205..0x20A:
    // the jitter is +-(rand%15) per axis = 34..62, not a uniform +-15; T is
    // rand%25+20; the start frame rand % the 8-frame row).
    for (int k = 0; k < 64; ++k) fire.spawn_projectile(2, 10, 10, 1, rng);
    int lo = 1 << 30, hi = 0;
    for (const auto& p : fire.projectiles()) {
        if (p.kind != 2) continue;
        EXPECT(!p.armed);
        EXPECT_EQ(p.sprite, 12);
        EXPECT(p.fuse >= 20 && p.fuse <= 44);
        lo = p.fuse < lo ? p.fuse : lo;
        hi = p.fuse > hi ? p.fuse : hi;
        EXPECT(p.sub_x >= 34 && p.sub_x <= 62);
        EXPECT(p.sub_y >= 34 && p.sub_y <= 62);
        EXPECT(p.frame < 8);
    }
    std::printf("  scatter fuse spread over 64 rolls: %d..%d\n", lo, hi);
    EXPECT(hi > lo);   // the %25 spread is exercised
}

// The frame-count table the 0x721DD0 wrap reads is the shipped
// furniture bank's own (records 0/10/11/12 — every detail x facing), and
// anything off those rows reads the 1-part guard.
GOC_TEST(fire_projectile_frame_counts_match_the_bank) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto pal =
        goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(),
        *pal);
    EXPECT(bank.has_value());
    if (!bank) return;
    int rows = 0;
    for (const int sprite : {0, 10, 11, 12}) {
        const goc::assets::FurnitureType& rec =
            bank->type(static_cast<std::size_t>(sprite));
        for (std::size_t d = 0; d < 3; ++d) {
            for (std::size_t f = 0; f < 9; ++f) {
                const bool in = d < rec.details.size() && f < rec.details[d].size();
                const int want =
                    in ? static_cast<int>(rec.details[d][f].parts.size()) : 1;
                EXPECT_EQ(goc::core::FireSystem::projectile_frame_count(
                              sprite, static_cast<int>(d), static_cast<int>(f)),
                          want);
                if (in) ++rows;
            }
        }
    }
    // 8 (record 0) + 9 (10) + 8 (11) + 2 (12) model rows.
    EXPECT_EQ(rows, 27);
    EXPECT_EQ(goc::core::FireSystem::projectile_frame_count(10, 0, 3), 12);
    EXPECT_EQ(goc::core::FireSystem::projectile_frame_count(10, 1, 0), 8);
    EXPECT_EQ(goc::core::FireSystem::projectile_frame_count(12, 1, 0), 8);
}

// The 16.16 sine ring is 0x6AF560's n = 256 ring rebuilt from its
// own constants (pi = dbl_781168 = 3.1415926536, scale 65536, the +-0.5
// round-half-away then __ftol), and no entry sits near the rounding edge.
GOC_TEST(fire_projectile_sine_ring_matches_the_retail_builder) {
    double closest = 1.0;
    for (int i = 0; i <= 128; ++i) {
        const double v = std::sin(i * 3.1415926536 / 128.0) * 65536.0;
        const double r = v < 0.0 ? v - 0.5 : v + 0.5;
        const auto want = static_cast<std::int32_t>(r);   // trunc = __ftol
        EXPECT_EQ(goc::core::FireSystem::sine_ring(i), want);
        const double frac = std::fabs(v) - std::floor(std::fabs(v));
        closest = std::min(closest, std::fabs(frac - 0.5));
    }
    std::printf("  closest fraction to the .5 edge: %.4f\n", closest);
    EXPECT(closest > 0.04);
    // The ring folds: LUT[64] = 1.0, LUT[128] = sin(pi') -> 0.
    EXPECT_EQ(goc::core::FireSystem::sine_ring(64), 65536);
    EXPECT_EQ(goc::core::FireSystem::sine_ring(128), 0);
}

// Pos6_headingTo 0x60A970 + the speed-12 velocity of the thrown
// spawn (0x60AC10 / 0x60AC50).
GOC_TEST(fire_projectile_heading_and_velocity) {
    using goc::core::FireSystem;
    // Axes and the exact diagonals.
    EXPECT_EQ(FireSystem::heading_to(0, -50), 0);
    EXPECT_EQ(FireSystem::heading_to(50, 0), 64);
    EXPECT_EQ(FireSystem::heading_to(0, 50), 128);
    EXPECT_EQ(FireSystem::heading_to(-50, 0), 192);
    EXPECT_EQ(FireSystem::heading_to(7, -7), 32);
    EXPECT_EQ(FireSystem::heading_to(7, 7), 96);
    EXPECT_EQ(FireSystem::heading_to(-7, 7), 160);
    EXPECT_EQ(FireSystem::heading_to(-7, -7), 224);
    EXPECT_EQ(FireSystem::heading_to(0, 0), 0);
    // The search lands within one step of the true angle in every quadrant.
    int worst = 0;
    for (int dx = -300; dx <= 300; dx += 7)
        for (int dy = -300; dy <= 300; dy += 11) {
            if (dx == 0 || dy == 0) continue;
            const double t = std::atan2(static_cast<double>(dx),
                                        static_cast<double>(-dy)) *
                             128.0 / 3.14159265358979;
            const double want = t < 0.0 ? t + 256.0 : t;
            double err = std::fabs(FireSystem::heading_to(dx, dy) - want);
            if (err > 128.0) err = 256.0 - err;
            worst = std::max(worst, static_cast<int>(std::ceil(err)));
        }
    std::printf("  worst heading error over the sweep: %d\n", worst);
    EXPECT(worst <= 1);
    // Velocity at speed 12.
    const auto vel = [](std::uint8_t h, int& vx, int& vy) {
        vx = FireSystem::mul_sin(h, 12);
        vy = FireSystem::mul_cos(h, 12);
    };
    int vx = 0, vy = 0;
    vel(0, vx, vy);
    EXPECT(vx == 0 && vy == -12);
    vel(64, vx, vy);
    EXPECT(vx == 12 && vy == 0);
    vel(128, vx, vy);
    EXPECT(vx == 0 && vy == 12);
    vel(192, vx, vy);
    EXPECT(vx == -12 && vy == 0);
    vel(96, vx, vy);   // 12 * 46341 >> 16 = 8
    EXPECT(vx == 8 && vy == 8);
    vel(224, vx, vy);
    EXPECT(vx == -8 && vy == -8);
}

// 0x721DD0 per kind (grid-less: no landing strikes anything).
GOC_TEST(fire_projectile_tick_follows_0x721dd0) {
    goc::core::FireContext none;   // no grid: cellAt fails, nothing struck
    goc::core::DefaultRng rng(3);
    const auto run_until_gone = [&](goc::core::FireSystem& f, int speed,
                                    int cap) {
        int ticks = 0;
        while (!f.projectiles().empty() && ticks < cap) {
            f.tick(none, rng, speed);
            ++ticks;
        }
        return ticks;
    };
    // Kind 3 bomb at rest: dies the tick t reaches T (t >= T), frame never
    // advances, no arc.
    {
        goc::core::FireSystem f;
        f.spawn_projectile(3, 20, 20, 1, rng);
        for (int k = 1; k < 166; ++k) {
            f.tick(none, rng, 1);
            EXPECT_EQ(f.projectiles().size(), 1u);
        }
        EXPECT_EQ(f.projectiles()[0].elapsed, 165);
        EXPECT_EQ(f.projectiles()[0].frame, 0);
        EXPECT_EQ(f.projectiles()[0].altitude, 0);
        f.tick(none, rng, 1);
        EXPECT(f.projectiles().empty());
        // tickScale 4: t = 4k first reaches 166 at k = 42.
        goc::core::FireSystem f4;
        f4.spawn_projectile(3, 20, 20, 1, rng);
        EXPECT_EQ(run_until_gone(f4, 4, 1000), 42);
    }
    // Kind 1 incendiary: survives t == T, dies the tick after (t > T); its
    // arc runs even at rest (34*83/166 = 17 -> 36 px), the record-0 model
    // row has one part so the frame stays 0.
    {
        goc::core::FireSystem f;
        f.spawn_projectile(1, 20, 20, 1, rng);
        for (int k = 1; k <= 83; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles()[0].altitude, 36);
        EXPECT_EQ(f.projectiles()[0].frame, 0);
        for (int k = 84; k <= 166; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles().size(), 1u);   // t == T still alive
        EXPECT_EQ(f.projectiles()[0].altitude, 21);   // the table's last byte
        f.tick(none, rng, 1);
        EXPECT(f.projectiles().empty());
    }
    // Kind 0 molotov at rest: sits on frame 0 through the fuse, then plays
    // its 12-frame spin row once and dies at 166 + 11 = 177.
    {
        goc::core::FireSystem f;
        f.spawn_projectile(0, 20, 20, 1, rng);
        for (int k = 1; k <= 170; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles().size(), 1u);
        EXPECT_EQ(f.projectiles()[0].frame, 5);
        EXPECT_EQ(f.projectiles()[0].landed, 0);   // never thrown: no burst row
        for (int k = 171; k <= 176; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles().size(), 1u);
        f.tick(none, rng, 1);
        EXPECT(f.projectiles().empty());
    }
    // Kind 2 bomblet: the landing test reads t BEFORE the tick's advance
    // (lands at tick T + 1 on the burst row, frame 0), then the 8-frame
    // burst plays out and it expires at T + 9.
    {
        goc::core::FireSystem f;
        f.spawn_projectile(2, 20, 20, 1, rng);
        const int T = f.projectiles()[0].fuse;
        for (int k = 1; k <= T; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles()[0].landed, 0);
        f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles()[0].landed, 1);
        EXPECT_EQ(f.projectiles()[0].frame, 0);
        for (int k = 1; k <= 7; ++k) f.tick(none, rng, 1);
        EXPECT_EQ(f.projectiles().size(), 1u);
        EXPECT_EQ(f.projectiles()[0].frame, 7);
        f.tick(none, rng, 1);
        EXPECT(f.projectiles().empty());
    }
}

// The thrown spawn (0x721AC0's targeted branch) and its flight.
GOC_TEST(fire_projectile_thrown_flight) {
    goc::core::FireContext none;
    goc::core::DefaultRng rng(5);
    // Due east, 4 cells: the target shares no column, so the 10-unit nudge
    // goes along x (48 -> 58); heading 64, v = (12, 0); T = 374 / 12 = 31;
    // facing kT8[(+1,0)] = 5, flipped 1; molotov record 10.
    goc::core::FireSystem f;
    f.spawn_thrown_projectile(0, 10, 10, 48, 48, 14, 10, 48, 48, 1, true);
    EXPECT_EQ(f.projectiles().size(), 1u);
    {
        const auto& p = f.projectiles()[0];
        EXPECT_EQ(p.sub_x, 58);
        EXPECT_EQ(p.vel_x, 12);
        EXPECT_EQ(p.vel_y, 0);
        EXPECT_EQ(p.fuse, 31);
        EXPECT_EQ(p.facing, 5);
        EXPECT_EQ(p.facing_flip, 1);
        EXPECT_EQ(p.sprite, 10);
        EXPECT_EQ(p.landed, 0);
    }
    // Mid-flight: t = 15 -> 15 steps of 12 = 180 px from 58 -> (12, 46);
    // arc 34*15/31 = 16 -> 36; spin frame 15 % 12 = 3 (the 8-way facing
    // row of record 10).
    for (int k = 1; k <= 15; ++k) f.tick(none, rng, 1);
    {
        const auto& p = f.projectiles()[0];
        EXPECT_EQ(p.col, 12);
        EXPECT_EQ(p.sub_x, 46);
        EXPECT_EQ(p.row, 10);
        EXPECT_EQ(p.altitude, 36);
        EXPECT_EQ(p.frame, 3);
    }
    // Arrival (t = 31 = T): the last partial step (T + 1 - t = 1) lands it
    // 31*12 = 372 px out at (14, 46); the same tick it takes the burst row.
    for (int k = 16; k <= 31; ++k) f.tick(none, rng, 1);
    {
        const auto& p = f.projectiles()[0];
        EXPECT_EQ(p.col, 14);
        EXPECT_EQ(p.sub_x, 46);
        EXPECT_EQ(p.landed, 1);
        EXPECT_EQ(p.frame, 0);
        EXPECT_EQ(p.facing, 0);
        EXPECT_EQ(p.altitude, 0);
    }
    // The 8-frame burst then plays out (no grid: nothing struck).
    for (int k = 1; k <= 7; ++k) f.tick(none, rng, 1);
    EXPECT_EQ(f.projectiles().size(), 1u);
    f.tick(none, rng, 1);
    EXPECT(f.projectiles().empty());

    // Same column: the nudge goes along y; a diagonal throw takes the
    // 96 heading (8, 8) and T off the |vx| <= |vy| arm (dy / vy).
    goc::core::FireSystem g;
    g.spawn_thrown_projectile(3, 30, 30, 48, 48, 30, 26, 48, 48, 2, true);
    EXPECT_EQ(g.projectiles()[0].sub_y, 38);
    EXPECT_EQ(g.projectiles()[0].vel_y, -12);
    EXPECT_EQ(g.projectiles()[0].fuse, (96 * -4 - 38 + 48) / -12);
    EXPECT_EQ(g.projectiles()[0].sprite, 11);
    goc::core::FireSystem d;
    d.spawn_thrown_projectile(3, 30, 30, 48, 48, 33, 33, 48, 48, 2, true);
    EXPECT_EQ(d.projectiles()[0].vel_x, 8);
    EXPECT_EQ(d.projectiles()[0].vel_y, 8);
    // A bomb dies the tick it arrives (t >= T) — no burst row.
    const int T = d.projectiles()[0].fuse;
    for (int k = 1; k < T; ++k) d.tick(none, rng, 1);
    EXPECT_EQ(d.projectiles().size(), 1u);
    d.tick(none, rng, 1);
    EXPECT(d.projectiles().empty());
}

// Landings strike only an ARMED projectile over a GetType 1..11
// cell (0x721DD0 @ the four landing arms), one detonation row each.
GOC_TEST(fire_projectile_landing_strikes_buildings_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    const goc::core::Cell* venue = nullptr;
    const goc::core::Cell* street = nullptr;
    for (const goc::core::Cell& c : w.grid()->cells()) {
        if (!venue && c.is_business() && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF && c.type >= 1 && c.type <= 11)
            venue = &c;
        if (!street && c.type == 0) street = &c;
    }
    EXPECT(venue != nullptr && street != nullptr);
    if (!venue || !street) return;
    goc::core::DefaultRng rng(11);
    (void)w.fire().take_detonations();
    // Planted bomb on the venue: one fire-kind-1 row at the venue.
    w.fire().spawn_projectile(3, venue->fine_col, venue->fine_row, 0, rng);
    for (int k = 0; k < 166; ++k) w.fire().tick(fc, rng, 1);
    EXPECT(w.fire().projectiles().empty());
    {
        const auto d = w.fire().take_detonations();
        EXPECT_EQ(d.size(), 1u);
        if (!d.empty()) {
            EXPECT_EQ(d[0].fire_kind, 1);
            EXPECT_EQ(d[0].col, venue->fine_col);
            EXPECT_EQ(d[0].row, venue->fine_row);
        }
    }
    // A bomb on a street cell strikes nothing (the 0x722610 street handler
    // runs instead — unported), and an unarmed thrown one on the venue
    // strikes nothing either.
    w.fire().spawn_projectile(3, street->fine_col, street->fine_row, 0, rng);
    w.fire().spawn_thrown_projectile(
        3, static_cast<std::uint16_t>(venue->fine_col - 3), venue->fine_row, 48,
        48, venue->fine_col, venue->fine_row, 48, 48, 0, /*armed*/ false);
    for (int k = 0; k < 200; ++k) w.fire().tick(fc, rng, 1);
    EXPECT(w.fire().projectiles().empty());
    EXPECT(w.fire().take_detonations().empty());
    // The incendiary (fire kind 3) and the molotov (2) on the venue.
    w.fire().spawn_projectile(1, venue->fine_col, venue->fine_row, 0, rng);
    w.fire().spawn_projectile(0, venue->fine_col, venue->fine_row, 0, rng);
    for (int k = 0; k < 200; ++k) w.fire().tick(fc, rng, 1);
    const auto d = w.fire().take_detonations();
    EXPECT_EQ(d.size(), 2u);
    if (d.size() == 2) {
        EXPECT_EQ(d[0].fire_kind, 3);   // t > T at tick 167
        EXPECT_EQ(d[1].fire_kind, 2);   // after the 12-frame row, tick 177
    }
}

// ---- the cell violence event -------------------------------------------------

GOC_TEST(fire_works_dressing_census) {
    // W19-7 (17 §4.7 steps 2-4): the blast records the works-event
    // dressing — state-0 rand%3 corpses and tough tag-26
    // (KillPerson) reactions vs the instigator — into the FireContext
    // queue World drains at the tick boundary.
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    std::vector<goc::core::WorksDressingEvent> dressing;
    fc.dressing = &dressing;

    // A type-3 master with a LINKED type-3 footprint part of the SAME
    // biz_kind (the footprint_member rule for parts; the struck cell's own
    // occupants die in the blast instead of evacuating).
    goc::core::Cell* part = nullptr;
    goc::core::Cell* master = nullptr;
    for (auto& cc :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (cc.type != 3) continue;
        if (cc.master_col == 0xFFFF || cc.master_row == 0xFFFF) continue;
        goc::core::Cell* m =
            const_cast<goc::core::CityGrid*>(w.grid())
                ->at_mutable(cc.master_col, cc.master_row);
        if (!m || m->type != 3 || m->biz_kind != cc.biz_kind ||
            !m->is_business() || m->works_weeks > 0)
            continue;
        part = &cc;
        master = m;
        break;
    }
    EXPECT(master != nullptr && part != nullptr);
    if (!master || !part) return;

    // RE-PIN (the old staging made a hood tough by FIREARMS and let
    // it answer a civilian instigator): the parts' sweep uses 0x524820's
    // defence table (28/29/31 Stealth, police +0x70, everyone else 32) and
    // its answer rule (a field-rank perp; sergeants / FBI seniors / rival
    // 28/31 only). Staged on the footprint part, against a gang-0 hood perp:
    // a soft hood (stealth 0 -> evacuate), a tough hood (stealth 255 ->
    // holds, no answer), a tough rival front (tag 28, other gang, stealth
    // 255 -> the KillPerson reaction) and an accountant with firearms 255
    // (flat 32 -> evacuate: firearms is no blast defence).
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::vector<std::size_t> pool;
    for (std::size_t i = 0; i < all.size() && pool.size() < 5; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map())
            pool.push_back(i);
    EXPECT_EQ(pool.size(), 5u);
    if (pool.size() < 5) return;
    const std::size_t soft = pool[0], tough = pool[1], rival = pool[2],
                      clerk = pool[3], perp = pool[4];
    const auto stage = [&](std::size_t i, int tag, int gang, int stealth,
                           int firearms) {
        auto& e = all[i];
        e.raw_tag = static_cast<std::uint8_t>(tag);
        e.gang = gang;
        e.stealth = static_cast<std::uint8_t>(stealth);
        e.firearms = static_cast<std::uint8_t>(firearms);
        e.fine_col = part->fine_col;
        e.fine_row = part->fine_row;
    };
    stage(soft, 29, 1, 0, 255);
    stage(tough, 29, 1, 255, 0);
    stage(rival, 28, 1, 255, 0);
    stage(clerk, 26, 1, 0, 255);
    all[perp].raw_tag = 29;   // the instigator: a gang-0 hood, off the site
    all[perp].gang = 0;
    all[perp].fine_col = static_cast<std::uint16_t>(master->fine_col + 8);

    goc::core::DefaultRng rng(1234);
    w.fire().cell_violence_event(fc, master->fine_col, master->fine_row,
                                 /*bomb*/ 1, static_cast<std::uint32_t>(perp) + 1,
                                 rng);
    using K = goc::core::WorksDressingEvent::Kind;
    const auto count = [&](std::size_t who, K kind) {
        int n = 0;
        for (const auto& ev : dressing)
            if (ev.kind == kind &&
                ev.person_index1 == static_cast<std::uint32_t>(who) + 1)
                ++n;
        return n;
    };
    int n_gawk = 0;
    for (const auto& ev : dressing)
        if (ev.kind == K::Gawkers) n_gawk += ev.count;
    std::printf("  census: %zu events (gawkers %d)\n", dressing.size(), n_gawk);
    // Re-pin: 0x627700 forwards the base event to every footprint
    // part, so a NON-tough part occupant DIES (0x43AB60 + vt+0x90) - it was
    // evacuated (W19-7); no Evacuate record is produced any more.
    for (const auto& ev : dressing) EXPECT(ev.kind != K::Evacuate);
    EXPECT(!all[soft].alive);                   // the soft hood dies
    EXPECT(all[tough].alive);                   // Stealth 255 rides it out
    EXPECT_EQ(count(tough, K::ToughReaction), 0);
    EXPECT(all[rival].alive);
    EXPECT_EQ(count(rival, K::ToughReaction), 1);   // answers the instigator
    EXPECT(!all[clerk].alive);                  // flat 32: firearms no shield
    for (const auto& ev : dressing)
        if (ev.kind == K::ToughReaction)
            EXPECT_EQ(ev.perp_index1, static_cast<std::uint32_t>(perp) + 1);
    EXPECT(n_gawk >= 0 && n_gawk <= 2);   // the 0x1D9 roll's range
}

// The STRUCK cell's occupants face the same defence test as the
// rest of 0x524820's sweep - classes 17-20 the +0x70 melee byte, 28/29/31
// Stealth, everyone else 32, against the perp's skill byte + power (bomb +0xB1 + 40 /
// molotov +0xAC + 10; a perp outside 28/29/31 rolls 32).
// The tough survive; with a field-rank perp (28/29/31) a surviving
// sergeant 18 / FBI senior 20, or a field rank 28/31 of ANOTHER gang,
// answers with the tag-26 KillPerson (the ToughReaction record); the rest
// die. The old port killed every occupant of the struck cell outright.
GOC_TEST(fire_struck_cell_tough_occupants_survive_ord12) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    std::vector<goc::core::WorksDressingEvent> dressing;
    fc.dressing = &dressing;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();

    goc::core::Cell* c = find_tall_master(w, 1, false);
    EXPECT(c != nullptr);
    if (!c) return;
    // Nine persons re-staged by class on the struck cell + the perp.
    std::vector<std::size_t> pool;
    for (std::size_t i = 0; i < all.size() && pool.size() < 10; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].on_map())
            pool.push_back(i);
    EXPECT_EQ(pool.size(), 10u);
    if (pool.size() < 10) return;
    struct Stage { int tag, gang, stealth, melee; bool lives, reacts; };
    const Stage st[9] = {
        {16, -1, 255, 0, false, false},   // civilian: 32 < 72
        {29, 1, 50, 0, false, false},     // weak hood: 50 < 72
        {29, 1, 200, 0, true, false},     // tough hood: lives, no answer
        {28, 1, 200, 0, true, true},      // tough rival front: answers
        {28, 0, 200, 0, true, false},     // the perp's own gang: lives
        {18, -1, 0, 200, true, true},     // tough sergeant: answers
        {17, -1, 0, 200, true, false},    // tough constable: lives
        {17, -1, 255, 40, false, false},  // constable melee 40 < 72
        {26, 1, 255, 0, false, false},    // accountant: flat 32 < 72
    };
    for (int k = 0; k < 9; ++k) {
        auto& e = all[pool[static_cast<std::size_t>(k)]];
        e.raw_tag = static_cast<std::uint8_t>(st[k].tag);
        e.gang = st[k].gang;
        e.stealth = static_cast<std::uint8_t>(st[k].stealth);
        e.police_stats[0] = static_cast<std::uint8_t>(st[k].melee);
        e.fine_col = c->fine_col;
        e.fine_row = c->fine_row;
    }
    auto& perp = all[pool[9]];
    perp.raw_tag = 29;   // a field-rank perp of gang 0, outside the blast
    perp.gang = 0;
    perp.fine_col = static_cast<std::uint16_t>(c->fine_col + 6);
    goc::core::DefaultRng rng(7);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*bomb*/ 1,
                                 static_cast<std::uint32_t>(pool[9]) + 1, rng);
    for (int k = 0; k < 9; ++k) {
        const auto idx = pool[static_cast<std::size_t>(k)];
        EXPECT_EQ(all[idx].alive, st[k].lives);
        int answers = 0;
        for (const auto& ev : dressing)
            if (ev.kind == goc::core::WorksDressingEvent::Kind::ToughReaction &&
                ev.person_index1 == static_cast<std::uint32_t>(idx) + 1 &&
                ev.perp_index1 == static_cast<std::uint32_t>(pool[9]) + 1)
                ++answers;
        EXPECT_EQ(answers, st[k].reacts ? 1 : 0);
    }
    // A civilian perp draws no answer at all, and the molotov's lower bar
    // (32 + 10 = 42): stealth 42 rides it out, 41 burns.
    goc::core::Cell* c2 = nullptr;
    for (auto& cc : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!cc.is_business() || cc.biz_kind == 0x80 || &cc == c) continue;
        if (cc.master_col != 0xFFFF || cc.master_row != 0xFFFF) continue;
        if (cc.works_weeks > 0 || cc.runner_gang >= 0) continue;
        c2 = &cc;
        break;
    }
    EXPECT(c2 != nullptr);
    if (!c2) return;
    auto& h42 = all[pool[2]];   // the tough hood, survivor of the bomb
    auto& h41 = all[pool[3]];
    h42.stealth = 42;
    h41.raw_tag = 29;
    h41.stealth = 41;
    for (auto* e : {&h42, &h41}) {
        e->fine_col = c2->fine_col;
        e->fine_row = c2->fine_row;
    }
    perp.raw_tag = 16;
    dressing.clear();
    w.fire().cell_violence_event(fc, c2->fine_col, c2->fine_row, /*molotov*/ 2,
                                 static_cast<std::uint32_t>(pool[9]) + 1, rng);
    EXPECT(h42.alive);
    EXPECT(!h41.alive);
    for (const auto& ev : dressing)
        EXPECT(ev.kind != goc::core::WorksDressingEvent::Kind::ToughReaction);
    std::printf("  bomb (bar 168, +0xB1 128 + 40): civilian / weak hood / melee-40 cop / "
                "accountant die; tough hood + constable + own-gang front "
                "live; rival front + sergeant answer; molotov bar 42\n");
}

GOC_TEST(fire_violence_event_damage_formulas) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);

    goc::core::Cell* c = find_tall_master(w, 1, false);
    EXPECT(c != nullptr);
    if (!c) return;
    const int size = w.econ_state()->records[c->biz_kind].size;
    const int cap = size == 1 ? 5 : (size <= 3 ? 8 : 10);
    const std::uint8_t lv0 = c->land_value;
    const bool was_occupied = c->occupied != 0;

    // Park a civilian on the struck cell: bomb occupant kills are outright.
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t vict = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 16) { vict = i; break; }
    EXPECT(vict != SIZE_MAX);
    if (vict == SIZE_MAX) return;
    all[vict].fine_col = c->fine_col;
    all[vict].fine_row = c->fine_row;

    goc::core::DefaultRng rng(99);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*bomb*/ 1, 0,
                                 rng);
    EXPECT_EQ(static_cast<int>(c->works_state), 3);   // instant blaze
    EXPECT(c->works_weeks >= 1 && c->works_weeks <= cap);
    EXPECT(!all[vict].alive);                          // blast kill
    if (was_occupied) {
        // skill 32 + power 40 > 32: the marker burns with the building.
        EXPECT_EQ(static_cast<int>(c->occupied), 0);
    }
    // A strike writes no land value. The only runtime writers of block+0x68
    // are the raid, smash and torch execs; Land Value Reductions has no reader.
    EXPECT_EQ(static_cast<int>(c->land_value), static_cast<int>(lv0));
    EXPECT(c->fire_flags & 1);                         // cell+8 bit0 bombed
    EXPECT(w.fire().stats().events >= 1);
    // The blast alert queues police convergence (0x721DD0 broadcast).
    std::printf("  bomb: weeks=%d cap=%d pool=%u lv %d->%d\n", c->works_weeks,
                cap, c->works_pool, lv0, c->land_value);

    // Torch on another master: slow burn (power -63) -> state 1 smoulder,
    // nobody dies, no fire flag (delayed).
    goc::core::Cell* t = nullptr;
    for (auto& cc :
         const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (!cc.is_business() || cc.biz_kind == 0x80) continue;
        if (cc.master_col != 0xFFFF || cc.master_row != 0xFFFF) continue;
        if (cc.works_weeks > 0 || &cc == c) continue;
        t = &cc;
        break;
    }
    EXPECT(t != nullptr);
    if (!t) return;
    w.fire().cell_violence_event(fc, t->fine_col, t->fine_row, /*torch*/ 3, 0,
                                 rng);
    EXPECT_EQ(static_cast<int>(t->works_state), 1);
    EXPECT(t->works_weeks >= 1);
    EXPECT_EQ(static_cast<int>(t->fire_flags), 0);
}

// ---- weekly passes: spread, ruins, re-roll ------------------------------------

GOC_TEST(fire_weekly_ruins_conversion) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);

    // An INDEPENDENT (no gang) blazing master collapses into ruins Lots.
    goc::core::Cell* c = find_tall_master(w, 3, false);
    EXPECT(c != nullptr);
    if (!c) return;
    const int kind = c->biz_kind;
    const std::int32_t np0 =
        w.econ_state()->records[static_cast<std::size_t>(kind)].number_present;
    goc::core::DefaultRng rng(5);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, 1, 0, rng);
    EXPECT_EQ(static_cast<int>(c->works_state), 3);

    w.debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(c->type), 1);            // ruins Lot
    EXPECT_EQ(static_cast<int>(c->closed_weeks), 4);    // rubble cooldown
    EXPECT_EQ(c->levels.size(), 1u);                    // ground stump look
    EXPECT_EQ(w.econ_state()
                  ->records[static_cast<std::size_t>(kind)]
                  .number_present,
              np0 - 64);                                // NP -= 64
    EXPECT(w.fire().stats().ruins >= 1);
    std::printf("  ruins: kind=%d NP %d->%d works_weeks(lot)=%d\n", kind, np0,
                np0 - 64, c->works_weeks);
}

// W20-4 (I.10): the municipal type-8 works model — a violence
// event CASCADES the works setup to every same-subkind type-8 cell in the
// block (0x6FD910), municipal works run 1 week (0x6FD9D0 SetBuildTimer(1)),
// and the FIRE DEPARTMENT (grp6 sub-kind 4) never scaffolds: works pending
// complete AT the weekly tick with a single-cell re-roll (0x6FD880).
GOC_TEST(fire_municipal_subkind_works) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    auto& grid = *const_cast<goc::core::CityGrid*>(w.grid());

    // A NON-fire-dept civic cell with same-subkind siblings in its block,
    // and a Fire Department cell (grp6 sub-kind 4) elsewhere.
    goc::core::Cell* civic = nullptr;
    goc::core::Cell* firedept = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if (c.type != 8 || c.civic_kind == 0xFF || c.works_weeks != 0) continue;
        if (c.civic_kind == 4) {
            if (!firedept) firedept = &c;
        } else if (!civic) {
            civic = &c;
        }
        if (civic && firedept) break;
    }
    EXPECT(civic != nullptr);
    EXPECT(firedept != nullptr);
    if (!civic || !firedept) return;

    // Bomb the civic cell: 1-week municipal works + the same-subkind cascade.
    goc::core::DefaultRng rng(7);
    w.fire().cell_violence_event(fc, civic->fine_col, civic->fine_row, 1, 0,
                                 rng);
    EXPECT_EQ(static_cast<int>(civic->works_state), 3);
    EXPECT_EQ(static_cast<int>(civic->works_weeks), 1);   // 0x6FD9D0: 1 week
    const std::size_t cblk = grid.cell_index_of(*civic) / 25;
    int siblings = 0, cascaded = 0;
    for (int sub = 0; sub < 25; ++sub) {
        const goc::core::Cell& s = grid.cell_at_slot(cblk, sub);
        if (&s == civic || s.type != 8) continue;
        if (s.civic_kind != civic->civic_kind) continue;
        ++siblings;
        if (s.works_weeks == 1 && s.works_state == 3) ++cascaded;
    }
    std::printf("  civic kind %d: cascade %d/%d siblings\n",
                static_cast<int>(civic->civic_kind), cascaded, siblings);
    EXPECT(siblings > 0);
    EXPECT_EQ(cascaded, siblings);   // 0x6FD910 same-subkind cascade

    // Bomb the fire station: works pend, then the WEEKLY TICK completes
    // them instantly (single-cell re-roll; the civic block keeps counting).
    w.fire().cell_violence_event(fc, firedept->fine_col, firedept->fine_row,
                                 1, 0, rng);
    EXPECT_EQ(static_cast<int>(firedept->works_state), 3);
    EXPECT(firedept->works_weeks >= 1);
    w.debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(firedept->works_weeks), 0);   // 0x6FD880
    EXPECT_EQ(static_cast<int>(firedept->works_state), 0);
    EXPECT_EQ(static_cast<int>(firedept->fire_flags), 0);
    // The ordinary civic works completed through the normal 1-week pass
    // in the same rollover (setup was 1 week) — the fire dept's arm is the
    // NEVER-SCAFFOLDS guarantee, not a different calendar.
    std::printf("  fire dept: works cleared at the weekly tick (rerolls %d)\n",
                w.fire().stats().rerolls);
}

GOC_TEST(fire_weekly_rebuild_rerolls_appearance) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    auto reg = locations_registry();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    if (reg) w.set_appearance_registry(&*reg);   // exact rec20/rec24 tables
    goc::core::FireContext fc = fire_ctx(w);

    // A GANG-RUN blazing master rebuilds (the 0x6272B0 stanza has no destroy
    // path) and re-rolls its whole stack at completion.
    goc::core::Cell* c = find_tall_master(w, 3, true);
    if (!c) {
        // Stock scene may lack a tall gang-run master: promote one.
        c = find_tall_master(w, 3, false);
        EXPECT(c != nullptr);
        if (!c) return;
        c->runner_gang = 0;
    }
    const auto before = c->levels;
    const std::size_t n = before.size();
    goc::core::DefaultRng rng(31337);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, 1, 0, rng);
    EXPECT_EQ(static_cast<int>(c->works_state), 3);
    const int weeks = c->works_weeks;
    EXPECT(weeks >= 1);

    // First weekly pass: the footprint spread masks the blazing stack.
    w.debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(c->type) == 1, false);   // NOT ruined (gang-run)
    if (c->works_weeks > 0) EXPECT(c->tile_skip_mask != 0);   // burning look
    EXPECT(w.fire().stats().spreads >= 1);

    // Burn the remaining weeks down: completion re-rolls the stack.
    for (int i = 0; i < weeks && c->works_weeks > 0; ++i) w.debug_run_fire_week();
    EXPECT_EQ(static_cast<int>(c->works_weeks), 0);
    EXPECT_EQ(static_cast<int>(c->works_state), 0);
    EXPECT_EQ(static_cast<int>(c->tile_skip_mask), 0);  // mask cleared
    EXPECT_EQ(static_cast<int>(c->fire_flags), 0);      // doused
    EXPECT_EQ(c->levels.size(), n);                     // height preserved
    EXPECT(c->levels[0] == before[0]);                  // template base kept
    bool changed = false;
    for (std::size_t i = 1; i < n; ++i)
        if (c->levels[i] != before[i]) changed = true;
    EXPECT(changed);                                    // the LOOK changed
    EXPECT(w.fire().stats().rerolls >= 1);
    std::printf("  rebuilt: %zu levels, body re-rolled (%schanged)\n", n,
                changed ? "" : "NOT ");
}

GOC_TEST(fire_burning_block_query) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    goc::core::Cell* c = find_tall_master(w, 1, false);
    EXPECT(c != nullptr);
    if (!c) return;
    c->runner_gang = 0;   // keep it standing (rebuild path) while burning
    goc::core::DefaultRng rng(77);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, 1, 0, rng);
    const auto& grid = *w.grid();
    EXPECT(goc::core::FireSystem::block_burning_cells(grid, c->fine_col / 5u,
                                                      c->fine_row / 5u) > 0);
    EXPECT(goc::core::FireSystem::any_burning_block_near(grid, c->fine_col,
                                                         c->fine_row));
    // Burn out: the query clears with the fire flags.
    for (int i = 0; i < 12 && c->works_weeks > 0; ++i) w.debug_run_fire_week();
    EXPECT(!goc::core::FireSystem::any_burning_block_near(grid, c->fine_col,
                                                          c->fine_row));
}

// ---- develop-time appearance synthesis (0x726C40) -----------------------------

GOC_TEST(fire_develop_appearance_synthesis) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    auto reg = locations_registry();
    EXPECT(ctx != nullptr && reg.has_value());
    if (!ctx || !reg) return;
    auto& w = ctx->w;
    auto& grid = *const_cast<goc::core::CityGrid*>(w.grid());
    auto& st = *const_cast<goc::data::EconState*>(w.econ_state());

    // Find an idle Lot and build a size-1 business on it with the registry.
    std::size_t ci = SIZE_MAX;
    for (std::size_t i = 0; i < grid.cells().size(); ++i) {
        const auto& c = grid.cells()[i];
        if (c.type == 1 && c.closed_weeks == 0 && c.runner_gang < 0) {
            ci = i;
            break;
        }
    }
    EXPECT(ci != SIZE_MAX);
    if (ci == SIZE_MAX) return;
    int kind = -1;   // a size-1 kind with a variantful template
    for (std::size_t k = 0; k < st.records.size(); ++k) {
        if (st.records[k].size != 1) continue;
        const std::int64_t tpl = reg->type_starts[3] + static_cast<int>(k);
        if (tpl < 0 || tpl >= static_cast<std::int64_t>(reg->templates.size()))
            continue;
        if (reg->templates[static_cast<std::size_t>(tpl)].variants.empty())
            continue;
        kind = static_cast<int>(k);
        break;
    }
    EXPECT(kind >= 0);
    if (kind < 0) return;
    goc::core::DefaultRng rng(2024);
    EXPECT(goc::core::build_business_on_lot(grid, st, ci, kind, rng, &*reg));
    const auto& c = grid.cells()[ci];
    // vt+0x1C(3, kind, 2, 2): ground + 2 middles + roof (+1 with the attic).
    EXPECT(c.levels.size() >= 4 && c.levels.size() <= 5);
    EXPECT_EQ(static_cast<int>(c.levels[0]),
              static_cast<int>(reg->type_starts[3] + kind));
    EXPECT_EQ(static_cast<int>(c.works_state), 4);
    std::printf("  develop kind=%d -> %zu levels (tpl %d)\n", kind,
                c.levels.size(), reg->type_starts[3] + kind);
}

// ---- visual verification: before/after frame dumps ----------------------------

GOC_TEST(fire_frames_before_after) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto ctx = scene1();
    auto reg = locations_registry();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    if (reg) w.set_appearance_registry(&*reg);

    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = pal ? goc::assets::TileBank::load_locations(
                           (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal)
                     : std::nullopt;
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!atlas || !tpl) { std::printf("  (skipped: no art)\n"); return; }

    goc::core::Cell* c = find_tall_master(w, 3, false);
    EXPECT(c != nullptr);
    if (!c) return;
    c->runner_gang = 0;   // rebuild path (visible re-roll at completion)

    goc::present::IsoView view(*w.grid(), *atlas, *tpl);
    const auto dump = [&](const char* name) {
        int ax, ay;
        goc::present::IsoView::cell_to_iso(c->fine_col, c->fine_row, ax, ay);
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 480;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{10, 12, 18, 255});
        goc::present::Camera cam;
        cam.set_focus(static_cast<float>(ax + 48), static_cast<float>(ay - 96));
        view.render(fb, cam);
        std::vector<std::uint8_t> rgba;
        rgba.reserve(fb.px.size() * 4);
        for (const auto& p : fb.px) {
            rgba.push_back(p.r);
            rgba.push_back(p.g);
            rgba.push_back(p.b);
            rgba.push_back(p.a);
        }
        const fs::path out = fs::path("scripts") / "asset_probe" / "audit";
        std::error_code ec;
        fs::create_directories(out, ec);
        const std::string path = (out / name).string();
        EXPECT(goc::util::write_png_rgba(path, fb.w, fb.h, rgba));
        std::printf("  wrote %s\n", path.c_str());
    };

    dump("fire_before.png");
    goc::core::FireContext fc = fire_ctx(w);
    goc::core::DefaultRng rng(4242);
    w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*bomb*/ 1, 0, rng);
    w.debug_run_fire_week();          // spread: the blazing stack masks out
    dump("fire_burning.png");
    for (int i = 0; i < 12 && c->works_weeks > 0; ++i) w.debug_run_fire_week();
    dump("fire_rebuilt.png");         // completion: re-rolled appearance
    EXPECT_EQ(static_cast<int>(c->works_weeks), 0);
}

// ---- a fire repair keeps the money tick (no closure timer) ---------
// 0x627F90 / 0x6EE290 write the works state 1..3 + weeks (vt+0xCC/0xC4) and
// window bit 6 - never the +0x34 closure timer. The repairing business keeps
// trading through the works gate (income 0, RC without IC); the
// damaged premises' status IS that works state (protection-lane repair
// installments, RC still billed). Was: closed_weeks = weeks (shut outright,
// no bill) and premises status 4 (the setup lane).
GOC_TEST(fire_econ2b_repair_window_is_the_works_state) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    goc::core::FireContext fc = fire_ctx(w);
    auto& cells = const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable();
    goc::core::Cell* biz = nullptr;
    goc::core::Cell* prem = nullptr;
    for (auto& c : cells) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (!biz && c.is_business() && !c.premises && c.works_state == 0 &&
            c.closed_weeks == 0 && c.biz_kind != 0x80)
            biz = &c;
        if (!prem && c.premises && c.premises->ill_type <= 14 &&
            c.closed_weeks == 0)
            prem = &c;
    }
    EXPECT(biz != nullptr && prem != nullptr);
    if (!biz || !prem) return;
    goc::core::DefaultRng rng(99);
    w.fire().cell_violence_event(fc, biz->fine_col, biz->fine_row,
                                 /*molotov*/ 2, 0, rng);
    std::printf("  business: state %u weeks %u closed %u pool %u\n",
                biz->works_state, biz->works_weeks, biz->closed_weeks,
                biz->works_pool);
    EXPECT_EQ(static_cast<int>(biz->works_state), 2);
    EXPECT(biz->works_weeks > 0);
    // S41 re-pin (SHOP-VACATE, main's approval): the damage hook 0x627F90 still writes
    // only the works state, but the molotov (no perp: skill 32, 32 + 10 > 32) kills the free
    // shop's class-15 keeper (0x524820 step 5); his vt+8 = 0x5A3830 teardown detaches him
    // through cell vt+0xAC(0) -> 0x626F90 -> 0x525710's null arm, whose vt+0xBC(4) sets
    // +0x34 := 4. Was 0 (the keeper's removal wrote no closure).
    EXPECT_EQ(static_cast<int>(biz->closed_weeks), 4);
    // The cell still bills: the value probe / money context sees the works
    // gate (income 0) and the RC-only cost.
    goc::core::BusinessContext bc;
    bc.kind = biz->biz_kind;
    bc.land_value = biz->land_value;
    bc.scale = biz->biz_size;
    bc.works_active = biz->works_state != 0;
    const auto res = w.economy()->evaluate(bc);
    EXPECT_EQ(res.income, 0);
    EXPECT(res.cost > 0);
    w.fire().cell_violence_event(fc, prem->fine_col, prem->fine_row,
                                 /*molotov*/ 2, 0, rng);
    std::printf("  premises: status %u count %u closed %u\n",
                prem->premises->status, prem->premises->count,
                prem->closed_weeks);
    EXPECT_EQ(static_cast<int>(prem->premises->status), 2);
    EXPECT(prem->premises->count > 0);
    EXPECT_EQ(static_cast<int>(prem->closed_weeks), 0);
}