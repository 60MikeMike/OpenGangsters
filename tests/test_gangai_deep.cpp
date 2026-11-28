// Deep gang-AI parity tests: recruit caps +
// lieutenant quota, the stance machine's sticky anchor ladder, and the
// weekly plan -> crew muster -> order release loop.
#include <array>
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

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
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

void roll_weeks(goc::core::World& w, int n) {
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

}  // namespace

// Weekly recruiting: the difficulty caps bound the roster
// (opponents 0 -> 60, 1..3 -> 80) and the lieutenant quota promotes at most
// clamp(30% of the hoods, 1..3) runtime lieutenants per AI gang.
GOC_TEST(gangai_recruit_caps_and_lieutenant_quota) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;

    roll_weeks(*w, 6);
    const int cap = w->victory().opponents_ai == 0 ? 60 : 80;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == human || !w->gangs()[g].active) continue;
        int members = 0, lieuts = 0;
        for (const auto& e : w->entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive ||
                e.custody)
                continue;
            if (e.gang != static_cast<int>(g)) continue;
            if ((e.raw_tag >= 26 && e.raw_tag <= 31) ||
                e.source_section == 0xFF)
                ++members;
            if (e.raw_tag == 28 && e.source_section == 0xFF) ++lieuts;
        }
        std::printf("  gang %zu: members=%d (cap %d), runtime lieutenants=%d\n",
                    g, members, cap, lieuts);
        EXPECT(members <= cap);
        // The recruiting quota promotes at most clamp(30%, 1..3); the
        // meeting check-in also promotes (a leaderless booked crew turns
        // its first hood into a lieutenant, 13 §1.2) — allow that channel
        // a small margin while still catching runaway promotion loops.
        EXPECT(lieuts <= 6);
    }
}

// (RE-PINNED — the old pin "stable HIGH hostility climbs the ladder
// one anchor per week to War" encoded the own-stance anchor): the quiet-
// week decay v = (cur + anchor)/2 anchors on the RIVAL's SELF slot
// rival.stance[rival] (0x6DD950 @0x6DDADD/0x6DDAE4 — `ebp` walks the rival
// list; the "v17[0] slip" was a Hex-Rays artefact). Against the player
// (authored self byte Cease-fire, 172) a stable 255 book relaxes to
// (255+172)/2 = 213: Aggression is the CEILING — a quiet week never holds
// War. Raising the human's self slot to War (238) gives (255+238)/2 = 246
// -> War; an AI rival whose self slot is Peace (139) anchors lower still.
GOC_TEST(gangai_stance_quiet_week_anchors_rival_self_slot) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    EXPECT_EQ(static_cast<int>(gangs[human].stance[human]),
              goc::core::kStanceCeaseFire);   // Scene1's authored self byte
    std::vector<std::size_t> ai;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        if (g == human || !gangs[g].active) continue;
        gangs[g].hostility[human] = 250;
        gangs[g].hostility_snapshot[human] = 250;
        gangs[g].profile[0] = 0;     // no calm damper
        gangs[g].profile[4] = 128;   // no drift
        gangs[g].profile[5] = 0;     // no noise
        // The player at War with everyone: the counter pressure is +8 at
        // Aggression (0x6DD950 matrix), so the book stays pinned at 255.
        gangs[human].stance[g] = goc::core::kStanceWar;
        gangs[human].pending_stance[g] = goc::core::kStanceWar;   // what his turn commits
        ai.push_back(g);
    }
    EXPECT(ai.size() >= 3);
    if (ai.size() < 3) return;
    // AI -> AI: gang a decays toward gang b's self slot (forced to Peace,
    // anchor 139): (210 + 139)/2 = 174 -> Cease-fire. The old own-stance
    // anchor read a's authored stance toward b instead.
    const std::size_t a = ai[0], b = ai[1];
    gangs[b].stance[b] = goc::core::kStancePeace;
    gangs[a].hostility[b] = 210;
    gangs[a].hostility_snapshot[b] = 210;
    roll_weeks(*w, 1);
    EXPECT_EQ(static_cast<int>(gangs[a].stance[b]), goc::core::kStanceCeaseFire);
    roll_weeks(*w, 2);
    for (std::size_t g : ai) {
        std::printf("  gang %zu stance toward human: %u (hostility %u)\n", g,
                    gangs[g].stance[human], gangs[g].hostility[human]);
        EXPECT_EQ(static_cast<int>(gangs[g].stance[human]),
                  goc::core::kStanceAggression);   // never War when quiet
    }
    // The anchor IS the rival's self slot: lift the human's to War.
    gangs[human].stance[human] = goc::core::kStanceWar;
    gangs[human].pending_stance[human] = goc::core::kStanceWar;
    roll_weeks(*w, 1);
    for (std::size_t g : ai)
        EXPECT_EQ(static_cast<int>(gangs[g].stance[human]),
                  goc::core::kStanceWar);
}

// The stance pass ladders on the SMOOTHED, floored book it just
// stored (0x6DD950 re-reads hostility(i) after the vmethod+0x68 write,
// @0x6DDA52..0x6DDAD6), not on the raw entry value (the retired
// D5 "exactness fix"). Passive band (0): (a) prev 140 -> raw 170 smooths to
// 155 -> Peace (the raw read laddered 170 -> Cease-fire); (b) prev 200 ->
// raw 201 smooths to +0 -> a QUIET week: decay (200 + 172)/2 = 186 ->
// Cease-fire, pressure Cease-fire vs gang 1's stance toward gang 2 AS
// LEFT BY GANG 1'S OWN PASS this week (phase order: (a) just laddered it to
// Peace) = -8 -> 192 (the raw read took the rising branch and laddered
// 201 -> Aggression).
GOC_TEST(gangai_stance_ladders_on_smoothed_book_ai2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    // Scene1: gangs 1 and 2 are mutual Alliance, both self slots Cease-fire.
    EXPECT(gangs.size() >= 3 && !gangs[1].human && !gangs[2].human);
    if (gangs.size() < 3) return;
    EXPECT_EQ(static_cast<int>(gangs[2].stance[1]), goc::core::kStanceAlliance);
    EXPECT_EQ(static_cast<int>(gangs[1].stance[1]), goc::core::kStanceCeaseFire);
    for (std::size_t g : {std::size_t{1}, std::size_t{2}}) {
        gangs[g].profile[0] = 0;     // no calm damper
        gangs[g].profile[4] = 128;   // no drift
        gangs[g].profile[5] = 0;     // no noise
        gangs[g].profile[6] = 0;     // Passive band
    }
    gangs[1].hostility_snapshot[2] = 140;   // (a) a spike 140 -> 170
    gangs[1].hostility[2] = 170;
    gangs[2].hostility_snapshot[1] = 200;   // (b) a +1 rise 200 -> 201
    gangs[2].hostility[1] = 201;
    roll_weeks(*w, 1);
    std::printf("  (a) g1->g2 stance %u book %u; (b) g2->g1 stance %u book %u\n",
                gangs[1].stance[2], gangs[1].hostility[2], gangs[2].stance[1],
                gangs[2].hostility[1]);
    EXPECT_EQ(static_cast<int>(gangs[1].stance[2]), goc::core::kStancePeace);
    // The rollover's -4 (0x6CFB30) runs first: 166 against a snapshot of 140.
    EXPECT_EQ(static_cast<int>(gangs[1].hostility[2]), 153);
    EXPECT_EQ(static_cast<int>(gangs[2].stance[1]),
              goc::core::kStanceCeaseFire);
    EXPECT_EQ(static_cast<int>(gangs[2].hostility[1]), 188);
}

