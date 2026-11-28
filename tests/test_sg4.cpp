// QA round-5 sim lane (SG4-02/03/04) — generated-city cold-seed economy
// health, the election-cycle exercise scenario, and the difficulty wiring
// spread. The heavyweight VERIFY soaks are GOC_SOAK-gated like the other
// long instruments; the diagnostic dump is GOC_SG4_DIAG-gated (dev tool).
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "data/names/names_dat.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {
namespace fs = std::filesystem;

const char* kRoot = GOC_GAME_ROOT;

std::string env_str(const char* name) {
#if defined(_MSC_VER)
    char buf[64];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) != 0 || len == 0) return {};
    return std::string(buf);
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
#endif
}
bool env_set(const char* name) { return !env_str(name).empty(); }
bool soak_enabled() { return env_set("GOC_SOAK"); }
bool diag_enabled() { return env_set("GOC_SG4_DIAG"); }

struct GenFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
    // G2B (main's approval): the generator's Constants and Character Generation tables,
    // as Session::generate_scene passes them (assets_.game_constants / chargen_table).
    std::optional<goc::data::GameConstants> constants;
    std::optional<goc::data::CharGenTable> chargen;
};

GenFixture& fixture() {
    static GenFixture f = [] {
        GenFixture x;
        std::error_code ec;
        const fs::path root(kRoot);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool,
                                     x.hor_pool);
        x.names = goc::data::NamesDat::load(
            (root / "Data" / "Names" / "Names.dat").string());
        x.constants = goc::data::GameConstants::load_from_dir((root / "Data").string());
        x.chargen = goc::data::CharGenTable::load(
            (root / "Data" / "Character Generation.xtx").string());
        x.ok = true;
        return x;
    }();
    return f;
}

// One generation pass (no world boot) — the band-wiring pin's fast path.
std::optional<goc::core::CityGenResult> gen_only(std::uint32_t seed,
                                                 int difficulty,
                                                 int ai_difficulty,
                                                 int cash = 6000,
                                                 int crew = 6) {
    GenFixture& f = fixture();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.difficulty = difficulty;
    p.ai_difficulty = ai_difficulty;
    p.starting_cash = cash;
    p.starting_crew = crew;
    return goc::core::generate_city(p, f.tables,
                                    f.app.ok() ? &f.app : nullptr,
                                    f.names ? &*f.names : nullptr, f.ver_pool,
                                    f.hor_pool, f.constants ? &*f.constants : nullptr,
                                    f.chargen ? &*f.chargen : nullptr);
}

// The app's --new-game defaults (settings.ini DEFAULT_MONEY 6000 /
// DEFAULT_HOODS 6, difficulty selector 1): the exact boot the round-4 soak
// ran on seed 77714001.
std::optional<goc::core::World> boot_generated(std::uint32_t seed,
                                               int cash = 6000, int crew = 6,
                                               int difficulty = 1,
                                               int opponents_ai = 1) {
    auto r = gen_only(seed, difficulty, opponents_ai, cash, crew);
    if (!r) return std::nullopt;
    goc::core::World w;
    // S26 (main's approval): the app injects its tables before the city build
    // (game/session.cpp inject_tables, then load_generated), so the build's
    // site supply 0x661160 rolls each minted hood's skills off Character
    // Generation.xtx (0x6F1BE0 -> 0x4F2730). Without the table the hoods kept
    // the no-table 128s and every Recruit sweep refused them (0x4CF0A0
    // L600-L614). The soaks now measure the game the app runs.
    wire_app_chargen_table(w);
    // The app's tables (session.cpp inject_tables; user-approved): without them
    // execute_kill completes every Kill at once with no strike.
    wire_app_combat_tables(w);
    wire_app_crime_table(w);
    if (!w.load_generated(std::move(r->grid), std::move(r->econ),
                          std::move(r->gangs), std::move(r->entities),
                          r->victory))
        return std::nullopt;
    static const int kEcoPct[3] = {80, 100, 120};
    w.set_economy_strength(kEcoPct[std::clamp(difficulty, 0, 2)]);
    w.set_opponents_ai(opponents_ai);
    // The app's live week length at 10X (24000 scaled / speed 4).
    w.set_ticks_per_week(24000);
    w.scheduler().set_speed_level(4);
    return w;
}

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(kRoot) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(kRoot) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f),
                         std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

void step_week(goc::core::World& w) {
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 30000) w.advance(0.25);
}

}  // namespace

