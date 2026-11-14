// Movement-core tests: facing tables, Actions.xtx
// remap, stride-locked stepping with 96-px cell wrap, and ambient-wander
// invariants over a real scene.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/move/movement.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

// Root-cause probe: the recurring soak abort geometry — a gang
// member ordered from (85,47) toward the parked car at (100,47) on stock
// Scene1 stalled for the whole walk watchdog in EVERY round-2..4 soak
// (identical coordinates each week). Same-component far walks must make
// steady progress under directed movement — this pins whatever the walk
// planner does on that corridor, with a second generic far pair as
// control.
GOC_TEST(move_directed_far_walk_makes_progress) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    auto& mv = w->movement();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // Reuse a live person agent (bind() built agents for outdoor persons).
    std::size_t probe = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (!mv.walkable(e.fine_col, e.fine_row)) continue;
        probe = i;
        break;
    }
    EXPECT(probe != SIZE_MAX);
    if (probe == SIZE_MAX) return;
    struct Pair { int sc, sr, dc, dr; };
    const Pair pairs[] = {{85, 47, 100, 47}, {60, 70, 99, 82}};
    for (const Pair& p : pairs) {
        // Anchor the probe on the nearest walkable cell to the start.
        int sc = p.sc, sr = p.sr;
        bool ok = mv.walkable(sc, sr);
        for (int r = 1; r <= 3 && !ok; ++r)
            for (int dy = -r; dy <= r && !ok; ++dy)
                for (int dx = -r; dx <= r && !ok; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(p.sc + dx, p.sr + dy)) {
                        sc = p.sc + dx;
                        sr = p.sr + dy;
                        ok = true;
                    }
                }
        int dc = p.dc, dr = p.dr;
        bool okd = mv.walkable(dc, dr);
        for (int r = 1; r <= 3 && !okd; ++r)
            for (int dy = -r; dy <= r && !okd; ++dy)
                for (int dx = -r; dx <= r && !okd; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (mv.walkable(p.dc + dx, p.dr + dy)) {
                        dc = p.dc + dx;
                        dr = p.dr + dy;
                        okd = true;
                    }
                }
        EXPECT(ok && okd);
        if (!ok || !okd) continue;
        const bool reach = mv.reachable(sc, sr, dc, dr);
        std::printf("  (%d,%d)->(%d,%d): walkable both, reachable=%d\n", sc,
                    sr, dc, dr, reach ? 1 : 0);
        if (!reach) continue;   // component cut: the fetch precheck skips it
        // Both the 1X and the 10X fast-forward tick math (the soak failures
        // only reproduced at speed 4 — tick_scale 10 changes path
        // consumption and the shared plan-budget pressure).
        for (int lvl : {0, 4}) {
            all[probe].fine_col = static_cast<std::uint16_t>(sc);
            all[probe].fine_row = static_cast<std::uint16_t>(sr);
            all[probe].sub_x = 48;
            all[probe].sub_y = 48;
            mv.ensure_agent(probe);
            mv.set_controlled(probe, true);
            EXPECT(mv.order_goto(probe, dc, dr));
            w->scheduler().set_speed_level(lvl);
            int arrived_at = -1;
            int reissues = 0;
            const std::uint64_t t0 = w->sim_ticks();
            while (static_cast<int>(w->sim_ticks() - t0) < 12000) {
                w->advance(0.05);
                if (mv.goto_arrived(probe)) {
                    arrived_at = static_cast<int>(w->sim_ticks() - t0);
                    break;
                }
                if (mv.goto_done(probe)) {
                    ++reissues;   // gave up: re-issue like the journey leg
                    EXPECT(mv.order_goto(probe, dc, dr));
                }
            }
            const int d_end = std::max(
                std::abs(static_cast<int>(all[probe].fine_col) - dc),
                std::abs(static_cast<int>(all[probe].fine_row) - dr));
            std::printf("  speed %d: arrived_at=%d units, reissues=%d, end "
                        "(%u,%u) d=%d\n",
                        lvl, arrived_at, reissues, all[probe].fine_col,
                        all[probe].fine_row, d_end);
            EXPECT(arrived_at >= 0);
            mv.set_controlled(probe, false);
        }
    }
}

