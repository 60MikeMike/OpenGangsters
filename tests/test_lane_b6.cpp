// (batch 2, 2026-11-04): the AI / population / economy leftovers of
//  (the street look 0x6F66E0, the 0x6F76B0 threat slots and
// pick, event 21) and the GOCS v43 rung, then the later rows' pins.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/economy.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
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

std::vector<goc::core::GangDef>& gangs_of(goc::core::World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return SIZE_MAX;
}

std::size_t first_of(const goc::core::World& w, int gang, std::uint8_t tag,
                     std::size_t skip = SIZE_MAX) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i != skip && all[i].kind == EntityKind::Person &&
            all[i].gang == gang && all[i].raw_tag == tag && all[i].alive)
            return i;
    return SIZE_MAX;
}

// A run of `n` horizontally adjacent road (type 0) fine cells.
bool road_run(const goc::core::World& w, int n, int& col, int& row) {
    const auto* g = w.grid();
    if (!g) return false;
    const int fw = static_cast<int>(g->fine_width());
    const int fh = static_cast<int>(g->height() * 5);
    for (int y = 10; y < fh - 10; ++y)
        for (int x = 10; x < fw - 10 - n; ++x) {
            bool ok = true;
            for (int k = 0; k < n && ok; ++k) {
                const auto* c = g->at(static_cast<std::uint32_t>(x + k),
                                      static_cast<std::uint32_t>(y));
                ok = c && c->type == 0;
            }
            if (ok) { col = x; row = y; return true; }
        }
    return false;
}

void place(Entity& e, int col, int row) {
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = 48;
    e.sub_y = 48;
    e.aboard = false;
    e.custody = false;
}

std::size_t raw_count(goc::core::World& w, goc::core::TelegramKind k,
                      std::uint32_t reporter1) {
    std::size_t n = 0;
    for (const auto& ev : w.telegram_feed().raw())
        if (ev.kind == k && ev.reporter_index1 == reporter1) ++n;
    return n;
}

struct LookFixture {
    std::optional<goc::core::World> w;
    std::size_t hg = SIZE_MAX, rg = SIZE_MAX, looker = SIZE_MAX, cand = SIZE_MAX;
    int col = 0, row = 0;
    bool ok = false;
};

// The human gang's first hood looks along a road run at a rival hood two
// cells away; the rival's face is known to the human gang, the looker is
// sharp (Intelligence 255) and the rival careless (Stealth 0) — the roll
// cannot fail.
LookFixture look_fixture() {
    LookFixture f;
    f.w = world_of("Scene1");
    if (!f.w) return f;
    auto& w = *f.w;
    f.hg = human_gang(w);
    if (f.hg == SIZE_MAX) return f;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (g != f.hg && w.gangs()[g].active) { f.rg = g; break; }
    if (f.rg == SIZE_MAX) return f;
    f.looker = first_of(w, static_cast<int>(f.hg), 29);
    f.cand = first_of(w, static_cast<int>(f.rg), 29);
    if (f.looker == SIZE_MAX || f.cand == SIZE_MAX) return f;
    if (!road_run(w, 4, f.col, f.row)) return f;
    auto& all = people_of(w);
    place(all[f.looker], f.col, f.row);
    place(all[f.cand], f.col + 2, f.row);
    all[f.looker].intelligence = 255;
    all[f.cand].stealth = 0;
    all[f.cand].identity_known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(f.hg));
    f.ok = true;
    return f;
}

}  // namespace

// --- one ring scan spots a known rival -------------------------------
// 0x6F66E0: identity known (0x461600) + intelligence + rand % 63 > stealth +
// cooldown 0 → the tip 0x481000 from the LOOKER, the slot (+0x2C, count
// +1) and the cooldown 166 (vt+0x98 → 0x5D24F0) on the candidate; the bark
// is queued for the human's men. A second scan inside the cooldown re-slots
// (vt+0x40 0x6F6AC0 is false while the cooldown runs) but files nothing.
GOC_TEST(ai12_street_look_tips_once_per_cooldown) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    w.telegram_feed().raw().clear();
    (void)w.take_street_look_barks();
    w.debug_street_look_ring(f.looker);
    const std::uint32_t l1 = static_cast<std::uint32_t>(f.looker) + 1;
    EXPECT_EQ(raw_count(w, goc::core::TelegramKind::SeenRival, l1), 1u);
    EXPECT_EQ(static_cast<int>(all[f.cand].seen_cooldown[f.hg]), 0xA6);
    EXPECT(all[f.looker].threat_count >= 1);
    bool slotted = false;
    for (unsigned k = 0; k < all[f.looker].threat_count; ++k)
        slotted = slotted || all[f.looker].threat[k] == f.cand + 1;
    EXPECT(slotted);
    const auto barks = w.take_street_look_barks();
    EXPECT_EQ(barks.size(), 1u);
    if (!barks.empty()) {
        EXPECT_EQ(barks[0].entity_index, static_cast<std::uint32_t>(f.looker));
        EXPECT(barks[0].bark == 2 || barks[0].bark == 3);
    }
    // Inside the cooldown: no second tip.
    w.debug_street_look_ring(f.looker);
    EXPECT_EQ(raw_count(w, goc::core::TelegramKind::SeenRival, l1), 1u);
    EXPECT(w.take_street_look_barks().empty());
}

