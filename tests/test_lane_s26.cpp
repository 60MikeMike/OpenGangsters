// (2026-11-14): lane/s13 continued (onward).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include <string>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> s26_scene1() {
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

int s26_free_hoods_at(const World& w, int c, int r) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang < 0 &&
            e.raw_tag == 29 && e.fine_col == c && e.fine_row == r)
            ++n;
    return n;
}

}  // namespace

// S26: the site supply 0x661160 walks the fine cells x outer, y inner, and
// staffs a cell only where 0x408AEE (0x5C4610) maps it to itself; for a municipal building
// that is case 8, 0x5C4A60 (thunk 0x403DCD): the least x, then y, of the block's inner cells
// of the sub-kind that pass the door test 0x60A510, else the first such cell. Scene1's
// Employment Exchange anchors at (111,107), where section 5's five L6 hoods stand. The
// supply's own rule took the block's first cell of the sub-kind, (111,106): it moved the five
// L6 hoods there as men "off every site" and the Exchange's men stood one cell off the
// anchor task 30 marks (729cb5a4).
GOC_TEST(s26_supply_staffs_the_exchange_at_its_0x5C4A60_anchor) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::printf("  load: %d free hoods at (111,107), %d at (111,106)\n",
                s26_free_hoods_at(*w, 111, 107), s26_free_hoods_at(*w, 111, 106));
    EXPECT_EQ(s26_free_hoods_at(*w, 111, 107), 5);
    // The scene's own free men (section 5) are taken off the city, so the supply staffs
    // every site afresh, the Exchange among them.
    for (Entity& e : const_cast<goc::core::EntityStore&>(w->entities()).all_mutable())
        if (e.kind == EntityKind::Person && e.gang < 0 &&
            (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
            e.alive = false;
    w->debug_run_weekly_population();
    std::printf("  after the supply: %d at (111,107), %d at (111,106)\n",
                s26_free_hoods_at(*w, 111, 107), s26_free_hoods_at(*w, 111, 106));
    EXPECT_EQ(s26_free_hoods_at(*w, 111, 107), 5);   // the Exchange's quota (sub-kind 2)
    EXPECT_EQ(s26_free_hoods_at(*w, 111, 106), 0);
}

// S26: the site supply's hood arm moves only a man on the city's reserve
// city+0x124 whose home is no hood site (0x661160 L547-L584). Section 5's L5 hoods stand on
// city+0x64 (0x45C670 @0x453AAC), which it never walks; the recode moved nine of them to
// the short hood sites at Scene1's first supply (18676 from (168,32) to (92,28), ...).
GOC_TEST(s26_supply_leaves_the_l5_hoods_where_they_stand) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    struct At { std::uint32_t id; std::uint16_t c, r; };
    std::vector<At> l5;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && e.id >= 18675 && e.id <= 18684 && e.gang < 0)
            l5.push_back({e.id, e.fine_col, e.fine_row});
    EXPECT_EQ(l5.size(), 10u);
    // Every other free man is taken off the city, so the hood sites run short.
    for (Entity& e : const_cast<goc::core::EntityStore&>(w->entities()).all_mutable())
        if (e.kind == EntityKind::Person && e.gang < 0 && (e.id < 18675 || e.id > 18684) &&
            (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
            e.alive = false;
    w->debug_run_weekly_population();
    int moved = 0;
    for (const At& a : l5)
        for (const Entity& e : w->entities().all())
            if (e.kind == EntityKind::Person && e.id == a.id &&
                (e.fine_col != a.c || e.fine_row != a.r))
                ++moved;
    std::printf("  %zu L5 hoods, %d moved by the supply\n", l5.size(), moved);
    EXPECT_EQ(moved, 0);
}

// S26: the reserve holds section 5's L6 men at the load (0x434960 @0x453BC8) and every man
// the supply mints is appended to it (0x40829C); a man the sweep accepts leaves it (0x4CF0A0
// L632-L720).
GOC_TEST(s26_reserve_list_l6_then_the_mints) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& all = w->entities().all();
    std::size_t l6 = 0;
    for (const std::uint32_t i1 : w->reserve_list()) {
        EXPECT(i1 > 0 && i1 <= all.size());
        const Entity& e = all[i1 - 1];
        EXPECT(e.gang < 0);
        EXPECT(e.id < 18675 || e.id > 18684);   // no L5 hood
        ++l6;
    }
    std::printf("  %zu men on the reserve at the load\n", l6);
    EXPECT(l6 > 0);
    for (Entity& e : const_cast<goc::core::EntityStore&>(w->entities()).all_mutable())
        if (e.kind == EntityKind::Person && e.gang < 0 &&
            (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
            e.alive = false;
    const std::size_t before = w->entities().all().size();
    w->debug_run_weekly_population();
    std::size_t minted = 0, on_list = 0;
    for (std::size_t i = before; i < w->entities().all().size(); ++i) {
        const Entity& e = w->entities().all()[i];
        if (e.kind != EntityKind::Person || e.gang >= 0 ||
            (e.raw_tag != 26 && e.raw_tag != 27 && e.raw_tag != 29))
            continue;
        ++minted;
        for (const std::uint32_t i1 : w->reserve_list())
            if (i1 == i + 1) ++on_list;
    }
    std::printf("  %zu minted, %zu of them on the reserve\n", minted, on_list);
    EXPECT(minted > 0);
    EXPECT_EQ(on_list, minted);
}

// S26: GOCS v66 carries the reserve; a v65 image derives it (the scene's L6 men and the
// supply's free mints on no +0x27C, store order: the CHOICE in save_state's v66 note).
GOC_TEST(s26_savestate_v66_reserve_ladder) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();   // the supply mints onto the list
    const std::vector<std::uint32_t> want = w->reserve_list();
    EXPECT(!want.empty());
    const std::string tmp = goctest::temp_fixture("goc_s26_v66_reserve");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = s26_scene1();
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT(w2->reserve_list() == want);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 65));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = s26_scene1();
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        std::printf("  v66 %zu entries, v65-derived %zu\n", want.size(), w3->reserve_list().size());
        EXPECT(w3->reserve_list() == want);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// S26: before it counts a site, the supply runs 0x660E60 on the site's