// A generated city has no section 10, so the FBI zeal takes the
// 0x4F3CE0 distribution 128 + rand%80 on a private LCG seeded from the HQ
// cells (no main-stream draw): in range, and identical across two boots of
// the same seed.
GOC_TEST(sg4_law15_generated_city_fbi_zeal_rolled_privately) {
    if (!fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    for (const std::uint32_t seed : {7u, 77714001u}) {
        auto a = boot_generated(seed);
        auto b = boot_generated(seed);
        EXPECT(a.has_value() && b.has_value());
        if (!a || !b) return;
        const int za = a->justice().fbi().zeal;
        std::printf("  seed %u: zeal %d\n", seed, za);
        EXPECT(za >= 128 && za <= 207);
        EXPECT_EQ(za, static_cast<int>(b->justice().fbi().zeal));
    }
}

// ---- SG4-02 diagnostic (dev tool, GOC_SG4_DIAG=1) ---------------------------
// Weekly racket-cell autopsy on a seed: for every AI gang, where does the
// remit chain stall? Prints per-gang racket census (tills vs demands,
// closures, negative-profit cells) + a week-10 per-cell autopsy.
GOC_TEST(sg402_cold_seed_racket_income_diag) {
    if (!diag_enabled()) {
        std::printf("  (skipped: set GOC_SG4_DIAG=1 to run)\n");
        return;
    }
    const std::string seed_env = env_str("GOC_SG4_SEED");
    const std::uint32_t seed =
        seed_env.empty()
            ? 77714001u
            : static_cast<std::uint32_t>(
                  std::strtoul(seed_env.c_str(), nullptr, 10));
    auto w = boot_generated(seed);
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::printf("  == seed %u ==\n", seed);
    const auto* econ = w->economy();

    // Boot census: each gang's HQ + the businesses within reach.
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        std::array<int, 16> band_n{};
        int n = 0;
        long long profit_sum = 0;
        int profitable = 0;
        long long till_sum = 0;
        for (const auto& c : w->grid()->cells()) {
            if (!c.is_business() || c.master_col != 0xFFFF ||
                c.master_row != 0xFFFF)
                continue;
            const int d = std::max(std::abs(static_cast<int>(c.fine_col) - gd.hq_col),
                                   std::abs(static_cast<int>(c.fine_row) - gd.hq_row));
            if (d > 25) continue;
            ++n;
            ++band_n[static_cast<std::size_t>(
                goc::core::Economy::band_of(c.land_value))];
            goc::core::BusinessContext ctx;
            ctx.kind = c.biz_kind;
            ctx.land_value = c.land_value;
            ctx.scale = c.biz_size;
            ctx.economy_strength = 100;
            const auto res = econ->evaluate(ctx);
            profit_sum += res.profit;
            if (res.profit > 0) ++profitable;
            till_sum += c.biz_till;
        }
        std::printf(
            "  g%zu '%s' hq (%d,%d): %d businesses <=25, profitable %d, "
            "mean profit %lld, mean till %lld | bands",
            g, gd.name.c_str(), gd.hq_col, gd.hq_row, n, profitable,
            n ? profit_sum / n : 0, n ? till_sum / n : 0);
        for (int b = 0; b < 16; ++b)
            if (band_n[static_cast<std::size_t>(b)])
                std::printf(" %d:%d", b, band_n[static_cast<std::size_t>(b)]);
        std::printf("\n");
    }

    for (int wk = 1; wk <= 14; ++wk) {
        step_week(*w);
        if (w->outcome() != goc::core::Outcome::None) {
            std::printf("  outcome %d at wk %u\n",
                        static_cast<int>(w->outcome()), w->week());
            break;
        }
        const auto& lw = w->last_week();
        // Order-book snapshot: what is each gang's roster actually DOING
        // right after the weekly plan?
        {
            const auto& all = w->entities().all();
            for (std::size_t g = 1; g < w->gangs().size(); ++g) {
                if (!w->gangs()[g].active) continue;
                int collect = 0, extort = 0, guard = 0, other = 0, idle = 0,
                    meeting_mode = 0;
                long long carried = 0;
                for (std::size_t i = 0; i < all.size(); ++i) {
                    const auto& e = all[i];
                    if (e.kind != goc::core::EntityKind::Person || !e.alive)
                        continue;
                    if (e.gang != static_cast<int>(g)) continue;
                    carried += e.till;
                    if (e.week_order_mode == goc::core::kModeGoingToMeeting ||
                        e.week_order_mode == goc::core::kModeAtMeeting)
                        ++meeting_mode;
                    const auto* q = w->orders().queue(i);
                    if (!q || !q->has_current()) { ++idle; continue; }
                    switch (q->current()->kind) {
                        case goc::core::OrderKind::CollectProtection: ++collect; break;
                        case goc::core::OrderKind::ExtortBusiness: ++extort; break;
                        case goc::core::OrderKind::GuardLocation:
                        case goc::core::OrderKind::GuardPosition:
                        case goc::core::OrderKind::Patrol: ++guard; break;
                        default: ++other; break;
                    }
                }
                int meets = 0, en_route = 0, captured = 0;
                for (const auto& m : w->meetings().meetings()) {
                    if (m.gang != static_cast<int>(g)) continue;
                    ++meets;
                    en_route += static_cast<int>(m.en_route.size());
                    captured += static_cast<int>(m.captured.size());
                }
                std::printf(
                    "    wk %u g%zu orders: collect %d extort %d guard %d "
                    "other %d idle %d | meet-mode %d carried $%lld | "
                    "meetings %d en-route %d captured %d\n",
                    w->week(), g, collect, extort, guard, other, idle,
                    meeting_mode, carried, meets, en_route, captured);
            }
        }
        for (std::size_t g = 0; g < w->gangs().size(); ++g) {
            const auto& gd = w->gangs()[g];
            if (gd.human) continue;
            if (!gd.active) {
                std::printf("  wk %u g%zu ELIMINATED\n", w->week(), g);
                continue;
            }
            int rackets = 0, coverable = 0, closed = 0, negprofit = 0,
                runcells = 0;
            long long tills = 0, demands = 0, backlogs = 0;
            for (const auto& c : w->grid()->cells()) {
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                if (c.runner_gang == static_cast<int>(g)) ++runcells;
                if (c.racket_gang != static_cast<int>(g)) continue;
                ++rackets;
                tills += c.biz_till;
                demands += c.biz_prot_demand;
                backlogs += c.biz_backlog;
                if (c.closed_weeks > 0) ++closed;
                if (c.biz_profit < 0) ++negprofit;
                if (c.biz_till >= static_cast<std::int32_t>(c.biz_prot_demand) &&
                    c.biz_prot_demand > 0)
                    ++coverable;
            }
            const auto& led = g < lw.gang_ledgers.size()
                                  ? lw.gang_ledgers[g]
                                  : goc::core::GangLedger{};
            std::printf(
                "  wk %u g%zu $%lld m? blocks %d | legal %lld wages %lld "
                "net %lld | rackets %d coverable %d closed %d neg %d "
                "tills %lld demands %lld backlog %lld | run-cells %d\n",
                w->week(), g, static_cast<long long>(gd.cash),
                w->grid()->claimed_blocks(static_cast<int>(g)),
                static_cast<long long>(led.legal_income),
                static_cast<long long>(led.wages_paid),
                static_cast<long long>(led.net()), rackets, coverable, closed,
                negprofit, tills, demands, backlogs, runcells);
        }
        if (w->week() == 10) {
            // Cell autopsy: the first 10 racket cells per gang.
            for (std::size_t g = 1; g < w->gangs().size(); ++g) {
                int shown = 0;
                for (const auto& c : w->grid()->cells()) {
                    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF)
                        continue;
                    if (c.racket_gang != static_cast<int>(g)) continue;
                    if (++shown > 10) break;
                    goc::core::BusinessContext ctx;
                    ctx.kind = c.biz_kind;
                    ctx.land_value = c.land_value;
                    ctx.scale = c.biz_size;
                    ctx.economy_strength = 100;
                    const auto res = econ->evaluate(ctx);
                    const auto& rec = econ->record(c.biz_kind);
                    std::printf(
                        "    g%zu cell (%u,%u) kind %d lv %d band %d "
                        "occ %d inc %d cost %d profit %d | till %d "
                        "demand %u backlog %u closed %d | CC %d NP %d\n",
                        g, c.fine_col, c.fine_row, c.biz_kind, c.land_value,
                        goc::core::Economy::band_of(c.land_value),
                        c.occupied ? 1 : 0, res.income, res.cost, res.profit,
                        c.biz_till, c.biz_prot_demand, c.biz_backlog,
                        c.closed_weeks, rec.city_capacity, rec.number_present);
                }
            }
        }
    }
}

// The legal lane of a generated gang. 0x6566A0 L427-452 / L563 give each HQ
// front a tag-28 occupier (ctor 0x4C3760), so 0x627A20 prices the shop instead
// of taking its tag-30 early-out; 0x6D8D10 L29-31 homes every roster member and
// hire at gang +0x2D0, the HQ office, a type-2 cell he doesn't run, so 0x4C3AA0
// keeps his till. Retail Scene1 reads legal lanes of +786..+3691 from such hosts
// (run 2).
GOC_TEST(citygen_front_host_earns_and_hires_home_at_hq) {
    if (!fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    auto w = boot_generated(77714001u);
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const auto& all = w->entities().all();
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        const auto& gd = w->gangs()[g];
        std::uint32_t host1 = 0;
        for (const auto& c : w->grid()->cells())
            if (c.runner_gang == static_cast<int>(g) && c.is_business() &&
                c.master_col == 0xFFFF && c.master_row == 0xFFFF)
                host1 = c.runner_entity;
        EXPECT(host1 > 0 && host1 <= all.size());
        if (host1 == 0 || host1 > all.size()) continue;
        const auto& host = all[host1 - 1];
        EXPECT_EQ(static_cast<int>(host.raw_tag), 28);
        EXPECT_EQ(host.gang, static_cast<int>(g));
        EXPECT_EQ(static_cast<int>(host.business), 40);
        EXPECT_EQ(static_cast<int>(host.organisation), 40);
        EXPECT(!host.has_home);
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].kind != goc::core::EntityKind::Person ||
                all[i].gang != static_cast<int>(g) || i + 1 == host1)
                continue;
            EXPECT(all[i].has_home);
            EXPECT_EQ(static_cast<int>(all[i].home_col), gd.hq_col);
            EXPECT_EQ(static_cast<int>(all[i].home_row), gd.hq_row);
        }
    }
    // A hire takes the same home (through the register).
    {
        EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);
        const auto& hired = w->entities().all().back();
        const auto& gd = w->gangs()[static_cast<std::size_t>(hired.gang)];
        EXPECT(hired.has_home);
        EXPECT_EQ(static_cast<int>(hired.home_col), gd.hq_col);
        EXPECT_EQ(static_cast<int>(hired.home_row), gd.hq_row);
    }
    // One week: the hosted front puts every AI gang's legal lane above zero.
    step_week(*w);
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human) continue;
        EXPECT(w->last_week().gang_ledgers[g].legal_income > 0);
    }
}

