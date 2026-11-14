// P2 tick-scheduler + World time-model tests.
//
// SPEED MODEL UNDER TEST (the original's): the
// scheduler pumps ticks at a CONSTANT base rate regardless of the speed level;
// fast-forward instead passes tickScale = {1,2,4,8,10} into the per-tick
// updates, and the game-time counter advances by tickScale per executed tick
// (city time += 30 * u8(city+0x16D8)). So pump() returns BASE ticks while
// tick_count() counts SCALED time units, and weeks (ticks_per_week units)
// arrive multiplier-times faster in wall-clock at fast-forward.
//
// Exactness strategy: the accumulator does `acc += dt` (real seconds) and
// consumes `tick_dt` per tick. With power-of-two quanta (tick_hz = 32 so
// tick_dt = 1/32 = 0.03125, pump dt = 1/256) every intermediate value is a
// small dyadic rational a double represents EXACTLY, so the float loop must
// match an integer unit model (1 unit = 1/256 s, 1 tick = 8 units)
// bit-for-bit at every speed level.
//
// Where the World's default (non-dyadic) 30 ms tick is involved, we keep pumps
// a safe 0.25*tick away from tick boundaries so FP rounding (~1e-16 relative)
// can never flip a tick, while assertions stay exact (EXPECT_EQ on counts).
//
// Ground truth studied: src/core/tick/scheduler.{h,cpp} (speed table
// {1,2,4,8,10} feeding tick_scale, kMaxCatchUp = 8 base ticks with the backlog
// dropped when the cap is hit, paused/<=0 dt pumps discarded entirely) and
// src/core/sim/world.{h,cpp} (weeks roll every ticks_per_week SCALED units
// from week_tick_base_; default 24000 = the original's 720000 sim-ms week /
// 30 sim-ms per unit = 12 real minutes at 1X).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Scheduler;
using goc::core::World;
using goc::data::Bytes;

namespace {

constexpr int kCap = Scheduler::kMaxCatchUp;   // base ticks per pump burst

std::optional<Bytes> p2sched_read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Loads + decompresses + splits Scene1.dat, or nullopt when no install is present
// (callers print "[skip]"). Scene1 is immutable ground truth.
std::optional<std::vector<goc::data::Section>> p2sched_scene1_sections() {
    const fs::path dir = fs::path(GOC_GAME_ROOT) / "Scenarios";
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return std::nullopt;
    auto raw = p2sched_read_file(dir / "Scene1.dat");
    if (!raw) return std::nullopt;
    std::vector<goc::data::Section> secs;
    try {
        Bytes decomp = goc::data::decompress(*raw);
        goc::data::parse_sections(decomp, secs);
    } catch (...) {
        return std::nullopt;
    }
    if (secs.empty()) return std::nullopt;
    return secs;
}

}  // namespace

// ---------------------------------------------------------------------------
// Construction / accessors
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_tick_seconds_and_construction) {
    // Default: tick_hz = 1000/30 -> tick_dt = 30 ms (not exactly representable,
    // so compare with a tolerance far below one ULP-accumulation but far above 0).
    Scheduler d;
    EXPECT_EQ(d.tick_count(), 0u);
    EXPECT(!d.paused());
    EXPECT_EQ(d.speed_level(), 0);
    EXPECT(d.tick_seconds() > 0.0);
    EXPECT(std::fabs(d.tick_seconds() - 0.03) < 1e-9);
    // 1 real second wants floor(1.0/0.03) = 33 ticks, but the per-pump burst
    // is capped at kMaxCatchUp and the backlog is dropped (slewing).
    EXPECT_EQ(d.pump(1.0), kCap);
    EXPECT_EQ(d.tick_count(), static_cast<std::uint64_t>(kCap));

    // Power-of-two rate: 32 Hz -> tick_dt exactly 0.03125.
    Scheduler s32(32.0);
    EXPECT_EQ(s32.tick_seconds(), 0.03125);

    // Degenerate rates fall back to the literal 0.03 (scheduler.cpp ctor guard).
    Scheduler z(0.0);
    EXPECT_EQ(z.tick_seconds(), 0.03);
    Scheduler n(-10.0);
    EXPECT_EQ(n.tick_seconds(), 0.03);
}