GOC_TEST(move_facing_tables_match_spec) {
    using goc::core::MovementSystem;
    // Spec §5.4 t8: (-1,-1)->2 (-1,0)->1 (-1,+1)->0 (0,-1)->3 (0,+1)->7
    //              (+1,-1)->4 (+1,0)->5 (+1,+1)->6
    EXPECT_EQ(MovementSystem::facing_from_delta(-1, -1), 2);
    EXPECT_EQ(MovementSystem::facing_from_delta(-1, 0), 1);
    EXPECT_EQ(MovementSystem::facing_from_delta(-1, 1), 0);
    EXPECT_EQ(MovementSystem::facing_from_delta(0, -1), 3);
    EXPECT_EQ(MovementSystem::facing_from_delta(0, 1), 7);
    EXPECT_EQ(MovementSystem::facing_from_delta(1, -1), 4);
    EXPECT_EQ(MovementSystem::facing_from_delta(1, 0), 5);
    EXPECT_EQ(MovementSystem::facing_from_delta(1, 1), 6);
    // flip = t8f: mirror table.
    EXPECT_EQ(MovementSystem::flip_from_delta(-1, -1), 6);
    EXPECT_EQ(MovementSystem::flip_from_delta(1, 1), 2);
    EXPECT_EQ(MovementSystem::flip_from_delta(0, -1), 7);
}

GOC_TEST(move_actions_table_row0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    EXPECT(t.has_value());
    if (!t) return;
    // Row 0 (standard set): walk=0, run=7, stand=15, flee=7, death(col 13)=55.
    EXPECT_EQ(t->anim_for(0, 0), 0);
    EXPECT_EQ(t->anim_for(0, 1), 7);
    EXPECT_EQ(t->anim_for(0, 2), 15);
    EXPECT_EQ(t->anim_for(0, 3), 7);
    EXPECT_EQ(t->anim_for(0, 13), 55);
    // Row 11 (knife) is all -1 -> falls back to the column's first set row.
    EXPECT_EQ(t->anim_for(11, 0), t->anim_for(0, 0));
    // Out-of-range action -> 0.
    EXPECT_EQ(t->anim_for(0, 99), 0);
}

// Defect regressions (walk-through-buildings + walk-through-fences):
// pedestrian walkability is type-based first (GetType()==0 gates all
// routers) — single-level BUILT cells (railway-
// corridor shells, 1-storey shops, lots) must block. Within type 0 the cell
// rule is data-driven (v0.13.24): attr bit0 pavement / bit1 road-net cells
// pass (lanes, kerbs, alleys, medians, boulevard 54s — persons cross roads),
// cells with a nonzero section-11 walk-quadrant row pass (kerb art on attr-0
// cells, e.g. the church-seam alleys), and everything else blocks — that is
// exactly the ground/park family 56..63 (park greens, FENCED YARDS,
// forecourts; the old `shape < 68` rule admitted them and pedestrians cut
// through fence lines), the median crossing 39, and the river family 68+.
GOC_TEST(move_walkability_is_type_based) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& grid = *w->grid();
    const auto& mv = w->movement();

    std::size_t built_single_level = 0, built_walkable = 0;
    std::size_t road_land = 0, road_blocked = 0;      // attr bit0/bit1 cells
    std::size_t ground = 0, ground_walkable = 0;      // shapes 56..63, attr 0
    std::size_t alleys = 0, alleys_blocked = 0;       // shape 41 (any attr)
    std::size_t water = 0, water_walkable = 0;
    for (const goc::core::Cell& c : grid.cells()) {
        const bool walk = mv.walkable(c.fine_col, c.fine_row);
        if (c.type != 0) {
            if (c.levels.size() <= 1) ++built_single_level;
            if (walk) ++built_walkable;         // ANY built cell must block
        } else if (c.shape >= 68) {
            ++water;                            // river family (bank/open water)
            if (walk) ++water_walkable;
        } else if (c.shape == 41) {
            ++alleys;                           // incl. attr-0 church seams
            if (!walk) ++alleys_blocked;
        } else if ((c.attr & 0x03) != 0) {
            ++road_land;                        // pavement/road-net land
            if (!walk) ++road_blocked;
        } else if (c.shape >= 56 && c.shape <= 63) {
            ++ground;                           // greens/yards/forecourts
            if (walk) ++ground_walkable;
        }
    }
    std::printf("  built(1-level)=%zu builtWalkable=%zu road=%zu roadBlocked=%zu"
                " ground=%zu groundWalkable=%zu alleys=%zu alleysBlocked=%zu"
                " water=%zu waterWalkable=%zu\n",
                built_single_level, built_walkable, road_land, road_blocked,
                ground, ground_walkable, alleys, alleys_blocked, water,
                water_walkable);
    EXPECT(built_single_level > 1000u);   // Scene1: ~1.7k shells the proxy admitted
    EXPECT_EQ(built_walkable, 0u);
    EXPECT(road_land > 18000u);           // lanes/corners/kerbs/medians/54s
    EXPECT_EQ(road_blocked, 0u);          // road crossing keeps working
    EXPECT(ground > 2000u);               // Scene1: 2,490 green/yard cells
    EXPECT_EQ(ground_walkable, 0u);       // pedestrians stay out of greens
    EXPECT(alleys > 800u);
    EXPECT_EQ(alleys_blocked, 0u);        // quadrant row keeps attr-0 seams open
    EXPECT(water > 500u);
    EXPECT_EQ(water_walkable, 0u);
}

