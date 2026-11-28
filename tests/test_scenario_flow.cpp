// P5 scenario-flow tests: manifest display
// names, section-25 blob tail semantics, and the weekly win/lose evaluator.
#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/scenario_manifest.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<goc::core::World> load_world_from(const std::string& folder,
                                                const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / folder / (scene + ".dat"),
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

std::optional<goc::core::World> load_world(const std::string& scene) {
    return load_world_from("Scenarios", scene);
}

}  // namespace

GOC_TEST(p5_manifest_display_names) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto m = goc::data::ScenarioManifest::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Scenario.xtx").string());
    EXPECT(m.has_value());
    if (!m) return;
    EXPECT_EQ(m->entries().size(), 10u);  // 10 SP cities
    const goc::data::ScenarioEntry* s2 = m->by_stem("Scene2");
    EXPECT(s2 != nullptr);
    if (s2) {
        EXPECT_EQ(s2->display, std::string("GOLD RUSH"));
        EXPECT(!s2->description.empty());
    }
    const goc::data::ScenarioEntry* s1 = m->by_stem("scene1");  // case-insensitive
    EXPECT(s1 != nullptr);
    if (s1) EXPECT_EQ(s1->display, std::string("FAT CHANCE"));
    const goc::data::ScenarioEntry* s6 = m->by_stem("Scene6");
    if (s6) EXPECT_EQ(s6->display, std::string("SOUTH OF THE RIVER"));
    EXPECT(m->by_stem("SceneVoid") == nullptr);
}

GOC_TEST(p5_victory_blob_tail_stock_values) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const goc::core::VictoryInfo& v = w->victory();
    // Oracle §8: every stock file: type 0, econ 0, AI 0, hoods 3, cash/blocks 0.
    EXPECT_EQ(v.type, 0);
    EXPECT_EQ(v.economy_strength, 0);
    EXPECT_EQ(v.opponents_ai, 0);
    EXPECT_EQ(v.starting_cash, 0);
    EXPECT_EQ(v.starting_hoods, 3);
    EXPECT_EQ(v.starting_blocks, 0);
    EXPECT(v.briefing.empty());  // only tutorial dats embed briefings
}

GOC_TEST(p5_outcome_none_at_load_and_week1) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->outcome() == goc::core::Outcome::None);
    // Type-0 scenario with 3 live rivals and positive cash: game continues.
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::None);
}

GOC_TEST(p5_territory_block_claims_match_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    // Scene1 claimed blocks per gang = 6/26/22/25.
    EXPECT_EQ(w->grid()->claimed_blocks(0), 6);
    EXPECT_EQ(w->grid()->claimed_blocks(1), 26);
    EXPECT_EQ(w->grid()->claimed_blocks(2), 22);
    EXPECT_EQ(w->grid()->claimed_blocks(3), 25);
    // Cell shape/attr capture: Scene1 has directed road lanes + pavements.
    std::size_t lanes = 0, pavements = 0;
    for (const auto& c : w->grid()->cells()) {
        if (c.shape != 0xFF && (c.shape & 7u) <= 3 && c.type == 0 &&
            (c.attr & 0x02))
            ++lanes;
        if (c.attr & 0x01) ++pavements;
    }
    EXPECT(lanes > 500u);
    EXPECT(pavements > 1000u);
}

// --- Authored gang rosters (sections 6-9) spawn as live entities ------------
// / §3.9: the exact gang walk's boss/lieutenants/owners/hoods +
// attached specialists become world entities at load (source_section 6+g).
// Scene1 fixture counts
//   g0 boss+3 lieut+1 owner+18 hoods+acct+lawyer = 25   (source 6)
//   g1 boss+3 lieut+1 owner+12 hoods+acct+lawyer = 19   (source 7)
//   g2 boss+3 lieut+1 owner+16 hoods+acct+lawyer = 23   (source 8)
//   g3 boss+5 lieut+1 owner                      =  7   (source 9)
GOC_TEST(p5_authored_rosters_spawn_as_entities) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // The lieutenants' nested hoods count too. These are retail's
    // live +0x528 at load: 26 / 20 / 24 / 27.
    static const std::size_t kExpect[4] = {26, 20, 24, 27};
    std::size_t per_source[4] = {0, 0, 0, 0};
    std::size_t tag26 = 0, tag27 = 0;
    for (const goc::core::Entity& e : w->entities().all()) {
        if (e.source_section < 6 || e.source_section > 9) continue;
        EXPECT(e.kind == goc::core::EntityKind::Person);
        EXPECT_EQ(e.gang, static_cast<int>(e.source_section) - 6);
        ++per_source[e.source_section - 6];
        if (e.raw_tag == 26) ++tag26;
        if (e.raw_tag == 27) ++tag27;
    }
    for (int g = 0; g < 4; ++g)
        EXPECT_EQ(per_source[static_cast<std::size_t>(g)],
                  kExpect[static_cast<std::size_t>(g)]);
    EXPECT_EQ(tag26, 3u);   // gangs 0-2 carry an accountant; gang 3 none
    EXPECT_EQ(tag27, 3u);   // ... and a lawyer (18_scenario_files §6-9)
    // Designated bosses are the AUTHORED leaders at the authored HQ tiles
    // (probe: g0 (112,92) id 2601 .. g3 (82,67) id 2604) — not the
    // section-15 field lieutenants the old first-tag-31 rule could latch.
    static const int kBoss[4][3] = {
        {112, 92, 2601}, {107, 47, 2602}, {142, 82, 2603}, {82, 67, 2604}};
    const auto& all = w->entities().all();
    for (std::size_t g = 0; g < 4; ++g) {
        const std::uint32_t b1 = w->designated_boss_index1(g);
        EXPECT(b1 > 0 && b1 <= all.size());
        if (b1 == 0 || b1 > all.size()) continue;
        const goc::core::Entity& b = all[b1 - 1];
        EXPECT_EQ(static_cast<int>(b.raw_tag), 31);
        EXPECT_EQ(b.gang, static_cast<int>(g));
        EXPECT_EQ(static_cast<int>(b.fine_col), kBoss[g][0]);
        EXPECT_EQ(static_cast<int>(b.fine_row), kBoss[g][1]);
        EXPECT_EQ(b.id, static_cast<std::uint32_t>(kBoss[g][2]));
        EXPECT(b.alive);
    }
    // The attached specialists wire the gang links the justice/finance
    // passes consume (accountant skim target, verdict defence attorney).
    for (std::size_t g = 0; g < 3; ++g) {
        EXPECT(w->gangs()[g].accountant_index1 != 0u);
        EXPECT(w->gangs()[g].attorney_index1 != 0u);
    }
    EXPECT_EQ(w->gangs()[3].accountant_index1, 0u);
    EXPECT_EQ(w->gangs()[3].attorney_index1, 0u);
}