// Stop-them-winning (0x6D5D70) picks its candidate by the RUNNING
// MAXIMUM of wealth/blocks over the slots visited so far — the last
// qualifying slot that equals the max wins — and ONLY the type-1, type-2
// and $200k arms move it; the type-3 deadline and a mayoral run merely
// mark a local array nothing reads. The old port picked the max PERCEIVED
// power among every "near win" rival and treated deadline/campaigning as
// triggers. Gang 1 (AI) runs band 1 (no smoothing) with no drift/noise/
// calm and both rival books staged at 120, so the candidate's +200 shows
// as War at that same weekly stance pass and every other rival decays.
GOC_TEST(gangai_stop_winner_running_max_candidate_ai3) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    EXPECT(gangs.size() >= 4);
    if (gangs.size() < 4) return;
    const auto stage = [&](std::int64_t c2, std::int64_t c3) {
        // Solvent but far under $200k (a broke gang is eliminated at the
        // rollover and its rows neutralized to 106/Peace).
        for (std::size_t g = 0; g < 4; ++g) w->debug_set_gang_cash(g, 50000);
        w->debug_set_gang_cash(2, c2);
        w->debug_set_gang_cash(3, c3);
        auto& me = gangs[1];
        me.profile = {0, 0, 0, 63, 128, 0, 1};   // band 1, no drift/noise/calm
        for (std::size_t r : {std::size_t{2}, std::size_t{3}}) {
            me.hostility[r] = 120;
            me.hostility_snapshot[r] = 120;
        }
        // Perceived power favours gang 3 (War x14/10 vs Peace x4/10): the
        // old max-perceived pick would choose it.
        me.stance[2] = goc::core::kStancePeace;
        me.stance[3] = goc::core::kStanceWar;
    };
    goc::core::VictoryInfo v = w->victory();
    v.type = 0;   // standard: only the $200k arm can fire
    w->set_victory(v);

    // (1) gang 2 is the wealth maximum when visited, gang 3 (smaller) is not:
    // the candidate stays gang 2.
    stage(400000, 300000);
    roll_weeks(*w, 1);
    std::printf("  (1) g1 book g2 %u stance %u / g3 %u stance %u\n",
                gangs[1].hostility[2], gangs[1].stance[2],
                gangs[1].hostility[3], gangs[1].stance[3]);
    EXPECT_EQ(static_cast<int>(gangs[1].stance[2]), goc::core::kStanceWar);
    EXPECT(gangs[1].stance[3] != goc::core::kStanceWar);
    // (2) gang 3 richer: visited after gang 2 and the new maximum -> it wins.
    stage(300000, 400000);
    roll_weeks(*w, 1);
    EXPECT_EQ(static_cast<int>(gangs[1].stance[3]), goc::core::kStanceWar);
    EXPECT(gangs[1].stance[2] != goc::core::kStanceWar);
    // (3) a type-3 deadline inside 4 weeks and a mayoral run are marks only.
    stage(50000, 50000);
    v.type = 3;
    v.target_weeks = static_cast<int>(w->week()) + 2;
    w->set_victory(v);
    w->politics().campaigning[3] = true;
    roll_weeks(*w, 1);
    EXPECT(gangs[1].stance[2] != goc::core::kStanceWar);
    EXPECT(gangs[1].stance[3] != goc::core::kStanceWar);
}

