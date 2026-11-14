// Reactive combat / LOS / weapons wave (9.4, §4.9, §4.12):
// - los_clear = the 0x609200 eighth-cell ray walk (built cells block);
// - tag-17/19 stat quartet (+0x70..+0x73) parsed and threaded to entities;
// - per-weapon fire cadence + chase ranges (discharge-gate derivation);
// - under-fire reactive engagement: the victim and nearby same-side armed
//   persons host auto Shoot orders (0x6F7360 staged); civilians never do;
// - LOS gates the fire paths: shots cannot cross buildings.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/combat.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct Ctx {
    goc::core::World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers INTO this struct's table
// members, so Ctx must never move after set_*_table.
std::unique_ptr<Ctx> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat",
                    std::ios::binary);
    if (!f) return nullptr;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

// A live hood/lieutenant/owner (armed gang ranks), preferring street hoods.
std::size_t find_hood(const goc::core::World& w, std::size_t skip = SIZE_MAX,
                      int not_gang = -2) {
    const auto& all = w.entities().all();
    for (int tag : {29, 28, 31}) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (i == skip) continue;
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
            if (e.raw_tag != tag) continue;
            if (e.gang < 0 || e.gang == not_gang) continue;
            return i;
        }
    }
    return SIZE_MAX;
}

// Place entity i on a walkable cell within radius 1..4 of (c, r).
bool place_near(goc::core::World& w, std::size_t i, int c, int r) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    auto& mv = w.movement();
    for (int radius = 0; radius <= 4; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!mv.walkable(c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = 48;
                all[i].sub_y = 48;
                return true;
            }
    return false;
}

// A "wall pair": two walkable cells in the same row with a business master
// between them (the straight ray must cross the built cell). Scene1's dense
// blocks have no master with BOTH direct neighbours open, so the pair may
// sit up to 3 cells out on each side.
bool find_wall_pair(const goc::core::World& w, goc::core::World& wm,
                    int* wx, int* wy, int* ex, int* ey) {
    const goc::core::CityGrid& grid = *w.grid();
    auto& mv = wm.movement();
    for (const auto& c : grid.cells()) {
        if (!c.is_business()) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        const int cc = c.fine_col, cr = c.fine_row;
        int west = 0, east = 0;
        for (int d = 1; d <= 3 && !west; ++d)
            if (mv.walkable(cc - d, cr)) west = d;
        for (int d = 1; d <= 3 && !east; ++d)
            if (mv.walkable(cc + d, cr)) east = d;
        if (!west || !east) continue;
        *wx = cc - west;
        *wy = cr;
        *ex = cc + east;
        *ey = cr;
        return true;
    }
    return false;
}

}  // namespace

// ---- LOS ray walk (0x609200 port) ------------------------------------------

GOC_TEST(reactive_los_ray_walk) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    const goc::core::CityGrid& grid = *ctx->w.grid();
    auto& mv = ctx->w.movement();

    // Same cell: trivially clear (even inside a building).
    EXPECT(goc::core::los_clear(grid, 10, 10, 12, 12, 10, 10, 80, 80));

    // Two open cells with a business master between them on the straight
    // row: the west->east ray crosses the built cell and must be blocked.
    int wx = -1, wy = -1, ex = -1, ey = -1;
    const bool pair = find_wall_pair(ctx->w, ctx->w, &wx, &wy, &ex, &ey);
    EXPECT(pair);
    if (!pair) return;
    EXPECT(!goc::core::los_clear(grid, wx, wy, 48, 48, ex, ey, 48, 48));
    // Clear to an adjacent open cell (only endpoint cells crossed).
    bool have_adj = false;
    for (int dy = -1; dy <= 1 && !have_adj; ++dy)
        for (int dx = -1; dx <= 1 && !have_adj; ++dx) {
            if (dx == 0 && dy == 0) continue;
            if (!mv.walkable(wx + dx, wy + dy)) continue;
            have_adj = true;
            EXPECT(goc::core::los_clear(grid, wx, wy, 48, 48,
                                        wx + dx, wy + dy, 48, 48));
        }
    EXPECT(have_adj);
    std::printf("  wall pair (%d,%d)->(%d,%d): blocked; side lane clear\n",
                wx, wy, ex, ey);
}

// ---- weapon tables (cadence + chase) ----------------------------------------

