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
    // S28 (main's approval): the same authored values, on their gun slots. Each word holds
    // one gun code (the hire 0x6D8D10 L39-L56, the dispatch arming 0x6DBFE0 L905-L960; the
    // loader 0x4474A0 reads them in order @0x4475E2..@0x447669): +0x32C twin pistols,
    // +0x330 pistols, +0x340 the sixth.
    EXPECT_EQ(w->armory(0)[goc::core::World::kArmoryTwinPistols], 2);
    EXPECT_EQ(w->armory(0)[goc::core::World::kArmoryPistol], 10);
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
                g[0].stance_aggr[3], w->armory(0)[goc::core::World::kArmoryTwinPistols],
                w->armory(0)[goc::core::World::kArmoryPistol],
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
    // SG5-06-TOMB: the rows toward each dying gang, before the rollover.
    struct Rows {
        std::uint8_t h_snap = 0, g_pending = 0;
        std::array<std::uint8_t, 4> h_window{};
    };
    std::array<Rows, 4> rows_before{};
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == h) continue;
        const auto& gh = w->gangs()[h];
        const auto& gg = w->gangs()[g];
        rows_before[g] = {gh.hostility_snapshot[g], gg.pending_stance[h], {}};
        for (std::size_t k = 0; k < 4; ++k) rows_before[g].h_window[k] = gh.hostility_window[k][g];
    }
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
    // SG5-06-TOMB (main's approval; re-pins SG5-06): retail's elimination writes no
    // book row. 0x65FA00 L396-L420 runs 0x6D1410 and then clears the enable byte; 0x6D1410's
    // failing gates go to LABEL_47 -> 0x6E01B0 (the gang's lists, orders and cell ties), which
    // touches no +0x18 book, +0x4BB / +0x4BF stance, +0x52C window or +0x81E snapshot. The
    // rows toward the dead gang come through as they stood; consumers gate on `active`. Pinned
    // on the rows nothing else writes in the elimination week: the human's snapshot and window
    // (no human writer) and the dead gang's pending row (setup only). The human's book
    // (the -4 decay), his live stance (the pending commit) and the dead gang's own book,
    // snapshot and stance (its stance machine in the opening plan run, ahead of the
    // succession) move by their own writers that week.
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (g == h) continue;
        const auto& gh = w->gangs()[h];
        const auto& gg = w->gangs()[g];
        EXPECT(!gg.active);
        EXPECT_EQ(static_cast<int>(gh.hostility_snapshot[g]), static_cast<int>(rows_before[g].h_snap));
        EXPECT_EQ(static_cast<int>(gg.pending_stance[h]), static_cast<int>(rows_before[g].g_pending));
        for (std::size_t k = 0; k < 4; ++k)
            EXPECT_EQ(static_cast<int>(gh.hostility_window[k][g]),
                      static_cast<int>(rows_before[g].h_window[k]));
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
// territory/cash gates of 0x6D1410, so its survive path runs
// (World::succession_survive): the pool walk releases every man whose loyalty is
// over Constants[126] (192, @0x6D1C9A), the first successor (heir 0x6D3810) rebuilds
// the gang's slot, and it takes Block = 100 * its +0x148 / the pool's count v194 of
// the cash (0x6D1410 L1012-L1184). The gang stays active under a new leader whose
// profile is the ctor's roll.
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
    // Re-pin (main's ruling): retail's share, 0x6D1410 L1012-L1184 (Block =
    // 100 * first successor's +0x148 / v194). This fixture's g2 pool v194 is 17; past the
    // loyalty test @0x6D1C9A (Constants[126] = 192, on the men's authored bytes) the walk
    // keeps 9, the heir among them, so 8 stay on the pool: Block = 100 * 8 / 17 = 47 (the
    // sim log: "pool 17, kept 9, ... share 47"). The cash at the
    // pass is not readable here, so both bounds are on cash0 (the old flat model's 85%
    // floor read 100 * survivors / (survivors + fallen)).
    {
        const std::int64_t kept = gd.cash + static_cast<std::int64_t>(
            w->last_week().gang_ledgers[victim_gang].wages_paid);
        std::printf("  cash + wages %lld (47%% of %lld is %lld)\n", static_cast<long long>(kept),
                    static_cast<long long>(cash0), static_cast<long long>(cash0 * 47 / 100));
        EXPECT(kept > cash0 * 40 / 100);
        EXPECT(kept < cash0 * 55 / 100);
    }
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
