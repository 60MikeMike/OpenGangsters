// Population-director tests: all stock
// civilians depart once the sim runs; steady state has most walking; they
// travel between buildings city-wide (not adjacent-cell wander). Review
// 2026-11 the rec20 door table (locations.dat stage 3) pinned
// byte-exact, and the 0x6071E0 door exits / the 0x606840 errand roll.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/move/civilian_director.h"
#include "core/move/river_course.h"
#include "core/move/template_exits.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "sha256.h"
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

GOC_TEST(population_civilians_bound_and_depart) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Scene1: 1,996 tag-16 civilians (§validation).
    EXPECT_EQ(w->civilians().civilian_count(), 1996u);
    EXPECT_EQ(w->civilians().walking_count(), 0u);   // t=0: everyone inside

    // After the first slot (~1000 ticks) everyone has departed; steady state
    // is overwhelmingly walking (oracle: ~99.4%).
    w->debug_run_ticks(2500);
    const std::size_t walking = w->civilians().walking_count();
    std::printf("  walking after 2500 ticks: %zu / %zu\n", walking,
                w->civilians().civilian_count());
    EXPECT(walking > 1700u);

    // Walkers are out on walkable street cells with sane sub positions.
    std::size_t outdoors = 0;
    for (const auto& e : w->entities().all()) {
        if (e.raw_tag != 16 || e.kind != goc::core::EntityKind::Person) continue;
        if (w->movement().walkable(e.fine_col, e.fine_row)) ++outdoors;
        EXPECT(e.sub_x >= 0 && e.sub_x < 96);
        EXPECT(e.sub_y >= 0 && e.sub_y < 96);
    }
    std::printf("  outdoors: %zu\n", outdoors);
    EXPECT(outdoors > 1500u);
}

// Police force stays bounded and dispersed: the
// scenario's roster is FIXED — Scene1 bakes 377 constables + 1 sergeant,
// stacked inside two station cells. The weekly department upkeep replenishes
// at most to that baseline, only the small beat allocation (Economics.xtx
// Police HQ "min/max Police Patrol" 2..6 per station) walks the streets, and
// the reserve waits inside. Regression for the plaza-swarm defect where every
// constable patrolled radius 6 around one station cell (301 police in one
// 13x13 window).
GOC_TEST(population_police_force_bounded) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const auto police_total = [&] {
        std::size_t n = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.raw_tag >= 17 &&
                e.raw_tag <= 20 && e.alive)
                ++n;
        return n;
    };
    // Max STREET police within any 13x13 fine-cell window (the visible plaza
    // test — the indoor station roster is occluded by its building, like the
    // original's stacked constables).
    const auto densest_window = [&] {
        std::vector<std::pair<int, int>> pos;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.raw_tag >= 17 &&
                e.raw_tag <= 20 && e.on_map() &&
                w->movement().walkable(e.fine_col, e.fine_row))
                pos.push_back({e.fine_col, e.fine_row});
        std::size_t best = 0;
        for (const auto& c : pos) {
            std::size_t n = 0;
            for (const auto& o : pos)
                if (std::abs(o.first - c.first) <= 6 &&
                    std::abs(o.second - c.second) <= 6)
                    ++n;
            if (n > best) best = n;
        }
        return best;
    };
    // Officers out on the streets (walkable cells); the reserve stands
    // inside the station buildings (built cells).
    const auto outdoors = [&] {
        std::size_t n = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.raw_tag >= 17 &&
                e.raw_tag <= 20 && e.on_map() &&
                w->movement().walkable(e.fine_col, e.fine_row))
                ++n;
        return n;
    };

    const std::size_t baseline = police_total();
    EXPECT_EQ(baseline, 378u);   // 377 constables + 1 sergeant (section 15)

    // The whole force must NOT converge on one plaza: at load only the beat
    // allocation leaves the stations (the stacked roster itself sits on the
    // two station cells, which are indoors, not a street window).
    w->debug_run_ticks(1500);   // beats under way
    const std::size_t out0 = outdoors();
    std::printf("  after 1500 ticks: outdoors=%zu densest=%zu\n", out0,
                densest_window());
    EXPECT(out0 <= 40u);   // ~5..13 beats + responders, NOT hundreds

    // 10 weeks at 10X fast-forward (the live-repro conditions: speed level 4
    // = tick scale 10, REAL 12,000-tick weeks) with the AI running (crime ->
    // alerts -> arrests): the count stays at the scenario baseline (replenish
    // never exceeds it) and the street presence stays bounded.
    w->set_ticks_per_week(12000);
    w->scheduler().set_speed_level(4);
    for (int wk = 1; wk <= 10; ++wk) {
        const std::uint32_t cur = w->week();
        int guard = 0;
        while (w->week() == cur && ++guard < 40000) w->advance(0.002);
        const std::size_t total = police_total();
        const std::size_t out = outdoors();
        const std::size_t dense = densest_window();
        std::printf("  week %d: police=%zu outdoors=%zu densest=%zu crimes=%zu\n",
                    wk, total, out, dense, w->justice().crimes().size());
        // Dept weekly tops the POOL toward POLICE_IN_CITY (Constants #9 =
        // 400, step 7); fresh constables wait INSIDE the
        // station, so the swarm guard is the outdoors/densest pair.
        EXPECT(total <= std::max<std::size_t>(baseline, 400));
        EXPECT(total >= baseline - 8);    // fallen officers get replaced
        EXPECT(out <= 60u);               // no all-out swarm
        EXPECT(dense <= 40u);             // no 300-cop plaza cluster
    }
}

