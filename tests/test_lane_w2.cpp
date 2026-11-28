// (wave 37): FLAG-100's unported writers - the disposal bookings' own flag bits
// (0x686610 / 0x686740), the sale pass 0x6654C0 and the raze 0x557A40 -> 0x557AF0. The
// static reads are "W2".
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/fire/fire_system.h"
#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/orders/order_system.h"
#include "core/orders/orders.h"
#include "core/sim/world.h"
#include "core/rng/rng.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;

using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool w2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

// Loaded in place: the order system keeps references into its World, so a moved World
// (std::optional<World> by value) would leave them dangling.
bool w2_load(World& w) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

void w2_roll_weeks(World& w, int n) {
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

// A free civilian business master (a keeper, no gang, no racket, open, not burning).
Cell* w2_free_shop(CityGrid& grid, const Cell* skip = nullptr) {
    for (Cell& c : grid.cells_mutable()) {
        if (&c == skip) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0) continue;
        if (c.premises || c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0)
            continue;
        if ((c.order_flags & 0x100) == 0) continue;
        return &c;
    }
    return nullptr;
}

std::size_t w2_live_member(const World& w, int g, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

}  // namespace

// FLAG-100: the bookings' own writes. The Shut Down 0x686610 stores
// `flags & 0xFEFF | 0xC0` (the raze bit 0x80 and the window 0x40, operational 0x100 off);
// the Sell 0x686740 stores `flags & 0xFCBF | 0x240` (the sale bit 0x200 and 0x40). Before W2
// the recode kept a side byte and left the word alone.
GOC_TEST(w2_bookings_write_the_retail_flag_bits) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shut = w2_free_shop(*grid);
    Cell* sell = shut ? w2_free_shop(*grid, shut) : nullptr;
    EXPECT(shut != nullptr && sell != nullptr);
    if (!shut || !sell) return;
    goc::core::set_gang_host(*grid, *shut, 0);
    goc::core::set_gang_host(*grid, *sell, 0);
    const std::uint16_t f_shut = shut->order_flags, f_sell = sell->order_flags;
    EXPECT(w->book_shutdown(shut->fine_col, shut->fine_row, 0) == World::DisposalRefusal::Ok);
    EXPECT(w->book_sale(sell->fine_col, sell->fine_row, 0) == World::DisposalRefusal::Ok);
    std::printf("  shut 0x%03X -> 0x%03X, sell 0x%03X -> 0x%03X\n", f_shut, shut->order_flags,
                f_sell, sell->order_flags);
    EXPECT_EQ(static_cast<int>(shut->order_flags), (f_shut & 0xFEFF) | 0xC0);
    EXPECT_EQ(static_cast<int>(sell->order_flags), (f_sell & 0xFCBF) | 0x240);
    EXPECT_EQ(static_cast<int>(shut->pending_disposal()), 1);
    EXPECT_EQ(static_cast<int>(sell->pending_disposal()), 2);
}

// FLAG-100: the sale pass 0x6654C0 calls Gang_SellCell 0x6D8E60 with the occupier's
// command; 0x6D8E60 on a type-3 cell wants a class-28 occupier whose +0x74 is the seller
// (L81-L85). A business the gang hosts with no manager (class 30) is not sold: it stays the
// gang's, shut (0x40 set, 0x100 clear), and the rollover's mask 0x663A00 drops 0x200. Before W2
// the recode sold it.
GOC_TEST(w2_unmanned_business_is_not_sold_and_stays_shut) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    w->set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    EXPECT(shop != nullptr);
    if (!shop) return;
    goc::core::set_gang_host(*grid, *shop, 0);
    shop->runner_entity = 0;
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    EXPECT(w->book_sale(fc, fr, 0) == World::DisposalRefusal::Ok);
    const long long sales0 = w->telemetry().sales;
    w2_roll_weeks(*w, 1);
    w->debug_run_ticks(2);   // the new week's first order tick: the mask
    const Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    std::printf("  type %d host %d sales %lld flags 0x%03X\n", after->type, after->runner_gang,
                w->telemetry().sales - sales0, after->order_flags);
    EXPECT_EQ(static_cast<int>(after->type), 3);
    EXPECT_EQ(static_cast<int>(after->runner_gang), 0);
    EXPECT_EQ(w->telemetry().sales, sales0);
    EXPECT_EQ(static_cast<int>(after->order_flags & 0x340), 0x40);
}