// --- LoseKilled now latches on scenes whose s15 ships NO tag-31 -------------
// Scene5's section 15 carries no gang leaders (18 §3.3), so before the
// roster spawn the human boss latch stayed 0 and the death of the boss was
// invisible to the evaluator (BUG row).
GOC_TEST(p5_losekilled_latches_on_authored_boss) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene5");
    if (!w) { std::printf("  (skipped: no Scene5)\n"); return; }
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    const std::uint32_t b1 = w->designated_boss_index1(human);
    EXPECT(b1 != 0u);   // the parity bug: this was 0 on Scene5
    if (b1 == 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    EXPECT(b1 <= all.size());
    all[b1 - 1].alive = false;   // the hit on the authored boss
    w->set_ticks_per_week(1);
    w->scheduler().set_speed_level(0);
    w->advance(10.0);
    EXPECT(w->week() >= 1u);
    EXPECT(w->outcome() == goc::core::Outcome::LoseKilled);
}

// --- s15 tag-31 lieutenant conversion (ledger2 row 12) + the latch gate -----
// Stream tag 31 in section 15 is the ScheduledOrg TEAM class (§3.3 "lieutenant
// + squad"), spawned as raw_tag 28 lieutenants since the
// wave-9 conversion — raw 31 previously leaked the recode's designated-boss
// rank label ("Boss") onto 1-3 field units per scene. The conversion was
// GATED on the rebind_boss_latches first-tag-31 fallback not being
// load-bearing for any stock scene: this walk pins, for EVERY stock .dat the
// install ships (SP scenarios, MP scenarios, tutorials), that (a) every gang
// whose sections 6-9 detail authored a boss
// has its designated-boss latch bound to that AUTHORED boss (source 6..9,
// tag 31) — never to an s15 unit; (b) exactly ONE tag-31 person exists per
// such gang (the boss; every s15 team leader converted); (c) NO s15-sourced
// person carries tag 31 anywhere. Scene5 (single s15 tag-31, the ledger's
// named caveat case) rides the walk like every other scene.
GOC_TEST(s15_tag31_conversion_boss_latch_all_stock_scenes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    struct SceneRef { const char* folder; std::string stem; };
    std::vector<SceneRef> refs;
    for (int i = 1; i <= 10; ++i) {
        refs.push_back({"Scenarios", "Scene" + std::to_string(i)});
        refs.push_back({"Multiplayer Scenarios", "Scene" + std::to_string(i)});
    }
    // The old box's install carried a modded Scene2.dat with the pristine body
    // beside it as Scene2_stock.dat; a stock install has no such file (the
    // row then skips) — kept so a re-modded install still walks the original.
    refs.push_back({"Scenarios", "Scene2_stock"});
    for (int i = 1; i <= 4; ++i)
        refs.push_back({"Tutorials", "Tutorial" + std::to_string(i)});
    std::size_t walked = 0;
    for (const SceneRef& r : refs) {
        auto w = load_world_from(r.folder, r.stem);
        if (!w) { std::printf("  (missing: %s/%s)\n", r.folder,
                              r.stem.c_str()); continue; }
        ++walked;
        const auto& all = w->entities().all();
        std::size_t s15_tag31 = 0;
        std::array<std::size_t, 4> tag31_per_gang{};
        for (const auto& e : all) {
            if (e.kind != goc::core::EntityKind::Person) continue;
            if (e.raw_tag != 31) continue;
            if (e.source_section == 15) ++s15_tag31;
            if (e.gang >= 0 && e.gang <= 3)
                ++tag31_per_gang[static_cast<std::size_t>(e.gang)];
        }
        // (c) the conversion holds: no s15-sourced person keeps tag 31.
        EXPECT_EQ(s15_tag31, 0u);
        if (s15_tag31 != 0)
            std::printf("  S15 TAG-31 SURVIVED: %s/%s (%zu)\n", r.folder,
                        r.stem.c_str(), s15_tag31);
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            const std::uint32_t b1 = w->designated_boss_index1(g);
            if (b1 == 0) {
                // A gang without a latch would mean its authored boss did
                // not spawn — the fallback would then be load-bearing and
                // the conversion unsafe for this scene. Every stock dat
                // ships all four gang sections (census 2026-07-19), so a
                // dead latch on any gang fails the gate loudly.
                std::printf("  LATCH DEAD: %s/%s gang %zu\n", r.folder,
                            r.stem.c_str(), g);
                EXPECT(b1 != 0u);
                continue;
            }
            EXPECT(b1 <= all.size());
            if (b1 > all.size()) continue;
            const auto& b = all[b1 - 1];
            // (a) the latch subject is the AUTHORED sections 6-9 boss.
            EXPECT_EQ(static_cast<int>(b.raw_tag), 31);
            EXPECT(b.source_section >= 6 && b.source_section <= 9);
            EXPECT_EQ(b.gang, static_cast<int>(g));
            EXPECT(b.alive);
            // (b) he is the ONLY tag-31 person in his gang.
            EXPECT_EQ(tag31_per_gang[g], 1u);
            if (tag31_per_gang[g] != 1u)
                std::printf("  TAG-31 COUNT %zu: %s/%s gang %zu\n",
                            tag31_per_gang[g], r.folder, r.stem.c_str(), g);
        }
    }
    std::printf("  (walked %zu stock dats)\n", walked);
    // 10 SP + 10 MP + 4 tutorials (+ Scene2_stock if present); missing MP/
    // tutorial installs skip their rows but the SP ten must always walk.
    EXPECT(walked >= 10u);
}