GOC_TEST(p2sched_speed_table_and_level_clamp) {
    // HUD speed table {1,2,4,8,10} (scheduler.h cites the original's table).
    EXPECT_EQ(Scheduler::speed_multiplier(0), 1);
    EXPECT_EQ(Scheduler::speed_multiplier(1), 2);
    EXPECT_EQ(Scheduler::speed_multiplier(2), 4);
    EXPECT_EQ(Scheduler::speed_multiplier(3), 8);
    EXPECT_EQ(Scheduler::speed_multiplier(4), 10);
    // Out-of-range levels fall back to 1x.
    EXPECT_EQ(Scheduler::speed_multiplier(-1), 1);
    EXPECT_EQ(Scheduler::speed_multiplier(5), 1);
    EXPECT_EQ(Scheduler::speed_multiplier(1000), 1);

    // set_speed_level clamps into [0,4]; tick_scale() mirrors the multiplier.
    Scheduler s;
    s.set_speed_level(-5);
    EXPECT_EQ(s.speed_level(), 0);
    EXPECT_EQ(s.tick_scale(), 1);
    s.set_speed_level(99);
    EXPECT_EQ(s.speed_level(), 4);
    EXPECT_EQ(s.tick_scale(), 10);
    s.set_speed_level(2);
    EXPECT_EQ(s.speed_level(), 2);
    EXPECT_EQ(s.tick_scale(), 4);

    s.set_paused(true);
    EXPECT(s.paused());
    s.set_paused(false);
    EXPECT(!s.paused());
}

// ---------------------------------------------------------------------------
// Fixed-step accumulation exactness (dyadic quanta -> integer mirror model)
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_fixed_step_exact_all_speeds) {
    // 1 unit = 1/256 s; tick = 1/32 s = 8 units. The tick CADENCE is
    // speed-independent: after P pumps exactly floor(P/8) base ticks ran and
    // each pump() return equals the delta. tick_count() (scaled time) must be
    // mult * base ticks. Any accumulator drift or boundary off-by-one shows
    // up as a mismatch.
    const double kPump = 1.0 / 256.0;
    const int kUnitsPerTick = 8;
    const int kPumps = 2048;
    const int kExpectedMult[5] = {1, 2, 4, 8, 10};

    for (int level = 0; level <= 4; ++level) {
        Scheduler s(32.0);
        s.set_speed_level(level);
        const int m = Scheduler::speed_multiplier(level);
        EXPECT_EQ(m, kExpectedMult[level]);

        bool counts_ok = true, returns_ok = true;
        std::uint64_t prev_base = 0;
        for (int p = 1; p <= kPumps; ++p) {
            const int ret = s.pump(kPump);
            const std::uint64_t base =
                static_cast<std::uint64_t>(p) / kUnitsPerTick;
            const std::uint64_t expected_count =
                base * static_cast<std::uint64_t>(m);
            if (s.tick_count() != expected_count && counts_ok) {
                counts_ok = false;
                std::printf("  level %d: first count mismatch at pump %d: got %llu want %llu\n",
                            level, p, static_cast<unsigned long long>(s.tick_count()),
                            static_cast<unsigned long long>(expected_count));
            }
            if (static_cast<std::uint64_t>(ret) != base - prev_base && returns_ok) {
                returns_ok = false;
                std::printf("  level %d: first return mismatch at pump %d: got %d want %llu\n",
                            level, p, ret,
                            static_cast<unsigned long long>(base - prev_base));
            }
            prev_base = base;
        }
        EXPECT(counts_ok);
        EXPECT(returns_ok);
        // 2048 pumps / 8 = 256 base ticks -> counts {256,512,1024,2048,2560}.
        EXPECT_EQ(s.tick_count(), static_cast<std::uint64_t>(256 * m));
    }
}

GOC_TEST(p2sched_accumulator_ends_exact_zero) {
    // After 2048 pumps at mult 1 the accumulator must be EXACTLY zero (2048 units
    // = 256 whole ticks). Probe it: half a tick yields nothing, the second half
    // yields exactly one tick — twice, proving zero residue both times.
    Scheduler s(32.0);
    s.set_speed_level(0);
    for (int p = 0; p < 2048; ++p) s.pump(1.0 / 256.0);
    EXPECT_EQ(s.tick_count(), 256u);
    const double half = 0.5 * s.tick_seconds();  // 1/64, exactly representable
    EXPECT_EQ(s.pump(half), 0);
    EXPECT_EQ(s.pump(half), 1);
    EXPECT_EQ(s.pump(half), 0);
    EXPECT_EQ(s.pump(half), 1);
    EXPECT_EQ(s.tick_count(), 258u);
}

// ---------------------------------------------------------------------------
// Pause / zero / negative dt
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_pause_yields_zero_and_discards_elapsed) {
    Scheduler s(32.0);
    const double ts = s.tick_seconds();
    // Bank half a tick, then pause: paused pumps return 0 AND must not touch the
    // accumulator (pump early-returns before accumulating).
    EXPECT_EQ(s.pump(0.5 * ts), 0);
    s.set_paused(true);
    EXPECT_EQ(s.pump(1000.0), 0);
    EXPECT_EQ(s.pump(1000.0), 0);
    EXPECT_EQ(s.pump(0.5 * ts), 0);
    EXPECT_EQ(s.tick_count(), 0u);
    s.set_paused(false);
    // The pre-pause half tick must still be banked: one more half completes it.
    EXPECT_EQ(s.pump(0.5 * ts), 1);
    EXPECT_EQ(s.tick_count(), 1u);
}

