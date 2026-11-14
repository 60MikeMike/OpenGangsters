// Gang lifecycle & diplomacy fix-wave tests (items):
//   1. authored sections 6-9 diplomacy/treasury detail applied at load
//      (war/stance matrix + reserve cash + armory budget dwords — I3/I4);
//   2. the retail 9-word armory price table;
//   3. player war/truce mutating the SIM stance/hostility books (D15);
//   4. AI-gang succession/elimination 0x6D1410 making WinEliminate
//      reachable (A5);
//   5. task-24 home/asset defense details from stance_aggr (G24/D10).
// Oracle: (authored words per installed scene).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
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

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// First tag-31 of a gang in store order = the designated boss (the same
// scan World::finalize_load latches).
std::size_t designated_boss(const goc::core::World& w, std::size_t g) {
    // The world's own latch: the authored sections 6-9 boss where the exact
    // gang walk provided one (scenario/victory lane), else the first tag-31.
    // Scanning for "any tag-31 of the gang" is no longer equivalent — the
    // section-15 field lieutenants of a gang precede its authored boss in
    // store order.
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 == 0 || b1 > w.entities().all().size()) return SIZE_MAX;
    return static_cast<std::size_t>(b1 - 1);
}

int alive_members(const goc::core::World& w, std::size_t g) {
    int n = 0;
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive && !e.custody &&
            e.gang == static_cast<int>(g))
            ++n;
    return n;
}

}  // namespace

// --- Item 3: sections 6-9 authored diplomacy + treasury detail at load. ---
// Scene1 ships the scripted three-vs-one opening (probe_gangdiplo.py /
//): gangs 0-2 mutually Alliance, everyone at War with
// gang 3; g0 armory dwords {2,10,3,3,6,3}; g0 reserve 19415.
GOC_TEST(gangdiplo_authored_matrix_applied_scene1) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& g = w->gangs();
    EXPECT(g.size() >= 4);
    if (g.size() < 4) return;
    EXPECT_EQ(static_cast<int>(g[0].stance[1]), goc::core::kStanceAlliance);
    EXPECT_EQ(static_cast<int>(g[0].stance[2]), goc::core::kStanceAlliance);
    EXPECT_EQ(static_cast<int>(g[0].stance[3]), goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(g[1].stance[0]), goc::core::kStanceAlliance);
    EXPECT_EQ(static_cast<int>(g[3].stance[0]), goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(g[3].stance[1]), goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(g[3].stance[2]), goc::core::kStanceWar);
    // Hostility book seeded at the stance anchors {106,...,238}.
    EXPECT_EQ(static_cast<int>(g[0].hostility[1]), 106);
    EXPECT_EQ(static_cast<int>(g[0].hostility[3]), 238);
    EXPECT_EQ(static_cast<int>(g[3].hostility[0]), 238);
    // +0x81E is ctor-zero on a scenario load; retail's first pass
    // reads the row as a rise and halves it (measured).
    EXPECT_EQ(static_cast<int>(g[0].hostility_snapshot[3]), 0);
    // Stale authored +0x4C7 aggr words applied verbatim (g0: 12,12,12,7).
    EXPECT_EQ(static_cast<int>(g[0].stance_aggr[3]), 7);
    // The authored SELF bytes land too (probe_gangdiplo.py: g0 raw
    // 0x04000002 -> self Cease-fire, g3 raw 0x01040404 -> self Peace) — the
    // anchors the rivals' quiet-week decay reads; never mirrored on the
    // display matrix (relation(a,a) stays neutral).
    EXPECT_EQ(static_cast<int>(g[0].stance[0]), goc::core::kStanceCeaseFire);
    EXPECT_EQ(static_cast<int>(g[3].stance[3]), goc::core::kStancePeace);
    EXPECT_EQ(static_cast<int>(g[0].stance_aggr[0]), 12);
    EXPECT_EQ(static_cast<int>(g[3].stance_aggr[3]), 2);
    EXPECT_EQ(w->relation(0, 0), 0);
    // Armory budget dwords -> stocks; reserve -> the AI spend cap.
    EXPECT_EQ(w->armory(0)[0], 2);
    EXPECT_EQ(w->armory(0)[1], 10);
    EXPECT_EQ(w->armory(0)[5], 3);
    EXPECT_EQ(static_cast<long long>(g[0].ledger.ai_budget), 19415);
    // Diplomacy-page display derives from the authored matrix.
    const std::size_t h = human_gang(*w);
    EXPECT_EQ(h, 0u);
    EXPECT_EQ(w->relation(h, 1), 2);    // Alliance
    EXPECT_EQ(w->relation(h, 3), -2);   // AT WAR
    std::printf("  scene1: g0 stances %d/%d/%d aggr3=%d armory0={%d,%d,..}"
                " budget=%lld\n",
                g[0].stance[1], g[0].stance[2], g[0].stance[3],
                g[0].stance_aggr[3], w->armory(0)[0], w->armory(0)[1],
                static_cast<long long>(g[0].ledger.ai_budget));
}