// --- Scene5: the ledger row-12 named caveat, pinned explicitly --------------
// Scene5's single s15 tag-31 (gang 0 at (27,72), id 5620) was the named
// "check first" case: had the authored boss NOT spawned, the first-tag-31
// fallback would have latched exactly this unit and the conversion would
// have killed the LoseKilled latch. Pin that the latch subject is the
// AUTHORED boss and that the s15 unit rides as a tag-28 lieutenant.
GOC_TEST(s15_tag31_scene5_latch_binds_authored_boss) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene5");
    if (!w) { std::printf("  (skipped: no Scene5)\n"); return; }
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    const std::uint32_t b1 = w->designated_boss_index1(human);
    EXPECT(b1 != 0u);
    const auto& all = w->entities().all();
    if (b1 == 0 || b1 > all.size()) return;
    const auto& b = all[b1 - 1];
    EXPECT(b.source_section >= 6 && b.source_section <= 9);
    EXPECT_EQ(static_cast<int>(b.raw_tag), 31);
    // The census-pinned s15 record (id 5620) spawned as a lieutenant.
    bool found = false;
    for (const auto& e : all) {
        if (e.source_section != 15 || e.id != 5620u) continue;
        found = true;
        EXPECT_EQ(static_cast<int>(e.raw_tag), 28);
        EXPECT_EQ(e.gang, 0);
    }
    EXPECT(found);
}

// --- Victory types 1/2/3: the short-game win/lose target branches -----------
// -§3.8/§3.13-§3.15: the evaluator's territory / money /
// power branches against set_victory (the Short-Game/menu override surface).
// Scene1 stock claims pin territory at 6/26/22/25 blocks.
GOC_TEST(p5_victory_type_targets_win_and_lose) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    goc::core::VictoryInfo v = w->victory();

    // Type 2 (assets): human over the target -> WinMoney; a rival over it
    // (human under) -> LoseMoney.
    v.type = 2;
    v.target_assets = 100000;
    w->set_victory(v);
    w->debug_set_gang_cash(human, 150000);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::WinMoney);
    w->debug_set_gang_cash(human, 5000);
    w->debug_set_gang_cash((human + 1) % 4, 150000);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::LoseMoney);
    w->debug_set_gang_cash((human + 1) % 4, 30000);

    // Type 1 (territory): a rival at/over the block target while the human
    // (6 blocks) is under -> LoseTerritory. Human target met -> WinTerritory
    // (when both sides cross in the same week the human WIN stands — the
    // retail 0x666F40 chain checks every win before any loss).
    v.type = 1;
    v.target_assets = 0;
    v.target_blocks = 20;   // rivals hold 26/22/25
    w->set_victory(v);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::LoseTerritory);
    v.target_blocks = 6;    // the human's exact stock claim count
    w->set_victory(v);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::WinTerritory);

    // Type 3 (power at week N): the exact-equality week test; power = money
    // below $20M. Roll one real week first so week_ == 1.
    w->set_ticks_per_week(1);
    w->scheduler().set_speed_level(0);
    v.type = 0;
    w->set_victory(v);      // roll under type 0 so nothing latches
    w->advance(10.0);
    EXPECT(w->week() >= 1u);
    EXPECT(w->outcome() == goc::core::Outcome::None);
    v.type = 3;
    v.target_weeks = static_cast<int>(w->week());
    w->set_victory(v);
    w->debug_set_gang_cash(human, 1000000);   // strictly greatest power
    for (std::size_t g = 0; g < 4; ++g)
        if (g != human) w->debug_set_gang_cash(g, 10000);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::WinPower);
    w->debug_set_gang_cash((human + 1) % 4, 2000000);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::LosePower);
    v.target_weeks = static_cast<int>(w->week()) + 5;   // not the final week
    w->set_victory(v);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::None);

    // Type-0 gating (§3.4): a mayor win outside type 0 does NOT fire the
    // political outcomes — short games chase their targets only.
    v.type = 2;
    v.target_weeks = 0;
    v.target_assets = 100000000;
    w->set_victory(v);
    w->politics().mayor_gang = static_cast<int>(human);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::None);
    v.type = 0;
    w->set_victory(v);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::WinMayor);
}