// --- the look READS identity knownness, it never writes it ----------
// (review said "a writer of person knownness"; 0x6F68A0 gates on
// 0x461600 and nothing in 0x6F66E0 sets +0x84 bits 8-11.)
GOC_TEST(ai12_street_look_ignores_unknown_faces) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    all[f.cand].identity_known_mask = 0;
    w.telegram_feed().raw().clear();
    w.debug_street_look_ring(f.looker);
    EXPECT_EQ(raw_count(w, goc::core::TelegramKind::SeenRival,
                        static_cast<std::uint32_t>(f.looker) + 1),
              0u);
    EXPECT_EQ(static_cast<int>(all[f.cand].identity_known_mask), 0);
    EXPECT_EQ(static_cast<int>(all[f.cand].seen_cooldown[f.hg]), 0);
    // A rival standing off the road grid is never visited (CellVisit
    // GetType 0 only): known again, but moved onto a built cell.
    all[f.cand].identity_known_mask =
        static_cast<std::uint8_t>(1u << static_cast<unsigned>(f.hg));
    const auto* g = w.grid();
    bool moved = false;
    for (int dy = -6; dy <= 6 && !moved; ++dy)
        for (int dx = -6; dx <= 6 && !moved; ++dx) {
            const auto* c = g->at(static_cast<std::uint32_t>(f.col + dx),
                                  static_cast<std::uint32_t>(f.row + dy));
            if (c && c->type != 0) {
                place(all[f.cand], f.col + dx, f.row + dy);
                moved = true;
            }
        }
    EXPECT(moved);
    w.debug_street_look_ring(f.looker);
    EXPECT_EQ(raw_count(w, goc::core::TelegramKind::SeenRival,
                        static_cast<std::uint32_t>(f.looker) + 1),
              0u);
}

// --- the 0x6F76B0 phase-C keep filter by the employer's stance -------
GOC_TEST(ai12_threat_filter_by_stance) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    Entity& l = all[f.looker];
    const Entity& c = all[f.cand];
    auto& st = gangs_of(w)[f.hg].stance[f.rg];
    // score = ((h - f + 256) >> 1) - (loyalty >> 3) + 16.
    l.attitude_hostility[f.rg] = 128;
    l.attitude_fear[f.rg] = 128;
    l.loyalty = 0;   // score = 128 + 16 = 144
    st = goc::core::kStanceWar;
    EXPECT(w.threat_kept(l, c));
    st = goc::core::kStanceAggression;   // > 50
    EXPECT(w.threat_kept(l, c));
    st = goc::core::kStancePeace;
    EXPECT(!w.threat_kept(l, c));
    st = goc::core::kStanceAlliance;
    EXPECT(!w.threat_kept(l, c));
    l.loyalty = 255;   // 144 - 31 = 113: aggression still keeps
    st = goc::core::kStanceAggression;
    EXPECT(w.threat_kept(l, c));
    l.attitude_fear[f.rg] = 255;   // (128-255+256)>>1 = 64; 64-31+16 = 49
    EXPECT(!w.threat_kept(l, c));
    // Cease-fire off the employer's turf needs > 200.
    st = goc::core::kStanceCeaseFire;
    l.attitude_hostility[f.rg] = 128;
    l.attitude_fear[f.rg] = 128;
    l.loyalty = 0;   // 128 + 16 = 144: > 50 on turf only
    const auto* bc = w.grid()->block_claims(c.fine_col / 5u, c.fine_row / 5u);
    const bool turf = bc && (*bc)[f.hg] > 0;
    EXPECT_EQ(w.threat_kept(l, c), turf);
}

// --- AcquireTarget(0) returns the kept slot under 10 cells ------------
GOC_TEST(ai12_acquire_target_picks_kept_rival) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    gangs_of(w)[f.hg].stance[f.rg] = goc::core::kStanceWar;
    EXPECT_EQ(w.acquire_target(f.looker), static_cast<std::uint32_t>(f.cand) + 1);
    gangs_of(w)[f.hg].stance[f.rg] = goc::core::kStancePeace;
    EXPECT_EQ(w.acquire_target(f.looker), 0u);
    (void)all;
}