// The election task (0x6AFA90) answers a rival GANG leading the race
// with the War write + 0x6DDE60 — the live row RESETS to the pending
// (setup) row, hostility untouched — both while campaigning and while
// ineligible; a standing candidate never withdraws. Scene1's authored
// pending rows: g1 0x01020202 (Cease x3, Peace toward g3), g3 0x01010101.
// The old port wrote War + hostility >= 222 on the leader and withdrew a
// candidate polling under 4/5 of the leader.
GOC_TEST(gangai_election_reaction_resets_pending_row_ai6) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    EXPECT(gangs.size() >= 4);
    if (gangs.size() < 4) return;
    using PS = std::array<std::uint8_t, 4>;
    EXPECT(gangs[1].pending_stance == (PS{2, 2, 2, 1}));   // authored war[1]
    EXPECT(gangs[3].pending_stance == (PS{1, 1, 1, 1}));
    auto& pol = w->politics();
    // Re-pin: task 50 clears a +1227 flag while no race runs, so the
    // fixture opens a race first (the org counter past 21) and
    // stands both candidates in the record.
    pol.mayor_counter = 21;
    roll_weeks(*w, 1);
    EXPECT_EQ(static_cast<int>(pol.race_phase), 1);
    // Re-pin (the poll): the leader is the race poll 0x4BCC50, not
    // the old spend standings — gang 2 leads by holding every unclaimed
    // block (its 0x4BDA70 support out-polls the NPC principals' pool).
    {
        auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
        for (std::uint32_t br = 0; br < grid->height(); ++br)
            for (std::uint32_t bc = 0; bc < grid->width(); ++bc) {
                auto* cl = grid->block_claims_mutable(bc, br);
                bool taken = false;
                for (int k = 0; k < 4; ++k)
                    if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
                if (!taken) (*cl)[2] = 1;
            }
    }
    pol.campaigning[2] = true;             // the race leader
    pol.campaigning[1] = true;             // a trailing candidate
    pol.race_extras = {2, 1, -1, -1};
    EXPECT_EQ(w->election_poll(), 3);      // slot 3 = gang 2
    gangs[1].profile = {0, 0, 0, 63, 128, 0, 1};
    gangs[1].hostility[2] = 150;
    gangs[1].hostility_snapshot[2] = 150;
    roll_weeks(*w, 1);
    std::printf("  g1 row %u%u%u%u aggr %u/%u/%u/%u book->g2 %u campaigning "
                "%d; g3 row %u%u%u%u\n",
                gangs[1].stance[0], gangs[1].stance[1], gangs[1].stance[2],
                gangs[1].stance[3], gangs[1].stance_aggr[0],
                gangs[1].stance_aggr[1], gangs[1].stance_aggr[2],
                gangs[1].stance_aggr[3], gangs[1].hostility[2],
                pol.campaigning[1] ? 1 : 0, gangs[3].stance[0],
                gangs[3].stance[1], gangs[3].stance[2], gangs[3].stance[3]);
    // The trailing candidate: row == pending (+aggr), no War/222 poke on
    // the leader, still standing.
    EXPECT(gangs[1].stance == (PS{2, 2, 2, 1}));
    EXPECT(gangs[1].stance_aggr == (PS{12, 12, 12, 7}));
    EXPECT(gangs[1].hostility[2] < 222);
    EXPECT(pol.campaigning[1]);
    // The ineligible non-candidate (g3, under the block gate) reacts too.
    EXPECT(gangs[3].stance == (PS{1, 1, 1, 1}));
    // The leader itself keeps its own stance-machine row.
    EXPECT(pol.campaigning[2]);
}

// Task 60 Attack-GL (0x740100) plants its leader hit only when the
// rival HQ cell is GetType 2 AND KNOWN to the attacker (cell vt+0x90): the
// old port planted at stance >= Aggression with no knownness test. Two
// identical worlds, gang 3 at Aggression toward gang 1 for the week: with
// gang 1's HQ unknown to gang 3 no KillPerson ever names gang 1's
// designated boss; with it known one does.
GOC_TEST(gangai_attack_gl_needs_known_hq_ai10) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int hits[2] = {0, 0};
    for (int known = 0; known <= 1; ++known) {
        auto w = load_world("Scene1");
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        w->set_ticks_per_week(400);
        w->scheduler().set_speed_level(0);
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
        const std::size_t a = 3, b = 1;
        EXPECT(!gangs[a].human && !gangs[b].human);
        const std::uint32_t boss1 = w->designated_boss_index1(b);
        EXPECT(boss1 != 0);
        if (boss1 == 0) return;
        gangs[a].hostility[b] = 255;   // decays to (255+172)/2 -> Aggression
        gangs[a].hostility_snapshot[b] = 255;
        auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
        goc::core::Cell* hq = grid->at_mutable(
            static_cast<std::uint32_t>(gangs[b].hq_col),
            static_cast<std::uint32_t>(gangs[b].hq_row));
        EXPECT(hq != nullptr && hq->type == 2);
        if (!hq) return;
        goc::core::Cell* m = hq;
        if (hq->master_col != 0xFFFF || hq->master_row != 0xFFFF)
            m = grid->at_mutable(hq->master_col, hq->master_row);
        const auto bit = static_cast<std::uint8_t>(1u << a);
        if (known) m->known_mask |= bit;
        else m->known_mask &= static_cast<std::uint8_t>(~bit);
        roll_weeks(*w, 1);
        EXPECT(gangs[a].stance[b] >= goc::core::kStanceAggression);
        for (const auto& mt : w->meetings().meetings())
            for (const auto& c : mt.captured)
                if (c.order.kind == goc::core::OrderKind::KillPerson &&
                    c.order.target_index1 == boss1)
                    ++hits[known];
        for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
            const goc::core::OrderQueue* q = w->orders().queue(i);
            if (!q || w->entities().all()[i].gang != static_cast<int>(a))
                continue;
            const auto names_boss = [&](const goc::core::Order& o) {
                return o.kind == goc::core::OrderKind::KillPerson &&
                       o.target_index1 == boss1;
            };
            if (q->current() && names_boss(*q->current())) ++hits[known];
            for (const auto& o : q->pending())
                if (names_boss(o)) ++hits[known];
        }
    }
    std::printf("  leader hits on g1's boss: HQ unknown %d, known %d\n",
                hits[0], hits[1]);
    EXPECT_EQ(hits[0], 0);
    EXPECT(hits[1] >= 1);
}

// A difficulty byte above 3 skips the recruiting cap AND the pool
// cull (0x6D7080 jumps to LABEL_13 with the hire flag still set) — the AI
// keeps hiring. The old port returned, turning AI hiring off entirely.
GOC_TEST(gangai_recruit_difficulty_above_3_uncapped_ai16) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    goc::core::VictoryInfo v = w->victory();
    v.opponents_ai = 4;   // set_victory takes the raw byte (no 0..3 clamp)
    w->set_victory(v);
    const auto roster = [&](std::size_t g) {
        int n = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == static_cast<int>(g) &&
                ((e.raw_tag >= 26 && e.raw_tag <= 31) ||
                 e.source_section == 0xFF))
                ++n;
        return n;
    };
    int before = 0;
    for (std::size_t g = 1; g < 4; ++g) before += roster(g);
    // Set-up re-pinned for S23 (main's approval): 0x6D7080 hires from the gang's +0x27C list,
    // which only its Recruit orders fill (0x4CF0A0); each rival gets two free hoods listed by
    // its HQ, as a week of Recruiting orders would leave them.
    for (std::size_t gg = 1; gg < 4; ++gg)
        for (int k = 0; k < 2; ++k) {
            goc::core::Entity fa;
            fa.id = 0xFA23F000u + static_cast<std::uint32_t>(10 * gg + k);
            fa.kind = goc::core::EntityKind::Person;
            fa.raw_tag = 29;
            fa.source_section = 0xFE;
            fa.gang = -1;
            fa.fine_col = static_cast<std::uint16_t>(w->gangs()[gg].hq_col + 1);
            fa.fine_row = static_cast<std::uint16_t>(w->gangs()[gg].hq_row + 1);
            fa.intelligence = 50;
            auto& store = const_cast<goc::core::EntityStore&>(w->entities());
            store.add(fa);
            w->debug_list_recruit(gg, static_cast<std::uint32_t>(store.all().size()));
            // S24 set-up re-pin (main's approval): a failed Explore on +0x828 (C4: retail's
            // opening plan drops 13-15 Explores a gang), which 0x6F9F60 reads for a free man.
            w->debug_set_gang_failed_kinds(gg, 1u << 12);
        }
    roll_weeks(*w, 1);
    int after = 0;
    for (std::size_t g = 1; g < 4; ++g) after += roster(g);
    std::printf("  AI rosters %d -> %d at difficulty byte 4\n", before, after);
    EXPECT(after > before);
}