// building: each faction-15 tag-26 / 27 / 29 man in the occupant chain who is on the reserve
// city+0x124 draws rand & 3 and is destroyed on 0 (vt+0x08). Scene1's 73 L6 men stand on
// their sites at the load, so the first supply destroys about a quarter of them and mints
// their places; L5's hoods (city+0x64) are never on the reserve and never destroyed. The
// recode destroyed nobody. A destroyed man is no person at all (a tombstone: not a corpse).
GOC_TEST(s26_j9_decay_destroys_reserve_men_at_the_sites) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<std::uint32_t> l6_ids, l5_ids;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && e.source_section == World::kFreeMenSource)
            ((e.id >= 18675 && e.id <= 18684) ? l5_ids : l6_ids).push_back(e.id);
    w->debug_run_weekly_population();
    int l6_gone = 0, l5_gone = 0, corpses = 0;
    const auto live_person = [&](std::uint32_t id) {
        for (const Entity& e : w->entities().all())
            if (e.id == id && e.kind == EntityKind::Person && e.alive) return true;
        return false;
    };
    for (const std::uint32_t id : l6_ids) l6_gone += live_person(id) ? 0 : 1;
    for (const std::uint32_t id : l5_ids) l5_gone += live_person(id) ? 0 : 1;
    for (const Entity& e : w->entities().all())
        if (e.kind == EntityKind::Person && !e.alive && e.source_section == World::kFreeMenSource)
            ++corpses;
    std::printf("  L6 %zu: %d destroyed; L5 %zu: %d; free-man corpses %d\n", l6_ids.size(), l6_gone,
                l5_ids.size(), l5_gone, corpses);
    EXPECT(l6_gone >= 5 && l6_gone <= 35);   // rand & 3 == 0 over 73 men
    EXPECT_EQ(l5_gone, 0);
    EXPECT_EQ(corpses, 0);
}

// S26: the tombstones ride GOCS v66 and come back as no person.
GOC_TEST(s26_savestate_v66_j9_tombstones) {
    auto w = s26_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_population();
    const std::vector<std::uint32_t> dead = w->destroyed_persons();
    EXPECT(!dead.empty());
    const std::string tmp = goctest::temp_fixture("goc_s26_v66_j9");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = s26_scene1();
    EXPECT(w2.has_value());
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(w2->destroyed_persons() == dead);
    for (const std::uint32_t i1 : dead) {
        const Entity& e = w2->entities().all()[i1 - 1];
        EXPECT(e.kind != EntityKind::Person);
        EXPECT(!e.alive);
    }
    EXPECT(w2->reserve_list() == w->reserve_list());
    std::error_code ec;
    fs::remove(tmp, ec);
}
