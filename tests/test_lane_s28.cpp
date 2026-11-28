// (2026-11-14): lane/s13 continued (onward).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::World;

bool s28_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s28_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t s28_first_ai_gang(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

}  // namespace

// S28 step 2: the gang's six stock words +0x32C..+0x340 (203..208) are read in order by the
// scenario gang loader 0x4474A0 (@0x4475E2..@0x447669) and hold one gun code each: the hire
// 0x6D8D10 L39-L56 (code 10 -> +0x32C, 9 -> +0x330, 2 -> +0x334, 1 -> +0x338, 3 -> +0x33C),
// the dispatch arming 0x6DBFE0 L905-L960 (+812 -> 10, +828 -> 3, +824 -> 1, +820 -> 2, +816 ->
// 9) and cmd27 0x683270 agree. The recode's gun slots are gun_armory_slot's (pistol 0, shotgun
// 1, tommy 2, rifle 6, twin pistols 7); the load wrote word 203 + k into slot k, so Scene1's
// twin pistols read as pistols, its rifles as a sedan and its tommies as bombs.
GOC_TEST(s28_scene1_stock_words_load_onto_their_gun_slots) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::int32_t* a = w->armory(0);   // g0's words: 2, 10, 3, 3, 6, 3
    std::printf("  g0 pistol %d shotgun %d tommy %d slot3 %d slot4 %d bombs %d rifle %d twins %d\n",
                a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    EXPECT_EQ(a[World::kArmoryTwinPistols], 2);   // +0x32C, code 10
    EXPECT_EQ(a[World::kArmoryPistol], 10);       // +0x330, code 9
    EXPECT_EQ(a[World::kArmoryShotgun], 3);       // +0x334, code 2
    EXPECT_EQ(a[World::kArmoryRifle], 3);         // +0x338, code 1
    EXPECT_EQ(a[World::kArmoryTommy], 6);         // +0x33C, code 3
    EXPECT_EQ(a[World::kArmoryBomb], 3);          // +0x340, the bombs
    EXPECT_EQ(a[World::kArmorySedan], 0);
    EXPECT_EQ(a[World::kArmoryArmour], 0);
}

// S28 step 2: task 45's unarmed count is 0x6D8B80 less v2[203..207] (0x4B76B0 L53-L54), all five
// gun words. The recode summed slots 0, 1, 2, 4, 5, so a gang whose men hold rifles and twin
// pistols (slots 6 / 7: hired men's guns, 0x6D8D10) read them unarmed and paid the pistol word
// for each, every week.
GOC_TEST(s28_unarmed_count_reads_all_five_gun_words) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s28_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    for (int s = 0; s < World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    const std::int32_t men = w->gang_list_strength(g);
    w->debug_set_armory(g, World::kArmoryRifle, men / 2);
    w->debug_set_armory(g, World::kArmoryTwinPistols, men - men / 2);
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_run_ai_purchases(g);
    const long long paid = 200000 - static_cast<long long>(w->gangs()[g].cash);
    std::printf("  men %d, rifles %d, twins %d: paid %lld\n", men, men / 2, men - men / 2, paid);
    EXPECT(men > 0);
    // Nobody unarmed (L55) and 3 x [204] = 0 is not above the armed sum (L57): no buy.
    EXPECT_EQ(paid, 0ll);
    EXPECT_EQ(w->armory(g)[World::kArmoryRifle], men / 2);
}

