// (2026-11-21): the pool 0x6D1410 counts and walks on its survive path.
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
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool s45_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s45_scene1() {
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

std::vector<Entity>& s45_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

}  // namespace

// S45: retail's survive path counts every man of the gang. 0x6D1410 L354 runs
// 0x6D6DA0, which releases each lieutenant (+0xFC / +0x11C) with his men and his heads to the
// pool +0x13C, and only then reads v194 = +0x148 (L384). C26b's c18 g2 (boss killed by a Kill
// strike, every man in a team, so +0x148 read 0 on entry): v194 44, 28 men over loyalty 192
// took their vt+0x108, the first successor's +0x148 21 (the 6 +0x1BC heads walk after L384),
// Block 100 * 21 / 44 = 47, cash 118,541 -> 55,714. Staged here on Scene1's g3: 7 lieutenants
// with 37 men under them and no free hood, 6 heads under no lieutenant, 28 of the 44 at
// loyalty 200, the rest 100, the books neutral, one heir, cash 118,541. A lieutenant holds 10
// bombs, which 0x48D830 hands to the stock before the share. Red before: v194 read the 37
// rank-29 men, the lieutenants were left out of the walk (0x6E01B0 released them), and the
// share was 100 * 17 / 37 = 45.
GOC_TEST(s45_survive_pool_counts_the_lieutenants_and_their_men) {
    if (!s45_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s45_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    const int gi = static_cast<int>(g);
    EXPECT(!w->gangs()[g].human && w->gangs()[g].active);
    auto& all = s45_people(*w);
    const std::uint32_t b1 = w->designated_boss_index1(g);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    const auto& gd = w->gangs()[g];
    const auto specialist = [&](std::size_t i) {
        return i + 1 == gd.accountant_index1 || i + 1 == gd.attorney_index1;
    };
    // The gang's men on its lists (rank 28 / 29, no section-15 owner, no specialist).
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi || i + 1 == b1) continue;
        if ((e.raw_tag != 28 && e.raw_tag != 29) || e.source_section == 15 || specialist(i))
            continue;
        men.push_back(i);
    }
    // Free men of rank 29 join until there are 50 (the hire's rank and class).
    for (std::size_t i = 0; i < all.size() && men.size() < 50; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.custody || e.arrested ||
            e.aboard || e.raw_tag != 29)
            continue;
        e.gang = gi;
        men.push_back(i);
    }
    std::printf("  g3 men on its lists: %zu\n", men.size());
    EXPECT(men.size() >= 50u);
    if (men.size() < 50u) return;
    while (men.size() > 50u) {
        w->dismiss(men.back());
        men.pop_back();
    }
    all[b1 - 1].alive = false;
    w->debug_set_gang_cash(g, 118541);
    for (const std::size_t i : men) {
        Entity& e = all[i];
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        e.lt_armory = {};
        e.crew_leader_index1 = 0;
    }
    // men[0..6] the lieutenants, men[7..43] their men, men[44..49] the +0x1BC heads.
    for (std::size_t k = 0; k < 50; ++k) {
        Entity& e = all[men[k]];
        if (k < 7) {
            e.raw_tag = 28;
            e.type_index = 31;
        } else if (k < 44) {
            e.raw_tag = 29;
            e.type_index = 29;
            e.crew_leader_index1 = static_cast<std::uint32_t>(men[(k - 7) % 7]) + 1;
        } else {
            e.raw_tag = 28;
            e.type_index = 28;
        }
    }
    // 28 of the 44 over 192: three lieutenants and 25 of their men.
    for (std::size_t k = 0; k < 3; ++k) all[men[k]].loyalty = 200;
    for (std::size_t k = 7; k < 32; ++k) all[men[k]].loyalty = 200;
    const std::size_t heir = men[40];
    all[heir].intelligence = 250;
    all[men[5]].lt_armory[5] = 10;
    const std::int32_t bombs0 = w->armory(g)[World::kArmoryBomb];

    w->debug_run_succession();

    const std::int64_t cash = w->gangs()[g].cash;
    int kept = 0, rank28 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi || i == heir) continue;
        if (e.source_section == 15) continue;
        if (e.raw_tag == 29) ++kept;
        if (e.raw_tag == 28) ++rank28;
    }
    std::printf("  cash after %lld, successor's men %d, bombs %d -> %d\n",
                static_cast<long long>(cash), kept, bombs0, w->armory(g)[World::kArmoryBomb]);
    EXPECT(w->gangs()[g].active);
    EXPECT_EQ(w->designated_boss_index1(g), static_cast<std::uint32_t>(heir) + 1);
    EXPECT_EQ(cash, 118541LL * 47 / 100);   // 55,714
    EXPECT_EQ(kept, 21);
    EXPECT_EQ(rank28, 0);
    for (std::size_t k = 0; k < 3; ++k) EXPECT_EQ(all[men[k]].gang, -1);
    for (std::size_t k = 3; k < 7; ++k) EXPECT_EQ(all[men[k]].gang, gi);
    EXPECT_EQ(w->armory(g)[World::kArmoryBomb], (bombs0 + 10) * 47 / 100);
}
