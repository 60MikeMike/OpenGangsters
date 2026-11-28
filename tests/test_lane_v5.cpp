// (wave 38, 2026-11-20): GEN-IDLE-RAIDS - when the rivals learn the generated-city idle
// human's HQ and front (item 1, V4.2 / V4.3).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/constants.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool v5_env(const char* name) {
#if defined(_MSC_VER)
    char buf[16];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

struct V5Gen {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
    std::optional<goc::data::GameConstants> constants;
    std::optional<goc::data::CharGenTable> chargen;
};

V5Gen& v5_gen() {
    static V5Gen f = [] {
        V5Gen x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.constants = goc::data::GameConstants::load_from_dir((root / "Data").string());
        x.chargen = goc::data::CharGenTable::load(
            (root / "Data" / "Character Generation.xtx").string());
        x.ok = true;
        return x;
    }();
    return f;
}

// test_sg4.cpp's boot_generated (the app's --new-game defaults).
std::optional<World> v5_boot(std::uint32_t seed) {
    V5Gen& f = v5_gen();
    if (!f.ok) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    p.difficulty = 1;
    p.ai_difficulty = 1;
    p.starting_cash = 6000;
    p.starting_crew = 6;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                      f.names ? &*f.names : nullptr, f.ver_pool, f.hor_pool,
                                      f.constants ? &*f.constants : nullptr,
                                      f.chargen ? &*f.chargen : nullptr);
    if (!r) return std::nullopt;
    World w;
    wire_app_chargen_table(w);
    // The app's tables (session.cpp inject_tables; user-approved): without them
    // execute_kill completes every Kill at once with no strike.
    wire_app_combat_tables(w);
    wire_app_crime_table(w);
    if (!w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                          std::move(r->entities), r->victory))
        return std::nullopt;
    w.set_economy_strength(100);
    w.set_opponents_ai(1);
    w.set_ticks_per_week(24000);
    w.scheduler().set_speed_level(4);
    return w;
}

}  // namespace

// Diagnostic (GOC_V5_DIAG=1): the first time each rival knows the idle human's HQ / front, with
// the rival's men within 3 cells of the cell and their current orders.
GOC_TEST(v5_diag_generated_human_known_weeks) {
    if (!v5_env("GOC_V5_DIAG")) {
        std::printf("  (skipped: set GOC_V5_DIAG=1 to run)\n");
        return;
    }
    for (const std::uint32_t seed : {20260715u, 424242u}) {
        auto w = v5_boot(seed);
        EXPECT(w.has_value());
        if (!w || !w->grid()) continue;
        std::size_t human = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g)
            if (w->gangs()[g].human) human = g;
        const int hc = w->gangs()[human].hq_col, hr = w->gangs()[human].hq_row;
        std::vector<std::pair<int, int>> cells;
        cells.push_back({hc, hr});
        for (const Cell& c : w->grid()->cells())
            if (c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                c.runner_gang == static_cast<int>(human))
                cells.push_back({c.fine_col, c.fine_row});
        std::printf("  seed %u human g%zu HQ (%d,%d), %zu run cells\n", seed, human, hc, hr,
                    cells.size());
        std::vector<std::uint8_t> was(cells.size(), 0);
        for (std::size_t k = 0; k < cells.size(); ++k) {
            const Cell* c = w->grid()->at(static_cast<std::uint32_t>(cells[k].first),
                                          static_cast<std::uint32_t>(cells[k].second));
            if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                c = w->grid()->at(c->master_col, c->master_row);
            was[k] = c ? c->known_mask : 0;
            std::printf("    cell %zu (%d,%d) type %d mask %u\n", k, cells[k].first,
                        cells[k].second, c ? static_cast<int>(c->type) : -1,
                        static_cast<unsigned>(was[k]));
        }
        int guard = 0;
        while (w->week() < 12 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) {
            w->advance(0.25);
            for (std::size_t k = 0; k < cells.size(); ++k) {
                const Cell* c = w->grid()->at(static_cast<std::uint32_t>(cells[k].first),
                                              static_cast<std::uint32_t>(cells[k].second));
                if (c && (c->master_col != 0xFFFF || c->master_row != 0xFFFF))
                    c = w->grid()->at(c->master_col, c->master_row);
                if (!c || c->known_mask == was[k]) continue;
                const std::uint8_t added = static_cast<std::uint8_t>(c->known_mask & ~was[k]);
                std::printf("    wk %u cell %zu (%d,%d) mask %u -> %u\n", w->week(), k,
                            cells[k].first, cells[k].second, static_cast<unsigned>(was[k]),
                            static_cast<unsigned>(c->known_mask));
                was[k] = c->known_mask;
                const auto& all = w->entities().all();
                for (std::size_t i = 0; i < all.size(); ++i) {
                    const Entity& e = all[i];
                    if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang > 3)
                        continue;
                    if ((added & (1u << static_cast<unsigned>(e.gang))) == 0) continue;
                    const int dx = std::abs(static_cast<int>(e.fine_col) - cells[k].first);
                    const int dy = std::abs(static_cast<int>(e.fine_row) - cells[k].second);
                    if (std::max(dx, dy) > 3) continue;
                    const auto* q = w->orders().queue(i);
                    const auto* o = q ? q->current() : nullptr;
                    std::printf("      g%d man %zu at (%u,%u) tag %u order %d ph %d dest (%u,%u)\n",
                                e.gang, i, static_cast<unsigned>(e.fine_col),
                                static_cast<unsigned>(e.fine_row),
                                static_cast<unsigned>(e.raw_tag),
                                o ? static_cast<int>(o->kind) : -1, o ? o->phase() : -1,
                                o ? o->dest_col : 0, o ? o->dest_row : 0);
                }
            }
        }
        std::printf("  seed %u end wk %u outcome %d cash %lld\n", seed, w->week(),
                    static_cast<int>(w->outcome()), static_cast<long long>(w->gangs()[human].cash));
    }
}