// FLAG-100: a manned business sells (the class-28 occupier of 0x6D8E60).
GOC_TEST(w2_manned_business_sells_at_the_rollover) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    w->set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    const std::size_t man = w2_live_member(*w, 0, 29);
    EXPECT(shop != nullptr && man != SIZE_MAX);
    if (!shop || man == SIZE_MAX) return;
    goc::core::set_gang_host(*grid, *shop, 0);
    shop->runner_entity = static_cast<std::uint32_t>(man) + 1;   // 0x6D8E60 L81-L85
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    EXPECT(w->book_sale(fc, fr, 0) == World::DisposalRefusal::Ok);
    const long long sales0 = w->telemetry().sales;
    w2_roll_weeks(*w, 1);
    const Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    EXPECT_EQ(static_cast<int>(after->runner_gang), -1);
    EXPECT_EQ(w->telemetry().sales, sales0 + 1);
}

// FLAG-100: 0x557A40 razes any type 1..10 master with 0x80 through 0x557AF0, whose
// Lots take the master's occupier as owner (class 28 -> its command, class 30 -> itself, else
// none: L1009-L1022) - also when the booking gang lost the cell during the week. Each new Lot
// is stored with flags 0x100 (vt+0x8C(256), L1061 / L1096). Before W2 the recode dropped a
// booking whose cell had no gang left, and its Lots kept the old word.
GOC_TEST(w2_booked_raze_runs_without_an_owner) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    w->set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    EXPECT(shop != nullptr);
    if (!shop) return;
    goc::core::set_gang_host(*grid, *shop, 0);
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    EXPECT(w->book_shutdown(fc, fr, 0) == World::DisposalRefusal::Ok);
    goc::core::set_gang_host(*grid, *shop, -1);   // the gang loses it mid-week
    w2_roll_weeks(*w, 1);
    const Cell* after = w->grid()->at(fc, fr);
    EXPECT(after != nullptr);
    if (!after) return;
    std::printf("  type %d owner %d flags 0x%03X\n", after->type, after->runner_gang,
                after->order_flags);
    EXPECT_EQ(static_cast<int>(after->type), 1);
    EXPECT_EQ(static_cast<int>(after->runner_gang), -1);
    EXPECT_EQ(static_cast<int>(after->order_flags & 0x3C0), 0x100);
}