// --- the money targets read the 0x6DD2A0 wealth rating --------------
// The weekly stats row money (0x43B370 -> 0x666F40) and the go-straight $250k
// gate (0x761B00) read the total-wealth rating, not the treasury: Scene1's
// authored armory + HQ office lift the human above his cash. The bankrupt
// test keeps the raw treasury, and the rating carries a negative treasury
// unclamped (retail v1 = gang+1300).
GOC_TEST(flow4_wealth_rating_feeds_money_targets_and_go_straight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    const std::int64_t extras =
        w->gang_wealth_rating(human) - w->gangs()[human].cash;
    std::printf("  human rating extras over cash: %lld\n",
                static_cast<long long>(extras));
    EXPECT(extras > 0);   // authored armory + the HQ office

    goc::core::VictoryInfo v = w->victory();
    v.type = 2;
    v.target_assets = 100000;
    w->set_victory(v);
    w->debug_set_gang_cash(human, 100000 - extras);   // cash short, assets met
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::WinMoney);
    w->debug_set_gang_cash(human, 100000 - extras - 1);
    EXPECT(w->evaluate_weekly_outcome() == goc::core::Outcome::None);

    // Go-straight asset gate: the rating, not the treasury.
    w->debug_set_gang_cash(human, 250000 - extras - 1);
    const char* b0 = w->go_straight_blocker(human);
    EXPECT(b0 != nullptr && std::string(b0) == "Needs $250,000 assets.");
    w->debug_set_gang_cash(human, 250000 - extras);
    const char* b1 = w->go_straight_blocker(human);
    EXPECT(b1 == nullptr || std::string(b1) != "Needs $250,000 assets.");

    // Raw treasury: no clamp at zero.
    w->debug_set_gang_cash(human, -5000);
    EXPECT_EQ(static_cast<long long>(w->gang_wealth_rating(human)),
              static_cast<long long>(-5000 + extras));
}

// --- the type-3 deadline — a top tie is NO outcome; the >$20M
// power product is retail's 32-bit multiply (0x666F40 @0x66711F) ----------
GOC_TEST(flow10_type3_tie_no_outcome_and_int32_power) {
    using goc::core::Outcome;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    w->set_ticks_per_week(1);
    w->scheduler().set_speed_level(0);
    goc::core::VictoryInfo v = w->victory();
    v.type = 0;
    w->set_victory(v);
    w->advance(10.0);   // week >= 1, nothing latched under type 0
    EXPECT(w->outcome() == Outcome::None);
    v.type = 3;
    v.target_weeks = static_cast<int>(w->week());
    w->set_victory(v);
    // Every gang at the same modest treasury, then the human tops up to the
    // strongest rival's rating EXACTLY: a tie at the top.
    for (std::size_t g = 0; g < 4; ++g) w->debug_set_gang_cash(g, 50000);
    std::int64_t best = 0;
    for (std::size_t g = 0; g < 4; ++g)
        if (g != human) best = std::max(best, w->gang_wealth_rating(g));
    const std::int64_t h_extra =
        w->gang_wealth_rating(human) - w->gangs()[human].cash;
    w->debug_set_gang_cash(human, best - h_extra);
    EXPECT_EQ(static_cast<long long>(w->gang_wealth_rating(human)),
              static_cast<long long>(best));
    EXPECT(w->evaluate_weekly_outcome() == Outcome::None);   // was LosePower
    w->debug_set_gang_cash(human, best - h_extra + 1);
    EXPECT(w->evaluate_weekly_outcome() == Outcome::WinPower);
    w->debug_set_gang_cash(human, best - h_extra - 1);
    EXPECT(w->evaluate_weekly_outcome() == Outcome::LosePower);

    // The 32-bit product: a $40M rival whose 20M*territory*manpower wraps
    // NEGATIVE ranks below a $1M human (a 64-bit product would outrank him).
    const std::size_t r = (human + 1) % 4;
    const auto t = static_cast<std::uint32_t>(
        w->grid()->claimed_blocks(static_cast<int>(r)));
    int m = 0;
    for (int k = 1; k <= 40 && m == 0; ++k)
        if (static_cast<std::int32_t>(20000000u * t *
                                      static_cast<std::uint32_t>(k)) < 0)
            m = k;
    EXPECT(t > 0 && m > 0);
    if (t == 0 || m == 0) return;
    // Keep exactly m live non-specialist members in gang r.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t acct = w->gangs()[r].accountant_index1;
    const std::uint32_t lawyer = w->gangs()[r].attorney_index1;
    int kept = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive ||
            e.gang != static_cast<int>(r))
            continue;
        if (i + 1 == acct || i + 1 == lawyer) continue;
        if (kept < m) ++kept;
        else e.alive = false;
    }
    EXPECT_EQ(kept, m);
    w->debug_set_gang_cash(r, 40000000);
    w->debug_set_gang_cash(human, 1000000);
    std::printf("  rival t=%u m=%d -> int32 power %d\n", t, m,
                static_cast<std::int32_t>(20000000u * t *
                                          static_cast<std::uint32_t>(m)));
    EXPECT(w->evaluate_weekly_outcome() == Outcome::WinPower);
}

