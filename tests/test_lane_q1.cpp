// Pacing gates read over several RNG streams.
//
// Scene1's pacing pins (test_lane_b20.cpp sweep14 / deep49, test_politics.cpp's 45-week
// soak, test_lane_s2.cpp's paid share, test_gangai_deep.cpp's war soak) each read ONE
// game: the load with no RNG burn. A small retail-read change moves that one game by
// +/-25 blocks chaotically, so a correct port can leave a band that retail's own runs
// sit in. These tests play the same games on N streams (stream k burns 11*k draws
// after the set-up, as idle_scene1_weekly_ledger_read does; stream 0 is the old pin's
// game) and hold the MEDIAN of each metric inside the old pin's band, unchanged. The
// bands keep their retail sources (has the inventory and the noise table).
// On main's ruling these two medians are the gate: the one-stream assertions they
// replace (test_lane_b20.cpp sweep14's cash / outcome / end week, test_politics.cpp's
// crossing / week 10 / week 14, test_lane_s2.cpp's per-gang 60% floor) were removed,
// and those tests now print their stream-0 reading.
//
// Every reader, and every pinned test it copies, wires the people
// bank (world_tables.h wire_app_people_bank), so Run strides as Run and not as Walk, as
// in the app; every median stayed in its band when it was added.
//
// The user's ruling (2026-11-22): the idle and s2 gates take the median of 27 streams, not 9.
// With 9, a retail-read change re-rolled the medians across a band edge (s2 g2's
// per-stream paid share ran 79..795); the bands and floors are unchanged.
//
// GOC_Q1_STREAMS=<n> plays n streams in place of the default; GOC_Q1_FIRST=<k> starts
// at stream k (the measurement runs use both). Every stream's reading is printed.
//
// The idle and s2 gates are GOC_SOAK class (about 4 min and 80 s a stream on the shared
// machine). The active-player and war reads are not gates: their one-stream pins hold
// on every stream measured (.2), so they run only with GOC_Q1_READS=1.
#include <algorithm>
#include <array>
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
#include "deep49_play.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Outcome;
using goc::core::World;

bool q1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

int q1_env_int(const char* name, int fallback) {
    char buf[16] = {};
    std::size_t len = 0;
#if defined(_MSC_VER)
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
#else
    (void)len;
    (void)buf;
    if (const char* v = std::getenv(name)) return std::atoi(v);
#endif
    return fallback;
}

bool q1_soak() {   // GOC_SOAK set, as in test_politics.cpp
#if defined(_MSC_VER)
    char buf[8];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), "GOC_SOAK") == 0 && len != 0;
#else
    return std::getenv("GOC_SOAK") != nullptr;
#endif
}

std::optional<World> q1_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// The streams a gate plays: burns 11 * k for k in [first, first + n).
std::vector<int> q1_burns(int default_n) {
    const int n = std::max(1, q1_env_int("GOC_Q1_STREAMS", default_n));
    const int first = std::max(0, q1_env_int("GOC_Q1_FIRST", 0));
    std::vector<int> out;
    for (int k = first; k < first + n; ++k) out.push_back(11 * k);
    return out;
}

// The median of the readings present (a reading < 0 is absent), the lower middle for an
// even count. `present` returns how many were there.
long long q1_median(std::vector<long long> v, int* present = nullptr) {
    v.erase(std::remove_if(v.begin(), v.end(), [](long long x) { return x < 0; }), v.end());
    if (present) *present = static_cast<int>(v.size());
    if (v.empty()) return -1;
    std::sort(v.begin(), v.end());
    return v[(v.size() - 1) / 2];
}

void q1_summary(const char* name, const std::vector<long long>& v) {
    std::vector<long long> p;
    for (long long x : v)
        if (x >= 0) p.push_back(x);
    if (p.empty()) {
        std::printf("  %-22s none\n", name);
        return;
    }
    long long sum = 0;
    for (long long x : p) sum += x;
    int present = 0;
    const long long med = q1_median(v, &present);
    std::printf("  %-22s n %d mean %.1f median %lld min %lld max %lld\n", name, present,
                static_cast<double>(sum) / static_cast<double>(p.size()), med,
                *std::min_element(p.begin(), p.end()), *std::max_element(p.begin(), p.end()));
}

bool q1_in(long long v, long long lo, long long hi) { return v >= lo && v <= hi; }

bool q1_reads() { return q1_env_int("GOC_Q1_READS", 0) != 0; }

// Every reader's set-up carries the people bank (wire_app_people_bank: the anim shapes
// and the Actions table), as the pinned tests it copies now do, so Run moves
// at Run's stride. GOC_Q1_NO_BANK=1 leaves it out (the harness before Q2).
void q1_bank(World& w) {
    if (q1_env_int("GOC_Q1_NO_BANK", 0) == 0) wire_app_people_bank(w);
}