// Assets' business pass 0x4B5AF0 (0x4B3C50 L141). On the legal list a business whose
// last profit (+0x56, vt+0x154 = 0x626D90) is negative and that is open is closed through
// vt+0x120 = 0x627F10: flags &= ~0x100 and its class-28 manager goes back to his command
// (vt+0xAC(+0x74)); a profitable gang-hosted business (occupier = the command) lists an ORDER 2
// Run Business; a profitable closed one is reopened (vt+0x124 = 0x627F70) and listed. Before W2
// the recode had no such pass.
GOC_TEST(w2_assets_business_pass_closes_and_reopens) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    const int g = 1;
    Cell* losing = w2_free_shop(*grid);
    Cell* hosted = losing ? w2_free_shop(*grid, losing) : nullptr;
    const std::size_t man = w2_live_member(*w, g, 29);
    EXPECT(losing != nullptr && hosted != nullptr && man != SIZE_MAX);
    if (!losing || !hosted || man == SIZE_MAX) return;
    goc::core::set_gang_host(*grid, *losing, g);
    losing->runner_entity = static_cast<std::uint32_t>(man) + 1;
    losing->biz_profit = -5;
    goc::core::set_gang_host(*grid, *hosted, g);
    hosted->runner_entity = 0;
    hosted->biz_profit = 0;
    hosted->order_flags = static_cast<std::uint16_t>(hosted->order_flags & ~0x100u);
    const std::vector<std::uint32_t> run = w->ai_business_pass(static_cast<std::size_t>(g));
    const std::uint32_t hosted_site = static_cast<std::uint32_t>(hosted->fine_col) |
                                      (static_cast<std::uint32_t>(hosted->fine_row) << 16);
    const std::uint32_t losing_site = static_cast<std::uint32_t>(losing->fine_col) |
                                      (static_cast<std::uint32_t>(losing->fine_row) << 16);
    bool listed_hosted = false, listed_losing = false;
    for (const std::uint32_t s : run) {
        listed_hosted = listed_hosted || s == hosted_site;
        listed_losing = listed_losing || s == losing_site;
    }
    std::printf("  losing flags 0x%03X runner %u host %d; hosted flags 0x%03X listed %d\n",
                losing->order_flags, losing->runner_entity, losing->runner_gang,
                hosted->order_flags, listed_hosted ? 1 : 0);
    EXPECT_EQ(static_cast<int>(losing->order_flags & 0x100), 0);
    EXPECT_EQ(losing->runner_entity, 0u);
    EXPECT_EQ(static_cast<int>(losing->runner_gang), g);
    EXPECT(!listed_losing);
    EXPECT_EQ(static_cast<int>(hosted->order_flags & 0x100), 0x100);
    EXPECT(listed_hosted);
}

// (S41's leftover): a released class-28 man's vt+0x108 = 0x4D93F0 (vtable 0x77EF60)
// re-installs his command on the cell he occupies (vt+0xAC(his +0x74)): the gang keeps the
// business, hosted, and its block claim stands. Before W2 the recode tore the front off the
// gang with him (set_gang_host(-1), the claim stepped down).
GOC_TEST(w2_released_manager_leaves_the_cell_with_his_gang) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    std::size_t man = SIZE_MAX;   // a class-28 man (raw tag 28, not the class-31 lieutenant)
    for (std::size_t i = 0; i < w->entities().all().size() && man == SIZE_MAX; ++i) {
        const auto& p = w->entities().all()[i];
        if (p.kind == EntityKind::Person && p.alive && p.gang == 0 && p.raw_tag == 28 &&
            p.type_index != 31)
            man = i;
    }
    EXPECT(shop != nullptr && man != SIZE_MAX);
    if (!shop || man == SIZE_MAX) return;
    goc::core::set_gang_host(*grid, *shop, 0);
    shop->runner_entity = static_cast<std::uint32_t>(man) + 1;
    const auto* claims = grid->block_claims(shop->fine_col / 5u, shop->fine_row / 5u);
    const int claim0 = claims ? static_cast<int>((*claims)[0]) : -1;
    w->dismiss(man);
    const int claim1 = claims ? static_cast<int>((*claims)[0]) : -1;
    std::printf("  host %d runner %u claim %d -> %d\n", shop->runner_gang, shop->runner_entity,
                claim0, claim1);
    EXPECT_EQ(static_cast<int>(shop->runner_gang), 0);
    EXPECT_EQ(shop->runner_entity, 0u);
    EXPECT_EQ(claim1, claim0);
}