// Task 25's bump boundaries are retail's integer DIVISIONS
// (0x6AF840: theirs/k > mine && theirs/(2k) > mine, then theirs/(3k) <=
// mine -> 10*(band+1) else 20*(band+1)); the weak side's multiplications
// were already right. The old multiplicative port booked from theirs =
// 2k*mine + 1 and on any positive rival when mine == 0.
GOC_TEST(gangai_task25_division_boundaries_ai15) {
    using goc::core::task25_power_bump;
    // k = 1 (calm 0), band 0, mine 100.
    EXPECT_EQ(task25_power_bump(201, 100, 0, 0), 0);    // old: +10
    EXPECT_EQ(task25_power_bump(202, 100, 0, 0), 10);
    EXPECT_EQ(task25_power_bump(300, 100, 0, 0), 10);
    EXPECT_EQ(task25_power_bump(302, 100, 0, 0), 10);   // old: +20
    EXPECT_EQ(task25_power_bump(303, 100, 0, 0), 20);
    EXPECT_EQ(task25_power_bump(150, 100, 0, 0), 0);    // the middle band
    EXPECT_EQ(task25_power_bump(1, 0, 0, 0), 0);        // old: +10
    // The weak side (unchanged): 2t < m -> 10, 3t < m -> 20.
    EXPECT_EQ(task25_power_bump(49, 100, 0, 0), 10);
    EXPECT_EQ(task25_power_bump(33, 100, 0, 0), 20);
    EXPECT_EQ(task25_power_bump(50, 100, 0, 0), 0);
    // k = 2 (calm 5) and band 2 (10/20/30 and 20/40/60).
    EXPECT_EQ(task25_power_bump(401, 100, 5, 2), 0);
    EXPECT_EQ(task25_power_bump(404, 100, 5, 2), 30);
    EXPECT_EQ(task25_power_bump(606, 100, 5, 2), 60);
    EXPECT_EQ(task25_power_bump(404, 100, 5, 1), 20);
}

// The hostility event feed (§3.3): combat kills post +33
// (add-then-floor-106) onto the victim gang's
// book toward the killer; the stance machine escalates off the raised book.
// Peace must not survive a shooting war. Re-pin: the kill steps NO
// event window (retail's +0x52C has no writer — the +16 echo was invented),
// so the weekly fold re-adds zeros and the aged rows stay clear.
GOC_TEST(gangai_hostility_event_feed_escalates_stance) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    std::size_t human = 0;
    for (std::size_t g = 0; g < gangs.size(); ++g)
        if (gangs[g].human) human = g;
    // Two AI gangs, isolated from drift/noise for a deterministic read.
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        if (g == human || !gangs[g].active) continue;
        if (a == SIZE_MAX) a = g;
        else if (b == SIZE_MAX) b = g;
    }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g) {
        gangs[g].profile[0] = 0;     // no calm damper
        gangs[g].profile[4] = 128;   // no drift
        gangs[g].profile[5] = 0;     // no noise
        gangs[g].profile[6] = 0;     // Passive band
    }
    gangs[a].hostility[b] = 110;
    gangs[a].hostility_snapshot[b] = 110;
    gangs[a].stance[b] = goc::core::kStancePeace;
    gangs[a].hostility_window = {};

    // Unit: the +33 direct add lands per event; the window is untouched.
    goc::core::gang_hostility_direct(gangs, static_cast<int>(a),
                                     static_cast<int>(b), 33, "test kill");
    EXPECT_EQ(static_cast<int>(gangs[a].hostility[b]), 143);
    EXPECT_EQ(static_cast<int>(gangs[a].hostility_window[0][b]), 0);
    // Floor discipline: a low book never lands under the 106 rival floor.
    gangs[a].hostility[b] = 20;
    goc::core::gang_hostility_direct(gangs, static_cast<int>(a),
                                     static_cast<int>(b), 33, "test kill");
    EXPECT_EQ(static_cast<int>(gangs[a].hostility[b]), 106);
    // A HUMAN victim gets the same direct bump.
    gangs[human].hostility[b] = 110;
    goc::core::gang_hostility_direct(gangs, static_cast<int>(human),
                                     static_cast<int>(b), 33, "test kill");
    EXPECT_EQ(static_cast<int>(gangs[human].hostility[b]), 143);
    EXPECT_EQ(static_cast<int>(gangs[human].hostility_window[0][b]), 0);

    // Integration: three kills against `a` by `b`, then one weekly pass —
    // the stance machine escalates off the raised book. Peace must be gone.
    gangs[a].hostility[b] = 110;
    gangs[a].hostility_snapshot[b] = 110;
    gangs[a].stance[b] = goc::core::kStancePeace;
    gangs[a].hostility_window = {};
    for (int k = 0; k < 3; ++k)
        goc::core::gang_hostility_direct(gangs, static_cast<int>(a),
                                         static_cast<int>(b), 33, "test kill");
    EXPECT_EQ(static_cast<int>(gangs[a].hostility[b]), 209);
    roll_weeks(*w, 1);
    std::printf("  after 3 kills + 1 week: stance %u hostility %u window0 %u\n",
                gangs[a].stance[b], gangs[a].hostility[b],
                gangs[a].hostility_window[0][b]);
    EXPECT(gangs[a].stance[b] >= goc::core::kStanceCeaseFire);
    EXPECT(gangs[a].hostility[b] >= 140);   // The rollover's -4 first
    // Nothing wrote the window, so the fold aged zeros.
    for (const auto& row : gangs[a].hostility_window)
        EXPECT_EQ(static_cast<int>(row[b]), 0);
}