// Scene9 ships an all-Cease-fire matrix — the anchors land at 172.
GOC_TEST(gangdiplo_authored_matrix_applied_scene9) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene9");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& g = w->gangs();
    EXPECT(g.size() >= 4);
    if (g.size() < 4) return;
    EXPECT_EQ(static_cast<int>(g[0].stance[1]), goc::core::kStanceCeaseFire);
    EXPECT_EQ(static_cast<int>(g[1].stance[2]), goc::core::kStanceCeaseFire);
    EXPECT_EQ(static_cast<int>(g[0].hostility[1]), 172);
    // g3's row toward the human is Cease-fire, toward itself Peace — the
    // self byte must NOT leak into a rival slot (and it is no
    // longer discarded as filler: it is the anchor rivals decay toward).
    EXPECT_EQ(static_cast<int>(g[3].stance[0]), goc::core::kStanceCeaseFire);
    EXPECT_EQ(static_cast<int>(g[3].stance[3]), goc::core::kStancePeace);
}

// The relations_ display mirror carries ONE encoding everywhere —
// 2 - stance (Alliance 2 / Peace 1 / Cease-fire 0 / Aggression -1 / War
// -2). The load wrote Peace 0 and folded Cease-fire into -1, the stance
// pass wrote Alliance 1 / Peace 0, the player setter this one.
GOC_TEST(gangdiplo_relation_mirror_one_encoding_ai17) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene10");   // an all-Peace authored matrix
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    const auto& g = w->gangs();
    EXPECT(g.size() >= 4);
    if (g.size() < 4) return;
    EXPECT_EQ(static_cast<int>(g[1].stance[2]), goc::core::kStancePeace);
    EXPECT_EQ(w->relation(1, 2), 1);   // old load code: 0
    const std::size_t h = human_gang(*w);
    const std::size_t r = h == 1 ? 2 : 1;
    const int want[5] = {2, 1, 0, -1, -2};
    for (int s = 0; s <= 4; ++s) {
        w->set_player_stance(h, r, s);
        EXPECT_EQ(w->relation(h, r), want[s]);
    }
    roll_weeks(*w, 1);
    for (std::size_t a = 0; a < 4; ++a) {
        if (g[a].human || !g[a].active) continue;
        for (std::size_t b = 0; b < 4; ++b)
            if (b != a && g[b].active)
                EXPECT_EQ(w->relation(a, b), 2 - static_cast<int>(g[a].stance[b]));
    }
}

// --- Item 4: the retail 9-word price table (city+0x2542). ---
GOC_TEST(gangdiplo_armory_prices_retail_table) {
    using goc::core::World;
    EXPECT_EQ(World::armory_price(0), 100);    // pistol, word[4773]
    EXPECT_EQ(World::armory_price(1), 2000);   // shotgun, word[4770]
    EXPECT_EQ(World::armory_price(2), 750);    // tommy, word[4771]
    EXPECT_EQ(World::armory_price(3), 3000);   // sedan, word[4775] (cheap car)
    EXPECT_EQ(World::armory_price(4), 750);    // bomb, word[4772]
    EXPECT_EQ(World::armory_price(5), 3000);   // armour, word[4769]
}

