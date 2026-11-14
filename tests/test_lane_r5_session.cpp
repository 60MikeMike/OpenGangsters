// (2026-11-12): row the session-load findings of the
// read-only sweep: F3 and F4, on
// game/session through an install-backed rig. Each test failed on the unfixed
// code in the way its finding says.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "game/app.h"
#include "game/app_assets.h"
#include "game/session.h"
#include "game/settings.h"
#include "game/sim_commands.h"
#include "game/ui/book_tables.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace {

// One install-backed rig (test_session.cpp's shape; the asset load is shared
// by this file's tests).
struct R5Rig {
    goc::platform::Vfs vfs{GOC_GAME_ROOT};
    goc::game::AppAssets assets;
    goc::game::AppConfig cfg;
    std::unique_ptr<goc::game::Settings> settings;
    goc::core::World world;
    std::unique_ptr<goc::game::SimCommands> cmd;
    std::unique_ptr<goc::game::AppContext> ctx;
    std::unique_ptr<goc::game::Session> session;
    bool ok = false;
};

R5Rig& rig() {
    static R5Rig r;
    static bool built = false;
    if (!built) {
        built = true;
        if (r.assets.load(r.vfs)) {
            r.cfg.game_root = GOC_GAME_ROOT;
            r.cfg.scene = "Scene1";
            const fs::path ini =
                fs::path(goctest::temp_fixture_dir("goc_r5_session_rig").string() + ".ini");
            std::error_code ec;
            fs::remove(ini, ec);
            r.settings = std::make_unique<goc::game::Settings>(ini);
            r.cmd = std::make_unique<goc::game::SimCommands>(r.world);
            r.ctx = std::make_unique<goc::game::AppContext>(goc::game::AppContext{
                r.cfg, r.vfs, r.assets, *r.settings, r.world, r.world, *r.cmd});
            r.session = std::make_unique<goc::game::Session>(*r.ctx);
            r.ok = true;
        }
    }
    return r;
}

// A PID-suffixed file under saves/ (the menu's "gocsave:" picks resolve there).
struct SaveSlot {
    std::string stem, file;
    explicit SaveSlot(const std::string& name) {
        std::error_code ec;
        fs::create_directories("saves", ec);
        stem = goctest::temp_fixture_dir(name).filename().string() + ".gocsave";
        file = "saves/" + stem;
    }
    ~SaveSlot() {
        std::error_code ec;
        fs::remove(file, ec);
    }
    std::string pick() const { return "gocsave:" + stem; }
};

std::vector<char> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool spit(const std::string& path, const std::vector<char>& b) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

}  // namespace

// ---- F3: a refused menu load ------------------------------------------------
// start_pick's "gocsave:" branch rebuilt the scene and only then applied the
// snapshot. A file the loader was going to refuse (a corrupt body: the v14
// checksum) therefore cost the player the live session: the world behind the
// menu was a fresh week-0 scene, and Continue resumed it. The gates that need
// no world (verify_save_state: magic, version, checksum) now run first, as
// reload_from_save's do.
GOC_TEST(rev2_f3_menu_load_of_a_corrupt_save_keeps_the_live_world) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    goc::game::Session::StartResult a = s.start_pick("Scene1", 1, 1, "L. T");
    EXPECT(a.started);
    r.world.debug_set_week(7);
    SaveSlot slot("goc_r5_f3_corrupt");
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    {
        std::vector<char> b = slurp(slot.file);
        EXPECT(b.size() > 4096);
        if (b.size() <= 4096) return;
        b[b.size() / 2] = static_cast<char>(b[b.size() / 2] ^ 0x5A);   // the checksum now fails
        EXPECT(spit(slot.file, b));
    }
    EXPECT(!goc::core::verify_save_state(slot.file));
    r.world.debug_set_week(9);   // the live session, two weeks on
    const std::size_t ents = r.world.entities().all().size();
    a = s.start_pick(slot.pick(), 1, 1, "L. T");
    EXPECT(!a.started && !a.gsv_loaded);
    EXPECT(!a.rebuilt);                    // nothing was torn down
    EXPECT_EQ(r.world.week(), 9u);         // the session the player had
    EXPECT_EQ(r.world.entities().all().size(), ents);
    EXPECT(s.scene_name == "Scene1");
}

