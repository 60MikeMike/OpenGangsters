// Hire pool / payroll / stat history / relations / armory tests (the sim
// state behind the management screens: hire model,
// HirePool_RollPerson 0x5D1FB0 rank/wage/price shape, GOCS v2 persistence).
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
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

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

}  // namespace

GOC_TEST(hire_pool_filled_on_load_with_valid_candidates) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const auto& pool = w->hire_pool();
    EXPECT(pool.size() >= 8);
    // 8..12 hoods + up to one accountant and one lawyer (market).
    EXPECT(pool.size() <= 14);
    for (const auto& c : pool) {
        EXPECT(!c.name.empty());
        EXPECT(c.rank >= 0 && c.rank <= 3);
        if (c.tag == 26 || c.tag == 27) {
            // One figure, the 0x4607B0 quote at no gang.
            EXPECT_EQ(c.wage, c.price);
            EXPECT(c.price >= 136 && c.price <= 183);
            continue;
        }
        EXPECT_EQ(static_cast<int>(c.tag), 29);
        // Wage: 24 + 8*rank + 4*(0..3), always a multiple of 4.
        EXPECT(c.wage >= 24 && c.wage <= 60);
        EXPECT(c.wage % 4 == 0);
        // Price (05_economy §10.1 Constants roll): CIVILIAN_FEAR_BASE(-20) +
        // hostility(20 + 0..129) + 0..99, floored at 10 => [10, 248].
        EXPECT(c.price >= 10 && c.price <= 248);
        // No table is wired here: the pool's fallback roll, 0 + rand % 40 on each
        // (the stock file's Poor Hood / Poor Lt rows). The floors
        // this read before, 30 and 40, were the staged roll's (30 + 30 * rank +
        // rand % 80, +10 on intimidation), which ran to 179 against the file's 63.
        EXPECT(c.stealth <= 39);
        EXPECT(c.intimidation <= 39);
        EXPECT(c.firearms <= 39);
    }
}

GOC_TEST(hire_spawns_member_and_charges_price) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    const std::size_t ents_before = w->entities().all().size();
    const std::size_t pool_before = w->hire_pool().size();
    const int price = w->hire_pool()[0].price;
    const int wage = w->hire_pool()[0].wage;
    const long wages_before = w->weekly_wages(g);

    EXPECT(w->hire(0));
    EXPECT_EQ(w->entities().all().size(), ents_before + 1);
    EXPECT_EQ(w->hire_pool().size(), pool_before - 1);
    EXPECT_EQ(w->gangs()[g].cash, 100000 - price);

    const goc::core::Entity& e = w->entities().all().back();
    EXPECT_EQ(static_cast<int>(e.raw_tag), 29);
    EXPECT_EQ(static_cast<int>(e.source_section), 0xFF);
    EXPECT_EQ(e.gang, static_cast<int>(g));
    // 0x6D8D10 pays the 0x460A20 quote (+0x7E :=
    // +0x9A), not the pool's display wage.
    (void)wage;
    EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e));
    EXPECT_EQ(static_cast<int>(e.wage), static_cast<int>(e.wage_demand));
    EXPECT(e.alive);
    // The authored roster draws its +0x7E too.
    EXPECT_EQ(w->weekly_wages(g), wages_before + static_cast<long>(e.wage));

    // Cannot hire when broke.
    w->debug_set_gang_cash(g, 0);
    EXPECT(!w->hire(0));
}

