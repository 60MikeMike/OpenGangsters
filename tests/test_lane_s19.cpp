// (2026-11-13): the pacing stack on lane/s13 (onward).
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
#include "world_tables.h"

namespace {

namespace fs = std::filesystem;

std::optional<goc::core::World> s19_scene1() {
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

}  // namespace

// S19: the succession gates of 0x6D1410 compare 0x6D8B80 (thunk 0x40715D,
// L309 over the other live gangs, L336 for the gang whose leader fell): the people on the
// gang's own lists, counted from 1 for the command itself. The section-15 tag-28 owners stand
// on none of them (the power share 0x6608E0 already reads it so), and a member
// held at a station stays on his list until the verdict. The recode's gate counted every live
// person carrying the gang code who was not in custody: Scene1's g0 / g1 / g2 / g3 read
// 36 / 28 / 35 / 42 there against the lists' 26 / 20 / 24 / 27, and in the idle soak g3 was
// eliminated at its third leader's death with 28 against the human's 32, fifteen of its men
// then being held. Here g3 loses its leader and its fifteen section-15 owners: its lists hold
// 27 against a minimum of 20 (g1), so an heir takes over; the old count read 26 against 28.
GOC_TEST(s19_succession_counts_the_gangs_lists) {
    auto w = s19_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_skip_opening_plan();
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    const std::size_t g = 3;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::printf("  lists %d / %d / %d / %d\n", w->gang_list_strength(0), w->gang_list_strength(1),
                w->gang_list_strength(2), w->gang_list_strength(3));
    EXPECT_EQ(w->gang_list_strength(0), 26);
    EXPECT_EQ(w->gang_list_strength(1), 20);
    EXPECT_EQ(w->gang_list_strength(2), 24);
    EXPECT_EQ(w->gang_list_strength(3), 27);
    // A man held at a station is still on his gang's list.
    for (goc::core::Entity& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
            e.raw_tag == 29 && e.source_section != 15) {
            e.custody = true;
            break;
        }
    EXPECT_EQ(w->gang_list_strength(g), 27);
    for (goc::core::Entity& e : all) e.custody = false;
    // The leader falls with the gang's section-15 owners.
    const std::uint32_t b1 = w->designated_boss_index1(g);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    all[b1 - 1].alive = false;
    int owners = 0;
    for (goc::core::Entity& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
            e.source_section == 15 && e.raw_tag == 28) {
            e.alive = false;
            ++owners;
        }
    EXPECT_EQ(owners, 15);
    w->debug_set_gang_cash(g, 100000);
    int guard = 0;
    while (w->week() == 0 && ++guard < 100000) w->advance(0.002);
    std::printf("  g3 after its leader's fall: active %d, lists %d\n", w->gangs()[g].active ? 1 : 0,
                w->gang_list_strength(g));
    EXPECT(w->gangs()[g].active);
    bool leader = false;
    for (const goc::core::Entity& e : all)
        if (e.kind == goc::core::EntityKind::Person && e.alive && e.raw_tag == 31 &&
            e.gang == static_cast<int>(g))
            leader = true;
    EXPECT(leader);
}