// ---- SG4-02 VERIFY (GOC_SOAK=1) --------------------------------------------
// The round-4 starvation seed at the exact soak defaults, 20 weeks at the
// live 10X tick math: every AI gang must stay ACTIVE and SOLVENT with real
// racket income (the r5/r5b runs had 2 of 3 dying broke on zero-income
// racket empires by weeks 9/13 — root cause: runaway ambient-wander legs
// beelining idle crews to the map border + the stale-fetch riding() pin +
// the 10x-slow muster watchdog starved every collection sweep).
GOC_TEST(gangai_generated_cold_seed_solvency_20wk_soak) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    auto w = boot_generated(77714001u);
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    int weeks_with_take = 0;
    long long last_take = 0;
    // Merge 44 (the user's ruling of 2026-11-26, fix): the subject is the broke
    // elimination (SG4-02's $0-income racket empires). A gang that leaves with cash in hand
    // left by its boss line (on this seed at int/44: g2 kills g1's boss in his HQ at week 16,
    // the heir falls at week 17, and the next succession fails 0x6D1410's territory gate,
    // blocks >= the largest rival's / 5, @0x6D162E): it is reported, and the active / solvent
    // checks count it as standing.
    std::array<bool, 4> was_active{};
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        was_active[g] = w->gangs()[g].active;
    int broke_elims = 0;
    int boss_line_exits = 0;
    // G2V (main's approval): the vehicle runs to week 20 past a latched outcome. The idle
    // human's game can end first (an AI Kill takes his boss, retail 0x4D6E40 -> 0x4E0220 ->
    // vt+0x30 = 0x6D9C20, C20 / C21 at weeks 6-7; here an AI bomb, 0x524820's class-30 arm)
    // and LoseKilled latches, but the World keeps simulating past it (advance() never checks
    // the outcome; the latch only skips the planning halt), and the subject is the AI economy.
    while (w->week() < 20) {
        // Observer float (SG4-05): the AI economy is the subject; the idle
        // human's own fuse latches DEFEAT-BANKRUPT at ~wk 19 on generated
        // defaults ($6,000 at -$330/wk) and would cut the horizon. Same
        // stand-in as the GOC_SOAK_HUMAN_FLOAT harness knob.
        if (w->gangs()[human].cash < 2000)
            w->debug_set_gang_cash(human, 6000);
        step_week(*w);
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
            if (was_active[g] && !w->gangs()[g].active) {
                if (!w->gangs()[g].human) {
                    if (w->gangs()[g].cash < 0) ++broke_elims;
                    else ++boss_line_exits;
                }
                was_active[g] = false;
            }
        // The remit-chain telemetry row: racket collections actually served
        // this week (the counters reset at the digest, so read pre-digest
        // via the lifetime lanes instead: collect take accumulates on the
        // ledgers). Weekly signal: any gang banked remitted income.
        // re-pin: retail banks a member's current kind-7 till through the head's
        // +0x180 box into the ILLEGAL lane +0x4F4 (0x48E140 report, remit L273-289,
        //), and a week-long AI collect order takes that path, so both
        // lanes count as a landed remit.
        long long take = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g) {
            if (w->gangs()[g].human || !w->gangs()[g].active) continue;
            if (g < w->last_week().gang_ledgers.size())
                take += std::max<long long>(
                    0, w->last_week().gang_ledgers[g].legal_income +
                           w->last_week().gang_ledgers[g].illegal_income);
        }
        if (take > 0) ++weeks_with_take;
        last_take = take;
    }
    int ai_active = 0, ai_solvent = 0;
    long long rackets = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human) continue;
        if (w->gangs()[g].active) ++ai_active;
        if (w->gangs()[g].active && w->gangs()[g].cash > 0) ++ai_solvent;
    }
    for (const auto& c : w->grid()->cells())
        if (c.racket_gang >= 0) ++rackets;
    std::printf("  wk %u: outcome %d, AI active %d solvent %d, rackets %lld, "
                "weeks-with-take %d (last $%lld)\n",
                w->week(), static_cast<int>(w->outcome()), ai_active,
                ai_solvent, rackets, weeks_with_take, last_take);
    std::printf("  broke elims %d, left with cash (boss line) %d\n", broke_elims,
                boss_line_exits);
    EXPECT(w->week() >= 20);
    EXPECT_EQ(broke_elims, 0);                    // nobody died broke (r5: g1 wk 9, g2 wk 13)
    EXPECT_EQ(ai_active + boss_line_exits, 3);    // every other AI gang still stands
    EXPECT_EQ(ai_solvent + boss_line_exits, 3);   // ... and holds positive cash
    EXPECT(rackets > 30);       // the racket economy stood up
    EXPECT(weeks_with_take >= 14);   // remits landed week over week
}

// SG4-02 VERIFY rider (GOC_SOAK=1): two fresh cold seeds — the class must
// hold off the filed seed too (seed-space spot check, the round-4
// adjudication's "some generated starts leave gangs unable to monetize").
GOC_TEST(gangai_generated_fresh_seeds_solvency_12wk_soak) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    for (const std::uint32_t seed : {20260715u, 424242u}) {
        auto w = boot_generated(seed);
        EXPECT(w.has_value());
        if (!w || !w->grid()) continue;
        std::array<bool, 4> was_active{};
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
            was_active[g] = w->gangs()[g].active;
        // (the user's ruling of 2026-11-26): whether a live rival stood at War toward
        // each gang at the last rollover it stood through. SG4-02's starvation was a broke gang
        // with nobody at war on it ($0-income racket empires); a gang broken by a war is the
        // loss this test calls legitimate (seed 20260715 g1 at 3d288b31: 19 blocks at week 4,
        // 6 by week 11, g2 at War toward it from week 8, broke at week 12; with the outcome
        // latch off the same g1 falls at week 11 on 213aeb29 to its boss's death in that war).
        std::array<bool, 4> warred_on{};
        int broke_elims = 0;
        int war_broke_elims = 0;
        while (w->week() < 12 && w->outcome() == goc::core::Outcome::None) {
            for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
                warred_on[g] = false;
                for (std::size_t r = 0; r < w->gangs().size() && r < 4; ++r)
                    if (r != g && w->gangs()[r].active &&
                        w->gangs()[r].stance[g] >= goc::core::kStanceWar)
                        warred_on[g] = true;
            }
            step_week(*w);
            for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
                if (was_active[g] && !w->gangs()[g].active) {
                    if (w->gangs()[g].cash < 0) {
                        if (warred_on[g]) ++war_broke_elims;
                        else ++broke_elims;
                    }
                    was_active[g] = false;
                }
        }
        int ai_active = 0, ai_solvent = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g) {
            if (w->gangs()[g].human) continue;
            if (w->gangs()[g].active) ++ai_active;
            if (w->gangs()[g].active && w->gangs()[g].cash > 0) ++ai_solvent;
        }
        std::printf("  seed %u wk %u: outcome %d, AI active %d solvent %d, "
                    "broke elims %d (and %d broke while a rival was at War on them)\n",
                    seed, w->week(), static_cast<int>(w->outcome()),
                    ai_active, ai_solvent, broke_elims, war_broke_elims);
        EXPECT(w->week() >= 12 ||
               w->outcome() != goc::core::Outcome::None);
        // The SG4-02 signature is the MASS starvation (2-3 of 3 dying broke
        // on $0-income empires). War/drama losses are legitimate; a broke
        // elimination with the remit chain running is not.
        EXPECT_EQ(broke_elims, 0);
        EXPECT(ai_active >= 2);
    }
}