// 0x609CF0 refuses a cell whose flag word has 0x80 or 0x400 (vt+0x88 & 0x480). No code
// in the image sets 0x400; it can only arrive in a cell pack (0x5243B0). Before W2 the
// candidate test (and the raid's site test) read 0x80 alone.
GOC_TEST(w2_candidate_test_reads_flag_0x400) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    const std::size_t man = w2_live_member(*w, 0, 29);
    EXPECT(shop != nullptr && man != SIZE_MAX);
    if (!shop || man == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.area.resize(static_cast<std::uint16_t>(grid->width() * 5),
                  static_cast<std::uint16_t>(grid->height() * 5));
    o.area.set(shop->fine_col, shop->fine_row);
    const auto& e = w->entities().all()[man];
    EXPECT(w->orders().area_candidate(e, o, shop->fine_col, shop->fine_row));
    shop->order_flags = static_cast<std::uint16_t>(shop->order_flags | 0x400);
    EXPECT(!w->orders().area_candidate(e, o, shop->fine_col, shop->fine_row));
}

namespace {

goc::core::FireContext w2_fire_ctx(World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

// A warehouse anchor (type 6, its own master).
Cell* w2_warehouse(CityGrid& grid) {
    for (Cell& c : grid.cells_mutable())
        if (c.type == 6 && c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.works_weeks == 0)
            return &c;
    return nullptr;
}

}  // namespace

// W2 (item 6): the citygen's residential-strip builder 0x54C090 initialises each type-10 shop
// cell through 0x5A8AD0 (thunk 0x4024A0), which sets flag 0x100. Before W2 the generated
// cells carried no flag.
GOC_TEST(w2_citygen_type10_cells_carry_0x100) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = goc::data::EconomyTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    EXPECT(t.has_value());
    if (!t) return;
    std::vector<std::string> ver, hor;
    goc::core::CityGenParams p;
    p.seed = 7;
    p.width = 40;
    p.height = 32;
    auto r = goc::core::generate_city(p, *t, nullptr, nullptr, ver, hor, nullptr);
    EXPECT(r.has_value());
    if (!r) return;
    int n10 = 0, n_op = 0;
    for (const Cell& c : r->grid.cells())
        if (c.type == 10) {
            ++n10;
            if ((c.order_flags & 0x100) != 0) ++n_op;
        }
    std::printf("  type-10 cells %d, with 0x100 %d\n", n10, n_op);
    EXPECT(n10 > 0);
    EXPECT_EQ(n_op, n10);
}

// W2 (item 2): 0x527640's state-3 arm runs the master's vt+0xF0 (its tail vt+0xAC(0) reaches
// 0x526570's teardown, the racket owner's claim -1 @0x5265E4) before 0x557A40 razes the cell.
// The recode's ruins conversion dropped the racket without the claim step.
GOC_TEST(w2_burnt_racketed_shop_releases_its_racket_claim) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    w->set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* shop = w2_free_shop(*grid);
    EXPECT(shop != nullptr);
    if (!shop) return;
    shop->racket_gang = 2;
    shop->racket_level = 1;
    grid->step_block_claim(shop->fine_col, shop->fine_row, 2, +1);
    const auto* claims = grid->block_claims(shop->fine_col / 5u, shop->fine_row / 5u);
    const int claim0 = claims ? static_cast<int>((*claims)[2]) : -1;
    shop->works_state = 3;   // a bomb's damage, burning
    shop->works_weeks = 3;
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    w2_roll_weeks(*w, 1);
    const Cell* after = w->grid()->at(fc, fr);
    const int claim1 = claims ? static_cast<int>((*claims)[2]) : -1;
    std::printf("  type %d racket %d claim %d -> %d flags 0x%03X\n", after->type,
                after->racket_gang, claim0, claim1, after->order_flags);
    EXPECT_EQ(static_cast<int>(after->type), 1);
    EXPECT_EQ(claim1, claim0 - 1);
    EXPECT_EQ(static_cast<int>(after->order_flags & 0x100), 0x100);
}