// Diagnostic (GOC_V5_DIAG=1): over eight generated cities, the week each rival first knows the
// idle human's HQ and front, and the week the run ends (outcome 9 = bankrupt, 8 = boss killed).
GOC_TEST(v5_diag_generated_human_known_census) {
    if (!v5_env("GOC_V5_DIAG")) {
        std::printf("  (skipped: set GOC_V5_DIAG=1 to run)\n");
        return;
    }
    for (const std::uint32_t seed :
         {20260715u, 424242u, 77714001u, 11u, 22u, 33u, 44u, 55u}) {
        auto w = v5_boot(seed);
        if (!w || !w->grid()) continue;
        std::size_t human = 0;
        for (std::size_t g = 0; g < w->gangs().size(); ++g)
            if (w->gangs()[g].human) human = g;
        const int hc = w->gangs()[human].hq_col, hr = w->gangs()[human].hq_row;
        const Cell* hq = w->grid()->at(static_cast<std::uint32_t>(hc), static_cast<std::uint32_t>(hr));
        if (!hq || !hq->premises) continue;
        const Cell* fr = w->grid()->at(hq->premises->tile_col, hq->premises->tile_row);
        std::array<int, 4> hq_wk{-1, -1, -1, -1}, fr_wk{-1, -1, -1, -1};
        int guard = 0;
        while (w->week() < 12 && w->outcome() == goc::core::Outcome::None && ++guard < 400000) {
            w->advance(0.25);
            for (int g = 0; g < 4; ++g) {
                if (g == static_cast<int>(human)) continue;
                if (hq_wk[static_cast<std::size_t>(g)] < 0 && hq->known_to(g))
                    hq_wk[static_cast<std::size_t>(g)] = static_cast<int>(w->week());
                if (fr && fr_wk[static_cast<std::size_t>(g)] < 0 && fr->known_to(g))
                    fr_wk[static_cast<std::size_t>(g)] = static_cast<int>(w->week());
            }
        }
        std::printf("  seed %u: HQ known wk g1 %d g2 %d g3 %d | front g1 %d g2 %d g3 %d | end wk %u outcome %d\n",
                    seed, hq_wk[1], hq_wk[2], hq_wk[3], fr_wk[1], fr_wk[2], fr_wk[3], w->week(),
                    static_cast<int>(w->outcome()));
    }
}