// Bounded solvency soak: an AI gang whose payroll outruns its income
// must DOWNSIZE (pay ladder -> loyalty crash -> defections, 0x460300 §7-8)
// and DUMP loss-making assets (03 §9.13/§9.19 widened sweep) instead of
// billing itself into a bankruptcy elimination. Squeeze one Scene1 gang:
// tiny treasury + a big wage bill + a loss-making bought business.
GOC_TEST(gangai_solvency_downsizes_instead_of_bankrupt) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    std::size_t human = 0;
    for (std::size_t g = 0; g < gangs.size(); ++g)
        if (gangs[g].human) human = g;
    std::size_t tg = SIZE_MAX;
    for (std::size_t g = 0; g < gangs.size() && g < 4; ++g)
        if (g != human && gangs[g].active) { tg = g; break; }
    EXPECT(tg != SIZE_MAX);
    if (tg == SIZE_MAX) return;
    goc::core::GangDef& gd = gangs[tg];

    // The squeeze reproduces the SOAK's post-saturation shape — wages are
    // the DOMINANT drain: strip the gang's authored asset base (unmanned
    // assets book pure running costs in a fast-forwarded harness, drowning
    // the payroll signal), flip 12 authored hoods into $40 wage-earners,
    // leave one loss-making bought business for the dump sweep, and $700
    // in the till.
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    const int hq_bc = gd.hq_col / 5, hq_br = gd.hq_row / 5;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> owned_premises;
    for (auto& c : cells) {
        if (c.runner_gang == static_cast<int>(tg)) {
            c.runner_gang = -1;   // shed the authored asset base
            c.runner_entity = 0;
        }
        if (c.premises && c.premises->owner_gang == static_cast<int>(tg))
            owned_premises.emplace_back(c.fine_col, c.fine_row);
    }
    for (const auto& [fc, fr] : owned_premises) w->remove_premises(fc, fr);
    goc::core::Cell* bought = nullptr;
    for (auto& c : cells) {
        if (!c.is_business() || c.runner_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (static_cast<int>(c.fine_col / 5) == hq_bc &&
            static_cast<int>(c.fine_row / 5) == hq_br)
            continue;
        bought = &c;
        break;
    }
    EXPECT(bought != nullptr);
    if (!bought) return;
    bought->runner_gang = static_cast<std::int8_t>(tg);
    bought->runner_entity = 0;   // unstaffed: books -running_cost weekly
    gd.cash = 700;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    int wage_earners = 0;
    for (auto& e : ents) {
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang != static_cast<int>(tg)) continue;
        if (e.raw_tag != 29 && e.raw_tag != 28) continue;
        if (wage_earners < 12) { e.wage = 40; ++wage_earners; }
    }
    EXPECT(wage_earners >= 8);

    const long long defections0 = w->telemetry().defections;
    long wage_bill_peak = 0;
    // 10-week window: the squeeze bites within ~3 sustained no-pay weeks
    // (the retail 0x6D3D20 -48/wk crew hit; SG5-03 recomposed the morale
    // pass onto the retail 0x460300 §6-7 satisfaction ladder, so the old
    // one-week -112 double-hit mass defection is gone) — and the dump-
    // assets windfall legitimately buys full-pay weeks in between. The
    // INTENT (downsizing fires before any bankruptcy) is week-count
    // independent; the bill pin compares against the PEAK (ai_recruit
    // keeps hiring while solvent — retail clause 1 — so the week-1 bill
    // is not the high-water mark).
    for (int wk = 1; wk <= 10; ++wk) {
        roll_weeks(*w, 1);
        long bill = 0;
        for (const auto& e : ents)
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                e.gang == static_cast<int>(tg))
                bill += e.wage;
        if (bill > wage_bill_peak) wage_bill_peak = bill;
        std::printf("  week %d: cash $%lld pay-level %u wage-bill $%ld "
                    "defections %lld active %d\n",
                    wk, static_cast<long long>(gd.cash),
                    gd.ledger.pay_level, bill,
                    w->telemetry().defections - defections0,
                    gd.active ? 1 : 0);
        // The ladder floors the treasury: wages never bill it negative,
        // so the "broke" elimination trigger stays out of reach.
        EXPECT(gd.cash >= 0);
        // The week of the first defection can also land a hire, so the
        // bill is read once it has fallen under the peak, not at the first exit.
        if (w->telemetry().defections > defections0 && bill < wage_bill_peak)
            break;   // ladder fired
    }
    // Downsizing happened: unpaid hoods defected, the wage bill shrank.
    EXPECT(w->telemetry().defections > defections0);
    long bill_now = 0;
    for (const auto& e : ents)
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.gang == static_cast<int>(tg))
            bill_now += e.wage;
    EXPECT(bill_now < wage_bill_peak);
    // The loss-making bought business was dumped by the widened sweep.
    EXPECT(bought->runner_gang != static_cast<int>(tg));
    // The squeezed gang survived — downsizing, not a bankruptcy walkover.
    EXPECT(gd.active);
}

