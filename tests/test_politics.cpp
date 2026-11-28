// Politics/legitimacy tests (A6): tax accrual + auto-pay + evasion heat,
// election cycle (WinMayor / LoseElection), go-straight clean weeks, and
// the boss-fate outcome branches (killed / prison / chair).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/sim/election.h"
#include "core/sim/world.h"
#include "hire_helper.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

// Opt-in gate for the long VERIFY soaks (GOC_SOAK=1).
bool soak_enabled() {
#if defined(_MSC_VER)
    char buf[8];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), "GOC_SOAK") == 0 && len != 0;
#else
    return std::getenv("GOC_SOAK") != nullptr;
#endif
}

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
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

void step_week(goc::core::World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 100000) w.advance(0.002);
}

int election_slot(const goc::core::PoliticsState& p, std::size_t g) {
    return goc::core::election::slot_of(p, static_cast<int>(g));
}

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// Claim every unclaimed block for gang g (the high-claims fixture idiom).
int grow_claims_everywhere(goc::core::World& w, std::size_t g) {
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    for (std::uint32_t br = 0; br < grid->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid->width(); ++bc) {
            auto* cl = grid->block_claims_mutable(bc, br);
            if (!cl) continue;
            bool taken = false;
            for (int k = 0; k < 4; ++k)
                if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
            if (!taken) (*cl)[g] = 1;
        }
    return grid->claimed_blocks(static_cast<int>(g));
}

// Arm gang g with a Teamsters racket on a free business master; `union_front`
// re-kinds the host to the Trade Union (weight 3).
void arm_teamsters(goc::core::World& w, std::size_t g, bool union_front) {
    auto& cells = const_cast<goc::core::CityGrid&>(*w.grid()).cells_mutable();
    for (auto& c : cells) {
        if (!c.is_business() || c.master_col != 0xFFFF ||
            c.master_row != 0xFFFF || c.premises)
            continue;
        goc::core::CellPremises p;
        p.ill_type = 13;   // Teamsters
        p.owner_gang = static_cast<std::int8_t>(g);
        p.tile_col = c.fine_col;
        p.tile_row = c.fine_row;
        c.premises = p;
        if (union_front) c.biz_kind = 113;
        return;
    }
}

}  // namespace

GOC_TEST(politics_tax_and_election_cycle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }

    // Human runs for office with a huge war chest; AI gangs are too poor to
    // outspend before week 26 — but keep them SOLVENT: under the faithful
    // extort demand+backlog economics the stock $30k
    // treasuries can bleed out and collapse via the weekly succession pass
    // before the election, latching WinEliminate ahead of WinMayor. This
    // test pins the tax + election machinery, not AI solvency.
    w->debug_set_gang_cash(human, 500000);
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (g != human) w->debug_set_gang_cash(g, 200000);
    auto& pol = w->politics();
    // RE-PIN (was: a Teamsters weight-1 campaign + a $100k spend beat
    // the NPCs — the old "weight x spend" score). Retail's 0x4BC3F0 tally is
    // territory SUPPORT against the NPC principals' >= 500-block civic pool,
    // so the human converts by holding the city: every unclaimed block is
    // pre-grown onto it. Scene1's authored mayor counter is 4, so
    // the race begins at the week-18 rollover and election day is week 24;
    // the human enters when the race opens.
    EXPECT(grow_claims_everywhere(*w, human) > 500);
    EXPECT_EQ(pol.mayor_counter, 4);

    // Tax = the 20% boss levy on a positive weekly net, settled by the
    // finance core's remit lane. Bank a fat collection till through a human
    // member so at least one week nets positive DETERMINISTICALLY — under
    // the faithful extort demand+backlog takings the AI
    // gangs' shakedown volume alone can stay under upkeep for the whole
    // horizon, which is AI solvency, not the tax machinery under test.
    std::uint32_t begin_week = 0, mayor_week = 0;
    for (int i = 0; i < 26 && w->outcome() == goc::core::Outcome::None; ++i) {
        if (pol.race_phase == 1 && begin_week == 0) {
            begin_week = w->week();
            EXPECT(w->politics_run_for_office(human));
        }
        if (i == 3) {
            auto& all =
                const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
            for (auto& e : all) {
                if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
                if (e.gang != static_cast<int>(human)) continue;
                e.till += 30000;   // collection money awaiting the remit
                break;
            }
        }
        step_week(*w);
        if (mayor_week == 0 && pol.mayor_gang == static_cast<int>(human))
            mayor_week = w->week();
    }
    long long paid = 0;
    for (int g = 0; g < 4; ++g) paid += pol.tax_paid[static_cast<std::size_t>(g)];
    std::printf("  tax paid across gangs: %lld; race begun wk %u, mayor=%d "
                "at wk %u\n",
                paid, begin_week, pol.mayor_gang, mayor_week);
    EXPECT(paid > 0);   // the banked week netted positive and settled up

    // The race opened at week 18 and its phase-6 day (week 24) seated the
    // city-holding human.
    EXPECT_EQ(begin_week, 18u);
    EXPECT_EQ(mayor_week, 24u);
    EXPECT_EQ(pol.mayor_gang, static_cast<int>(human));
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::WinMayor));
}

// ANY rival holding City Hall ends a type-0 game
// with LoseElection — the human need not have campaigned (the original
// checks every OTHER gang's cmd+1228 mayor flag).
GOC_TEST(politics_any_rival_mayor_is_lose_election) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::VictoryInfo v;
    v.type = 0;   // standard game
    w->set_victory(v);
    std::size_t human = 0, rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human) human = g;
        else if (rival == SIZE_MAX && w->gangs()[g].active) rival = g;
    }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    EXPECT(!w->politics().campaigning[human]);   // human never ran
    w->politics().mayor_gang = static_cast<int>(rival);
    EXPECT_EQ(static_cast<int>(w->evaluate_weekly_outcome()),
              static_cast<int>(goc::core::Outcome::LoseElection));
    // ... and the human in City Hall is still the win.
    w->politics().mayor_gang = static_cast<int>(human);
    EXPECT_EQ(static_cast<int>(w->evaluate_weekly_outcome()),
              static_cast<int>(goc::core::Outcome::WinMayor));
}

// WinStraight at weeks-straight > 2 — the original
// wins around week 3 of clean play, not the old 52-week year.
GOC_TEST(politics_go_straight_wins_after_three_clean_weeks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(100);
    w->scheduler().set_speed_level(0);
    goc::core::VictoryInfo v;
    v.type = 0;
    w->set_victory(v);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    w->politics().straight[human] = true;

    step_week(*w);
    step_week(*w);
    // Two clean weeks: not yet (threshold is STRICTLY more than 2).
    EXPECT_EQ(w->straight_weeks(), 2);
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::None));
    step_week(*w);
    std::printf("  straight weeks: %d, outcome %d\n", w->straight_weeks(),
                static_cast<int>(w->outcome()));
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::WinStraight));
}

// The campaign upkeep is a 0x6CFB30 stanza AHEAD of the levy — its
// cost books into THIS week's +1284 lane (the same rollover's report ledger
// carries it and the levy base nets it out) and is charged exactly once;
// the old order charged it after the finance core, into the next week's
// freshly reset ledger. A control world without the campaign isolates it.
GOC_TEST(flow11_campaign_upkeep_books_before_the_levy) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto a = scene1();
    auto b = scene1();
    EXPECT(a.has_value() && b.has_value());
    if (!a || !b) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < a->gangs().size(); ++g)
        if (a->gangs()[g].human) { human = g; break; }
    for (auto* w : {&*a, &*b}) {
        w->set_ticks_per_week(100);
        w->scheduler().set_speed_level(0);
        w->debug_set_gang_cash(human, 500000);
    }
    a->politics().campaigning[human] = true;
    step_week(*a);
    step_week(*b);
    const std::int64_t cost = a->politics().campaign_spend[human];
    EXPECT(cost > 0);
    EXPECT(a->last_week().gang_ledgers.size() > human &&
           b->last_week().gang_ledgers.size() > human);
    if (a->last_week().gang_ledgers.size() <= human ||
        b->last_week().gang_ledgers.size() <= human)
        return;
    const auto& la = a->last_week().gang_ledgers[human];
    const auto& lb = b->last_week().gang_ledgers[human];
    std::printf("  upkeep %lld: protection lane %lld vs control %lld\n",
                static_cast<long long>(cost),
                static_cast<long long>(la.protection_paid),
                static_cast<long long>(lb.protection_paid));
    // In the SAME week's ledger, exactly once (a second charge site would
    // show as 2x here while campaign_spend counts one).
    EXPECT_EQ(static_cast<long long>(la.protection_paid - lb.protection_paid),
              static_cast<long long>(cost));
    // ... and the levy saw it: the base is 20% of the cost-netted week.
    const std::int64_t net = la.net();
    EXPECT_EQ(static_cast<long long>(la.levy_base),
              static_cast<long long>(net < 0 ? 0 : 20 * net / 100));
}