namespace {

std::optional<World> v5_scene1() {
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

int v5_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

std::size_t v5_unit(const World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang &&
            (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31))
            return i;
    }
    return SIZE_MAX;
}

const Cell* v5_master(const World& w, std::uint32_t c, std::uint32_t r) {
    const Cell* x = w.grid()->at(c, r);
    if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
        x = w.grid()->at(x->master_col, x->master_row);
    return x;
}

}  // namespace

// (a) 0x526570 (cell vt+0xB4, the racket setter the Extort exec 0x4DD9C0 calls at @0x4DDB2B /
// @0x4DDDC4) reveals the cell to its new owner (vt+0x94 on `this`) and nothing else. The
// block-centre reveal belongs to 0x525710's case 30 (@0x5260EA-0x526167: a class-30 command
// installed as the cell's OCCUPIER, vt+0xAC). A won Extort leaves the block's centre unknown.
GOC_TEST(v5_extort_win_reveals_only_the_shop_0x526570) {
    auto w = v5_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int human = v5_human(*w);
    const std::size_t u = v5_unit(*w, human);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& grid = const_cast<CityGrid&>(*w->grid());
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    // An unheld business master off its block's centre whose centre master is another
    // type 1..11 cell unknown to the human.
    Cell* c = nullptr;
    const Cell* centre = nullptr;
    int best = 1 << 30;
    for (Cell& x : grid.cells_mutable()) {
        if (!x.is_business() || x.master_col != 0xFFFF || x.master_row != 0xFFFF) continue;
        if (x.racket_gang >= 0 || x.runner_gang >= 0 || x.premises || x.known_to(human))
            continue;
        const Cell* bc = v5_master(*w, (x.fine_col / 5u) * 5u + 2u, (x.fine_row / 5u) * 5u + 2u);
        if (!bc || bc == &x || bc->type < 1 || bc->type > 11 || bc->known_to(human)) continue;
        const int d = std::max(std::abs(static_cast<int>(x.fine_col) - all[u].fine_col),
                               std::abs(static_cast<int>(x.fine_row) - all[u].fine_row));
        if (d < best) {
            best = d;
            c = &x;
            centre = bc;
        }
    }
    EXPECT(c != nullptr);
    if (!c) return;
    // A winnable roll: resistance(human) = (0 - 255 + 256) >> 1 = 0 < intimidation + 108.
    c->occ_hostility[static_cast<std::size_t>(human)] = 0;
    c->occ_fear[static_cast<std::size_t>(human)] = 255;
    all[u].fine_col = c->fine_col;
    all[u].fine_row = static_cast<std::uint16_t>(c->fine_row + 1);
    all[u].sub_x = 48;
    all[u].sub_y = 48;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.dest_col = c->fine_col;
    o.dest_row = c->fine_row;
    w->orders().assign(u, o);
    for (int slice = 0; slice < 60 && w->orders().queue(u)->has_current(); ++slice)
        w->debug_run_ticks(50);
    EXPECT_EQ(static_cast<int>(c->racket_gang), human);   // the Extort won
    EXPECT(c->known_to(human));                            // vt+0x94 on the shop
    EXPECT(!centre->known_to(human));                      // no block-centre reveal
}

namespace {

// One Explore order (kind 12) on block (bx, by) from the block's north street.
bool v5_run_scout(World& w, std::size_t unit, std::uint32_t bx, std::uint32_t by,
                  std::uint8_t stealth) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    all[unit].stealth = stealth;
    all[unit].fine_col = static_cast<std::uint16_t>(bx * 5 + 2);
    all[unit].fine_row = static_cast<std::uint16_t>(by * 5);
    all[unit].sub_x = 48;
    all[unit].sub_y = 48;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Explore;
    o.dest_col = static_cast<std::uint16_t>(bx * 5 + 2);
    o.dest_row = static_cast<std::uint16_t>(by * 5 + 2);
    w.orders().assign(unit, o);
    for (int slice = 0; slice < 160; ++slice) {
        w.debug_run_ticks(100);
        if (!w.orders().queue(unit)->has_current()) return true;
    }
    return false;
}

}  // namespace