// S28 step 2: the rebalance arm. Its ratios are v29 = [203] (twin pistols), v30 = [207] (tommy),
// v31 = [206] (rifle), each 100 x word / (armed - [204]) (L59-L75), and every branch writes
// [206] += 2 (Block = v2 + 206, L83 / L96 / L119): the rifle word, slot 6. With pistols only, the
// ratios read 0 and the first branch buys at 2 x word 4771 (750).
GOC_TEST(s28_rebalance_writes_word_206_the_rifles) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s28_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    for (int s = 0; s < World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    const std::int32_t men = w->gang_list_strength(g);
    w->debug_set_armory(g, World::kArmoryPistol, men + 10);
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_run_ai_purchases(g);
    const std::int32_t* a = w->armory(g);
    const long long paid = 200000 - static_cast<long long>(w->gangs()[g].cash);
    std::printf("  paid %lld, rifles %d, tommies %d\n", paid, a[World::kArmoryRifle],
                a[World::kArmoryTommy]);
    EXPECT_EQ(a[World::kArmoryRifle], 2);
    EXPECT_EQ(a[World::kArmoryTommy], 0);
    EXPECT_EQ(paid, 1500ll);
    // Rifles at 25% or more of the non-pistol arms: the tommy branch (v30 < 40, L89) pays
    // 2 x word 4770 (2,000) and still writes [206].
    for (int s = 0; s < World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    w->debug_set_armory(g, World::kArmoryPistol, men + 10);
    w->debug_set_armory(g, World::kArmoryRifle, 4);
    w->debug_set_gang_cash(g, 200000);
    w->debug_set_gang_budget(g, 200000);
    w->debug_run_ai_purchases(g);
    const long long paid2 = 200000 - static_cast<long long>(w->gangs()[g].cash);
    std::printf("  tommy branch: paid %lld, rifles %d\n", paid2, a[World::kArmoryRifle]);
    EXPECT_EQ(paid2, 4000ll);
    EXPECT_EQ(a[World::kArmoryRifle], 6);
}

// S28 step 2, the bomb stock: 0x6D4690 sets v101 on 0x4917D0's -6 (L826-L827) and then raises the
// gang's +0x340 word by 5 (L669-L670, @0x6D542E; k = a1, the gang, L154). That word is the bomb
// stock (kArmoryBomb). The recode added the 5 to GangDef::armory_budget, which nothing reads.
GOC_TEST(s28_minus_six_bump_lands_on_the_bomb_word) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s28_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    std::size_t u = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && u == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang == static_cast<int>(g) && (all[i].raw_tag == 29 || all[i].raw_tag == 28) &&
            !all[i].custody && !all[i].arrested)
            u = i;
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    for (int s = 0; s < World::kArmorySlots; ++s) w->debug_set_armory(g, s, 0);
    const int budget0 = w->gangs()[g].armory_budget;
    goc::core::CapturedOrder bomb;
    bomb.unit_index1 = static_cast<std::uint32_t>(u) + 1;
    bomb.order.kind = goc::core::OrderKind::BombBusiness;
    bomb.order.dest_col = static_cast<std::uint16_t>(all[u].fine_col + 3);
    bomb.order.dest_row = all[u].fine_row;
    bomb.order.crew = 1;
    (void)w->debug_ai_schedule_week(g, {bomb});
    std::printf("  bombs %d, armour slot %d, armory_budget %+d\n", w->armory(g)[World::kArmoryBomb],
                w->armory(g)[World::kArmoryArmour], w->gangs()[g].armory_budget - budget0);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], 5);
    EXPECT_EQ(w->armory(g)[World::kArmoryArmour], 0);
    EXPECT_EQ(w->gangs()[g].armory_budget, budget0);
}