// ---- the idle game: sweep14 / politics / idle ledger ------------------------------
// The set-up of sweep14_idle_scene1_soak_lasts_like_retail, politics_election_gate_pacing_
// 45wk_soak and idle_scene1_weekly_ledger_read (the app's tables, week 24000, scenario
// byte 0, speed 4). Read as politics reads (best active gang, the human counted, at the
// first tick of the week) and as sweep14 reads (the human's cash at weeks 5 / 10, the
// week and outcome the game ends on). Played to week 45 or the outcome.
struct IdleRead {
    int burn = 0;
    long long crossed = -1, best_w5 = -1, best_w10 = -1, best_w14 = -1, best_w20 = -1;
    long long cash_w5 = -1, cash_w10 = -1;
    int end_week = 0, outcome = 0, premature = 0;
};

IdleRead q1_idle(int burn) {
    IdleRead r;
    r.burn = burn;
    auto w = q1_scene1();
    if (!w || !w->grid()) return r;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    q1_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    while (w->week() < 45 && w->outcome() == Outcome::None) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && w->outcome() == Outcome::None && ++guard < 30000) w->advance(0.25);
        if (guard >= 30000 || w->week() == wk) break;
        int best = 0;
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            if (!w->gangs()[g].active) continue;
            const int b = w->grid()->claimed_blocks(static_cast<int>(g));
            best = std::max(best, b);
            if (!w->gangs()[g].human && w->politics().campaigning[g] && b < 100) ++r.premature;
        }
        const std::uint32_t now = w->week();
        if (r.crossed < 0 && best >= 100) r.crossed = now;
        if (now == 5) r.best_w5 = best, r.cash_w5 = static_cast<long long>(w->gangs()[0].cash);
        if (now == 10) r.best_w10 = best, r.cash_w10 = static_cast<long long>(w->gangs()[0].cash);
        if (now == 14) r.best_w14 = best;
        if (now == 20) r.best_w20 = best;
    }
    r.end_week = static_cast<int>(w->week());
    r.outcome = static_cast<int>(w->outcome());
    std::printf("  idle burn %3d: crossed wk %lld, best w5 %lld w10 %lld w14 %lld w20 %lld; cash w5 %lld "
                "w10 %lld; ended wk %d outcome %d; premature %d\n",
                burn, r.crossed, r.best_w5, r.best_w10, r.best_w14, r.best_w20, r.cash_w5,
                r.cash_w10, r.end_week, r.outcome, r.premature);
    return r;
}

// ---- the s2 game: the rivals' paid share at counter 4 -----------------------------
// s2_scene1_rivals_collect_most_of_their_rackets's set-up and sampling, on a stream.
struct S2Read {
    int burn = 0;
    std::array<int, 4> paid{}, held{};
    long long income = 0;
};

S2Read q1_s2(int burn) {
    S2Read r;
    r.burn = burn;
    auto w = q1_scene1();
    if (!w || !w->grid()) return r;
    // S39 (AI-HIRE, main's approval): retail always loads the table (0x6F1BE0 -> 0x4F2730);
    // the app wires it in Session::inject_tables.
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    q1_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    int guard = 0;
    while (w->week() < 4 && ++guard < 200000) w->advance(0.25);
    const std::uint32_t wk = w->week();
    guard = 0;
    while (w->week() == wk && ++guard < 30000) {
        if (guard % 20 == 0) {
            r.paid = {};
            r.held = {};
            for (const Cell& c : w->grid()->cells()) {
                if (c.racket_gang < 0 || c.racket_gang > 3) continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                const auto* claims = w->grid()->block_claims(c.fine_col / 5, c.fine_row / 5);
                if (!claims || (*claims)[static_cast<std::size_t>(c.racket_gang)] == 0) continue;
                ++r.held[static_cast<std::size_t>(c.racket_gang)];
                if (c.order_flags & 1) ++r.paid[static_cast<std::size_t>(c.racket_gang)];
            }
        }
        w->advance(0.25);
    }
    for (int g = 1; g <= 3; ++g) {
        const auto& led = w->last_week().gang_ledgers[static_cast<std::size_t>(g)];
        r.income += led.legal_income + led.illegal_income;
    }
    std::printf("  s2 burn %3d: g1 %d/%d g2 %d/%d g3 %d/%d paid; income %lld\n", burn, r.paid[1],
                r.held[1], r.paid[2], r.held[2], r.paid[3], r.held[3], r.income);
    return r;
}

// Paid share in permille (-1 with nothing held).
long long q1_share(const S2Read& r, int g) {
    const int h = r.held[static_cast<std::size_t>(g)];
    return h > 0 ? 1000LL * r.paid[static_cast<std::size_t>(g)] / h : -1;
}