// HirePool_RollPerson 0x5D1FB0 rolls a per-gang attitude pair --
// hostility[g] = CIVILIAN_HOSTILITY_BASE(20) + rand%130, fear[g] =
// CIVILIAN_FEAR_BASE(-20) + hostility[g] + rand%100 (clamped 0..255); gang 0's
// fear draw is the asking-price draw. The hire carries the pair onto the
// person (the 0x5A4400 resistance then reads real bytes, not the 128 stand-in).
GOC_TEST(hire_candidate_attitude_pair_rolls_per_0x5D1FB0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    bool any_spread = false;
    for (const auto& c : w->hire_pool()) {
        for (std::size_t g = 0; g < 4; ++g) {
            const int h = c.hostility[g], f = c.fear[g];
            EXPECT(h >= 20 && h <= 149);
            EXPECT(f >= std::max(0, h - 20) && f <= h + 79);
            if (h != c.hostility[0]) any_spread = true;
        }
        if (c.tag == 29 && c.price > 10)
            EXPECT_EQ(static_cast<int>(c.fear[0]), c.price);
    }
    EXPECT(any_spread);   // four independent rolls, not one copied byte
    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    const auto cand = w->hire_pool()[0];
    EXPECT(w->hire(0));
    const goc::core::Entity& e = w->entities().all().back();
    for (std::size_t k = 0; k < 4; ++k) {
        EXPECT_EQ(static_cast<int>(e.attitude_hostility[k]),
                  static_cast<int>(cand.hostility[k]));
        EXPECT_EQ(static_cast<int>(e.attitude_fear[k]),
                  static_cast<int>(cand.fear[k]));
    }
}

GOC_TEST(hire_payroll_charges_weekly_and_history_grows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 500000);
    EXPECT(w->hire(0));
    const long wages = w->weekly_wages(g);
    EXPECT(wages > 0);

    // Roll exactly one week; the finance pass pays the wage bill (the
    // full/half/none ladder) and books it into the +0x4FC ledger lane.
    // gang_net now carries EVERY treasury delta (profits, remits, wages,
    // levy), so the reconciliation is cash == before + gang_net.
    w->set_ticks_per_week(50);
    w->scheduler().set_speed_level(0);
    const std::uint32_t week0 = w->week();
    const std::int64_t cash_before = w->gangs()[g].cash;
    while (w->week() == week0) w->advance(0.001);
    long weekly_credit = 0;
    if (g < w->last_week().gang_net.size())
        weekly_credit = w->last_week().gang_net[g];
    EXPECT_EQ(w->gangs()[g].cash, cash_before + weekly_credit);
    // The wage bill itself is visible in the ledger snapshot (full pay:
    // 500000 covers any hire's wage).
    EXPECT(g < w->last_week().gang_ledgers.size());
    if (g < w->last_week().gang_ledgers.size()) {
        EXPECT_EQ(w->last_week().gang_ledgers[g].wages_paid, wages);
        EXPECT_EQ(static_cast<int>(w->last_week().gang_ledgers[g].pay_level), 2);
    }

    // History captured the week (post-commit treasuries).
    EXPECT(!w->history().empty());
    const goc::core::WeekStat& s = w->history().back();
    EXPECT_EQ(s.week, w->week());
    EXPECT_EQ(s.gang_cash.size(), w->gangs().size());
    EXPECT_EQ(s.gang_cash[g], w->gangs()[g].cash);

    // Pool refreshed weekly: still a sane size (8..12 hood target + up to
    // one specialist append per profession — the coin flips).
    EXPECT(w->hire_pool().size() >= 8);
    EXPECT(w->hire_pool().size() <= 14);
}

GOC_TEST(hire_dismiss_releases_member) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    const long wages_before = w->weekly_wages(g);
    EXPECT(w->hire(0));
    const std::size_t idx = w->entities().all().size() - 1;
    EXPECT(w->weekly_wages(g) > wages_before);
    w->dismiss(idx);
    EXPECT_EQ(w->entities().all()[idx].gang, -1);
    EXPECT_EQ(w->weekly_wages(g), wages_before);
}

GOC_TEST(relations_default_hostile_and_symmetric) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t n = w->gangs().size();
    EXPECT(n >= 2);
    std::size_t a = human_gang(*w);
    std::size_t b = (a + 1) % n;
    // Self = neutral; rival rows now derive from the AUTHORED sections 6-9
    // stance matrix (Scene1: gangs 0-2 Alliance, all at War with gang 3 —
    // the old flat "-1 hostile" default pinned the pre- bug).
    EXPECT_EQ(w->relation(a, a), 0);
    if (n >= 4 && a == 0) {
        EXPECT_EQ(w->relation(a, 1), 2);    // authored Alliance
        EXPECT_EQ(w->relation(a, 3), -2);   // authored War
    }

    w->set_relation(a, b, -2);            // declare war
    EXPECT_EQ(w->relation(a, b), -2);
    EXPECT_EQ(w->relation(b, a), -2);     // symmetric
    w->set_relation(a, b, 9);             // clamped
    EXPECT_EQ(w->relation(a, b), 2);
}

