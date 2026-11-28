// (sweep 2026-11-11, files A and B, with C5 / C7 and the rest of E1-8): the
// world rules and the state one World carries from one game to the next.
//
// Part 1 (core half). The app builds one core::World and loads every game into
// it (game/app.cpp; session.cpp calls load / load_generated). A member that no load
// path resets carries the last game into the next one. Each case below plays game X,
// loads game Y into the same World and holds it against a fresh World loaded with Y:
// the member reads as on a fresh World, the store is the same size and the first week
// ends the same.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/save_state.h"
#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace r4_test {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

inline bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// A stock scene's sections, read once.
inline const std::vector<goc::data::Section>* scene_sections(const std::string& scene) {
    static std::map<std::string, std::vector<goc::data::Section>> cache;
    const auto it = cache.find(scene);
    if (it != cache.end()) return &it->second;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return nullptr;
    const goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return &(cache[scene] = std::move(secs));
}

inline bool load_scene(World& w, const std::string& scene) {
    const auto* secs = scene_sections(scene);
    return secs && w.load(*secs);
}

// The generator's inputs, as tests/test_citygen.cpp wires them.
struct GenTables {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

inline GenTables& gen_tables() {
    static GenTables t = [] {
        GenTables x;
        const fs::path root(GOC_GAME_ROOT);
        auto e = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!e) return x;
        x.tables = std::move(*e);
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
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = true;
        return x;
    }();
    return t;
}

inline std::optional<goc::core::CityGenResult> generate(std::uint32_t seed) {
    GenTables& t = gen_tables();
    if (!t.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    return goc::core::generate_city(p, t.tables, t.app.ok() ? &t.app : nullptr,
                                    t.names ? &*t.names : nullptr, t.ver_pool, t.hor_pool,
                                    nullptr);
}

inline bool load_city(World& w, std::uint32_t seed) {
    auto r = generate(seed);
    return r && w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                 std::move(r->entities), r->victory);
}

// Data/Economics.xtx: with it the police formers run, as in the app.
inline const goc::data::EconomicsTable* economics_table() {
    static const std::optional<goc::data::EconomicsTable> table = [] {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
        if (!f) return std::optional<goc::data::EconomicsTable>{};
        const std::vector<std::uint8_t> raw{std::istreambuf_iterator<char>(f),
                                            std::istreambuf_iterator<char>()};
        const auto dec = goc::data::xtx_decode(raw);
        return goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }();
    return table ? &*table : nullptr;
}

// Run to the first rollover. The planning halt parks the sim on the rollover's own
// tick, so two worlds stop at the same point whatever their frame batching was. The
// week is a sixth of the game's (400 ticks at 10X): the compare needs the rollover
// and the ticks before it, not their number.
inline void run_first_week(World& w) {
    w.set_ticks_per_week(4000);
    w.set_planning_enabled(true);
    w.scheduler().set_speed_level(4);
    int guard = 0;
    while (!w.planning() && ++guard < 200000) w.advance(0.25);
}

// The same, and on into the working week: the state a played game leaves behind.
inline void play_a_week(World& w) {
    run_first_week(w);
    w.begin_working_week();
    w.set_planning_enabled(false);
    w.scheduler().set_speed_level(0);
    for (int i = 0; i < 5; ++i) w.advance(0.1);
}

// What a first week leaves: the store, the gangs' money and blocks, and every entity's
// class, state and cell.
struct WeekOne {
    std::size_t entities = 0;
    std::uint32_t week = 0;
    int alive = 0;
    std::array<long long, 4> cash{};
    std::array<int, 4> blocks{};
    std::uint64_t cells = 0;
};

inline WeekOne week_one_of(const World& w) {
    WeekOne r;
    r.entities = w.entities().size();
    r.week = w.week();
    std::uint64_t h = 1469598103934665603ull;
    const auto mix = [&](std::uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    for (const Entity& e : w.entities().all()) {
        if (e.kind == EntityKind::Person && e.alive) ++r.alive;
        mix(static_cast<std::uint64_t>(e.kind));
        mix(e.raw_tag);
        mix(e.alive ? 1 : 0);
        mix(static_cast<std::uint64_t>(static_cast<std::int64_t>(e.gang)));
        mix(e.fine_col);
        mix(e.fine_row);
        mix(e.action);
    }
    r.cells = h;
    for (std::size_t g = 0; g < 4 && g < w.gangs().size(); ++g) {
        r.cash[g] = static_cast<long long>(w.gangs()[g].cash);
        r.blocks[g] = w.grid() ? w.grid()->claimed_blocks(static_cast<int>(g)) : 0;
    }
    return r;
}

// The save image's sections that differ between two worlds (the writer's own byte
// spans, save_state.h: a differing row names the subsystem). hdr_meta carries the
// scheduler's lifetime tick count, which a World that ran before keeps.
inline std::string differing_sections(const World& a, const World& b) {
    const auto ra = goc::core::debug_save_section_hashes(a);
    const auto rb = goc::core::debug_save_section_hashes(b);
    std::string out;
    for (std::size_t i = 0; i < ra.size() && i < rb.size(); ++i)
        if (ra[i].first != "hdr_meta" && ra[i] != rb[i]) out += (out.empty() ? "" : " ") + ra[i].first;
    if (ra.size() != rb.size()) out += " (row count)";
    return out;
}

// Both worlds hold game Y at week 0: the same saved state now, and after each has run
// to its first rollover.
inline void expect_same_first_week(World& used, World& fresh) {
    EXPECT_EQ(used.entities().size(), fresh.entities().size());
    const std::string at_load = differing_sections(used, fresh);
    EXPECT(at_load.empty());
    if (!at_load.empty()) std::printf("  differ at load: %s\n", at_load.c_str());
    run_first_week(used);
    run_first_week(fresh);
    const std::string at_week = differing_sections(used, fresh);
    EXPECT(at_week.empty());
    if (!at_week.empty()) std::printf("  differ at the rollover: %s\n", at_week.c_str());
    const WeekOne a = week_one_of(used), b = week_one_of(fresh);
    EXPECT_EQ(a.week, 1u);
    EXPECT_EQ(a.week, b.week);
    EXPECT_EQ(a.entities, b.entities);
    EXPECT_EQ(a.alive, b.alive);
    EXPECT(a.cash == b.cash);
    EXPECT(a.blocks == b.blocks);
    EXPECT_EQ(a.cells, b.cells);
    if (a.cash != b.cash || a.blocks != b.blocks || a.cells != b.cells ||
        a.entities != b.entities || a.alive != b.alive)
        std::printf("  used  : %zu entities, %d alive, cash %lld %lld %lld %lld, blocks %d %d %d %d\n"
                    "  fresh : %zu entities, %d alive, cash %lld %lld %lld %lld, blocks %d %d %d %d\n",
                    a.entities, a.alive, a.cash[0], a.cash[1], a.cash[2], a.cash[3], a.blocks[0],
                    a.blocks[1], a.blocks[2], a.blocks[3], b.entities, b.alive, b.cash[0],
                    b.cash[1], b.cash[2], b.cash[3], b.blocks[0], b.blocks[1], b.blocks[2],
                    b.blocks[3]);
}

// The first live, on-map person of `tag` (and `gang`, when >= -1).
inline std::size_t first_person(const World& w, int tag, int gang = -2) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.raw_tag == tag &&
            (gang == -2 || e.gang == gang))
            return i;
    }
    return SIZE_MAX;
}

}  // namespace r4_test

// ---------------------------------------------------------------------------
// A1: the rivals' planner state. opening_plan_checked_ stayed set, so the
// second game's opening plan (retail plans at the end of the first planning
// window too) never ran; strategies_ kept the last game's task trees and intel_ its
// read of the rivals, so week 1 was planned from them.
GOC_TEST(r4_a1_second_game_plans_its_own_opening) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    play_a_week(used);
    EXPECT(static_cast<bool>(used.debug_strategy(3).root));   // game X planned
    EXPECT(!used.intel(1, 0).blocks.empty());                 // and read its rivals

    EXPECT(load_scene(used, "Scene1"));
    World fresh;
    EXPECT(load_scene(fresh, "Scene1"));
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT(!used.debug_strategy(g).root);                 // no tree before the plan
        EXPECT_EQ(used.debug_strategy(g).serial_ctr, 0u);
        for (std::size_t r = 0; r < 4; ++r) {
            EXPECT(used.intel(g, r).blocks.empty());
            EXPECT_EQ(used.intel(g, r).income_task, fresh.intel(g, r).income_task);
        }
    }
    // The opening plan runs on the first pump, as on a fresh World. (The plan reads
    // the week length: both Worlds get the compare's before it.)
    used.set_ticks_per_week(4000);
    fresh.set_ticks_per_week(4000);
    used.advance(0.0);
    fresh.advance(0.0);
    EXPECT(static_cast<bool>(fresh.debug_strategy(3).root));
    EXPECT(static_cast<bool>(used.debug_strategy(3).root));
    EXPECT_EQ(used.debug_strategy(3).serial_ctr, fresh.debug_strategy(3).serial_ctr);
    expect_same_first_week(used, fresh);
}