// A file that passes those gates can still be refused by the apply (here: a
// city of another size, the F2 refusal). The scene has been rebuilt by then:
// the result says so, and the app drops the old session (session_live, the
// session UI) instead of offering to continue it.
GOC_TEST(rev2_f3_a_rebuilt_then_refused_load_reports_the_rebuild) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    SaveSlot slot("goc_r5_f3_rebuilt");
    r.cfg.new_game_w = 44;   // the QA-only --map-w / --map-h session
    r.cfg.new_game_h = 36;
    goc::game::Session::StartResult a = s.start_pick("new:31", 1, 1, "L. T");
    r.cfg.new_game_w = 40;
    r.cfg.new_game_h = 32;
    EXPECT(a.started);
    if (!a.started) return;
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    EXPECT(goc::core::verify_save_state(slot.file));
    a = s.start_pick("Scene1", 1, 1, "L. T");
    EXPECT(a.started && !a.rebuilt);   // a fresh start is not a lost session
    r.world.debug_set_week(5);
    a = s.start_pick(slot.pick(), 1, 1, "L. T");
    EXPECT(!a.started && !a.gsv_loaded);
    EXPECT(!a.load_fail_detail.empty());       // F2 still names itself
    EXPECT(a.rebuilt);                         // ... and the old session is gone
    EXPECT(s.scene_name == "New City #31");
    EXPECT_EQ(r.world.week(), 0u);
}

namespace {

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    return spit(path, b);
}

// The writer's per-section hashes with the re-stamped tick counter masked.
std::vector<std::pair<std::string, std::uint64_t>> state_rows(goc::core::World& w) {
    auto rows = goc::core::debug_save_section_hashes(w);
    for (auto& r : rows)
        if (r.first == "hdr_meta") r.second = 0;
    return rows;
}

std::size_t row_diffs(const std::vector<std::pair<std::string, std::uint64_t>>& a,
                      const std::vector<std::pair<std::string, std::uint64_t>>& b) {
    std::size_t diff = a.size() == b.size() ? 0 : 1;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (a[i] != b[i]) {
            ++diff;
            std::printf("  STATE-HASH DIFF: %s\n", a[i].first.c_str());
        }
    return diff;
}

// The New Game settings a test moves, put back when it ends.
struct SettingsGuard {
    goc::game::Settings& s;
    std::vector<std::pair<std::string, int>> old;
    explicit SettingsGuard(goc::game::Settings& st) : s(st) {
        for (const char* k : {"DEFAULT_MONEY", "DEFAULT_HOODS", "DEFAULT_GAMETYPE",
                              "DEFAULT_SGTERRITORY", "DEFAULT_SGWEALTH", "DEFAULT_SGPOWER",
                              "DEFAULT_TERRITORY"})
            old.emplace_back(k, s.get_int(k, -1));
    }
    ~SettingsGuard() {
        static const std::pair<const char*, int> kDefault[] = {
            {"DEFAULT_MONEY", 6000}, {"DEFAULT_HOODS", 6}, {"DEFAULT_GAMETYPE", 0},
            {"DEFAULT_SGTERRITORY", 100}, {"DEFAULT_SGWEALTH", 100000},
            {"DEFAULT_SGPOWER", 20}, {"DEFAULT_TERRITORY", 1}};
        for (std::size_t i = 0; i < old.size(); ++i)
            s.set_int(old[i].first, old[i].second >= 0 ? old[i].second : kDefault[i].second);
    }
};

}  // namespace