// --- the HoF fields +1236/+1240/+1244 are weekly HIGH-WATER marks --
// (0x6CFB30 L1298-1320): seeded from the authored s6-9 record (Scene1 g0
// {0, 6, 26, 66019, 1117}), raised at each rollover's finance-core tail to
// max(blocks, members, the wealth rating), never lowered; GOCS v28 (b)
// carries them.
GOC_TEST(flow9_hof_fields_are_weekly_high_water_marks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    EXPECT_EQ(w->hof_base_blocks(human), 6);       // authored seeds
    EXPECT_EQ(w->hof_base_members(human), 26);
    EXPECT_EQ(w->hof_base_wealth(human), 66019);
    w->set_ticks_per_week(100);
    w->scheduler().set_speed_level(0);
    // Claim 30 extra blocks + a fat treasury, roll a week: the marks rise.
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    std::vector<std::pair<std::uint32_t, std::uint32_t>> added;
    for (std::uint32_t br = 0; br < grid.height() && added.size() < 30; ++br)
        for (std::uint32_t bc = 0; bc < grid.width() && added.size() < 30; ++bc) {
            auto* cl = const_cast<std::array<std::uint8_t, 4>*>(
                grid.block_claims(bc, br));
            if (!cl || (*cl)[0] || (*cl)[1] || (*cl)[2] || (*cl)[3]) continue;
            (*cl)[human] = 1;
            added.push_back({bc, br});
        }
    w->debug_set_gang_cash(human, 900000);
    const std::uint32_t wk = w->week();
    for (int guard = 0; w->week() == wk && guard < 100000; ++guard)
        w->advance(0.002);
    const int blocks_after = w->grid()->claimed_blocks(static_cast<int>(human));
    std::printf("  hw blocks %d (live %d) members %d wealth %d\n",
                w->hof_base_blocks(human), blocks_after,
                w->hof_base_members(human), w->hof_base_wealth(human));
    EXPECT(w->hof_base_blocks(human) >= 36);
    EXPECT(w->hof_base_wealth(human) >= 800000);
    // Drop the claims again: the high-water mark does not fall.
    for (const auto& [bc, br] : added) {
        auto* cl = const_cast<std::array<std::uint8_t, 4>*>(
            grid.block_claims(bc, br));
        (*cl)[human] = 0;
    }
    const std::int32_t hw_blocks = w->hof_base_blocks(human);
    const std::uint32_t wk2 = w->week();
    for (int guard = 0; w->week() == wk2 && guard < 100000; ++guard)
        w->advance(0.002);
    EXPECT_EQ(w->hof_base_blocks(human), hw_blocks);
    // GOCS v28 (b): the marks round-trip over a fresh scene's seeds.
    const std::string path = goctest::temp_fixture("goc_flow9_hof");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->hof_base_blocks(human), hw_blocks);
    EXPECT_EQ(w2->hof_base_wealth(human), w->hof_base_wealth(human));
    std::filesystem::remove(path);
}

// --- the paper's +1260 milestone generators (0x596640 L285-289) ---
// MOBSTER TAKES CONTROL -> the wealth ladder -> the weekly take -> the army,
// each only while the lead slot is empty, each latching the newly crossed
// tiers into gang+1260 once per gang and printing the gang with the highest;
// the printed name is the command's `FIRST `NICK' LAST`, upper-cased, and
// the money string is 0x6A3C50's "$%i" with commas. GOCS v28 (c) carries
// the latches and the lead.
GOC_TEST(flow13_paper_milestone_ladders_and_latches) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    goc::core::VictoryInfo v;
    v.type = 0;
    w->set_victory(v);
    w->set_ticks_per_week(100);
    w->scheduler().set_speed_level(0);
    EXPECT_EQ(w->news_latch(human), 0u);   // stock s6-9 +1260 = 0
    // MOBSTER's influence bits pre-crossed everywhere: isolate the ladders.
    for (std::size_t g = 0; g < 4; ++g) w->debug_set_news_latch(g, 0xF);
    const auto& d = w->scenario_extras().gang_detail.gangs[human];
    std::string who = d.boss_first + " `" + d.boss_nick + "' " + d.boss_last;
    for (char& c : who)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    const auto roll = [&]() {
        const std::uint32_t wk = w->week();
        for (int guard = 0; w->week() == wk && guard < 100000; ++guard)
            w->advance(0.002);
    };
    w->debug_set_gang_cash(human, 300000);   // crosses $100k and $250k
    roll();
    const auto& l1 = w->news_lead();
    std::printf("  lead: '%s' / '%s'\n", l1.headline.c_str(),
                l1.subline.c_str());
    EXPECT(l1.headline == "THE GOOD LIFE!");
    EXPECT(l1.subline ==
           "FBI CLAIM THAT \"" + who + " HAS $250,000 STASHED AWAY\"!");
    EXPECT_EQ(l1.subject_index1, w->designated_boss_index1(human));
    EXPECT_EQ(w->news_latch(human) & 0x7F0u, 0x30u);   // 100k + 250k latched
    roll();   // nothing NEW on the wealth ladder: no second good-life story
    EXPECT(w->news_lead().headline != "THE GOOD LIFE!");
    w->debug_set_gang_cash(human, 1100000);   // 500k + 1M newly crossed
    roll();
    EXPECT(w->news_lead().headline == "MAKING A MILLION!");
    EXPECT(w->news_lead().subline ==
           "FBI CERTAIN THAT \"" + who + " HAS MADE $1,000,000 FROM CRIME\"!");
    w->debug_set_gang_cash(human, 6000000);   // 2.5M + 5M newly crossed
    roll();
    EXPECT(w->news_lead().headline == "ANOTHER MILLION!");
    EXPECT(w->news_lead().subline ==
           "FBI BELIEVE THAT \"" + who + " HAS MADE MORE THAN $5,000,000\"");
    // GOCS v28 (c): latches + lead survive a fresh-scene load.
    const std::string path = goctest::temp_fixture("goc_flow13_news");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->news_latch(human), w->news_latch(human));
    EXPECT(w2->news_lead().headline == w->news_lead().headline);
    EXPECT(w2->news_lead().subline == w->news_lead().subline);
    std::filesystem::remove(path);
}