// / VERIFY instrument — full-fidelity 25-week Scene1 soak at the
// live 10X tick math (ticks_per_week 12000, speed level 4 = the exact sim
// the windowed autoplay runs; no renderer, so desktop interference can't
// kill it). Opt-in: set GOC_SOAK=1 (skips by default to keep the suite
// fast). Run with GOC_SIM_DEBUG=1 to capture the digest evidence.
GOC_TEST(gangai_soak_scene1_25wk_war_and_solvency) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    // The app's exact week length (24000 scaled units; at 10X = 2400 real
    // ticks/week) — shorter test weeks halve crew walking range and starve
    // the cross-map kill/entry chases the war telemetry counts.
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    // The people bank's strides, as the app wires them: a Kill's pursuit
    // runs at Run's stride, not Walk's.
    wire_app_people_bank(*w);
    long long kills_at_w15 = -1;
    int war_weeks_late = 0;
    int broke_eliminations = 0;
    std::array<bool, 4> was_active{};
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        was_active[g] = w->gangs()[g].active;
    while (w->week() < 25 && w->outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) w->advance(0.25);
        if (guard >= 30000) break;
        if (w->week() == 15) kills_at_w15 = w->telemetry().kills;
        if (w->week() >= 15) {
            // Late-war liveness: any AI gang still at Aggression/War.
            bool hot = false;
            for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
                if (!w->gangs()[g].active || w->gangs()[g].human) continue;
                for (std::size_t i = 0; i < 4; ++i)
                    if (i != g && w->gangs()[g].stance[i] >=
                                      goc::core::kStanceAggression)
                        hot = true;
            }
            if (hot) ++war_weeks_late;
        }
        // A bankruptcy elimination = a gang lost with cash < 0 (the
        // attrition-walkover signature; war losses eliminate via boss/
        // strength gates instead).
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
            if (was_active[g] && !w->gangs()[g].active) {
                if (w->gangs()[g].cash < 0) ++broke_eliminations;
                was_active[g] = false;
            }
    }
    const long long late_kills =
        kills_at_w15 >= 0 ? w->telemetry().kills - kills_at_w15 : -1;
    std::printf("  week %u: lifetime kills %lld defections %lld | late "
                "war-weeks %d late kills %lld | broke eliminations %d\n",
                w->week(), w->telemetry().kills, w->telemetry().defections,
                war_weeks_late, late_kills, broke_eliminations);
    EXPECT(w->week() >= 25 || w->outcome() != goc::core::Outcome::None);
    // The authored war must survive past the round-2 decay horizon
    // (weeks 18-31 were entirely kill-free before the event feed).
    EXPECT(war_weeks_late > 0);
    // No gang billed itself into a negative-cash elimination.
    EXPECT_EQ(broke_eliminations, 0);
}

// QA round 4 item 4 (coordination) — the weekly hostility-window fold
// is POSITION-INDEPENDENT: a pure function of the two serialized arrays
// (book + window), no RNG / tick / world input. A mid-week save that
// restores those bytes replays the next fold byte-identically no matter
// where in the week it was taken. Also pins the fold ORDER contract
// (w 0..3 outer, rival 0..3 inner, floor 106 AFTER EACH add
// — non-linear from a sub-floor book, so the order is behavior).
GOC_TEST(gangai_hostility_fold_position_independent) {
    using goc::core::GangDef;
    auto make = [] {
        std::vector<GangDef> gs(4);
        for (auto& g : gs) g.active = true;
        gs[0].human = true;
        // A deliberately awkward state: sub-floor book rows + a mixed
        // window with saturating sums.
        gs[1].hostility = {20, 128, 200, 90};
        gs[1].hostility_window = {{{0, 0, 16, 32},
                                   {8, 0, 240, 0},
                                   {0, 0, 16, 64},
                                   {255, 0, 0, 1}}};
        return gs;
    };
    // Fold A: straight from the constructed state.
    auto ga = make();
    goc::core::gang_fold_hostility_window(ga[1], 1);
    // Fold B: "mid-week reload" — serialize/restore ONLY what GOCS v14
    // carries (the book + the window bytes) into a fresh gang, then fold.
    auto gb = make();
    GangDef fresh;
    fresh.active = true;
    fresh.hostility = gb[1].hostility;
    fresh.hostility_window = gb[1].hostility_window;
    goc::core::gang_fold_hostility_window(fresh, 1);
    EXPECT(ga[1].hostility == fresh.hostility);
    EXPECT(ga[1].hostility_window == fresh.hostility_window);
    // Order pin (hand-computed, add-THEN-floor per §3.4): rival 0 book 20
    // folds 0,8,0,255 -> 20+0=20 floors to 106, 114, 114, 255-cap.
    // Rival 2: 200+16=216, +240 caps 255, stays. Rival 3: 90+32=122 (no
    // floor), +0, +64=186, +1=187 — the sub-floor lift on rival 0 is what
    // makes the w-outer order part of the contract.
    EXPECT_EQ(static_cast<int>(ga[1].hostility[0]), 255);
    EXPECT_EQ(static_cast<int>(ga[1].hostility[2]), 255);
    EXPECT_EQ(static_cast<int>(ga[1].hostility[3]), 187);
    // The head zeroed and the rows shifted down one week.
    EXPECT_EQ(static_cast<int>(ga[1].hostility_window[0][2]), 0);
    EXPECT_EQ(static_cast<int>(ga[1].hostility_window[1][2]), 16);
    EXPECT_EQ(static_cast<int>(ga[1].hostility_window[2][2]), 240);
    EXPECT_EQ(static_cast<int>(ga[1].hostility_window[3][2]), 16);
}

// QA round 4 P3-d — the hostility FEED-SITE enumeration as a test.
// re-pin (see gang.h): retail's +0x52C window has NO live writer — the
// bump 0x462530 is referenced only from 7 vtable slots (+0x124 of person-
// family vtables) and the sole [reg+0x124] dispatch (0x4B5B90) runs
// Business_SetTradingFlag 0x627F70 on legal-business items — so the old
// +16 window echo (kills, asset violence, racket flips) was invented
// and is gone: the whole in-week feed is the direct book bumps below
// (0x40524A -> 0x6DF6E0), human and AI victims alike, never the window.
GOC_TEST(gangai_hostility_feed_site_enumeration) {
    using goc::core::GangDef;
    std::vector<GangDef> gs(4);
    for (auto& g : gs) g.active = true;
    gs[0].human = true;
    struct Site {
        const char* cause;
        int direct;
    };
    // The kill paths (+33, victim->killer) and the
    // executors' retail constants (end-to-end in
    // violence_ai8_direct_hostility_per_incident).
    static const Site kDirect[] = {
        {"combat kill", 33},           {"blast kill", 33},
        {"captive murdered", 33},      {"gang business bombed", 100},
        {"gang business torched", 66}, {"gang business smashed", 33},
        {"front raided", 12},          {"member assaulted", 16},
        {"member kidnapped", 16},      {"member held prisoner", 16},
    };
    for (const Site& s : kDirect) {
        for (int victim : {0, 1}) {
            gs[static_cast<std::size_t>(victim)].hostility[3] = 50;
            const auto win =
                gs[static_cast<std::size_t>(victim)].hostility_window;
            goc::core::gang_hostility_direct(gs, victim, 3, s.direct, s.cause);
            EXPECT_EQ(static_cast<int>(
                          gs[static_cast<std::size_t>(victim)].hostility[3]),
                      std::max(106, 50 + s.direct));
            EXPECT(gs[static_cast<std::size_t>(victim)].hostility_window ==
                   win);
        }
    }
    // The raid's tag-30 arm: the gang object's own raw vt+0x6C — no floor.
    gs[1].hostility[3] = 50;
    goc::core::gang_hostility_raw_add(gs, 1, 3, 16, "gang premises raided");
    EXPECT_EQ(static_cast<int>(gs[1].hostility[3]), 66);
    // No site touched any window row.
    for (const auto& g : gs)
        for (const auto& row : g.hostility_window)
            for (std::uint8_t v : row) EXPECT_EQ(static_cast<int>(v), 0);
    std::printf("  %zu direct sites pinned (no window echo)\n",
                sizeof(kDirect) / sizeof(kDirect[0]));
}