// ---- the active player: deep49_scene1_active_player_stays_solvent -----------------
struct ActiveRead {
    int burn = 0;
    long long cash = -1;
    int blocks = 0, end_week = 0, outcome = 0;
};

// R11-NOTES (1) (main's approval): the play is deep49_scene1_active_player_
// stays_solvent's as R11 re-set it (deep49_play.h: the week-0 roster step, every order
// booked through World::plan_assign and released by begin_working_week()'s muster), so
// the median reads the same game as the pin's stream 0 and R11's streams read. The old
// direct orders().assign plan is gone. It always wires the people bank (GOC_Q1_NO_BANK
// does not apply here).
ActiveRead q1_active(int burn) {
    ActiveRead r;
    r.burn = burn;
    const deep49::Deep49Play p = deep49::deep49_active_play(burn);
    if (p.cash < 0) return r;
    r.cash = p.cash;
    r.blocks = p.blocks;
    r.end_week = p.end_week;
    r.outcome = p.outcome;
    std::printf("  active burn %3d: ended wk %d outcome %d; cash %lld blocks %d\n", burn,
                r.end_week, r.outcome, r.cash, r.blocks);
    return r;
}

// ---- the war soak: gangai_soak_scene1_25wk_war_and_solvency -----------------------
struct WarRead {
    int burn = 0;
    int end_week = 0, outcome = 0, war_weeks_late = 0, broke = 0;
    long long kills = 0;
};

WarRead q1_war(int burn) {
    WarRead r;
    r.burn = burn;
    auto w = q1_scene1();
    if (!w || !w->grid()) return r;
    q1_bank(*w);
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    std::array<bool, 4> was_active{};
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) was_active[g] = w->gangs()[g].active;
    while (w->week() < 25 && w->outcome() == Outcome::None) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) w->advance(0.25);
        if (guard >= 30000) break;
        if (w->week() >= 15) {
            bool hot = false;
            for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
                if (!w->gangs()[g].active || w->gangs()[g].human) continue;
                for (std::size_t i = 0; i < 4; ++i)
                    if (i != g && w->gangs()[g].stance[i] >= goc::core::kStanceAggression) hot = true;
            }
            if (hot) ++r.war_weeks_late;
        }
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
            if (was_active[g] && !w->gangs()[g].active) {
                if (w->gangs()[g].cash < 0) ++r.broke;
                was_active[g] = false;
            }
    }
    r.end_week = static_cast<int>(w->week());
    r.outcome = static_cast<int>(w->outcome());
    r.kills = static_cast<long long>(w->telemetry().kills);
    std::printf("  war burn %3d: ended wk %d outcome %d; late war-weeks %d, broke eliminations %d, "
                "kills %lld\n",
                burn, r.end_week, r.outcome, r.war_weeks_late, r.broke, r.kills);
    return r;
}

}  // namespace