// W2 (item 1e): the civilian warehouse's weekly is the base 0x527640, whose +0x35 stanza counts
// the works down and clears the state at 0. Before W2 its count never moved.
GOC_TEST(w2_civilian_warehouse_counts_its_works_down) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    w->set_ticks_per_week(200);
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = w2_warehouse(*grid);
    EXPECT(wh != nullptr);
    if (!wh) return;
    goc::core::set_gang_host(*grid, *wh, -1);
    wh->runner_entity = 0;
    wh->works_state = 1;
    wh->works_weeks = 2;
    w2_roll_weeks(*w, 2);
    std::printf("  weeks %d state %d\n", wh->works_weeks, wh->works_state);
    EXPECT_EQ(static_cast<int>(wh->works_weeks), 0);
    EXPECT_EQ(static_cast<int>(wh->works_state), 0);
}

// W2 (item 1e): the warehouse twin 0x52D0B0 (vt+0x84 of the struck type-6 cell): a molotov sets
// state 2, flags & 0xFEFF | 0x40, and weeks = 0 + (63 * r10 * 2 + skill) / 630 + 1 for an occupier
// that is not class 30 (no draw). Before W2 a warehouse took no damage.
GOC_TEST(w2_warehouse_damage_twin) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    Cell* wh = w2_warehouse(*grid);
    EXPECT(wh != nullptr);
    if (!wh) return;
    goc::core::set_gang_host(*grid, *wh, -1);
    wh->runner_entity = 0;
    wh->order_flags = 0x100;
    goc::core::FireContext fc = w2_fire_ctx(*w);
    goc::core::DefaultRng rng(99);
    w->fire().cell_violence_event(fc, wh->fine_col, wh->fine_row, /*molotov*/ 2, 0, rng);
    std::printf("  state %d weeks %d flags 0x%03X pool %u\n", wh->works_state, wh->works_weeks,
                wh->order_flags, wh->works_pool);
    EXPECT_EQ(static_cast<int>(wh->works_state), 2);
    EXPECT_EQ(static_cast<int>(wh->order_flags & 0x140), 0x40);
    EXPECT(wh->works_weeks >= 1);
}

// W2 (item 1d): 0x41E260's spill test on the warehouse list +0x23C wants flags & 0x100, works
// state 0 and an occupier that is not class 30. A warehouse the gang hosts with no man
// stationed takes no spill; a manned one does. Before W2 every gang-run type-6 cell took it.
GOC_TEST(w2_warehouse_spill_needs_a_stationed_occupier) {
    if (!w2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World wv;
    const bool loaded = w2_load(wv);
    EXPECT(loaded);
    World* w = &wv;
    if (!loaded || !w->grid()) return;
    auto* grid = const_cast<CityGrid*>(w->grid());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    const int g = 3;
    for (Cell& c : grid->cells_mutable())   // the gang runs no outlet but the warehouse
        if (c.runner_gang == g) goc::core::set_gang_host(*grid, c, -1);
    Cell* wh = w2_warehouse(*grid);
    const std::size_t man = w2_live_member(*w, g, 29);
    EXPECT(wh != nullptr && man != SIZE_MAX);
    if (!wh || man == SIZE_MAX) return;
    goc::core::set_gang_host(*grid, *wh, g);
    wh->order_flags = 0x100;
    wh->works_state = 0;
    wh->runner_entity = 0;   // hosted by the command (class 30)
    const std::int32_t stock0 = wh->biz_stock_liquor;
    gangs[g].depot.fresh[0] = 2000000;
    goc::core::weekly_depot_pass(gangs, grid, w->econ_state(), nullptr);
    const std::int32_t hosted = wh->biz_stock_liquor - stock0;
    wh->runner_entity = static_cast<std::uint32_t>(man) + 1;   // a stationed man
    gangs[g].depot.fresh[0] = 2000000;
    const std::int32_t stock1 = wh->biz_stock_liquor;
    goc::core::weekly_depot_pass(gangs, grid, w->econ_state(), nullptr);
    const std::int32_t manned = wh->biz_stock_liquor - stock1;
    std::printf("  spill into the hosted warehouse %d, the manned one %d\n", hosted, manned);
    EXPECT_EQ(hosted, 0);
    EXPECT(manned > 0);
}
