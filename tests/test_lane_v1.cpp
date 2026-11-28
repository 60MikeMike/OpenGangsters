// (wave 38): NIBBLES-40, VACANT-B, SETUP-MASK-DEFAULT, CLIP-LISTS.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "data/codec/dat_codec.h"

#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "game/setup_cover.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/setup_picker.h"
#include "rev3_rig.h"
#include "test_framework.h"

using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

[[maybe_unused]] std::vector<Entity>& store(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

[[maybe_unused]] bool install_present() {
    std::error_code ec;
    return std::filesystem::is_directory(std::filesystem::path(GOC_GAME_ROOT) / "Data", ec);
}

// Loaded in place: the order system keeps references into its World.
[[maybe_unused]] bool load_scene(World& w, const char* scene = "Scene1") {
    std::ifstream f(std::filesystem::path(GOC_GAME_ROOT) / "Scenarios" /
                        (std::string(scene) + ".dat"),
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

// A free civilian business master (a keeper, no gang, no racket, open, not burning).
[[maybe_unused]] goc::core::Cell* free_shop(goc::core::CityGrid& grid) {
    for (goc::core::Cell& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0 || c.vacant) continue;
        if (c.premises || c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0)
            continue;
        return &c;
    }
    return nullptr;
}

[[maybe_unused]] std::size_t live_member(const World& w, int g, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

[[maybe_unused]] void roll_weeks(World& w, int n) {
    w.set_ticks_per_week(200);
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

[[maybe_unused]] goc::core::FireContext fire_ctx(World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<goc::core::CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

// A master of `type` nobody runs, with no works pending.
[[maybe_unused]] goc::core::Cell* free_master(goc::core::CityGrid& grid, int type) {
    for (goc::core::Cell& c : grid.cells_mutable())
        if (c.type == type && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            c.runner_gang < 0 && c.racket_gang < 0 && c.works_weeks == 0 &&
            c.works_state == 0 && (c.order_flags & 0x80) == 0)
            return &c;
    return nullptr;
}

[[maybe_unused]] bool park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = store(w);
    auto& mv = w.movement();
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

}  // namespace

// ---- SETUP-MASK-DEFAULT: 0x542540's default arm (0x5AAD00 -> 0x411F60) ----------

// 0x542540 runs 0x403260 = 0x5AAD00 (`add ecx, 5Ch`: the panel's +0x2E08) for a row
// whose size class is not 1 / 3 / 8 / 9, and 0x411F60 memsets that plane with 0xFF:
// every cell passes the card's mask test. A mode-2 row still takes +0x10C. Red before
// V1: the default arm returned no mask, so no cell passed.
GOC_TEST(v1_setup_default_size_sets_every_bit) {
    rev3::BookRig rig{"v1_mask"};
    if (!rig.load() || !rig.world.grid()) {
        std::puts("  SKIP: no scene");
        return;
    }
    namespace bk = goc::game::ui::book;
    const auto& g = *rig.world.grid();
    const int h = rig.human();
    bk::SetupPicker p;
    p.sites = goc::game::build_setup_sites(g, rig.world.entities().all(), h,
                                           &rig.world.movement().walk_quad_rows(),
                                           &rig.world.newspaper_orgs());
    p.kind = 0;
    p.mode = 1;
    const int W = static_cast<int>(g.fine_width()), H = static_cast<int>(g.fine_height());
    for (const int size : {0, 2, 4, 5, 6, 7}) {
        p.size = size;
        const goc::game::SiteMask* m = goc::game::setup_row_mask(p.sites, p.mode, p.size);
        EXPECT(m != nullptr);
        if (!m) continue;
        EXPECT_EQ(m->w, W);
        EXPECT_EQ(m->h, H);
        EXPECT(m->test(0, 0));
        EXPECT(m->test(W - 1, H - 1));
        EXPECT(!m->test(W, 0));
        EXPECT(bk::setup_site_ok(rig.world, p, 3, 7, h));
        EXPECT(bk::setup_site_ok(rig.world, p, W - 1, H - 1, h));
        // The hover's default arm draws nothing (0x756790).
        EXPECT(!bk::setup_hover(rig.world, p, h, 20 * 3 + 5, 20 * 7 + 5).on);
    }
    // The size classes keep their own planes, and a mode-2 row takes +0x10C.
    p.size = 1;
    EXPECT(goc::game::setup_row_mask(p.sites, 1, 1) == &p.sites.s1);
    EXPECT(goc::game::setup_row_mask(p.sites, 2, 5) == &p.sites.ill);
    // Without a human gang the plane is still filled (0x411F60 has no gang test).
    const goc::game::SetupSites none =
        goc::game::build_setup_sites(g, rig.world.entities().all(), -1, nullptr, nullptr);
    const goc::game::SiteMask* nm = goc::game::setup_row_mask(none, 1, 2);
    EXPECT(nm != nullptr && nm->test(W / 2, H / 2));
}

// ---- CLIP-LISTS: the Clipboard's colour lists 13-16 (0x501C80) -------------------

// 0x501C80 puts each command on his colour list 13 + c when known and not dead (a
// burning one stays), then the known men of his lists; the accountant and the lawyer
// (+0x488 / +0x48C) go on list 12 only. Red before V1: the list took every known live
// tag 26..31 man (the specialists in, a burning boss out).
GOC_TEST(v1_clipboard_colour_lists_are_the_commands_lists) {
    rev3::BookRig rig{"v1_clip"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    namespace bk = goc::game::ui::book;
    World& w = rig.world;
    const int h = rig.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    auto& all = store(w);
    // A rival gang with a specialist.
    int g = -1;
    std::size_t spec = SIZE_MAX;
    for (std::size_t k = 0; k < w.gangs().size() && k < 4 && g < 0; ++k) {
        if (static_cast<int>(k) == h || !w.gangs()[k].active) continue;
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive &&
                all[i].gang == static_cast<int>(k) &&
                (all[i].raw_tag == 26 || all[i].raw_tag == 27)) {
                g = static_cast<int>(k);
                spec = i;
                break;
            }
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    const std::uint32_t b1 = w.designated_boss_index1(static_cast<std::size_t>(g));
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    // The viewer knows the whole gang.
    std::size_t members = 0;
    for (auto& e : all)
        if (e.kind == EntityKind::Person && e.gang == g) {
            e.identity_known_mask |= static_cast<std::uint8_t>(1u << h);
            if (e.alive && !e.convicted && e.source_section != 15 && e.raw_tag >= 28 &&
                e.raw_tag <= 31)
                ++members;
        }
    const int list = 13 + w.gangs()[static_cast<std::size_t>(g)].colour_index;
    const auto rows_of = [&] {
        std::vector<std::size_t> ents;
        for (const auto& r : bk::clipboard_people(rig.bx(), list)) ents.push_back(r.ent);
        return ents;
    };
    const auto has = [](const std::vector<std::size_t>& v, std::size_t e) {
        return std::find(v.begin(), v.end(), e) != v.end();
    };
    std::vector<std::size_t> rows = rows_of();
    std::printf("  gang %d list %d: %zu rows, %zu list men\n", g, list, rows.size(), members);
    EXPECT(!has(rows, spec));            // the specialist is on list 12 alone
    EXPECT(has(rows, b1 - 1));           // the command
    EXPECT_EQ(rows.size(), members);     // the command is one of the list men
    // On list 12 the specialist is.
    std::vector<std::size_t> l12;
    for (const auto& r : bk::clipboard_people(rig.bx(), 12)) l12.push_back(r.ent);
    EXPECT(has(l12, spec));
    // A burning command (life state 4) stays; a dead one goes.
    Entity& boss = all[b1 - 1];
    boss.alive = false;
    boss.burning = true;
    EXPECT(has(rows_of(), b1 - 1));
    boss.burning = false;
    EXPECT(!has(rows_of(), b1 - 1));
    boss.alive = true;
    // An unknown member is not listed.
    boss.identity_known_mask &= static_cast<std::uint8_t>(~(1u << h));
    EXPECT(!has(rows_of(), b1 - 1));
}

// ---- VACANT-B (1): the Buy exec's 500-tick stand (0x4CC470 phase 3) ---------------

// 0x4CC470 phase 3: on a site no gang holds, a vacant cell (vt+0xDC) plants
// 0x565C30(0, 500), a timed Stop on the buyer, then phase 4 and the done bit; the done-bit
// arm (0x4C5D70, the next order) runs once the goal stack is empty. So the buyer of a
// vacant shop stands where he arrived for 500 ticks before the order ends. Red before V1:
// the order ended at the arrival.
GOC_TEST(v1_vacant_buy_stands_500_ticks) {
    if (!install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(load_scene(w));
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    goc::core::Cell* shop = free_shop(*grid);
    std::size_t man = SIZE_MAX;
    for (int tag : {29, 28}) {
        for (int gg = 0; gg < 4 && man == SIZE_MAX; ++gg) man = live_member(w, gg, tag);
        if (man != SIZE_MAX) break;
    }
    EXPECT(shop != nullptr && man != SIZE_MAX);
    if (!shop || man == SIZE_MAX) return;
    const int g = w.entities().all()[man].gang;
    goc::core::vacate_cell(*grid, *shop);
    shop->closed_weeks = 0;
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    EXPECT(park_near(w, man, fc, fr));
    goc::core::Order buy;
    buy.kind = goc::core::OrderKind::BuyPremises;
    buy.dest_col = fc;
    buy.dest_row = fr;
    buy.money = 800;
    w.orders().clear(man);
    w.orders().assign(man, buy);
    int t = 0;
    // HUMAN-BUY-SETTLE: 0x4CC470 never calls the settle; the arrival sets phase 4
    // and the Stop, and the record waits on the +0x258 book for the rollover's walk.
    const auto at_phase4 = [&] {
        const goc::core::Order* c = w.orders().queue(man)->current();
        return c && c->phase() == 4;
    };
    while (t < 3000 && !at_phase4() && w.orders().queue(man)->has_current()) {
        w.debug_run_ticks(1);
        ++t;
    }
    EXPECT(static_cast<int>(grid->at(fc, fr)->type) != 1);   // not settled on arrival
    const goc::core::Order* cur = w.orders().queue(man)->current();
    EXPECT(cur != nullptr);
    if (!cur) return;
    EXPECT(cur->kind == goc::core::OrderKind::BuyPremises);
    EXPECT_EQ(static_cast<int>(cur->phase()), 4);
    const auto& e = w.entities().all()[man];
    const std::uint16_t c0 = e.fine_col, r0 = e.fine_row;
    int stand = 0;
    while (stand < 3000 && w.orders().queue(man)->has_current()) {
        w.debug_run_ticks(1);
        ++stand;
        if (w.orders().queue(man)->has_current()) {
            EXPECT_EQ(e.fine_col, c0);
            EXPECT_EQ(e.fine_row, r0);
        }
    }
    std::printf("  arrival after %d ticks, the stand %d ticks\n", t, stand);
    // The exec steps on the person update (every other world tick, OrderSystem's
    // person_update_), and each step counts the Stop down by the game speed (1 here): 500
    // steps, then the done-bit step.
    EXPECT(stand >= 1000 && stand <= 1004);
    // The rollover's 0x49B700 case 6 (@0x49B8B5) settles the booked record: razed to our Lot.
    w.debug_settle_week_buys();
    EXPECT_EQ(static_cast<int>(grid->at(fc, fr)->type), 1);
    EXPECT_EQ(static_cast<int>(grid->at(fc, fr)->runner_gang), g);
}

// ---- VACANT-B (3): the base damage twin 0x525570 on a Lot and a type-10 cell --------

// The Lot (vtable 0x77F710) and the type-10 class (0x7801B0) both carry 0x525570 in their
// vt+0x84: the state rises to the kind's, the flag word takes `| 0x40 & ~0x100`, and the
// count adds (skill + 630 m) / 630 + 1 for a non-command occupier (capped 5). Red before
// V1: a Lot or a type-10 cell took no works at all.
GOC_TEST(v1_lot_and_type10_take_the_damage_twin) {
    if (!install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(load_scene(w));
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    goc::core::FireContext fc = fire_ctx(w);
    goc::core::DefaultRng rng(7);
    for (const int type : {1, 10}) {
        goc::core::Cell* c = free_master(*grid, type);
        if (!c && type == 10) { std::printf("  (no type-10 master in Scene1)\n"); continue; }
        EXPECT(c != nullptr);
        if (!c) continue;
        c->order_flags = 0x100;
        w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*molotov*/ 2, 0, rng);
        std::printf("  type %d molotov: state %d weeks %d flags 0x%03X\n", type, c->works_state,
                    c->works_weeks, c->order_flags);
        EXPECT_EQ(static_cast<int>(c->works_state), 2);
        EXPECT_EQ(static_cast<int>(c->works_weeks), 3);   // 0 + (32 + 1260) / 630 + 1
        EXPECT_EQ(static_cast<int>(c->order_flags & 0x140), 0x40);
        w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*torch*/ 3, 0, rng);
        EXPECT_EQ(static_cast<int>(c->works_state), 2);   // never lowered
        EXPECT_EQ(static_cast<int>(c->works_weeks), 5);   // 3 + 1 + 1
        w.fire().cell_violence_event(fc, c->fine_col, c->fine_row, /*bomb*/ 1, 0, rng);
        EXPECT_EQ(static_cast<int>(c->works_state), 3);
        EXPECT_EQ(static_cast<int>(c->works_weeks), 5);   // capped
    }
}

// ---- VACANT-B (4): 0x527640's state-3 arm on a Lot ----------------------------------

// A Lot's weekly is the base 0x527640 whatever its occupier: at works state 3 its
// state-3 arm runs vt+0xF0 = 0x527900 (vt+0xAC(0), 0x525710's null arm: the owner, the
// known bits and the racket go, the closure is 4) and sets 0x80; 0x557AF0 has no type-1
// arm, so the Lot stays a Lot and keeps 0x80, and its count runs down. Red before V1: the
// owned Lot kept its owner and took no 0x80.
GOC_TEST(v1_blazing_lot_is_torn_down_and_keeps_0x80) {
    if (!install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(load_scene(w));
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    goc::core::Cell* lot = free_master(*grid, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    const int g = 1;
    goc::core::set_gang_host(*grid, *lot, g);
    lot->known_mask = 0x3;
    lot->works_state = 3;
    lot->works_weeks = 4;
    lot->works_marked = true;
    const std::uint16_t fc = lot->fine_col, fr = lot->fine_row;
    roll_weeks(w, 1);
    const goc::core::Cell* m = grid->at(fc, fr);
    std::printf("  lot after a week: type %d gang %d known %u closed %d flags 0x%03X state %d "
                "weeks %d vacant %d\n",
                m->type, m->runner_gang, m->known_mask, m->closed_weeks, m->order_flags,
                m->works_state, m->works_weeks, m->vacant ? 1 : 0);
    EXPECT_EQ(static_cast<int>(m->type), 1);
    EXPECT_EQ(static_cast<int>(m->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(m->known_mask), 0);
    EXPECT(m->vacant);
    EXPECT((m->order_flags & 0x80) != 0);
    EXPECT_EQ(static_cast<int>(m->works_state), 3);
    EXPECT_EQ(static_cast<int>(m->works_weeks), 3);
    // The bit stays through the next rollover's block pass (no type-1 arm in 0x557AF0).
    roll_weeks(w, 1);
    EXPECT((grid->at(fc, fr)->order_flags & 0x80) != 0);
    EXPECT_EQ(static_cast<int>(grid->at(fc, fr)->type), 1);
}

// 0x525710 returns at once when the new occupier is the one the cell holds (@0x525742), so
// on a blazing Lot with no occupier the state-3 arm's vt+0xAC(0) does nothing: the closure
// is not re-armed and the known bits stay; only 0x527640's own `| 0x80` lands. Red at 817b5a6a:
// vacate_cell re-armed the closure 4 every week (rev6_e1_1's ruins Lot never developed).
GOC_TEST(v1_blazing_lot_without_occupier_keeps_its_closure) {
    if (!install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(load_scene(w));
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    goc::core::Cell* lot = free_master(*grid, 1);
    EXPECT(lot != nullptr);
    if (!lot) return;
    lot->known_mask = 0x3;
    lot->closed_weeks = 3;
    lot->works_state = 3;
    lot->works_weeks = 4;
    lot->works_marked = true;
    const std::uint16_t fc = lot->fine_col, fr = lot->fine_row;
    roll_weeks(w, 1);
    const goc::core::Cell* m = grid->at(fc, fr);
    std::printf("  unowned lot after a week: closed %d known %u flags 0x%03X state %d weeks %d\n",
                m->closed_weeks, m->known_mask, m->order_flags, m->works_state, m->works_weeks);
    EXPECT_EQ(static_cast<int>(m->type), 1);
    EXPECT(m->closed_weeks <= 3);   // not re-armed to 4 by a null arm
    EXPECT_EQ(static_cast<int>(m->known_mask), 3);
    EXPECT((m->order_flags & 0x80) != 0);
    EXPECT_EQ(static_cast<int>(m->works_state), 3);
}