// The Go Straight executor 0x761CC0 starts the +1256
// counter at 1 and turns every AI gang's stance toward the straight gang to
// 3 (Aggression); WinStraight (> 2) comes at the 2nd rollover. The weekly
// 0x6CFB30 re-check of the 0x761B00 gate restarts the count at 1 on failure
// (a non-office premises, a police-docket case in state 4..7 naming the
// gang, a held lawyer) — a Pending case does not block, an FBI-docket one
// is not read.
GOC_TEST(flow6_law10_go_straight_executor_and_weekly_recheck) {
    using goc::core::Outcome;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int leg = 0; leg < 2; ++leg) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        w->set_ticks_per_week(100);
        w->scheduler().set_speed_level(0);
        goc::core::VictoryInfo v;
        v.type = 0;
        w->set_victory(v);
        std::size_t human = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g)
            if (w->gangs()[g].human) { human = g; break; }
        w->debug_set_gang_cash(human, 300000);
        EXPECT(w->go_straight_blocker(human) == nullptr);
        EXPECT(w->politics_go_straight(human));
        EXPECT_EQ(w->straight_weeks(), 1);   // the executor starts at 1
        for (std::size_t j = 0; j < 4; ++j)
            if (j != human)
                EXPECT_EQ(static_cast<int>(w->gangs()[j].stance[human]),
                          static_cast<int>(goc::core::kStanceAggression));
        if (leg == 0) {
            step_week(*w);
            EXPECT_EQ(w->straight_weeks(), 2);
            EXPECT(w->outcome() == Outcome::None);
            step_week(*w);
            std::printf("  straight weeks %d outcome %d\n", w->straight_weeks(),
                        static_cast<int>(w->outcome()));
            EXPECT(w->outcome() == Outcome::WinStraight);   // 2nd rollover
            continue;
        }
        // Leg 1 — the gate verdicts, then the weekly restart.
        using SG = goc::core::World::StraightGate;
        auto& crimes = const_cast<goc::core::JusticeSystem&>(w->justice())
                           .crimes_mutable();
        std::uint32_t member1 = 0;
        for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
            const auto& e = w->entities().all()[i];
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == static_cast<int>(human) &&
                i + 1 != w->gangs()[human].attorney_index1) {
                member1 = static_cast<std::uint32_t>(i) + 1;
                break;
            }
        }
        EXPECT(member1 > 0);
        goc::core::CrimeEvent ce;
        ce.owner = 0;
        ce.state = goc::core::CrimeState::Pending;
        ce.suspects.push_back(member1);
        crimes.push_back(ce);
        EXPECT(w->go_straight_gate(human) == SG::kOk);      // Pending: no block
        crimes.back().state = goc::core::CrimeState::Solved;
        EXPECT(w->go_straight_gate(human) == SG::kCases);   // state 4: blocks
        crimes.back().owner = 1;
        EXPECT(w->go_straight_gate(human) == SG::kOk);      // FBI docket: unread
        crimes.pop_back();
        // A non-office premises fails the weekly re-check: restart at 1.
        auto& cells = const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
        goc::core::Cell* site = nullptr;
        for (auto& c : cells)
            if (c.is_business() && c.master_col == 0xFFFF && !c.premises) {
                site = &c;
                break;
            }
        EXPECT(site != nullptr);
        if (!site) return;
        goc::core::CellPremises sp;
        sp.ill_type = 12;   // speakeasy
        sp.owner_gang = static_cast<std::int8_t>(human);
        site->premises = sp;
        EXPECT(w->go_straight_gate(human) == SG::kIllegal);
        step_week(*w);
        EXPECT_EQ(w->straight_weeks(), 1);   // failed: 0 then ++
        site->premises.reset();
        step_week(*w);
        EXPECT_EQ(w->straight_weeks(), 2);   // clean again: counting
    }
}

// 0x666F40 is ONE if/else chain — every win check precedes every
// loss check (a same-week win beats a boss death / bankruptcy / conviction /
// rival mayor), the bankrupt check precedes the conviction one, and the
// type-0 LoseElection scan reads three FIXED slots per human index (h2 never
// sees gang 3). The +1229 conviction arm is retail's
// `((rand() & 1) == 0) + 10` coin flip between prison (10) and the chair (11).
GOC_TEST(flow5_outcome_precedence_and_flow15_conviction_coin_flip) {
    using goc::core::Outcome;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::VictoryInfo v;
    v.type = 0;
    w->set_victory(v);
    w->debug_set_week(5);   // past week 0 (the bankrupt arm's week gate)
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    std::size_t human = 0;
    for (std::size_t g = 0; g < gangs.size(); ++g)
        if (gangs[g].human) { human = g; break; }
    const std::uint32_t boss1 = w->designated_boss_index1(human);
    EXPECT(boss1 > 0);
    if (boss1 == 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const auto eval = [&]() { return w->evaluate_weekly_outcome(); };

    // (a) The last rival falls the week the boss dies: the win stands.
    for (std::size_t g = 0; g < gangs.size(); ++g)
        if (g != human) gangs[g].active = false;
    all[boss1 - 1].alive = false;
    EXPECT(eval() == Outcome::WinEliminate);
    for (std::size_t g = 0; g < gangs.size(); ++g) gangs[g].active = true;
    // (b) City Hall won the week the boss dies: WinMayor.
    w->politics().mayor_gang = static_cast<int>(human);
    EXPECT(eval() == Outcome::WinMayor);
    w->politics().mayor_gang = -1;
    EXPECT(eval() == Outcome::LoseKilled);   // no win left: the death ends it
    all[boss1 - 1].alive = true;
    // (c) Straight > 2 beats a rival mayor (was LoseElection).
    const int rival = static_cast<int>((human + 1) % 4);
    w->politics().mayor_gang = rival;
    w->debug_set_straight_weeks(3);
    EXPECT(eval() == Outcome::WinStraight);
    w->debug_set_straight_weeks(0);
    EXPECT(eval() == Outcome::LoseElection);
    // (d) Bankrupt + rival mayor: the bankrupt arm comes first (9, not 12).
    w->debug_set_gang_cash(human, 0);
    EXPECT(eval() == Outcome::LoseBankrupt);
    // (e) Convicted + bankrupt: still 9 (the bankrupt arm precedes +1229).
    w->debug_set_boss_convicted(true);
    EXPECT(eval() == Outcome::LoseBankrupt);
    w->debug_set_gang_cash(human, 30000);
    w->politics().mayor_gang = -1;
    // (f) Convicted alone: the coin flip — both faces over 64 draws.
    int chair = 0, prison = 0, other = 0;
    for (int i = 0; i < 64; ++i) {
        const Outcome o = eval();
        if (o == Outcome::LoseChair) ++chair;
        else if (o == Outcome::LosePrison) ++prison;
        else ++other;
    }
    std::printf("  conviction flips: chair %d prison %d other %d\n", chair,
                prison, other);
    EXPECT(chair > 0);
    EXPECT(prison > 0);
    EXPECT_EQ(other, 0);
    w->debug_set_boss_convicted(false);
    // (g) The fixed LoseElection slots: a human at index 2 never sees gang 3.
    for (std::size_t g = 0; g < gangs.size(); ++g) gangs[g].human = (g == 2);
    w->politics().mayor_gang = 3;
    EXPECT(eval() == Outcome::None);
    w->politics().mayor_gang = 1;
    EXPECT(eval() == Outcome::LoseElection);
}

// (QA round 4, ADJUDICATED-FAITHFUL) — elections are LONG-HORIZON
// content on stock scenes, not a recode gate/growth defect. Evidence: the
// shipped Data\Constants.xtx index 120 (-> dword_902894) = 100 blocks, the
// SAME gate both retail entry paths read (AI task 50 0x6AFA90 @0x6AFB20;
// player RunForOffice 0x760880 @0x76094C -> refusal -8) and the recode's
// kElectionMinBlocks; the growth throttles match retail (task-15 extort
// batch <= 10 orders/week; election cost divisor
// Constants[121] = 4).
//
// SG4-03 RE-PIN LEDGER (the expected curve is a per-binary pin — drift
// here means the sim changed, adjudicate before re-pinning):
// - v0.13.41's quoted 99 @ wk45 ("crossing ~wk 46-50") never reproduced:
//   deterministic sim => that curve came from the lane's private
//   pre-integration tree, not the certified binary. ADJUDICATED round 5.
// - v0.13.42 certified binary (round-4 soak lane, gate45_soak.log):
//   29/35/40/48/58/68/76/85/90 at wks 5..45, gate NOT crossed (projected
//   ~wk 50-55 scripted / wk 60+ live, behind the wk-55 idle-human fuse).
// - v0.13.42+ (round-5 sim lane, post SG4-02): the muster/collect/wander
//   fixes put the AI crews back on their frontier, and the curve is
//   29/42/64/74/89/98/108/114/120 at wks 5..45 — **gate crossed wk 33**,
//   campaign entry fires inside the horizon (twice-run identical). The
//   live cycle on stock Scene1 is now marginally reachable (election day
//   wk 52 vs the wk-55 fuse) but stays war/fuse-fragile — the authored
//   high-claims scenario (test_sg4.cpp) is the deterministic exercise
//   vehicle, and GOC_SOAK_HUMAN_FLOAT covers longer live watches.
// - THIS HEAD (v0.13.205, C1TO1-1/3 soak-class revival after the 99-version
//   dormancy): 29/42/67/83/94/105/118/124/136 at wks 5..45 — gate crossed
//   wk 28, w20 83, premature campaigns 0 (twice-run identical). ADJUDICATED
//   timing-legitimate: every discipline/pacing property held (gate, window,
//   compounding); only the wk-45 magnitude drifted +16 over the 99
//   certified wave-12..21 versions (extort/racket-attitude/AI economy
//   waves), tripping the old [105,135] ceiling by ONE. Band re-pinned
//   around the current curve; the certified-regression floor (wk45 90 /
//   no crossing) still trips.
// - (2026-11): 42/63/85/97/110/117/129/143/151 at wks
//   5..45 — w20 97, gate crossed wk 22, premature campaigns 0, entry
//   engaged (twice-run identical). ADJUDICATED to by an attribution
//   run: the same HEAD with only World::bind_stock_rackets disabled
//   reproduces the old curve (29/43/64/82/94/106/112/117/124, w20 82,
//   crossed wk 29). Scene1's 434 section-12 stock rackets feed the AI
//   gangs' weekly collections from week 1, so expansion runs ahead from
//   week 5; every discipline property held. Bands re-centred so the
//   no-racket curve trips all three (w20 82 / crossed 29 / wk45 124).
// - (2026-11): 39/65/89/100/114/129/141/141/141 at
//   wks 5..45 — w20 100, crossed wk 20, premature 0, AI entries 0 (two
//   races seen). Attribution run: the base commit 1c1637f (this HEAD
//   without the lane's three commits) gives 39/65/89/100/115/132/132/132/
//   132 — identical to wk 20 (no race and no entry before the wk-18
//   race), the divergence after it is the lane's (the base AI entered at
//   ~wk 20 and paid the campaign upkeep; under the retail 4/5 entry poll
//   it now declines). All three bands still hold — NOT re-centred; only
//   the entry-engagement pin was re-pinned (below).
// This soak pins the pacing + the live gate discipline: nobody campaigns
// under 100 blocks, growth keeps compounding late, and the drift bands
// below make the next curve shift visible. Opt-in via GOC_SOAK=1 like
// the other VERIFY soaks.
GOC_TEST(politics_election_gate_pacing_45wk_soak) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(24000);   // the app's exact week length
    w->scheduler().set_speed_level(4);
    w->set_opponents_ai(0);         // Retail's scenario byte
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);     // the game the app runs
    wire_app_chargen_table(*w);     // and the men it hires
    wire_app_crime_table(*w);       // and its CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    wire_app_people_bank(*w);       // and its people bank's strides
    const int gate = 100;           // Constants[120] (stock + shipped file)

    int premature_campaigns = 0;
    int blocks_w10 = -1, blocks_w14 = -1, blocks_w20 = -1, best_final = 0;
    int stale_ai_flags = 0, ai_entries = 0, races = 0;
    bool prev_race = false;
    std::uint32_t crossed_week = 0;
    while (w->week() < 45 && w->outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) w->advance(0.25);
        if (guard >= 30000) break;
        int best = 0;
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            if (!w->gangs()[g].active) continue;
            const int b = w->grid()->claimed_blocks(static_cast<int>(g));
            if (b > best) best = b;
            // The live gate: campaigning under the block gate is a defect
            // (the human RunForOffice path shares the same constant).
            if (!w->gangs()[g].human && w->politics().campaigning[g] &&
                b < gate)
                ++premature_campaigns;
            if (!w->gangs()[g].human && w->politics().campaigning[g]) {
                if (w->politics().race_phase == 0) ++stale_ai_flags;
                if (election_slot(w->politics(), g) != 0) ++ai_entries;
            }
        }
        if (w->politics().race_active && !prev_race) ++races;
        prev_race = w->politics().race_active;
        best_final = best;
        if (w->week() == 10) blocks_w10 = best;
        if (w->week() == 14) blocks_w14 = best;
        if (w->week() == 20) blocks_w20 = best;
        if (crossed_week == 0 && best >= gate) crossed_week = w->week();
        if ((w->week() % 5) == 0)
            std::printf("  wk %u: best blocks %d%s\n", w->week(), best,
                        crossed_week ? " (gate crossed)" : "");
    }
    std::printf("  wk %u: best blocks %d, w10 %d, w14 %d, w20 %d, premature campaigns %d, "
                "gate crossed wk %u\n",
                w->week(), best_final, blocks_w10, blocks_w14, blocks_w20, premature_campaigns,
                crossed_week);
    EXPECT(w->week() >= 45 || w->outcome() != goc::core::Outcome::None);
    EXPECT_EQ(premature_campaigns, 0);
    // Pacing ranges (s5, s8; the user approved
    // chasing retail and pinning what the recode reaches). Put the rivals' attack
    // planner, the guard and the power share on what retail reads, and the curve here:
    //                          retail run 1 / 2 / 3     recode    gap
    //   crossing 100 blocks    week 4 / 4 / 4           week 3    1 week early
    //   best rival, week 5     141 / 141 / 144          152       +8 to +11
    //   best rival, week 10    197 / 172 / 227          183       inside
    //   best rival, week 14    195 / 157 / -            192       inside
    //   first Cease-fire at g0 week 13 / 13 / 13        week 13-14  0 to 1 week late (not re-read after 06e82ff6)
    //   idle human bankrupt    end of week 18 / 17 / 14 week 14   inside
    // Week 14 replaced the old week-17 pin: an idle game ends in week 14-16, as retail's run 3
    // did by week 14, so week 17 is never reached. The ranges are retail's +/-15 block and
    // +/-1 week run-to-run spread around the recode's value when each was pinned. Tighten
    // toward retail's column as those close; don't widen.
    // 2026-11-11, week 10 was re-pinned to 162..192 on the coordinator's ruling when
    // it read 177 at 560613b2. That reading (with week 5 at 137 and the crossing in week 4)
    // came from a fault of that commit, a driver set down where he could not walk from, which
    // stranded the rivals' collectors. With it fixed week 10 reads 183,
    // inside the range it had before, so 181..211 is back. Week 14 read 173 there, under its
    // range; the AI recruits' skill scale (06e82ff6) put it at 192, inside. No range moved.
    // 2026-11-13, re-centred on the coordinator's ruling at the same width (30):
    // week 10 181..211 (centre 196, set around its 183 reading)
    // and week 14 183..213 (centre 198, around S10's 192 after 06e82ff6) become 149..179
    // each. Retail now has a fourth run:  held 163-164 blocks for the
    // best rival (g2) at every rollover into counters 8-12, 164 into counter 10, so retail's
    // week-10 spread is 163-227 (C8 164, 197 / 172 / 227) and week 14 157-195. Both
    // readings went 150 / 150 to 164 / 164 with Consolidate 0x4B0C40 / 0x607530 (3cc28854,
    // retail-read), inside those spreads; the readings are taken at a week's first tick,
    // C8's "into counter" point.
    // 2026-11-16, (on main's ruling): the three ranges above, crossing weeks
    // 2..4 and best rival weeks 10 / 14 149..179, unchanged, are held on the median of 9
    // RNG streams by q1_idle_scene1_pacing_median_of_streams (test_lane_q1.cpp). This soak
    // is that test's stream 0; one game moves +/-15 blocks between streams (.2),
    // so it prints its reading and keeps the rules below.
    if (w->week() >= 45) {
        // Pacing: growth keeps compounding into the late game (the
        // documented 40+-week horizon needs a live curve, not a stall).
        EXPECT(blocks_w20 > 0);
        EXPECT(best_final > blocks_w20);
        // RE-PIN (was: "the leader crossed the gate, so the entry
        // machinery must have engaged"): retail task 50 also polls on entry
        // and declines a race it would trail at <= 4/5 of the leader — a
        // ~100-150-block AI polls ~15% against the NPC principals' ~40%,
        // so on stock Scene1 nobody stands (the seat-a-mayor arms are the
        // authored high-claims / two-candidate vehicles). What stays
        // pinned: no AI flag outside a race (task 50 clears it at phase 0).
        EXPECT_EQ(stale_ai_flags, 0);
        std::printf("  AI entries %d, races seen %d\n", ai_entries, races);
    }
}

