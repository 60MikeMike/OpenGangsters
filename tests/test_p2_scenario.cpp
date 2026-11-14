// P2 scenario-section-parser tests: gangs (sections 6-9), section-5 placed entities
// (buildings + ambient civilians) and the section-25 victory blob, exercised through
// World::load on every stock scene. Ground truth comes,
// /Appendix A and
#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// One stock scene loaded through the full production path
// (decompress -> parse_sections -> World::load), cached so the ten scenes are
// decoded once for the whole suite. All tests treat the cached World as const.
struct LoadedScene {
    bool file_present = false;
    bool load_ok = false;
    std::vector<goc::data::Section> sections;
    goc::core::World world;
};

LoadedScene* scene(int n) {
    static std::array<LoadedScene, 11> cache;
    static std::array<bool, 11> tried{};
    if (n < 1 || n > 10) return nullptr;
    LoadedScene& e = cache[static_cast<std::size_t>(n)];
    if (tried[static_cast<std::size_t>(n)]) return &e;
    tried[static_cast<std::size_t>(n)] = true;
    if (!install_present()) return &e;
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" /
                         ("Scene" + std::to_string(n) + ".dat"));
    if (!raw) return &e;
    e.file_present = true;
    try {
        Bytes decomp = goc::data::decompress(*raw);
        goc::data::parse_sections(decomp, e.sections);
        e.load_ok = e.world.load(e.sections);
    } catch (const std::exception& ex) {
        std::printf("  Scene%d: exception during load: %s\n", n, ex.what());
        e.load_ok = false;
    }
    return &e;
}

}  // namespace

// --- Every stock scene loads; grid is 40 blocks wide; exactly 4 gangs parse. ---
GOC_TEST(p2scen_all_stock_scenes_load_grid_40xH_and_4_gangs) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    int seen = 0;
    for (int n = 1; n <= 10; ++n) {
        LoadedScene* s = scene(n);
        if (!s->file_present) { std::printf("  [skip] Scene%d.dat missing\n", n); continue; }
        ++seen;
        EXPECT(s->load_ok);
        if (!s->load_ok) { std::printf("  Scene%d: World::load failed\n", n); continue; }
        const goc::core::CityGrid* g = s->world.grid();
        EXPECT(g != nullptr);
        if (!g) continue;
        // All stock scenes are 40 blocks wide (heights vary: stock 32, bigcity 64).
        EXPECT_EQ(g->width(), 40u);
        EXPECT(g->height() > 0u);
        EXPECT_EQ(g->fine_width(), g->width() * 5u);
        EXPECT_EQ(g->fine_height(), g->height() * 5u);
        EXPECT_EQ(s->world.gangs().size(), 4u);
        EXPECT_EQ(s->world.week(), 0u);
        std::printf("  Scene%d: %ux%u, gangs=%zu, entities=%zu\n", n, g->width(),
                    g->height(), s->world.gangs().size(), s->world.entities().size());
    }
    if (seen == 0) std::printf("  [skip] no Scene*.dat present\n");
}

// --- Exactly one human gang per scene; HQs inside the fine grid (or -1 unplaced). ---
GOC_TEST(p2scen_one_human_gang_per_scene_hq_in_fine_grid) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        LoadedScene* s = scene(n);
        if (!s->file_present || !s->load_ok || !s->world.grid()) continue;
        const auto& gangs = s->world.gangs();
        if (gangs.size() != 4) continue;  // counted by the load test
        int humans = 0;
        for (const auto& gd : gangs) humans += gd.human ? 1 : 0;
        if (humans != 1) std::printf("  Scene%d: %d human gangs\n", n, humans);
        EXPECT_EQ(humans, 1);
        const int fw = static_cast<int>(s->world.grid()->fine_width());
        const int fh = static_cast<int>(s->world.grid()->fine_height());
        for (std::size_t i = 0; i < gangs.size(); ++i) {
            const auto& gd = gangs[i];
            const bool unplaced = (gd.hq_col == -1 && gd.hq_row == -1);
            const bool in_range = gd.hq_col >= 0 && gd.hq_col < fw &&
                                  gd.hq_row >= 0 && gd.hq_row < fh;
            if (!unplaced && !in_range)
                std::printf("  Scene%d g%zu: HQ (%d,%d) outside %dx%d\n", n, i,
                            gd.hq_col, gd.hq_row, fw, fh);
            EXPECT(unplaced || in_range);
            EXPECT(gd.active);                    // stock scenes: all four participate
            EXPECT(!gd.name.empty());             // display name or boss-name fallback
            // Sanity band The grid-anchor
            // recovery now falls back to scanning for any plausible bit-grid
            // header, which covers resized maps (a 40x64 height-mod keeps
            // 40x32 gang grids) - cash should recover on every stock scene.
            EXPECT(gd.cash >= 0 && gd.cash <= 10000000);
            EXPECT(gd.cash > 0);
        }
    }
}