// S28 step 2: the bomb exec reads the gang's +0x340 word (0x4D2950 @0x4D2CE1), the slot the
// loader and the -6 bump fill. It read slot 4, which no retail word fills, so a gang holding
// only +0x340 bombs was refused (-6) and one holding slot-4 stock (the old load's tommies) threw.
GOC_TEST(s28_bomb_exec_reads_the_bomb_word) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::size_t g = s28_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t u = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && u == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].on_map() &&
            all[i].gang == static_cast<int>(g) && (all[i].raw_tag == 29 || all[i].raw_tag == 28) &&
            !all[i].custody && !all[i].arrested)
            u = i;
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const goc::core::Cell* target = nullptr;
    for (const auto& c : w->grid()->cells())
        if (c.is_business() && c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            target = &c;
            break;
        }
    EXPECT(target != nullptr);
    if (!target) return;
    const auto refused_with = [&](int slot4, int bombs) {
        w->debug_set_armory(g, World::kArmoryArmour, slot4);
        w->debug_set_armory(g, World::kArmoryBomb, bombs);
        goc::core::Order o;
        o.kind = goc::core::OrderKind::BombBusiness;
        o.dest_col = target->fine_col;
        o.dest_row = target->fine_row;
        w->orders().clear_feedback();
        w->orders().clear(u);
        w->orders().assign(u, o);
        bool refused = false;
        for (int t = 0; t < 100 && !refused && w->orders().queue(u)->has_current(); ++t) {
            w->debug_run_ticks(1);
            for (const auto& fb : w->orders().feedback())
                if (fb.kind == goc::core::OrderKind::BombBusiness &&
                    fb.reason == goc::core::kRefusalNotEnoughBombs)
                    refused = true;
        }
        w->orders().clear(u);
        return refused;
    };
    const bool slot4_only = refused_with(2, 0);
    const bool bombs_only = refused_with(0, 1);
    std::printf("  slot 4 only: refused %d; +0x340 only: refused %d\n", slot4_only ? 1 : 0,
                bombs_only ? 1 : 0);
    EXPECT(slot4_only);
    EXPECT(!bombs_only);
}

// S28 step 2, the arms the lieutenants hand back: WeeklyAIThink 0x6D6070 runs 0x6D6DA0 (thunk
// 0x405ECA @0x6D61B6) right before the weekly hire 0x6D7080 (@0x6D61BD). 0x6D6DA0 releases every
// lieutenant through vt+0x158 = 0x48D8F0, whose first call (0x409313 -> 0x48D830) adds his arms
// +0x184..+0x198 to the gang's words +0x32C..+0x340 and zeroes his. Scene1's AI lieutenants load
// with arms (section 15 +0x184..; 0x44AFB0 L283-L295), so from counter 1 the gang's stock holds
// them and task 45's unarmed count drops by as many. The recode never handed them back.
GOC_TEST(s28_weekly_turn_hands_the_lieutenants_arms_to_the_stock) {
    if (!s28_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s28_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    long held[4] = {}, stock0[4] = {};
    for (std::size_t g = 0; g < 4 && g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human || !w->gangs()[g].active) continue;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == static_cast<int>(g))
                for (const std::int32_t a : e.lt_armory) held[g] += a;
        const std::int32_t* s = w->armory(g);
        stock0[g] = s[World::kArmoryTwinPistols] + s[World::kArmoryPistol] +
                    s[World::kArmoryShotgun] + s[World::kArmoryRifle] + s[World::kArmoryTommy] +
                    s[World::kArmoryBomb];
    }
    w->debug_run_gang_ai();
    long total_held = 0;
    for (std::size_t g = 1; g < 4 && g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human || !w->gangs()[g].active) continue;
        long left = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == static_cast<int>(g))
                for (const std::int32_t a : e.lt_armory) left += a;
        const std::int32_t* s = w->armory(g);
        const long stock1 = s[World::kArmoryTwinPistols] + s[World::kArmoryPistol] +
                            s[World::kArmoryShotgun] + s[World::kArmoryRifle] +
                            s[World::kArmoryTommy] + s[World::kArmoryBomb];
        std::printf("  g%zu: lieutenants held %ld, left %ld; stock %ld -> %ld\n", g, held[g], left,
                    stock0[g], stock1);
        total_held += held[g];
        EXPECT_EQ(left, 0l);
        EXPECT(stock1 >= stock0[g] + held[g]);   // task 45's rebalance may add, nothing takes
    }
    EXPECT(total_held > 0);
}