GOC_TEST(reactive_weapon_cadence_and_chase) {
    // Cadence = fire-anim cycle x heavy-tick stride (2 base ticks/frame);
    // twins release twice per 6-frame cycle (frames 0 AND 3).
    EXPECT_EQ(goc::core::fire_cadence_ticks(1), 16);    // rifle (8 frames)
    EXPECT_EQ(goc::core::fire_cadence_ticks(2), 16);    // shotgun (8)
    EXPECT_EQ(goc::core::fire_cadence_ticks(3), 4);     // tommy (2) - fastest
    EXPECT_EQ(goc::core::fire_cadence_ticks(9), 14);    // pistol (7)
    EXPECT_EQ(goc::core::fire_cadence_ticks(10), 6);    // twins (6/2 releases)
    EXPECT_EQ(goc::core::fire_cadence_ticks(4), 12);    // melee: legacy flat
    // Chase ranges.
    EXPECT_EQ(goc::core::weapon_chase_range(1), 4);
    EXPECT_EQ(goc::core::weapon_chase_range(2), 2);
    EXPECT_EQ(goc::core::weapon_chase_range(3), 4);
    EXPECT_EQ(goc::core::weapon_chase_range(9), 1);
    EXPECT_EQ(goc::core::weapon_chase_range(10), 3);
}

// ---- tag-17/19 stat quartet threading ---------------------------------------

GOC_TEST(reactive_police_stat_quartet_loaded) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    const auto& all = ctx->w.entities().all();
    int police = 0, armed = 0, with_dodge = 0;
    for (const auto& e : all) {
        if (e.kind != goc::core::EntityKind::Person) continue;
        if (e.raw_tag < 17 || e.raw_tag > 20) continue;
        ++police;
        const int w = e.police_stats[3];
        if (w == 1 || w == 2 || w == 3 || w == 9 || w == 10) ++armed;
        if (e.police_stats[2] > 0) ++with_dodge;
    }
    std::printf("  police=%d armed=%d with-dodge=%d\n", police, armed, with_dodge);
    EXPECT(police >= 300);        // Scene1 ships 378 law-enforcement records
    EXPECT(armed >= police / 2);  // authored weapon ids (rifle/shotgun/pistol)
    EXPECT(with_dodge >= police / 2);
    // Gang persons carry no quartet.
    const std::size_t hood = find_hood(ctx->w);
    EXPECT(hood != SIZE_MAX);
    if (hood != SIZE_MAX) {
        const auto& h = all[hood];
        EXPECT_EQ(static_cast<int>(h.police_stats[0]) +
                      static_cast<int>(h.police_stats[1]) +
                      static_cast<int>(h.police_stats[2]) +
                      static_cast<int>(h.police_stats[3]),
                  0);
    }
}

// ---- reactive return fire (gang side) ---------------------------------------

GOC_TEST(reactive_return_fire_gang) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();

    const std::size_t atk = find_hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = find_hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    EXPECT(all[atk].gang != all[vic].gang);

    // Same-gang crew mate near the victim + a civilian bystander.
    std::size_t mate = SIZE_MAX, civ = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mate == SIZE_MAX; ++i) {
        if (i == vic || i == atk) continue;
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
            continue;
        if (all[i].raw_tag >= 28 && all[i].raw_tag <= 31 &&
            all[i].gang == all[vic].gang)
            mate = i;
    }
    for (std::size_t i = 0; i < all.size() && civ == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 16)
            civ = i;
    EXPECT(mate != SIZE_MAX);
    EXPECT(civ != SIZE_MAX);
    if (mate == SIZE_MAX || civ == SIZE_MAX) return;

    // Stage the scene on open ground; make kills unlikely so the exchange
    // itself is observable (weak attack classes, hard dodges).
    EXPECT(place_near(w, atk, 60, 60));
    EXPECT(place_near(w, vic, all[atk].fine_col, all[atk].fine_row));
    EXPECT(place_near(w, mate, all[vic].fine_col, all[vic].fine_row));
    EXPECT(place_near(w, civ, all[vic].fine_col, all[vic].fine_row));
    all[atk].firearms = 8;
    all[vic].firearms = 8;
    all[mate].firearms = 8;
    all[atk].stealth = 255;
    all[vic].stealth = 255;
    all[mate].stealth = 255;
    w.orders().clear(atk);
    w.orders().clear(vic);
    w.orders().clear(mate);
    w.orders().clear(civ);

    goc::core::Order o;
    o.kind = goc::core::OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);

    bool vic_reacted = false, mate_reacted = false, civ_reacted = false;
    for (int t = 0; t < 40; ++t) {
        w.debug_run_ticks(1);
        const auto check = [&](std::size_t i, bool& flag) {
            const auto* q = w.orders().queue(i);
            if (q && q->has_current() &&
                q->current()->kind == goc::core::OrderKind::Shoot &&
                q->current()->target_index1 ==
                    static_cast<std::uint32_t>(atk) + 1)
                flag = true;
        };
        check(vic, vic_reacted);
        check(mate, mate_reacted);
        check(civ, civ_reacted);
    }
    std::printf("  reacted: victim=%d mate=%d civilian=%d\n",
                vic_reacted ? 1 : 0, mate_reacted ? 1 : 0, civ_reacted ? 1 : 0);
    EXPECT(vic_reacted || !all[vic].alive);   // victim returns fire
    EXPECT(mate_reacted || !all[mate].alive); // nearby crew joins in
    EXPECT(!civ_reacted);                     // civilians never return fire
}