// A1: look_alive_prev_, the street look's "was alive last tick" latch. A slot that
// was alive in game X and lies dead in game Y's store read as a death on Y's first
// heavy tick: the dead man's threat slots were cleared (0x6F84B0 L289-292) and his crew
// head told. On a fresh World the latch starts from the loaded flags.
GOC_TEST(r4_a1_street_look_latch_starts_from_the_loaded_store) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    const auto dead_hood_city = [](World& w, std::size_t* hood) {
        auto r = generate(7);
        if (!r) return false;
        std::size_t head = SIZE_MAX, man = SIZE_MAX;
        for (std::size_t i = 0; i < r->entities.size(); ++i) {
            const Entity& e = r->entities[i];
            if (e.kind != EntityKind::Person || e.gang != 1) continue;
            if (e.raw_tag == 31 && head == SIZE_MAX) head = i;
            if (e.raw_tag == 29 && man == SIZE_MAX) man = i;
        }
        if (head == SIZE_MAX || man == SIZE_MAX) return false;
        Entity& e = r->entities[man];
        e.alive = false;
        e.action = 13;
        e.crew_leader_index1 = static_cast<std::uint32_t>(head) + 1;
        e.threat_count = 3;
        *hood = man;
        return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                std::move(r->entities), r->victory);
    };
    World used;
    EXPECT(load_scene(used, "Scene1"));
    for (int i = 0; i < 4; ++i) used.advance(0.1);   // the latch holds Scene1's live flags
    std::size_t hood = SIZE_MAX, hood_fresh = SIZE_MAX;
    EXPECT(dead_hood_city(used, &hood));
    World fresh;
    EXPECT(dead_hood_city(fresh, &hood_fresh));
    EXPECT_EQ(hood, hood_fresh);
    if (hood == SIZE_MAX || hood >= used.entities().size()) return;
    for (int i = 0; i < 4; ++i) {
        used.advance(0.1);
        fresh.advance(0.1);
    }
    EXPECT_EQ(static_cast<int>(fresh.entities().all()[hood].threat_count), 3);
    EXPECT_EQ(static_cast<int>(used.entities().all()[hood].threat_count), 3);
}

// ---------------------------------------------------------------------------
// A2: load_generated kept the last scene's extras_ and official posts, and
// finalize_load read extras_.doors with no generated-city test. A menu session boots
// Scene1 first, so a New Game city took Scene1's 12 judges and 12 attorneys at Scene1's
// courthouse cell and reported Scene1's mayor and F.B.I. posts.
// E1-8 (the part JusticeSystem::clear leaves to the loader): the chiefs' posts are set
// by World::load ahead of that clear, so the generated path has to drop them itself.
GOC_TEST(r4_a2_generated_city_carries_nothing_of_the_last_scene) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    EXPECT(used.scenario_extras().doors.ok);
    EXPECT(used.official_post(World::kOfficialMayor).col >= 0);
    EXPECT(used.justice().chief_post(0).col >= 0);
    play_a_week(used);

    EXPECT(load_city(used, 7));
    World fresh;
    EXPECT(load_city(fresh, 7));
    EXPECT_EQ(used.entities().size(), fresh.entities().size());
    int officials = 0;
    for (const Entity& e : used.entities().all())
        if (e.source_section == 22) ++officials;
    EXPECT_EQ(officials, 0);
    EXPECT(!used.scenario_extras().doors.ok);
    EXPECT(!used.scenario_extras().gang_detail.ok);
    for (int which : {World::kOfficialMayor, World::kOfficialFbiHead}) {
        EXPECT_EQ(used.official_post(which).col, -1);
        EXPECT_EQ(used.official_post(which).row, -1);
    }
    for (int which = 0; which < 2; ++which) {
        EXPECT_EQ(used.justice().chief_post(which).col, -1);
        EXPECT_EQ(used.justice().chief_post(which).row, -1);
    }
    expect_same_first_week(used, fresh);
}

// ---------------------------------------------------------------------------
// A4: a lieutenant's allocated area (his +0x164 grid) is keyed by his entity
// index. No load cleared the map, so game Y's entity at that index had game X's area
// and its blocks stayed taken.
GOC_TEST(r4_a4_lieutenant_areas_do_not_cross_games) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    const std::size_t lt = first_person(used, 28, 0);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const std::uint32_t lt1 = static_cast<std::uint32_t>(lt) + 1;
    const int bc = used.gangs()[0].hq_col / 5, br = used.gangs()[0].hq_row / 5;
    EXPECT(used.toggle_lieutenant_area(lt1, bc, br, bc, br) > 0);
    EXPECT(used.lieutenant_area(lt1) != nullptr);

    EXPECT(load_scene(used, "Scene1"));
    EXPECT(used.lieutenant_area(lt1) == nullptr);
    EXPECT(load_scene(used, "Scene1"));
    EXPECT(used.toggle_lieutenant_area(lt1, bc, br, bc, br) > 0);
    EXPECT(load_city(used, 7));
    EXPECT(used.lieutenant_area(lt1) == nullptr);
}

// A4: the area goes with the rank. A demoted, killed or dead lieutenant kept his grid,
// and 0x755FF0's "in another lieutenant's grid" skip (@0x7561BD) read it for ever, so
// no other lieutenant could be given those blocks.
GOC_TEST(r4_a4_a_gone_lieutenant_frees_his_blocks) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    std::vector<std::size_t> lts;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 28)
            lts.push_back(i);
    EXPECT(lts.size() >= 4);
    if (lts.size() < 4) return;
    const auto i1 = [&](std::size_t k) { return static_cast<std::uint32_t>(lts[k]) + 1; };
    const int bc = w.gangs()[0].hq_col / 5, br = w.gangs()[0].hq_row / 5;

    // The rule itself: a block in a live lieutenant's grid is not given to another.
    EXPECT_EQ(w.toggle_lieutenant_area(i1(0), bc, br, bc, br), 1);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 0);

    // Demoted: his grid goes, the block is free.
    EXPECT(w.demote_lieutenant(lts[0]) >= 0);
    EXPECT(w.lieutenant_area(i1(0)) == nullptr);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 1);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 1);   // and off again

    // Killed from his card.
    EXPECT_EQ(w.toggle_lieutenant_area(i1(1), bc, br, bc, br), 1);
    EXPECT(w.card_kill(lts[1]));
    EXPECT(w.lieutenant_area(i1(1)) == nullptr);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 1);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 1);

    // Dead in the street (no card): his grid no longer holds the block.
    EXPECT_EQ(w.toggle_lieutenant_area(i1(2), bc, br, bc, br), 1);
    w.debug_kill_person(i1(2), 2);
    EXPECT_EQ(w.toggle_lieutenant_area(i1(3), bc, br, bc, br), 1);
}

// ---------------------------------------------------------------------------
// A5: death_marked_, one byte per entity slot: "his death is already on his
// cell". It was only ever resized, so a slot whose man died in game X never marked
// game Y's death at the same index (the cell event bit 2).
GOC_TEST(r4_a5_death_marks_start_clean_in_the_next_game) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    const auto dies_marked = [](World& w, std::size_t i) {
        for (int k = 0; k < 2; ++k) w.advance(0.1);
        w.debug_kill_person(static_cast<std::uint32_t>(i) + 1, 2);
        for (int k = 0; k < 2; ++k) w.advance(0.1);
        const Entity& e = w.entities().all()[i];
        const Cell* c = w.grid()->at(e.fine_col, e.fine_row);
        return c && (c->event_flags & 2) != 0;
    };
    World used;
    EXPECT(load_scene(used, "Scene1"));
    const std::size_t man = first_person(used, 29, 1);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    EXPECT(dies_marked(used, man));

    EXPECT(load_scene(used, "Scene1"));
    World fresh;
    EXPECT(load_scene(fresh, "Scene1"));
    EXPECT(dies_marked(fresh, man));
    EXPECT(dies_marked(used, man));
}

