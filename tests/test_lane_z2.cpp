// (wave 40, 2026-11-21): the AI's recruiting - the specialist hire off +0x27C only
// (ON-SITE-HIRE) and g2's week-1 list against capture C29 (G2-WK1-EXTRA-TEAM).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool z2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> z2_scene1() {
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

int z2_env_int(const char* name, int def) {
#ifdef _MSC_VER
    char buf[16];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
    return def;
#else
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
#endif
}

// Q1's idle set-up (test_lane_q1.cpp q1_idle): the app's tables, week 24000, scenario byte
// 0, speed 4, the people bank.
std::optional<World> z2_idle_scene1(int burn) {
    auto w = z2_scene1();
    if (!w || !w->grid()) return std::nullopt;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);
    wire_app_chargen_table(*w);
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    if (burn != 0) w->debug_burn_rng(burn);
    return w;
}

}  // namespace

// Probe (GOC_Z2_PROBE=1; GOC_Z2_BURN, default 0; GOC_Z2_WEEKS, default 3): C29's Scene1
// readings like for like (.2). Each rival's +0x27C as it grows inside the week
// (the week tick, against C29's t / 30), then at each rollover its members and list. With
// GOC_SIM_LOG_FILE set the Recruit exec logs each listing ("recruit: gN listed").
GOC_TEST(z2_probe_recruit_lists_by_counter) {
    if (z2_env_int("GOC_Z2_PROBE", 0) == 0) { std::printf("  (skipped: GOC_Z2_PROBE unset)\n"); return; }
    if (!z2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = z2_idle_scene1(z2_env_int("GOC_Z2_BURN", 0));
    EXPECT(w.has_value());
    if (!w) return;
    const int weeks = z2_env_int("GOC_Z2_WEEKS", 3);
    int guard = 0;
    for (int wk = 0; wk <= weeks; ++wk) {
        std::array<std::size_t, 4> seen{};
        while (w->week() < static_cast<std::uint32_t>(wk) && ++guard < 400000) {
            w->advance(0.25);
            for (std::size_t g = 1; g <= 3; ++g) {
                const std::size_t n = w->recruit_list(g).size();
                if (n > seen[g] && w->week() + 1 == static_cast<std::uint32_t>(wk))
                    std::printf("  [wk %u t %llu/%u] g%zu list %zu\n", w->week(),
                                static_cast<unsigned long long>(w->week_progress_ticks()),
                                w->ticks_per_week(), g, n);
                seen[g] = n;
            }
        }
        const auto& all = w->entities().all();
        std::printf("  wk %u:", w->week());
        for (int g = 1; g <= 3; ++g) {
            int members = 0;
            for (const Entity& e : all)
                if (e.kind == EntityKind::Person && e.alive && e.gang == g) ++members;
            std::printf(" g%d mem %d strength %d list %zu;", g, members,
                        w->gang_list_strength(static_cast<std::size_t>(g)),
                        w->recruit_list(static_cast<std::size_t>(g)).size());
        }
        std::printf("\n");
    }
}

namespace {

bool z2_on_reserve(const World& w, std::uint32_t i1) {
    const auto& r = w.reserve_list();
    return std::find(r.begin(), r.end(), i1) != r.end();
}

// The first free, live reserve man of `tag` on the map (index + 1), or 0.
std::uint32_t z2_free_reserve_man(const World& w, std::uint8_t tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang < 0 && e.raw_tag == tag &&
            e.on_map() && z2_on_reserve(w, static_cast<std::uint32_t>(i + 1)))
            return static_cast<std::uint32_t>(i + 1);
    }
    return 0;
}

}  // namespace

// ON-SITE-HIRE (.1): retail's Recruit Lawyer 0x676D60 walks only the gang's
// +0x27C list for a tag 27 (L83-L107, the list walk @0x676DE8-@0x676ECA); with none listed it
// goes to the latch +0x49 and the kind-15 batch over the marked blocks (@0x677120). The
// recode's reduction also hired a free lawyer standing on a site the gang knows (P3, 5c8690e7).
GOC_TEST(z2_ai_lawyer_hire_takes_no_free_man_off_a_known_site) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();   // the supply staffs the sites from the reserve
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.gang == static_cast<int>(g) && e.raw_tag == 27)
            e.alive = false;
    w->debug_set_gang_cash(g, 10000000);   // affordable
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    std::vector<std::size_t> free_lawyers;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.raw_tag != 27 ||
            !e.on_map() || !z2_on_reserve(*w, static_cast<std::uint32_t>(i + 1)))
            continue;
        goc::core::reveal_cell_to_gang(*grid, e.fine_col, e.fine_row, static_cast<int>(g));
        free_lawyers.push_back(i);
    }
    EXPECT(!free_lawyers.empty());
    EXPECT(w->recruit_list(g).empty());
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  %zu free lawyers on known sites; slot after the task #%u\n", free_lawyers.size(),
                w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
    for (const std::size_t i : free_lawyers) EXPECT_EQ(all[i].gang, -1);
}

