// Hire / payroll / stat history / relations / armory tests (the sim state behind the
// management screens, GOCS v2 persistence). the rolled hire pool is
// retired; a hire here is the register's (tests/hire_helper.h, World::hire_listed).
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
#include "hire_helper.h"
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

GOC_TEST(hire_spawns_member_and_charges_price) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;

    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    const std::size_t ents_before = w->entities().all().size();
    const long wages_before = w->weekly_wages(g);

    // The hire through the register; the pool's row, its price and the
    // broke refusal went with the pool (the register 0x6D8D10 reads no treasury).
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);
    EXPECT_EQ(w->entities().all().size(), ents_before + 1);

    const goc::core::Entity& e = w->entities().all().back();
    EXPECT_EQ(static_cast<int>(e.raw_tag), 29);
    EXPECT_EQ(static_cast<int>(e.source_section), 0xFF);
    EXPECT_EQ(e.gang, static_cast<int>(g));
    // 0x6D8D10 pays the 0x460A20 quote (+0x7E :=
    // +0x9A).
    EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e));
    EXPECT_EQ(static_cast<int>(e.wage), static_cast<int>(e.wage_demand));
    EXPECT(e.alive);
    // The authored roster draws its +0x7E too.
    EXPECT_EQ(w->weekly_wages(g), wages_before + static_cast<long>(e.wage));
}

GOC_TEST(hire_payroll_charges_weekly_and_history_grows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 500000);
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);   // The register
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
}

GOC_TEST(hire_dismiss_releases_member) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    const long wages_before = w->weekly_wages(g);
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);   // The register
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
    // S28 (main's approval; the authored words, from 3b6923d3): Scene1's human starts with word
    // 206's rifles on the rifle slot (+0x338, code 1: the loader 0x4474A0 @0x447633, the hire
    // 0x6D8D10 L39-L56), so the buy adds one to that count, not to 0.
    const std::int32_t rifles0 = w->armory(g)[W::kArmoryRifle];
    EXPECT(w->buy_armory(g, W::kArmoryRifle));
    EXPECT_EQ(w->armory(g)[W::kArmoryRifle], rifles0 + 1);
}

GOC_TEST(hire_state_roundtrips_through_gocs_v2) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = human_gang(*w);
    w->debug_set_gang_cash(g, 100000);
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);   // The register
    const std::int32_t pistols0 = w->armory(g)[0];   // authored budget seed
    EXPECT(w->buy_armory(g, 0));
    w->set_relation(g, (g + 1) % w->gangs().size(), -2);
    const goc::core::Entity hired = w->entities().all().back();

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
    EXPECT_EQ(w2->armory(g)[0], pistols0 + 1);
    EXPECT_EQ(w2->relation(g, (g + 1) % w2->gangs().size()), -2);
    EXPECT_EQ(w2->gangs()[g].cash, w->gangs()[g].cash);

    std::error_code ec;
    fs::remove(tmp, ec);
}
