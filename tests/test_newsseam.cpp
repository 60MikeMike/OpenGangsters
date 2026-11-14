// Newspaper deaths-delta seam tests (wave-13 F1 — soak report finding:
// every load path rebased clip.news_prev_dead to the -1 sentinel, so the
// first rollover after a load reported zero deaths and the paper led
// BUSINESS BOOMS over a bloody week).
//
// The seam (game/news_seam.h): the baseline reconstructs from serialized
// state — corpse count now minus telemetry wk_kills (the deaths booked since
// the timeline's last rollover) — so the first post-load paper carries both
// the pre-save and post-load deaths of the interrupted week.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/news_seam.h"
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
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// Kill a live gang person through the counted contract every real death
// site follows (alive=false + action 13 + SimTelemetry::count_kill).
bool kill_one(goc::core::World& w) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    for (auto& e : all) {
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang < 0) continue;   // keep the civilian pool out of it
        e.alive = false;
        e.action = 13;
        w.telemetry_mutable().count_kill();
        return true;
    }
    return false;
}

}  // namespace

// Fresh world: the baseline equals the authored corpse count (wk_kills = 0)
// — week-0 deaths reach the week-1 paper instead of dying on the sentinel.
GOC_TEST(newsseam_fresh_world_baseline_is_corpse_count) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(w->telemetry().wk_kills, 0);
    EXPECT_EQ(goc::game::news_dead_baseline(*w),
              goc::game::news_dead_count(*w));
    std::printf("  fresh: corpses %d, baseline %d\n",
                goc::game::news_dead_count(*w),
                goc::game::news_dead_baseline(*w));
}

// The F1 seam: kill mid-week, save, load fresh — the reconstructed baseline
// excludes this week's deaths, so the next rollover's delta (the paper's
// deaths number) reports them. The old -1 sentinel yielded delta 0.
GOC_TEST(newsseam_post_load_paper_keeps_the_toll) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const int base0 = goc::game::news_dead_baseline(*w);

    // A bloody mid-week: two counted kills before the save.
    EXPECT(kill_one(*w));
    EXPECT(kill_one(*w));
    EXPECT_EQ(w->telemetry().wk_kills, 2);
    EXPECT_EQ(goc::game::news_dead_count(*w), base0 + 2);

    const std::string path = goctest::temp_fixture("goc_newsseam_test");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));

    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));

    // Corpses and the week's kill counter both survive the save.
    EXPECT_EQ(goc::game::news_dead_count(*w2), base0 + 2);
    EXPECT_EQ(w2->telemetry().wk_kills, 2);

    // The reconstructed baseline = the last rollover's corpse count...
    EXPECT_EQ(goc::game::news_dead_baseline(*w2), base0);
    // ...so the app's rollover delta (dead_now - prev) reports the toll.
    const int paper_deaths =
        goc::game::news_dead_count(*w2) - goc::game::news_dead_baseline(*w2);
    EXPECT_EQ(paper_deaths, 2);

    // A death AFTER the load joins the same paper.
    EXPECT(kill_one(*w2));
    EXPECT_EQ(goc::game::news_dead_count(*w2) -
                  goc::game::news_dead_baseline(*w2),
              3);
    std::printf("  post-load paper delta %d (sentinel would report 0)\n",
                paper_deaths);
    std::error_code ec;
    fs::remove(path, ec);
}

// Rollover parity: after a REAL weekly rollover the world's wk_kills resets,
// so a save taken parked (post-rollover) reconstructs baseline == corpse
// count — the next week's delta starts at zero exactly like the continuous
// session's snapshot does.
GOC_TEST(newsseam_parked_save_baseline_matches_rollover_snapshot) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(kill_one(*w));   // a death during week 0
    w->set_ticks_per_week(40);
    w->scheduler().set_speed_level(4);
    int budget = 400;
    while (w->week() < 1 && budget-- > 0) w->advance(0.031);
    EXPECT_EQ(w->week(), 1u);
    EXPECT_EQ(w->telemetry().wk_kills, 0);   // the rollover reset the row

    const std::string path = goctest::temp_fixture("goc_newsseam_parked");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(goc::game::news_dead_baseline(*w2),
              goc::game::news_dead_count(*w2));
    std::printf("  parked save: baseline %d == corpses %d\n",
                goc::game::news_dead_baseline(*w2),
                goc::game::news_dead_count(*w2));
    std::error_code ec;
    fs::remove(path, ec);
}

// The sim's milestone lead fills the front page's slot
// unless the (retail-earlier, 0x599780) election result claimed it; an
// empty lead leaves the existing derivation in charge.
GOC_TEST(newsseam_app1c_sim_lead_takes_the_front_page) {
    goc::core::World::NewsLead lead;
    EXPECT(!goc::game::sim_lead_takes_front_page(lead, 0));   // empty
    lead.headline = "THE GOOD LIFE!";
    lead.subline = "SOMEONE SPENDS BIG";
    EXPECT(goc::game::sim_lead_takes_front_page(lead, 0));
    // the election result (0x599780 runs first in 0x596640) outranks it
    EXPECT(!goc::game::sim_lead_takes_front_page(lead, 1));
    EXPECT(!goc::game::sim_lead_takes_front_page(lead, 2));
    EXPECT(!goc::game::sim_lead_takes_front_page(lead, 3));
    // a fresh world has no lead (the slot falls to the existing chain)
    const goc::core::World w;
    EXPECT(!goc::game::sim_lead_takes_front_page(w.news_lead(), 0));
}

// Finding (coordinator fix): "A new mayor" files once, on the
// rollover frame - never on the frames after it while the week's digest
// still says mayor_new (each re-file rang the cue, re-toasted and slammed
// the clock to speed 1 for the whole week).
GOC_TEST(newsseam_new_mayor_telegram_files_once_per_rollover) {
    using goc::game::new_mayor_telegram_due;
    EXPECT(new_mayor_telegram_due(true, true, 2));     // the rollover frame
    EXPECT(!new_mayor_telegram_due(false, true, 2));   // later frames, same week
    EXPECT(!new_mayor_telegram_due(true, false, 2));   // no change of mayor
    EXPECT(!new_mayor_telegram_due(true, true, -1));   // an NPC mayor
    // A week of frames after one change of mayor files exactly once.
    int filed = 0;
    for (int frame = 0; frame < 600; ++frame)
        if (new_mayor_telegram_due(frame == 0, true, 1)) ++filed;
    EXPECT_EQ(filed, 1);
}
