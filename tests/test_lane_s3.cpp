// (2026-11-06): the idle human's bankruptcy and the rivals' sites.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

bool env_on(const char* name) {
#ifdef _MSC_VER
    size_t len = 0;
    char buf[8];
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    return w;
}

}  // namespace

// Prints the idle curve per week: GOC_S3_PROBE=1 (not a pin).
GOC_TEST(s3_probe_idle_curve) {
    if (!install_present() || !env_on("GOC_S3_PROBE")) return;
    auto w = scene1();
    if (!w) return;
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    w->set_opponents_ai(env_on("GOC_S3_OPP1") ? 1 : 0);
    int guard = 0;
    std::uint32_t last = w->week();
    while (w->outcome() == goc::core::Outcome::None && w->week() < (env_on("GOC_S3_SHORT") ? 6u : 40u) && ++guard < 800000) {
        w->advance(0.25);
        if (w->week() == last) continue;
        last = w->week();
        const auto& led = w->last_week().gang_ledgers;
        const goc::core::Cell* c = w->grid()->at(112, 91);
        std::printf("wk %u cash %lld | legal %lld illegal %lld wages %lld | LV %u income? prof %d | blocks %d/%d/%d/%d cash %lld/%lld/%lld stance %d %d %d\n",
                    last, static_cast<long long>(w->gangs()[0].cash),
                    led.empty() ? 0LL : static_cast<long long>(led[0].legal_income),
                    led.empty() ? 0LL : static_cast<long long>(led[0].illegal_income),
                    led.empty() ? 0LL : static_cast<long long>(led[0].wages_paid),
                    c ? static_cast<unsigned>(c->land_value) : 0u, c ? static_cast<int>(c->biz_profit) : 0,
                    w->grid()->claimed_blocks(0), w->grid()->claimed_blocks(1),
                    w->grid()->claimed_blocks(2), w->grid()->claimed_blocks(3),
                    static_cast<long long>(w->gangs()[1].cash),
                    static_cast<long long>(w->gangs()[2].cash),
                    static_cast<long long>(w->gangs()[3].cash),
                    w->gangs()[1].stance[0], w->gangs()[2].stance[0], w->gangs()[3].stance[0]);
        for (std::size_t r = 1; r < 4; ++r) {
            const auto& in = w->intel(r, 0);
            std::printf("   g%zu host0 %d legal %zu ill %zu prot %zu known %d;", r,
                        static_cast<int>(w->gangs()[r].hostility[0]), in.legal.size(),
                        in.illegal.size(), in.protection.size(),
                        c && c->known_to(static_cast<int>(r)) ? 1 : 0);
        }
        {
            int knownall[4] = {0, 0, 0, 0};
            int masters = 0;
            std::string blk;
            for (const goc::core::Cell& m : w->grid()->cells()) {
                if (m.master_col != 0xFFFF || m.master_row != 0xFFFF) continue;
                if (m.type < 1 || m.type > 11) continue;
                ++masters;
                for (int r = 0; r < 4; ++r)
                    if (m.known_to(r)) ++knownall[r];
                if (m.fine_col / 5 == 22 && m.fine_row / 5 == 18)
                    blk += " " + std::to_string(m.fine_col % 5) + "," + std::to_string(m.fine_row % 5) + ":t" +
                           std::to_string(m.type) + ":m" + std::to_string(m.known_mask);
            }
            std::printf(" masters %d known %d %d %d %d blk%s", masters, knownall[0], knownall[1], knownall[2],
                        knownall[3], blk.c_str());
        }
        std::printf(" runner %d racket %d occ %d closed %d\n", c ? c->runner_gang : -9,
                    c ? c->racket_gang : -9, c && c->occupied ? 1 : 0,
                    c ? static_cast<int>(c->closed_weeks) : -1);
    }
    std::printf("ended wk %u outcome %d\n", w->week(), static_cast<int>(w->outcome()));
}

// The human's turn commits his pending row ahead of the AI think. Retail
// Scene1 reads 2 / 2 / 2 / 1 by the first rollover; the authored live row is 2 / 0 / 0 / 4.
GOC_TEST(s3_human_turn_commits_the_pending_row) {
    if (!install_present()) return;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto& g0 = w->gangs()[0];
    EXPECT_EQ(static_cast<int>(g0.stance[3]), 4);
    w->advance(0.25);
    EXPECT_EQ(static_cast<int>(g0.stance[0]), 2);
    EXPECT_EQ(static_cast<int>(g0.stance[1]), 2);
    EXPECT_EQ(static_cast<int>(g0.stance[2]), 2);
    EXPECT_EQ(static_cast<int>(g0.stance[3]), 1);
    // A player's stance survives his next commit: 0x74EF40 writes the pending byte.
    w->set_player_stance(0, 2, goc::core::kStanceAggression);
    EXPECT_EQ(static_cast<int>(g0.pending_stance[2]), goc::core::kStanceAggression);
}