GOC_TEST(p2sched_zero_negative_dt_no_ticks) {
    Scheduler s(32.0);
    const double ts = s.tick_seconds();
    EXPECT_EQ(s.pump(0.0), 0);
    EXPECT_EQ(s.pump(-1e9), 0);
    EXPECT_EQ(s.tick_count(), 0u);
    // Negative dt must not drain the accumulator either (guard is <= 0).
    EXPECT_EQ(s.pump(0.75 * ts), 0);
    EXPECT_EQ(s.pump(-0.5), 0);
    EXPECT_EQ(s.pump(0.0), 0);
    EXPECT_EQ(s.pump(0.25 * ts), 1);  // 0.75 + 0.25 = exactly one tick
    EXPECT_EQ(s.tick_count(), 1u);
}

// ---------------------------------------------------------------------------
// Speed changes mid-run
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_speed_change_midrun_exact_totals) {
    // Three phases at mult 1 -> 8 -> 10, 100 pumps of 1/256 s each. Integer
    // model: cumulative units 100 / 200 / 300 -> floor(units/8) base ticks
    // 12 / 25 / 37; scaled count = 12*1, + 13*8, + 12*10 = 12 / 116 / 236.
    // Exact because all quanta are dyadic.
    Scheduler s(32.0);
    const double kPump = 1.0 / 256.0;

    s.set_speed_level(0);  // 1x
    for (int i = 0; i < 100; ++i) s.pump(kPump);
    EXPECT_EQ(s.tick_count(), 12u);

    s.set_speed_level(3);  // 8x: same cadence, 8 units per tick
    for (int i = 0; i < 100; ++i) s.pump(kPump);
    EXPECT_EQ(s.tick_count(), 116u);

    s.set_speed_level(4);  // 10x
    for (int i = 0; i < 100; ++i) s.pump(kPump);
    EXPECT_EQ(s.tick_count(), 236u);
}

GOC_TEST(p2sched_speed_change_preserves_partial_accumulator) {
    // The accumulator banks REAL time (the multiplier no longer scales dt),
    // so banked fractions survive speed changes untouched.
    Scheduler s(32.0);
    const double ts = s.tick_seconds();
    s.set_speed_level(0);
    EXPECT_EQ(s.pump(0.5 * ts), 0);  // bank 0.5 tick of real time

    s.set_speed_level(3);  // 8x: the same 0.5-tick completion, 8 units credited
    EXPECT_EQ(s.pump(0.5 * ts), 1);
    EXPECT_EQ(s.tick_count(), 8u);   // accumulator exactly 0 again

    s.set_speed_level(1);  // 2x
    EXPECT_EQ(s.pump(0.25 * ts), 0);
    EXPECT_EQ(s.pump(0.75 * ts), 1);
    EXPECT_EQ(s.tick_count(), 10u);  // 8 + 2
}

// ---------------------------------------------------------------------------
// Catch-up cap
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_catchup_cap_bounds_single_pump) {
    // A huge stall must never run unbounded ticks: the per-pump burst is capped
    // at kMaxCatchUp base ticks (scheduler.h) and the backlog is dropped, so
    // one frame can never owe more than ~a frame's worth of sim.
    Scheduler s(32.0);
    EXPECT_EQ(s.pump(1e9), kCap);
    EXPECT_EQ(s.tick_count(), static_cast<std::uint64_t>(kCap));
    EXPECT_EQ(s.pump(3600.0), kCap);
    EXPECT_EQ(s.pump(1e12), kCap);
    EXPECT_EQ(s.tick_count(), static_cast<std::uint64_t>(3 * kCap));

    // The cap is on BASE ticks at every speed; the scaled count rises 10x.
    Scheduler fast(32.0);
    fast.set_speed_level(4);  // 10x
    EXPECT_EQ(fast.pump(1e9), kCap);
    EXPECT_EQ(fast.tick_count(), static_cast<std::uint64_t>(10 * kCap));
}