// A5: stance_lagged_ (the diplomacy page's "their last-known setting", written at each
// rollover) and news_death_lines_ (the closed week's Deaths section) showed the last
// game's week on the new game's first pages.
GOC_TEST(r4_a5_last_weeks_pages_do_not_cross_games) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    used.advance(0.1);
    const std::size_t man = first_person(used, 29, 1);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    used.debug_kill_person(static_cast<std::uint32_t>(man) + 1, 2);
    play_a_week(used);
    EXPECT(!used.news_death_lines().empty());
    bool moved = false;   // Scene1's rivals open at War with gang 3: not the ctor's 2
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t g = 0; g < 4; ++g)
            moved = moved || used.rival_stance_lagged(r, g) != goc::core::kStanceCeaseFire;
    EXPECT(moved);

    EXPECT(load_city(used, 7));
    World fresh;
    EXPECT(load_city(fresh, 7));
    EXPECT(used.news_death_lines().empty());
    EXPECT_EQ(used.news_death_lines().size(), fresh.news_death_lines().size());
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t g = 0; g < 4; ++g)
            EXPECT_EQ(used.rival_stance_lagged(r, g), fresh.rival_stance_lagged(r, g));
}

// A5: rng_ and heavy_phase_. The stream was seeded once, in the constructor, and the
// person-brain alternator (city+0x86F8) never returned to 0, so the same scene started
// differently depending on what the process had run before it.
GOC_TEST(r4_a5_a_scene_starts_the_same_whatever_ran_before) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    int ticks = 0;   // an odd number of ticks: the alternator is left set, the stream drawn
    while (ticks < 3 || ticks % 2 == 0) ticks += used.advance(used.scheduler().tick_seconds());
    EXPECT(load_scene(used, "Scene2"));
    World fresh;
    EXPECT(load_scene(fresh, "Scene2"));
    // The load itself draws (beat quotas): the two stores already agree.
    EXPECT_EQ(week_one_of(used).cells, week_one_of(fresh).cells);
    expect_same_first_week(used, fresh);
}

// A5 (found by this file's compare; not in the sweep): the pedestrian walk cache. The
// grid sits in one std::optional, so the next city has the last one's address, and
// MovementSystem::set_grid drops its cache only when the pointer changes. A city loaded
// into a World that had walked another kept the old city's pavements: the load bound
// its agents by them and every later walk read them.
GOC_TEST(r4_a5_the_walk_cache_is_the_loaded_citys) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World used;
    EXPECT(load_scene(used, "Scene1"));
    used.advance(used.scheduler().tick_seconds());   // the cache is built and in use
    EXPECT(load_city(used, 7));
    World fresh;
    EXPECT(load_city(fresh, 7));
    int cells = 0, wrong = 0;
    const int fw = static_cast<int>(fresh.grid()->fine_width());
    const int fh = static_cast<int>(fresh.grid()->fine_height());
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c) {
            ++cells;
            if (used.movement().walkable(c, r) != fresh.movement().walkable(c, r)) ++wrong;
        }
    std::printf("  %d of %d cells read the wrong walkability\n", wrong, cells);
    EXPECT_EQ(wrong, 0);
    int agents_used = 0, agents_fresh = 0;
    for (std::size_t i = 0; i < fresh.entities().size(); ++i) {
        if (used.movement().walk_probe(i).has_agent) ++agents_used;
        if (fresh.movement().walk_probe(i).has_agent) ++agents_fresh;
    }
    EXPECT_EQ(agents_used, agents_fresh);
}

// A5: backup_squads_, the police backup former's squads (head, car, men: entity
// indices). They were cleared only by the weekly upkeep, which a world with no station
// stack or no Economics table never runs, and pump_police_backup indexed the store
// with them unchecked every tick.
GOC_TEST(r4_a5_backup_squads_end_with_their_game) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    const goc::data::EconomicsTable* econ = economics_table();
    EXPECT(econ != nullptr);
    if (!econ) return;
    World used;
    used.set_economics_table(econ);
    EXPECT(load_scene(used, "Scene1"));
    for (int i = 0; i < 3; ++i) used.advance(0.1);   // the scene build forms the squads
    EXPECT(used.debug_backup_squads() > 0);

    EXPECT(load_scene(used, "Scene1"));
    EXPECT_EQ(used.debug_backup_squads(), 0u);
    World fresh;
    fresh.set_economics_table(econ);
    EXPECT(load_scene(fresh, "Scene1"));
    expect_same_first_week(used, fresh);
}

// A5: the pump's own guard. A squad whose head, car or man is not in the store (the
// state a smaller city left behind before the reset above) is skipped, not indexed.
GOC_TEST(r4_a5_backup_pump_skips_a_squad_outside_the_store) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const auto n = static_cast<std::uint32_t>(w.entities().size());
    w.debug_plant_backup_squad(n + 50000, 1, {n + 60000});   // head and man past the end
    w.debug_plant_backup_squad(0, n + 70000, {1});           // a car past the end
    const std::size_t car = [&] {
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Vehicle) return i;
        return std::size_t{0};
    }();
    w.debug_plant_backup_squad(0, static_cast<std::uint32_t>(car) + 1, {n + 80000});
    for (int i = 0; i < 3; ++i) w.advance(0.1);
    EXPECT_EQ(w.week(), 0u);   // reached: nothing was read past the store
}

// ===========================================================================
// Part 2 (the world.cpp half): the world rules.
namespace r4_test {

using goc::core::CapturedOrder;
using goc::core::Order;
using goc::core::OrderKind;

inline Entity& ent(World& w, std::size_t i) { return w.entities_mutable().all_mutable()[i]; }
inline goc::core::CityGrid& grid_of(World& w) {
    return const_cast<goc::core::CityGrid&>(*w.grid());
}
inline goc::core::GangDef& gang_of(World& w, std::size_t g) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs())[g];
}
inline bool has_order(const World& w, std::size_t i) {
    const goc::core::OrderQueue* q = w.orders().queue(i);
    return q && q->has_current();
}
// Live, on-map, order-less people of `gang` with `tag`, in store order.
inline std::vector<std::size_t> idle_people(const World& w, int gang, int tag) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == gang &&
            e.raw_tag == tag && !has_order(w, i))
            out.push_back(i);
    }
    return out;
}
// A man of `tag` hired into the human gang (through the register, the
// rolled pool being retired).
inline bool hire_one(World& w, std::uint8_t tag) {
    return goctest::hire_test_man(w, tag) != SIZE_MAX;
}
// A front a gang's own man runs (bind_stock_hosts: section 12's occupier).
inline Cell* run_front(World& w, int gang) {
    for (Cell& c : grid_of(w).cells_mutable())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang == gang && c.runner_entity > 0 &&
            c.runner_entity <= w.entities().size() && c.closed_weeks == 0 &&
            w.entities().all()[c.runner_entity - 1].alive &&
            w.entities().all()[c.runner_entity - 1].gang == gang)
            return &c;
    return nullptr;
}

}  // namespace r4_test

// ---------------------------------------------------------------------------
// A6: the Audit paid min(tax_due, cash) with no floor. On a treasury in the red the
// "payment" was the negative balance: the debt left the treasury for tax_due.
GOC_TEST(r4_a6_audit_pays_nothing_from_a_treasury_in_the_red) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.debug_set_gang_cash(0, -500);
    w.politics().tax_due[0] = 100;
    const std::int64_t paid = w.politics().tax_paid[0];
    EXPECT(w.politics_audit(0));
    EXPECT_EQ(w.gangs()[0].cash, std::int64_t{-500});
    EXPECT_EQ(w.politics().tax_due[0], std::int64_t{100});
    EXPECT_EQ(w.politics().tax_paid[0], paid);
    EXPECT(!w.politics_audit(0));   // still one audit a week

    World w2;   // a solvent gang settles what it can, as before
    EXPECT(load_scene(w2, "Scene1"));
    w2.debug_set_gang_cash(0, 60);
    w2.politics().tax_due[0] = 100;
    EXPECT(w2.politics_audit(0));
    EXPECT_EQ(w2.gangs()[0].cash, std::int64_t{0});
    EXPECT_EQ(w2.politics().tax_due[0], std::int64_t{40});
}