// (b) 0x4C63E0 (called only from 0x4CE760 case 3) reveals a block-centre type-2 HQ when the
// walker's position IS the HQ's front cell (+0x56 / +0x58 == *a2, a2[1]) and prominence +
// skill > 60. The recode's walker stands at the cell he came to (the order's position). On a
// generated city a gang's office stands on its block's centre inside its front's ring, the
// front's master on the office's +0x56 / +0x58. A scout on the street beside the front, the
// office barred (the candidate fail flag, vt+0x8C |= 2), works a part cell of the front
// first: he names the front but not the office (the recode had widened the stand to
// Chebyshev <= 1 of the walker). With the office free he walks to its front cell (0x609F40's
// door) and names it (255 + 0 > 60).
GOC_TEST(v5_hq_spot_check_needs_the_front_cell_0x4C63E0) {
    auto w = v5_boot(20260715u);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int human = v5_human(*w);
    const std::size_t u = v5_unit(*w, human);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& grid = const_cast<CityGrid&>(*w->grid());
    const auto& rg = w->gangs()[static_cast<std::size_t>((human + 1) & 3)];
    Cell* hq = grid.at_mutable(static_cast<std::uint32_t>(rg.hq_col),
                               static_cast<std::uint32_t>(rg.hq_row));
    EXPECT(hq != nullptr && hq->type == 2 && hq->premises.has_value());
    if (!hq || hq->type != 2 || !hq->premises) return;
    EXPECT(!hq->known_to(human));
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), 255);
    const int tc = hq->premises->tile_col, tr = hq->premises->tile_row;
    const Cell* front = grid.at(static_cast<std::uint32_t>(tc), static_cast<std::uint32_t>(tr));
    EXPECT(front != nullptr && front->master_col == 0xFFFF && !front->known_to(human));
    if (!front) return;
    // A street cell S diagonal to the front cell with a part cell of the front orthogonal to
    // it: S's first ring (0x4D8950: the four orthogonal cells, then the corners) hits the part
    // before the front cell.
    int sc = -1, sr = -1;
    for (int dy = -1; dy <= 1 && sc < 0; dy += 2)
        for (int dx = -1; dx <= 1 && sc < 0; dx += 2) {
            const int x = tc + dx, y = tr + dy;
            const Cell* st = grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
            if (!st || st->type != 0) continue;
            const Cell* pa = grid.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(tr));
            const Cell* pb = grid.at(static_cast<std::uint32_t>(tc), static_cast<std::uint32_t>(y));
            const auto part = [&](const Cell* p) {
                return p && p->master_col == tc && p->master_row == tr;
            };
            if (part(pa) || part(pb)) {
                sc = x;
                sr = y;
            }
        }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const auto scout = [&]() {
        all[u].stealth = 0;
        all[u].fine_col = static_cast<std::uint16_t>(sc);
        all[u].fine_row = static_cast<std::uint16_t>(sr);
        all[u].sub_x = 48;
        all[u].sub_y = 48;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::Explore;
        o.dest_col = hq->fine_col;
        o.dest_row = hq->fine_row;
        w->orders().assign(u, o);
        for (int slice = 0; slice < 160; ++slice) {
            w->debug_run_ticks(100);
            if (!w->orders().queue(u)->has_current()) return true;
        }
        return false;
    };
    hq->order_flags |= 2;
    EXPECT(scout());
    std::printf("  office (%u,%u) front (%d,%d) scout from (%d,%d)\n",
                static_cast<unsigned>(hq->fine_col), static_cast<unsigned>(hq->fine_row), tc, tr,
                sc, sr);
    EXPECT(front->known_to(human));   // a part cell named the front
    EXPECT(!hq->known_to(human));     // ... and he never stood on the front cell
    hq->order_flags &= static_cast<std::uint16_t>(~2u);
    EXPECT(scout());
    EXPECT(hq->known_to(human));
}