GOC_TEST(armory_buy_deducts_and_stocks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 1000);
    const int price = goc::core::World::armory_price(2);   // Tommy Gun
    EXPECT(price > 0);
    // Stocks now start at the authored sections 6-9 budget dwords
    // So the assertions are delta-based.
    const std::int32_t base = w->armory(g)[2];
    EXPECT(w->buy_armory(g, 2));
    EXPECT_EQ(w->armory(g)[2], base + 1);
    EXPECT_EQ(w->gangs()[g].cash, 1000 - price);
    // Refuses when unaffordable.
    w->debug_set_gang_cash(g, 1);
    EXPECT(!w->buy_armory(g, 2));
    EXPECT_EQ(w->armory(g)[2], base + 1);
}

// The full retail armoury catalogue — rifle / twin
// pistols / truck / speedster rows at the 0x650EE0 price-word values;
// vehicle buys join the garage; the shooter ladder reaches the new guns.
GOC_TEST(armory_ext07_catalogue_and_vehicles) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    using W = goc::core::World;
    EXPECT_EQ(W::kArmorySlots, 10);
    EXPECT_EQ(std::string(W::armory_name(W::kArmoryRifle)), "Rifle");
    EXPECT_EQ(std::string(W::armory_name(W::kArmoryTwinPistols)),
              "Twin Pistols");
    EXPECT_EQ(std::string(W::armory_name(W::kArmoryTruck)), "Truck");
    EXPECT_EQ(std::string(W::armory_name(W::kArmorySpeedster)), "Speedster");
    // The retail price words: rifle 750, twins 3000,
    // truck 3000, speedster 5000; the legacy six unchanged.
    EXPECT_EQ(W::armory_price(W::kArmoryRifle), 750);
    EXPECT_EQ(W::armory_price(W::kArmoryTwinPistols), 3000);
    EXPECT_EQ(W::armory_price(W::kArmoryTruck), 3000);
    EXPECT_EQ(W::armory_price(W::kArmorySpeedster), 5000);
    EXPECT_EQ(W::armory_price(W::kArmoryPistol), 100);
    EXPECT_EQ(W::armory_price(W::kArmoryShotgun), 2000);

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 50000);
    const std::int32_t fleet0 = w->gangs()[g].garage_vehicles;
    EXPECT(w->buy_armory(g, W::kArmoryTruck));
    EXPECT(w->buy_armory(g, W::kArmorySpeedster));
    EXPECT_EQ(w->gangs()[g].garage_vehicles, fleet0 + 2);   // fleet grows
    EXPECT(w->buy_armory(g, W::kArmoryRifle));
    EXPECT_EQ(w->armory(g)[W::kArmoryRifle], 1);
}

GOC_TEST(hire_state_roundtrips_through_gocs_v2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    EXPECT(w->hire(0));
    const std::int32_t pistols0 = w->armory(g)[0];   // authored budget seed
    EXPECT(w->buy_armory(g, 0));
    w->set_relation(g, (g + 1) % w->gangs().size(), -2);
    const goc::core::Entity hired = w->entities().all().back();
    const std::size_t pool_n = w->hire_pool().size();

    const std::string tmp =
        goctest::temp_fixture("goc_hirepool_test");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));

    // Fresh world (no hired members), then restore.
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->entities().all().size(), w->entities().all().size());
    const goc::core::Entity& e2 = w2->entities().all().back();
    EXPECT_EQ(static_cast<int>(e2.source_section), 0xFF);
    EXPECT_EQ(e2.gang, hired.gang);
    EXPECT_EQ(static_cast<int>(e2.wage), static_cast<int>(hired.wage));
    EXPECT_EQ(static_cast<int>(e2.firearms), static_cast<int>(hired.firearms));
    EXPECT_EQ(w2->hire_pool().size(), pool_n);
    EXPECT_EQ(w2->armory(g)[0], pistols0 + 1);
    EXPECT_EQ(w2->relation(g, (g + 1) % w2->gangs().size()), -2);
    EXPECT_EQ(w2->gangs()[g].cash, w->gangs()[g].cash);

    std::error_code ec;
    fs::remove(tmp, ec);
}