GOC_TEST(p2sched_catchup_cap_drop_vs_retain_boundary) {
    // ts = 1/32 makes (kCap-0.5)*ts / (kCap+0.5)*ts / (kCap+1.5)*ts exact
    // dyadics, so retain-vs-drop at the cap boundary is fully deterministic.
    Scheduler a(32.0);
    const double ts = a.tick_seconds();
    // kCap-0.5 ticks wanted: under the cap -> kCap-1 run, 0.5 tick RETAINED.
    EXPECT_EQ(a.pump((kCap - 0.5) * ts), kCap - 1);
    EXPECT_EQ(a.pump(0.5 * ts), 1);  // 0.5 banked + 0.5 = 1 tick
    EXPECT_EQ(a.tick_count(), static_cast<std::uint64_t>(kCap));

    // kCap+0.5 ticks wanted: cap hit -> kCap run and the remainder is DROPPED
    // (pump() zeroes the accumulator when run reaches kMaxCatchUp).
    Scheduler b(32.0);
    EXPECT_EQ(b.pump((kCap + 0.5) * ts), kCap);
    EXPECT_EQ(b.pump(0.5 * ts), 0);  // accumulator restarted from zero
    EXPECT_EQ(b.pump(0.5 * ts), 1);
    EXPECT_EQ(b.tick_count(), static_cast<std::uint64_t>(kCap + 1));

    // kCap+1.5 ticks wanted: kCap run, the excess dropped entirely.
    Scheduler c(32.0);
    EXPECT_EQ(c.pump((kCap + 1.5) * ts), kCap);
    EXPECT_EQ(c.pump(ts), 1);  // exactly one, so nothing was carried over
    EXPECT_EQ(c.tick_count(), static_cast<std::uint64_t>(kCap + 1));
}

// ---------------------------------------------------------------------------
// Monotonicity + determinism under a stress mix
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_tick_count_monotonic_and_deterministic) {
    // Seeded LCG drives 600 pumps mixing zero/negative/tiny/huge dts, random
    // speed levels (including out-of-range) and pause toggles. Invariants:
    // tick_count never decreases and always advances by exactly pump()'s
    // return times the live multiplier, returns stay within [0, kCap], and two
    // schedulers fed the identical sequence stay bit-identical (determinism).
    Scheduler s1(32.0), s2(32.0);
    std::uint64_t x = 0x9E3779B97F4A7C15ull;  // fixed seed
    bool monotonic_ok = true, bounded_ok = true, deterministic_ok = true;
    bool paused = false;

    for (int step = 0; step < 600; ++step) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        const std::uint64_t r = x >> 33;

        if (r % 13 == 0) {
            const int level = static_cast<int>(r % 9) - 2;  // -2..6 exercises clamp
            s1.set_speed_level(level);
            s2.set_speed_level(level);
        }
        if (r % 29 == 0) {
            paused = !paused;
            s1.set_paused(paused);
            s2.set_paused(paused);
        }

        double dt;
        const std::uint64_t k = r % 100;
        if (k == 0)      dt = 1e6;                                   // huge stall
        else if (k < 5)  dt = 0.0;                                   // no time
        else if (k < 10) dt = -0.5 * static_cast<double>(r % 7);     // negative
        else             dt = (static_cast<double>(r % 4096) + 1.0) / 4096.0 * 0.05;

        const std::uint64_t before = s1.tick_count();
        const int mult = Scheduler::speed_multiplier(s1.speed_level());
        const int ret1 = s1.pump(dt);
        const int ret2 = s2.pump(dt);
        if (ret1 != ret2 || s1.tick_count() != s2.tick_count()) deterministic_ok = false;
        if (ret1 < 0 || ret1 > kCap) bounded_ok = false;
        if (s1.tick_count() < before ||
            s1.tick_count() != before + static_cast<std::uint64_t>(ret1) *
                                            static_cast<std::uint64_t>(mult)) {
            monotonic_ok = false;
        }
    }
    EXPECT(monotonic_ok);
    EXPECT(bounded_ok);
    EXPECT(deterministic_ok);
    EXPECT(s1.tick_count() > 0u);  // the mix actually produced ticks
}

// ---------------------------------------------------------------------------
// World time model (no install required: advance() never touches the grid)
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_world_default_week_length_24000) {
    // Pins the default ticks_per_week = 24000 scaled units (world.h: the
    // original's 720000 sim-ms week / 30 sim-ms per unit — 12 real minutes
    // at 1X) using capped pumps: every advance(1e9) at 1x is exactly kCap
    // ticks = kCap units, so week 1 lands exactly on call 24000/kCap.
    static_assert(24000 % Scheduler::kMaxCatchUp == 0,
                  "week boundary must land on a whole pump for this test");
    const int calls_per_week = 24000 / kCap;
    World w;
    bool caps_ok = true;
    for (int i = 1; i <= calls_per_week - 1; ++i) {
        if (w.advance(1e9) != kCap) caps_ok = false;
    }
    EXPECT(caps_ok);
    EXPECT_EQ(w.sim_ticks(), static_cast<std::uint64_t>(24000 - kCap));
    EXPECT_EQ(w.week(), 0u);   // one call short: still week 0
    EXPECT_EQ(w.advance(1e9), kCap);
    EXPECT_EQ(w.sim_ticks(), 24000u);
    EXPECT_EQ(w.week(), 1u);   // rolls exactly AT unit 24000
    for (int i = 1; i <= calls_per_week - 1; ++i) w.advance(1e9);
    EXPECT_EQ(w.week(), 1u);   // 47992 < 48000
    w.advance(1e9);
    EXPECT_EQ(w.sim_ticks(), 48000u);
    EXPECT_EQ(w.week(), 2u);   // second boundary exactly at 2 * 24000
}