// ---------------------------------------------------------------------------
// A8: the card KILL and the team drop took any store index. A rival, a corpse or a
// car "died" (alive cleared, nothing else), and a hood could be put under a dead or a
// rival leader.
GOC_TEST(r4_a8_card_kill_and_team_drop_take_the_humans_own_people_only) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const std::size_t rival = first_person(w, 29, 1);
    const std::size_t mine = first_person(w, 29, 0);
    // W5 (main's approval): the page tabs (0x5FF5E0 @0x5FF644-@0x5FF66F).
    const auto lts = goc::core::command_tabs(w, 0);
    const std::size_t rival_lt = first_person(w, 28, 1);
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < w.entities().size() && car == SIZE_MAX; ++i)
        if (w.entities().all()[i].kind == EntityKind::Vehicle) car = i;
    EXPECT(rival != SIZE_MAX && mine != SIZE_MAX && lts.size() >= 2 && rival_lt != SIZE_MAX &&
           car != SIZE_MAX);
    if (rival == SIZE_MAX || mine == SIZE_MAX || lts.size() < 2 || rival_lt == SIZE_MAX ||
        car == SIZE_MAX)
        return;

    EXPECT(!w.card_kill(rival));
    EXPECT(w.entities().all()[rival].alive);
    EXPECT(!w.card_kill(car));
    EXPECT(w.entities().all()[car].alive);
    EXPECT(!w.card_kill(w.entities().size() + 5));

    EXPECT_EQ(w.assign_to_team(mine, rival_lt), World::kTeamRefused);
    EXPECT_EQ(w.entities().all()[mine].crew_leader_index1, 0u);
    EXPECT_EQ(w.assign_to_team(mine, lts[0]), 0);
    w.debug_kill_person(static_cast<std::uint32_t>(lts[1]) + 1, 2);
    EXPECT_EQ(w.assign_to_team(mine, lts[1]), World::kTeamRefused);
    EXPECT_EQ(w.entities().all()[mine].crew_leader_index1,
              static_cast<std::uint32_t>(lts[0]) + 1);

    EXPECT(w.card_kill(mine));          // the human's own live man: as before
    EXPECT(!w.entities().all()[mine].alive);
    EXPECT(!w.card_kill(mine));         // not twice
}

// ---------------------------------------------------------------------------
// A9: the weekly duty heal binds an officer the duty map does not know (a save import's
// cohort). Its comment says a stray keeps walking his beat from his own anchor, and
// seed_police_duty marks that case authored; the heal did not, so the same pass
// disbanded him as a detail and snapped him into the station.
GOC_TEST(r4_a9_duty_heal_keeps_a_stray_officer_on_his_beat) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    std::size_t stray = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && stray == SIZE_MAX; ++i) {
        const World::PoliceDutyView v = w.police_duty_view(i);
        if (v.role == 1 && v.authored && all[i].alive && all[i].on_map()) stray = i;
    }
    EXPECT(stray != SIZE_MAX);
    if (stray == SIZE_MAX) return;
    const int col = all[stray].fine_col, row = all[stray].fine_row;
    w.debug_forget_police_duty(stray);
    EXPECT_EQ(w.police_duty_view(stray).role, -1);
    w.debug_run_police_upkeep();
    const World::PoliceDutyView v = w.police_duty_view(stray);
    EXPECT_EQ(v.role, 1);
    EXPECT(v.authored);
    EXPECT_EQ(static_cast<int>(w.entities().all()[stray].fine_col), col);
    EXPECT_EQ(static_cast<int>(w.entities().all()[stray].fine_row), row);
    const goc::core::OrderQueue* q = w.orders().queue(stray);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::Patrol);
}

// ---------------------------------------------------------------------------
// B10: 0x599520 names the gang whose mayor-hostility byte is strictly the greatest of
// the four, and nobody otherwise. The recode's scan dropped its running maximum at a
// tie, so 50 / 50 / 20 named the gang with 20.
GOC_TEST(r4_b10_crackdown_names_the_strict_maximum_or_nobody) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    auto& crimes = w.justice().crimes_mutable();
    crimes.clear();
    EXPECT_EQ(w.news_crackdown_target(), -2);
    for (int i = 0; i < 9; ++i) {   // nine fresh bombings on the police docket
        goc::core::CrimeEvent c;
        c.order_type = 25;
        c.decay = 2;
        c.col = static_cast<std::uint16_t>(i);
        crimes.push_back(c);
    }
    const auto target = [&](int a, int b, int c, int d) {
        w.mayor_sentiment().hostility = {static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                                         static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d)};
        return w.news_crackdown_target();
    };
    EXPECT_EQ(target(50, 20, 30, 10), 0);
    EXPECT_EQ(target(10, 60, 30, 20), 1);
    EXPECT_EQ(target(10, 20, 70, 30), 2);
    EXPECT_EQ(target(10, 20, 30, 80), 3);
    EXPECT_EQ(target(50, 50, 20, 10), -1);   // the finding's case: not gang 2
    EXPECT_EQ(target(50, 20, 50, 10), -1);
    EXPECT_EQ(target(20, 50, 10, 50), -1);
    EXPECT_EQ(target(40, 40, 40, 40), -1);
    EXPECT_EQ(target(40, 40, 40, 90), 3);    // a tie under the maximum does not matter
    // The maximum is a gang that is gone: city[127 + g] is null, no gang is named.
    gang_of(w, 3).active = false;
    EXPECT_EQ(target(10, 20, 30, 80), -1);
    EXPECT_EQ(target(10, 20, 70, 30), 2);
}

// ---------------------------------------------------------------------------
// B8: a registered prisoner rides his captor (the recode's custody anchor). A captor
// who left the gang (sacked, deserted) is alive and on the map, so the tick sweep kept
// the record; the weekly pass skipped it for the bad gang and the player's own actions
// were refused for the same reason: the captive was held for ever.
GOC_TEST(r4_b8_prisoner_of_a_captor_who_left_goes_free) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const std::size_t captor = first_person(w, 29, 0);
    const std::size_t captive = first_person(w, 28, 1);
    EXPECT(captor != SIZE_MAX && captive != SIZE_MAX);
    if (captor == SIZE_MAX || captive == SIZE_MAX) return;
    goc::core::Abduction ab;
    ab.captor_index1 = static_cast<std::uint32_t>(captor) + 1;
    ab.captive_index1 = static_cast<std::uint32_t>(captive) + 1;
    ab.held = true;
    w.orders().abductions_mutable().push_back(ab);
    ent(w, captive).arrested = true;
    ent(w, captive).escort_officer = ab.captor_index1;

    // While the captor is the gang's, the weekly pass keeps the prisoner.
    w.debug_run_weekly_knowledge();
    EXPECT_EQ(w.orders().abductions().size(), 1u);
    EXPECT_EQ(static_cast<int>(w.orders().abductions()[0].status), 0);
    EXPECT(w.entities().all()[captive].arrested);

    ent(w, captor).gang = -1;   // he is out
    w.debug_run_weekly_knowledge();
    EXPECT(!w.entities().all()[captive].arrested);
    EXPECT_EQ(w.entities().all()[captive].escort_officer, 0u);
    EXPECT(w.orders().abductions().empty() ||
           w.orders().abductions()[0].status == 1);
    w.debug_run_weekly_knowledge();   // and the closed record is dropped
    EXPECT(w.orders().abductions().empty());
}

// ---------------------------------------------------------------------------
// B6: hire() re-bound the whole movement system to add one man: every state back to
// Stand, every walk dropped, every director's `controlled` flag cleared, in the middle
// of the week. crowd_dispatch adds its walker with ensure_agent; so does the hire now.
GOC_TEST(r4_b6_a_hire_leaves_the_street_walking) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.scheduler().set_speed_level(0);
    // Let the civilians' first errands start.
    std::vector<std::size_t> walkers;
    for (int burst = 0; burst < 400 && walkers.size() < 20; ++burst) {
        w.advance(0.24);
        walkers.clear();
        for (std::size_t i = 0; i < w.entities().size(); ++i) {
            const auto p = w.movement().walk_probe(i);
            if (p.has_agent && p.controlled && p.directed && !p.done) walkers.push_back(i);
        }
    }
    EXPECT(walkers.size() >= 20u);
    if (walkers.size() < 20) return;
    std::vector<goc::core::MovementSystem::WalkProbe> before;
    for (const std::size_t i : walkers) before.push_back(w.movement().walk_probe(i));
    const std::size_t n = w.entities().size();
    w.debug_set_gang_cash(0, 50000);
    EXPECT(hire_one(w, 29));
    EXPECT_EQ(w.entities().size(), n + 1);
    int kept = 0;
    for (std::size_t k = 0; k < walkers.size(); ++k) {
        const auto p = w.movement().walk_probe(walkers[k]);
        if (p.has_agent && p.controlled && p.directed && p.dest_col == before[k].dest_col &&
            p.dest_row == before[k].dest_row)
            ++kept;
    }
    EXPECT_EQ(kept, static_cast<int>(walkers.size()));
    EXPECT(w.movement().walk_probe(n).has_agent);   // the new man has his agent
}

