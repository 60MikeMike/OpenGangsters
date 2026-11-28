// (2026-11-13): the pacing stack on lane/s13 (onward).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

bool s22_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> s22_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t s22_first_ai_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

}  // namespace

// S22 step 1 (main's ruling on S21's read): task 45's unarmed arm pays and arms nobody.
// 0x4B76B0 L53-L54: unarmed = 0x6D8B80 (thunk 0x40715D) less stocks 203..207. With unarmed > 0
// the arm L125-L158 takes the pistol word 4773 from +0x514 and +0x518 (unarmed x price when the
// budget covers it, L154-L157) and writes no stock word. The only writers that raise 203..207 are
// the gang ctor 0x6CC190 L257, the lieutenant release 0x48D830 L28-41, the human's equip moves
// 0x683530 / 0x683680, the rebalance arm's [206] += 2 and the succession split 0x6D1410
// L1126-1131. So the same men stay unarmed and the gang pays again the next week (C10: g1 /
// g3 lose a flat 5,500 / 8,900 a week). The recode's PORTING DECISION (1) added
// the bought pistols to the stock, and its spend stopped after one week.
GOC_TEST(s22_unarmed_arm_pays_every_week_and_raises_no_stock) {
    if (!s22_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s22_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s22_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    const long long men = w->gang_list_strength(g);
    const long long price = goc::core::World::armory_price(0);   // word 4773
    long long paid[2] = {0, 0};
    for (int week = 0; week < 2; ++week) {
        w->debug_set_gang_cash(g, 200000);
        w->debug_set_gang_budget(g, 200000);
        w->debug_run_ai_purchases(g);
        paid[week] = 200000 - w->gangs()[g].cash;
    }
    const std::int32_t* arm = w->armory(g);
    std::printf("  men %lld, paid %lld then %lld, stocks %d/%d/%d/%d/%d\n", men, paid[0], paid[1],
                arm[0], arm[1], arm[2], arm[4], arm[5]);
    EXPECT(men > 0);
    EXPECT_EQ(paid[0], men * price);
    EXPECT_EQ(paid[1], men * price);
    EXPECT_EQ(arm[0] + arm[1] + arm[2] + arm[4] + arm[5], 0);
}

// S22 step 1, retail's quirk on a negative budget: the unarmed arm divides +0x518 by the pistol
// word with a signed `cdq; idiv ecx` (0x4B76B0 @0x4B774E). With the budget below 0 the quotient
// is negative (truncated toward zero), unarmed >= it, so the arm at @0x4B7773-@0x4B778B
// subtracts price x quotient, a negative sum, from both words: +0x514 gains the multiple and
// +0x518 is left at the remainder (-99..0).
GOC_TEST(s22_unarmed_arm_on_a_negative_budget_returns_the_multiple) {
    if (!s22_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s22_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s22_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, -5050);
    w->debug_run_ai_purchases(g);
    const std::int32_t* arm = w->armory(g);
    std::printf("  cash 200,000 -> %lld, budget -5,050 -> %lld\n",
                static_cast<long long>(w->gangs()[g].cash),
                static_cast<long long>(w->gangs()[g].ledger.ai_budget));
    EXPECT_EQ(static_cast<long long>(w->gangs()[g].cash), 205000ll);
    EXPECT_EQ(static_cast<long long>(w->gangs()[g].ledger.ai_budget), -50ll);
    EXPECT_EQ(arm[0] + arm[1] + arm[2] + arm[4] + arm[5], 0);
}

// S22 step 1: task 45 reads no +0x340 (word 208, the sixth weapon row of 0x5304D0)
// and writes no stock but [206] (0x4B76B0 L85 / L98 / L121). The recode spent the scheduling
// error -6's +0x340 bumps (0x6D6070 L648-L649) as pistols added to arm[0] (word 204).
GOC_TEST(s22_weapons_task_spends_no_armory_budget_as_pistols) {
    if (!s22_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s22_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s22_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    // Everyone armed with the basic weapon and more: unarmed < 0, 3 * [204] > armed, the
    // rebalance arm. Its ratios divide by armed - [204] = 0, so every ratio reads 0 (L69-L70)
    // and the first branch buys: [206] += 2 at 2 x word 4771 (L76-L86).
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    const std::int32_t men = w->gang_list_strength(g);
    w->debug_set_armory(g, 0, men + 10);
    auto& me = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    me.armory_budget = 25;
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_run_ai_purchases(g);
    const std::int32_t* arm = w->armory(g);
    const long long paid = 200000 - w->gangs()[g].cash;
    std::printf("  paid %lld, pistols %d (was %d), rifles %d, +0x340 %d\n", paid, arm[0],
                men + 10, arm[goc::core::World::kArmoryRifle], w->gangs()[g].armory_budget);
    EXPECT_EQ(arm[0], men + 10);
    // S28 (main's approval): the same +2, on word 206's slot. Block = v2 + 206 (0x4B76B0 L85)
    // is +0x338, the rifle word (code 1: the hire 0x6D8D10 L39-L56, the dispatch arming
    // 0x6DBFE0 L905-L960), not the tommy slot.
    EXPECT_EQ(arm[goc::core::World::kArmoryRifle], 2);
    EXPECT_EQ(paid, 2ll * goc::core::World::armory_price(2));
    EXPECT_EQ(w->gangs()[g].armory_budget, 25);
    // Nobody unarmed and 3 * [204] == armed: neither arm runs (L55 / L57), so the task pays
    // nothing and moves no stock, whatever +0x340 holds.
    w->debug_set_armory(g, 0, men);
    w->debug_set_armory(g, 1, 2 * men);
    w->debug_set_armory(g, 2, 0);
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_run_ai_purchases(g);
    std::printf("  quiet case: paid %lld, pistols %d, shotguns %d, +0x340 %d\n",
                static_cast<long long>(200000 - w->gangs()[g].cash), arm[0], arm[1],
                w->gangs()[g].armory_budget);
    EXPECT_EQ(static_cast<long long>(w->gangs()[g].cash), 200000ll);
    EXPECT_EQ(arm[0], men);
    EXPECT_EQ(arm[1], 2 * men);
    EXPECT_EQ(w->gangs()[g].armory_budget, 25);
}

// S22 step 2: a witnessed crime puts no constable on the man. The recode queued an "immediate
// alert" from every witnessed filing (justice.cpp, citing 0x7224D0) and from every bomb / fire
// event (fire_system.cpp, citing 0x40466F), and drain_crime_alerts sent the nearest idle
// constable within 12 cells to arrest him. Neither anchor is a dispatch: 0x7224D0's one caller
// is Projectile_Tick 0x721DD0 (the molotov's street burst, vt+0x90 = Civ16_setOnFire 0x5DC080;
// Ported as FireSystem::street_molotov), and 0x40466F -> 0x6ABC40 is
// Sound_PlaySample46At. The filing 0x4DB700 calls 0x724D90 / 0x573880 / 0x60AD60 / 0x606340 /
// 0x723A10 / 0x664D50 / 0x664E20 / 0x664E10 / 0x6071E0 / 0x5C4610 / 0x712500 / 0x723BB0 and,
// for each gang (city +0x44), 0x6EFB60 (the gang's news of it); none sends a constable.
// C10 held no gang man in custody in any week of both runs; the recode arrested 3 / 8 / 17 / 19
// AI men a week from week 10, 85 of them in stream 0 through this channel.
GOC_TEST(s22_witnessed_crime_queues_no_constable_alert) {
    if (!s22_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s22_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s22_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    std::size_t hood = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == 29)
            hood = i;
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    all[hood].stealth = 0;   // no witness shed
    goc::core::DefaultRng rng(5u);
    std::size_t witnessed = 0;
    // File a street kill at civilians' feet until one is witnessed.
    for (std::size_t i = 0; i < all.size() && witnessed == 0; ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive ||
            all[i].raw_tag != 16 || !all[i].on_map())
            continue;
        const std::uint32_t serial = w->justice().file_crime(
            0x1A, ents, hood, 0, all[i].fine_col, all[i].fine_row, w->grid(), rng);
        for (const auto& c : w->justice().crimes())
            if (c.serial == serial) witnessed = c.witnesses.size();
    }
    std::printf("  witnesses %zu, alerts queued %zu\n", witnessed,
                w->justice().alerts().size());
    EXPECT(witnessed > 0);
    EXPECT(w->justice().alerts().empty());
}