// (QA round 4) — the difficulty cap counts CAPTIVES: hiring must not
// backfill custody outflow, or every acquittal wave returns the roster
// over the cap (round-3 soak: g2 at 81-84/80 for weeks 18-31). Cycle
// arrest waves for 15 short weeks, then release everyone: the roster
// (free + captive) must never exceed the Normal cap.
GOC_TEST(gangai_recruit_cap_holds_across_custody_cycles) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    w->set_opponents_ai(1);   // Normal band: cap 80
    auto& all =
        const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    std::size_t tg = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { tg = g; break; }
    EXPECT(tg != SIZE_MAX);
    if (tg == SIZE_MAX) return;
    // Rich + eager: the hire loop always wants more heads.
    w->debug_set_gang_cash(tg, 500000);

    const auto census = [&](int& members, int& captives) {
        members = captives = 0;
        for (const auto& e : all) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (e.gang != static_cast<int>(tg)) continue;
            if (!((e.raw_tag >= 26 && e.raw_tag <= 31) ||
                  e.source_section == 0xFF))
                continue;
            if (e.custody) ++captives;
            else ++members;
        }
    };
    int over_cap_weeks = 0, max_total = 0;
    for (int wk = 0; wk < 15; ++wk) {
        // Arrest wave every 3rd week: 4 more free members into custody;
        // release wave every 5th (acquittals coming home).
        if (wk % 3 == 1) {
            int marked = 0;
            for (auto& e : all) {
                if (marked >= 4) break;
                if (e.kind != goc::core::EntityKind::Person || !e.alive)
                    continue;
                if (e.gang != static_cast<int>(tg) || e.custody) continue;
                if (e.raw_tag != 29 && e.source_section != 0xFF) continue;
                e.custody = true;
                ++marked;
            }
        }
        if (wk % 5 == 4) {
            for (auto& e : all)
                if (e.kind == goc::core::EntityKind::Person &&
                    e.gang == static_cast<int>(tg) && e.custody)
                    e.custody = false;
        }
        roll_weeks(*w, 1);
        int members = 0, captives = 0;
        census(members, captives);
        if (members + captives > 80) ++over_cap_weeks;
        if (members + captives > max_total) max_total = members + captives;
    }
    // Final release: everyone comes home — still at or under the cap.
    for (auto& e : all)
        if (e.kind == goc::core::EntityKind::Person &&
            e.gang == static_cast<int>(tg) && e.custody)
            e.custody = false;
    int members = 0, captives = 0;
    census(members, captives);
    std::printf("  15 wks of custody cycles: peak roster %d, over-cap weeks "
                "%d, final %d/80\n",
                max_total, over_cap_weeks, members + captives);
    EXPECT_EQ(over_cap_weeks, 0);
    EXPECT(members + captives <= 80);
}

// (QA round 4) — the AI purchase lanes leave the $500 survival
// cushion in the treasury: no weapons/vehicle/bribe buy may spend the gang
// into the broke-elimination band (round-3 starved runs: $500 buys at $52
// cash -> negative -> broke elimination by week 5-7).
GOC_TEST(gangai_purchases_respect_treasury_floor) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    std::size_t tg = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { tg = g; break; }
    EXPECT(tg != SIZE_MAX);
    if (tg == SIZE_MAX) return;

    auto* arm = const_cast<std::int32_t*>(w->armory(tg));

    // Case 1: $552 with a fat budget and an unarmed roster — the old lane
    // bought 5 pistols down to $52; the floor forbids ANY buy (spendable
    // $52 < one pistol).
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s) arm[s] = 0;
    w->debug_set_gang_cash(tg, 552);
    w->debug_set_gang_budget(tg, 5000);
    w->debug_run_ai_purchases(tg);
    std::printf("  $552 start: cash after purchases $%lld\n",
                static_cast<long long>(w->gangs()[tg].cash));
    EXPECT_EQ(static_cast<long long>(w->gangs()[tg].cash), 552ll);

    // Case 2: $1,100 buys down to EXACTLY the floor, never through it
    // (spendable $600 = 6 pistols).
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s) arm[s] = 0;
    w->debug_set_gang_cash(tg, 1100);
    w->debug_set_gang_budget(tg, 5000);
    w->debug_run_ai_purchases(tg);
    std::printf("  $1,100 start: cash after purchases $%lld\n",
                static_cast<long long>(w->gangs()[tg].cash));
    EXPECT(w->gangs()[tg].cash >= 500);

    // Case 3: the vehicle lane at $3,400 used to buy a $3,000 sedan down
    // to $400 — under the floor it waits for cash. Saturate the pistol
    // slot so the weapons lane stands down (rebalance denom 0) and the
    // vehicle decision is isolated.
    arm[0] = 200;
    w->debug_set_gang_cash(tg, 3400);
    w->debug_set_gang_budget(tg, 10000);
    w->debug_set_gang_need_vehicles(tg, true);
    const int garage0 = w->gangs()[tg].garage_vehicles;
    w->debug_run_ai_purchases(tg);
    std::printf("  $3,400 + need-vehicles: cash $%lld garage %d->%d\n",
                static_cast<long long>(w->gangs()[tg].cash), garage0,
                w->gangs()[tg].garage_vehicles);
    EXPECT_EQ(w->gangs()[tg].garage_vehicles, garage0);
    EXPECT(w->gangs()[tg].cash >= 500);
    // And with real headroom the lane still buys (a floor, not a freeze).
    w->debug_set_gang_cash(tg, 8000);
    w->debug_set_gang_budget(tg, 10000);
    w->debug_set_gang_need_vehicles(tg, true);
    w->debug_run_ai_purchases(tg);
    EXPECT(w->gangs()[tg].garage_vehicles > garage0);
    EXPECT(w->gangs()[tg].cash >= 500);
}