GOC_TEST(p2sched_world_multiweek_and_paused_advance) {
    // Single advance crossing a week boundary, then no-op advances.
    // Quarter-tick offsets keep every pump 0.25 ticks clear of a boundary, so
    // the (non-dyadic) default 30 ms tick still yields exact tick counts.
    // (Bursts stay under kMaxCatchUp so nothing is clipped.)
    World w;
    w.set_ticks_per_week(4);
    const double ts = w.scheduler().tick_seconds();

    EXPECT_EQ(w.advance(5.25 * ts), 5);    // 5 ticks -> weeks 5/4 = 1
    EXPECT_EQ(w.sim_ticks(), 5u);
    EXPECT_EQ(w.week(), 1u);

    EXPECT_EQ(w.advance(3.25 * ts), 3);    // 8 ticks total -> week 2 exactly
    EXPECT_EQ(w.sim_ticks(), 8u);
    EXPECT_EQ(w.week(), 2u);

    // 0 dt / negative dt / paused scheduler: no ticks, week and count frozen.
    EXPECT_EQ(w.advance(0.25 * ts), 0);
    EXPECT_EQ(w.advance(0.0), 0);
    EXPECT_EQ(w.advance(-3.0), 0);
    w.scheduler().set_paused(true);
    EXPECT_EQ(w.advance(1e6), 0);
    EXPECT_EQ(w.advance(100.0 * ts), 0);
    EXPECT_EQ(w.sim_ticks(), 8u);
    EXPECT_EQ(w.week(), 2u);
    w.scheduler().set_paused(false);
    EXPECT_EQ(w.sim_ticks(), 8u);
    EXPECT_EQ(w.week(), 2u);
}

GOC_TEST(p2sched_world_week_speed_scaling) {
    // Weeks accrue on SCALED units (the original: city time += 30*tickScale,
    // autosave/weekly cadence arrives multiplier-times faster in wall-clock).
    // The same BASE tick total at 2x must therefore land twice the weeks.
    World a;  // speed 1x: 24 single-tick advances -> 24 units -> week 4
    a.set_ticks_per_week(6);
    const double ts = a.scheduler().tick_seconds();
    for (int i = 0; i < 24; ++i) a.advance(ts);
    EXPECT_EQ(a.sim_ticks(), 24u);
    EXPECT_EQ(a.week(), 4u);

    World b;  // speed 2x: same 24 base ticks -> 48 units -> week 8
    b.set_ticks_per_week(6);
    b.scheduler().set_speed_level(1);
    for (int i = 0; i < 24; ++i) b.advance(ts);
    EXPECT_EQ(b.sim_ticks(), 48u);
    EXPECT_EQ(b.week(), 8u);
    EXPECT_EQ(b.week(), 2 * a.week());
}

GOC_TEST(p2sched_world_zero_ticks_per_week_no_roll) {
    // ticks_per_week = 0 must disable week rollover entirely (world.cpp guards
    // `ticks_per_week_ > 0`; without it advance() would loop forever).
    World w;
    w.set_ticks_per_week(0);
    EXPECT_EQ(w.advance(1e9), kCap);
    EXPECT_EQ(w.advance(1e9), kCap);
    EXPECT_EQ(w.sim_ticks(), static_cast<std::uint64_t>(2 * kCap));  // 16
    EXPECT_EQ(w.week(), 0u);  // frozen, and the test finishing proves no hang

    // Re-enabling mid-run: weeks accrue from the historical base (0), so the
    // banked 16 units convert on the next advance: 17 units / 10 -> week 1.
    w.set_ticks_per_week(10);
    const double ts = w.scheduler().tick_seconds();
    EXPECT_EQ(w.advance(1.25 * ts), 1);
    EXPECT_EQ(w.sim_ticks(), 17u);
    EXPECT_EQ(w.week(), 1u);
    // Next boundary lands exactly at unit 20.
    EXPECT_EQ(w.advance(1.25 * ts), 1);   // 18
    EXPECT_EQ(w.advance(ts), 1);          // 19
    EXPECT_EQ(w.week(), 1u);
    w.advance(ts);                        // 20
    EXPECT_EQ(w.sim_ticks(), 20u);
    EXPECT_EQ(w.week(), 2u);
}