// --- Section 5: exactly 4 buildings, a healthy civilian count, all coords in range. ---
GOC_TEST(p2scen_section5_four_buildings_healthy_civilians_bounds) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        LoadedScene* s = scene(n);
        if (!s->file_present || !s->load_ok || !s->world.grid()) continue;
        const auto& store = s->world.entities();
        const std::size_t buildings = store.count(goc::core::EntityKind::Building);
        const std::size_t people = store.count(goc::core::EntityKind::Person);
        if (buildings != 4 || people <= 100)
            std::printf("  Scene%d: buildings=%zu people=%zu\n", n, buildings, people);
        EXPECT_EQ(buildings, 4u);                 // 4 civic specials per stock scene
        EXPECT(people > 100u);                    // ~1996 ambient civilian walkers
        const std::uint32_t fw = s->world.grid()->fine_width();
        const std::uint32_t fh = s->world.grid()->fine_height();
        // Aggregate violations so a systematic break prints one line, not 2000.
        std::size_t out_of_bounds = 0, kind_mismatch = 0, class_mismatch = 0, gang_bad = 0;
        for (const goc::core::Entity& e : store.all()) {
            // Every placed entity sits inside the fine grid (off-map -1 records are
            // filtered by the parser). Review 2026-11 re-pin: the rail
            // units are exempt — retail parks viaduct carriages at row -1 when
            // outside the map (0x52B940) and runs trams one cell past each edge
            // (0x621020); the runtime carriage slots start there.
            const bool rail_unit = e.kind == goc::core::EntityKind::Vehicle &&
                                   (e.raw_tag == 8 || e.raw_tag == 9 ||
                                    e.raw_tag == 10);
            if (!rail_unit && !(e.fine_col < fw && e.fine_row < fh))
                ++out_of_bounds;
            // Section-5 sub-list-1 tag->kind mapping.
            // (Section-15 reuses tag numbers with different classes — skip those.)
            if (e.source_section == 5) {
                if (e.raw_tag == 24 && e.kind != goc::core::EntityKind::Building) ++kind_mismatch;
                if (e.raw_tag == 16 && e.kind != goc::core::EntityKind::Person) ++kind_mismatch;
                // Class byte (+0x0A) equals the tag on all stock data (spec §4.2).
                if ((e.raw_tag == 16 || e.raw_tag == 24) && e.type_index != e.raw_tag)
                    ++class_mismatch;
            }
            // Gang owner code 0..4 maps to -1..3 (spec §4.4).
            if (e.gang < -1 || e.gang > 3) ++gang_bad;
        }
        if (out_of_bounds || kind_mismatch || class_mismatch || gang_bad)
            std::printf("  Scene%d: oob=%zu kind=%zu class=%zu gang=%zu of %zu (grid %ux%u)\n",
                        n, out_of_bounds, kind_mismatch, class_mismatch, gang_bad,
                        store.size(), fw, fh);
        EXPECT_EQ(out_of_bounds, 0u);
        EXPECT_EQ(kind_mismatch, 0u);
        EXPECT_EQ(class_mismatch, 0u);
        EXPECT_EQ(gang_bad, 0u);
    }
}

// --- Section 25: victory fields decode into their documented ranges on every scene. ---
GOC_TEST(p2scen_victory_fields_in_range_all_scenes) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        LoadedScene* s = scene(n);
        if (!s->file_present || !s->load_ok) continue;
        const goc::core::VictoryInfo& v = s->world.victory();
        const bool ok = v.type >= 0 && v.type <= 3 &&
                        v.economy_strength >= 0 && v.economy_strength <= 2 &&
                        v.opponents_ai >= 0 && v.opponents_ai <= 3;
        if (!ok)
            std::printf("  Scene%d: victory type=%d econ=%d ai=%d\n", n, v.type,
                        v.economy_strength, v.opponents_ai);
        EXPECT(v.type >= 0 && v.type <= 3);                          // 4 fixed types
        EXPECT(v.economy_strength >= 0 && v.economy_strength <= 2);  // 80/100/120 %
        EXPECT(v.opponents_ai >= 0 && v.opponents_ai <= 3);          // AI difficulty band
        EXPECT(v.target_blocks >= 0);
        EXPECT(v.target_assets >= 0);
        EXPECT(v.target_weeks >= 0);
    }
}

