// (2026-11-13): the pacing stack on lane/s13 (onward). Scene1 with
// the tables the pacing soaks wire (combat, chargen, Crime, Economics), 24,000 ticks a week,
// speed 4, as idle_scene1_weekly_ledger_read's stream 0.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;

std::optional<goc::core::World> s18_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    wire_app_chargen_table(w);
    wire_app_crime_table(w);
    wire_app_economics_table(w);
    w.set_ticks_per_week(24000);
    w.set_opponents_ai(0);
    w.scheduler().set_speed_level(4);
    return w;
}

}  // namespace

// S18: a directed walker between two legs takes his next node before the
// standers' shuffle out of a car's corridor (movement.cpp, MovementSystem::tick; the shuffle
// is the recode's own, df6f8315: retail's walk goal 0x5D2740 moves nobody aside for a car).
// Before, the shuffle ran first: a car held behind walkers on the kerb lane of (139,80)
// pushed each of them into (139,81) every tick, the diagonal leg back to (138,80) was
// axis-blocked at (138,81) and only re-entered (139,80) off the plan, and he stood again.
// The plain week 0 had ten such walks there (g2's lawyer on his way to the chief, nine
// civilians), none of which left the two cells; this run, with the human's man sent at tick
// 2,000, read four (the lawyer and three civilians).
// Here: through week 0 no directed walk on foot (any role, any gang, and one of the human's
// men sent to the chief's post at load) goes 2,000 ticks without its path shrinking while it
// is neither held at a kerb nor waiting on the per-tick plan budget.
GOC_TEST(s18_directed_walkers_are_not_shuffled_between_legs) {
    auto w = s18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // One of the human's men, on the map with a walk agent, sent to the chief's post.
    std::size_t human = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && human == SIZE_MAX; ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == 0 && e.raw_tag >= 26 &&
            e.raw_tag <= 31 && w->movement().walk_probe(i).has_agent)
            human = i;
    }
    EXPECT(human != SIZE_MAX);
    if (human == SIZE_MAX) return;
    // He is sent at tick 2,000, once the opening's walks are under way (an order at load
    // moves the shared stream and the traffic the others meet).
    bool sent = false;
    struct Watch {
        std::uint16_t dc = 0xFFFF, dr = 0xFFFF;
        std::uint32_t min_path = 0xFFFFFFFFu;
        int since = 0;
        bool flagged = false;
        int c = -1, r = -1;   // S32: his cell at the last sample
    };
    std::vector<Watch> watch(all.size());
    int stalled = 0, human_best = 1 << 30;
    while (w->week() == 0) {
        w->advance(0.25);
        if (!sent && w->week_progress_ticks() >= 2000) {
            sent = true;
            goc::core::Order go;
            go.kind = goc::core::OrderKind::GoTo;
            go.dest_col = 95;
            go.dest_row = 51;
            w->orders().clear(human);
            w->orders().assign(human, go);
        }
        for (std::size_t i = 0; i < watch.size() && i < all.size(); ++i) {
            const auto p = w->movement().walk_probe(i);
            const goc::core::Entity& e = all[i];
            Watch& t = watch[i];
            if (!p.has_agent || !p.directed || p.done || e.aboard || e.custody || !e.alive) {
                t = Watch{};
                continue;
            }
            if (p.dest_col != t.dc || p.dest_row != t.dr) {
                t = Watch{};
                t.dc = p.dest_col;
                t.dr = p.dest_row;
            }
            if (p.path_len == 0 || p.plan_wait != 0 || p.held) {
                t.since = 0;
                continue;
            }
            // S32: a man who changed cell since the last sample is walking, whatever the
            // path length says: path_len counts the current planned segment, so a long leg
            // re-planned in stretches never gets under its earlier minimum (the S32 trace:
            // idx 2097, a police beat man, moved a cell per sample while re-planning).
            if (e.fine_col != t.c || e.fine_row != t.r) {
                t.c = e.fine_col;
                t.r = e.fine_row;
                t.since = 0;
                continue;
            }
            if (p.path_len < t.min_path) {
                t.min_path = p.path_len;
                t.since = 0;
                continue;
            }
            if (++t.since == 25 && !t.flagged) {   // 25 steps of 80 ticks
                t.flagged = true;
                ++stalled;
                std::printf("  stalled: idx %zu gang %d tag %u at (%u,%u) to (%u,%u), path %u\n", i,
                            e.gang, e.raw_tag, e.fine_col, e.fine_row, p.dest_col, p.dest_row,
                            p.path_len);
            }
        }
        human_best = std::min(human_best, std::max(std::abs(all[human].fine_col - 95),
                                                   std::abs(all[human].fine_row - 51)));
    }
    std::printf("  %d stalled walks; the human's man came within %d of the post\n", stalled,
                human_best);
    EXPECT_EQ(stalled, 0);
    EXPECT(human_best <= 1);
}