// (14): the mayor crackdown loop — violence writes the
// mayor org's per-gang anger channel (the 0x4DE430 cascade's officials'
// arms), donations relieve it x0.95 (0x4CE3A0), and the police beat
// allocation scales with the channel sum (0x4C3190
// committed*(sum/4+355)/1320). The mayor's own channels do NOT
// age (0x4C32F0 pinned — the weekly drags officials/precincts toward the
// mayor instead); anger PERSISTS until an event relieves it.
// RE-PINNED leg 1 (it pinned a DETONATION writer scaling mayor +
// police anger toward the perp by the repair bill): the detonation books no
// anger at all; the executor's cascade does - at the bomb's a2 = 400 a
// keeper victim angers both officials by 4*400/100 = 16 toward every gang
// CLAIMING the struck block (not the perp). The per-class arms are pinned
// by violence_cascade_officials_arms_ord7.
GOC_TEST(politics_mayor_crackdown_channels) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);

    // Fresh scene: calm City Hall.
    for (int g = 0; g < 4; ++g)
        EXPECT_EQ(static_cast<int>(w->mayor_sentiment().hostility[
                      static_cast<std::size_t>(g)]),
                  0);

    // 1. The anger writer: the blast itself books none; the bomb executor's
    // cascade (a2 = 400) books it toward the gangs claiming the block.
    goc::core::Cell* target = nullptr;
    {
        auto& cells =
            const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
        for (auto& c : cells) {
            if (!c.is_business() || c.master_col != 0xFFFF ||
                c.master_row != 0xFFFF || c.works_weeks > 0)
                continue;
            if (c.biz_kind == 0x80 ||
                c.biz_kind >= w->econ_state()->records.size())
                continue;
            c.biz_profit = 500;   // a healthy till: a non-zero repair bill
            target = &c;
            break;
        }
    }
    EXPECT(target != nullptr);
    if (!target) return;
    // A perp from gang 1 (any live member).
    std::uint32_t perp1 = 0;
    {
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == goc::core::EntityKind::Person &&
                all[i].alive && all[i].gang == 1) {
                perp1 = static_cast<std::uint32_t>(i) + 1;
                break;
            }
    }
    EXPECT(perp1 != 0);
    if (!perp1) return;
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w->grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w->entities());
    fc.econ = const_cast<goc::data::EconState*>(w->econ_state());
    fc.economy = w->economy();
    fc.justice = &w->justice();
    fc.mayor = &w->mayor_sentiment();
    goc::core::DefaultRng rng(1234);
    const std::int16_t dept0 = w->justice().dept_favor()[1];
    const std::int16_t dept2 = w->justice().dept_favor()[2];
    w->fire().cell_violence_event(fc, target->fine_col, target->fine_row,
                                  /*bomb*/ 1, perp1, rng);
    EXPECT_EQ(static_cast<int>(w->mayor_sentiment().hostility[1]), 0);
    EXPECT_EQ(w->justice().dept_favor()[1], dept0);
    // The bomb exec's cascade on a keeper victim: gang 2 claims the block,
    // gang 1 (the perp) does not.
    auto* claims = const_cast<goc::core::CityGrid&>(*w->grid())
                       .block_claims_mutable(target->fine_col / 5u,
                                             target->fine_row / 5u);
    EXPECT(claims != nullptr);
    if (!claims) return;
    *claims = {0, 0, 1, 0};
    goc::core::FireSystem::CascadeVictim keeper;
    keeper.cls = 15;
    keeper.fine_col = target->fine_col;
    keeper.fine_row = target->fine_row;
    keeper.keeper = target;
    goc::core::FireSystem::violence_cascade(fc, /*perp*/ 1, 400, keeper, true);
    const int anger = w->mayor_sentiment().hostility[2];
    std::printf("  bomb cascade: mayor hostility[2] %d, dept favor[2] %d -> "
                "%d\n",
                anger, dept2, w->justice().dept_favor()[2]);
    EXPECT_EQ(anger, 16);
    EXPECT_EQ(w->justice().dept_favor()[2], dept2 + 16);
    // The perp's own gang and the unclaimed gangs untouched.
    EXPECT_EQ(static_cast<int>(w->mayor_sentiment().hostility[1]), 0);
    EXPECT_EQ(w->justice().dept_favor()[1], dept0);
    EXPECT_EQ(static_cast<int>(w->mayor_sentiment().hostility[0]), 0);

    // 2. NO weekly aging — the mayor's anger PERSISTS across the
    // rollover (0x4C32F0 never touches the mayor's own +0x18 channels;
    // relief is event-driven: donations x0.95, the mayor bribe /2).
    // The factory roll 0x4C2FD0 lands on the first running tick; run it first.
    w->advance(0.0);
    w->mayor_sentiment().hostility[2] = 160;
    // Set-up only: g2's week is kept out of the step, so the subject (no
    // weekly aging) is measured alone. Its opening plan holds task 58's Kill on
    // its own accountant at its HQ (0x73ED70), whose debrief on
    // the surviving target (0x49B700 case 0x1A -> 0x4D79E0, a2 = 50) runs the
    // cascade's claims arm (@0x4DE734..0x4DE790): +4 * 50 / 100 = 2 to every gang
    // claiming the block, g2 among them.
    // The week's orders wait in the musters' captured lists, so those go too (the
    // MeetingSystem has no per-gang clear: every gang's musters are dropped).
    for (std::size_t i = 0; i < w->entities().all().size(); ++i)
        if (w->entities().all()[i].gang == 2) w->orders().clear(i);
    w->meetings().clear();
    step_week(*w);
    const int held = w->mayor_sentiment().hostility[2];
    std::printf("  weekly persistence: 160 -> %d\n", held);
    EXPECT_EQ(held, 160);

    // 3. The beat scale: saturated hostility allocates MORE street beats
    // than a calm mayor (committed*(sum/4+355)/1320 across the swing).
    // Fresh identical worlds — the former pass consumes the constable
    // pool, so back-to-back runs on one world are not comparable.
    auto wa = scene1();
    auto wb = scene1();
    EXPECT(wa.has_value() && wb.has_value());
    if (!wa || !wb) return;
    // Zero-tick advance: re-anchor the moved Worlds' system pointers.
    wa->advance(0.0);
    wb->advance(0.0);
    wa->debug_run_police_upkeep();   // calm channels (fresh scene)
    for (int g = 0; g < 4; ++g)
        wb->mayor_sentiment().hostility[static_cast<std::size_t>(g)] = 255;
    wb->debug_run_police_upkeep();
    const int budget_calm = wa->debug_last_patrol_budget();
    const int budget_hot = wb->debug_last_patrol_budget();
    std::printf("  patrol budget calm %d vs hot %d (patrol roster %d/%d)\n",
                budget_calm, budget_hot, wa->police_roster_counts().patrol,
                wb->police_roster_counts().patrol);
    EXPECT(budget_calm > 0);
    // Full-hostility swing: (255*4/4+355)/1320 vs 355/1320 — the mayor's
    // anger nearly triples the committed-beat coverage (>= reads the floor
    // clamp when the reserve pool is authored-thin on the scene).
    EXPECT(budget_hot >= budget_calm);
    if (budget_calm > 2)   // above the floor: the scale must bite
        EXPECT(budget_hot > budget_calm);
}