// --- the paper's event-book generators (0x596640 L235-283) ------
// Shared rig: a Scene1 world on a 100-tick week with every +1260 milestone
// bit pre-latched (no ladder story can fire), so the lead slot is the event
// book's alone.
namespace {
struct Flow13bRig {
    std::optional<goc::core::World> w;
    std::size_t human = 0;
    void roll() {
        const std::uint32_t wk = w->week();
        for (int guard = 0; w->week() == wk && guard < 100000; ++guard)
            w->advance(0.002);
    }
    std::string command(std::size_t g) const {
        const auto& d = w->scenario_extras().gang_detail.gangs[g];
        std::string s = d.boss_first + " `" + d.boss_nick + "' " + d.boss_last;
        for (char& c : s)
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
        return s;
    }
};
std::optional<Flow13bRig> flow13b_rig() {
    Flow13bRig r;
    r.w = load_world("Scene1");
    if (!r.w) return std::nullopt;
    for (std::size_t g = 0; g < r.w->gangs().size(); ++g)
        if (r.w->gangs()[g].human) { r.human = g; break; }
    goc::core::VictoryInfo v;
    v.type = 0;
    r.w->set_victory(v);
    r.w->set_ticks_per_week(100);
    r.w->scheduler().set_speed_level(0);
    for (std::size_t g = 0; g < 4; ++g)
        r.w->debug_set_news_latch(g, 0xFFFFFFFFu);
    return r;
}
}  // namespace

// BROKE! 0x59D0B0: an AI command whose treasury is negative at the
// succession pass books cat 20 (0x6D1410 @L288) and leads the paper with
// "<COMMAND> DECLARED BANKRUPT!" over his photo.
GOC_TEST(flow13b_broke_leads_the_paper) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = flow13b_rig();
    EXPECT(r.has_value());
    if (!r) return;
    std::size_t ai = 4;
    for (std::size_t g = 0; g < r->w->gangs().size() && g < 4; ++g)
        if (!r->w->gangs()[g].human && r->w->gangs()[g].active &&
            r->w->designated_boss_index1(g) != 0) { ai = g; break; }
    EXPECT(ai < 4);
    if (ai >= 4) return;
    const std::uint32_t boss = r->w->designated_boss_index1(ai);
    const std::string who = r->command(ai);
    r->w->debug_set_gang_cash(ai, -5000000);
    r->roll();
    const auto& l = r->w->news_lead();
    std::printf("  lead: '%s' / '%s'\n", l.headline.c_str(), l.subline.c_str());
    EXPECT(l.headline == "BROKE!");
    EXPECT(l.subline == who + " DECLARED BANKRUPT!");
    EXPECT_EQ(l.subject_index1, boss);
    EXPECT(r->w->news_late_lead().empty());   // the slot was taken
}

// LOCAL WARLORD DEAD! 0x59A510: a gang command's death (cat-6 record byte0
// bit 7) leads with "<COMMAND> KILLED ON <ROW STREET>" off a building, else
// the record's cause ("DIES IN EXPLOSION / FIRE / GUNFIGHT ON"); the street
// is city[1338 + row/5] upper-cased. A plain death books no story.
GOC_TEST(flow13b_command_death_leads_local_warlord_dead) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = flow13b_rig();
    EXPECT(r.has_value());
    if (!r) return;
    const std::uint32_t boss = r->w->designated_boss_index1(r->human);
    EXPECT(boss != 0);
    if (boss == 0) return;
    const std::string who = r->command(r->human);
    // A non-command death first: booked, but no story.
    std::uint32_t civ = 0;
    const auto& all = r->w->entities().all();
    for (std::size_t i = 0; i < all.size() && civ == 0; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            i + 1 != boss && all[i].gang < 0)
            civ = static_cast<std::uint32_t>(i) + 1;
    EXPECT(civ != 0);
    r->w->debug_kill_person(civ, 2);
    r->w->debug_kill_person(boss, 1);   // the fire cause
    r->w->debug_kill_person(boss, 0);   // a second booking is skipped
    EXPECT_EQ(r->w->telemetry().wk_death_book.size(), std::size_t{2});
    const auto& e = all[boss - 1];
    const auto& sh = r->w->grid()->street_names_horizontal();
    std::string street = e.fine_row / 5u < sh.size() ? sh[e.fine_row / 5u] : "";
    for (char& c : street)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    const auto* cell = r->w->grid()->at(e.fine_col, e.fine_row);
    const int t = cell ? static_cast<std::int8_t>(cell->type) : 0;
    const std::string want = (t >= 1 && t < 11)
                                 ? who + " DIES IN FIRE ON " + street
                                 : who + " KILLED ON " + street;
    r->roll();
    const auto& l = r->w->news_lead();
    std::printf("  lead: '%s' / '%s' (cell type %d)\n", l.headline.c_str(),
                l.subline.c_str(), t);
    EXPECT(l.headline == "LOCAL WARLORD DEAD!");
    EXPECT(l.subline == want);
    EXPECT_EQ(l.subject_index1, boss);
    EXPECT(r->w->telemetry().wk_death_book.empty());   // the weekly reset
}