// S17's lead, the order level of the test above: g2's week-0 chief bribe
// lands in week 0, as C7's (accepted at t = 280,380 of counter 0, A[2] 196 ->
// 156, B 53 -> 58). 36 pays the 17,803 from the budget and the kind-41 order goes on the
// lawyer; 0x75F940 walks him to the post (96,52) and, res 199 <= his 186 + 48, the chief
// accepts. Before the fix he stood at (139,80) / (139,81) all week and A only drifted.
GOC_TEST(s18_week0_chief_bribe_lands_in_week0) {
    auto w = s18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t g = 2;
    EXPECT_EQ(static_cast<int>(w->police_chief().a[g]), 196);
    int guard = 0;
    while (w->police_chief().a[g] == 196 && w->week() == 0 && ++guard < 100000) w->advance(0.25);
    const goc::core::PoliceChief& c = w->police_chief();
    std::printf("  week %u, tick %llu: A %u B %u bribed %u\n", w->week(),
                static_cast<unsigned long long>(w->week_progress_ticks()), c.a[g], c.b[g], c.bribed);
    EXPECT_EQ(static_cast<int>(w->week()), 0);
    EXPECT_EQ(static_cast<int>(c.a[g]), 156);
    EXPECT_EQ(static_cast<int>(c.b[g]), 58);
    EXPECT_EQ(static_cast<int>(c.bribed), 1 << 2);
}

// S18: the mayor's A / B per gang (org record city[169]+0x48: +0x18[g] / +0x1C[g]).
// A stock scene deserializes the org (0x44C4B0, section 5's tail): the embedded actor's
// M base carries them at stream +14 / +18, as the police chief's do (0x44D4F0). The roll
// 0x4C2FD0 (MAYOR_HOSTILITY 128 + r % 128 and MAYOR_FEAR r % 128, -32..+31 per gang, the
// opponents byte's -64 / +64 on a human gang) is the mayor actor's vt+0xC (off_77EE00
// slot 3), called only by the new-game builder 0x654C50 (L1080) for a generated city.
// Retail read Scene1's 170 / 255 / 239 / 255 and 40 / 12 / 11 / 60 in two runs (the S8
// formers log at week 1, C7 at counter 3). The recode rolled them on the first tick
// (162 / 208 / 172 / 194 at week 3).
GOC_TEST(s18_mayor_holds_the_scenarios_bytes) {
    auto w = s18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);   // the first running tick: police_scene_build
    const auto& m = w->mayor_sentiment();
    std::printf("  A %u %u %u %u, B %u %u %u %u\n", m.hostility[0], m.hostility[1], m.hostility[2],
                m.hostility[3], m.counter[0], m.counter[1], m.counter[2], m.counter[3]);
    const std::array<int, 4> a{170, 255, 239, 255}, b{40, 12, 11, 60};
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(static_cast<int>(m.hostility[g]), a[g]);
        EXPECT_EQ(static_cast<int>(m.counter[g]), b[g]);
    }
}