// Directed movement routes AROUND built cells: order a walker across a
// single-level built cell's row and assert every cell it ever occupies is
// type 0 (the old proxy let the BFS route straight through the building).
GOC_TEST(move_directed_goto_never_crosses_built_cells) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& grid = *w->grid();
    auto& mv = w->movement();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // Fresh controlled test walker (anim_set 0 = standard walk anims).
    goc::core::Entity probe;
    probe.id = 0xFFF00001u;
    probe.kind = goc::core::EntityKind::Person;
    probe.sub_x = 48;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);

    goc::core::Msvc1998Rng rng(7u);
    std::size_t tried = 0, done = 0, on_built_ticks = 0;
    for (const goc::core::Cell& c : grid.cells()) {
        if (done) break;
        if (c.type == 0 || c.levels.size() > 1) continue;   // 1-level built only
        const int fc = c.fine_col, fr = c.fine_row;
        // Destination 3 cells east of the start: beyond the radius-2
        // pocket-escape ring, so arrival can only come from a walked detour.
        if (!mv.walkable(fc - 1, fr) || !mv.walkable(fc + 1, fr) ||
            !mv.walkable(fc + 2, fr))
            continue;
        if (++tried > 12) break;   // plenty of candidates on Scene1
        all[pi].fine_col = static_cast<std::uint16_t>(fc - 1);
        all[pi].fine_row = static_cast<std::uint16_t>(fr);
        all[pi].sub_x = 48;
        all[pi].sub_y = 48;
        EXPECT(mv.order_goto(pi, fc + 2, fr));
        for (int t = 0; t < 600 && !mv.goto_done(pi); ++t) {
            mv.tick(const_cast<goc::core::EntityStore&>(w->entities()), rng, 1);
            const goc::core::Cell* at = grid.at(all[pi].fine_col, all[pi].fine_row);
            EXPECT(at != nullptr);
            if (at && at->type != 0) ++on_built_ticks;
        }
        if (mv.goto_arrived(pi)) ++done;   // flanks in one component: arrived
        mv.cancel_goto(pi);
    }
    std::printf("  candidates tried=%zu arrived=%zu onBuiltTicks=%zu\n",
                tried, done, on_built_ticks);
    EXPECT(done > 0u);                 // at least one detour route completed
    EXPECT_EQ(on_built_ticks, 0u);     // and never stood on a built cell
}