// ON-SITE-HIRE: nor does 0x676D60 seat a tag 27 of the gang's own who is not in the slot (the
// recode's member loop): the slot +0x48C is filled only off +0x27C (L200-L225).
GOC_TEST(z2_ai_lawyer_slot_is_not_refilled_from_the_gang) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    const auto& all = w->entities().all();
    const std::uint32_t l1 = gd.attorney_index1;
    EXPECT(l1 != 0 && l1 <= all.size());
    if (l1 == 0 || l1 > all.size()) return;
    EXPECT_EQ(all[l1 - 1].gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(all[l1 - 1].raw_tag), 27);
    gd.attorney_index1 = 0;   // the slot empties; the man stays a member
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    std::printf("  set-up lawyer #%u, slot after the task #%u\n", l1, w->gangs()[g].attorney_index1);
    EXPECT_EQ(w->gangs()[g].attorney_index1, 0u);
}

// ON-SITE-HIRE: the man off +0x27C goes through the register 0x6D8D10 (0x676D60 L220 /
// 0x6768D0 @0x676BAC.., thunk 0x4059C0), which sets him down at the HQ +0x2D0 (L28), and
// Recruit Accountant 0x6768D0 takes the first tag 26 on the list with no money test (the walk
// @0x67695C-@0x6769EC compares the tag only; the hit arm @0x676BAC goes straight to the
// release / register), where Recruit Lawyer gates on its two clauses (0x676D60 L107).
GOC_TEST(z2_ai_specialist_hire_takes_the_listed_man_through_the_register) {
    auto w = z2_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();
    constexpr std::size_t g = 1;
    auto& gd = const_cast<goc::core::GangDef&>(w->gangs()[g]);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    EXPECT(gd.hq_col >= 0 && gd.hq_row >= 0);
    // The lawyer: affordable, one listed.
    if (gd.attorney_index1 != 0 && gd.attorney_index1 <= all.size())
        all[gd.attorney_index1 - 1].alive = false;
    gd.attorney_index1 = 0;
    const std::uint32_t law = z2_free_reserve_man(*w, 27);
    EXPECT(law != 0);
    if (law == 0) return;
    w->debug_list_recruit(g, law);
    w->debug_set_gang_cash(g, 10000000);
    w->debug_ai_recruit_specialist(g, 27);
    const Entity& L = all[law - 1];
    std::printf("  lawyer #%u: slot #%u, gang %d at (%u,%u), HQ (%d,%d)\n", law,
                w->gangs()[g].attorney_index1, L.gang, L.fine_col, L.fine_row, gd.hq_col,
                gd.hq_row);
    EXPECT_EQ(w->gangs()[g].attorney_index1, law);
    EXPECT_EQ(L.gang, static_cast<int>(g));
    EXPECT_EQ(static_cast<int>(L.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(L.fine_row), gd.hq_row);
    EXPECT(std::find(w->recruit_list(g).begin(), w->recruit_list(g).end(), law) ==
           w->recruit_list(g).end());
    // The accountant: no money at all (neither clause of 0x676D60 L107 would hold), one listed.
    if (gd.accountant_index1 != 0 && gd.accountant_index1 <= all.size())
        all[gd.accountant_index1 - 1].alive = false;
    gd.accountant_index1 = 0;
    const std::uint32_t acc = z2_free_reserve_man(*w, 26);
    EXPECT(acc != 0);
    if (acc == 0) return;
    w->debug_list_recruit(g, acc);
    w->debug_set_gang_cash(g, 0);
    w->debug_ai_recruit_specialist(g, 26);
    std::printf("  accountant #%u at cash 0: slot #%u, gang %d\n", acc,
                w->gangs()[g].accountant_index1, all[acc - 1].gang);
    EXPECT_EQ(w->gangs()[g].accountant_index1, acc);
    EXPECT_EQ(all[acc - 1].gang, static_cast<int>(g));
}