// S18: retail's weekly hire 0x6D7080 has no budget gate. Its loop over the
// recruit list (L262-L300) hires while any of three clauses holds: members +0x528 below
// (aggression >> 1) + 30, 0x407423() + 0x404313(gang) below +0x4F0 + +0x4F4, or
// wealth +0x514 / (22 - aggression) above the wage bill +0x4FC; the AI budget +0x518 is only
// debited by each hire's wage (L292, L405, L492). The recode's loop also stopped at a budget
// of 0 or less ('s brake), so after g2's week-0 chief bribe (budget -4,259 at week 1) it
// hired nobody at the rollover, where retail's g2 went from 17 free men to 21. Here g2,
// below its member target with the budget at -5,000, hires at the next plan.
GOC_TEST(s18_ai_hires_on_a_negative_budget) {
    auto w = s18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->advance(0.0);
    const std::size_t g = 2;
    const auto members = [&] {
        int n = 0;
        for (const goc::core::Entity& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive && !e.custody &&
                e.gang == static_cast<int>(g) && !(e.source_section == 15 && e.raw_tag == 28))
                ++n;
        return n;
    };
    const int before = members();
    // Set-up re-pinned for S23 (main's approval): 0x6D7080 hires from the gang's +0x27C list,
    // which only its Recruit orders fill (0x4CF0A0); three free hoods stand listed by the HQ,
    // as a week of Recruiting orders would leave them (the cull keeps one at opponents 0).
    for (int k = 0; k < 3; ++k) {
            goc::core::Entity fa;
            fa.id = 0xFA23F000u + static_cast<std::uint32_t>(k);
            fa.kind = goc::core::EntityKind::Person;
            fa.raw_tag = 29;
            fa.source_section = 0xFE;
            fa.gang = -1;
            fa.fine_col = static_cast<std::uint16_t>(w->gangs()[g].hq_col + 1);
            fa.fine_row = static_cast<std::uint16_t>(w->gangs()[g].hq_row + 1);
            fa.intelligence = 50;
            auto& store = const_cast<goc::core::EntityStore&>(w->entities());
            store.add(fa);
            w->debug_list_recruit(g, static_cast<std::uint32_t>(store.all().size()));
    }
    w->debug_set_gang_budget(g, -5000);
    w->debug_run_gang_ai();
    const int after = members();
    std::printf("  g2 members %d -> %d, budget %lld\n", before, after,
                static_cast<long long>(w->gangs()[g].ledger.ai_budget));
    EXPECT(before < 30 + w->gangs()[g].profile[1] / 2);
    EXPECT(after > before);
    // Re-pinned for S22 step 1 (main's approval): each hire debits his wage, and then task 45
    // in the same pass divides the negative budget by the pistol word 4773 with a signed
    // `cdq; idiv` (0x4B76B0 @0x4B774E); unarmed >= that negative quotient, so the task "spends"
    // the negative multiple (@0x4B7773-@0x4B778B) and +0x518 is left at the remainder.
    const long long price = goc::core::World::armory_price(0);
    EXPECT(w->gangs()[g].ledger.ai_budget <= 0);
    EXPECT(w->gangs()[g].ledger.ai_budget > -price);
}

// S18 / C9: task 58's weekly Kill on a gang's own accountant never settles in
// retail. The man's schedule goes phase 0 -> 1 and stays there; 0x495770 (the only writer of
// the record's +0x50, called from the done path 0x4C5D70) never runs, so the debrief 0x49B700
// finds +0x54 = 1 / +0x50 = 0 and never reaches its switch (cases 0x18 / 0x1A: 0x4D7AD0 /
// 0x4D79E0, the 0x4DE430 cascade at 50), and the weekly reset 0x4C3AA0 deletes the schedule
// unreported. The mayor's bytes never moved in counters 0-3. The recode ended the order at
// once through the pursuit stand-in (execute_kill, the search 0x4E2130 not ported) and settled
// it at 50: the claims arm booked 4 * 50 / 100 = +2 a week on the mayor toward g1 and g2.
GOC_TEST(s18_unreported_kill_books_nothing_on_the_mayor) {
    auto w = s18_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::array<int, 4> a{170, 255, 239, 255}, b{40, 12, 11, 60};
    std::uint32_t last = w->week();
    int guard = 0;
    while (w->week() < 4 && ++guard < 400000) {
        w->advance(0.25);
        if (w->week() == last) continue;
        last = w->week();
        const auto& m = w->mayor_sentiment();
        std::printf("  into week %u: A %u %u %u %u, B %u %u %u %u\n", last, m.hostility[0], m.hostility[1],
                    m.hostility[2], m.hostility[3], m.counter[0], m.counter[1], m.counter[2], m.counter[3]);
        for (std::size_t g = 0; g < 4; ++g) {
            EXPECT_EQ(static_cast<int>(m.hostility[g]), a[g]);
            EXPECT_EQ(static_cast<int>(m.counter[g]), b[g]);
        }
    }
    EXPECT_EQ(static_cast<int>(w->week()), 4);
}