// --- Item 2: the player's diplomacy commit (cmd 45 -> 0x74EF40). -----------
// (RE-PINNED — the old pin encoded the retail-absent rival War write,
// the >= 222 hostility poke and the instant truce): 0x74EF40 writes ONLY
// the local gang's (pending -> committed by the human's weekly turn ahead
// of every AI think) stance byte. The rival's book and stance are untouched
// at the declaration; it answers through its own weekly pressure matrix —
// Peace vs a War counter-stance books +64 a quiet week (minus the calm
// damper), so the ally drifts Peace -> Cease-fire over two weeks while the
// human's own War holds.
GOC_TEST(gangdiplo_ai5_declaration_writes_own_stance_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    const std::size_t h = human_gang(*w);
    const std::size_t r = h == 1 ? 2 : 1;   // an authored ALLY of the human
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const std::uint8_t r_stance0 = gangs[r].stance[h];
    const std::uint8_t r_book0 = gangs[r].hostility[h];
    const std::uint8_t r_aggr0 = gangs[r].stance_aggr[h];
    const std::uint8_t h_book0 = gangs[h].hostility[r];
    EXPECT_EQ(static_cast<int>(r_stance0), goc::core::kStanceAlliance);

    // Declare war: the human's byte + aggr mirror (22) only.
    w->set_player_stance(h, r, goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(gangs[h].stance[r]), goc::core::kStanceWar);
    EXPECT_EQ(static_cast<int>(gangs[h].stance_aggr[r]), 22);
    EXPECT_EQ(static_cast<int>(gangs[h].hostility[r]), h_book0);
    EXPECT_EQ(gangs[r].stance[h], r_stance0);
    EXPECT_EQ(gangs[r].hostility[h], r_book0);
    EXPECT_EQ(gangs[r].stance_aggr[h], r_aggr0);
    EXPECT_EQ(w->relation(h, r), -2);   // display mirror

    // The ally answers through the pressure matrix, not a forced byte.
    // Three weeks, not two (re-pin): with +0x81E at 0 the first
    // 0x6DD950 pass takes the rising branch, which has no pressure term, so
    // the answer starts a pass later (0x6DD950 per).
    roll_weeks(*w, 3);
    std::printf("  after 3 weeks: rival stance=%u hostility=%u (was %u/%u)\n",
                gangs[r].stance[h], gangs[r].hostility[h], r_stance0, r_book0);
    EXPECT(gangs[r].stance[h] >= goc::core::kStanceCeaseFire);
    EXPECT(gangs[r].hostility[h] > r_book0);
    EXPECT_EQ(static_cast<int>(gangs[h].stance[r]), goc::core::kStanceWar);

    // Softer levels: own byte + aggr only, no nudge of either book; the
    // old set_relation(+1) "instant truce" is a display write now.
    const std::uint8_t r_stance1 = gangs[r].stance[h];
    const std::uint8_t r_book1 = gangs[r].hostility[h];
    const std::uint8_t h_book1 = gangs[h].hostility[r];
    w->set_player_stance(h, r, goc::core::kStancePeace);
    EXPECT_EQ(static_cast<int>(gangs[h].stance[r]), goc::core::kStancePeace);
    EXPECT_EQ(static_cast<int>(gangs[h].stance_aggr[r]), 7);
    EXPECT_EQ(gangs[h].hostility[r], h_book1);
    EXPECT_EQ(gangs[r].stance[h], r_stance1);
    EXPECT_EQ(gangs[r].hostility[h], r_book1);
    w->set_relation(h, r, 1);
    EXPECT_EQ(static_cast<int>(gangs[h].stance[r]), goc::core::kStancePeace);
    EXPECT_EQ(gangs[r].stance[h], r_stance1);
    EXPECT_EQ(gangs[r].hostility[h], r_book1);
    EXPECT_EQ(w->relation(h, r), 1);
}

// --- Item 1: bankruptcy elimination frees the slot -> WinEliminate. -------
// A negative treasury can never pass the cash >= 2000 survival gate
// (0x6D1410 lines 340-342), so all three AI gangs collapse at the rollover:
// members orphaned, rackets/claims freed, and the victory evaluator's
// live_opp == 0 branch fires the primary win of every stock scene.
GOC_TEST(gangdiplo_bankrupt_ai_gangs_eliminated_wineliminate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::size_t h = human_gang(*w);
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != h) w->debug_set_gang_cash(g, -50000);
    roll_weeks(*w, 1);
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == h) continue;
        EXPECT(!w->gangs()[g].active);
        EXPECT_EQ(alive_members(*w, g), 0);           // orphaned to gang 15
        EXPECT_EQ(w->grid()->claimed_blocks(static_cast<int>(g)), 0);
        EXPECT_EQ(w->armory(g)[0], 0);                // arsenal seized
    }
    // No premises/rackets left bound to the dead gangs.
    for (const auto& c : w->grid()->cells()) {
        if (c.racket_gang >= 0)
            EXPECT_EQ(c.racket_gang, static_cast<int>(h));
        if (c.premises && c.premises->owner_gang >= 0)
            EXPECT_EQ(c.premises->owner_gang, static_cast<int>(h));
    }
    // SG5-06 (QA round 6): tombstone diplomacy hygiene — every surviving
    // book row toward an eliminated gang is neutralized (106 floor / Peace
    // stance / cleared event windows), BOTH directions, so no consumer or
    // telemetry surface inherits pinned 255/War ghosts (rE wks 46-58).
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == h) continue;
        EXPECT_EQ(static_cast<int>(w->gangs()[h].hostility[g]), 106);
        EXPECT_EQ(static_cast<int>(w->gangs()[h].stance[g]),
                  static_cast<int>(goc::core::kStancePeace));
        EXPECT_EQ(static_cast<int>(w->gangs()[g].hostility[h]), 106);
        EXPECT_EQ(static_cast<int>(w->gangs()[g].stance[h]),
                  static_cast<int>(goc::core::kStancePeace));
        for (const auto& row : w->gangs()[h].hostility_window)
            EXPECT_EQ(static_cast<int>(row[g]), 0);
    }
    std::printf("  outcome after elimination week: %d\n",
                static_cast<int>(w->outcome()));
    EXPECT(w->outcome() == goc::core::Outcome::WinEliminate);
    EXPECT(w->gangs()[h].active);   // the human gang is untouched
}