GOC_TEST(population_trips_span_the_city) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Snapshot start cells, run ~half an average trip, measure displacement:
    // city-wide errands produce large displacements (adjacent-cell wander
    // would stay within a couple of cells).
    std::vector<std::pair<int, int>> start;
    for (const auto& e : w->entities().all()) {
        if (e.raw_tag == 16 && e.kind == goc::core::EntityKind::Person)
            start.push_back({e.fine_col, e.fine_row});
    }
    w->debug_run_ticks(3000);
    std::size_t idx = 0, far_travellers = 0;
    for (const auto& e : w->entities().all()) {
        if (e.raw_tag != 16 || e.kind != goc::core::EntityKind::Person) continue;
        const int d = std::max(std::abs(e.fine_col - start[idx].first),
                               std::abs(e.fine_row - start[idx].second));
        if (d >= 10) ++far_travellers;
        ++idx;
    }
    std::printf("  civilians >=10 cells from home: %zu\n", far_travellers);
    EXPECT(far_travellers > 500u);
}

// ---- the template door table + its consumers --------

// locations.dat stage 3: the assets loader now reads the rec20 door bytes
// (record +10..+13, reader 0x726890) cursor-exact, and the compiled-in
// stock table equals the shipped file byte for byte (the oracle's sha256:
// --exits).
GOC_TEST(population_sim1_door_table_matches_locations_dat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto loc = goc::assets::LocationsDat::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Map Graphics" / "locations.dat")
            .string());
    EXPECT(loc.has_value());
    if (!loc) return;
    const auto& rec = loc->build_templates();
    EXPECT_EQ(rec.size(), goc::core::kStockTemplateExitRows);
    std::vector<std::uint8_t> bytes;
    std::size_t diff = 0, blocked = 0, partial = 0;
    for (std::size_t i = 0; i < rec.size(); ++i) {
        const auto stock = goc::core::stock_template_exits(i);
        int ff = 0;
        for (int k = 0; k < 4; ++k) {
            bytes.push_back(rec[i].exits[static_cast<std::size_t>(k)]);
            if (rec[i].exits[static_cast<std::size_t>(k)] !=
                stock[static_cast<std::size_t>(k)])
                ++diff;
            if (rec[i].exits[static_cast<std::size_t>(k)] == 0xFF) ++ff;
        }
        if (ff == 4) ++blocked;
        else if (ff > 0) ++partial;
    }
    const std::string sha = goctest::sha256_hex(bytes);
    std::printf("  %zu rows, %zu all-blocked, %zu partial, sha %s\n",
                rec.size(), blocked, partial, sha.c_str());
    EXPECT_EQ(diff, 0u);
    EXPECT_EQ(blocked, 46u);
    EXPECT_EQ(partial, 11u);
    EXPECT_EQ(sha, std::string("da7453af3c9b22f6d8173d39d12e361c228575ef61d81791"
                               "902731373a029ca7"));
}

