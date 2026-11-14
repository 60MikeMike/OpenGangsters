// Combat table + resolver tests.
// Table dumps are pinned to the decoded stock files; the fire/CC formulas are
// validated Monte-Carlo against the oracle's closed-form kill probabilities
// (probe_combat.py, 2026-07-08): shotgun r1 vs hood 70.9%, rifle r1 30.8%,
// knife melee swing 32.1%, within MC noise.
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/combat/combat.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::string data_dir() { return (fs::path(GOC_GAME_ROOT) / "Data").string(); }

}  // namespace

GOC_TEST(combat_tables_parse_stock_shapes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::HitDamageTables::load_from_dir(data_dir());
    EXPECT(t.has_value());
    if (!t) return;
    EXPECT_EQ(t->hit_rows(), 9u);
    EXPECT_EQ(t->damage_rows(), 8u);
    // Hit table spot values (spec §1.2).
    EXPECT_EQ(t->hit(0, 0), 50);    // pistol point-blank
    EXPECT_EQ(t->hit(3, 1), 100);   // shotgun sweet spot
    EXPECT_EQ(t->hit(7, 0), 105);   // kick (dead data, still parsed)
    EXPECT_EQ(t->hit(8, 6), 15);    // twin pistols row, clipped tail
    EXPECT_EQ(t->hit(8, 7), 0);     // zero-filled clipped int
    EXPECT_EQ(t->hit(2, 9), 0);     // out-of-range column
    EXPECT_EQ(t->hit(-1, 0), 0);    // no row
    // Damage octets (spec §1.3): shotgun r0 = 2 3 3 3 4 4 4 4.
    EXPECT_EQ(t->damage(3, 0, 0), 2);
    EXPECT_EQ(t->damage(3, 0, 7), 4);
    EXPECT_EQ(t->damage(0, 5, 3), 0);  // pistol r5+ all-zero
}

GOC_TEST(combat_crime_table_61_rows) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::CrimeTable::load_from_dir(data_dir());
    EXPECT(t.has_value());
    if (!t) return;
    EXPECT_EQ(t->size(), 61u);
    if (t->size() != 61) return;
    // Row 26 = murder (spec §1.4 row order).
    EXPECT_EQ((*t)[26].crime, std::string("kill"));
    EXPECT_EQ((*t)[26].newspaper, std::string("murder"));
    EXPECT((*t)[26].suspicion > 0);
    // Row 34 = remove body: order time 333, AI priority 10 (spec §7).
    EXPECT_EQ((*t)[34].crime, std::string("remove body"));
    EXPECT_EQ((*t)[34].order_time, 333);
    EXPECT_EQ((*t)[34].ai_priority, 10);
    // Rows 44..60 are the illegal-business rackets; 57 = speakeasy.
    EXPECT_EQ((*t)[57].crime, std::string("speak easy"));
    EXPECT_EQ((*t)[57].investigation, 10);
    // Row 0 goto: no crime record weight.
    EXPECT_EQ((*t)[0].suspicion, 0);
}

GOC_TEST(combat_weapon_row_maps) {
    using goc::core::cc_weapon_row;
    using goc::core::fire_weapon_row;
    EXPECT_EQ(fire_weapon_row(1), 2);    // rifle
    EXPECT_EQ(fire_weapon_row(2), 3);    // shotgun
    EXPECT_EQ(fire_weapon_row(3), 1);    // tommy
    EXPECT_EQ(fire_weapon_row(9), 0);    // pistol
    EXPECT_EQ(fire_weapon_row(10), 0);   // twin pistols share the pistol row
    EXPECT_EQ(fire_weapon_row(11), 6);   // knife
    EXPECT_EQ(fire_weapon_row(0), -1);   // fists can't fire
    EXPECT_EQ(fire_weapon_row(7), -1);   // deliberate no-op brawler id
    EXPECT_EQ(cc_weapon_row(0), 4);      // fists -> Fist row in melee
    EXPECT_EQ(cc_weapon_row(4), 5);
    EXPECT_EQ(cc_weapon_row(11), 6);
}

GOC_TEST(combat_range_cells_euclidean) {
    using goc::core::range_cells;
    EXPECT_EQ(range_cells(0, 0, 0, 0, 0, 0, 0, 0), 0);
    EXPECT_EQ(range_cells(0, 0, 0, 0, 3, 0, 0, 0), 3);       // straight line
    EXPECT_EQ(range_cells(0, 0, 0, 0, 3, 4, 0, 0), 5);       // 3-4-5 triangle
    EXPECT_EQ(range_cells(0, 0, 0, 0, 0, 1, 0, -48), 0);     // half cell = 48 fine
    EXPECT_EQ(range_cells(10, 10, 20, 0, 10, 10, -20, 0), 0);  // sub-cell only
}

