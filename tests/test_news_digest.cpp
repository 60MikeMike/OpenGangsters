// pins: the newspaper's rollover story facts as a sim-side
// digest (core/sim/news_digest). The retired inline derivation (app.cpp's
// reset_session_ui rebase + the rollover block's world-snapshot diff) is
// kept here VERBATIM as an oracle, and both run over one scripted Scene1
// timeline — deaths and the casualty-photo ids (with the 8-face cap), the
// gang-mayor change, the race / campaign / result deltas — field by
// field after every rollover. The digest reads the World only (const).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/news_digest.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::NewsDigest;
using goc::core::NewsDigestFeed;
using goc::core::World;

namespace {

bool load_scene1(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// The retired app-side derivation, verbatim (clip.news_* fields).
struct OldClip {
    int news_deaths = 0;
    int news_prev_dead = -1;
    std::vector<std::uint32_t> news_dead_faces;
    std::vector<std::uint32_t> news_prev_dead_ids;
    bool news_mayor_new = false;
    int news_prev_mayor = -1;
    int news_race_begun = 0;
    std::uint8_t news_camp_in = 0;
    std::uint8_t news_camp_out = 0;
    int news_election_result = 0;
    std::uint32_t news_result_person = 0;
    bool news_prev_race = false;
    std::uint8_t news_prev_camp = 0;
    std::uint32_t news_prev_person = 0;

    void rebase(const World& world) {   // reset_session_ui's news block
        news_deaths = 0;
        news_prev_dead = NewsDigestFeed::dead_baseline(world);
        news_dead_faces.clear();
        news_prev_dead_ids = NewsDigestFeed::dead_ids(world);
        news_mayor_new = false;
        news_prev_mayor = -1;
        news_race_begun = 0;
        news_camp_in = news_camp_out = 0;
        news_election_result = 0;
        news_result_person = 0;
        news_prev_race = world.politics().race_active;
        news_prev_camp = 0;
        news_prev_person = world.politics().mayor_person_index1;
    }
    void rollover(const World& world) {   // the rollover block
        int dead_now = 0;
        std::vector<std::uint32_t> dead_ids;
        for (const goc::core::Entity& e : world.entities().all())
            if (e.kind == goc::core::EntityKind::Person && !e.alive) {
                ++dead_now;
                dead_ids.push_back(e.id);
            }
        news_deaths = news_prev_dead >= 0 ? dead_now - news_prev_dead : 0;
        news_dead_faces.clear();
        if (news_prev_dead >= 0)
            for (const std::uint32_t id : dead_ids) {
                if (news_dead_faces.size() >= 8) break;
                bool old_corpse = false;
                for (const std::uint32_t p : news_prev_dead_ids)
                    if (p == id) { old_corpse = true; break; }
                if (!old_corpse) news_dead_faces.push_back(id);
            }
        news_prev_dead = dead_now;
        news_prev_dead_ids = std::move(dead_ids);
        const int mayor_now = world.politics().mayor_gang;
        news_mayor_new = mayor_now >= 0 && mayor_now != news_prev_mayor;
        {
            const auto& pol = world.politics();
            std::uint8_t camp_now = 0;
            for (std::size_t g = 0; g < 4; ++g)
                if (pol.campaigning[g])
                    camp_now |= static_cast<std::uint8_t>(1u << g);
            news_race_begun = (!news_prev_race && pol.race_active)
                                  ? (pol.race_by_death ? 2 : 1)
                                  : 0;
            news_camp_in =
                static_cast<std::uint8_t>(camp_now & ~news_prev_camp);
            const bool race_ended = news_prev_race && !pol.race_active;
            news_camp_out = race_ended ? 0
                                       : static_cast<std::uint8_t>(
                                             news_prev_camp & ~camp_now);
            news_election_result = 0;
            news_result_person = 0;
            if (race_ended) {
                if (news_mayor_new)
                    news_election_result = 1;
                else if (mayor_now >= 0)
                    news_election_result = 2;
                else {
                    news_election_result =
                        pol.mayor_person_index1 != 0 &&
                                pol.mayor_person_index1 == news_prev_person
                            ? 2
                            : 3;
                    news_result_person = pol.mayor_person_index1;
                }
            }
            news_prev_race = pol.race_active;
            news_prev_camp = camp_now;
            news_prev_person = pol.mayor_person_index1;
        }
        news_prev_mayor = mayor_now;
    }
};

bool same(const OldClip& o, const NewsDigest& d) {
    return o.news_deaths == d.deaths && o.news_dead_faces == d.dead_faces &&
           o.news_mayor_new == d.mayor_new &&
           o.news_race_begun == d.race_begun &&
           o.news_camp_in == d.camp_in && o.news_camp_out == d.camp_out &&
           o.news_election_result == d.election_result &&
           o.news_result_person == d.result_person &&
           o.news_prev_person == d.mayor_person;
}

// Kill n live gang persons through the counted contract every real death
// site follows (alive=false + action 13 + SimTelemetry::count_kill).
int kill(World& w, int n) {
    auto& all =
        const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    int k = 0;
    for (auto& e : all) {
        if (k >= n) break;
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.gang < 0)
            continue;
        e.alive = false;
        e.action = 13;
        w.telemetry_mutable().count_kill();
        ++k;
    }
    return k;
}

}  // namespace