// ---- F4: a load applies the save's knobs, not the menu's --------------------
// (a) The session's economy strength and opponents AI rode no save: every menu
// load and cold Continue set the menu's current values, so a scenario session
// (opponents AI 0) came back at the menu's level. GOCS v62 carries
// both in the peekable header and the loader applies them; a pre-v62 file has
// none and takes the menu's values, as it did.
GOC_TEST(rev2_f4_a_scenario_save_brings_its_own_economy_and_opponents_ai) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    goc::game::Session::StartResult a = s.start_pick("Scene1", /*economy=*/2, /*opponents=*/3,
                                                     "L. T");
    EXPECT(a.started && a.scenario_start);
    // A scenario start: the menu's economy band, the opponents byte at 0.
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(r.world.opponents_ai(), 0);
    SaveSlot slot("goc_r5_f4_scenario");
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(slot.file, &gi));
    EXPECT(gi.present && gi.has_session);
    EXPECT_EQ(gi.economy_pct, goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(gi.opponents_ai, 0);

    // The menu has moved to Low / Aggressive since.
    a = s.start_pick(slot.pick(), /*economy=*/0, /*opponents=*/2, "L. T");
    EXPECT(a.started && a.gsv_loaded && !a.scenario_start);
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(r.world.opponents_ai(), 0);

    // The in-session reload takes the file's too (a quicksave of another run
    // of the scene).
    r.cmd->set_economy_strength({goc::game::ui::kEconomyPct[0]});
    r.cmd->set_opponents_ai({1});
    goc::core::SaveView sv;
    EXPECT(s.reload_from_save(slot.file, sv));
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(r.world.opponents_ai(), 0);

    // The ladder: the same image as v61 (the header block excised) carries no
    // knobs and takes the menu's, as every load did before v62.
    EXPECT(restamp(slot.file, 61));
    EXPECT(goc::core::peek_generation_identity(slot.file, &gi));
    EXPECT(gi.present && !gi.has_session);
    a = s.start_pick(slot.pick(), /*economy=*/0, /*opponents=*/2, "L. T");
    EXPECT(a.started && a.gsv_loaded);
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[0]);
    EXPECT_EQ(r.world.opponents_ai(), 2);
}

// (b) A "New City #<seed>" save is rebuilt by running the generator again, and
// the generator's inputs came from the menu as it stood at load time: the
// economy band, the opponents AI (it rolls the gangs' profiles and the war
// radius), DEFAULT_MONEY and DEFAULT_HOODS. A different menu grew a different
// city under the snapshot (or one the loader refused). The v62 header carries
// the four and generate_scene replays them.
GOC_TEST(rev2_f4_a_generated_city_save_regenerates_with_its_own_inputs) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    SettingsGuard guard(*r.settings);
    r.settings->set_int("DEFAULT_MONEY", 9000);
    r.settings->set_int("DEFAULT_HOODS", 9);
    goc::game::Session::StartResult a =
        s.start_pick("new:77", /*economy=*/2, /*opponents=*/2, "L. Donor");
    EXPECT(a.started);
    if (!a.started) return;
    EXPECT_EQ(r.world.victory().starting_cash, 9000);
    EXPECT_EQ(r.world.victory().starting_hoods, 9);
    EXPECT_EQ(r.world.victory().opponents_ai, 2);   // E1-11: the AI level, not the rival count
    SaveSlot slot("goc_r5_f4_newcity");
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    const auto donor = state_rows(r.world);
    const std::size_t donor_ents = r.world.entities().all().size();
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(slot.file, &gi));
    EXPECT(gi.present && gi.has_session);
    EXPECT_EQ(gi.gen_economy, 2);
    EXPECT_EQ(gi.opponents_ai, 2);
    EXPECT_EQ(gi.starting_cash, 9000);
    EXPECT_EQ(gi.starting_hoods, 9);

    // Another session's menu: Low economy, Passive rivals, the smallest start.
    r.settings->set_int("DEFAULT_MONEY", 3000);
    r.settings->set_int("DEFAULT_HOODS", 6);
    a = s.start_pick(slot.pick(), /*economy=*/0, /*opponents=*/0, "L. Other");
    EXPECT(a.started && a.gsv_loaded);
    if (!a.started) return;
    EXPECT_EQ(r.world.entities().all().size(), donor_ents);
    EXPECT_EQ(row_diffs(state_rows(r.world), donor), 0u);
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(r.world.opponents_ai(), 2);
    EXPECT_EQ(r.world.victory().economy_strength, 2);
    EXPECT_EQ(r.world.victory().starting_cash, 9000);
    EXPECT_EQ(r.world.victory().starting_hoods, 9);
    EXPECT(a.restart_pick == "new:77");
}