// VICTIMS OF HATE! 0x59D310 (@0x596FB0): >= 8 cat-6 records behind an
// empty slot -> the late lead with the first eight records' portraits; one
// fewer -> the era fallback 0x59D4A0 instead.
GOC_TEST(flow13b_victims_of_hate_and_era_fallback) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = flow13b_rig();
    EXPECT(r.has_value());
    if (!r) return;
    std::vector<std::uint32_t> civs;
    const auto& all = r->w->entities().all();
    for (std::size_t i = 0; i < all.size() && civs.size() < 15; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang < 0)
            civs.push_back(static_cast<std::uint32_t>(i) + 1);
    EXPECT(civs.size() >= 15);
    if (civs.size() < 15) return;
    for (std::size_t k = 0; k < 7; ++k) r->w->debug_kill_person(civs[k], 2);
    r->roll();
    EXPECT(r->w->news_lead().empty());
    // The era fallback's pick is the rollover's rand() & 7 draw.
    const goc::core::World::NewsLead era = r->w->news_late_lead();
    {
        bool known = false;
        for (std::uint32_t k = 0; k < 8; ++k)
            known = known ||
                    (goc::core::World::news_era_story(r->w->week(), k).headline ==
                         era.headline &&
                     goc::core::World::news_era_story(r->w->week(), k).subline ==
                         era.subline);
        EXPECT(known);
    }
    EXPECT(era.photos.empty());
    // Eight in the next week (a v36 mid-week save carries the book).
    for (std::size_t k = 7; k < 15; ++k) r->w->debug_kill_person(civs[k], 0);
    const std::string path = goctest::temp_fixture("goc_flow13b_book");
    EXPECT(goc::core::save_world_state(*r->w, "Scene1", path));
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT_EQ(w2->telemetry().wk_death_book.size(), std::size_t{8});
    for (std::size_t k = 0; k < 8 && k < w2->telemetry().wk_death_book.size(); ++k) {
        EXPECT_EQ(w2->telemetry().wk_death_book[k].index1, civs[7 + k]);
        EXPECT_EQ(static_cast<int>(w2->telemetry().wk_death_book[k].cause), 0);
    }
    EXPECT(w2->news_late_lead().headline == era.headline);
    r->roll();
    const auto& l = r->w->news_late_lead();
    EXPECT(r->w->news_lead().empty());
    EXPECT(l.headline == "VICTIMS OF HATE!");
    EXPECT(l.subline == "THE LATEST DEATH TOLL IN THE GANG WARS");
    EXPECT_EQ(l.photos.size(), std::size_t{8});
    for (std::size_t k = 0; k < 8 && k < l.photos.size(); ++k)
        EXPECT_EQ(l.photos[k], civs[7 + k]);
    // The late lead (v36 (b)) round-trips.
    EXPECT(goc::core::save_world_state(*r->w, "Scene1", path));
    auto w3 = load_world("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    EXPECT(w3->news_late_lead().headline == "VICTIMS OF HATE!");
    EXPECT(w3->news_late_lead().photos == l.photos);
    std::filesystem::remove(path);
    // 0x59D4A0's week-0 arm (the opening paper) and the eight era stories.
    const auto w0 = goc::core::World::news_era_lead(0);
    EXPECT(w0.headline == "GANG WARFARE COMES TO TOWN!");
    EXPECT(w0.subline == "CITY IN CORRUPTION SCANDAL AS PROHIBITION TAKES HOLD");
    int seen = 0;
    std::vector<std::string> heads;
    for (std::uint32_t wk = 1; wk < 200; ++wk) {
        const auto e = goc::core::World::news_era_lead(wk);
        EXPECT(!e.headline.empty() && !e.subline.empty());
        if (std::find(heads.begin(), heads.end(), e.headline) == heads.end()) {
            heads.push_back(e.headline);
            ++seen;
        }
    }
    EXPECT_EQ(seen, 8);
}