// 0x6071E0 on Scene1's building cells: every door exit lands on a 4-neighbour
// PAVEMENT road cell (type 0, cell+0x28 bit0, a walkable quadrant row) with
// the door byte on the cross axis and the travel-axis sub 4..15 / 80..91 —
// where the old nearest-walkable anchor dropped the walker at (48,48) of
// whatever cell came first, carriageways included.
GOC_TEST(population_sim1_door_exits_land_on_pavement) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(0);   // re-anchor the moved World's systems
    const auto& g = *w->grid();
    const auto& dir = w->civilians();
    goc::core::DefaultRng rng(7u);
    std::size_t buildings = 0, with_door = 0, bad = 0, carriageway_old = 0;
    for (const auto& c : g.cells()) {
        if (c.type < 2 || c.type > 10 || c.levels.empty()) continue;
        if (c.fine_col % 5 == 2 && c.fine_row % 5 == 2) continue;   // centre redirect
        ++buildings;
        goc::core::CivilianDirector::DoorPoint p;
        const bool ok = dir.door_exit(c.fine_col, c.fine_row, w->movement(), rng, p);
        EXPECT_EQ(ok, dir.has_door(c.fine_col, c.fine_row, w->movement()));
        if (!ok) continue;
        ++with_door;
        const int dx = p.col - c.fine_col, dy = p.row - c.fine_row;
        const auto* n = g.at(static_cast<std::uint32_t>(p.col),
                             static_cast<std::uint32_t>(p.row));
        const auto ex = goc::core::stock_template_exits(c.word_0c);
        bool good = n && n->type == 0 && (n->attr & 1u) &&
                    std::abs(dx) + std::abs(dy) == 1 &&
                    w->movement().walk_quad_rows()[n->shape] != 0;
        if (good) {
            const int side = dx < 0 ? 0 : dy > 0 ? 1 : dy < 0 ? 2 : 3;
            const int door = ex[static_cast<std::size_t>(side)];
            const int cross = (dx != 0) ? p.sub_y : p.sub_x;
            const int travel = (dx != 0) ? p.sub_x : p.sub_y;
            const bool near_edge = (dx < 0 || dy < 0) ? (travel >= 81 && travel <= 92)
                                                      : (travel >= 4 && travel <= 15);
            good = door != 0xFF && cross == door && near_edge;
        }
        if (!good) ++bad;
        // The earlier anchor for comparison: first walkable ring cell.
        for (int r = 1, done = 0; r <= 2 && !done; ++r)
            for (int yy = -r; yy <= r && !done; ++yy)
                for (int xx = -r; xx <= r && !done; ++xx) {
                    if (std::max(std::abs(xx), std::abs(yy)) != r) continue;
                    if (!w->movement().walkable(c.fine_col + xx, c.fine_row + yy))
                        continue;
                    const auto* a = g.at(static_cast<std::uint32_t>(c.fine_col + xx),
                                         static_cast<std::uint32_t>(c.fine_row + yy));
                    if (a && !(a->attr & 1u)) ++carriageway_old;
                    done = 1;
                }
    }
    std::printf("  %zu building cells, %zu with a door, %zu bad exits; the old "
                "anchor picked a non-pavement cell for %zu\n",
                buildings, with_door, bad, carriageway_old);
    EXPECT(buildings > 1000u);
    EXPECT(with_door * 2 > buildings);
    EXPECT_EQ(bad, 0u);
}

// 0x606840 from Scene1 (river at block rows 21..25): every errand is a
// building of type 2..11 with a usable door; destinations across the river
// only come from the 1-in-10 any-bank roll.
GOC_TEST(population_sim1_errand_roll_keeps_to_the_bank) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(0);   // re-anchor the moved World's systems
    const auto& g = *w->grid();
    const auto rc = goc::core::RiverCourse::from_grid(g);
    const auto& dir = w->civilians();
    goc::core::DefaultRng rng(11u);
    // A north-bank start (block row 10).
    const int sc = 100, sr = 52;
    EXPECT_EQ(rc.side(sc, sr), -1);
    int picks = 0, cross = 0, bad = 0;
    for (int k = 0; k < 2000; ++k) {
        int dc = -1, dr = -1;
        if (!dir.pick_destination(sc, sr, w->movement(), rng, dc, dr)) continue;
        ++picks;
        const auto* c = g.at(static_cast<std::uint32_t>(dc),
                             static_cast<std::uint32_t>(dr));
        if (!c || c->type < 2 || c->type > 11 ||
            !dir.has_door(dc, dr, w->movement()))
            ++bad;
        const int s = rc.side(dc, dr);
        if (s != 0 && s != -1) ++cross;
    }
    std::printf("  %d errands, %d across the river, %d bad\n", picks, cross, bad);
    EXPECT_EQ(picks, 2000);
    EXPECT_EQ(bad, 0);
    EXPECT(cross > 0);              // the any-bank roll exists ...
    EXPECT(cross * 10 < picks);     // ... and is the only way across
}