// Defect regression (1X "run speed"): with the real PeopleSprites stride
// bytes wired, a walking person covers one 96-px cell in ~48 HEAVY steps at
// tick_scale 1 (spec §5.2: 2 px per update from the anim-0 rate bytes).
// MovementSystem::tick is the heavy-phase primitive — the master update
// calls it every OTHER 30 ms base tick (city+0x86F8, sub_663EF0), so 48
// heavy steps = 96 base ticks = ~2.88 s per cell in wall-clock at 1X (the
// world-level cadence is asserted by move_master_update_half_tick_cadence).
// Walk action must map to anim 0 (walk), never 7 (run).
GOC_TEST(move_walk_speed_matches_spec_pace) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    EXPECT(actions.has_value());
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    auto bank = pal ? goc::assets::PeopleBank::load(
                          (fs::path(GOC_GAME_ROOT) / "Graphics" /
                           "PeopleSprites.dat").string(), *pal)
                    : std::nullopt;
    if (!bank) { std::printf("  (skipped: no people bank)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !actions) return;
    w->set_actions_table(&*actions);

    goc::core::AnimBankShape shapes(bank->anim_count());
    for (std::size_t a = 0; a < bank->anim_count(); ++a) {
        const goc::assets::PeopleAnim& anim = bank->anim(a);
        shapes[a].resize(anim.size());
        for (std::size_t f = 0; f < anim.size(); ++f) {
            shapes[a][f].n_frames =
                static_cast<std::uint8_t>(anim[f].frames.size());
            shapes[a][f].strides.assign(anim[f].rates.begin(),
                                        anim[f].rates.end());
        }
    }
    w->set_anim_shapes(std::move(shapes));

    const auto& grid = *w->grid();
    auto& mv = w->movement();
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();

    // A clear straight 5-cell eastward run (wobble room on both sides).
    // The run row is PAVEMENT (+0x28 bit 0, shape <= 0x36) so the
    // System A router walks it as one straight leg (0x564850's first-axis
    // probe and step test) — a quadrant-only cell would turn the crawler.
    int rc = -1, rr = -1;
    for (const goc::core::Cell& c : grid.cells()) {
        bool ok = true;
        for (int i = 0; i <= 4 && ok; ++i)
            for (int dr = -1; dr <= 1 && ok; ++dr)
                if (!mv.walkable(c.fine_col + i, c.fine_row + dr)) ok = false;
        for (int i = 0; i <= 4 && ok; ++i) {
            const auto* p = grid.at(c.fine_col + i, c.fine_row);
            // No boulevard / median cell (54 / 37 / 38 force a
            // run, 0x5D2740 L776) — this pins the WALK pace.
            ok = p && p->type == 0 && (p->attr & 1) && p->shape <= 0x36 &&
                 p->shape != 54 && p->shape != 37 && p->shape != 38;
        }
        if (ok) { rc = c.fine_col; rr = c.fine_row; break; }
    }
    EXPECT(rc >= 0);
    if (rc < 0) return;

    goc::core::Entity probe;
    probe.id = 0xFFF00002u;
    probe.kind = goc::core::EntityKind::Person;
    probe.fine_col = static_cast<std::uint16_t>(rc);
    probe.fine_row = static_cast<std::uint16_t>(rr);
    probe.sub_x = 48;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);
    EXPECT(mv.order_goto(pi, rc + 4, rr));

    goc::core::Msvc1998Rng rng(3u);
    int ticks = 0;
    std::uint8_t walk_anim_seen = 0xFF;
    while (!mv.goto_done(pi) && ticks < 400) {
        mv.tick(const_cast<goc::core::EntityStore&>(w->entities()), rng, 1);
        ++ticks;
        if (all[pi].action == 0) walk_anim_seen = all[pi].anim_id;
    }
    EXPECT(mv.goto_arrived(pi));
    // Walk action (0) must resolve to anim row 0 (2-px strides), not 7 (run).
    EXPECT_EQ(walk_anim_seen, 0);
    // 4 cells x 96 px at 2 px per heavy step = ~192 steps (+ jitter +
    // arrival step). One heavy step = 2 base ticks = 60 ms at 1X, so this is
    // ~2.88 s/cell in wall-clock. Fail loudly outside 2.62..3.27 s/cell.
    std::printf("  4-cell goto: %d heavy steps (%.2f s/cell at 60 ms/step)\n",
                ticks, ticks * 0.060 / 4.0);
    EXPECT(ticks >= 175 && ticks <= 218);
}