// The idle game over N streams (default 27; 9 before the user's ruling of 2026-11-22, see
// the header). Bands, unchanged from the one-stream pins:
// crossing 100 blocks weeks 2..4, best rival weeks 10 / 14 149..179 (test_politics.cpp
// :594-596), the human's cash week 5 17500..19000 and week 10 5500..8500, the end of the
// game weeks 13..19 (test_lane_b20.cpp:685-697). Each holds on the median; a stream still
// running at week 45 counts as ending late. Rules that hold on every stream: nobody
// campaigns under 100 blocks (test_politics.cpp:564) and the idle human's boss is never
// shot (outcome 8; test_lane_b20.cpp:905, retail's three idle runs). GOC_SOAK class.
GOC_TEST(q1_idle_scene1_pacing_median_of_streams) {
    if (!q1_install_present() || !q1_soak()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    std::vector<long long> crossed, w5, w10, w14, w20, c5, c10, end, bankrupt_end;
    int killed = 0, premature = 0;
    for (int burn : q1_burns(27)) {
        const IdleRead r = q1_idle(burn);
        crossed.push_back(r.crossed);
        w5.push_back(r.best_w5);
        w10.push_back(r.best_w10);
        w14.push_back(r.best_w14);
        w20.push_back(r.best_w20);
        c5.push_back(r.cash_w5);
        c10.push_back(r.cash_w10);
        end.push_back(r.end_week);
        // the week a stream went bankrupt; any other end (or none by week 45) is late
        bankrupt_end.push_back(r.outcome == 9 ? r.end_week : 99);
        if (r.outcome == 8) ++killed;
        premature += r.premature;
    }
    q1_summary("crossed 100 (week)", crossed);
    q1_summary("best rival w5", w5);
    q1_summary("best rival w10", w10);
    q1_summary("best rival w14", w14);
    q1_summary("best rival w20", w20);
    q1_summary("human cash w5", c5);
    q1_summary("human cash w10", c10);
    q1_summary("ended (week)", end);
    q1_summary("bankrupt (week, 99=no)", bankrupt_end);
    const std::size_t n = end.size();
    int p14 = 0;
    const long long m14 = q1_median(w14, &p14);
    EXPECT_EQ(killed, 0);
    EXPECT_EQ(premature, 0);
    EXPECT(q1_in(q1_median(crossed), 2, 4));
    EXPECT(q1_in(q1_median(w10), 149, 179));
    EXPECT(static_cast<std::size_t>(p14) * 2 > n);   // most streams reach week 14
    EXPECT(q1_in(m14, 149, 179));
    EXPECT(q1_in(q1_median(c5), 17500, 19000));
    EXPECT(q1_in(q1_median(c10), 5500, 8500));
    EXPECT(q1_in(q1_median(bankrupt_end), 13, 19));
}

// The rivals' paid share at counter 4 over N streams (default 27; was 9): g1's and g3's median
// share holds test_lane_s2.cpp:178's floor, 60% (g2's 55%, merge 46) (under retail's lowest, C3's g2 67.5%,
//), and the three gangs' median income its 40,000 (:181). GOC_SOAK class.
GOC_TEST(q1_s2_paid_share_median_of_streams) {
    if (!q1_install_present() || !q1_soak()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    std::array<std::vector<long long>, 4> share;
    std::vector<long long> income;
    for (int burn : q1_burns(27)) {
        const S2Read r = q1_s2(burn);
        for (int g = 1; g <= 3; ++g) share[static_cast<std::size_t>(g)].push_back(q1_share(r, g));
        income.push_back(r.income);
    }
    q1_summary("g1 paid share (permille)", share[1]);
    q1_summary("g2 paid share (permille)", share[2]);
    q1_summary("g3 paid share (permille)", share[3]);
    q1_summary("income g1-g3", income);
    // The user's ruling (2026-11-27, merge 46): g2's floor is 550. Its share spreads 237..863 a stream
    // with a mean near 600, so a 600 median was a coin toss; the retail squad roll (rand(0x1F3)
    // @0x74311A, never solving here) only shifts the stream (P12: 54 streams, median 624 -> 586).
    for (int g = 1; g <= 3; ++g)
        EXPECT(q1_median(share[static_cast<std::size_t>(g)]) >= (g == 2 ? 550 : 600));
    EXPECT(q1_median(income) >= 40000);
}

// The active player over N streams (default 5): the median stream is solvent at week 20
// with more than $30,000 and more than 6 blocks (test_lane_b20.cpp:652-655; a recode
// regression guard, no retail capture). A read: GOC_SOAK=1 GOC_Q1_READS=1 runs it.
GOC_TEST(q1_active_player_median_of_streams) {
    if (!q1_install_present() || !q1_soak() || !q1_reads()) {
        std::printf("  (skipped: GOC_SOAK=1 GOC_Q1_READS=1 runs this)\n");
        return;
    }
    std::vector<long long> cash, blocks, end;
    int alive = 0;
    for (int burn : q1_burns(5)) {
        const ActiveRead r = q1_active(burn);
        // a stream that ended early (bankrupt / boss dead) reads as broke
        const bool ok = r.outcome == 0 && r.end_week >= 20;
        if (ok) ++alive;
        cash.push_back(ok ? std::max(0LL, r.cash) : 0);
        blocks.push_back(ok ? r.blocks : 0);
        end.push_back(r.end_week);
    }
    q1_summary("cash w20", cash);
    q1_summary("blocks w20", blocks);
    q1_summary("ended (week)", end);
    EXPECT(static_cast<std::size_t>(alive) * 2 > end.size());
    EXPECT(q1_median(cash) > 30000);
    EXPECT(q1_median(blocks) > 6);
}

// The war soak over N streams (default 5): no gang billed into a negative-cash
// elimination on any stream (a rule), and the median stream still has a rival at
// Aggression / War after week 15. A read: GOC_SOAK=1 GOC_Q1_READS=1 runs it.
GOC_TEST(q1_war_soak_median_of_streams) {
    if (!q1_install_present() || !q1_soak() || !q1_reads()) {
        std::printf("  (skipped: GOC_SOAK=1 GOC_Q1_READS=1 runs this)\n");
        return;
    }
    std::vector<long long> late, kills, end;
    int broke = 0;
    for (int burn : q1_burns(5)) {
        const WarRead r = q1_war(burn);
        late.push_back(r.war_weeks_late);
        kills.push_back(r.kills);
        end.push_back(r.end_week);
        broke += r.broke;
    }
    q1_summary("late war-weeks", late);
    q1_summary("kills", kills);
    q1_summary("ended (week)", end);
    EXPECT_EQ(broke, 0);
    EXPECT(q1_median(late) > 0);
}