// A feed nobody rebased (the dumps' state): the first rollover reports no
// deaths and no faces — the old -1 sentinel; the digest starts empty.
GOC_TEST(news_digest_unrebased_feed_reports_nothing) {
    World w;
    if (!load_scene1(w)) { std::printf("  (no install - skip)\n"); return; }
    NewsDigestFeed feed;
    OldClip old;
    EXPECT(same(old, feed.digest()));
    kill(w, 2);
    feed.rollover(w);
    old.rollover(w);
    EXPECT(same(old, feed.digest()));
    EXPECT(feed.digest().deaths == 0 && feed.digest().dead_faces.empty());
}

// The scripted timeline, digest vs the retired derivation after every
// rollover.
GOC_TEST(news_digest_matches_the_retired_rollover_diff) {
    World w;
    if (!load_scene1(w)) { std::printf("  (no install - skip)\n"); return; }
    NewsDigestFeed feed;
    OldClip old;
    feed.rebase(w);
    old.rebase(w);
    EXPECT(same(old, feed.digest()));
    const auto step = [&]() {
        feed.rollover(w);
        old.rollover(w);
        EXPECT(same(old, feed.digest()));
    };
    // 1: two deaths -> the toll + their faces.
    EXPECT_EQ(kill(w, 2), 2);
    step();
    EXPECT_EQ(feed.digest().deaths, 2);
    EXPECT_EQ(feed.digest().dead_faces.size(), std::size_t{2});
    // 2: a quiet week.
    step();
    EXPECT(feed.digest().deaths == 0 && feed.digest().dead_faces.empty());
    // 3: ten deaths -> the toll, the faces capped at 8.
    EXPECT_EQ(kill(w, 10), 10);
    step();
    EXPECT(feed.digest().deaths == 10 && feed.digest().dead_faces.size() == 8);
    // 4: the mayor dies -> race by death; gang 1 enters.
    auto& pol = w.politics();
    pol.race_active = true;
    pol.race_by_death = true;
    pol.campaigning[1] = true;
    step();
    EXPECT(feed.digest().race_begun == 2 && feed.digest().camp_in == 0x2);
    // 5: gang 1 bows out, gang 2 enters.
    pol.campaigning[1] = false;
    pol.campaigning[2] = true;
    step();
    EXPECT(feed.digest().camp_out == 0x2 && feed.digest().camp_in == 0x4);
    // 6: election day -> gang 2 takes office (result 1, a new gang mayor);
    // the day clears every flag and suppresses "bows out".
    pol.race_active = false;
    pol.campaigning[2] = false;
    pol.mayor_gang = 2;
    step();
    EXPECT(feed.digest().election_result == 1 && feed.digest().mayor_new);
    EXPECT_EQ(feed.digest().camp_out, 0);
    // 7-8: a term-end race the incumbent gang holds (result 2).
    pol.race_active = true;
    pol.race_by_death = false;
    step();
    EXPECT_EQ(feed.digest().race_begun, 1);
    pol.race_active = false;
    step();
    EXPECT(feed.digest().election_result == 2 && !feed.digest().mayor_new);
    // 9-10: no gang in office; an official is seated and holds (result 2),
    // then 11-12: another official takes office (result 3 + his index1).
    pol.mayor_gang = -1;
    pol.mayor_person_index1 = 7;
    step();
    pol.race_active = true;
    step();
    pol.race_active = false;
    step();
    EXPECT(feed.digest().election_result == 2 &&
           feed.digest().mayor_person == 7);
    pol.race_active = true;
    step();
    pol.race_active = false;
    pol.mayor_person_index1 = 9;
    step();
    EXPECT(feed.digest().election_result == 3 &&
           feed.digest().result_person == 9);
    // A rebase on the live timeline matches the retired session reset.
    feed.rebase(w);
    old.rebase(w);
    EXPECT(same(old, feed.digest()));
    EXPECT_EQ(NewsDigestFeed::dead_baseline(w),
              NewsDigestFeed::dead_count(w) - w.telemetry().wk_kills);
}