// ---------------------------------------------------------------------------
// World week rollover on the real Scene1 (install-guarded)
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_world_week_rolls_exact_scene1) {
    auto secs = p2sched_scene1_sections();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }

    World world;
    EXPECT(world.load(*secs));
    EXPECT_EQ(world.week(), 0u);
    EXPECT_EQ(world.sim_ticks(), 0u);

    // Small week so the roll is fast + deterministic: with ticks_per_week = 6,
    // after exactly N*6 units week() must equal N (roll happens AT the boundary
    // tick). advance(tick_seconds) at speed 1 is exactly 1 tick per call
    // (acc: 0 + ts -> one tick -> exactly 0 again), so week() == i/6 for all i.
    world.set_ticks_per_week(6);
    const double ts = world.scheduler().tick_seconds();
    for (int i = 1; i <= 25; ++i) {
        world.advance(ts);
        EXPECT_EQ(world.sim_ticks(), static_cast<std::uint64_t>(i));
        EXPECT_EQ(world.week(), static_cast<std::uint32_t>(i / 6));
    }
    EXPECT_EQ(world.week(), 4u);  // 25 units / 6 per week

    // Same scene at 8x: 3 single-tick advances bank 3*8 = 24 scaled units ->
    // week 4 after an EIGHTH of the wall-clock the 1x path needed (the
    // original's fast-forward pacing).
    World fast;
    EXPECT(fast.load(*secs));
    fast.set_ticks_per_week(6);
    fast.scheduler().set_speed_level(3);  // 8x
    const double dt8 = 1.25 * ts;   // one base tick per advance (+0.25 residue)
    for (int i = 0; i < 3; ++i) fast.advance(dt8);
    EXPECT_EQ(fast.sim_ticks(), 24u);
    EXPECT_EQ(fast.week(), 4u);
    EXPECT_EQ(fast.week(), world.week());
}

// ---------------------------------------------------------------------------
// Split pump (fixed-step discipline): begin_pump/consume_tick/drop_backlog
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_split_pump_primitives) {
    // begin_pump banks real time and returns the burst budget WITHOUT
    // crediting game time; consume_tick credits one tick at the LIVE
    // multiplier and drains one tick_dt. Dyadic 32 Hz rate keeps every
    // assertion exact.
    Scheduler s(32.0);
    const double ts = s.tick_seconds();
    EXPECT_EQ(s.begin_pump(0.5 * ts), 0);
    EXPECT_EQ(s.begin_pump(0.5 * ts), 1);   // banked halves add up
    EXPECT_EQ(s.tick_count(), 0u);          // budget alone credits nothing
    s.consume_tick();
    EXPECT_EQ(s.tick_count(), 1u);
    // Live-multiplier credit: the same consume at 10x books 10 units.
    s.set_speed_level(4);
    EXPECT_EQ(s.begin_pump(1.25 * ts), 1);
    s.consume_tick();
    EXPECT_EQ(s.tick_count(), 11u);
    s.set_speed_level(0);

    // Burst cap: a huge stall budgets exactly kMaxCatchUp and clips the
    // surplus backlog at begin_pump time (wall-time slew, never a tick
    // skip). Consuming the full budget drains the accumulator to exactly
    // zero: the half-tick probes prove no residue survived the stall.
    EXPECT_EQ(s.begin_pump(1e9), kCap);
    EXPECT_EQ(s.tick_count(), 11u);         // still nothing credited
    for (int i = 0; i < kCap; ++i) s.consume_tick();
    EXPECT_EQ(s.tick_count(), 11u + static_cast<std::uint64_t>(kCap));
    EXPECT_EQ(s.begin_pump(0.5 * ts), 0);
    EXPECT_EQ(s.begin_pump(0.5 * ts), 1);
    s.consume_tick();

    // drop_backlog: an early stop (the planning halt) discards banked
    // wall-clock, so nothing bursts on release.
    EXPECT_EQ(s.begin_pump(3.5 * ts), 3);
    s.consume_tick();                       // executed 1 of 3
    s.drop_backlog();
    EXPECT_EQ(s.begin_pump(0.75 * ts), 0);  // the 2.5-tick leftover is gone
    EXPECT_EQ(s.begin_pump(0.25 * ts), 1);

    // pump() == begin_pump() + consume_tick() x budget, bit-for-bit: feed
    // two schedulers the identical mixed sequence through each API.
    Scheduler p(32.0), q(32.0);
    std::uint64_t x = 0xC0FFEE123456789ull;
    bool same = true;
    for (int step = 0; step < 400; ++step) {
        x = x * 6364136223846793005ull + 1442695040888963407ull;
        const std::uint64_t r = x >> 33;
        if (r % 11 == 0) {
            const int lvl = static_cast<int>(r % 5);
            p.set_speed_level(lvl);
            q.set_speed_level(lvl);
        }
        const double dt = (r % 50 == 0)
                              ? 1e6
                              : (static_cast<double>(r % 2048) / 2048.0) * 0.06;
        const int rp = p.pump(dt);
        const int rq = q.begin_pump(dt);
        for (int i = 0; i < rq; ++i) q.consume_tick();
        if (rp != rq || p.tick_count() != q.tick_count()) same = false;
    }
    EXPECT(same);
    EXPECT(p.tick_count() > 0u);
}

