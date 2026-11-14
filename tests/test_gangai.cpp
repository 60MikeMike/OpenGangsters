// Gang AI / racket tests: occupier seeding, extortion write-back, protection
// collection, and the weekly AI issuing racket orders on claimed turf.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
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

}  // namespace

// Re-pin: this test used to assert "stock scenes start racket-free"
// (the tag-15 occupier owner bits are 0 in every stock file). The racket
// word is cell+0x30, bound from section 12 step 1 (0x42E520):
// Scene1's business masters carry 430 of the 434 links (the other 4 are the
// gangs' type-2 HQ premises).
GOC_TEST(gangai_occupiers_seeded_with_stock_rackets) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t rackets = 0, with_attitude = 0, masters = 0;
    for (const auto& c : w->grid()->cells()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        ++masters;
        if (c.racket_gang >= 0) ++rackets;
        for (int g = 0; g < 4; ++g) {
            if (c.occ_hostility[g] != 128 || c.occ_fear[g] != 128) {
                ++with_attitude;
                break;
            }
        }
    }
    std::printf("  masters=%zu seeded-attitudes=%zu rackets=%zu\n", masters,
                with_attitude, rackets);
    EXPECT_EQ(rackets, 430u);          // The s12 stock links
    EXPECT(with_attitude > masters / 2);   // tag-15 attitudes landed
}

GOC_TEST(gangai_kill_order_executes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    static auto combat = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(combat.has_value());
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !combat) return;
    w->set_combat_tables(&*combat);

    // Civilians all start INSIDE their buildings (population director) —
    // run the sim briefly so walkers step out onto the pavements before
    // picking an outdoor victim.
    w->debug_run_ticks(1500);

    // Shooter: an outdoor gang person; victim: the nearest outdoor civilian.
    const auto& all = w->entities().all();
    std::size_t shooter = static_cast<std::size_t>(-1), victim = static_cast<std::size_t>(-1);
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        if (shooter == static_cast<std::size_t>(-1) &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) && e.gang >= 0) {
            shooter = i;
        }
    }
    EXPECT(shooter != static_cast<std::size_t>(-1));
    if (shooter == static_cast<std::size_t>(-1)) return;
    const auto& se = all[shooter];
    int best = 1 << 30;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || e.raw_tag != 16) continue;
        if (e.id == 0) continue;
        if (!w->movement().walkable(e.fine_col, e.fine_row)) continue;
        const int d = std::max(std::abs(e.fine_col - se.fine_col),
                               std::abs(e.fine_row - se.fine_row));
        if (d < best) { best = d; victim = i; }
    }
    EXPECT(victim != static_cast<std::size_t>(-1));
    if (victim == static_cast<std::size_t>(-1)) return;

    // Re-pin: an unarmed Kill becomes an Assault (0x4D6E40 ph0);
    // the shooter carries a pistol (+0xC4 = 9) as a dispatched member would.
    const_cast<goc::core::EntityStore&>(w->entities()).all_mutable()[shooter].weapon = 9;
    goc::core::Order kill;
    kill.kind = goc::core::OrderKind::KillPerson;
    kill.target_id = all[victim].id;
    kill.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    w->orders().assign(shooter, kill);
    for (int i = 0; i < 12; ++i) {
        w->debug_run_ticks(1000);
        const auto& sh = w->entities().all()[shooter];
        const auto& vi = w->entities().all()[victim];
        if (!vi.alive) break;
        if (i < 4 || i == 11)
            std::printf("  t=%d shooter=(%u,%u) victim=(%u,%u) alive=%d\n",
                        (i + 1) * 1000, sh.fine_col, sh.fine_row, vi.fine_col,
                        vi.fine_row, vi.alive ? 1 : 0);
    }
    const auto& v = w->entities().all()[victim];
    std::printf("  victim id=%u alive=%d, order %s\n", v.id, v.alive ? 1 : 0,
                w->orders().queue(shooter)->has_current() ? "OPEN" : "done");
    EXPECT(!v.alive);                                    // the hit landed
    EXPECT(!w->orders().queue(shooter)->has_current());  // order completed
}