// THE half-tick cadence (user report v0.12.x "everything slightly too fast"):
// sub_663EF0 gates the whole big-family entity walk (person Update vt+0x4C)
// on the city+0x86F8 alternator — flag==1 runs the walk and clears it,
// flag==0 just sets it (g2ida/decomp/sub_663EF0_663EF0.c @0x664313/0x664CEB;
// "entity updates run every other 30 ms tick ~16.6 Hz"). So
// in WORLD ticks (30 ms base) a walking person covers one 96-px cell in ~96
// ticks (~2.88 s at 1X) — twice the heavy-step count of the raw mover test
// above. Regression bound: the pre-fix recode stepped movement every base
// tick (~48 ticks/cell = 1.44 s/cell), which this test rejects.
GOC_TEST(move_master_update_half_tick_cadence) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    EXPECT(actions.has_value());
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !actions) return;
    w->set_actions_table(&*actions);
    // No anim shapes wired: the mover's fallback is the same 12-frame/2-px
    // walk row the PeopleSprites bank carries, so pace is identical.

    const auto& grid = *w->grid();
    auto& mv = w->movement();

    // A clear straight 5-cell eastward run (wobble room on both sides).
    // The run row is PAVEMENT (+0x28 bit 0, shape <= 0x36) so the
    // System A router walks it as one straight leg (0x564850's first-axis
    // probe and step test) — a quadrant-only cell would turn the crawler.
    int rc = -1, rr = -1;
    for (const goc::core::Cell& c : grid.cells()) {
        bool ok = true;
        for (int i = 0; i <= 4 && ok; ++i)
            for (int dr = -1; dr <= 1 && ok; ++dr)
                if (!mv.walkable(c.fine_col + i, c.fine_row + dr)) ok = false;
        for (int i = 0; i <= 4 && ok; ++i) {
            const auto* p = grid.at(c.fine_col + i, c.fine_row);
            // No boulevard / median cell (54 / 37 / 38 force a
            // run, 0x5D2740 L776) — this pins the WALK pace.
            ok = p && p->type == 0 && (p->attr & 1) && p->shape <= 0x36 &&
                 p->shape != 54 && p->shape != 37 && p->shape != 38;
        }
        if (ok) { rc = c.fine_col; rr = c.fine_row; break; }
    }
    EXPECT(rc >= 0);
    if (rc < 0) return;

    goc::core::Entity probe;
    probe.id = 0xFFF00003u;
    probe.kind = goc::core::EntityKind::Person;
    probe.fine_col = static_cast<std::uint16_t>(rc);
    probe.fine_row = static_cast<std::uint16_t>(rr);
    probe.sub_x = 48;
    probe.sub_y = 48;
    const_cast<goc::core::EntityStore&>(w->entities()).add(probe);
    const std::size_t pi = w->entities().size() - 1;
    mv.ensure_agent(pi);
    mv.set_controlled(pi, true);
    EXPECT(mv.order_goto(pi, rc + 4, rr));

    // Drive through the WORLD tick loop (debug_run_ticks applies the
    // heavy-phase alternator exactly like advance()). While the walker is on
    // its way, sample the ambient cars' per-tick path length: the small
    // family (vt+0x38) is NOT gated — cars step typeRec walk speed 3 px
    // (car B 4) EVERY base tick, ~0.96 s/cell.
    const auto& all2 = w->entities().all();
    std::vector<std::size_t> car_idx;
    for (std::size_t i = 0; i < all2.size(); ++i)
        if (all2[i].kind == goc::core::EntityKind::Vehicle &&
            all2[i].raw_tag == 13 && all2[i].gang < 0)
            car_idx.push_back(i);
    std::vector<std::int64_t> cx(car_idx.size()), cy(car_idx.size());
    std::vector<std::int64_t> cdist(car_idx.size(), 0);
    const auto world_px = [&](const goc::core::Entity& e, std::int64_t& x,
                              std::int64_t& y) {
        x = static_cast<std::int64_t>(e.fine_col) * 96 + e.sub_x;
        y = static_cast<std::int64_t>(e.fine_row) * 96 + e.sub_y;
    };
    for (std::size_t k = 0; k < car_idx.size(); ++k)
        world_px(all2[car_idx[k]], cx[k], cy[k]);

    int base_ticks = 0;
    while (!mv.goto_done(pi) && base_ticks < 800) {
        w->debug_run_ticks(1);
        ++base_ticks;
        for (std::size_t k = 0; k < car_idx.size(); ++k) {
            std::int64_t x = 0, y = 0;
            world_px(all2[car_idx[k]], x, y);
            // Chebyshev: the axis step IS the speed; the ±1 cross-axis
            // lane-converge nudge must not inflate it.
            const std::int64_t d =
                std::max(std::abs(x - cx[k]), std::abs(y - cy[k]));
            if (d < 48) cdist[k] += d;   // skip edge-recycle teleports
            cx[k] = x;
            cy[k] = y;
        }
    }
    EXPECT(mv.goto_arrived(pi));
    std::printf("  4-cell goto via world: %d base ticks (%.2f s/cell at 30 ms)\n",
                base_ticks, base_ticks * 0.030 / 4.0);
    // ~384 base ticks nominal (2.88 s/cell); the pre-fix full-rate stepping
    // finished in ~192 (1.44 s/cell) and must fail this window.
    EXPECT(base_ticks >= 350 && base_ticks <= 437);

    // Vehicle cadence: cruise-speed cars must live in the 3..4 px/base-tick
    // band (jams/turn waits pull the average down, so take the fleet's
    // fastest mover). A future half-rate (1.5-2) or doubled (6-8) vehicle
    // step both land far outside the window.
    if (!car_idx.empty() && base_ticks > 0) {
        double best = 0.0;
        for (std::size_t k = 0; k < car_idx.size(); ++k) {
            const double v = static_cast<double>(cdist[k]) / base_ticks;
            if (v > best) best = v;
        }
        std::printf("  fastest ambient car: %.2f px/base tick (%.2f s/cell)\n",
                    best, best > 0.0 ? 96.0 / best * 0.030 : 0.0);
        EXPECT(best >= 2.5 && best <= 4.5);
    }
}

