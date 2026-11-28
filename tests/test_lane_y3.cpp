// (wave 39): NIBBLES-40 - the per-gang +0x40 nibbles of a cell (vt+0xA4 = 0x527980,
// vt+0xA0 = 0x527920), their writers and the four setup-cover planes that read them
// (0x5AB500).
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

#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/orders/orders.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/setup_cover.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool y3_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<std::vector<goc::data::Section>> y3_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

bool y3_load(World& w) {
    auto secs = y3_sections("Scene1");
    return secs && w.load(*secs) && w.grid() != nullptr;
}

// A free type-3/9 business master with a class-15 keeper: occupied, no gang host, no racket,
// open, not burning, nobody standing in it.
bool y3_free_keeper_shop(const World& w, const Cell& c) {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    if (c.type != 3 && c.type != 9) return false;
    if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0) return false;
    if (c.premises && c.premises->ill_type <= 14) return false;
    if (c.vacant || c.biz_kind == 0x8B) return false;
    for (const auto& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.on_map() && e.fine_col / 5 == c.fine_col / 5 &&
            e.fine_row / 5 == c.fine_row / 5)
            return false;
    return c.racket_gang < 0 && c.closed_weeks == 0 && c.works_state == 0 &&
           c.pending_disposal() == 0 && c.is_business();
}

std::size_t y3_hood(const World& w, int g) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == 29 && all[i].on_map())
            return i;
    return SIZE_MAX;
}

// The S41 template: park the man beside the shop and run his Extort to its end.
void y3_extort(World& w, std::size_t man, Cell& c) {
    auto* grid = const_cast<CityGrid*>(w.grid());
    auto& am = w.entities_mutable().all_mutable();
    bool parked = false;
    for (int r = 1; r <= 3 && !parked; ++r)
        for (int dy = -r; dy <= r && !parked; ++dy)
            for (int dx = -r; dx <= r && !parked; ++dx)
                if (std::max(std::abs(dx), std::abs(dy)) == r &&
                    w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    am[man].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                    am[man].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                    parked = true;
                }
    goc::core::Order o;
    o.kind = goc::core::OrderKind::ExtortBusiness;
    o.dest_col = c.fine_col;
    o.dest_row = c.fine_row;
    o.area.resize(static_cast<std::uint16_t>(grid->fine_width()),
                  static_cast<std::uint16_t>(grid->fine_height()));
    o.area.set(c.fine_col, c.fine_row);
    w.orders().clear(man);
    w.orders().assign(man, o);
    for (int t = 0; t < 3000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
}

}  // namespace

// 0x527980 stores min(v, 4) in gang g's nibble (+0x40 bits 8 + 4g .. 11 + 4g) and leaves the
// others; a gang outside 0..3 writes nothing. 0x527920 reads it back (0 outside 0..3). The
// store did not exist at d1090b4c.
GOC_TEST(y3_nibble_setter_caps_at_four) {
    Cell c;
    goc::core::set_gang_nibble(c, 1, 7);
    goc::core::set_gang_nibble(c, 3, 2);
    goc::core::set_gang_nibble(c, 5, 3);
    EXPECT_EQ(goc::core::gang_nibble(c, 0), 0);
    EXPECT_EQ(goc::core::gang_nibble(c, 1), 4);
    EXPECT_EQ(goc::core::gang_nibble(c, 2), 0);
    EXPECT_EQ(goc::core::gang_nibble(c, 3), 2);
    EXPECT_EQ(goc::core::gang_nibble(c, 4), 0);
    EXPECT_EQ(static_cast<int>(c.gang_nibbles), 0x2040);
    goc::core::set_gang_nibble(c, 1, 0);
    EXPECT_EQ(goc::core::gang_nibble(c, 1), 0);
    EXPECT_EQ(goc::core::gang_nibble(c, 3), 2);
}

// The stock scenes' cell packs (0x5243B0 bytes 3..4): every nibble of every type 1..10 cell
// is 0 (the census the pre-v92 load relies on).
GOC_TEST(y3_census_stock_nibbles) {
    if (!y3_install_present()) { std::printf("  (no install - skip)\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        auto secs = y3_sections("Scene" + std::to_string(n));
        if (!secs) continue;
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : *secs)
            if (s.id == 2) s2 = &s;
        if (!s2) continue;
        auto g = CityGrid::from_section2(s2->data);
        EXPECT(g.has_value());
        if (!g) continue;
        int marked = 0, cells = 0;
        for (const Cell& c : g->cells()) {
            if (c.type < 1 || c.type > 10) continue;
            ++cells;
            if (c.gang_nibbles != 0) ++marked;
        }
        std::printf("  Scene%d: %d of %d building cells carry a nibble\n", n, marked, cells);
        EXPECT_EQ(marked, 0);
    }
}

