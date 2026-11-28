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

std::optional<World> s27_scene1() {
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

struct S27At {
    std::uint32_t id;
    std::uint16_t c, r;
};

// Scene1's section-5 L5 hoods (ids 18675..18684, city+0x64) and its L6 hoods (city+0x124).
std::vector<S27At> s27_free_hoods(const World& w, bool l5) {
    std::vector<S27At> out;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person || e.source_section != World::kFreeMenSource ||
            e.raw_tag != 29 || !e.alive)
            continue;
        const bool is_l5 = e.id >= 18675 && e.id <= 18684;
        if (is_l5 == l5) out.push_back({e.id, e.fine_col, e.fine_row});
    }
    return out;
}

const Entity* s27_by_id(const World& w, std::uint32_t id, std::size_t* index = nullptr) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id && all[i].kind == EntityKind::Person) {
            if (index) *index = i;
            return &all[i];
        }
    return nullptr;
}

int s27_moved(const World& w, const std::vector<S27At>& at) {
    int n = 0;
    for (const S27At& a : at)
        if (const Entity* e = s27_by_id(w, a.id))
            if (e->fine_col != a.c || e->fine_row != a.r) ++n;
    return n;
}

}  // namespace

// S27: in retail all ten section-5 L5 hoods (city+0x64) walk off their
// file cells during counter 0, each on a kind-0 move of his own (18675 at (150,16) by tick
// 283,620, heading for (148,11)). The hood Update 0x6F22D0 ends (L4068-L4093): a hood with
// no +0x74 / +0xBC / +0xC0 that is on city+0x64 calls vt+0x84 = 0x5D25A0, the person's
// errand roll (0x606840, the run bit, 0x6071E0 on a copy, the walk), then the move step
// 0x405795; a hood on no +0x64 runs only the move step. The recode kept every free man on
// his file cell, so g1's week-0 sweep at (93,16) listed 18675 beside 18702.
GOC_TEST(s27_l5_hoods_wander_off_their_file_cells_l6_stay) {
    auto w = s27_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<S27At> l5 = s27_free_hoods(*w, true);
    const std::vector<S27At> l6 = s27_free_hoods(*w, false);
    EXPECT_EQ(l5.size(), 10u);
    EXPECT(!l6.empty());
    // A few seconds of counter 0 (heavy ticks every other base tick).
    w->debug_run_ticks(400);
    const int l5_moved = s27_moved(*w, l5);
    std::printf("  L5: %d of %zu off their file cells; L6: %d of %zu\n", l5_moved, l5.size(),
                s27_moved(*w, l6), l6.size());
    EXPECT_EQ(l5_moved, 10);
    // 0x405795 alone moves no L6 hood: he stands on his site.
    EXPECT_EQ(s27_moved(*w, l6), 0);
    // 18675 left (93,16); the L6 18702 still stands there.
    if (const Entity* e = s27_by_id(*w, 18675))
        EXPECT(e->fine_col != 93 || e->fine_row != 16);
    if (const Entity* e = s27_by_id(*w, 18702)) {
        EXPECT_EQ(e->fine_col, 93);
        EXPECT_EQ(e->fine_row, 16);
    }
    // Each L5 hood is on a walk, or has just ended one (the next Update rolls again).
    int walking = 0;
    for (const S27At& a : l5) {
        std::size_t i = 0;
        if (s27_by_id(*w, a.id, &i) && w->movement().walk_probe(i).has_agent) ++walking;
    }
    EXPECT_EQ(walking, 10);
}

// S27: the errand runs only for a hood with no employer (+0x74): an L5 hood a gang has
// joined stays where he stands until the gang orders him.
GOC_TEST(s27_l5_wander_needs_no_employer) {
    auto w = s27_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t i = 0;
    const Entity* h = s27_by_id(*w, 18675, &i);
    EXPECT(h != nullptr);
    if (!h) return;
    const std::uint16_t c = h->fine_col, r = h->fine_row;
    const_cast<goc::core::EntityStore&>(w->entities()).all_mutable()[i].gang = 1;
    w->debug_run_ticks(400);
    const Entity& e = w->entities().all()[i];
    std::printf("  joined 18675 at (%u,%u), file cell (%u,%u)\n", e.fine_col, e.fine_row, c, r);
    EXPECT_EQ(e.fine_col, c);
    EXPECT_EQ(e.fine_row, r);
}

// S27: city+0x64 is derived from saved fields (the scene's L5 records and the store), and the
// walk is the movement agent's saved state, so a game saved mid-wander reloads to the same
// walkers and keeps the wander going.
GOC_TEST(s27_l5_wander_survives_a_save) {
    auto w = s27_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_ticks(40);
    const std::string tmp = goctest::temp_fixture("goc_s27_l5_wander");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = s27_scene1();
    EXPECT(w2.has_value());
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const std::vector<S27At> a = s27_free_hoods(*w, true), b = s27_free_hoods(*w2, true);
    EXPECT_EQ(a.size(), b.size());
    for (std::size_t k = 0; k < a.size() && k < b.size(); ++k) {
        EXPECT_EQ(a[k].c, b[k].c);
        EXPECT_EQ(a[k].r, b[k].r);
    }
    // The reloaded hoods walk on: each is on a walk of his own and leaves where he stood.
    int agents = 0;
    for (const S27At& h : b) {
        std::size_t i = 0;
        if (s27_by_id(*w2, h.id, &i) && w2->movement().walk_probe(i).has_agent) ++agents;
    }
    w2->debug_run_ticks(400);
    const int moved = s27_moved(*w2, b);
    std::printf("  reloaded: %d of %zu with a walk agent; %d moved on\n", agents, b.size(), moved);
    EXPECT_EQ(agents, static_cast<int>(b.size()));
    EXPECT(moved >= 8);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// S27 (pacing): retail's gang loader 0x4474A0 (thunk 0x402306) reads each gang's vehicle list
// (sections 6-9: a u32 count, then per vehicle a tag byte, 12 -> a 0x164 van, 13 -> a 0x168 car,
// deserialized by vt+0x20) and appends every vehicle to the garage list +0x19C (@0x448D9F). So a
// Scene1 gang starts its first plan with its authored cars on +0x19C, and the binding 0x6D4690
// (L815-L833) gives a team refused -2 / -3 one of them before it sets the need flag +0x58C. The
// recode spawned the cars (DrivingSystem::seed_gang_garages) but left the planner's garage count
// at 0: every -2 in week 0 set +0x58C, and task 46 (0x4B79B0) bought cars or planted GainMoney
// {5000} > Extort (g3's week-2 batch, which no retail tree has: C5, C8).
GOC_TEST(s27_scene1_garages_hold_the_authored_cars_0x4474A0) {
    auto w = s27_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& gs = w->gangs();
    EXPECT(gs.size() >= 4u);
    if (gs.size() < 4u) return;
    std::printf("  garages %d / %d / %d / %d\n", gs[0].garage_vehicles, gs[1].garage_vehicles,
                gs[2].garage_vehicles, gs[3].garage_vehicles);
    // Scene1's sections 6-9 ship 8 / 9 / 10 / 0 vehicles for gangs 0..3 (g3 starts with none:
    // the seeding's two cars for it are the staged minimum, not a loader's list).
    EXPECT_EQ(gs[0].garage_vehicles, 8);
    EXPECT_EQ(gs[1].garage_vehicles, 9);
    EXPECT_EQ(gs[2].garage_vehicles, 10);
    EXPECT_EQ(gs[3].garage_vehicles, 0);
}