// ---------------------------------------------------------------------------
// regression gate: sim state must be invariant under frame batching
// ---------------------------------------------------------------------------

GOC_TEST(p2sched_world_batching_invariance_scene1) {
    // THE CONTRACT: the sim is a pure
    // function of (state, tick_count). Wall-clock decides HOW MANY ticks a
    // frame runs — never WHICH sim work happens at a given tick. Two Scene1
    // worlds advance the same total tick count, one with uniform single-tick
    // pumps (a quiet 60 fps desktop), one with erratic multi-tick batches
    // including cap-hit stalls (a contended desktop); every weekly rollover
    // must fire at the exact crossing tick in both, leaving byte-identical
    // serialized state. Pre-fix, the rollover ran at the frame-batch
    // boundary and the batched world diverged (the run-6 extra racket /
    // shifted noise rolls signature).
    auto secs = p2sched_scene1_sections();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }

    const std::uint32_t kTpw = 240;   // fast weeks: ~4 rollovers in 1000 ticks
    const std::uint64_t kTicks = 1000;

    World a;
    EXPECT(a.load(*secs));
    a.set_ticks_per_week(kTpw);
    const double ts = a.scheduler().tick_seconds();
    while (a.sim_ticks() < kTicks) a.advance(ts);   // 1 tick per pump, exact

    World b;
    EXPECT(b.load(*secs));
    b.set_ticks_per_week(kTpw);
    // Erratic batching: quarter-offset multi-tick pumps + full-cap stalls
    // (1e9 hits kMaxCatchUp and drops the wall-clock backlog — the slew path
    // must not skip sim ticks either). Finish with single ticks to land on
    // exactly the same total.
    const double pattern[] = {3.25 * ts, 1e9, 5.25 * ts, 0.75 * ts,
                              7.25 * ts, 1e9, 2.5 * ts,  4.75 * ts};
    std::size_t pi = 0;
    while (b.sim_ticks() + Scheduler::kMaxCatchUp <= kTicks) {
        b.advance(pattern[pi % (sizeof(pattern) / sizeof(pattern[0]))]);
        ++pi;
    }
    while (b.sim_ticks() < kTicks) b.advance(ts);

    EXPECT_EQ(a.sim_ticks(), kTicks);
    EXPECT_EQ(b.sim_ticks(), kTicks);
    EXPECT_EQ(a.week(), b.week());
    EXPECT_EQ(a.week(), static_cast<std::uint32_t>(kTicks / kTpw));

    // Byte-level digest: serialize both worlds (same scene label, no view)
    // and compare images. Any batching leak — a rollover banked at a batch
    // boundary, a desynced heavy-phase alternator, a shifted RNG draw —
    // lands in entity positions / gang books / RNG state and flips bytes.
    const std::string pa = goctest::temp_fixture("goc_p2sched_detA");
    const std::string pb = goctest::temp_fixture("goc_p2sched_detB");
    EXPECT(goc::core::save_world_state(a, "det", pa, nullptr));
    EXPECT(goc::core::save_world_state(b, "det", pb, nullptr));
    auto ba = p2sched_read_file(pa);
    auto bb = p2sched_read_file(pb);
    EXPECT(ba.has_value());
    EXPECT(bb.has_value());
    if (ba && bb) {
        EXPECT_EQ(ba->size(), bb->size());
        std::size_t first_diff = SIZE_MAX;
        if (ba->size() == bb->size()) {
            for (std::size_t i = 0; i < ba->size(); ++i)
                if ((*ba)[i] != (*bb)[i]) { first_diff = i; break; }
        } else {
            first_diff = 0;
        }
        if (first_diff != SIZE_MAX)
            std::printf("  BATCHING LEAK: serialized state diverges at byte "
                        "0x%zX (uniform vs batched pumps, %llu ticks, %u-tick "
                        "weeks) - weekly work is not tick-exact\n",
                        first_diff,
                        static_cast<unsigned long long>(kTicks), kTpw);
        EXPECT_EQ(first_diff, SIZE_MAX);
    }
    std::error_code ec;
    fs::remove(pa, ec);
    fs::remove(pb, ec);
}