// 0x525710 L127-L131: any change of occupier (the null arm, a gang host's install, a keeper's
// install) writes vt+0xA4(g, 0) for every gang; 0x526570 L167 writes 0 for the racket's new
// owner. Red before Y3: the store did not exist.
GOC_TEST(y3_occupier_change_clears_the_nibbles) {
    if (!y3_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(y3_load(w));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (y3_free_keeper_shop(w, c)) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->gang_nibbles = 0x1221;
    goc::core::host_takes_racket(*grid, *shop, 2);   // 0x526570: the new owner's nibble only
    EXPECT_EQ(static_cast<int>(shop->gang_nibbles), 0x1021);
    goc::core::set_gang_host(*grid, *shop, 1);       // a gang host's install
    EXPECT_EQ(static_cast<int>(shop->gang_nibbles), 0);
    shop->gang_nibbles = 0x2222;
    goc::core::vacate_cell(*grid, *shop);            // the null arm
    EXPECT_EQ(static_cast<int>(shop->gang_nibbles), 0);
    shop->gang_nibbles = 0x0202;
    goc::core::keeper_install_clears_racket(*grid, *shop);   // a keeper's install
    EXPECT_EQ(static_cast<int>(shop->gang_nibbles), 0);
}

// 0x4DD9C0: the human's man refused (resistance >= skill + 108) marks the shop 1 when its
// nibble is 0 and keeps a mark already there; his win writes 0. An AI gang's refusal writes
// nothing. Red before Y3: no writer.
GOC_TEST(y3_human_extort_marks_refusals_and_clears_on_a_win) {
    if (!y3_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(y3_load(w));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    int human = -1;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].human) human = static_cast<int>(g);
    EXPECT(human >= 0);
    if (human < 0) return;
    const int ai = human == 1 ? 2 : 1;
    const std::size_t man = y3_hood(w, human), rival = y3_hood(w, ai);
    EXPECT(man != SIZE_MAX && rival != SIZE_MAX);
    if (man == SIZE_MAX || rival == SIZE_MAX) return;
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable())
        if (y3_free_keeper_shop(w, c)) {
            shops.push_back(&c);
            if (shops.size() == 3) break;
        }
    EXPECT_EQ(static_cast<int>(shops.size()), 3);
    if (shops.size() != 3) return;
    const auto hostile = [&](Cell& c, int g) {   // resistance 255: every roll refuses
        c.occ_hostility[g] = 255;
        c.occ_fear[g] = 0;
    };
    const auto meek = [&](Cell& c, int g) {      // resistance 0: every roll wins
        c.occ_hostility[g] = 0;
        c.occ_fear[g] = 255;
    };
    hostile(*shops[0], human);
    y3_extort(w, man, *shops[0]);
    const int refused = goc::core::gang_nibble(*shops[0], human);
    // A mark already there is kept (the write needs vt+0xA0(g) == 0).
    shops[1]->order_flags = 0;
    hostile(*shops[1], human);
    goc::core::set_gang_nibble(*shops[1], human, 3);
    y3_extort(w, man, *shops[1]);
    const int kept = goc::core::gang_nibble(*shops[1], human);
    // The win clears it.
    shops[1]->order_flags = 0;
    meek(*shops[1], human);
    y3_extort(w, man, *shops[1]);
    const int won = goc::core::gang_nibble(*shops[1], human);
    // An AI gang's refusal writes nothing.
    hostile(*shops[2], ai);
    y3_extort(w, rival, *shops[2]);
    std::printf("  human refused -> %d (flags %u), mark 3 kept -> %d, won -> %d (racket %d), "
                "AI refused -> nibble %d (flags %u)\n",
                refused, shops[0]->order_flags, kept, won, shops[1]->racket_gang,
                goc::core::gang_nibble(*shops[2], ai), shops[2]->order_flags);
    EXPECT_EQ(refused, 1);
    EXPECT_EQ(kept, 3);
    EXPECT_EQ(won, 0);
    EXPECT_EQ(static_cast<int>(shops[1]->racket_gang), human);
    EXPECT_EQ(static_cast<int>(shops[2]->order_flags & 4), 4);   // the roll ran
    EXPECT_EQ(static_cast<int>(shops[2]->gang_nibbles), 0);
}