// --- Entity global ids: building ids non-zero + distinct; ids unique across the
// --- whole section-5 population (id space is global). ---
GOC_TEST(p2scen_entity_ids_nonzero_distinct) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        LoadedScene* s = scene(n);
        if (!s->file_present || !s->load_ok) continue;
        std::set<std::uint32_t> building_ids;
        std::size_t building_count = 0;
        std::set<std::uint32_t> all_ids;
        std::size_t all_count = 0;
        std::size_t zero_ids = 0;
        for (const goc::core::Entity& e : s->world.entities().all()) {
            if (e.source_section != 5) continue;               // section-5 records only
            if (e.raw_tag != 16 && e.raw_tag != 24) continue;
            ++all_count;
            all_ids.insert(e.id);
            if (e.id == 0) ++zero_ids;
            if (e.kind == goc::core::EntityKind::Building) {
                ++building_count;
                building_ids.insert(e.id);
            }
        }
        if (building_ids.size() != building_count || zero_ids != 0 ||
            all_ids.size() != all_count)
            std::printf("  Scene%d: ids zero=%zu dupB=%zu dupAll=%zu\n", n, zero_ids,
                        building_count - building_ids.size(), all_count - all_ids.size());
        EXPECT_EQ(building_ids.size(), building_count);      // distinct building ids
        EXPECT_EQ(building_ids.count(0u), 0u);               // all non-zero
        EXPECT_EQ(zero_ids, 0u);
        EXPECT_EQ(all_ids.size(), all_count);                // globally distinct
    }
}

// --- Scene1 ground truth (Appendix A / validation
// --- matrix). Scene1.dat is immutable stock. ---
GOC_TEST(p2scen_scene1_ground_truth) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    LoadedScene* s = scene(1);
    if (!s->file_present) { std::printf("  [skip] no Scene1.dat\n"); return; }
    EXPECT(s->load_ok);
    if (!s->load_ok) return;

    const auto& g = s->world.gangs();
    EXPECT_EQ(g.size(), 4u);
    if (g.size() == 4) {
        // Human flag: gang 0 only (section-6 preamble humanGangIndex = 0).
        EXPECT(g[0].human);
        EXPECT(!g[1].human && !g[2].human && !g[3].human);
        // HQ fine-tile records, all four byte-validated
        EXPECT(g[0].hq_col == 112 && g[0].hq_row == 92);
        EXPECT(g[1].hq_col == 107 && g[1].hq_row == 47);
        EXPECT(g[2].hq_col == 142 && g[2].hq_row == 82);
        EXPECT(g[3].hq_col == 82 && g[3].hq_row == 67);
        // Gang 3 verified end-to-end in the spec: "A. Spitz", cash 30000.
        EXPECT(g[3].name.find("Spitz") != std::string::npos);
        EXPECT(g[3].cash == 30000);
        // Scene1 starting money is 30000 for all 4 gangs.
        for (const auto& gd : g) EXPECT(gd.cash == 30000);
        // Colour map is the identity 0,1,2,3 on Scene1.
        for (int i = 0; i < 4; ++i) EXPECT_EQ(g[static_cast<std::size_t>(i)].colour_index, i);
        std::printf("  gangs: g0 hq=(%d,%d) human=%d | g3 \"%s\" cash=%lld\n", g[0].hq_col,
                    g[0].hq_row, g[0].human ? 1 : 0, g[3].name.c_str(),
                    static_cast<long long>(g[3].cash));
    }

    // Section-25 blob is all-zero in stock Scene1 (probe-verified 42-byte payload).
    const goc::core::VictoryInfo& v = s->world.victory();
    EXPECT_EQ(v.type, 0);
    EXPECT_EQ(v.target_blocks, 0);
    EXPECT(v.target_assets == 0);
    EXPECT_EQ(v.target_weeks, 0);
    EXPECT_EQ(v.economy_strength, 0);
    EXPECT_EQ(v.opponents_ai, 0);

    // The four Scene1 buildings: coords + ids validation matrix.
    std::vector<std::pair<int, int>> coords;
    std::set<std::uint32_t> ids;
    for (const goc::core::Entity& e : s->world.entities().all()) {
        if (e.kind != goc::core::EntityKind::Building) continue;
        coords.emplace_back(e.fine_col, e.fine_row);
        ids.insert(e.id);
        EXPECT_EQ(e.raw_tag, 24);
        EXPECT_EQ(e.type_index, 24u);
        EXPECT_EQ(e.gang, -1);  // all four specials unowned ("none x4")
    }
    EXPECT_EQ(coords.size(), 4u);
    std::sort(coords.begin(), coords.end());
    const std::vector<std::pair<int, int>> want = {
        {53, 82}, {118, 12}, {123, 147}, {173, 82}};  // sorted (col,row)
    EXPECT(coords == want);
    const std::set<std::uint32_t> want_ids = {16281u, 16282u, 16283u, 16284u};
    EXPECT(ids == want_ids);
    if (coords != want || ids != want_ids) {
        for (const auto& c : coords) std::printf("  building at (%d,%d)\n", c.first, c.second);
        for (auto id : ids) std::printf("  building id %u\n", id);
    }

    // Grid dims: stock Scene1 is 40x32 (fine 200x160).
    const goc::core::CityGrid* grid = s->world.grid();
    EXPECT(grid != nullptr);
    if (grid) {
        EXPECT_EQ(grid->width(), 40u);
        EXPECT_EQ(grid->height(), 32u);
    }
}