// The Teamsters campaign weight (0/1/3) and
// the NPC-principal election race — two officials from the judges pool
// stand every race, City Hall stays NPC when no gang out-polls them, a
// seated official's death calls a snap election.
GOC_TEST(politics_election_race_npc_principals_and_weight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }

    // --- The weight ladder (Gang_ElectionCampaignWeight 0x4BD890) -----------
    EXPECT_EQ(w->election_campaign_weight(human), 0);   // no Teamsters
    goc::core::Cell* host = nullptr;
    {
        auto& cells =
            const_cast<goc::core::CityGrid&>(*w->grid()).cells_mutable();
        for (auto& c : cells) {
            if (!c.is_business() || c.master_col != 0xFFFF ||
                c.master_row != 0xFFFF || c.premises)
                continue;
            goc::core::CellPremises p;
            p.ill_type = 13;   // Teamsters
            p.owner_gang = static_cast<std::int8_t>(human);
            p.tile_col = c.fine_col;
            p.tile_row = c.fine_row;
            c.premises = p;
            host = &c;
            break;
        }
    }
    EXPECT(host != nullptr);
    if (!host) return;
    EXPECT_EQ(w->election_campaign_weight(human), 1);   // any racket
    const std::uint8_t kind0 = host->biz_kind;
    host->biz_kind = 113;   // Trade Union legal kind (Economics row 163)
    EXPECT_EQ(w->election_campaign_weight(human), 3);   // union-fronted
    host->biz_kind = kind0;

    // --- Race begin at the term end + NPC principals ------------------------
    // RE-PIN (was: debug_set_week(19) -> the old week%26 == 20
    // window, both principals drawn officials): the race opens when the
    // mayor org's counter passes 21, and principal A is the incumbent ORG
    // record itself (0x4BCD00: city[169]+72 while it lives) — only B is a
    // drawn official.
    step_week(*w);   // one rollover: the officials pool replenishes (step 23)
    auto& pol = w->politics();
    pol.mayor_counter = 21;
    step_week(*w);   // the race opens
    EXPECT(pol.race_active);
    EXPECT(!pol.race_by_death);
    EXPECT(pol.principal_a_is_mayor);
    EXPECT(pol.principal_b_index1 != 0);
    if (pol.principal_b_index1 == 0) return;
    EXPECT_EQ(static_cast<int>(
                  w->entities().all()[pol.principal_b_index1 - 1].raw_tag),
              21);

    // --- Election day, nobody campaigning (count 2 -> 0x4BC1D0) -------------
    // An angry City Hall (resistance 255 toward every gang) loses the
    // two-way split to the challenger, who is seated.
    for (std::size_t g = 0; g < 4; ++g) w->mayor_sentiment().hostility[g] = 255;
    const std::uint32_t challenger = pol.principal_b_index1;
    while (pol.race_phase != 6 && w->outcome() == goc::core::Outcome::None)
        step_week(*w);
    EXPECT(!pol.race_active);
    EXPECT_EQ(pol.mayor_gang, -1);
    EXPECT_EQ(pol.mayor_person_index1, challenger);
    std::printf("  NPC mayor seated: entity #%u\n", pol.mayor_person_index1);
    step_week(*w);   // phase 7: the record resets
    EXPECT_EQ(static_cast<int>(pol.race_phase), 0);

    // --- The seated mayor dies: a snap election is called -------------------
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        all[pol.mayor_person_index1 - 1].alive = false;
    }
    step_week(*w);
    EXPECT(pol.race_active);
    EXPECT(pol.race_by_death);
    EXPECT_EQ(static_cast<int>(pol.mayor_person_index1), 0);
    EXPECT(!pol.mayor_org);                    // 0x4C3280: city[169] = 0
    EXPECT(!pol.principal_a_is_mayor);         // both slots are officials
    EXPECT(pol.principal_a_index1 != 0 && pol.principal_b_index1 != 0);
}

// + RE-PIN (was: "a campaign without a Teamsters racket
// cannot win" — the retired weight-multiplies-score cliff — and "election
// day clears the race"). A stock-territory campaigner loses to the NPC
// principals because its 0x4BDA70 support is a few dozen blocks against
// the >= 500-block civic pool, not because of its weight; the incumbent
// org holds and the human's campaign fails WITHOUT the LoseElection latch
// (outcome 12 keys on a rival GANG in City Hall). The
// race machine never clears a gang's +1227 flag (0x4BD310 phase 7 resets
// only the record): the human stays "campaigning" (and keeps paying the
// 0x6CFB30 upkeep) until it withdraws or goes broke.
GOC_TEST(politics_stock_territory_campaign_loses_to_the_machine) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::size_t human = human_gang(*w);
    w->debug_set_gang_cash(human, 500000);
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (g != human) w->debug_set_gang_cash(g, 200000);
    // Just past the 100-block entry gate.
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    int have = grid->claimed_blocks(static_cast<int>(human));
    for (std::uint32_t br = 0; br < grid->height() && have < 100; ++br)
        for (std::uint32_t bc = 0; bc < grid->width() && have < 100; ++bc) {
            auto* cl = grid->block_claims_mutable(bc, br);
            bool taken = false;
            for (int k = 0; k < 4; ++k)
                if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
            if (!taken) { (*cl)[human] = 1; ++have; }
        }
    auto& pol = w->politics();
    pol.mayor_counter = 21;
    step_week(*w);   // the race opens
    EXPECT(w->politics_run_for_office(human));
    EXPECT_EQ(w->election_campaign_weight(human), 0);
    while (pol.race_phase != 6 && w->outcome() == goc::core::Outcome::None)
        step_week(*w);
    std::printf("  day tallies %d/%d/%d\n", pol.tallies[0], pol.tallies[1],
                pol.tallies[2]);
    EXPECT(pol.tallies[2] < pol.tallies[0] && pol.tallies[2] < pol.tallies[1]);
    EXPECT_EQ(pol.mayor_gang, -1);             // the machine holds
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::None));   // no LoseElection
    step_week(*w);                             // phase 7
    EXPECT_EQ(static_cast<int>(pol.race_phase), 0);
    EXPECT(pol.campaigning[human]);            // +1227 survives the race
}