// The weekly plan gathers each crew at a rendezvous and releases the booked
// orders there: meetings form on the weekly boundary and the
// release counters move as the weeks run.
GOC_TEST(gangai_weekly_plan_musters_meetings) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(600);
    w->scheduler().set_speed_level(0);

    // Roll the first weekly boundary, then look IMMEDIATELY: the muster
    // meetings are alive before the crews finish walking in.
    roll_weeks(*w, 1);
    const std::size_t live0 = w->meetings().meetings().size();
    std::printf("  meetings live right after week 1: %zu\n", live0);
    EXPECT(live0 > 0);

    // Two more weeks: crews checked in, orders released.
    roll_weeks(*w, 2);
    std::printf("  releases=%d promotions=%d banked=%lld\n",
                w->meetings().releases, w->meetings().promotions,
                static_cast<long long>(w->meetings().banked));
    EXPECT(w->meetings().releases > 0);
}

// SG5-05 (QA round 6) — the designated boss is NOT a field unit. Retail's
// gang leader is the kind-30 GangCommand object (ctor 0x6CAB20 chains the
// person base 0x460120); mission teams draft from the pool/member rosters
// only (0x6DA6D0/0x6CC190) and the kill-the-leader order 60 targets HIM at
// his HQ. The recode planner used to field him like any tag-31 — bosses
// walked solo attack legs into rival HQs and every Scene1 war triple-
// decapitated by week 11 (the wave-6 auditor's s20 walkover). Pin: across
// the early war weeks no designated boss ever holds an auto-issued order.
GOC_TEST(gangai_designated_boss_never_fielded) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    int boss_auto_orders = 0, weeks_checked = 0;
    for (int wk = 1; wk <= 4; ++wk) {
        roll_weeks(*w, 1);
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            if (g == human || !w->gangs()[g].active) continue;
            const std::uint32_t b1 = w->designated_boss_index1(g);
            if (b1 == 0 || b1 > w->entities().all().size()) continue;
            const auto& boss = w->entities().all()[b1 - 1];
            if (!boss.alive) continue;
            ++weeks_checked;
            const auto* q = w->orders().queue(b1 - 1);
            if (q && q->has_current() &&
                (q->current()->flags & goc::core::kOrderAutoIssued))
                ++boss_auto_orders;
        }
    }
    std::printf("  boss-weeks checked=%d auto-issued orders on a designated "
                "boss=%d\n",
                weeks_checked, boss_auto_orders);
    EXPECT(weeks_checked > 0);
    EXPECT_EQ(boss_auto_orders, 0);
}

// SG5-03 (QA round 6) — the retail 0x460300 §6-7 satisfaction ladder with
// the wage-demand ratchet: a $24 hood ratchets his expectation to the $50
// rank base (44 < 50) and bleeds -16/wk (ratio 48%); a $32 hood does not
// ratchet (52 >= 50) and heals +4 (diff 0); wage-0 authored members only
// heal. Pinned through a quiet full-pay rollover so gang_finance's crew
// hits stay out of the frame.
GOC_TEST(gangai_morale_demand_ratchet_bands) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    std::size_t tg = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { tg = g; break; }
    EXPECT(tg != SIZE_MAX);
    if (tg == SIZE_MAX) return;
    // A fat treasury guarantees pay level 2 (no crew-wide ladder hits).
    w->debug_set_gang_cash(tg, 500000);
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t cheap = SIZE_MAX, fair = SIZE_MAX, authored = SIZE_MAX;
    for (std::size_t i = 0; i < ents.size(); ++i) {
        auto& e = ents[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || e.custody)
            continue;
        if (e.gang != static_cast<int>(tg)) continue;
        if (e.raw_tag != 29) continue;
        if (cheap == SIZE_MAX) {
            e.wage = 24;
            e.loyalty = 128;
            cheap = i;
        } else if (fair == SIZE_MAX) {
            e.wage = 32;
            e.loyalty = 128;
            fair = i;
        } else if (authored == SIZE_MAX && e.wage == 0) {
            e.loyalty = 128;
            authored = i;
        }
    }
    EXPECT(cheap != SIZE_MAX);
    EXPECT(fair != SIZE_MAX);
    if (cheap == SIZE_MAX || fair == SIZE_MAX) return;
    // Re-pin (2026-11-12): set-up lines only, the assertions below are
    // untouched. The pass now reads the hood's stored demand +0x9A and his
    // full role figure (0x460300 L106-L137), where it took the bare rank base
    // for both. Scene1's hoods author a demand of 67..177 with skills to
    // match, so the two subjects are put on what this case is about: a demand
    // equal to the wage and a figure equal to the $50 rank base (no
    // Intelligence, no skill, no feeling for their own gang).
    for (const std::size_t i : {cheap, fair}) {
        auto& e = ents[i];
        e.wage_demand = e.wage;
        e.intelligence = 0;
        e.stealth = e.intimidation = e.firearms = e.business = e.organisation = 0;
        e.skills_aux = {0, 0, 0, 0, 0};
        e.attitude_hostility[tg] = 0;
        e.attitude_fear[tg] = 0;
    }
    roll_weeks(*w, 1);
    // Scene1 opens at war — a subject killed/arrested mid-week just skips
    // its assert (the bands are deterministic for survivors).
    const auto still_in = [&](std::size_t i) {
        return ents[i].alive && !ents[i].custody &&
               ents[i].gang == static_cast<int>(tg);
    };
    std::printf("  after 1 full-pay week: $24 hood loyalty %u (128-16=112), "
                "$32 hood %u (128+4=132)%s\n",
                ents[cheap].loyalty, ents[fair].loyalty,
                authored != SIZE_MAX ? " (+ authored heals)" : "");
    if (still_in(cheap))
        EXPECT_EQ(static_cast<int>(ents[cheap].loyalty), 112);
    if (still_in(fair))
        EXPECT_EQ(static_cast<int>(ents[fair].loyalty), 132);
    if (authored != SIZE_MAX && still_in(authored))
        EXPECT_EQ(static_cast<int>(ents[authored].loyalty), 132);
}