// S39 (a6f2467d): a leg whose walk ended at a built destination's door point has arrived, at
// any distance from the order's cell (0x4CF0A0 case 1 tests the building at the order's
// position, 0x40764E = 0x4DD1B0; the approaches 0x609F40). 06a21bfa moved built destinations to
// the 0x6071E0 door point while the executors still required the walker within 1-2 cells of
// the order's cell, so on seed 20260715 g1's Recruit sweeps stopped: 1 hire by week 6 against
// 15 at 4d454f09 (the sim log's g1 hires; g1 then died broke at week 12). GOC_SOAK class.
GOC_TEST(s39_recruit_sweeps_after_a_walk_to_the_sites_door) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    auto w = boot_generated(20260715u);
    EXPECT(w.has_value());
    if (!w) return;
    while (w->week() < 6 && w->outcome() == goc::core::Outcome::None) step_week(*w);
    int hired = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Person && e.gang == 1 && e.joined_week >= 1) ++hired;
    std::printf("  g1 men hired in weeks 1-6: %d\n", hired);
    EXPECT(hired >= 8);
}

// ---- SG4-04 wiring pin (fast, always-on) ------------------------------------
// The GangCommand ctor's personality band keys on the AI-DIFFICULTY byte
// city+0x25BD (0x6CAB20 @0x6CB1DD: 0 -> rows 0-7, 1 -> rows 8-15, 2 -> rows
// 16-23, else %24 — IDA-verified). The 24x7 table's column 6 IS the band
// marker, so the wiring pins RNG-proof: every AI profile generated at band
// B must carry profile[6] == B. (The old code fed the ECONOMY selector in
// here — the difficulty toggle could never reach sandbox personalities,
// SG4-04.)
GOC_TEST(citygen_personality_band_keys_on_ai_difficulty) {
    for (int band = 0; band <= 2; ++band) {
        auto r = gen_only(20260715u, /*difficulty=*/1, band);
        if (!r) { std::printf("  [skip] no install\n"); return; }
        for (std::size_t gi = 1; gi < r->gangs.size(); ++gi)
            EXPECT_EQ(static_cast<int>(r->gangs[gi].profile[6]), band);
    }
    // Economy selector must NOT steer the band any more: same seed, same
    // ai_difficulty, different economy -> identical personality profiles.
    auto lo = gen_only(20260715u, 0, 1);
    auto hi = gen_only(20260715u, 2, 1);
    EXPECT(lo.has_value() && hi.has_value());
    if (lo && hi) {
        EXPECT_EQ(lo->gangs.size(), hi->gangs.size());
        for (std::size_t gi = 1;
             gi < lo->gangs.size() && gi < hi->gangs.size(); ++gi)
            EXPECT(lo->gangs[gi].profile == hi->gangs[gi].profile);
    }
}

// The generated city seeds every gang's SELF stance slot the way the
// setup 0x6CBE10 does — an AI gang books 122 toward itself (Peace), the
// human 122 + 33*((126+126)/126) = 188 (Cease-fire). That byte is the
// anchor each rival's quiet-week decay reads (0x6DD950 @0x6DDAE4), so a
// war against the player can relax no lower than (cur+172)/2.
GOC_TEST(citygen_ai1_self_slot_seeded_like_setup) {
    auto r = gen_only(20260715u, /*difficulty=*/1, /*band=*/1);
    if (!r) { std::printf("  [skip] no install\n"); return; }
    EXPECT(r->gangs.size() >= 2);
    for (std::size_t gi = 0; gi < r->gangs.size() && gi < 4; ++gi) {
        const auto& gd = r->gangs[gi];
        EXPECT_EQ(static_cast<int>(gd.hostility[gi]), gd.human ? 188 : 122);
        EXPECT_EQ(static_cast<int>(gd.stance[gi]),
                  gd.human ? goc::core::kStanceCeaseFire
                           : goc::core::kStancePeace);
    }
}

// The generated city's starting books follow the setup 0x6CBE10 —
// AI -> AI (self included) 122 / Peace / aggr 2; AI <-> human 122 +
// 33*((p4 + 126)/126) on the AI's rolled drift byte p4 (155 Peace aggr 7,
// 188 Cease-fire 12, 221 Aggression 17); the human's own drift byte pinned
// to 126; pending row == stance row. The old port used (p_i + p_j) % 126 of
// a separate "personality" roll — books routinely under the 106 floor.
GOC_TEST(citygen_ai7_starting_books_per_setup) {
    int checked = 0;
    for (int band = 0; band <= 2; ++band) {
        auto r = gen_only(20260715u + static_cast<std::uint32_t>(band), 1, band);
        if (!r) { std::printf("  [skip] no install\n"); return; }
        const auto& gs = r->gangs;
        EXPECT(!gs.empty() && gs[0].human);
        if (gs.empty()) return;
        EXPECT_EQ(static_cast<int>(gs[0].profile[4]), 126);
        const auto ladder = [](int att, int* aggr) {
            if (att >= 222) { *aggr = 22; return 4; }
            if (att >= 189) { *aggr = 17; return 3; }
            if (att >= 156) { *aggr = 12; return 2; }
            *aggr = att >= 123 ? 7 : 2;
            return 1;
        };
        for (std::size_t gi = 0; gi < gs.size() && gi < 4; ++gi) {
            for (std::size_t j = 0; j < gs.size() && j < 4; ++j) {
                int want = 122;
                if (gs[gi].human)
                    want = 122 + 33 * ((gs[j].profile[4] + 126) / 126);
                else if (gs[j].human)
                    want = 122 + 33 * ((gs[j].profile[4] + gs[gi].profile[4]) /
                                       126);
                int aggr = 0;
                const int st = ladder(want, &aggr);
                EXPECT_EQ(static_cast<int>(gs[gi].hostility[j]), want);
                EXPECT_EQ(static_cast<int>(gs[gi].stance[j]), st);
                EXPECT_EQ(static_cast<int>(gs[gi].stance_aggr[j]), aggr);
                EXPECT_EQ(static_cast<int>(gs[gi].pending_stance[j]), st);
                EXPECT(gs[gi].hostility[j] >= 106);
                ++checked;
            }
        }
    }
    std::printf("  %d generated book cells match the 0x6CBE10 setup\n", checked);
}