// (16b): soup kitchens — the one purchasable charity
// sub-kind (classifier 0), priced (band+15)*SetupCost/15, then a pure
// weekly running-cost sink "through the model".
GOC_TEST(politics_soup_kitchen_buy_and_weekly_sink) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->economy()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    w->debug_set_gang_cash(human, 50000);

    // Fabricate a scenario-style charity pair: a single-cell kitchen (the
    // classifier's footprint arm) and a two-cell church compound.
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    goc::core::Cell* kitchen = nullptr;
    goc::core::Cell* church = nullptr;
    goc::core::Cell* church_part = nullptr;
    for (auto& c : grid.cells_mutable()) {
        if (c.cls != goc::core::CellClass::Lot) continue;
        if (!kitchen) { kitchen = &c; continue; }
        if (!church) { church = &c; continue; }
        // The church part must be 4-adjacent to the church master.
        const bool adj =
            (std::abs(static_cast<int>(c.fine_col) - church->fine_col) +
             std::abs(static_cast<int>(c.fine_row) - church->fine_row)) == 1;
        if (adj) { church_part = &c; break; }
    }
    if (!kitchen || !church) { std::printf("  (no lots - skip)\n"); return; }
    kitchen->type = 7;
    kitchen->kind_code = 7;
    kitchen->cls = goc::core::CellClass::Variant7;
    kitchen->land_value = 58;   // band 3
    kitchen->vacant = false;   // a fresh charity object (0x523FD0 clears +0x28 bit 4)
    EXPECT_EQ(grid.charity_subkind(kitchen->fine_col, kitchen->fine_row), 0);
    // VACANT-B (2): the Buy exec's phase-1 test 0x609F40 (0x4CC470 @0x4CC587).
    // The kitchen is built on a Scene1 Lot, a block centre and not a type-2 office, so the
    // centre arm (L144-L179) takes it only through an inner-ring cell that the gang runs
    // (vt+0x58) or protects (vt+0x60) and that passes 0x609CF0; with none it returns 0 and
    // the order ends. The human protects the ring building (the racket word +0x30 sits on
    // its master; a part forwards vt+0x58 / vt+0x60 to +0x6C: 0x6B7AB0 / 0x6B7AD0). The
    // door test is World::debug_site_has_door (0x609CF0 with no draw: the centre arm's own
    // test on the held cell), which re-anchors the CivilianDirector's grid first; scene1()
    // returns a moved World whose systems point at the old grid until its first tick
    // (World::reanchor_systems).
    goc::core::Cell* held = nullptr;
    for (int v = 1; v < 4 && !held; ++v)
        for (int i = 1; i < 4 && !held; ++i) {
            if (v == 2 && i == 2) continue;
            goc::core::Cell* rc = grid.at_mutable(
                static_cast<std::uint32_t>(kitchen->fine_col / 5 * 5 + i),
                static_cast<std::uint32_t>(kitchen->fine_row / 5 * 5 + v));
            if (rc && rc->master_col == 0xFFFF && rc->master_row == 0xFFFF &&
                (rc->type == 3 || rc->type == 9) && rc->runner_gang < 0 &&
                rc->racket_gang < 0 &&
                w->debug_site_has_door(rc->fine_col, rc->fine_row))
                held = rc;
        }
    EXPECT(held != nullptr);
    if (!held) return;
    held->racket_gang = static_cast<std::int8_t>(human);
    church->type = 7;
    church->cls = goc::core::CellClass::Variant7;
    church->vacant = false;    // 0x523FD0 clears +0x28 bit 4
    if (church_part) {
        church_part->type = 7;
        church_part->cls = goc::core::CellClass::Variant7;
        church_part->master_col = church->fine_col;
        church_part->master_row = church->fine_row;
        EXPECT_EQ(grid.charity_subkind(church->fine_col, church->fine_row),
                  1);
        EXPECT_EQ(grid.charity_subkind(church_part->fine_col,
                                       church_part->fine_row),
                  1);
    }

    // The quote: (band+15) * SetupCost(100) / 15 at band 3 = $120.
    const int quote =
        w->economy()->quote_order_money(7, 0, kitchen->land_value);
    EXPECT_EQ(quote, (3 + 15) * 100 / 15);

    // Buy through the executor: a human member standing at the door.
    std::size_t buyer = SIZE_MAX;
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(human)) continue;
            e.fine_col = kitchen->fine_col;
            e.fine_row = kitchen->fine_row;
            buyer = i;
            break;
        }
    }
    EXPECT(buyer != SIZE_MAX);
    if (buyer == SIZE_MAX) return;
    const std::int64_t cash0 = w->gangs()[human].cash;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::BuyPremises;
    o.dest_col = kitchen->fine_col;
    o.dest_row = kitchen->fine_row;
    w->orders().clear(buyer);
    w->orders().assign(buyer, o);
    // HUMAN-BUY-SETTLE: the buyer stands posted at phase 4 (0x4CC470 @0x4CC7D2 /
    // @0x4CC8A4) until the rollover's report settles him (0x4C7DE0 case 6 @0x4C7EDB ->
    // 0x4CC8F0); the walk stops at the post and the settle runs.
    const auto posted = [&] {
        const goc::core::Order* cur = w->orders().queue(buyer)->current();
        return cur && cur->phase() == 4;
    };
    for (int t = 0; t < 200 && kitchen->runner_gang < 0 && !posted(); ++t) w->advance(0.002);
    w->debug_settle_week_buys();
    EXPECT_EQ(static_cast<int>(kitchen->runner_gang),
              static_cast<int>(human));
    EXPECT_EQ(static_cast<long long>(cash0 - w->gangs()[human].cash),
              static_cast<long long>(quote));

    // Churches refuse the buy (classifier != 0).
    if (church_part) {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        all[buyer].fine_col = church->fine_col;
        all[buyer].fine_row = church->fine_row;
        goc::core::Order oc;
        oc.kind = goc::core::OrderKind::BuyPremises;
        oc.dest_col = church->fine_col;
        oc.dest_row = church->fine_row;
        w->orders().clear(buyer);
        w->orders().assign(buyer, oc);
        for (int t = 0; t < 100; ++t) w->advance(0.002);
        EXPECT_EQ(static_cast<int>(church->runner_gang), -1);
    }

    // Weekly: the owned kitchen books its running cost as a pure sink.
    const int wk_cost = w->economy()->charity_weekly_cost(
        0, kitchen->land_value);
    std::printf("  kitchen quote $%d, weekly cost $%d\n", quote, wk_cost);
    EXPECT(wk_cost >= 0);
    const std::int64_t before = w->gangs()[human].cash;
    const auto led_before = w->gangs()[human].ledger.legal_income;
    (void)led_before;
    step_week(*w);
    // The week moves lots of money; assert through the ledger lane the
    // sink books into (legal_income counts the -cost) — the kitchen cost
    // appears in the last-week report's running costs.
    (void)before;
    EXPECT(w->last_week().running_costs >= wk_cost);
}

// (wave 12): the player politics verbs — Go Straight's
// retail gates, Run for Office entry, Evade Tax / Audit, Employ Police,
// named bribes, and the snitch info buy.
GOC_TEST(politics_player_verbs_gates_and_effects) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }

    // --- Go Straight gates (82) ---------------------------------------
    w->debug_set_gang_cash(human, 1000);
    EXPECT(w->go_straight_blocker(human) != nullptr);   // broke: blocked
    w->debug_set_gang_cash(human, 300000);
    // Scene1's human gang retains a lawyer (sections 6-9 authored) — if
    // not, the blocker names it; either way the API stays truthful.
    const char* blocker = w->go_straight_blocker(human);
    std::printf("  go-straight blocker: %s\n", blocker ? blocker : "(none)");
    if (blocker == nullptr) {
        EXPECT(w->politics_go_straight(human));
        EXPECT(w->politics().straight[human]);
        w->politics_resume_crime(human);
        EXPECT(!w->politics().straight[human]);
    }

    // --- Run for Office gates ------------------------------------------------
    // Scene1 week 0: nobody holds 100 blocks — blocked.
    EXPECT(w->run_for_office_blocker(human) != nullptr);

    // --- Evade Tax + Audit ----------------------------------------------------
    w->politics_set_evade_tax(human, true);
    EXPECT(w->politics().tax_evading[human]);
    w->politics().tax_due[human] = 5000;
    const std::int64_t cash0 = w->gangs()[human].cash;
    EXPECT(w->audit_available(human));
    EXPECT(w->politics_audit(human));
    EXPECT_EQ(static_cast<long long>(w->politics().tax_due[human]), 0ll);
    EXPECT_EQ(static_cast<long long>(cash0 - w->gangs()[human].cash), 5000ll);
    EXPECT(!w->audit_available(human));   // one audit per week
    EXPECT(!w->politics_audit(human));
    w->politics_set_evade_tax(human, false);

    // --- Employ Police ---------------------------------------------------------
    // re-pin: retail's Employ Police puts a named officer on the
    // retained lawyer's payroll (0x75D3B0, weekly fee (resistance >> 1) + 50,
    // nothing up front); no member's wanted flag is touched (the old pin
    // encoded the invented wanted-clear). The gang needs its lawyer.
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        std::size_t marked = SIZE_MAX, law = SIZE_MAX;
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.alive ||
                e.gang != static_cast<int>(human) || e.raw_tag == 31)
                continue;
            if (marked == SIZE_MAX) { marked = i; e.wanted = true; continue; }
            if (law == SIZE_MAX) law = i;
        }
        EXPECT(law != SIZE_MAX);
        if (law == SIZE_MAX) return;
        EXPECT(!w->employ_police(human) ||
               w->gangs()[human].attorney_index1 != 0);   // no lawyer: refused
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
        all[law].raw_tag = 27;
        gangs[human].attorney_index1 = static_cast<std::uint32_t>(law) + 1;
        const std::int64_t cash_ep = w->gangs()[human].cash;
        const int quote = w->employ_police_quote(human);
        EXPECT(quote > 0);
        EXPECT(w->employ_police(human));
        EXPECT(w->politics().employed_police[human] >= 1);
        EXPECT_EQ(w->gangs()[human].cash, cash_ep);
        EXPECT(all[marked].wanted);
    }

    // --- Named bribes: mayor anger relief --------------------------------------
    w->mayor_sentiment().hostility[human] = 200;
    const int mq = w->bribe_official_quote(
        human, goc::core::World::BribeTarget::Mayor);
    EXPECT(mq >= 10000);
    EXPECT(w->bribe_official(human, goc::core::World::BribeTarget::Mayor));
    EXPECT_EQ(static_cast<int>(w->mayor_sentiment().hostility[human]), 100);

    // --- Snitch buy (wave-13 Q3: the count machine) -----------------------------
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    const auto count_unknown = [&]() {
        int u = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == static_cast<int>(rival) &&
                !e.identity_known_to(static_cast<int>(human)))
                ++u;
        return u;
    };
    const int q = w->snitch_quality(human);
    EXPECT(q >= 1 && q <= 3);
    const int u0 = count_unknown();
    const int sq = w->snitch_quote(human, rival);
    std::printf("  snitch quote vs gang %zu: $%d (quality %d, %d unknown)\n",
                rival, sq, q, u0);
    EXPECT(sq >= 0);
    EXPECT(w->snitch_available(human));
    const int named = w->snitch_buy(human, rival);
    // The 0x6317B0 count formula decides the batch (0 = reveal all).
    const int cf = u0 > 8 ? q : (u0 >= 4 && u0 <= 7) ? (q >> 1) : 0;
    EXPECT_EQ(named, cf == 0 ? u0 : std::min(cf, u0));
    EXPECT(!w->snitch_available(human));            // one per week
    EXPECT_EQ(w->snitch_buy(human, rival), -1);     // refused
    // Weekly buys drain the roster to fully known (the <4 tail rides the
    // free reveal-all arm).
    int guard = 0;
    while (count_unknown() > 0 && ++guard < 24 &&
           w->gangs()[rival].active) {   // elimination ends the market
        step_week(*w);
        EXPECT(w->snitch_available(human));         // the stamp rolls over
        if (!w->gangs()[rival].active) break;
        EXPECT(w->snitch_buy(human, rival) >= 0);
    }
    if (guard == 0) step_week(*w);   // small roster: still roll the stamps
    if (w->gangs()[rival].active) {
        EXPECT_EQ(count_unknown(), 0);
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == static_cast<int>(rival))
                EXPECT(e.identity_known_to(static_cast<int>(human)));
    } else {
        std::printf("  (rival eliminated at week %u - drain leg ended)\n",
                    w->week());
    }
    EXPECT(w->audit_available(human));
}