// ---------------------------------------------------------------------------
// B2 (with B11's slot): leaving a gang is Gang_RemoveMember 0x6D87A0, which unlinks the
// man and runs his vt+0x108. For a lieutenant that is 0x48D500: the release 0x48D8F0
// (his arms back to the gang's stock 0x48D830, his men to the pool with +0xBC / +0xC0
// cleared, his cars back to the garage), then a plain hood record. The accountant's
// and the lawyer's slots (+0x488 / +0x48C) are emptied. dismiss() only cleared the gang
// and the wage: the man kept the business he ran (its profit then went to a civilian's
// till that nothing banks), his crew, his orders and the gang's guns.
// W2 (main's approval): what the front keeps depends on his class. A class-28 man's
// vt+0x108 is 0x4D93F0 (vtable 0x77EF60): on his posted cell it runs vt+0xAC(his +0x74), so
// his command hosts the front (0x525710's class-30 arm) and the gang eats its running cost.
// The lieutenant / boss release 0x48D500 (class 31) writes no cell, and that front leaves
// the gang with him (retail counts a business for a gang through its occupier, 0x669390,
// 0x627A20). This test's runner is a Scene1 class-28 manager.
GOC_TEST(r4_b2_a_sacked_runner_leaves_his_business_crew_and_stock) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    Cell* front = run_front(w, 0);
    EXPECT(front != nullptr);
    if (!front) return;
    const std::size_t runner = front->runner_entity - 1;
    const std::size_t hood = first_person(w, 29, 0);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    ent(w, hood).crew_leader_index1 = static_cast<std::uint32_t>(runner) + 1;
    ent(w, runner).lt_armory[0] = 2;
    ent(w, runner).lt_vehicles[0] = 1;
    const auto guns_of = [&] {
        int n = 0;
        for (int k = 0; k < World::kResKinds; ++k) n += w.res_weapon_pool(0, k);
        return n;
    };
    const int guns = guns_of();
    const int cars = w.res_vehicle_pool(0, 0);
    Order stand;
    stand.kind = OrderKind::Stand;
    w.orders().assign(runner, stand);
    EXPECT(has_order(w, runner));

    w.dismiss(runner);
    EXPECT_EQ(w.entities().all()[runner].gang, -1);
    EXPECT_EQ(front->runner_entity, 0u);                  // the post is vacated
    EXPECT_EQ(static_cast<int>(front->runner_gang), 0);   // W2: 0x4D93F0, his command hosts it
    EXPECT_EQ(w.entities().all()[hood].crew_leader_index1, 0u);
    EXPECT(!has_order(w, runner));
    EXPECT_EQ(w.entities().all()[runner].lt_armory[0], 0);
    EXPECT_EQ(w.entities().all()[runner].lt_vehicles[0], 0);
    EXPECT_EQ(guns_of(), guns + 2);
    EXPECT_EQ(w.res_vehicle_pool(0, 0), cars + 1);

    // The week's money: his till no longer collects the front's profit (the sweep's
    // fault), and the gang's treasury and legal lane do not move for it either. The
    // shop is its keeper's again, or nobody's when it has none.
    const auto till = w.entities().all()[runner].till;
    const std::int64_t cash = w.gangs()[0].cash;
    const std::int64_t lane = w.gangs()[0].ledger.legal_income;
    EXPECT(w.debug_run_master_money(*front));
    EXPECT(w.entities().all()[runner].till == till);
    // W2 (main's approval): the hosted front earns 0 and the gang eats its running cost.
    EXPECT_EQ(static_cast<int>(front->biz_profit), -420);
    EXPECT_EQ(w.gangs()[0].cash, cash + front->biz_profit);   // the gang eats the cost (-420)
    EXPECT_EQ(w.gangs()[0].ledger.legal_income, lane + front->biz_profit);
}

// B2: the panel sack keeps its wave-16 result (0x686870: cancel his orders 0x50F510,
// then the same 0x6D87A0): the post is vacated and the business stays the gang's, run
// from the HQ. That it differs from a desertion or a roster sack is the recode's own
// rule: what retail's cell+0x2C holds once the owner's record is released is not
// established (see World::release_gang_member).
GOC_TEST(r4_b2_the_panel_sack_keeps_the_business_with_the_gang) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    Cell* front = run_front(w, 0);
    EXPECT(front != nullptr);
    if (!front) return;
    const std::size_t runner = front->runner_entity - 1;
    EXPECT(w.sack_manager(front->fine_col, front->fine_row, 0));
    EXPECT_EQ(w.entities().all()[runner].gang, -1);
    EXPECT_EQ(front->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(front->runner_gang), 0);
}

// 0x4C3AA0 L43-L45: the class weekly of a man posted at a cell (+0x150 bit 0, which
// travels with the cell's occupier pointer, the recode's Cell::runner_entity) takes the
// manager branch; the person reset 0x460300 is the other arm (L102), so its leave test
// (0x460300 L200-L201) is never reached for him ('s ce186ac3). This test
// used to read a posted front runner deserting at the weekly morale pass and taking
// his front with him; under 0x4C3AA0 that premise is unreachable. It is now the
// 0x4C3AA0 pin, on the coordinator's ruling: the same set-up, and he stays.
// The release side a desertion would run (the post vacated, the shop nobody's, his
// crew cleared, no money moved) is pinned through the roster sack, which reaches the
// same release_gang_member: r4_b2_a_sacked_runner_leaves_his_business_crew_and_stock.
GOC_TEST(r4_b2_a_posted_manager_never_reaches_the_leave_test) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    Cell* front = run_front(w, 1);
    EXPECT(front != nullptr);
    if (!front) return;
    const std::size_t runner = front->runner_entity - 1;
    const std::size_t hood = first_person(w, 29, 1);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    ent(w, hood).crew_leader_index1 = static_cast<std::uint32_t>(runner) + 1;
    ent(w, runner).wage = 10;      // a fifth of what a lieutenant expects: -32 a week
    ent(w, runner).loyalty = 20;
    const int deserted = static_cast<int>(w.entities().all()[runner].deserted_gang);
    const std::uint32_t post = front->runner_entity;
    w.debug_run_weekly_crew_morale();
    EXPECT_EQ(w.entities().all()[runner].gang, 1);
    EXPECT_EQ(static_cast<int>(w.entities().all()[runner].deserted_gang), deserted);
    EXPECT_EQ(front->runner_entity, post);
    EXPECT_EQ(static_cast<int>(front->runner_gang), 1);   // the front stays the gang's
}

// B11: the +0x488 / +0x48C slots. 0x6D87A0 empties the slot when its man leaves; the
// recode left it, and its readers took whoever stood at that index for the gang's
// accountant or lawyer (justice.cpp and gang_finance.cpp test alive and gang).
GOC_TEST(r4_b11_a_specialist_slot_names_a_live_man_of_the_gang_or_nobody) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.debug_set_gang_cash(0, 50000);

    // The slot empties when its man is sacked.
    EXPECT(hire_one(w, 26));
    const std::uint32_t acct1 = w.gangs()[0].accountant_index1;
    EXPECT_EQ(acct1, static_cast<std::uint32_t>(w.entities().size()));
    w.dismiss(acct1 - 1);
    EXPECT_EQ(w.gangs()[0].accountant_index1, 0u);

    // A stale slot (a man who has since joined a rival) is not "released" by the hire
    // that replaces it.
    const std::size_t rival = first_person(w, 29, 1);
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    const std::uint16_t rival_wage = w.entities().all()[rival].wage;
    gang_of(w, 0).attorney_index1 = static_cast<std::uint32_t>(rival) + 1;
    EXPECT(hire_one(w, 27));
    EXPECT_EQ(w.entities().all()[rival].gang, 1);
    EXPECT_EQ(w.entities().all()[rival].wage, rival_wage);
    EXPECT_EQ(w.gangs()[0].attorney_index1, static_cast<std::uint32_t>(w.entities().size()));

    // 0x59B9C0 sums the books of the gangs that have a lawyer: a dead one is none.
    for (std::size_t g = 0; g < 4; ++g) {
        gang_of(w, g).attorney_index1 = 0;
        w.politics().employed_police[g] = 0;
    }
    const std::size_t dead = first_person(w, 29, 2);
    EXPECT(dead != SIZE_MAX);
    if (dead == SIZE_MAX) return;
    w.debug_kill_person(static_cast<std::uint32_t>(dead) + 1, 2);
    gang_of(w, 2).attorney_index1 = static_cast<std::uint32_t>(dead) + 1;
    w.politics().employed_police[2] = 150;
    EXPECT(!w.news_fbi_dismissal());

    // 0x6DEB20's accountant term: 2 * skill / 3 of a live accountant of the gang, else 1.
    w.justice().fbi().pressure[0] = 10;
    auto& report = const_cast<goc::core::WeeklyReport&>(w.last_week());
    report.gang_ledgers.assign(4, goc::core::GangLedger{});
    report.gang_ledgers[0].legal_income = 1000;
    report.gang_ledgers[0].illegal_income = 100000;
    gang_of(w, 0).accountant_index1 = 0;
    const std::int64_t none = w.gang_risky_money(0);
    EXPECT(none > 0);
    ent(w, rival).stealth = 240;   // a rival's man at the stale index
    gang_of(w, 0).accountant_index1 = static_cast<std::uint32_t>(rival) + 1;
    EXPECT_EQ(w.gang_risky_money(0), none);
}