// v0.13.24 defect regression (user report: "pedestrians walk through
// fences"). Violation model, checked with a strict-model reference system
// while the WORLD under test runs either walkability model:
//   ground violation — a walker stands on a type-0 cell the strict model
//     blocks (park greens, fenced-yard grass, medians-cross, river family)
//     AFTER having stood on strict-walkable ground — i.e. it WENT IN.
//     (Authored actors may START inside a fenced yard — the Scene1 HQ crew
//     does — and walking OUT through the gate is the graceful exit, not a
//     violation.)
//   fence-edge violation — a walk step crosses a cell edge through a fenced
//     half (street-furniture wall/fence props, edge_blocked_bits): X
//     crossings judged at the pre-move sub_y, Y crossings at the post-X
//     sub_x — the mover's own decision order.
// Phase A runs the legacy (pre-fix) model and must SEE violations (the
// detector works; the numbers are the before-counts for the changelog);
// phase B runs the shipping model and must see ZERO.
GOC_TEST(move_pedestrians_respect_fences_and_greens) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }

    struct Counts {
        std::size_t ground_ticks = 0, edge_crossings = 0;
        std::size_t violators = 0, walkers_moved = 0;
    };
    const auto run_phase = [&](bool legacy, bool full_advance,
                               Counts& out) -> bool {
        auto w = load_world("Scene1");
        if (!w) return false;
        w->movement().set_legacy_walkability(legacy);
        // The opening plan can hire, so it runs before the vectors below
        // take the store's size.
        if (full_advance) w->advance(0.0);
        // Strict reference for the violation predicate (never ticked).
        goc::core::MovementSystem ref;
        ref.set_grid(&*w->grid());
        const auto& grid = *w->grid();
        const auto& all = w->entities().all();

        std::vector<std::pair<std::uint32_t, std::uint32_t>> start(all.size()),
            prev(all.size());
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            const auto wx = static_cast<std::uint32_t>(e.fine_col) * 96u + e.sub_x;
            const auto wy = static_cast<std::uint32_t>(e.fine_row) * 96u + e.sub_y;
            start[i] = prev[i] = {wx, wy};
        }
        std::vector<std::uint8_t> violated(all.size(), 0);
        std::vector<std::uint8_t> was_outside(all.size(), 0);

        if (full_advance) w->scheduler().set_paused(false);
        const int kTicks = 1600;   // ~48 s of sim; civilians well underway
        for (int t = 0; t < kTicks; ++t) {
            // full_advance runs the WHOLE World::advance pipeline (justice,
            // meetings, reactive, violence — every system that can move a
            // person), one 30 ms base tick per iteration; the plain phase
            // isolates the movement/civilian systems via debug_run_ticks.
            if (full_advance)
                w->advance(0.030);
            else
                w->debug_run_ticks(1);
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto& e = all[i];
                if (e.kind != goc::core::EntityKind::Person || !e.alive ||
                    e.aboard || e.custody || !e.on_map())
                    continue;
                const auto wx =
                    static_cast<std::uint32_t>(e.fine_col) * 96u + e.sub_x;
                const auto wy =
                    static_cast<std::uint32_t>(e.fine_row) * 96u + e.sub_y;
                const auto [pwx, pwy] = prev[i];
                prev[i] = {wx, wy};
                if (wx == start[i].first && wy == start[i].second)
                    continue;   // authored placement never moved: not a walker
                // -- ground check (strict model) --
                const goc::core::Cell* at = grid.at(e.fine_col, e.fine_row);
                const bool on_strict_walk =
                    ref.walkable(e.fine_col, e.fine_row);
                if (on_strict_walk) was_outside[i] = 1;
                if (at && at->type == 0 && !on_strict_walk && was_outside[i]) {
                    ++out.ground_ticks;
                    violated[i] = 1;
                }
                // -- edge check: axis-adjacent cell changes only (teleports
                //    move > 1 cell or change both axes by > 1) --
                const int pc = static_cast<int>(pwx / 96u),
                          pr = static_cast<int>(pwy / 96u);
                const int cc = static_cast<int>(wx / 96u),
                          cr = static_cast<int>(wy / 96u);
                const int dc = cc - pc, dr = cr - pr;
                if (dc == 0 && dr == 0) continue;
                if (dc < -1 || dc > 1 || dr < -1 || dr > 1) continue;
                if (dc != 0) {   // X crossing at the pre-move sub_y
                    const std::uint8_t eb = ref.edge_blocked_bits(pc, pr, dc, 0);
                    const std::uint8_t half =
                        (static_cast<int>(pwy % 96u) < 48) ? 1 : 2;
                    if ((eb & half) != 0) {
                        ++out.edge_crossings;
                        violated[i] = 1;
                    }
                }
                if (dr != 0) {   // Y crossing at the post-X sub_x
                    const std::uint8_t eb =
                        ref.edge_blocked_bits(pc + dc, pr, 0, dr);
                    const std::uint8_t half =
                        (static_cast<int>(wx % 96u) < 48) ? 1 : 2;
                    if ((eb & half) != 0) {
                        ++out.edge_crossings;
                        violated[i] = 1;
                    }
                }
            }
        }
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (violated[i]) ++out.violators;
            if (all[i].kind == goc::core::EntityKind::Person &&
                (prev[i] != start[i]))
                ++out.walkers_moved;
        }
        return true;
    };

    Counts before, after, live;
    EXPECT(run_phase(true, false, before));
    std::printf("  BEFORE (legacy walkability): groundTicks=%zu edgeCross=%zu"
                " violators=%zu walkers=%zu\n",
                before.ground_ticks, before.edge_crossings, before.violators,
                before.walkers_moved);
    EXPECT(before.ground_ticks + before.edge_crossings > 0u);   // detector sees the bug
    EXPECT(before.walkers_moved > 100u);

    EXPECT(run_phase(false, false, after));
    std::printf("  AFTER  (quadrant + fence edges): groundTicks=%zu"
                " edgeCross=%zu violators=%zu walkers=%zu\n",
                after.ground_ticks, after.edge_crossings, after.violators,
                after.walkers_moved);
    EXPECT_EQ(after.ground_ticks, 0u);
    EXPECT_EQ(after.edge_crossings, 0u);
    EXPECT(after.walkers_moved > 100u);   // fix must not freeze the city

    // Full-pipeline sweep: every person-moving system (justice escorts,
    // meetings, reactive/violence, week systems) rides World::advance —
    // none may put a walker inside a fence-blocked cell either.
    EXPECT(run_phase(false, true, live));
    std::printf("  AFTER  (full advance pipeline): groundTicks=%zu"
                " edgeCross=%zu violators=%zu walkers=%zu\n",
                live.ground_ticks, live.edge_crossings, live.violators,
                live.walkers_moved);
    EXPECT_EQ(live.ground_ticks, 0u);
    EXPECT_EQ(live.edge_crossings, 0u);
}