// Q3 — the retail snitch count machine pinned band by band
// (0x6317B0 exact, incl. the shipped ==8 quirk): a full pool (>8 unknown)
// names `quality` per buy; 4..7 names quality>>1 (0 -> reveal-all); <4 and
// EXACTLY 8 land in the 0 branch = reveal ALL, and the 0x632940 price base
// is 0 there — the dregs come free.
GOC_TEST(politics_snitch_count_machine_bands) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    w->debug_set_gang_cash(human, 100000);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << human);
    // Trim the unknown pool to exactly K members (mark the rest known).
    const auto set_unknown_pool = [&](int k) {
        int kept = 0;
        for (auto& e : all) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(rival)) continue;
            if (kept < k) {
                e.identity_known_mask &= static_cast<std::uint8_t>(~bit);
                ++kept;
            } else {
                e.identity_known_mask |= bit;
            }
        }
        return kept;
    };
    const int q = w->snitch_quality(human);
    EXPECT(q >= 1 && q <= 3);

    // Band 4..7: count = quality>>1 (0 -> reveal-all).
    if (set_unknown_pool(5) == 5) {
        const int exp = (q >> 1) == 0 ? 5 : (q >> 1);
        EXPECT_EQ(w->snitch_buy(human, rival), exp);
        if ((q >> 1) == 0)
            EXPECT_EQ(w->snitch_quote(human, rival), 0);   // free arm
        step_week(*w);
    }
    // Band <4: count 0 -> price 0, reveal ALL.
    if (set_unknown_pool(2) == 2) {
        EXPECT_EQ(w->snitch_quote(human, rival), 0);
        EXPECT_EQ(w->snitch_buy(human, rival), 2);
        step_week(*w);
    }
    // The ==8 quirk: the shipped bytes drop 8 into the 0 branch too.
    if (set_unknown_pool(8) == 8) {
        EXPECT_EQ(w->snitch_quote(human, rival), 0);
        EXPECT_EQ(w->snitch_buy(human, rival), 8);
        step_week(*w);
    }
    // Band >8: count = quality, priced from the first `quality` members.
    if (set_unknown_pool(9) == 9) {
        const int quote = w->snitch_quote(human, rival);
        EXPECT(quote > 0);   // q>=1 members at modeled skills price > 0
        EXPECT_EQ(w->snitch_buy(human, rival), q);
    } else {
        std::printf("  (rival roster < 9 - the >8 band leg skipped)\n");
    }
    std::printf("  bands verified at quality %d\n", q);
}

// The specialist hire market + replace semantics; the
// prisoner-choice layer over kidnap custody.
GOC_TEST(politics_specialist_hire_and_prisoner_actions) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    w->debug_set_gang_cash(human, 50000);

    // --- Specialist hire (through the register; the rolled
    // pool and its two "both rows appear" checks are retired with it) ---------
    // Hire the accountant candidate; the gang slot fills.
    const std::uint32_t acc0 = w->gangs()[human].accountant_index1;
    EXPECT(goctest::hire_test_man(*w, 26) != SIZE_MAX);
    const std::uint32_t acc1 = w->gangs()[human].accountant_index1;
    EXPECT(acc1 != 0);
    EXPECT(acc1 != acc0);
    EXPECT_EQ(static_cast<int>(w->entities().all()[acc1 - 1].raw_tag), 26);
    // Recruiting a second sacks the first.
    {
        EXPECT(goctest::hire_test_man(*w, 26) != SIZE_MAX);
        const std::uint32_t acc2 = w->gangs()[human].accountant_index1;
        EXPECT(acc2 != 0 && acc2 != acc1);
        EXPECT_EQ(w->entities().all()[acc1 - 1].gang, -1);   // sacked
    }

    // --- Prisoner actions ------------------------------------------------------
    // Fabricate a held rival captive (the kidnap escort-controller state).
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    std::uint32_t captor1 = 0, captive1 = 0;
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (!captor1 && e.gang == static_cast<int>(human)) {
                e.intimidation = 255;   // the interrogation gate passes
                captor1 = static_cast<std::uint32_t>(i) + 1;
            } else if (!captive1 && e.gang == static_cast<int>(rival)) {
                e.arrested = true;
                e.loyalty = 128;
                captive1 = static_cast<std::uint32_t>(i) + 1;
            }
            if (captor1 && captive1) break;
        }
    }
    EXPECT(captor1 && captive1);
    if (!captor1 || !captive1) return;
    // NOTE: the live order-tick sweeps fabricated abductions (no captor
    // Kidnap order), so the prisoner legs drive the weekly knowledge pass
    // directly — the same resolution path the rollover runs.
    {
        goc::core::Abduction ab;
        ab.captor_index1 = captor1;
        ab.captive_index1 = captive1;
        // What he can tell is drawn with the record (0x4A6C60), from his
        // +0x9D. A tag-31 of long service, so the draw takes names.
        auto& mut = const_cast<goc::core::EntityStore&>(w->entities());
        auto& cap = mut.all_mutable()[captive1 - 1];
        cap.raw_tag = 31;
        cap.age_base = 40;
        w->orders().draw_prisoner_told(ab, mut);
        w->orders().abductions_mutable().push_back(ab);
    }
    // Every record is evaluated weekly, the human gang's too (0x6CFB30
    // L698-699 has no split), and 743 reads what he said (0x4AFAD0).
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerInterrogate, human));
    EXPECT(!w->orders().abductions()[0].read);   // not talked yet: nothing happens
    w->debug_run_weekly_knowledge();
    EXPECT_EQ(w->orders().abductions().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].weeks_held), 1);
    EXPECT(w->orders().abductions()[0].talked);
    EXPECT(!w->orders().abductions()[0].told_persons.empty());
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerInterrogate, human));
    EXPECT(w->orders().abductions()[0].read);
    for (const std::uint32_t p1 : w->orders().abductions()[0].told_persons)
        EXPECT((w->entities().all()[p1 - 1].identity_known_mask & (1u << human)) != 0);
    // Release: at once (0x4A7CD0); the card reads "(Released)" until the rollover.
    const std::uint8_t host0 =
        w->gangs()[rival].hostility[human];
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerRelease, human));
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].status), 1);
    EXPECT(!w->entities().all()[captive1 - 1].arrested);
    EXPECT(w->entities().all()[captive1 - 1].alive);
    EXPECT(!w->set_prisoner_action(0, goc::core::kPrisonerKill, human));   // closed
    w->debug_run_weekly_knowledge();
    EXPECT_EQ(w->orders().abductions().size(), std::size_t{0});
    // Kill path: fabricate another captive and murder him, at once — hostility
    // lands (0x4A7D90: +64, floor 106).
    std::uint32_t captive2 = 0;
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (static_cast<std::uint32_t>(i) + 1 == captive1) continue;
            if (e.gang == static_cast<int>(rival)) {
                e.arrested = true;
                captive2 = static_cast<std::uint32_t>(i) + 1;
                break;
            }
        }
    }
    if (captive2) {
        goc::core::Abduction ab;
        ab.captor_index1 = captor1;
        ab.captive_index1 = captive2;
        w->orders().abductions_mutable().push_back(ab);
        EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerKill, human));
        EXPECT(!w->entities().all()[captive2 - 1].alive);
        EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].status), 2);
        EXPECT(w->gangs()[rival].hostility[human] >=
               std::max<int>(host0, 106));
    }
}