// 0x666F40's liveOpp counts an enabled rival only while at least
// ONE side's stance byte (gang+1211+idx) is non-Alliance — mutual allies
// are no opposition. Scene1 opens gangs 0-2 allied, all at War with gang 3:
// with gang 3 gone and both alliances standing, Eliminate Competition is
// already won (the old port demanded gangs 1 and 2 die too). Either side
// breaking an alliance turns that ally back into a live opponent.
GOC_TEST(gangdiplo_flow1_mutual_allies_not_live_opponents) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& g = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    EXPECT(g.size() >= 4);
    if (g.size() < 4) return;
    const std::size_t h = human_gang(*w);
    EXPECT_EQ(h, 0u);
    using goc::core::Outcome;
    // Opening: gang 3 alive and at War -> no outcome yet.
    EXPECT(w->evaluate_weekly_outcome() == Outcome::None);
    // Gang 3 eliminated, gangs 1/2 still active mutual allies -> the win.
    g[3].active = false;
    EXPECT(g[1].active && g[2].active);
    EXPECT(w->evaluate_weekly_outcome() == Outcome::WinEliminate);
    // Gang 1 cools its side to Peace: one non-zero byte makes it count.
    g[1].stance[h] = goc::core::kStancePeace;
    EXPECT(w->evaluate_weekly_outcome() == Outcome::None);
    g[1].stance[h] = goc::core::kStanceAlliance;
    EXPECT(w->evaluate_weekly_outcome() == Outcome::WinEliminate);
    // The HUMAN's side alone breaking the pact counts just the same.
    g[h].stance[2] = goc::core::kStanceWar;
    EXPECT(w->evaluate_weekly_outcome() == Outcome::None);
    g[h].stance[2] = goc::core::kStanceAlliance;
    // An inactive (eliminated) non-ally never counts either way.
    g[3].stance[h] = goc::core::kStanceWar;
    EXPECT(w->evaluate_weekly_outcome() == Outcome::WinEliminate);
}