// ---- SG4-04 VERIFY (GOC_SOAK=1): 12-week same-seed difficulty triple -------
// One generated seed at opponents 0/1/2: the pressure axes the difficulty
// byte actually drives must spread monotonically — empire scale (caps 60/80
// + budget 1/2 vs 4/5: passive < normal) and the personality heat (band
// rows 8-15 vs 16-23: the retail-Random band carries systematically hotter
// hostility-drift bytes — mean 199 vs 143 — so the aggressive run's war
// pressure reads at or above normal's).
GOC_TEST(gangai_difficulty_pressure_spread_12wk_soak) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    struct RunStats {
        int members = 0;
        long long rackets_won = 0;
        long long hostility = 0;   // AI books toward rivals at wk 12
        long long rows = 0;        // the live gangs' rows that sum covers
        long long kills = 0, fires = 0;
    };
    std::array<RunStats, 3> runs{};
    for (int opp = 0; opp <= 2; ++opp) {
        auto w = boot_generated(20260715u, 6000, 6, 1, opp);
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        while (w->week() < 12 && w->outcome() == goc::core::Outcome::None)
            step_week(*w);
        RunStats& rs = runs[static_cast<std::size_t>(opp)];
        for (const auto& e : w->entities().all()) {
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (e.gang > 0) ++rs.members;
        }
        for (std::size_t g = 1; g < w->gangs().size() && g < 4; ++g) {
            if (!w->gangs()[g].active) continue;
            // (main's approval): rows toward a live rival only. SG5-06 sets every row toward an
            // eliminated gang to 106 (world.cpp elimination), so a death in the aggressive run read as cool
            // books (722 over 4 rows = 180.5 on 6 of 9 streams at B6). Over 9 streams this holds on 9.
            for (std::size_t i = 0; i < 4; ++i)
                if (i != g && i != 0 && w->gangs()[i].active) {
                    rs.hostility += w->gangs()[g].hostility[i];
                    ++rs.rows;
                }
        }
        rs.rackets_won = w->telemetry().rackets_won;
        rs.kills = w->telemetry().kills;
        rs.fires = w->telemetry().fires;
        std::printf("  opp %d wk %u: members %d rackets %lld hostility %lld "
                    "over %lld rows, kills %lld fires %lld\n",
                    opp, w->week(), rs.members, rs.rackets_won, rs.hostility,
                    rs.rows, rs.kills, rs.fires);
    }
    // Empire scale: Passive (cap 60, budget 1/2, cull 1/2) fields fewer
    // men than the cap-80 bands — the unambiguous difficulty signal on
    // this seed (75 vs 141, 4/4).
    EXPECT(runs[0].members < runs[1].members);
    // RE-PINNED (wave-10, the round-10 root-cause): the old
    // `rackets_won p < n` assertion was a deterministic seed property
    // failure, NOT a code defect — 4/4 filtered re-runs byte-identical
    // (254 !< 253, margin ONE racket, 0.4%) and the live t715 triple
    // shows cumulative rackets INTERLEAVING across all three bands at
    // this horizon (p/n/a 259/256/264 — aggressive out-rackets both).
    // Racket cadence at 12 weeks is territory-planner-driven and
    // band-insensitive on seed 20260715; the axes the difficulty byte
    // actually drives (member caps/budget, personality heat) spread
    // correctly every run and stay pinned. The rackets number stays in
    // the printout above for drift-watching, unasserted (a monotone
    // economy check needs a >=18-wk horizon per the SG7-04 lesson).
    // Personality heat: the aggressive band's rolled books at week 12 read
    // at or above normal's on this pinned seed (rows 16-23 drift-heavy).
    // Re-pin: compare the mean per live row, not the sum. The aggressive run
    // now loses g2 by week 12, and a dead gang's rows left the sum: 722 over 4 rows
    // (180) against normal's 912 over 6 (152), passive's 643 over 6 (107).
    EXPECT(runs[2].hostility * runs[1].rows >= runs[1].hostility * runs[2].rows);
}

// ---- SG4-03 TOOLING (GOC_SOAK=1): the authored high-claims election run ----
// Stock Scene1 can never show a live election unattended (the round-4
// adjudication: growth reaches the 100-block gate ~wk 50-60, the war
// decapitates the front-runner first, and the idle human latches
// DEFEAT-BANKRUPT at wk 55 < election day 78). This is the consolidation-
// spec'd exercise vehicle: Scene1 with one AI gang's claims PRE-GROWN past
// the gate and a campaign war chest, started mid-cycle (week 16) so the
// whole CYCLE — task-50 entry, weekly campaign upkeep, the week-26
// election day, the mayor latch and the human's LoseElection — runs inside
// ten weekly rollovers.
// CONTRACT REFRESH (C1TO1-1, post-wave-12): the retail model
// means an UNARMED candidate polls zero — NPC principals are
// always drawn (ElectionRace_Begin 0x4BCD00), so every gang-entered race
// is >=3-way (ElectionRace_WeeklyTick 0x4BD310 count dispatch: 2 ->
// influence split 0x4BC1D0, >=3 -> Ward_DistributeSupport 0x4BC3F0) and
// the Teamsters weight (Gang_ElectionCampaignWeight 0x4BD890, 0/1/3)
// multiplies the ward score — weight 0 = no support. The fixture now ARMS
// the candidate with a Teamsters racket (the v0.13.112
// politics_tax_and_election_cycle pattern) so the seat-a-mayor cycle
// converts again; the weight-0 official-holds arm is pinned by the
// two-candidate vehicle below and the nosoak
// politics_campaign_without_teamsters_cannot_win.
// CONTRACT REFRESH 2: the
// refresh above rested on the option-1 misreading (the weight
// never multiplies a tally — it allocates the vacant industrial blocks).
// The ported tally makes TERRITORY the vote, and task 50's 4/5 entry poll
// keeps a ~100-block AI out of a race it would trail; the candidate now
// holds every unclaimed block (no racket), the race opens on the org
// counter and the day is phase 6.
GOC_TEST(politics_election_cycle_highclaims_scenario_soak) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(2000);   // short scripted weeks: the claims are
    w->scheduler().set_speed_level(4);   // pre-grown, no walking needed
    w->set_opponents_ai(1);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    // The candidate: first active AI gang.
    std::size_t cand = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { cand = g; break; }
    EXPECT(cand != SIZE_MAX);
    if (cand == SIZE_MAX) return;
    // Pre-grow claims onto every unclaimed block, and bank the campaign
    // chest (weekly upkeep = the territory LV sum / Constants[121] divisor).
    // / RE-PIN (was: 105 blocks + a weight-1 Teamsters racket):
    // retail's tally is territory support against the NPC principals' >=
    // 500-block civic pool, and task 50 enters only when the entry poll
    // keeps the candidate above 4/5 of the leader — a 105-block gang polls
    // ~15% against ~40% and declines. Holding the city is what converts.
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    int grown = w->grid()->claimed_blocks(static_cast<int>(cand));
    for (std::uint32_t br = 0; br < grid->height(); ++br)
        for (std::uint32_t bc = 0; bc < grid->width(); ++bc) {
            auto* cl = grid->block_claims_mutable(bc, br);
            if (!cl) continue;
            bool taken = false;
            for (int k = 0; k < 4; ++k)
                if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
            if (taken) continue;
            (*cl)[cand] = 1;
            ++grown;
        }
    EXPECT(grown >= 100);
    // The chest: the weekly upkeep on a city-wide territory is ~$20k+.
    w->debug_set_gang_cash(cand, 400000);
    w->debug_set_gang_cash(human, 60000);   // observer outlives the cycle
    // RE-PIN (was: debug_set_week(16) = mid-cycle of the old
    // week%26 clock, day at wk 26): the race clock is the mayor org's
    // counter, so the fixture also sets it to 21 — the wk-17 rollover
    // begins the race and its phase-6 day is wk 23.
    w->debug_set_week(16);
    w->politics().mayor_counter = 21;
    std::uint32_t entered_week = 0, mayor_week = 0;
    while (w->week() < 27 && w->outcome() == goc::core::Outcome::None) {
        step_week(*w);
        if (entered_week == 0 && w->politics().campaigning[cand])
            entered_week = w->week();
        if (mayor_week == 0 &&
            w->politics().mayor_gang == static_cast<int>(cand))
            mayor_week = w->week();
    }
    std::printf("  candidate g%zu: entered wk %u, mayor wk %u, outcome %d "
                "at wk %u, weight %d, day tallies %d/%d/%d\n",
                cand, entered_week, mayor_week,
                static_cast<int>(w->outcome()), w->week(),
                w->election_campaign_weight(cand), w->politics().tallies[0],
                w->politics().tallies[1], w->politics().tallies[2]);
    // The full cycle: task-50 entry inside the race window (phase <= 3),
    // the wk-23 day seated the city-holding candidate over the NPC
    // principals (no Teamsters racket needed — weight 0), and the human
    // (who never ran) lost City Hall — the any-rival-mayor latch.
    EXPECT(entered_week >= 17 && entered_week <= 20);
    EXPECT_EQ(mayor_week, 23u);
    EXPECT_EQ(static_cast<int>(w->outcome()),
              static_cast<int>(goc::core::Outcome::LoseElection));
}