// (c) 0x4D8EA0 case 0xC needs 0x408C33 = 0x609CF0 on the point: at a block centre
// (x % 5 == 2 && y % 5 == 2) only a type-2 office passes (tested at its +0x56 / +0x58
// front); any other centre returns 0, and every candidate's template must open a door
// onto a pedestrian street. So a scout working a block never walks to a one-cell
// building (a generated city's centre Lot) standing on the block's centre, and does not
// name it.
GOC_TEST(v5_scout_skips_a_non_office_block_centre_0x609CF0) {
    auto w = v5_boot(20260715u);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int human = v5_human(*w);
    const std::size_t u = v5_unit(*w, human);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const CityGrid& grid = *w->grid();
    const int hb = w->gangs()[static_cast<std::size_t>(human)].hq_col / 5;
    const int hr = w->gangs()[static_cast<std::size_t>(human)].hq_row / 5;
    const Cell* centre = nullptr;
    std::uint32_t cbx = 0, cby = 0;
    int best = 1 << 30;
    for (std::uint32_t by = 0; by < grid.height(); ++by)
        for (std::uint32_t bx = 0; bx < grid.width(); ++bx) {
            const Cell* c = grid.at(bx * 5 + 2, by * 5 + 2);
            if (!c || c->master_col != 0xFFFF || c->master_row != 0xFFFF) continue;
            if (c->type < 1 || c->type > 10 || c->type == 2) continue;
            if (c->known_to(human) || c->premises || c->works_state != 0) continue;
            bool alone = true;
            int others = 0;
            for (std::uint32_t y = by * 5; y < by * 5 + 5; ++y)
                for (std::uint32_t x = bx * 5; x < bx * 5 + 5; ++x) {
                    const Cell* p = grid.at(x, y);
                    if (!p || p == c) continue;
                    if (p->master_col == c->fine_col && p->master_row == c->fine_row)
                        alone = false;
                    if (p->master_col == 0xFFFF && p->type >= 1 && p->type <= 10 &&
                        !p->known_to(human))
                        ++others;
                }
            if (!alone || others == 0) continue;
            const int d = std::abs(static_cast<int>(bx) - hb) + std::abs(static_cast<int>(by) - hr);
            if (d < best) {
                best = d;
                centre = c;
                cbx = bx;
                cby = by;
            }
        }
    EXPECT(centre != nullptr);
    if (!centre) return;
    std::printf("  centre (%u,%u) type %d\n", static_cast<unsigned>(centre->fine_col),
                static_cast<unsigned>(centre->fine_row), static_cast<int>(centre->type));
    EXPECT(v5_run_scout(*w, u, cbx, cby, 0));
    EXPECT(!centre->known_to(human));
    int named = 0;
    for (std::uint32_t y = cby * 5; y < cby * 5 + 5; ++y)
        for (std::uint32_t x = cbx * 5; x < cbx * 5 + 5; ++x) {
            const Cell* p = grid.at(x, y);
            if (p && p != centre && p->master_col == 0xFFFF && p->known_to(human)) ++named;
        }
    EXPECT(named > 0);   // the order ran: the block's other buildings were named
}

// (d) 0x6761B0 L25-L33: the scout budget is 9 * max(1, (city+0x86E8 - 1000) /
// (8 * CrimeTime[12] + 1900)), and city+0x86E8 is the 12,000 order-time cap,
// not the week length. The batch is the same whatever the week's tick count.
GOC_TEST(v5_scout_budget_reads_the_order_cap_not_the_week_0x6761B0) {
    std::vector<int> totals;
    std::vector<std::vector<int>> areas;
    for (const std::uint32_t ticks : {12000u, 24000u, 48000u}) {
        auto w = v5_scene1();
        if (!w) { std::printf("  (skipped: no install)\n"); return; }
        w->set_ticks_per_week(ticks);
        w->advance(0.0);
        const auto orders = w->debug_plan_scouts(1, 15, 40);
        int total = 0;
        std::vector<int> a;
        for (const auto& o : orders) {
            a.push_back(o.area.count());
            total += o.area.count();
        }
        std::printf("  ticks %u: %zu orders, %d blocks\n", ticks, orders.size(), total);
        totals.push_back(total);
        areas.push_back(a);
    }
    if (totals.size() != 3) return;
    EXPECT(totals[0] <= 27);   // 9 * ((12000 - 1000) / (8 * 166 + 1900)) = 27 scouts
    EXPECT_EQ(totals[1], totals[0]);
    EXPECT_EQ(totals[2], totals[0]);
    EXPECT(areas[1] == areas[0]);
    EXPECT(areas[2] == areas[0]);
}