GOC_TEST(p2sched_world_reload_resets_week_base) {
    // Reloading a scenario resets week() to 0 and REBASES week_tick_base_
    // against the scheduler's persistent tick_count, so a reload never rolls
    // phantom weeks from the previous scenario's ticks.
    auto secs = p2sched_scene1_sections();
    if (!secs) { std::printf("  [skip] no install/Scene1.dat\n"); return; }

    World w;
    EXPECT(w.load(*secs));
    w.set_ticks_per_week(5);
    const double ts = w.scheduler().tick_seconds();
    for (int i = 0; i < 12; ++i) w.advance(ts);
    EXPECT_EQ(w.sim_ticks(), 12u);
    EXPECT_EQ(w.week(), 2u);  // 12/5 = 2, week_tick_base_ = 10

    // Reload the same scenario on the same World.
    EXPECT(w.load(*secs));
    EXPECT_EQ(w.week(), 0u);  // load() resets the counter itself
    // The scheduler keeps its lifetime tick count across load() (never reset).
    EXPECT_EQ(w.sim_ticks(), 12u);

    // One tick into the fresh scenario must still be week 0 (1 < 5).
    EXPECT_EQ(w.advance(1.25 * ts), 1);
    if (w.week() != 0u) {
        std::printf("  BUG: after reload + 1 tick, week()=%u (expected 0) - "
                    "World::load() resets week_tick_base_ to 0 instead of "
                    "rebasing it to scheduler().tick_count()\n", w.week());
    }
    EXPECT_EQ(w.week(), 0u);
    EXPECT_EQ(w.sim_ticks(), 13u);
}

// ---------------------------------------------------------------------------
// Coverage summary
// ---------------------------------------------------------------------------
// p2sched_tick_seconds_and_construction ....... tick_dt from tick_hz, defaults,
//     degenerate (0/negative) rates, 1 s pump clipped to the kMaxCatchUp burst.
// p2sched_speed_table_and_level_clamp ......... multiplier table {1,2,4,8,10},
//     out-of-range multiplier -> 1, level clamps to [0,4], tick_scale mirror.
// p2sched_fixed_step_exact_all_speeds ......... EXACT base-tick cadence + the
//     mult-scaled tick_count over 2048 dyadic pumps at every speed level.
// p2sched_accumulator_ends_exact_zero ......... zero-residue accumulator after
//     whole-tick totals (half-tick probes).
// p2sched_pause_yields_zero_and_discards_elapsed  pause -> 0 ticks, paused time
//     discarded, pre-pause partial tick retained.
// p2sched_zero_negative_dt_no_ticks ........... dt <= 0 runs nothing and leaves
//     the accumulator untouched.
// p2sched_speed_change_midrun_exact_totals .... exact scaled totals across
//     1x->8x->10x phase changes (12 / 116 / 236 units).
// p2sched_speed_change_preserves_partial_accumulator  banked REAL time survives
//     speed changes untouched (multiplier scales credit, not dt).
// p2sched_catchup_cap_bounds_single_pump ...... huge dt runs exactly kMaxCatchUp
//     base ticks at every speed; scaled count = mult * kMaxCatchUp.
// p2sched_catchup_cap_drop_vs_retain_boundary . kCap-0.5 retains the remainder;
//     kCap+0.5/kCap+1.5 hit the cap and drop the backlog (accumulator zeroed).
// p2sched_tick_count_monotonic_and_deterministic  600-step seeded stress: count
//     monotonic, delta == pump return * mult, returns bounded [0,kCap], two
//     instances bit-identical.
// p2sched_world_default_week_length_24000 ..... default ticks_per_week pinned:
//     week 1 exactly at unit 24000, week 2 at 48000 (720000 sim-ms / 30 ms).
// p2sched_world_multiweek_and_paused_advance .. one advance rolling a week;
//     0/negative dt and paused scheduler leave week/sim_ticks frozen.
// p2sched_world_week_speed_scaling ............ same base ticks at 2x roll 2x
//     the weeks (weeks track scaled units, the original's fast-forward pacing).
// p2sched_world_zero_ticks_per_week_no_roll ... ticks_per_week = 0 disables
//     rollover (no infinite loop); re-enabling converts banked units from base.
// p2sched_world_week_rolls_exact_scene1 ....... real Scene1: week() == N exactly
//     after N*ticks_per_week units (per-tick boundary sweep, and 8x pacing).
// p2sched_split_pump_primitives ............... Split pump: begin_pump
//     budgets without crediting, consume_tick credits at the live multiplier,
//     cap clips backlog (slew, no tick skip), drop_backlog discards banked
//     time, pump() == begin_pump + consume_tick x budget bit-for-bit.
// p2sched_world_batching_invariance_scene1 .... Regression gate: uniform
//     single-tick pumps vs erratic multi-tick batches (incl. cap-hit stalls)
//     over the same total tick count leave BYTE-IDENTICAL serialized worlds
//     (weekly commits tick-exact; alternator/RNG stream pacing-free).
// p2sched_world_reload_resets_week_base ....... reload rebases week_tick_base_
//     to the scheduler's persistent tick_count (no phantom weeks).