GOC_TEST(gangai_weekly_rackets_grow_treasuries) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    // Roll several weeks with the sim running: AI gangs extort then collect.
    // 2400-tick weeks: the weekly planner now recalls the WHOLE auto-issued
    // book at each rollover (the retail 0x6D6DA0 rebuild), so the
    // old 600-tick compressed week wiped every extortion walk before the
    // collector could arrive; ~25 walkable cells per week keeps the
    // walk->extort->racket loop live at test scale (real weeks are 24000).
    w->set_ticks_per_week(2400);
    w->scheduler().set_speed_level(0);
    std::int64_t ai_cash0 = 0;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human) human = g;
        else ai_cash0 += w->gangs()[g].cash;
    }
    std::int64_t carried_peak = 0;   // peak sum of AI collector carry tills
    for (int i = 0; i < 6; ++i) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) {
            w->advance(0.002);
            std::int64_t t = 0;
            for (const auto& e : w->entities().all())
                if (e.kind == goc::core::EntityKind::Person && e.gang >= 0 &&
                    static_cast<std::size_t>(e.gang) != human && e.till > 0)
                    t += e.till;
            if (t > carried_peak) carried_peak = t;
        }
    }
    std::size_t rackets = 0;
    for (const auto& c : w->grid()->cells())
        if (c.racket_gang >= 0) ++rackets;
    std::int64_t ai_cash1 = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (g != human) ai_cash1 += w->gangs()[g].cash;
    std::printf("  after 6 weeks: rackets=%zu aiCash %lld -> %lld carriedPeak=%lld\n",
                rackets, static_cast<long long>(ai_cash0),
                static_cast<long long>(ai_cash1),
                static_cast<long long>(carried_peak));
    EXPECT(rackets > 10u);        // AI gangs extorted their turf
    // Racket money flows: shakedowns/collections land in the collectors'
    // carry tills (+0x134) and reach treasuries via the finance remit /
    // meeting check-in banking (unit-tested in ownership_/meetings_). The
    // old `aiCash grows in 6 weeks` assertion was calibrated against the
    // pre- #2 bug where extortion emptied the ENTIRE till instead
    // of demand+backlog (0x626EE0) — a windfall that outran HQ upkeep and
    // the AI's recruit/armory spending; the faithful take does not, so net
    // worth may legitimately fall during the early investment phase.
    EXPECT(carried_peak > 0);
    EXPECT(ai_cash1 > 0);         // and nobody spent themselves bankrupt
}

GOC_TEST(gangai_strategic_layer_stances_and_growth) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;

    int members0 = 0;
    for (const auto& e : w->entities().all())
        if (e.alive && e.gang >= 0 && e.gang != static_cast<int>(human) &&
            e.kind == goc::core::EntityKind::Person)
            ++members0;

    for (int i = 0; i < 4; ++i) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.002);
    }

    // Stance machine ran: snapshots moved off the 128 default and stances
    // hold a legal value; recruiting grew at least one AI roster; weapons
    // were purchased for some gang.
    bool snap_moved = false, stances_legal = true;
    long guns = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g) {
        if (!w->gangs()[g].active) continue;
        for (int i = 0; i < 4; ++i) {
            if (w->gangs()[g].hostility_snapshot[i] != 128) snap_moved = true;
            if (w->gangs()[g].stance[i] > 4) stances_legal = false;
        }
        for (int s = 0; s < 3; ++s) guns += w->armory(g)[s];
    }
    int members1 = 0;
    for (const auto& e : w->entities().all())
        if (e.alive && e.gang >= 0 && e.gang != static_cast<int>(human) &&
            e.kind == goc::core::EntityKind::Person)
            ++members1;
    std::printf("  AI members %d -> %d, guns=%ld, snapMoved=%d\n", members0,
                members1, guns, snap_moved ? 1 : 0);
    EXPECT(snap_moved);
    EXPECT(stances_legal);
    EXPECT(members1 > members0);   // ai_recruit hired
    EXPECT(guns > 0);              // ai_buy_weapons bought
}

// Budget brake: the weekly finance pass refills the +0x518 AI budget
// from the FREE treasury by the opponents byte (4/5 active
// difficulties, /2 Passive), and the AI spend passes (recruit hires,
// weapon/vehicle buys) debit it — a broke gang gets budget 0 and stops
// hiring instead of the recruit-for-cancelled-orders death spiral.
GOC_TEST(gangai_budget_formula_and_recruit_brake) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    std::size_t ai = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != human && w->gangs()[g].active) { ai = g; break; }
    EXPECT(ai != SIZE_MAX);
    if (ai == SIZE_MAX) return;

    // Deep-05 §8.4 formula, both difficulty branches, via the pass itself.
    {
        std::vector<goc::core::GangDef> gangs(1);
        gangs[0].active = true;
        gangs[0].cash = 1000;
        goc::core::EntityStore ents;
        goc::core::PoliticsState pol;
        goc::core::weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr,
                                       nullptr, /*opponents_ai=*/0);
        EXPECT_EQ(static_cast<long long>(gangs[0].ledger.ai_budget), 500ll);
        gangs[0].cash = 1000;
        goc::core::weekly_finance_pass(gangs, ents, nullptr, &pol, nullptr,
                                       nullptr, /*opponents_ai=*/2);
        EXPECT_EQ(static_cast<long long>(gangs[0].ledger.ai_budget), 800ll);
    }

    // Behavioral brake: zero the AI gang's treasury -> weekly budget 0 ->
    // the recruit/armory passes hire and buy NOTHING for it (the old build
    // hired weekly through the skill-target clause regardless of money).
    w->debug_set_gang_cash(ai, 0);
    auto count_members = [&](std::size_t g) {
        int n = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive &&
                !e.custody && e.gang == static_cast<int>(g))
                ++n;
        return n;
    };
    const int m0 = count_members(ai);
    // One rolled week: the finance pass sets the budget from cash 0 (the
    // gang earns a little racket income mid-week at most).
    const std::uint32_t wk = w->week();
    int guard = 0;
    while (w->week() == wk && ++guard < 100000) {
        w->advance(0.002);
        w->debug_set_gang_cash(ai, 0);   // hold the treasury on the floor
    }
    const int m1 = count_members(ai);
    std::printf("  broke AI gang members %d -> %d (budget %lld)\n", m0, m1,
                static_cast<long long>(w->gangs()[ai].ledger.ai_budget));
    EXPECT(m1 <= m0);   // no budget, no hires (deaths may shrink it)
}