// --- Determinism: loading the same sections twice yields identical parsed state,
// --- and re-loading an already-loaded World does not duplicate entities. ---
GOC_TEST(p2scen_reload_deterministic) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    LoadedScene* s = scene(1);
    if (!s->file_present || !s->load_ok) { std::printf("  [skip] no Scene1\n"); return; }

    goc::core::World w2;
    EXPECT(w2.load(s->sections));

    // Gang lists identical field-by-field.
    const auto& ga = s->world.gangs();
    const auto& gb = w2.gangs();
    EXPECT_EQ(ga.size(), gb.size());
    for (std::size_t i = 0; i < ga.size() && i < gb.size(); ++i) {
        EXPECT(ga[i].name == gb[i].name);
        EXPECT(ga[i].cash == gb[i].cash);
        EXPECT(ga[i].hq_col == gb[i].hq_col && ga[i].hq_row == gb[i].hq_row);
        EXPECT(ga[i].colour_index == gb[i].colour_index);
        EXPECT(ga[i].human == gb[i].human);
        EXPECT(ga[i].active == gb[i].active);
    }
    // Victory identical.
    EXPECT(s->world.victory().type == w2.victory().type);
    EXPECT(s->world.victory().economy_strength == w2.victory().economy_strength);
    EXPECT(s->world.victory().opponents_ai == w2.victory().opponents_ai);
    // Entity stream identical (order, ids, coords, kinds).
    const auto& ea = s->world.entities().all();
    const auto& eb = w2.entities().all();
    EXPECT_EQ(ea.size(), eb.size());
    std::size_t mismatches = 0;
    for (std::size_t i = 0; i < ea.size() && i < eb.size(); ++i) {
        if (!(ea[i].id == eb[i].id && ea[i].kind == eb[i].kind &&
              ea[i].raw_tag == eb[i].raw_tag && ea[i].gang == eb[i].gang &&
              ea[i].fine_col == eb[i].fine_col && ea[i].fine_row == eb[i].fine_row &&
              ea[i].type_index == eb[i].type_index))
            ++mismatches;
    }
    EXPECT_EQ(mismatches, 0u);

    // Second load on the same World replaces (not appends) the parsed state.
    const std::size_t before = w2.entities().size();
    EXPECT(w2.load(s->sections));
    EXPECT_EQ(w2.entities().size(), before);
    EXPECT_EQ(w2.gangs().size(), 4u);
    EXPECT_EQ(w2.week(), 0u);
}