// Monte-Carlo vs the oracle's closed-form numbers (attacker skill 128 -> class
// 17, hood defender Stealth 128 -> class 17). Tolerance 2.5pp on 20k shots.
GOC_TEST(combat_fire_monte_carlo_matches_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::HitDamageTables::load_from_dir(data_dir());
    EXPECT(t.has_value());
    if (!t) return;

    struct Case { int weapon; int range; double expect_pct; };
    const Case cases[] = {
        {2, 1, 70.9},   // shotgun r1 vs hood
        {1, 1, 30.8},   // rifle r1 vs hood
        {9, 0, 24.1},   // pistol r0 vs hood
        {3, 3, 3.3},    // tommy r3 vs hood
    };
    goc::core::Msvc1998Rng rng(20260708u);
    const int shots = 20000;
    for (const Case& c : cases) {
        int kills = 0;
        for (int i = 0; i < shots; ++i) {
            if (goc::core::fire_shot(*t, 17, 17, c.weapon, c.range, rng) ==
                goc::core::ShotResult::Killed)
                ++kills;
        }
        const double pct = 100.0 * kills / shots;
        const double diff = pct > c.expect_pct ? pct - c.expect_pct : c.expect_pct - pct;
        if (diff >= 2.5)
            std::printf("  weapon %d r%d: got %.1f%% want %.1f%%\n",
                        c.weapon, c.range, pct, c.expect_pct);
        EXPECT(diff < 2.5);
    }
}

GOC_TEST(combat_cc_swing_rates_match_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::HitDamageTables::load_from_dir(data_dir());
    EXPECT(t.has_value());
    if (!t) return;
    // Knife vs hood Stealth 128. The oracle's 32.1% is swing-KILL (hit chance
    // ~50.7% x knife r0 lethal fraction 5/8); raw swing-hit ~50.7%.
    goc::core::Msvc1998Rng rng(42u);
    int hits = 0, kills = 0;
    const int swings = 20000;
    for (int i = 0; i < swings; ++i) {
        if (goc::core::cc_swing(*t, 17, 17, 11, 0, rng)) {
            ++hits;
            const int dmg = t->damage(goc::core::cc_weapon_row(11), 0,
                                      static_cast<int>(rng.next_u32() & 7u));
            if (dmg >= 3) ++kills;
        }
    }
    const double hit_pct = 100.0 * hits / swings;
    const double kill_pct = 100.0 * kills / swings;
    if (!(hit_pct > 47.5 && hit_pct < 54.0) || !(kill_pct > 29.0 && kill_pct < 34.5))
        std::printf("  knife: hit %.1f%% kill %.1f%%\n", hit_pct, kill_pct);
    EXPECT(hit_pct > 47.5 && hit_pct < 54.0);
    EXPECT(kill_pct > 29.0 && kill_pct < 34.5);   // oracle 32.1%
    // Guaranteed miss: chance <= 1 (weapon id 7 = no row).
    EXPECT(!goc::core::cc_swing(*t, 17, 17, 7, 0, rng));
}

// Civilian defender consumes an RNG draw BEFORE the wobble (call order parity).
GOC_TEST(combat_civilian_class_rng_order) {
    goc::core::Msvc1998Rng a(7u), b(7u);
    const int cls = goc::core::civilian_class(a);
    EXPECT(cls >= 1 && cls <= 4);
    // The same draw from a twin stream matches (documents the order contract).
    EXPECT_EQ(static_cast<int>(b.next_u32() & 3u) + 1, cls);
}

// The defender class sets. FireRoll 0x516860 (@0x5168B3): 17/19 the
// ranged-dodge byte +0x72, 28/29/31 Stealth +0xB0, both (byte >> 3) + 1;
// close combat 0x465150 (@0x4651EF): 17/19 (+0x70 >> 5) + 1, 28/29/31
// (Stealth >> 3) + 1; EVERY other class - sergeants 18, FBI seniors 20,
// accountants 26, lawyers 27, the gang host 30, civilians - rolls
// rng & 3 + 1 (one draw). The old port gave 26/27/30 the Stealth dodge in
// both rolls and the CC police arm to 18/20.
GOC_TEST(combat_defender_class_sets_ord11) {
    struct CountingRng final : goc::core::IRng {
        int calls = 0;
        std::uint32_t next_u32() override {
            ++calls;
            return 6;   // & 3 -> 2 -> class 3
        }
        void seed(std::uint32_t) override {}
    };
    using OS = goc::core::OrderSystem;
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.stealth = 200;                    // (200 >> 3) + 1 = 26
    e.police_stats = {160, 0, 96, 0};   // CC (160 >> 5) + 1 = 6, fire 13
    for (int tag : {16, 17, 18, 19, 20, 21, 22, 24, 26, 27, 28, 29, 30, 31}) {
        e.raw_tag = static_cast<std::uint8_t>(tag);
        CountingRng rng;
        const int fire = OS::fire_defender_class(e, rng);
        const int cc = OS::cc_defender_class(e, rng);
        if (tag == 17 || tag == 19) {
            EXPECT_EQ(fire, 13);
            EXPECT_EQ(cc, 6);
            EXPECT_EQ(rng.calls, 0);
        } else if (tag == 28 || tag == 29 || tag == 31) {
            EXPECT_EQ(fire, 26);
            EXPECT_EQ(cc, 26);
            EXPECT_EQ(rng.calls, 0);
        } else {
            EXPECT_EQ(fire, 3);
            EXPECT_EQ(cc, 3);
            EXPECT_EQ(rng.calls, 2);
        }
    }
}