// Assault applies at once (0x682980 -> 0x4A7D00). The tabs' best Fists
// comes off his loyalty and the beating adds (4 * fists - wits) / 32 + 8. Under 16
// it runs the 0x4A7A10 test, which he may now fail to resist; at 16 he dies (+64,
// state 2). Each pin below is one step of that arithmetic.
GOC_TEST(politics_prisoner_assault_choice) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { rival = g; break; }
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;

    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::uint32_t captor1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang == static_cast<int>(human)) {
            e.intimidation = 10;     // the 0x4A7A10 stand-in gate: 10 > loyalty / 4
            e.skills_aux[1] = 40;    // Fists +0xAD
            e.intelligence = 32;     // +0x80
            if (!captor1) captor1 = static_cast<std::uint32_t>(i) + 1;
        }
    }
    EXPECT(captor1 != 0);
    if (!captor1) return;
    std::uint32_t captive1 = 0;
    for (std::size_t i = 0; i < all.size() && !captive1; ++i) {
        auto& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang == static_cast<int>(rival) && e.raw_tag != 31) {
            e.arrested = true;
            e.loyalty = 250;
            captive1 = static_cast<std::uint32_t>(i) + 1;
        }
    }
    EXPECT(captive1 != 0);
    if (!captive1) return;
    goc::core::Abduction ab;
    ab.captor_index1 = captor1;
    ab.captive_index1 = captive1;
    w->orders().abductions_mutable().push_back(ab);

    const long long kills0 = w->telemetry().kills;
    const int host0 = w->gangs()[rival].hostility[human];
    // Blow 1: loyalty 250 - 40 = 210; progress (160 - 32) / 32 + 8 = 12; no death.
    // The gate 10 > 210 / 4 fails: he has not talked.
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerAssault, human));
    EXPECT_EQ(static_cast<int>(all[captive1 - 1].loyalty), 210);
    EXPECT_EQ(w->orders().abductions()[0].progress, 12);
    EXPECT(all[captive1 - 1].alive);
    EXPECT(!w->orders().abductions()[0].talked);
    // Blow 2: 12 + 12 = 24 >= 16: he dies, state 2, +64 on the book.
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerAssault, human));
    EXPECT(!all[captive1 - 1].alive);
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].status), 2);
    EXPECT_EQ(w->telemetry().kills - kills0, 1LL);
    EXPECT(static_cast<int>(w->gangs()[rival].hostility[human]) >= std::max<int>(host0, 106));
    // A closed record takes no more and goes at the rollover.
    EXPECT(!w->set_prisoner_action(0, goc::core::kPrisonerAssault, human));
    w->debug_run_weekly_knowledge();
    EXPECT(w->orders().abductions().empty());
}

// The weekly stat snapshot samples the seven retail
// graph series per gang (Power/Assets/Territory/Manpower/Loyalty/Crimes/
// Suspicion).
GOC_TEST(politics_weekstat_samples_graph_series) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(150);
    w->scheduler().set_speed_level(0);
    const std::size_t hist0 = w->history().size();
    step_week(*w);
    EXPECT(w->history().size() > hist0);
    const goc::core::WeekStat& s = w->history().back();
    const std::size_t n = w->gangs().size();
    EXPECT_EQ(s.gang_power.size(), n);
    EXPECT_EQ(s.gang_assets.size(), n);
    EXPECT_EQ(s.gang_territory.size(), n);
    EXPECT_EQ(s.gang_manpower.size(), n);
    EXPECT_EQ(s.gang_loyalty.size(), n);
    EXPECT_EQ(s.gang_crimes.size(), n);
    EXPECT_EQ(s.gang_suspicion.size(), n);
    std::size_t human = 0;
    for (std::size_t g = 0; g < n; ++g)
        if (w->gangs()[g].human) { human = g; break; }
    EXPECT(s.gang_manpower[human] > 0);
    EXPECT(s.gang_territory[human] > 0);
    EXPECT(s.gang_loyalty[human] > 0);
    EXPECT(s.gang_power[human] > 0);
}

GOC_TEST(politics_boss_killed_latch) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(100);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    // Kill the DESIGNATED human boss (the authored sections 6-9 leader —
    // scanning for any tag-31 would hit a section-15 field lieutenant first);
    // the weekly evaluation latches.
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::uint32_t b1 = w->designated_boss_index1(human);
    bool killed = false;
    if (b1 > 0 && b1 <= all.size()) {
        all[b1 - 1].alive = false;
        killed = true;
    }
    if (!killed) { std::printf("  (no human boss on this scene - skip)\n"); return; }
    step_week(*w);
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::LoseKilled));
}

// (0x4C32F0 / 0x4BCD00 / 0x4BD310): the race clock is the mayor
// org's record +0x70 counter — the scenario tail's authored u32 (0x44C4B0
// reads it into org+0xB8), +1 every week AFTER the race tick, > 21 -> 0 and
// ElectionRace_Begin. The race begins at phase 1 with the +4 repeat set
// (principal A = the mayor org, B = the first undrafted official, both
// flagged drafted), holds phase 1 one more week, steps 2..5, resolves on
// phase 6 (six rollovers after the begin) and resets on phase 7. An
// official beating the org replaces it: the new org's ctor 0x4C2E20 seeds
// the counter to 4 (then this week's +1). The seated official's death
// removes the org (0x4C3280): the running race drops its slot-1 org and
// tops up an official; no org -> no counter.
GOC_TEST(politics_law16_mayor_counter_and_six_phase_race) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    auto& pol = w->politics();
    std::printf("  Scene1 authored mayor counter %u (org %d)\n",
                w->scenario_extras().mayor_counter,
                w->scenario_extras().mayor_org ? 1 : 0);
    EXPECT(w->scenario_extras().mayor_org);
    EXPECT(pol.mayor_org);
    EXPECT_EQ(pol.mayor_counter,
              static_cast<std::int32_t>(w->scenario_extras().mayor_counter));
    EXPECT_EQ(static_cast<int>(pol.race_phase), 0);
    pol.mayor_counter = 20;
    step_week(*w);                               // 21: no race yet
    EXPECT_EQ(pol.mayor_counter, 21);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 0);
    step_week(*w);                               // 22 > 21: begin
    const std::uint32_t wk_begin = w->week();
    EXPECT_EQ(pol.mayor_counter, 0);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    EXPECT(pol.race_repeat);
    EXPECT(pol.race_active);
    EXPECT(pol.principal_a_is_mayor);
    EXPECT_EQ(pol.principal_a_index1, 0u);       // the unnamed authored org
    const std::uint32_t b1 = pol.principal_b_index1;
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    EXPECT_EQ(static_cast<int>(w->entities().all()[b1 - 1].raw_tag), 21);
    EXPECT(std::find(pol.drafted.begin(), pol.drafted.end(), b1) !=
           pol.drafted.end());
    step_week(*w);                               // the repeat week
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    EXPECT(!pol.race_repeat);
    for (int ph = 2; ph <= 5; ++ph) {
        step_week(*w);
        EXPECT_EQ(static_cast<int>(pol.race_phase), ph);
        EXPECT(pol.race_active);
    }
    EXPECT_EQ(pol.mayor_counter, 5);
    // The org's anger channels high -> its resistance high -> the two-way
    // split (no gang stands: count 2, 0x4BC1D0) hands the day to B.
    for (std::size_t g = 0; g < 4; ++g) w->mayor_sentiment().hostility[g] = 255;
    step_week(*w);                               // phase 6: election day
    EXPECT_EQ(w->week(), wk_begin + 6);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 6);
    EXPECT(!pol.race_active);
    std::printf("  day tallies A %d / B %d\n", pol.tallies[0], pol.tallies[1]);
    EXPECT(pol.tallies[1] > pol.tallies[0]);
    EXPECT_EQ(pol.tallies[0] + pol.tallies[1], 100);
    EXPECT_EQ(pol.mayor_person_index1, b1);      // the official is seated
    EXPECT_EQ(pol.mayor_counter, 5);             // new org: 4, then +1
    EXPECT_EQ(pol.mayor_gang, -1);
    step_week(*w);                               // phase 7: reset
    EXPECT_EQ(static_cast<int>(pol.race_phase), 0);
    EXPECT_EQ(pol.principal_b_index1, 0u);
    EXPECT_EQ(pol.mayor_counter, 6);
    // The next term-end race: slot 1 is the seated org (its person), slot 2
    // a FRESH official (the first one's drafted flag is sticky).
    pol.mayor_counter = 21;
    step_week(*w);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    EXPECT(pol.principal_a_is_mayor);
    EXPECT_EQ(pol.principal_a_index1, b1);
    EXPECT(pol.principal_b_index1 != 0 && pol.principal_b_index1 != b1);
    // The seated mayor dies mid-race: the org goes, slot 1 is re-drawn,
    // and the counter stops (no org).
    {
        auto& all =
            const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
        all[b1 - 1].alive = false;
    }
    step_week(*w);
    EXPECT(!pol.mayor_org);
    EXPECT_EQ(pol.mayor_person_index1, 0u);
    EXPECT(!pol.principal_a_is_mayor);
    EXPECT(pol.principal_a_index1 != 0 && pol.principal_a_index1 != b1);
    const std::int32_t frozen = pol.mayor_counter;
    step_week(*w);
    EXPECT_EQ(pol.mayor_counter, frozen);
}