// ---- reactive return fire (police side) -------------------------------------

GOC_TEST(reactive_police_return_fire) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();

    const std::size_t atk = find_hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    // Two constables: the victim and a colleague inside the reaction ring.
    std::size_t cop = SIZE_MAX, cop2 = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].kind != goc::core::EntityKind::Person || !all[i].alive)
            continue;
        if (all[i].raw_tag != 17) continue;
        if (cop == SIZE_MAX) { cop = i; continue; }
        cop2 = i;
        break;
    }
    EXPECT(cop != SIZE_MAX && cop2 != SIZE_MAX);
    if (cop == SIZE_MAX || cop2 == SIZE_MAX) return;

    EXPECT(place_near(w, atk, 80, 40));
    EXPECT(place_near(w, cop, all[atk].fine_col, all[atk].fine_row));
    EXPECT(place_near(w, cop2, all[cop].fine_col, all[cop].fine_row));
    // Authored quartets stay; harden the exchange against early kills.
    all[atk].firearms = 8;
    all[atk].stealth = 255;
    all[cop].police_stats = {150, 8, 250, 2};    // weak shot, hard dodge, shotgun
    all[cop2].police_stats = {150, 8, 250, 9};   // pistol colleague
    w.orders().clear(atk);
    w.orders().clear(cop);
    w.orders().clear(cop2);

    goc::core::Order o;
    o.kind = goc::core::OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(cop) + 1;
    o.target_id = all[cop].id;
    w.orders().assign(atk, o);

    bool cop_reacted = false, cop2_reacted = false;
    for (int t = 0; t < 40; ++t) {
        w.debug_run_ticks(1);
        const auto check = [&](std::size_t i, bool& flag) {
            const auto* q = w.orders().queue(i);
            if (q && q->has_current() &&
                q->current()->kind == goc::core::OrderKind::Shoot &&
                q->current()->target_index1 ==
                    static_cast<std::uint32_t>(atk) + 1)
                flag = true;
        };
        check(cop, cop_reacted);
        check(cop2, cop2_reacted);
    }
    std::printf("  constables reacted: victim=%d colleague=%d\n",
                cop_reacted ? 1 : 0, cop2_reacted ? 1 : 0);
    EXPECT(cop_reacted || !all[cop].alive);    // fired-upon constable shoots back
    EXPECT(cop2_reacted || !all[cop2].alive);  // colleague joins (squad analog)
}

// ---- LOS gates the fire path -------------------------------------------------

GOC_TEST(reactive_los_blocks_shot) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    auto& w = ctx->w;
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();

    const std::size_t atk = find_hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = find_hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;

    // Opposite sides of a business master (the reactive_los_ray_walk pair).
    int wx = -1, wy = -1, ex = -1, ey = -1;
    const bool pair = find_wall_pair(w, w, &wx, &wy, &ex, &ey);
    EXPECT(pair);
    if (!pair) return;
    all[atk].fine_col = static_cast<std::uint16_t>(wx);
    all[atk].fine_row = static_cast<std::uint16_t>(wy);
    all[atk].sub_x = all[atk].sub_y = 48;
    all[vic].fine_col = static_cast<std::uint16_t>(ex);
    all[vic].fine_row = static_cast<std::uint16_t>(ey);
    all[vic].sub_x = all[vic].sub_y = 48;
    w.orders().clear(atk);
    w.orders().clear(vic);

    // A no-chase Shoot with the wall between: LOS ph0 drops the target and
    // the goal pops without a single release — no kill, no return fire.
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);
    w.debug_run_ticks(2);
    EXPECT(!w.orders().queue(atk)->has_current());   // dropped on LOS fail
    EXPECT(all[vic].alive);
    const auto* vq = w.orders().queue(vic);
    EXPECT(!(vq && vq->has_current()));              // never notified
}