// --- the personnel / panel / session rules as World methods -------
// (moved verbatim from game/SimCommands; SimCommands only calls them).
GOC_TEST(fnd4c_world_team_surgery_and_session_rules) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    using W = goc::core::World;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    const auto& all = w->entities().all();
    std::size_t hood = SIZE_MAX, leader = SIZE_MAX, rival = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang == static_cast<int>(human)) {
            if (e.raw_tag == 29 && hood == SIZE_MAX) hood = i;
            // W5 (main's approval): a page tab (0x5FF5E0 @0x5FF644-@0x5FF66F).
            if (goc::core::is_command_tab(*w, static_cast<int>(human), i) && leader == SIZE_MAX &&
                w->team_size(i) < 9)
                leader = i;
        } else if (e.gang >= 0 && rival == SIZE_MAX) {
            rival = i;
        }
    }
    EXPECT(hood != SIZE_MAX && leader != SIZE_MAX && rival != SIZE_MAX);
    if (hood == SIZE_MAX || leader == SIZE_MAX || rival == SIZE_MAX) return;
    EXPECT(w->human_member_live(hood));
    EXPECT(!w->human_member_live(rival));   // not ours
    EXPECT(!w->human_member_live(all.size()));
    // assign: self-crews / non-leaders / rivals refused; a crew joins.
    EXPECT_EQ(w->assign_to_team(hood, hood), W::kTeamRefused);
    EXPECT_EQ(w->assign_to_team(rival, leader), W::kTeamRefused);
    const int before = w->team_size(leader);
    EXPECT_EQ(w->assign_to_team(hood, leader), 0);
    EXPECT_EQ(all[hood].crew_leader_index1,
              static_cast<std::uint32_t>(leader) + 1);
    EXPECT_EQ(w->team_size(leader), before + 1);
    // demote the crew member back to the pool.
    EXPECT(w->demote_team_member(hood));
    EXPECT_EQ(all[hood].crew_leader_index1, 0u);
    EXPECT(!w->demote_team_member(rival));
    // promote: 29 -> 28 at the wage; a second promote refuses (not a 29).
    // (main's approval): 0x67DC90 L37-L48 stores wage := 0x460870(31) and demand :=
    // wage, not the figure the confirm passes.
    const int q31 = goc::core::wage_quote_for_class(all[hood], 31);
    EXPECT(w->promote_member(hood, 175));
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 28);
    EXPECT_EQ(static_cast<int>(all[hood].wage), q31);          // 0x460870(31)
    EXPECT_EQ(static_cast<int>(all[hood].wage_demand), q31);   // 0x67DC90: demand := wage
    EXPECT(!w->promote_member(hood, 175));
    // demote the new lieutenant: his crew disperses, -$50 premium.
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && other == SIZE_MAX; ++i)
        if (i != hood && all[i].kind == goc::core::EntityKind::Person &&
            all[i].alive && all[i].gang == static_cast<int>(human) &&
            all[i].raw_tag == 29)
            other = i;
    if (other != SIZE_MAX) {
        EXPECT_EQ(w->assign_to_team(other, hood), 0);
        EXPECT_EQ(w->team_size(hood), 1);
    }
    // (main's approval): 0x67D3D0 L80-L84 -> 0x6F8C60 -> 0x4614C0 L30-L40 copies the
    // wage +0x7E and the demand +0x9A; only +0xBC / +0xC0 are cleared. No -50.
    EXPECT_EQ(w->demote_lieutenant(hood), q31);
    EXPECT_EQ(static_cast<int>(all[hood].raw_tag), 29);
    EXPECT_EQ(w->team_size(hood), 0);
    EXPECT_EQ(w->demote_lieutenant(hood), -1);   // no longer a 28
    // card kill: dies, his crew disperses; out of range refused.
    if (other != SIZE_MAX) EXPECT_EQ(w->assign_to_team(other, leader), 0);
    EXPECT(w->card_kill(leader));
    EXPECT(!all[leader].alive);
    if (other != SIZE_MAX) EXPECT_EQ(all[other].crew_leader_index1, 0u);
    EXPECT(!w->card_kill(all.size()));
    // (main's approval): Commence / Cease Trading (0x686300) on the first type-3/9
    // master.
    bool toggled = false;
    const auto* grid = w->grid();
    for (std::uint32_t fr = 0; grid && fr < grid->height() * 5 && !toggled; ++fr)
        for (std::uint32_t fc = 0; fc < grid->width() * 5 && !toggled; ++fc) {
            const auto* c = grid->at(fc, fr);
            if (!c || (c->type != 3 && c->type != 9) || c->master_col != 0xFFFF ||
                c->master_row != 0xFFFF)
                continue;
            EXPECT(w->set_trading(fc, fr, false));   // flags & ~0x100 | 0x40
            EXPECT_EQ(grid->at(fc, fr)->order_flags & 0x140, 0x40);
            EXPECT(w->set_trading(fc, fr, true));
            EXPECT((grid->at(fc, fr)->order_flags & 0x100) != 0);
            toggled = true;
        }
    EXPECT(toggled);
    EXPECT(!w->set_trading(0xFFFFu, 0xFFFFu, true));
    // the session knobs.
    w->set_human_gang_colour(3);
    EXPECT_EQ(w->gangs()[human].colour_index, 3);
    const bool m1 = w->telegram_feed().gen_mute()[1];
    EXPECT(w->toggle_gen_mute(1));
    EXPECT(w->telegram_feed().gen_mute()[1] == !m1);
    EXPECT(w->toggle_gen_mute(1));
    EXPECT(w->telegram_feed().gen_mute()[1] == m1);
    EXPECT(!w->toggle_gen_mute(6));
}

// --- Menu Opponents -> AI difficulty plumbing --------------
GOC_TEST(p5_opponents_setting_applies_to_world) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Stock blob ships 0 (Passive); the menu default in the original is
    // Normal — the app mirrors set_economy_strength with set_opponents_ai.
    EXPECT_EQ(w->opponents_ai(), 0);
    EXPECT_EQ(w->victory().opponents_ai, 0);
    w->set_opponents_ai(2);
    EXPECT_EQ(w->opponents_ai(), 2);
    EXPECT_EQ(w->victory().opponents_ai, 2);   // the blob byte the AI reads
    w->set_opponents_ai(3);                    // Random stays 3 (per-consumer roll)
    EXPECT_EQ(w->opponents_ai(), 3);
    w->set_opponents_ai(99);                   // clamped into the 0..3 domain
    EXPECT_EQ(w->opponents_ai(), 3);
    w->set_opponents_ai(-5);
    EXPECT_EQ(w->opponents_ai(), 0);
}

GOC_TEST(p5_outcome_bankruptcy_and_elimination) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Bankruptcy fires only after week 0 (the original evaluates post-rollover).
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    // Deep in the red so the weekly business credit cannot rescue the gang.
    w->debug_set_gang_cash(human, -10000000);
    // Simulate one weekly rollover cheaply: tick the world one week.
    w->set_ticks_per_week(1);
    w->scheduler().set_speed_level(0);
    w->advance(10.0);  // >= 1 tick -> >= 1 week
    EXPECT(w->week() >= 1u);
    EXPECT(w->outcome() == goc::core::Outcome::LoseBankrupt);
}