// 0x6CFB30 L838-858, each row of the book falls 4 a week to the 106 floor.
GOC_TEST(s3_weekly_book_decay) {
    if (!install_present()) return;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(4);
    const int h0 = w->gangs()[0].hostility[3];
    int guard = 0;
    while (w->week() < 1 && ++guard < 20000) w->advance(0.25);
    EXPECT_EQ(static_cast<int>(w->gangs()[0].hostility[3]), h0 - 4);   // the human runs no 0x6DD950
    EXPECT_EQ(static_cast<int>(w->gangs()[0].hostility[1]), 106);      // the floor
}

// A self byte of Cease-fire plants the 26 / 29 chain on itself. Scene1's g1 and
// g2 scout every week (retail 15-25 Explore orders) and g3, self byte 1, doesn't. The scouts
// are what name buildings: well past the installs by week 4.
GOC_TEST(s3_self_byte_gangs_scout_the_city) {
    if (!install_present()) return;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    int scouts[4] = {0, 0, 0, 0};
    int guard = 0;
    while (w->week() < 1 && ++guard < 40000) {
        w->advance(0.25);
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].gang < 0 || all[i].gang > 3) continue;
            const auto* q = w->orders().queue(i);
            const auto* o = q ? q->current() : nullptr;
            if (o && o->kind == goc::core::OrderKind::Explore) ++scouts[all[i].gang];
        }
    }
    std::printf("  scout ticks in week 1: g1 %d g2 %d g3 %d\n", scouts[1], scouts[2], scouts[3]);
    EXPECT(scouts[1] > 0);
    EXPECT(scouts[2] > 0);
    EXPECT_EQ(scouts[3], 0);
}

// 0x6937D0 on Scene1. A rival buys a host shop, then a free centre lot beside
// it, then sets up on it, about one step a week.
GOC_TEST(s3_scene1_rivals_buy_their_way_to_a_site) {
    if (!install_present()) return;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    int guard = 0;
    while (w->week() < 8 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) w->advance(0.25);
    int lots[4] = {0, 0, 0, 0}, sites[4] = {0, 0, 0, 0};
    for (const goc::core::Cell& c : w->grid()->cells()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type == 1 && c.runner_gang >= 0 && c.runner_gang < 4 && c.fine_col % 5 == 2 && c.fine_row % 5 == 2)
            ++lots[c.runner_gang];
        if (c.premises && c.type != 2 && c.type != 4 && c.premises->owner_gang >= 0 && c.premises->owner_gang < 4)
            ++sites[c.premises->owner_gang];
        // S37 (UI-SETUP-B (2), main's ruling): the settle replaces the held centre Lot with
        // a type-2 premises cell (0x556110 @0x556238; the AI's class-4 order goes to the
        // centre behind its host shop, 0x6937D0 L426-L435). Such a centre is both the
        // gang's lot and its site; Office (kind 10) keeps the stock HQ offices out.
        if (c.type == 2 && c.premises && c.premises->ill_type != 10 && c.fine_col % 5 == 2 &&
            c.fine_row % 5 == 2 && c.premises->owner_gang >= 0 && c.premises->owner_gang < 4) {
            ++lots[c.premises->owner_gang];
            ++sites[c.premises->owner_gang];
        }
    }
    std::printf("  week 8: centre lots %d %d %d, runtime sites %d %d %d\n", lots[1], lots[2], lots[3], sites[1], sites[2], sites[3]);
    EXPECT(lots[1] + lots[2] + lots[3] >= 3);
    EXPECT(sites[1] + sites[2] + sites[3] >= 1);
}

// (seen live). A
// bomb on the F.B.I. building (retail 0x524820 -> vt+0x90 0x4F89D0 -> vt+0x30 0x4F80D0 ->
// book 0x438E80) swaps the department; on the police building it books type 10. Scene1's
// posts are retail's words.
GOC_TEST(sweep7_j_a_struck_chief_is_replaced_and_booked) {
    if (!install_present()) return;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(w->justice().chief_post(0).col, 96);
    EXPECT_EQ(w->justice().chief_post(0).row, 52);
    EXPECT_EQ(w->justice().chief_post(1).col, 126);
    EXPECT_EQ(w->justice().chief_post(1).row, 62);
    for (int which = 0; which < 2; ++which) {
        const auto& post = w->justice().chief_post(which);
        const goc::core::Cell* c = w->grid()->at(post.col, post.row);
        EXPECT(c != nullptr);
        if (c) EXPECT_EQ(static_cast<int>(c->type), 8);
    }
    // The queue and the replacement.
    const auto booked = [&] {
        int n = 0;
        for (const auto& ev : w->orders().news_events())
            if (ev.type == 11) ++n;
        return n;
    };
    w->scheduler().set_speed_level(4);
    w->advance(0.25);
    EXPECT_EQ(booked(), 0);
    w->justice().chief_struck(1);
    w->advance(0.25);
    EXPECT_EQ(booked(), 1);
    EXPECT(w->justice().fbi().zeal >= 128 && w->justice().fbi().zeal < 208);
    // A later tick books nothing new.
    w->advance(0.25);
    EXPECT_EQ(booked(), 1);
}