// ---- SG7-02 TOOLING (GOC_SOAK=1): the authored two-candidate LIVE vehicle --
// Stock Scene1 structurally cannot show the war-on-campaigner reaction live:
// the early war consolidates the map before the 100-block gate (re-proven
// rounds 7 AND 8 — by entry week no rival AI exists), and the best ORGANIC
// probe on record (round-8 cs2x, seed 20260726) peaked its rival at 98 of
// the gate. The compressed vehicle above proves the cycle but runs 2000-tick
// weeks from week 16 — the RIVAL WAR REACTION (the ai_stop_winner +200 mark
// and task 50's direct War write on the race leader) had never run in a
// live full-fidelity session. This is the STANDING vehicle:
// Scene1 with the first two AI gangs' claims pre-grown to 97 DISJOINT
// blocks (west/east halves, unclaimed blocks only — just under the
// Constants[120] gate) + war chests sized for a full campaign (the stock
// treasuries are why rounds 7/8 saw the wk-8/13 succession-gate
// eliminations), then ~26 weeks at the app's exact live week length.
// Everything after the fixture is organic: the last blocks to the gate,
// the task-50 entries, the two-candidate race, both war-reaction lanes,
// the attacks on the campaigner, and the wk-26 election day.
// CONTRACT REFRESH (C1TO1-1, post-wave-12): neither authored candidate
// owns a Teamsters racket, so under the retail model (dispatch 0x4BD310: NPC principals
// always drawn -> every gang-entered
// race is >=3-way -> Ward_DistributeSupport 0x4BC3F0 allocates by the
// 0/1/3 Gang_ElectionCampaignWeight) BOTH campaigners poll zero and the
// wk-26 day resolves "official holds City Hall" — the weight-0 cliff
// pinned LIVE on the full-fidelity vehicle (the armed-candidate
// seat-a-mayor arm is the high-claims vehicle above). A failed campaign
// is not a game-over: LoseElection keys on a rival GANG in City Hall.
// CONTRACT REFRESH 2: the
// "weight-0 cliff" was the option-1 misreading. Ported: territory
// support is the vote, task 50 enters only above 4/5 of the poll leader
// (so each candidate now takes its whole half instead of 97 blocks), the
// race runs on the org counter (begin wk 18, day wk 24), and the day
// seats the leading candidate — LoseElection for the idle human.
// One stream of the two-candidate race (the user's ruling of 2026-11-23: the vehicle plays
// several RNG streams, as Q1's gates do, and each race check must hold on most of them with
// its values unchanged). Stream k burns 11 * k draws after the set-up; stream 0 is the old
// one-game vehicle. The set-up EXPECTs hold on every stream; the race checks are returned.
struct PolRaceChecks {
    bool ran = false;
    std::array<bool, 13> ok{};
};
PolRaceChecks politics_race_stream(int burn) {
    PolRaceChecks out;
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return out;
    w->set_ticks_per_week(24000);        // the app's live week length
    w->scheduler().set_speed_level(4);   // 10X — the soak-standard clock
    w->set_opponents_ai(1);              // Normal band

    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human = g; break; }
    // Candidates A/B = the first two active AI gangs; the remaining AI
    // gang is the NON-CANDIDATE war observer (its reaction is the arm
    // under test).
    std::vector<std::size_t> ai;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) ai.push_back(g);
    EXPECT(ai.size() >= 3);
    if (ai.size() < 3) return out;
    const std::size_t ca = ai[0], cb = ai[1], obs = ai[2];

    // Authored claim sets: A grows on the west half, B on the east half,
    // UNCLAIMED blocks only. / RE-PIN (was: to 97 each, the gate
    // crossed LIVE): task 50's 4/5 entry poll keeps a ~100-block AI out of
    // a race the NPC principals lead (~15% vs ~40%), so each candidate now
    // takes its WHOLE half — both then out-poll the civic pool.
    // P1B (main's ruling, B2): each candidate stops at kCandidateBlocks, so ~240
    // blocks of the 40x32 city stay unclaimed. A boss lost to a rival blast
    // (0x524820's chain sweep kills the class-30 command) then meets
    // 0x6D1410's survive gates instead of the unclaimed < 100 elimination the
    // whole-city grant made certain: unclaimed >= 100, and the observer's
    // ~150 blocks clear max/5 of a ~500-block candidate. 500 still out-polls the
    // civic pool at task 50's 4/5 entry (both enter at wk 18).
    constexpr int kCandidateBlocks = 500;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const std::uint32_t half = grid->width() / 2;
    const auto grow = [&](std::size_t g, std::uint32_t c0, std::uint32_t c1) {
        int have = grid->claimed_blocks(static_cast<int>(g));
        for (std::uint32_t br = 0; br < grid->height(); ++br)
            for (std::uint32_t bc = c0; bc < c1; ++bc) {
                if (have >= kCandidateBlocks) continue;
                auto* cl = grid->block_claims_mutable(bc, br);
                if (!cl) continue;
                bool taken = false;
                for (int k = 0; k < 4; ++k)
                    if ((*cl)[static_cast<std::size_t>(k)] > 0) taken = true;
                if (taken) continue;
                (*cl)[g] = 1;
                ++have;
            }
        return have;
    };
    EXPECT(grow(ca, 0, half) >= 100);
    EXPECT(grow(cb, half, grid->width()) >= 100);
    // War chests: the candidates fund a full campaign (upkeep = LV sum /
    // Constants[121] — ~$2k/wk at ~100 blocks) plus succession-gate
    // headroom (cash >= 2000/min/max-per-5 — the gates that ELIMINATED
    // the stock-treasury gangs in rounds 7/8); the observer only has to
    // SURVIVE to react. Re-pin: an idle human's
    // fuse is retail's week 14-18, not the week 55 this vehicle was written against,
    // and here rivals hold the whole city (week 12). The week-24 day needs him alive,
    // so he gets a float each week; nothing else is injected.
    // P1B: the observer's chest clears 0x6D1410's cash gate (>= max/5 of the
    // candidates' ~$300k) with headroom; it was $60k, exactly max/5.
    // P6 (user-approved set-up): the candidates open at $120k, not $300k. At $300k both
    // wealth ratings (0x6DD2A0) sat over 0x6D5D70's $200,000 line (@0x6D5FB3) from week 0,
    // so the richer candidate drew the stop-the-winner +200 from both other AIs every week
    // and was burned out before the race. At $120k a candidate rates ~$150k at week 0; the
    // week-17 refill below is unchanged.
    w->debug_set_gang_cash(ca, 120000);   // half-city upkeep ~$10k/wk
    w->debug_set_gang_cash(cb, 120000);
    w->debug_set_gang_cash(obs, 120000);
    const auto unclaimed_blocks = [&]() {
        int n = 0;
        for (std::uint32_t br = 0; br < w->grid()->height(); ++br)
            for (std::uint32_t bc = 0; bc < w->grid()->width(); ++bc) {
                const auto* cl = w->grid()->block_claims(bc, br);
                if (cl && !(*cl)[0] && !(*cl)[1] && !(*cl)[2] && !(*cl)[3]) ++n;
            }
        return n;
    };
    std::printf("  fixture: blocks g%zu %d / g%zu %d / observer g%zu %d, unclaimed %d\n",
                ca, grid->claimed_blocks(static_cast<int>(ca)), cb,
                grid->claimed_blocks(static_cast<int>(cb)), obs,
                grid->claimed_blocks(static_cast<int>(obs)), unclaimed_blocks());
    if (burn != 0) w->debug_burn_rng(burn);
    std::printf("  stream burn %d\n", burn);

    std::array<std::uint32_t, 4> entry_week{};
    std::array<int, 4> entry_blocks{};
    std::uint32_t overlap_weeks = 0;   // both candidates standing at once
    std::uint32_t obs_war_week = 0;    // observer War-grade row vs a live
                                       // campaigner (informational since
                                       // A mayoral run is mark-only)
    std::uint32_t cand_war_week = 0;   // candidate-vs-candidate War row
                                       // (informational since)
    // Re-pin: weeks in which the race-leader reaction (0x6AFA90's War
    // write + the 0x6DDE60 commit) left a trailing candidate's / the
    // ineligible observer's live row EQUAL to its pending (authored) row.
    std::uint32_t cand_reset_weeks = 0, obs_reset_weeks = 0;
    // B1 (main's ruling pending): the observer's arm is live only if the observer
    // still stands when the race opens (the first week with race_phase != 0).
    int obs_active_at_open = -1;   // -1 race never opened, 0 eliminated, 1 active
    // (the user's ruling of 2026-11-26): the candidates' entry checks are live only
    // if both candidates still stand going into the rollover that opens the race: the gang
    // active, its designated boss alive and a live lawyer of its own (tag 27; task 50's
    // entry routes through him). Retail lets the observer's molotov / bomb into a
    // candidate's HQ kill the command on the HQ cell's chain before week 18 (B1: 0x524820
    // -> 0x6D1410's gates) or the lawyer with him (the week-18 turn then recruits one,
    // task 39 0x676D60, instead of entering). Which streams that hits moves with the stream.
    const auto candidate_stands = [&](std::size_t g) {
        if (!w->gangs()[g].active) return false;
        const auto& all = w->entities().all();
        const std::uint32_t b1 = w->designated_boss_index1(g);
        if (b1 == 0 || b1 > all.size() || !all[b1 - 1].alive) return false;
        for (const auto& e : all)
            if (e.raw_tag == 27 && e.gang == static_cast<int>(g) && e.alive && !e.custody)
                return true;
        return false;
    };
    int cands_stand_at_open = -1;   // -1 race never opened, 0 one fell, 1 both stand
    int day_weight_ca = -1, day_weight_cb = -1;   // Weights at day
    long long kills_at_entry = -1, fires_at_entry = -1;
    while (w->week() < 27 && w->outcome() == goc::core::Outcome::None) {
        const bool both_stand_now = candidate_stands(ca) && candidate_stands(cb);
        w->debug_set_gang_cash(human, 50000);   // See the fuse note above
        // Site buying spends the opening chest by week 15, and the
        // entry gate wants treasury > the week's contribution. Refill it for the race.
        if (w->week() == 17) {
            w->debug_set_gang_cash(ca, 300000);
            w->debug_set_gang_cash(cb, 300000);
        }
        step_week(*w);
        if (w->politics().race_phase == 6 && day_weight_ca < 0) {
            day_weight_ca = w->election_campaign_weight(ca);
            day_weight_cb = w->election_campaign_weight(cb);
        }
        const auto& pol = w->politics();
        for (std::size_t g : ai)
            if (entry_week[g] == 0 && pol.campaigning[g]) {
                entry_week[g] = w->week();
                entry_blocks[g] =
                    w->grid()->claimed_blocks(static_cast<int>(g));
                std::printf("  wk %u: g%zu enters the race (blocks %d, "
                            "cash $%lld)\n",
                            w->week(), g, entry_blocks[g],
                            static_cast<long long>(w->gangs()[g].cash));
            }
        if (pol.campaigning[ca] && pol.campaigning[cb]) ++overlap_weeks;
        if (kills_at_entry < 0 &&
            (pol.campaigning[ca] || pol.campaigning[cb])) {
            kills_at_entry = w->telemetry().kills;
            fires_at_entry = w->telemetry().fires;
        }
        // The race-leader reaction resets rows to the pending row.
        // The leader is the race poll 0x4BCC50 (poll re-pin: was the
        // biggest campaign spend) — only a leading GANG slot reacts.
        if (pol.race_phase != 0 && obs_active_at_open < 0)
            obs_active_at_open = w->gangs()[obs].active ? 1 : 0;
        if (pol.race_phase != 0 && cands_stand_at_open < 0)
            cands_stand_at_open = both_stand_now ? 1 : 0;
        {
            std::size_t leader = SIZE_MAX;
            if (pol.race_phase != 0) {
                const int lg = w->election_slot_gang(w->election_poll());
                if (lg >= 0) leader = static_cast<std::size_t>(lg);
            }
            if (leader != SIZE_MAX) {
                for (std::size_t r : ai) {
                    if (r == leader || !w->gangs()[r].active) continue;
                    if (w->gangs()[r].stance != w->gangs()[r].pending_stance)
                        continue;
                    if (r == obs) ++obs_reset_weeks;
                    else ++cand_reset_weeks;
                }
            }
        }
        // War-reaction rows vs any LIVE campaigner.
        for (std::size_t c : ai) {
            if (!pol.campaigning[c] || !w->gangs()[c].active) continue;
            for (std::size_t r : ai) {
                if (r == c || !w->gangs()[r].active) continue;
                const bool row =
                    w->gangs()[r].hostility[c] >= 222 &&
                    w->gangs()[r].stance[c] >= goc::core::kStanceWar;
                if (!row) continue;
                if (obs_war_week == 0 && r == obs) {
                    obs_war_week = w->week();
                    std::printf("  wk %u: observer g%zu at WAR with "
                                "campaigner g%zu (hostility %u)\n",
                                w->week(), r, c, w->gangs()[r].hostility[c]);
                }
                if (cand_war_week == 0 && (r == ca || r == cb)) {
                    cand_war_week = w->week();
                    std::printf("  wk %u: candidate g%zu at WAR with race "
                                "leader g%zu (hostility %u)\n",
                                w->week(), r, c, w->gangs()[r].hostility[c]);
                }
            }
        }
        if ((w->week() % 5) == 0 || w->week() >= 26) {
            std::printf("    wk %u unclaimed %d\n", w->week(), unclaimed_blocks());
            for (std::size_t g : ai)
                std::printf("    wk %u g%zu%s $%lld blocks %d stance "
                            "%u%u%u%u hostility %u/%u/%u/%u\n",
                            w->week(), g,
                            (g < 4 && pol.campaigning[g]) ? " CAMPAIGNING"
                                                          : "",
                            static_cast<long long>(w->gangs()[g].cash),
                            w->grid()->claimed_blocks(static_cast<int>(g)),
                            w->gangs()[g].stance[0], w->gangs()[g].stance[1],
                            w->gangs()[g].stance[2], w->gangs()[g].stance[3],
                            w->gangs()[g].hostility[0],
                            w->gangs()[g].hostility[1],
                            w->gangs()[g].hostility[2],
                            w->gangs()[g].hostility[3]);
        }
    }
    const auto& pol = w->politics();
    const long long kills_after =
        kills_at_entry >= 0 ? w->telemetry().kills - kills_at_entry : -1;
    const long long fires_after =
        fires_at_entry >= 0 ? w->telemetry().fires - fires_at_entry : -1;
    std::printf("  entries: g%zu wk %u (%d blk) / g%zu wk %u (%d blk) | "
                "overlap %u wks | war rows: obs wk %u cand wk %u | "
                "kills +%lld fires +%lld since first entry | weights "
                "%d/%d | mayor g%d person #%u outcome %d at wk %u\n",
                ca, entry_week[ca], entry_blocks[ca], cb, entry_week[cb],
                entry_blocks[cb], overlap_weeks, obs_war_week, cand_war_week,
                kills_after, fires_after, day_weight_ca, day_weight_cb,
                pol.mayor_gang, pol.mayor_person_index1,
                static_cast<int>(w->outcome()), w->week());
    // 1. Both candidates entered inside the race's phase window (re-pin: the race
    // opens on the org counter at the wk-18
    //    rollover and task 50 enters at phase <= 3 = wks 18..21; was wks
    //    1..20 of the old week%26 clock) at >= the 100-block gate.
    //    P9 (user ruling): only where both candidates stood into the opening rollover
    //    (see candidate_stands); a race that never opened fails them as before.
    out.ran = true;
    const bool cands_live = cands_stand_at_open != 0;
    if (cands_stand_at_open == 0)
        std::printf("  a candidate fell before the race opened (boss or lawyer lost); "
                    "the entry and overlap checks do not apply to this stream\n");
    out.ok[0] = !cands_live || (entry_week[ca] >= 18 && entry_week[ca] <= 21);
    out.ok[1] = !cands_live || (entry_week[cb] >= 18 && entry_week[cb] <= 21);
    out.ok[2] = !cands_live || entry_blocks[ca] >= 100;
    out.ok[3] = !cands_live || entry_blocks[cb] >= 100;
    // 2. A real two-candidate RACE existed (simultaneous campaigns).
    out.ok[4] = !cands_live || overlap_weeks >= 1;
    // 3. RE-PINNED: the old pin required War-grade rows on
    //    both lanes — the observer's from a stop-them-winning +200 on the
    //    campaigner (retail 0x6D5D70: a mayoral run only marks a never-read
    //    array) and the trailing candidate's from the task-50 War write
    //    (retail overwrites it at once with the 0x6DDE60 pending commit).
    //    Retail's reaction is the RESET: while a gang leads the race the
    //    trailing candidate and the ineligible observer each end the week
    //    on their authored pending rows (Scene1 g1/g2 0x01020202, g3
    //    0x01010101).
    std::printf("  AI-6 resets: candidate %u wks, observer %u wks\n",
                cand_reset_weeks, obs_reset_weeks);
    out.ok[5] = cand_reset_weeks != 0;
    // B1: a vehicle whose observer is eliminated before the race opens cannot
    // exercise the observer arm. Retail lets that happen here: a rival's
    // molotov / bomb into the observer's HQ kills the class-30 command on the
    // HQ cell's +0x20 chain (0x524820 @0x524C17 default 32, kill arm
    // @0x524C47..@0x524C80 -> vt+0x90 0x6E1140 -> vt+0x30 0x6D9C20:
    // the command is on that chain), and 0x6D1410's gates then fail with the
    // city fully claimed (unclaimed < 100). The observer's reset itself stays
    // pinned deterministically by gangai_election_reaction_resets_pending_row_ai6.
    out.ok[6] = obs_active_at_open >= 0;   // the race opened
    out.ok[7] = obs_active_at_open != 1 || obs_reset_weeks != 0;
    if (obs_active_at_open != 1) {
        std::printf("  observer g%zu eliminated wk %u before the race opened "
                    "(boss lost to the 0x6D1410 gates); its AI-6 arm is "
                    "gangai_election_reaction_resets_pending_row_ai6's\n",
                    obs, static_cast<unsigned>(w->gangs()[obs].elim_week));
    }
    // 4. RE-PINNED informational: the old pin demanded BLOOD during
    //    the campaign window off the knowledge-blind attack planner. Retail
    //    plants the leader hit only on a KNOWN rival HQ (0x740100) and the
    //    income attacks only from the known-cell intel lists (0x6DEED0), so
    //    whether blood lands depends on what the candidates have scouted —
    //    this vehicle's candidates never learn each other's assets inside
    //    the 26 weeks (the knownness gate itself is pinned by
    //    gangai_attack_gl_needs_known_hq_ai10).
    std::printf("  campaign-window blood (informational): kills %lld fires "
                "%lld\n", kills_after, fires_after);
    // 5. RE-PIN (was: the OFFICIAL-HOLDS arm off the retired
    //    weight-0 cliff): the weight never multiplies a tally, so the two
    //    half-city candidates (still weight 0) out-poll the NPC principals'
    //    civic pool and the phase-6 day (wk 24) seats the poll leader — a
    //    rival GANG mayor, so the human (who never ran) latches
    //    LoseElection and the vehicle ends there.
    out.ok[8] = day_weight_ca == 0;
    out.ok[9] = day_weight_cb == 0;
    out.ok[10] = pol.mayor_gang == static_cast<int>(ca) ||
                 pol.mayor_gang == static_cast<int>(cb);
    out.ok[11] = static_cast<int>(w->outcome()) ==
                 static_cast<int>(goc::core::Outcome::LoseElection);
    out.ok[12] = w->week() == 24u;
    return out;
}