// ---------------------------------------------------------------------------
// B4: the muster's "field unit" filter was tag 28 / 29 / 31 or source 0xFF (hired at
// run time). hire() gives the human's accountant and lawyer source 0xFF and tag 26 /
// 27, so they were bound to a crew, summoned to the rendezvous and armed. Retail's
// teams are the lieutenant lists and the pool roster +0x13C (0x6D4690 step 4); the two
// specialists live in the gang's +0x488 / +0x48C slots and are on neither.
GOC_TEST(r4_b4_the_accountant_and_the_lawyer_are_not_mustered) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.debug_set_gang_cash(0, 50000);
    EXPECT(hire_one(w, 26));
    EXPECT(hire_one(w, 27));
    const std::size_t acct = w.gangs()[0].accountant_index1 - 1;
    const std::size_t law = w.gangs()[0].attorney_index1 - 1;
    const auto lts = idle_people(w, 0, 28);
    EXPECT(!lts.empty());
    if (lts.empty()) return;
    CapturedOrder c;
    c.unit_index1 = static_cast<std::uint32_t>(lts[0]) + 1;
    c.order.kind = OrderKind::GoTo;
    c.order.dest_col = static_cast<std::uint16_t>(w.gangs()[0].hq_col + 3);
    c.order.dest_row = static_cast<std::uint16_t>(w.gangs()[0].hq_row);
    w.muster_gang_orders(0, {c});
    EXPECT(!w.meetings().meetings().empty());
    for (const std::size_t who : {acct, law}) {
        const Entity& e = w.entities().all()[who];
        EXPECT_EQ(e.crew_leader_index1, 0u);
        EXPECT_EQ(static_cast<int>(e.week_order_mode), 0);
        EXPECT(e.raw_tag == 26 || e.raw_tag == 27);
        for (const goc::core::Meeting& m : w.meetings().meetings())
            EXPECT(std::find(m.en_route.begin(), m.en_route.end(),
                             static_cast<std::uint32_t>(who) + 1) == m.en_route.end());
    }
}

// ---------------------------------------------------------------------------
// B9: the muster bound every idle hood whose leader was not among the IDLE leaders to
// the smallest idle crew: a hood whose lieutenant was out on a job changed crews. For
// the human gang that undoes the player's own arrangement (retail's human weekly
// 0x6D6860 moves nobody). A hood with no leader, or one whose leader is dead or out
// of the gang, is still placed.
GOC_TEST(r4_b9_the_humans_hood_stays_in_his_lieutenants_crew) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const auto lts = idle_people(w, 0, 28);
    const auto hoods = idle_people(w, 0, 29);
    EXPECT(lts.size() >= 3 && hoods.size() >= 3);
    if (lts.size() < 3 || hoods.size() < 3) return;
    const auto i1 = [](std::size_t i) { return static_cast<std::uint32_t>(i) + 1; };
    // hoods[0] is lts[0]'s man, and lts[0] is out on a job; hoods[1] has no leader;
    // hoods[2]'s leader is dead.
    for (const std::size_t h : hoods) ent(w, h).crew_leader_index1 = i1(lts[1]);
    ent(w, hoods[0]).crew_leader_index1 = i1(lts[0]);
    ent(w, hoods[1]).crew_leader_index1 = 0;
    ent(w, hoods[2]).crew_leader_index1 = i1(lts[2]);
    Order job;
    job.kind = OrderKind::Stand;
    w.orders().assign(lts[0], job);
    w.debug_kill_person(i1(lts[2]), 2);
    CapturedOrder c;
    c.unit_index1 = i1(lts[1]);
    c.order.kind = OrderKind::GoTo;
    c.order.dest_col = static_cast<std::uint16_t>(w.gangs()[0].hq_col + 3);
    c.order.dest_row = static_cast<std::uint16_t>(w.gangs()[0].hq_row);
    w.muster_gang_orders(0, {c});
    EXPECT_EQ(w.entities().all()[hoods[0]].crew_leader_index1, i1(lts[0]));
    EXPECT(w.entities().all()[hoods[1]].crew_leader_index1 != 0u);
    EXPECT(w.entities().all()[hoods[2]].crew_leader_index1 != i1(lts[2]));
    EXPECT(w.entities().all()[hoods[2]].crew_leader_index1 != 0u);
}

// B9, the rivals' half: REJECTED as retail's own behaviour. The AI weekly 0x6D6070 runs
// 0x6D6DA0 ahead of the planner: every lieutenant of the gang is released (vt+0x158,
// his men back to the pool) and re-made as a plain 0xCC hood, and 0x6D4690 then builds
// the week's teams from the whole pool. No rival hood keeps his crew from one week to
// the next, so the recode's re-binding stays as it was.
GOC_TEST(r4_b9_a_rivals_hood_is_re_teamed_each_week) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const auto lts = idle_people(w, 1, 28);
    const auto hoods = idle_people(w, 1, 29);
    EXPECT(lts.size() >= 2 && !hoods.empty());
    if (lts.size() < 2 || hoods.empty()) return;
    const auto i1 = [](std::size_t i) { return static_cast<std::uint32_t>(i) + 1; };
    ent(w, hoods[0]).crew_leader_index1 = i1(lts[0]);
    Order job;
    job.kind = OrderKind::Stand;
    w.orders().assign(lts[0], job);   // his lieutenant is out
    CapturedOrder c;
    c.unit_index1 = i1(lts[1]);
    c.order.kind = OrderKind::GoTo;
    c.order.dest_col = static_cast<std::uint16_t>(w.gangs()[1].hq_col + 3);
    c.order.dest_row = static_cast<std::uint16_t>(w.gangs()[1].hq_row);
    w.muster_gang_orders(1, {c});
    EXPECT(w.entities().all()[hoods[0]].crew_leader_index1 != i1(lts[0]));
    EXPECT(w.entities().all()[hoods[0]].crew_leader_index1 != 0u);
}