// (0x760880 case 0x28 + the 0x75E0E0 execs + task 50 0x6AFA90): the
// player gate is race running (-9), then for a gang not yet standing phase
// <= 4 (-1), 100 blocks (-8) and cash >= the weekly cost LVsum/4 (-7) — no
// $1,000 fee, no "already mayor" refusal; the exec moves no money; the
// withdraw acts only on a standing gang. The AI enters only inside a race
// at phase <= 3 with a lawyer, and declines when it would trail the poll
// leader at <= 4/5; no race clears its +1227 flag.
GOC_TEST(politics_law9_run_for_office_and_task50_gates) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::size_t human = human_gang(*w);
    auto& pol = w->politics();
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const auto grow_to = [&](std::size_t g, int target) {
        int have = grid->claimed_blocks(static_cast<int>(g));
        for (std::uint32_t br = 0; br < grid->height() && have < target; ++br)
            for (std::uint32_t bc = 0; bc < grid->width() && have < target;
                 ++bc) {
                auto* cl = grid->block_claims_mutable(bc, br);
                bool taken = false;
                for (int k = 0; k < 4; ++k)
                    if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
                if (!taken) { (*cl)[g] = 1; ++have; }
            }
    };
    // (1) No race: -9.
    w->debug_set_gang_cash(human, 500000);
    grow_to(human, 99);
    EXPECT(std::string(w->run_for_office_blocker(human)) ==
           "No election is being held.");
    EXPECT(!w->politics_run_for_office(human));
    pol.mayor_counter = 21;
    step_week(*w);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    // (2) 99 blocks: -8; at 100 blocks, cash under the weekly cost: -7.
    EXPECT(std::string(w->run_for_office_blocker(human)) == "Needs 100 blocks.");
    grow_to(human, 100);
    w->debug_set_gang_cash(human, 10);
    EXPECT(std::string(w->run_for_office_blocker(human)) ==
           "Can't afford the campaign.");
    // (3) Cash covers it: entry, no fee, slot 3; a second order is a no-op.
    w->debug_set_gang_cash(human, 50000);
    EXPECT(w->run_for_office_blocker(human) == nullptr);
    EXPECT(w->politics_run_for_office(human));
    EXPECT_EQ(static_cast<long long>(w->gangs()[human].cash), 50000ll);
    EXPECT(pol.campaigning[human]);
    EXPECT_EQ(static_cast<int>(pol.race_extras[0]), static_cast<int>(human));
    EXPECT(w->politics_run_for_office(human));
    EXPECT_EQ(static_cast<int>(pol.race_extras[1]), -1);
    // (4) A gang not yet standing past phase 4: -1 (a standing one passes).
    pol.race_phase = 5;
    EXPECT(w->run_for_office_blocker(human) == nullptr);
    w->politics_withdraw_campaign(human);      // standing: withdraws
    EXPECT(!pol.campaigning[human]);
    EXPECT_EQ(static_cast<int>(pol.race_extras[0]), -1);
    EXPECT(std::string(w->run_for_office_blocker(human)) ==
           "Too late to enter this race.");
    // (5) Outside a race the withdraw is inert: the flag persists.
    pol.race_phase = 0;
    pol.campaigning[human] = true;
    w->politics_withdraw_campaign(human);
    EXPECT(pol.campaigning[human]);
    pol.campaigning[human] = false;
    // (6) The AI: gang 1 (authored lawyer) at 100 blocks trails the NPCs
    // far below 4/5 and declines; owning the city it enters; gang 3 (no
    // lawyer) never enters; a race-less week clears an AI flag.
    std::size_t ai = SIZE_MAX, nolaw = SIZE_MAX;
    for (std::size_t g = 0; g < 4; ++g) {
        if (g == human || !w->gangs()[g].active) continue;
        if (w->gangs()[g].attorney_index1 != 0 && ai == SIZE_MAX) ai = g;
        if (w->gangs()[g].attorney_index1 == 0 && nolaw == SIZE_MAX) nolaw = g;
    }
    EXPECT(ai != SIZE_MAX);
    if (ai == SIZE_MAX) return;
    pol.mayor_counter = 21;
    step_week(*w);                              // a fresh race
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    for (std::size_t g = 0; g < 4; ++g)
        if (g != human) w->debug_set_gang_cash(g, 200000);
    grow_to(ai, 100);
    if (nolaw != SIZE_MAX) grow_to(nolaw, 100);
    step_week(*w);
    EXPECT(!pol.campaigning[ai]);               // declined at the 4/5 poll
    EXPECT_EQ(election_slot(pol, ai), 0);
    if (nolaw != SIZE_MAX) EXPECT(!pol.campaigning[nolaw]);
    grow_claims_everywhere(*w, ai);
    step_week(*w);
    std::printf("  AI g%zu after owning the city: campaigning %d, tallies "
                "%d/%d/%d\n",
                ai, pol.campaigning[ai] ? 1 : 0, pol.tallies[0],
                pol.tallies[1], pol.tallies[2]);
    EXPECT(pol.campaigning[ai]);
    EXPECT(election_slot(pol, ai) != 0);
    if (nolaw != SIZE_MAX) EXPECT(!pol.campaigning[nolaw]);
    while (pol.race_phase != 0 && w->week() < 40) step_week(*w);
    step_week(*w);                              // a race-less AI week
    EXPECT(!pol.campaigning[ai]);
}

// (0x4BDA70, thunk 0x405B32): the per-gang support scorer over a
// one-block bitmap — the block's inner 3x3 occupiers' mean resistance
// (hostility - fear + 256) >> 1 decides: < 64 kept, 64..163 reluctant
// (trimmed to (164 - mean)% of the reluctant set), >= 164 dropped; the
// gang's OWN occupiers read with hostility zeroed; a block with no
// occupier counts (mean 0).
GOC_TEST(politics_law4_support_scorer_thresholds) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    const int W = static_cast<int>(grid.width());
    const int H = static_cast<int>(grid.height());
    // A block outside the one-business zones whose inner cells carry
    // business-master occupiers (and no premises); pick the first.
    int bx = -1, by = -1;
    std::vector<goc::core::Cell*> occ;
    for (int y = 0; y < H && bx < 0; ++y)
        for (int x = 0; x < W && bx < 0; ++x) {
            const int z = static_cast<int>(grid.block_zone(
                static_cast<std::size_t>(y * W + x)));
            if (z == 4 || z == 7 || z == 9 || (z >= 11 && z <= 14)) continue;
            std::vector<goc::core::Cell*> v;
            bool premises = false;
            for (int sy = 1; sy <= 3; ++sy)
                for (int sx = 1; sx <= 3; ++sx) {
                    auto* c = grid.at_mutable(
                        static_cast<std::uint32_t>(x * 5 + sx),
                        static_cast<std::uint32_t>(y * 5 + sy));
                    if (!c) continue;
                    if (c->premises) premises = true;
                    if ((c->type == 3 || c->type == 9) &&
                        c->master_col == 0xFFFF && c->occupied &&
                        c->runner_gang < 0)
                        v.push_back(c);
                }
            if (!premises && v.size() >= 2) { bx = x; by = y; occ = v; }
        }
    EXPECT(bx >= 0);
    if (bx < 0) return;
    std::vector<std::uint8_t> bm(static_cast<std::size_t>(W * H), 0);
    const auto one = [&]() {
        std::vector<std::uint8_t> b(static_cast<std::size_t>(W * H), 0);
        b[static_cast<std::size_t>(by * W + bx)] = 1;
        return b;
    };
    const auto stage = [&](int host, int fear) {
        for (auto* c : occ) {
            c->occ_hostility[1] = static_cast<std::uint8_t>(host);
            c->occ_fear[1] = static_cast<std::uint8_t>(fear);
        }
    };
    stage(0, 255);      // (0 - 255 + 256) >> 1 = 0: kept
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 1);
    stage(255, 0);      // 255: dropped
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 0);
    EXPECT_EQ(static_cast<int>(bm[static_cast<std::size_t>(by * W + bx)]), 0);
    stage(127, 0);      // 191 >= 164: dropped
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 0);
    stage(70, 0);       // 163: reluctant, (164 - 163) * 1 / 100 = 0 kept
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 0);
    stage(0, 128);      // 64: reluctant, (164 - 64) * 1 / 100 = 1 kept
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 1);
    stage(0, 129);      // 63: kept outright
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 1);
    // Own occupiers: a gang-1-run cell reads hostility 0 — 255/0 becomes
    // (0 - 0 + 256) >> 1 = 128 (reluctant, trimmed away on its own).
    stage(255, 0);
    for (auto* c : occ) c->runner_gang = 1;
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 0);
    for (auto* c : occ) c->occ_fear[1] = 255;   // (0 - 255 + 256) >> 1 = 0
    bm = one();
    EXPECT_EQ(w->election_support(1, bm), 1);
    // ... but the same cells read their hostility for another gang.
    for (auto* c : occ) {
        c->occ_hostility[2] = 255;
        c->occ_fear[2] = 0;
    }
    bm = one();
    EXPECT_EQ(w->election_support(2, bm), 0);
}

// (Ward_DistributeSupport 0x4BC3F0): the Teamsters weight only
// ALLOCATES the vacant industrial pool — it never multiplies a tally. A
// weight-0 campaigner holding most of the city out-polls the NPC
// principals (who split the >= 500 civic pool) and takes City Hall; a
// weight-3 (union-fronted) campaigner on stock territory polls a few
// percent and the incumbent org holds. Tallies are percentages summing to
// 100 in slot order (A, B, extras).
GOC_TEST(politics_law4_weight_allocates_never_multiplies) {
    using goc::core::Outcome;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int leg = 0; leg < 2; ++leg) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        w->set_ticks_per_week(200);
        w->scheduler().set_speed_level(0);
        goc::core::VictoryInfo v;
        v.type = 0;
        w->set_victory(v);
        const std::size_t human = human_gang(*w);
        w->debug_set_gang_cash(human, 500000);
        auto& pol = w->politics();
        if (leg == 0) {
            const int held = grow_claims_everywhere(*w, human);
            std::printf("  leg 0: human holds %d blocks, weight %d\n", held,
                        w->election_campaign_weight(human));
            EXPECT_EQ(w->election_campaign_weight(human), 0);
        } else {
            arm_teamsters(*w, human, true);
            EXPECT_EQ(w->election_campaign_weight(human), 3);
            // Enough blocks to stand (the entry gate), no more.
            auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
            int have = grid->claimed_blocks(static_cast<int>(human));
            for (std::uint32_t br = 0; br < grid->height() && have < 100; ++br)
                for (std::uint32_t bc = 0; bc < grid->width() && have < 100;
                     ++bc) {
                    auto* cl = grid->block_claims_mutable(bc, br);
                    bool taken = false;
                    for (int k = 0; k < 4; ++k)
                        if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
                    if (!taken) { (*cl)[human] = 1; ++have; }
                }
        }
        pol.mayor_counter = 21;
        step_week(*w);                           // the race begins
        EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
        EXPECT(w->politics_run_for_office(human));
        EXPECT_EQ(static_cast<int>(pol.race_extras[0]),
                  static_cast<int>(human));
        std::int32_t lead = 0;
        const int leader = w->election_poll(&lead);
        int sum = 0;
        for (const auto t : pol.tallies) sum += t;
        std::printf("  leg %d poll: A %d B %d gang %d -> leader slot %d\n",
                    leg, pol.tallies[0], pol.tallies[1], pol.tallies[2],
                    leader);
        EXPECT_EQ(sum, 100);
        EXPECT(pol.tallies[2] >= 0);
        if (leg == 0) {
            EXPECT_EQ(leader, 3);                // the gang's slot
        } else {
            EXPECT(leader == 1 || leader == 2);  // an NPC principal
            EXPECT(pol.tallies[2] < pol.tallies[0]);
            EXPECT(pol.tallies[2] < pol.tallies[1]);
        }
        while (pol.race_phase != 6 && w->week() < 40 &&
               w->outcome() == Outcome::None)
            step_week(*w);
        if (leg == 0) {
            EXPECT_EQ(pol.mayor_gang, static_cast<int>(human));
            EXPECT(w->outcome() == Outcome::WinMayor);
        } else {
            EXPECT_EQ(pol.mayor_gang, -1);
            EXPECT(w->outcome() == Outcome::None);
        }
    }
}