// The mode-3 redistribute pick 0x606DC0 (the weekly 0x5D1EC0 sets
// mode 3; the next update teleports there): building types 2..11 with a
// door, NO river-bank rule (both banks draw), land-value weighted.
GOC_TEST(sweep20_mode3_redistribute_pick) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(0);
    const auto& g = *w->grid();
    const auto rc = goc::core::RiverCourse::from_grid(g);
    const auto& dir = w->civilians();
    goc::core::DefaultRng rng(7u);
    int picks = 0, bad = 0, north = 0, south = 0;
    long long lv_sum = 0;
    for (int k = 0; k < 2000; ++k) {
        int dc = -1, dr = -1;
        if (!dir.pick_redistribute(w->movement(), rng, dc, dr)) continue;
        ++picks;
        const auto* c = g.at(static_cast<std::uint32_t>(dc), static_cast<std::uint32_t>(dr));
        if (!c || c->type < 2 || c->type > 11 || !dir.has_door(dc, dr, w->movement())) {
            ++bad;
            continue;
        }
        lv_sum += c->land_value;
        const int s = rc.side(dc, dr);
        if (s < 0) ++north;
        if (s > 0) ++south;
    }
    // The uniform mean land value over the same building population.
    long long lv_all = 0, n_all = 0;
    for (const auto& c : g.cells())
        if (c.type >= 2 && c.type <= 11 && dir.has_door(c.fine_col, c.fine_row, w->movement())) {
            lv_all += c.land_value;
            ++n_all;
        }
    std::printf("  %d picks (%d north / %d south), mean LV %lld vs %lld uniform\n", picks,
                north, south, picks ? lv_sum / picks : 0, n_all ? lv_all / n_all : 0);
    EXPECT_EQ(picks, 2000);
    EXPECT_EQ(bad, 0);
    EXPECT(north > 0 && south > 0);
    EXPECT(n_all > 0 && lv_sum * n_all > lv_all * picks);   // weighted up
}
// GOCS v31: the premises front tile (+0x56/+0x58) round-trips. The
// v3 premises block never carried it, so every load dropped it to 0xFFFF and
// the 0x6071E0 block-centre redirect of the four Scene1 HQ offices broke
// (continuous vs loaded runs diverged at the first errand that rolled one).
// v31 restores the saved words; a v30-stamped image keeps the fresh scene's
// tile on its authored premises slots (the documented legacy derivation).
GOC_TEST(population_sim1_v31_premises_front_tile_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    std::vector<std::size_t> offices;
    for (std::size_t i = 0; i < cells.size(); ++i)
        if (cells[i].type == 2 && cells[i].premises &&
            cells[i].premises->tile_col != 0xFFFF)
            offices.push_back(i);
    EXPECT_EQ(offices.size(), 4u);   // the four HQ offices, front-tiled
    if (offices.empty()) return;
    const auto scene_col = cells[offices[0]].premises->tile_col;
    const auto scene_row = cells[offices[0]].premises->tile_row;
    // A tile no scene carries: only the v31 words can bring it back.
    cells[offices[0]].premises->tile_col = 3;
    cells[offices[0]].premises->tile_row = 4;
    const std::string tmp = goctest::temp_fixture("goc_population_v31_tile");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = load_world("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& c2 = w2->grid()->cells();
        EXPECT(c2[offices[0]].premises.has_value());
        if (c2[offices[0]].premises) {
            EXPECT_EQ(c2[offices[0]].premises->tile_col, 3u);
            EXPECT_EQ(c2[offices[0]].premises->tile_row, 4u);
        }
        for (std::size_t k = 1; k < offices.size(); ++k) {
            EXPECT(c2[offices[k]].premises.has_value());
            if (c2[offices[k]].premises)
                EXPECT_EQ(c2[offices[k]].premises->tile_col,
                          cells[offices[k]].premises->tile_col);
        }
    }
    // v30 stamp (the last pre-premises one): the scene's own tile comes back
    // on the authored slots.
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<std::uint8_t> img{std::istreambuf_iterator<char>(f),
                                      std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(img, 30));
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(img.data()),
                static_cast<std::streamsize>(img.size()));
    }
    {
        auto w3 = load_world("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto& c3 = w3->grid()->cells();
        for (std::size_t k = 0; k < offices.size(); ++k) {
            EXPECT(c3[offices[k]].premises.has_value());
            if (!c3[offices[k]].premises) continue;
            EXPECT(c3[offices[k]].premises->tile_col != 0xFFFF);
        }
        if (c3[offices[0]].premises) {
            EXPECT_EQ(c3[offices[0]].premises->tile_col, scene_col);
            EXPECT_EQ(c3[offices[0]].premises->tile_row, scene_row);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}