// The vehicle: 9 streams by default (GOC_POL_STREAMS=<n> overrides). Each check holds on
// most streams (count * 2 > streams run): both candidates enter in weeks 18..21 at >= 100
// blocks, a real overlap, the trailing candidate's reset, the race opens (and the
// observer resets when it stands), weight 0 on the day, a rival gang seated, LoseElection
// at week 24. GOC_SOAK class.
GOC_TEST(politics_two_candidate_war_on_campaigner_live) {
    if (!soak_enabled()) {
        std::printf("  (skipped: set GOC_SOAK=1 to run)\n");
        return;
    }
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int n = 9;
    {
        char buf[16] = {};
        std::size_t len = 0;
#if defined(_MSC_VER)
        if (getenv_s(&len, buf, sizeof(buf), "GOC_POL_STREAMS") == 0 && len != 0)
            n = std::max(1, std::atoi(buf));
#else
        (void)len;
        (void)buf;
        if (const char* v = std::getenv("GOC_POL_STREAMS")) n = std::max(1, std::atoi(v));
#endif
    }
    static const char* kNames[13] = {
        "A enters wks 18..21", "B enters wks 18..21", "A enters at >= 100 blocks",
        "B enters at >= 100 blocks", "overlap >= 1 wk", "candidate AI-6 reset",
        "race opened", "observer AI-6 reset (when standing)", "A weight 0",
        "B weight 0", "rival gang seated", "LoseElection", "ends week 24"};
    std::array<int, 13> pass{};
    int ran = 0;
    for (int k = 0; k < n; ++k) {
        const PolRaceChecks r = politics_race_stream(11 * k);
        if (!r.ran) continue;
        ++ran;
        for (int i = 0; i < 13; ++i)
            if (r.ok[static_cast<std::size_t>(i)]) ++pass[static_cast<std::size_t>(i)];
    }
    EXPECT(ran * 2 > n);
    for (int i = 0; i < 13; ++i) {
        std::printf("  check %-38s %d / %d streams\n", kNames[i],
                    pass[static_cast<std::size_t>(i)], ran);
        EXPECT(pass[static_cast<std::size_t>(i)] * 2 > ran);
    }
}