// The cold Continue chain (the app's hook) goes through the same file load.
GOC_TEST(rev2_f4_cold_continue_takes_the_saves_knobs) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    goc::game::Session::StartResult a = s.start_pick("Scene1", 2, 3, "L. T");
    EXPECT(a.started);
    r.world.debug_set_week(4);
    SaveSlot slot("goc_r5_f4_continue");
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    a = s.start_pick("new:79", 0, 2, "L. T");   // some other session, then the menu
    EXPECT(a.started);
    a = s.start_save(slot.file, /*economy=*/0, /*opponents=*/2, "L. T");
    EXPECT(a.started && a.gsv_loaded);
    EXPECT(s.scene_name == "Scene1");
    EXPECT_EQ(r.world.week(), 4u);
    EXPECT_EQ(r.world.economy_strength(), goc::game::ui::kEconomyPct[2]);
    EXPECT_EQ(r.world.opponents_ai(), 0);
    EXPECT(a.restart_pick == "Scene1");
}

// ---- F4c: the victory block ----------------------------------------------------
// (c) The victory block rode no save either: a Short Game (DEFAULT_GAMETYPE
// and its three targets) reloaded with whatever game type the menu showed at
// load time, so the win and lose conditions of a saved game changed with the
// menu. The v62 body tail carries the block; the regeneration does not need it
// (the generator never reads the type or the targets, and the Businesses
// grant World::load_generated does read lands only on state the snapshot
// then replaces: the test loads under another grant and every writer section
// matches the donor).
GOC_TEST(rev2_f4c_a_short_game_save_keeps_its_win_conditions) {
    R5Rig& r = rig();
    if (!r.ok) { std::printf("  (no install - skip)\n"); return; }
    goc::game::Session& s = *r.session;
    SettingsGuard guard(*r.settings);
    r.settings->set_int("DEFAULT_GAMETYPE", 2);          // the wealth game
    r.settings->set_int("DEFAULT_SGTERRITORY", 300);
    r.settings->set_int("DEFAULT_SGWEALTH", 250000);
    r.settings->set_int("DEFAULT_SGPOWER", 60);
    r.settings->set_int("DEFAULT_TERRITORY", 3);
    goc::game::Session::StartResult a = s.start_pick("new:78", 1, 1, "L. Short");
    EXPECT(a.started);
    if (!a.started) return;
    EXPECT_EQ(r.world.victory().type, 2);
    EXPECT_EQ(r.world.victory().target_assets, std::int64_t{250000});
    SaveSlot slot("goc_r5_f4c_short");
    EXPECT(goc::core::save_world_state(r.world, s.scene_name, slot.file));
    const auto donor = state_rows(r.world);

    // The menu now shows the territory game with other targets and more
    // starting businesses.
    r.settings->set_int("DEFAULT_GAMETYPE", 1);
    r.settings->set_int("DEFAULT_SGTERRITORY", 150);
    r.settings->set_int("DEFAULT_SGWEALTH", 400000);
    r.settings->set_int("DEFAULT_SGPOWER", 25);
    r.settings->set_int("DEFAULT_TERRITORY", 8);
    a = s.start_pick(slot.pick(), 1, 1, "L. Short");
    EXPECT(a.started && a.gsv_loaded);
    if (!a.started) return;
    const goc::core::VictoryInfo& v = r.world.victory();
    EXPECT_EQ(v.type, 2);
    EXPECT_EQ(v.target_blocks, 300);
    EXPECT_EQ(v.target_assets, std::int64_t{250000});
    EXPECT_EQ(v.target_weeks, 60);
    EXPECT_EQ(v.starting_blocks, 3);
    // The other grant (8 businesses a gang) left nothing behind.
    EXPECT_EQ(row_diffs(state_rows(r.world), donor), 0u);

    // The ladder: as v61 the file has no block and the menu's game stands.
    EXPECT(restamp(slot.file, 61));
    a = s.start_pick(slot.pick(), 1, 1, "L. Short");
    EXPECT(a.started && a.gsv_loaded);
    EXPECT_EQ(r.world.victory().type, 1);
    EXPECT_EQ(r.world.victory().target_blocks, 150);
}
