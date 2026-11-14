// (batch 3, 2026-11-05):  SWEEP / RND /
// leftovers — the pins of each row.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/top_six.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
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

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

Entity suspect(int gang, std::int16_t s) {
    Entity e;
    e.kind = EntityKind::Person;
    e.alive = true;
    e.gang = gang;
    e.suspicion = s;
    return e;
}

}  // namespace

// --- the 0x5C52E0 ranker ---------------------------------------
// suspicion >= 10 and not arrested; sorted highest first; equals keep their
// submission order; a full table takes a newcomer only when it STRICTLY
// beats slot 5, and the last slot falls off.
GOC_TEST(regrade17_top_six_ranker_0x5C52E0) {
    using goc::core::TopSix;
    std::vector<Entity> p;
    for (const int s : {9, 10, 30, 20, 30, 15, 12, 11, 11, 50})
        p.push_back(suspect(0, static_cast<std::int16_t>(s)));
    p[6].arrested = true;   // index1 7 (12): +0x84 bit 7 -> refused
    TopSix t;
    for (std::uint32_t i1 = 1; i1 <= 9; ++i1)
        goc::core::top_six_submit(t, p, i1);
    // 9 refused (< 10), 7 arrested; the rest 10,30,20,30,15,11,11 -> six.
    EXPECT_EQ(t.count, 6u);
    const std::array<std::uint32_t, 6> want{3, 5, 4, 6, 8, 9};
    EXPECT(t.slot == want);   // 30,30 (submission order),20,15,11,11; 10 fell off
    // Full: an equal (11) does not displace slot 5; a 50 goes first.
    p.push_back(suspect(1, 11));
    EXPECT(!goc::core::top_six_submit(t, p, 11));
    EXPECT(goc::core::top_six_submit(t, p, 10));
    const std::array<std::uint32_t, 6> want2{10, 3, 5, 4, 6, 8};
    EXPECT(t.slot == want2);
    // The 0x6635D0 purge view: a dead slot drops out, order kept.
    p[2].alive = false;
    const auto live = goc::core::top_six_live(t, p);
    EXPECT_EQ(live.size(), 5u);
    EXPECT(live.size() == 5 && live[0] == 10 && live[1] == 5);
}

// The 0x5C4C20 rebuild walks every gang (the accountant, lawyer and command
// first, then the rest of the gang) and skips the jailed and the non-gang.
GOC_TEST(regrade17_top_six_rebuild_0x5C4C20) {
    std::vector<Entity> p;
    p.push_back(suspect(0, 20));    // 1: gang 0 hood
    p.push_back(suspect(0, 20));    // 2: gang 0 accountant (named slot first)
    p.push_back(suspect(-1, 90));   // 3: a civilian: never submitted
    p.push_back(suspect(2, 20));    // 4: gang 2
    p.push_back(suspect(1, 40));    // 5: gang 1, jailed
    p[4].jail_weeks = 3;
    std::array<goc::core::GangSpecials, 4> sp{};
    for (auto& s : sp) s.present = true;
    sp[0].accountant1 = 2;
    const auto t = goc::core::top_six_rebuild(p, sp);
    EXPECT_EQ(t.count, 3u);
    EXPECT(t.slot[0] == 2 && t.slot[1] == 1 && t.slot[2] == 4);
}

// The World wiring: step 39 of the rollover rebuilds the table, and GOCS
// v50 round-trips it.
GOC_TEST(regrade17_top_six_rollover_and_v50_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    std::size_t a = SIZE_MAX, b = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i].suspicion = 0;
        if (all[i].kind != EntityKind::Person || !all[i].alive || all[i].gang < 0 ||
            all[i].jail_weeks > 0)
            continue;
        if (a == SIZE_MAX) a = i;
        else if (b == SIZE_MAX && all[i].gang != all[a].gang) b = i;
    }
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    all[a].suspicion = 25;
    all[b].suspicion = 60;
    w->rebuild_top_six();
    auto t = w->top_six();
    EXPECT_EQ(t.size(), 2u);
    EXPECT(t.size() == 2 && t[0] == b + 1 && t[1] == a + 1);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v50_topsix");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(w2->top_six().empty());
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto t2 = w2->top_six();
    EXPECT(t2 == t);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the molotov street handler 0x7224D0 -----------------------------
// A molotov resolving on a road cell sets every person on THAT cell within
// 40 world px on fire (vt+0x90 = 0x5DC080; the own cell walked 9x, the
// later calls no-ops); a person 40+ px away, or on the next cell, is not.
GOC_TEST(rnd5_street_molotov_0x7224D0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    auto& all = people_of(*w);
    // A road cell (type 0) with a road east neighbour.
    int col = -1, row = -1;
    for (const goc::core::Cell& c : grid->cells()) {
        const auto* e = grid->at(c.fine_col + 1u, c.fine_row);
        if (c.type == 0 && e && e->type == 0) {
            col = c.fine_col;
            row = c.fine_row;
            break;
        }
    }
    EXPECT(col >= 0);
    if (col < 0) return;
    std::vector<std::size_t> live;
    for (std::size_t i = 0; i < all.size() && live.size() < 3; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag >= 0x10)
            live.push_back(i);
    EXPECT_EQ(live.size(), 3u);
    if (live.size() < 3) return;
    const auto put = [&](std::size_t i, int c, int sx) {
        all[i].fine_col = static_cast<std::uint16_t>(c);
        all[i].fine_row = static_cast<std::uint16_t>(row);
        all[i].sub_x = static_cast<std::int8_t>(sx);
        all[i].sub_y = 48;
    };
    put(live[0], col, 60);       // 12 px from the burst: burns
    put(live[1], col, 89);       // 41 px: out of range
    put(live[2], col + 1, 10);   // the next cell: never scanned
    goc::core::FireContext ctx;
    ctx.grid = grid;
    ctx.entities = &w->entities_mutable();
    goc::core::Projectile p;
    p.kind = 0;
    p.col = static_cast<std::uint16_t>(col);
    p.row = static_cast<std::uint16_t>(row);
    p.sub_x = 48;
    p.sub_y = 48;
    goc::core::Msvc1998Rng rng(7u);
    w->fire().street_molotov(ctx, p, rng);
    EXPECT(all[live[0]].burning && !all[live[0]].alive);
    EXPECT(!all[live[1]].burning && all[live[1]].alive);
    EXPECT(!all[live[2]].burning && all[live[2]].alive);
    // The full tick path: a molotov planted on the road resolves into it.
    put(live[1], col, 48);
    goc::core::FireSystem fsys;
    fsys.spawn_projectile(0, static_cast<std::uint16_t>(col),
                          static_cast<std::uint16_t>(row), 0, rng);
    for (int t = 0; t < 600 && !fsys.projectiles().empty(); ++t) fsys.tick(ctx, rng, 1);
    EXPECT(fsys.projectiles().empty());
    EXPECT(all[live[1]].burning);
}