// --- Item 1: boss death with competitive stats -> succession, not death. --
// The designated boss (first tag-31) dies; the gang passes the strength/
// territory/cash gates, so a successor takes over: the gang stays active,
// keeps its claims, and pays the proportional split (cash scales by
// 100*survivors/(survivors+fallen) — the flat-model reading of the
// 100*new/old dword split).
GOC_TEST(gangdiplo_boss_death_succession) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();   // this fixture pins one pass from its own stage
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::size_t h = human_gang(*w);

    // Pick the AI gang that passes the competitive gates (mirrors the
    // pass's own min/max math over the other live gangs).
    std::size_t victim_gang = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == h) continue;
        const int s = alive_members(*w, g) - 1;   // minus the boss
        const int t = w->grid()->claimed_blocks(static_cast<int>(g));
        int min_s = 10000, max_s = 0, min_t = 10000, max_t = 0;
        for (std::size_t i = 0; i < w->gangs().size() && i < 4; ++i) {
            if (i == g) continue;
            const int si = alive_members(*w, i);
            const int ti = w->grid()->claimed_blocks(static_cast<int>(i));
            min_s = std::min(min_s, si); max_s = std::max(max_s, si);
            min_t = std::min(min_t, ti); max_t = std::max(max_t, ti);
        }
        if (s >= min_s && s >= max_s / 5 && t >= min_t && t >= max_t / 5 &&
            s >= 3 && designated_boss(*w, g) != SIZE_MAX) {
            victim_gang = g;
            break;
        }
    }
    if (victim_gang == SIZE_MAX) {
        std::printf("  (skipped: no competitive AI gang on this install)\n");
        return;
    }
    const std::size_t boss = designated_boss(*w, victim_gang);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[boss].alive = false;   // the hit on the gang leader
    const std::int64_t cash0 = w->gangs()[victim_gang].cash;
    const auto profile0 = w->gangs()[victim_gang].profile;

    roll_weeks(*w, 1);
    const auto& gd = w->gangs()[victim_gang];
    std::printf("  gang %zu after boss death: active=%d cash %lld -> %lld\n",
                victim_gang, gd.active ? 1 : 0,
                static_cast<long long>(cash0), static_cast<long long>(gd.cash));
    EXPECT(gd.active);                       // survived under a successor
    EXPECT(gd.cash < cash0);                 // the proportional split cost
    // ... but only the boss line's share, on top of the week's wages.
    EXPECT(gd.cash + static_cast<std::int64_t>(w->last_week().gang_ledgers[victim_gang].wages_paid) >
           cash0 * 85 / 100);
    // A live leader exists again (an heir was promoted or a spare tag-31
    // stepped up), and the successor rolled a ctor-table profile
    // (authored profiles apply at load only).
    bool live_boss = false;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.alive &&
            e.raw_tag == 31 && e.gang == static_cast<int>(victim_gang))
            live_boss = true;
    EXPECT(live_boss);
    static const std::uint8_t kCtorProfiles[24][7] = {
        {10, 2, 0, 191, 63, 63, 0},   {10, 4, 2, 191, 126, 127, 0},
        {10, 0, 1, 127, 80, 63, 0},   {10, 12, 3, 191, 50, 127, 0},
        {5, 2, 1, 63, 80, 191, 0},    {5, 4, 3, 63, 126, 127, 0},
        {5, 0, 0, 63, 126, 63, 0},    {0, 12, 1, 63, 100, 255, 0},
        {10, 0, 2, 191, 63, 127, 1},  {10, 12, 1, 191, 192, 63, 1},
        {5, 4, 0, 191, 126, 191, 1},  {5, 8, 2, 63, 191, 63, 1},
        {5, 0, 3, 127, 126, 63, 1},   {5, 4, 2, 63, 63, 191, 1},
        {0, 0, 0, 127, 192, 127, 1},  {0, 8, 3, 63, 191, 127, 1},
        {5, 2, 1, 127, 126, 127, 2},  {5, 0, 1, 63, 192, 127, 2},
        {0, 4, 1, 63, 192, 191, 2},   {0, 8, 1, 0, 255, 0, 2},
        {0, 12, 1, 127, 192, 127, 2}, {0, 8, 1, 63, 192, 63, 2},
        {0, 4, 1, 0, 255, 191, 2},    {0, 0, 1, 63, 192, 127, 2}};
    bool rolled = false;
    for (const auto& row : kCtorProfiles)
        if (std::memcmp(row, gd.profile.data(), 7) == 0) rolled = true;
    std::printf("  successor profile {%u,%u,%u,%u,%u,%u,%u} (was authored "
                "{%u,%u,...}), ctor-row=%d\n",
                gd.profile[0], gd.profile[1], gd.profile[2], gd.profile[3],
                gd.profile[4], gd.profile[5], gd.profile[6], profile0[0],
                profile0[1], rolled ? 1 : 0);
    EXPECT(rolled);
}

// --- Item 5: task-24 defense details posted from stance_aggr. -------------
GOC_TEST(gangdiplo_home_defense_details_posted) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(600);
    w->scheduler().set_speed_level(0);
    const std::size_t h = human_gang(*w);
    roll_weeks(*w, 3);
    // The rollover recalls + re-plans the details through the crew musters;
    // give the meetings time to walk in and release the captured orders.
    w->debug_run_ticks(500);

    int guards = 0, patrols = 0, near_hq = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (e.gang < 0 || e.gang > 3 ||
            e.gang == static_cast<int>(h))
            continue;
        const auto* q = w->orders().queue(i);
        if (!q || !q->has_current()) continue;
        const auto* o = q->current();
        if (!(o->flags & goc::core::kOrderAutoIssued)) continue;
        if (o->kind == goc::core::OrderKind::GuardLocation) {
            ++guards;
            const auto& gd = w->gangs()[static_cast<std::size_t>(e.gang)];
            if (gd.hq_col >= 0 &&
                std::max(std::abs(static_cast<int>(o->dest_col) - gd.hq_col),
                         std::abs(static_cast<int>(o->dest_row) - gd.hq_row)) <=
                    2)
                ++near_hq;
        } else if (o->kind == goc::core::OrderKind::Patrol) {
            ++patrols;
        }
    }
    std::printf("  live defense details: guards=%d (near HQ %d) patrols=%d\n",
                guards, near_hq, patrols);
    EXPECT(guards + patrols > 0);   // rackets are no longer free pickings
    EXPECT(near_hq > 0);            // the home block is held
}