// 0x5AB500's four planes on a keeper's shop the human does not know, holds nor protects:
// nibble 0 lights none; 1 lights Assault (+0x1BC) and Intimidate (+0x1CC) (`!= 0`); 2 lights
// Smash / Torch / Bomb (+0xEC) and Kill (+0x31C) too (`== 2`). The bit goes on the master and
// its footprint; the human's own front is never lit. Red before Y3: the planes did not exist
// (the pages lit known buildings / stage_cell_ok).
GOC_TEST(y3_planes_read_the_nibble) {
    if (!y3_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(y3_load(w));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    int human = -1;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].human) human = static_cast<int>(g);
    EXPECT(human >= 0);
    if (human < 0) return;
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (y3_free_keeper_shop(w, c) && !c.known_to(human) && c.occ_tip_marks == 0) {
            shop = &c;
            break;
        }
    EXPECT(shop != nullptr);
    if (!shop) return;
    const auto planes = [&]() {
        const goc::game::SetupSites s =
            goc::game::build_setup_sites(*grid, w.entities().all(), human, nullptr, nullptr);
        const int x = shop->fine_col, y = shop->fine_row;
        return std::array<int, 4>{s.smash.test(x, y) ? 1 : 0, s.assault.test(x, y) ? 1 : 0,
                                  s.intimidate.test(x, y) ? 1 : 0, s.kill.test(x, y) ? 1 : 0};
    };
    const auto p0 = planes();
    goc::core::set_gang_nibble(*shop, human, 1);
    const auto p1 = planes();
    goc::core::set_gang_nibble(*shop, human, 2);
    const auto p2 = planes();
    std::printf("  shop (%u,%u) type %u kind %u: smash/assault/intimidate/kill n0 %d%d%d%d, "
                "n1 %d%d%d%d, n2 %d%d%d%d\n",
                shop->fine_col, shop->fine_row, shop->type, shop->biz_kind, p0[0], p0[1], p0[2],
                p0[3], p1[0], p1[1], p1[2], p1[3], p2[0], p2[1], p2[2], p2[3]);
    EXPECT((p0 == std::array<int, 4>{0, 0, 0, 0}));
    EXPECT((p1 == std::array<int, 4>{0, 1, 1, 0}));
    EXPECT((p2 == std::array<int, 4>{1, 1, 1, 1}));
    // Every footprint part of the master carries the bit.
    const goc::game::SetupSites s =
        goc::game::build_setup_sites(*grid, w.entities().all(), human, nullptr, nullptr);
    for (const Cell& p : grid->cells())
        if (p.master_col == shop->fine_col && p.master_row == shop->fine_row)
            EXPECT(s.kill.test(p.fine_col, p.fine_row));
    // The human's own front is held (vt+0x5C): out of every plane, nibble or not.
    goc::core::set_gang_host(*grid, *shop, human);
    goc::core::set_gang_nibble(*shop, human, 2);
    const auto ph = planes();
    EXPECT((ph == std::array<int, 4>{0, 0, 0, 0}));
    // The page map (0x5B1D70 -> 0x5AB150).
    EXPECT(goc::game::target_page_plane(s, 0x1B) == &s.smash);
    EXPECT(goc::game::target_page_plane(s, 0x1C) == &s.smash);
    EXPECT(goc::game::target_page_plane(s, 0x19) == &s.smash);
    EXPECT(goc::game::target_page_plane(s, 0x18) == &s.assault);
    EXPECT(goc::game::target_page_plane(s, 0x13) == &s.intimidate);
    EXPECT(goc::game::target_page_plane(s, 0x1A) == &s.kill);
    EXPECT(goc::game::target_page_plane(s, 0x12) == nullptr);
}

// GOCS v92: the nibbles ride a sparse tail; a pre-v92 save keeps the scene's (all 0).
GOC_TEST(y3_save_keeps_the_nibbles_v92) {
    if (!y3_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(y3_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* a = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (y3_free_keeper_shop(w, c)) {
            a = &c;
            break;
        }
    EXPECT(a != nullptr);
    if (!a) return;
    a->gang_nibbles = 0x0412;
    const std::size_t ai = grid->cell_index_of(*a);
    const std::string path = (fs::temp_directory_path() / "y3_v92.gocs").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    {
        World w2;
        EXPECT(y3_load(w2));
        EXPECT(goc::core::load_world_state(w2, "Scene1", path));
        EXPECT_EQ(static_cast<int>(w2.grid()->cells()[ai].gang_nibbles), 0x0412);
    }
    {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        EXPECT(goctest::downgrade_gocs_image(b, 91));
        std::ofstream o(path, std::ios::binary);
        o.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    {
        World w3;
        EXPECT(y3_load(w3));
        EXPECT(goc::core::load_world_state(w3, "Scene1", path));
        EXPECT_EQ(static_cast<int>(w3.grid()->cells()[ai].gang_nibbles), 0);
    }
    fs::remove(path);
}