// --- Degraded input: missing/truncated sections never crash; World still loads off
// --- the map alone; the affected parser yields empty output (never throws). ---
GOC_TEST(p2scen_degraded_sections_edge_cases) {
    // Empty section list: no section 2 -> load fails cleanly.
    goc::core::World w_empty;
    std::vector<goc::data::Section> none;
    EXPECT(!w_empty.load(none));

    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    LoadedScene* s = scene(1);
    if (!s->file_present || !s->load_ok) { std::printf("  [skip] no Scene1\n"); return; }

    // Section 2 only: the world loads (grid parses) with no gangs and no
    // PARSED entities (sections 5/15 absent) and a default victory blob.
    // World::load also tops up ambient road traffic from the grid alone
    // (TrafficSystem::spawn_ambient, source_section 0xFD) — runtime ambience,
    // not scenario content, so it is exempt here.
    const goc::data::Section* s2 = nullptr;
    for (const auto& sec : s->sections) if (sec.id == 2) s2 = &sec;
    EXPECT(s2 != nullptr);
    if (!s2) return;
    std::vector<goc::data::Section> only2 = {*s2};
    goc::core::World w2;
    EXPECT(w2.load(only2));
    EXPECT_EQ(w2.gangs().size(), 0u);
    std::size_t parsed_entities = 0;
    for (const auto& e : w2.entities().all())
        if (e.source_section != goc::core::TrafficSystem::kAmbientSource)
            ++parsed_entities;
    EXPECT_EQ(parsed_entities, 0u);
    EXPECT_EQ(w2.victory().type, 0);
    EXPECT_EQ(w2.victory().economy_strength, 0);

    // Truncated section 25 (< 40 bytes): parser rejects it, victory stays default,
    // everything else still parses.
    std::vector<goc::data::Section> trunc25 = s->sections;
    for (auto& sec : trunc25) if (sec.id == 25) sec.data.resize(10);
    goc::core::World w3;
    EXPECT(w3.load(trunc25));
    EXPECT_EQ(w3.gangs().size(), 4u);
    EXPECT_EQ(w3.victory().type, 0);

    // Truncated section 5 (count present, records cut off): building parser bails
    // without throwing; no Building entities are produced; the world still loads.
    std::vector<goc::data::Section> trunc5 = s->sections;
    for (auto& sec : trunc5) if (sec.id == 5) sec.data.resize(4);
    goc::core::World w4;
    EXPECT(w4.load(trunc5));
    EXPECT_EQ(w4.entities().count(goc::core::EntityKind::Building), 0u);

    // Section 6 removed: gangs 6-9 cannot parse as a group -> empty gang list, but
    // the world (map/entities/victory) still loads.
    std::vector<goc::data::Section> no6;
    for (const auto& sec : s->sections) if (sec.id != 6) no6.push_back(sec);
    goc::core::World w5;
    EXPECT(w5.load(no6));
    EXPECT_EQ(w5.gangs().size(), 0u);
    EXPECT_EQ(w5.entities().count(goc::core::EntityKind::Building), 4u);
}

// ---------------------------------------------------------------------------
// Coverage summary (module: scenario section parsers via World::load):
//  - p2scen_all_stock_scenes_load_grid_40xH_and_4_gangs: Scene1..Scene10 load,
//    grid is 40 blocks wide with consistent fine dims, exactly 4 gangs parse.
//  - p2scen_one_human_gang_per_scene_hq_in_fine_grid: exactly one human gang per
//    scene; every HQ inside [0,5W)x[0,5H) or (-1,-1); active flags; non-empty
//    names; cash sanity band 0..10M.
//  - p2scen_section5_four_buildings_healthy_civilians_bounds: exactly 4 Building
//    entities and >100 civilians per scene; every placed entity in fine-grid
//    bounds; tag->kind mapping; class byte == tag; gang owner in [-1,3].
//  - p2scen_victory_fields_in_range_all_scenes: section-25 type 0..3, economy
//    strength 0..2, opponents AI 0..3, non-negative targets, on every scene.
//  - p2scen_entity_ids_nonzero_distinct: building ids non-zero + distinct; global
//    id uniqueness across the whole section-5 population.
//  - p2scen_scene1_ground_truth: fixture (Spitz/30000/HQs/colours/
//    human flag), econ spec §7.3 all-gang cash, validation-matrix
//    building coords {(118,12),(173,82),(123,147),(53,82)} + ids 16281..16284,
//    all-zero stock victory blob, 40x32 grid.
//  - p2scen_reload_deterministic: same sections -> byte-identical parsed state;
//    re-loading a World replaces rather than appends.
//  - p2scen_degraded_sections_edge_cases: empty section list fails cleanly;
//    map-only loads; truncated section 25/5 and missing section 6 degrade to
//    empty output without throwing.
// File-dependent tests skip gracefully when the GOG install is absent.
// ---------------------------------------------------------------------------