// --- the cadence ticks + the cooldown decay ---------------------------
// Every heavy tick decays +0x5C (0x5D2740 L436-449); a standing hood steps
// its +0x44 byte twice per person tick (the goal-1 arm + the base executor).
GOC_TEST(ai12_cooldown_decay_and_stop_tick) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    all[f.cand].seen_cooldown[f.hg] = 10;
    const std::uint8_t t0 = all[f.looker].look_tick;
    w.debug_run_ticks(2);   // one heavy + one light tick
    EXPECT_EQ(static_cast<int>(all[f.cand].seen_cooldown[f.hg]) <= 9, true);
    EXPECT(all[f.looker].look_tick != t0);
}

// --- GOCS v43 round-trips the street-look state ----------------------
GOC_TEST(savestate_v43_street_look_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    Entity& l = all[f.looker];
    l.look_tick = 77;
    l.threat = {static_cast<std::uint32_t>(f.cand) + 1, 0, 5, 0};
    l.threat_count = 2;
    all[f.cand].seen_cooldown = {1, 2, 3, 166};
    const std::string tmp = goctest::temp_fixture("goc_savestate_v43_look");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& a2 = w2->entities().all();
    EXPECT_EQ(static_cast<int>(a2[f.looker].look_tick), 77);
    EXPECT_EQ(static_cast<int>(a2[f.looker].threat_count), 2);
    EXPECT_EQ(a2[f.looker].threat[0], static_cast<std::uint32_t>(f.cand) + 1);
    EXPECT_EQ(a2[f.looker].threat[2], 5u);
    EXPECT_EQ(static_cast<int>(a2[f.cand].seen_cooldown[3]), 166);
    EXPECT_EQ(static_cast<int>(a2[f.cand].seen_cooldown[1]), 2);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the 0x46F1F0 demand ratio + the 0x6B1840 Market bands -----
GOC_TEST(regrade34_demand_ratio_and_market_bands) {
    goc::data::EconState st;
    st.records.resize(2);
    st.records[0].city_capacity = 640;
    st.records[0].number_present = 512;   // 100*640/512 = 125
    st.records[1].city_capacity = 300;    // NP 0 -> 0
    const goc::core::Economy eco(st);
    EXPECT_EQ(eco.demand_ratio(0), 125);
    EXPECT_EQ(eco.demand_ratio(1), 0);
    EXPECT_EQ(eco.demand_ratio(7), 0);   // out of range
    using goc::core::Economy;
    EXPECT_EQ(Economy::market_band(69), 0);
    EXPECT_EQ(Economy::market_band(70), 1);
    EXPECT_EQ(Economy::market_band(90), 1);
    EXPECT_EQ(Economy::market_band(91), 2);
    EXPECT_EQ(Economy::market_band(109), 2);
    EXPECT_EQ(Economy::market_band(110), 3);
    EXPECT_EQ(Economy::market_band(129), 3);
    EXPECT_EQ(Economy::market_band(130), 4);
    EXPECT_EQ(std::string(Economy::market_band_name(eco.market_band(eco.demand_ratio(0)))),
              std::string("Good"));
}

// --- event 21 — a hood's death makes his boss look and acquire -------
// 0x6F84B0 L289-292 sends boss.vt+0x5C(dead, 21); 0x4C9A60 case 21 runs
// LookNow + AcquireTarget(0). With a known rival in range at war the pick
// is non-null (its consumer 0x4CA710 is the unported dispatch).
GOC_TEST(ai12_event21_boss_looks_on_a_death) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    LookFixture f = look_fixture();
    EXPECT(f.ok);
    if (!f.ok) return;
    auto& w = *f.w;
    auto& all = people_of(w);
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 29 && all[i].gang == static_cast<int>(f.hg) &&
            all[i].crew_leader_index1 != 0 &&
            (all[all[i].crew_leader_index1 - 1].raw_tag == 28 ||
             all[all[i].crew_leader_index1 - 1].raw_tag == 31))
            hood = i;
    if (hood == SIZE_MAX) {
        // Scene1 stock crews may be unassigned: attach the looker's hood.
        const std::size_t boss = first_of(w, static_cast<int>(f.hg), 31);
        EXPECT(boss != SIZE_MAX);
        if (boss == SIZE_MAX) return;
        hood = f.looker;
        all[hood].crew_leader_index1 = static_cast<std::uint32_t>(boss) + 1;
    }
    const std::size_t boss = all[hood].crew_leader_index1 - 1;
    place(all[boss], f.col, f.row);
    all[boss].intelligence = 255;
    gangs_of(w)[f.hg].stance[f.rg] = goc::core::kStanceWar;
    w.debug_run_ticks(2);   // latch the alive flags
    place(all[boss], f.col, f.row);
    place(all[f.cand], f.col + 2, f.row);
    all[f.cand].seen_cooldown.fill(0);
    const auto before = w.street_look_stats().event21;
    all[hood].alive = false;
    w.debug_run_ticks(2);
    EXPECT_EQ(w.street_look_stats().event21, before + 1);
}