GOC_TEST(move_ambient_walkers_stay_on_walkable_cells) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    if (actions) {
        w->set_actions_table(&*actions);
        // Rebind so anim transitions use the table (load ran before it was set).
        w->movement().set_actions(&*actions);
    }

    // (sec. 3): this pin's wanderers were the section-14 tag-12
    // records, which are vans and no longer on foot. The same 80 positions
    // carry explicit neutral walkers, so the wander code stays under test at
    // the same strength.
    {
        auto& store = const_cast<goc::core::EntityStore&>(w->entities());
        std::vector<goc::core::Entity> probes;
        for (const auto& e : store.all()) {
            if (e.kind != goc::core::EntityKind::Vehicle || e.raw_tag != 12) continue;
            goc::core::Entity p;
            p.id = 0xFFF1C000u + static_cast<std::uint32_t>(probes.size());
            p.kind = goc::core::EntityKind::Person;
            p.raw_tag = 12;
            p.gang = -1;
            p.fine_col = e.fine_col;
            p.fine_row = e.fine_row;
            p.sub_x = 48;
            p.sub_y = 48;
            probes.push_back(p);
        }
        EXPECT_EQ(probes.size(), 80u);
        for (const auto& p : probes) store.add(p);
        w->movement().bind(store);
    }
    // Snapshot outdoor persons before ticking (keyed by index; ids collide).
    // Tag-16 civilians are excluded: the population director controls them
    // and this test ticks the movement system alone.
    std::map<std::size_t, std::pair<int, int>> before;
    {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind == goc::core::EntityKind::Person && e.raw_tag != 16 &&
                !e.aboard &&   // hidden car drivers are riders, not walkers
                w->movement().walkable(e.fine_col, e.fine_row))
                before[i] = {e.fine_col * 96 + e.sub_x, e.fine_row * 96 + e.sub_y};
        }
    }
    // Scene1 stock: ~35 non-civilian persons start on genuinely walkable
    // (type-0) cells. The old ">100" bound counted police placed INSIDE
    // single-level station shells that the buggy levels-proxy called
    // walkable; those are indoors and correctly get no ambient agent now.
    EXPECT(before.size() > 10u);

    // Run 2000 ticks of ambient movement.
    goc::core::Msvc1998Rng rng(1u);
    for (int t = 0; t < 2000; ++t)
        w->movement().tick(const_cast<goc::core::EntityStore&>(w->entities()), rng, 1);

    std::size_t moved = 0, off_walkable = 0, bad_facing = 0;
    for (const auto& [idx, pos] : before) {
        const auto& e = w->entities().all()[idx];
        const int wx = e.fine_col * 96 + e.sub_x, wy = e.fine_row * 96 + e.sub_y;
        if (std::abs(wx - pos.first) + std::abs(wy - pos.second) > 4) ++moved;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) ++off_walkable;
        if (e.facing > 7) ++bad_facing;
        EXPECT(e.sub_x >= 0 && e.sub_x < 96);
        EXPECT(e.sub_y >= 0 && e.sub_y < 96);
    }
    if (moved == 0 || off_walkable != 0 || bad_facing != 0)
        std::printf("  moved=%zu off=%zu badfacing=%zu of %zu walkers\n",
                    moved, off_walkable, bad_facing, before.size());
    EXPECT(moved > before.size() / 4);   // most walkers wandered
    EXPECT_EQ(off_walkable, 0u);         // never step onto built cells
    EXPECT_EQ(bad_facing, 0u);
}