// ---------------------------------------------------------------------------
// A3: execute_police_raid marks every squad member "pulled", then clears the orders of
// the ones who ride the fleet car home. The per-tick shepherd (drain_crime_alerts ->
// police_restore_duty) reads an order-less pulled officer as done with his incident:
// the driver got a walk-home GoTo on top of his ride and the hidden riders after him.
// The weekly pass has skipped live squad members; the shepherd did not.
GOC_TEST(r4_a3_the_shepherd_leaves_a_raid_squad_on_its_ride_home) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.scheduler().set_speed_level(0);
    const double ts = w.scheduler().tick_seconds();
    // An operational premises of the human's, 8 to 24 cells from a precinct (a cell
    // where four or more officers stack), so the squad has a real ride each way.
    std::vector<std::pair<int, int>> stations;
    {
        std::map<std::pair<int, int>, int> stacks;
        for (const Entity& e : w.entities().all())
            if (e.kind == EntityKind::Person && e.alive && e.raw_tag >= 17 && e.raw_tag <= 20)
                ++stacks[{e.fine_col, e.fine_row}];
        for (const auto& [cell, n] : stacks)
            if (n >= 4) stations.push_back(cell);
    }
    Cell* host = nullptr;
    for (Cell& c : grid_of(w).cells_mutable()) {
        if (!c.is_business() || c.premises || c.closed_weeks != 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        bool near = false;
        for (const auto& s : stations) {
            const int d = std::max(std::abs(s.first - static_cast<int>(c.fine_col)),
                                   std::abs(s.second - static_cast<int>(c.fine_row)));
            near = near || (d >= 8 && d <= 24);
        }
        if (!near || !w.install_premises(c.fine_col, c.fine_row, 12, 0, 500)) continue;
        c.premises->status = 0;
        host = &c;
        break;
    }
    EXPECT(host != nullptr);
    if (!host) return;
    for (int i = 0; i < 2; ++i) w.advance(ts);
    {   // the solved F.B.I. racket row 0x4F7750 files for a type-12 premises
        goc::core::CrimeEvent c;
        c.serial = w.justice().next_serial();
        w.justice().set_next_serial(c.serial + 1);
        c.order_type = 57;
        c.state = goc::core::CrimeState::Solved;
        c.owner = 1;
        c.gang = 0;
        c.suspicion = 100;
        c.col = host->fine_col;
        c.row = host->fine_row;
        w.justice().crimes_mutable().push_back(c);
    }
    w.debug_run_police_raids();
    EXPECT_EQ(w.raid_squads().squads().size(), 1u);
    if (w.raid_squads().squads().empty()) return;
    bool executed = false;
    for (int burst = 0; burst < 3000 && !executed; ++burst) {
        w.advance(ts);
        executed = host->pending_disposal() == 1;   // X6 (main's approval): 0x584940
    }
    EXPECT(executed);
    EXPECT(!w.raid_squads().squads().empty());
    if (!executed || w.raid_squads().squads().empty()) return;
    const goc::core::RaidSquad sq = w.raid_squads().squads().front();
    EXPECT(sq.phase == goc::core::RaidSquadPhase::Return);
    EXPECT(sq.riding);   // nobody to arrest: the whole squad rides home
    if (!sq.riding || sq.members.empty() || sq.car_index1 == 0) return;
    const std::size_t lead = sq.members.front().index1 - 1;
    const std::size_t car = sq.car_index1 - 1;
    const auto car_from_station = [&] {
        const Entity& v = w.entities().all()[car];
        return std::max(std::abs(static_cast<int>(v.fine_col) - sq.station_col),
                        std::abs(static_cast<int>(v.fine_row) - sq.station_row));
    };
    const int start = car_from_station();
    int orders_on_the_ride = 0, ride_ticks = 0;
    while (ride_ticks < 6000 && !w.raid_squads().squads().empty() &&
           w.raid_squads().squads().front().riding && w.driving().riding(lead)) {
        w.advance(ts);
        ++ride_ticks;
        if (w.driving().riding(lead) && has_order(w, lead)) ++orders_on_the_ride;
    }
    for (int k = 0; k < 6000 && !w.raid_squads().squads().empty(); ++k) w.advance(ts);
    std::printf("  ride home: %d ticks, car %d -> %d cells from the precinct, %d order ticks\n",
                ride_ticks, start, car_from_station(), orders_on_the_ride);
    EXPECT_EQ(orders_on_the_ride, 0);       // the driver was given nothing to walk
    EXPECT(ride_ticks > 20);                // and drove
    EXPECT(car_from_station() < start);     // the car came back with them
    EXPECT(w.raid_squads().squads().empty());
    for (const goc::core::RaidSquadMember& m : sq.members)
        EXPECT(!w.entities().all()[m.index1 - 1].aboard);
}

// ---------------------------------------------------------------------------
// A7: the pump rebuilt its squads from the officers' orders in one pass over the store:
// a head opens his squad, a man joins the squad of the head his order names. A man
// whose index is below his head's came first and found no squad. The former draws
// from a pool the investigation former has reordered (its detective swap), so that
// happens; such a man never boarded and followed the car on foot.
GOC_TEST(r4_a7_a_backup_squad_keeps_every_man_whatever_his_index) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    const goc::data::EconomicsTable* econ = economics_table();
    EXPECT(econ != nullptr);
    if (!econ) return;
    World w;
    w.set_economics_table(econ);
    EXPECT(load_scene(w, "Scene1"));
    // Pending street crimes with a suspect: the investigation former drafts a
    // detective for each and swaps him to the head of what is left of the pool.
    const std::size_t suspect = first_person(w, 29, 1);
    EXPECT(suspect != SIZE_MAX);
    if (suspect == SIZE_MAX) return;
    for (int k = 0; k < 12; ++k) {
        goc::core::CrimeEvent c;
        c.serial = w.justice().next_serial();
        w.justice().set_next_serial(c.serial + 1);
        c.order_type = 0x12;
        c.state = goc::core::CrimeState::Pending;
        c.gang = 1;
        c.suspicion = 100;
        c.col = static_cast<std::uint16_t>(w.gangs()[1].hq_col + k);
        c.row = static_cast<std::uint16_t>(w.gangs()[1].hq_row);
        c.suspects.push_back(static_cast<std::uint32_t>(suspect) + 1);
        w.justice().crimes_mutable().push_back(c);
    }
    const double ts = w.scheduler().tick_seconds();
    w.advance(ts);   // the scene build runs the formers, the pump reads their orders
    int heads = 0, men = 0, below_head = 0;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (w.police_duty_view(i).role != 5) continue;
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (!q || !q->has_current() || q->current()->kind != OrderKind::Patrol) continue;
        const std::uint32_t head1 = q->current()->target_index1;
        if (head1 == 0) {
            ++heads;
        } else {
            ++men;
            if (i + 1 < head1) ++below_head;
        }
    }
    std::printf("  %d heads, %d men (%d below their head's index); the pump holds %zu + %zu\n",
                heads, men, below_head, w.debug_backup_squads(), w.debug_backup_squad_men());
    EXPECT_EQ(heads, 16);        // 0x576F50: Block = 16
    EXPECT_EQ(men, 48);
    EXPECT(below_head > 0);      // the case is in the draw
    EXPECT_EQ(w.debug_backup_squads(), static_cast<std::size_t>(heads));
    EXPECT_EQ(w.debug_backup_squad_men(), static_cast<std::size_t>(men));
}

// ---------------------------------------------------------------------------
// B12: REJECTED, does not reproduce. The sweep read plan_illegal (task 6, Set Up Illegal
// 0x6937D0) as taking the step's price off the +0x518 funds before buy() / setup() find
// that no unit is left. The order of the two lines is as it says, and retail pairs them
// (L195-205: the order 0x4075E0(6), its list append 0x4B9D60, then +1304 -= price). But
// the handler's own entry test (`u >= units.size()`) is reached with the cursor already
// past the last unit whenever the week's men are used up: every week-long planner
// ahead of task 6 in the walk (the guards, the collect and extort batches) steps the
// cursor as it places its orders. No plan staged here takes money without an order.
// (S14: retail's planners plant without men, so that cursor no longer stops task 6; see
// the fewer-men re-pin below.)
// (the team's 0x4917D0 week now runs the cash check, and a buy planned and paid
// for can be dropped on it, as retail drops it: the re-pin below.)
// This pins that shape on Scene1's gang 3, whose first plan posts three week-long
// guards, one to a man, and then buys the shop its premises will sit in.
GOC_TEST(r4_b12_task_6_takes_its_price_only_with_an_order) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    // With `free_men` of the gang free and everyone else on a job: what left the funds
    // word and whether a site order was planned. The treasury sits under the purchase
    // lanes' $500 cushion and last week's income is nil, so task 6 is the only spender.
    struct Plan { std::int64_t spent = 0; int site_orders = 0; };
    const auto plan_with = [](std::size_t free_men, std::int64_t cash) {
        Plan out;
        World w;
        EXPECT(load_scene(w, "Scene1"));
        w.debug_skip_opening_plan();
        const std::size_t g = 3;
        const auto hoods = idle_people(w, static_cast<int>(g), 29);
        EXPECT(hoods.size() >= free_men);
        if (hoods.size() < free_men) return out;
        Order job;
        job.kind = OrderKind::Stand;
        const auto& all = w.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != EntityKind::Person || !all[i].alive ||
                all[i].gang != static_cast<int>(g) || has_order(w, i))
                continue;
            if (std::find(hoods.begin(), hoods.begin() + static_cast<std::ptrdiff_t>(free_men), i) !=
                hoods.begin() + static_cast<std::ptrdiff_t>(free_men))
                continue;
            w.orders().assign(i, job);
        }
        w.debug_set_gang_cash(g, cash);
        w.debug_set_gang_budget(g, 30000);
        w.debug_run_gang_ai();
        out.spent = 30000 - w.gangs()[g].ledger.ai_budget;
        const auto site_order = [](const Order& o) {
            return o.kind == OrderKind::BuyPremises || o.kind == OrderKind::SetUpBusiness;
        };
        for (const goc::core::Meeting& m : w.meetings().meetings())
            if (m.gang == static_cast<int>(g))
                for (const CapturedOrder& c : m.captured)
                    if (site_order(c.order)) ++out.site_orders;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].gang == static_cast<int>(g))
                if (const goc::core::OrderQueue* q = w.orders().queue(i))
                    if (q->has_current() && site_order(*q->current())) ++out.site_orders;
        return out;
    };
    // S15 set-up (main's ruling): the weekly quota 0x6D7080 L436-L466 (S14, 89f15a35)
    // takes clamp(15 * (2 * pool) / 100, 1, 3) men out of the pool as lieutenants before
    // the binding counts it, so a pool of one leaves no free man. "One" is a pool of two:
    // the quota takes one and one reaches the binding, the case's premise.
    const Plan one = plan_with(2, 400), three = plan_with(3, 400), four = plan_with(4, 400);
    const Plan paid = plan_with(4, 20000);
    std::printf("  free men 2 (1 past the quota) / 3 / 4: funds spent %lld / %lld / %lld, site orders %d / %d / %d; "
                "4 with the cash: %d\n",
                static_cast<long long>(one.spent), static_cast<long long>(three.spent),
                static_cast<long long>(four.spent), one.site_orders, three.site_orders,
                four.site_orders, paid.site_orders);
    // Re-pin: B12 is retail's. Four men: task 6 plans the buy and its
    // price leaves the +0x518 funds (0x6937D0 L195-L205), then the team's week refuses it
    // on the cash (0x4917D0 -7 @0x491DC7: the money orders' sum over gang +0x514, here
    // 400) and 0x6D4690 drops it (L815-L843: the kind's failed bit; 0x48FAE0 and the
    // GangOrder dtor 0x67A120 give nothing back). With the cash for it, the buy is kept.
    // S21 re-pin (main's ruling): the -7 never fires on a task-6 order. 0x4917D0
    // L170-L175 / L214-L224 sums record +0x20 over kinds 6 / 8 / 9 / 0x11, and task 6's
    // order carries 0 there (the base ctor 0x566900 L28; 0x6937D0 writes the cell only),
    // so the buy is kept at a cash of 400 too. The funds are still spent at plan time.
    EXPECT_EQ(four.site_orders, 1);
    EXPECT(four.spent > 1000);
    EXPECT_EQ(paid.site_orders, 1);
    // Fewer (S14 re-pin): retail plants without men (0x6D4690 binds the free
    // men afterwards and deletes only an unmanned group's orders, L735-L770), so task 6
    // plans the buy and pays for it whatever the guards took; the team's week then
    // refuses it on the cash (-7 @0x491DC7), as with four. Spent, no order: the shape
    // 7b696be4 pinned for four men. S21 re-pin: kept, as with four (above).
    EXPECT_EQ(three.site_orders, 1);
    EXPECT(three.spent > 1000);
    EXPECT_EQ(one.site_orders, 1);
    EXPECT(one.spent > 1000);
}

// ---------------------------------------------------------------------------
// A5, the fault measured on the base: a generated city's store depended on the
// world stream's state when it was built. TrafficSystem::spawn_ambient rolls van or car
// per ambient vehicle on the world stream and DrivingSystem::seed_ambient_drivers gives
// a hidden driver to the cars only, so one seed built four times in a session gave four
// store sizes (2584 / 2581 / 2587 / 2588), and a "New City" save was refused on reload
// by the loader's entity-count check. The stream is reseeded at every scene build now
// (reset_session_state), so the same city is the same store.
GOC_TEST(r4_a5_a_generated_city_is_the_same_store_every_time) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    struct Store { std::size_t entities = 0; int vans = 0, cars = 0; };
    const auto store_of = [](const World& w) {
        Store s;
        s.entities = w.entities().size();
        for (const Entity& e : w.entities().all()) {
            if (e.kind != EntityKind::Vehicle) continue;
            if (e.raw_tag == 12) ++s.vans;
            if (e.raw_tag == 13) ++s.cars;
        }
        return s;
    };
    const auto ticks = [](World& w, int n) {
        const double ts = w.scheduler().tick_seconds();
        for (int i = 0; i < n; ++i) w.advance(ts);
    };
    World w;
    std::array<Store, 4> built{};
    EXPECT(load_city(w, 7));                 // 1: on a fresh World
    built[0] = store_of(w);
    ticks(w, 37);
    EXPECT(load_city(w, 7));                 // 2: after some ticks of the same city
    built[1] = store_of(w);
    EXPECT(load_scene(w, "Scene1"));
    ticks(w, 61);
    EXPECT(load_city(w, 7));                 // 3: after a stock scene
    built[2] = store_of(w);
    EXPECT(load_city(w, 9));
    play_a_week(w);
    EXPECT(load_city(w, 7));                 // 4: after a week of another city
    built[3] = store_of(w);
    std::printf("  city 7 built four times: %zu / %zu / %zu / %zu entities, vans %d / %d / %d / %d, "
                "cars %d / %d / %d / %d\n",
                built[0].entities, built[1].entities, built[2].entities, built[3].entities,
                built[0].vans, built[1].vans, built[2].vans, built[3].vans, built[0].cars,
                built[1].cars, built[2].cars, built[3].cars);
    EXPECT(built[0].vans > 0 && built[0].cars > 0);
    for (std::size_t k = 1; k < built.size(); ++k) {
        EXPECT_EQ(built[k].entities, built[0].entities);
        EXPECT_EQ(built[k].vans, built[0].vans);
        EXPECT_EQ(built[k].cars, built[0].cars);
    }
    World fresh;
    EXPECT(load_city(fresh, 7));
    EXPECT(differing_sections(w, fresh).empty());
}

// The same fault, through a save: new city, save at once, then a different scene loaded
// and played, then the save loaded back into that World (the city rebuilt first, as
// Session's load does). It loads, and its next week is the week of the game that never
// saved.
GOC_TEST(r4_a5_a_new_city_save_loads_into_a_world_that_played_something_else) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    const std::string path = goctest::temp_fixture("goc_lane_r4_newcity");
    World never_saved;
    EXPECT(load_city(never_saved, 7));
    never_saved.set_ticks_per_week(4000);

    World w;
    EXPECT(load_city(w, 7));
    w.set_ticks_per_week(4000);
    EXPECT(goc::core::save_world_state(w, "New City #7", path));
    EXPECT(load_scene(w, "Scene1"));           // a different scene, loaded and played
    play_a_week(w);
    EXPECT(load_city(w, 7));                   // the load rebuilds the city, then the snapshot
    w.set_ticks_per_week(4000);
    const bool loaded = goc::core::load_world_state(w, "New City #7", path);
    EXPECT(loaded);
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (!loaded) return;
    EXPECT_EQ(w.week(), 0u);
    expect_same_first_week(w, never_saved);
}

// ===========================================================================
// Part 3: A10. debug_run_ticks said it kept advance()'s cadence but ran its own copy
// of the tick: no press walkers, no ended-order hand-off, no go-straight effects, no
// chief strike, no works dressing, no backup pump, no crime-alert drain, no dead
// man's gun, no death mark, and an order context without the week, the newspaper orgs
// or the gang commands. A test driven by it ran a sim the game never runs (the raid
// squad's ride home, A3, was broken by the alert drain and passed every squad test).
// The two now run one body, World::run_sim_tick.
GOC_TEST(r4_a10_debug_run_ticks_runs_the_ticks_advance_runs) {
    if (!r4_test::install_present()) { std::printf("  (skipped: no install)\n"); return; }
    using namespace r4_test;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    w.debug_run_ticks(2);

    // The death mark and the dead man's gun (0x6F84B0).
    const std::size_t man = first_person(w, 29, 1);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    ent(w, man).weapon = 1;
    w.debug_kill_person(static_cast<std::uint32_t>(man) + 1, 2);
    w.debug_run_ticks(2);
    const Entity& dead = w.entities().all()[man];
    const Cell* at = w.grid()->at(dead.fine_col, dead.fine_row);
    EXPECT(at && (at->event_flags & 2) != 0);
    EXPECT_EQ(static_cast<int>(dead.weapon), 0);

    // The crime-alert drain: the nearest constable goes for the perpetrator.
    std::size_t officer = SIZE_MAX;
    for (std::size_t i = 0; i < w.entities().size() && officer == SIZE_MAX; ++i) {
        const Entity& e = w.entities().all()[i];
        if (e.kind == EntityKind::Person && e.on_map() && e.raw_tag == 17) officer = i;
    }
    const std::size_t perp = first_person(w, 29, 2);
    EXPECT(officer != SIZE_MAX && perp != SIZE_MAX);
    if (officer == SIZE_MAX || perp == SIZE_MAX) return;
    goc::core::CrimeAlert al;
    al.col = w.entities().all()[officer].fine_col;
    al.row = w.entities().all()[officer].fine_row;
    al.perp_index1 = static_cast<std::uint32_t>(perp) + 1;
    w.justice().alerts().push_back(al);
    w.debug_run_ticks(1);
    EXPECT(w.justice().alerts().empty());
    int escorts = 0;
    for (std::size_t i = 0; i < w.entities().size(); ++i) {
        const goc::core::OrderQueue* q = w.orders().queue(i);
        if (q && q->has_current() && q->current()->kind == OrderKind::ArrestEscort &&
            q->current()->target_index1 == al.perp_index1)
            ++escorts;
    }
    EXPECT_EQ(escorts, 1);
}
