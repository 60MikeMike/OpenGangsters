// (wave 37): the leftovers - the building panel's widget 100 as retail's
// Commence / Cease Trading (0x686300), the vacant flag (+0x28 bit 4), the ruins conversion
// and the church / orphanage damage twin 0x525570. The static reads are
// "W6".
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <algorithm>
#include <cstdlib>

#include "core/fire/fire_system.h"
#include "core/map/city_grid.h"
#include "core/map/gang_host.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/command_log.h"
#include "game/sim_commands.h"
#include "test_framework.h"

namespace fs = std::filesystem;

using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::World;
using goc::game::CmdId;
using goc::game::CommandLog;
using goc::game::CommandRecord;
using goc::game::SimCommands;

namespace {

bool w6_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

// Loaded in place: the order system keeps references into its World.
bool w6_load(World& w, const char* scene = "Scene1") {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"),
                    std::ios::binary);
    if (!f) return false;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return w.load(secs);
}

Cell* w6_first_business_master(World& w) {
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return nullptr;
    for (Cell& c : grid->cells_mutable())
        if ((c.type == 3 || c.type == 9) && c.master_col == 0xFFFF && c.master_row == 0xFFFF)
            return &c;
    return nullptr;
}

// A free civilian business master (a keeper, no gang, no racket, open, not burning).
Cell* w6_free_shop(CityGrid& grid, const Cell* skip = nullptr) {
    for (Cell& c : grid.cells_mutable()) {
        if (&c == skip) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || !c.is_business() || c.biz_kind == 0x80) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.occupied == 0 || c.vacant) continue;
        if (c.premises || c.racket_gang >= 0 || c.closed_weeks != 0 || c.works_state != 0)
            continue;
        return &c;
    }
    return nullptr;
}

std::size_t w6_live_member(const World& w, int g, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}

bool w6_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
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

void w6_run_order(World& w, std::size_t ent, const goc::core::Order& o, int max_ticks = 3000) {
    w.orders().clear(ent);
    w.orders().assign(ent, o);
    for (int t = 0; t < max_ticks && w.orders().queue(ent)->has_current(); ++t)
        w.debug_run_ticks(1);
}

void w6_roll_weeks(World& w, int n) {
    w.set_ticks_per_week(200);
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

goc::core::FireContext w6_fire_ctx(World& w) {
    goc::core::FireContext fc;
    fc.grid = const_cast<CityGrid*>(w.grid());
    fc.entities = &const_cast<goc::core::EntityStore&>(w.entities());
    fc.econ = const_cast<goc::data::EconState*>(w.econ_state());
    fc.economy = w.economy();
    fc.justice = &w.justice();
    return fc;
}

// A church / orphanage master (type 7, 0x55EBD0 != 0) nobody runs.
Cell* w6_church(CityGrid& grid) {
    for (Cell& c : grid.cells_mutable())
        if (c.type == 7 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
            grid.charity_subkind(c.fine_col, c.fine_row) > 0 && c.runner_gang < 0 &&
            c.works_weeks == 0)
            return &c;
    return nullptr;
}

}  // namespace

// Widget 100 (0x6B3DE0 case 'd' -> 0x407112(x, y, on) -> 0x686300): on stores `flags | 0x100`,
// off `flags & 0xFEFF | 0x40`; no racket or occupier write. A secondary cell resolves to its
// master.
GOC_TEST(w6_set_trading_writes_0x686300s_bits) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    Cell* m = w6_first_business_master(w);
    EXPECT(m != nullptr);
    if (!m) return;
    m->order_flags = 0x100;
    m->racket_gang = 1;
    const std::int8_t host = m->runner_gang;
    EXPECT(w.set_trading(m->fine_col, m->fine_row, false));
    EXPECT_EQ(static_cast<int>(m->order_flags), 0x40);
    EXPECT_EQ(static_cast<int>(m->racket_gang), 1);
    EXPECT_EQ(static_cast<int>(m->runner_gang), static_cast<int>(host));
    EXPECT(w.set_trading(m->fine_col, m->fine_row, true));
    EXPECT_EQ(static_cast<int>(m->order_flags), 0x140);   // on does not clear 0x40
    EXPECT(!w.set_trading(0xFFFFu, 0xFFFFu, false));
}

// The command log: id 36 carries CellToggleCmd {fc, fr, on}; a log written before it (id 36
// with a CellCmd, the old DropProtection) replays as the off arm.
GOC_TEST(w6_old_cell_record_36_replays_as_cease_trading) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    Cell* m = w6_first_business_master(w);
    EXPECT(m != nullptr);
    if (!m) return;
    m->order_flags = 0x100;
    SimCommands sc(w);
    CommandRecord old;
    old.id = CmdId::SetTrading;
    old.payload = goc::game::CellCmd{m->fine_col, m->fine_row};
    EXPECT(goc::game::apply_record(sc, old).ok);
    EXPECT_EQ(static_cast<int>(m->order_flags), 0x40);
    // The new payload, through the file round trip.
    CommandLog log;
    sc.set_log(&log);
    EXPECT(sc.set_trading({m->fine_col, m->fine_row, true}).ok);
    sc.set_log(nullptr);
    EXPECT_EQ(static_cast<int>(m->order_flags), 0x140);
    const std::vector<std::uint8_t> bytes = goc::game::serialize(log);
    CommandLog back;
    EXPECT(goc::game::deserialize(std::span<const std::uint8_t>(bytes), back));
    EXPECT_EQ(back.records().size(), static_cast<std::size_t>(1));
    if (back.records().size() != 1) return;
    EXPECT(back.records()[0].id == CmdId::SetTrading);
    const auto* t = std::get_if<goc::game::CellToggleCmd>(&back.records()[0].payload);
    EXPECT(t != nullptr);
    if (t) EXPECT(t->on && t->fc == m->fine_col && t->fr == m->fine_row);
    m->order_flags = 0x40;
    EXPECT(goc::game::apply_record(sc, back.records()[0]).ok);
    EXPECT_EQ(static_cast<int>(m->order_flags), 0x140);
}

// The stock scenes' vacant flags (pack byte 0 bit 4, 0x5243B0), per type: masters only. Pinned:
// every stock Lot carries it, no other master and no part does.
GOC_TEST(w6_census_stock_vacant_flags) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    for (int n = 1; n <= 10; ++n) {
        const fs::path p = fs::path(GOC_GAME_ROOT) / "Scenarios" / ("Scene" + std::to_string(n) + ".dat");
        std::ifstream f(p, std::ios::binary);
        if (!f) continue;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : secs)
            if (s.id == 2) s2 = &s;
        if (!s2) continue;
        auto g = CityGrid::from_section2(s2->data);
        EXPECT(g.has_value());
        if (!g) continue;
        int tot[12] = {}, vac[12] = {}, parts_vac = 0;
        for (const Cell& c : g->cells()) {
            if (c.type < 1 || c.type > 10) continue;
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) {
                if (c.vacant) ++parts_vac;
                continue;
            }
            ++tot[c.type];
            if (c.vacant) ++vac[c.type];
        }
        std::printf("  Scene%d:", n);
        for (int t = 1; t <= 10; ++t)
            if (tot[t]) std::printf(" t%d %d/%d", t, vac[t], tot[t]);
        std::printf(" parts %d\n", parts_vac);
        // Every stock Lot carries it; no other master and no part does.
        EXPECT(tot[1] > 0 && vac[1] == tot[1]);
        for (int t = 2; t <= 10; ++t) EXPECT_EQ(vac[t], 0);
        EXPECT_EQ(parts_vac, 0);
    }
}

// SHOP-VACATE (W6): the vacant flag's writers. 0x525710's null arm stores vt+0xD8(1)
// (vacate_cell); an install's tail stores vt+0xD8(0) (set_gang_host, a keeper install), which
// 0x5274F0 forces to 1 on a type-1 Lot; the money tick 0x626DC0 stores 1 on a negative till
// and leaves the keeper in place.
GOC_TEST(w6_vacant_flag_writers) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* shop = w6_free_shop(*grid);
    EXPECT(shop != nullptr);
    if (!shop) return;
    goc::core::vacate_cell(*grid, *shop);
    EXPECT(shop->vacant);
    goc::core::set_gang_host(*grid, *shop, 1);
    EXPECT(!shop->vacant);
    goc::core::set_gang_host(*grid, *shop, -1);
    goc::core::vacate_cell(*grid, *shop);
    goc::core::keeper_install_clears_racket(*grid, *shop);
    EXPECT(!shop->vacant);
    Cell* lot = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.type == 1 && c.runner_gang < 0) {
            lot = &c;
            break;
        }
    EXPECT(lot != nullptr);
    if (lot) {
        goc::core::set_gang_host(*grid, *lot, 2);
        EXPECT(lot->vacant);   // 0x5274F0: a Lot stays vacant
        goc::core::set_gang_host(*grid, *lot, -1);
    }
    // The money tick: a civilian till below 0 closes the shop 8 weeks and marks it vacant.
    Cell* broke = w6_free_shop(*grid, shop);
    EXPECT(broke != nullptr);
    if (!broke) return;
    broke->biz_till = -1000000;
    w6_roll_weeks(w, 1);
    std::printf("  broke shop: closed %d vacant %d occupied %d\n", broke->closed_weeks,
                broke->vacant ? 1 : 0, broke->occupied);
    EXPECT(broke->vacant);
    EXPECT(broke->occupied != 0);   // the keeper stays
}

// SHOP-VACATE (W6): 0x4CC8F0's vacant arm (L310-L318). A Buy on a vacant shop razes it through
// 0x557AF0 and the buyer's command takes the Lot at the master's position; the shop's closure
// is not the test (the flag outlasts it). Before W6 the recode's stand-in was closed_weeks: a
// shop whose 4-week closure had run out was bought whole with the man stationed.
GOC_TEST(w6_vacant_shop_buy_razes_to_an_owned_lot) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* shop = w6_free_shop(*grid);
    std::size_t man = SIZE_MAX;
    for (int tag : {29, 28, 27, 26, 31}) {
        for (int gg = 0; gg < 4 && man == SIZE_MAX; ++gg) man = w6_live_member(w, gg, tag);
        if (man != SIZE_MAX) break;
    }
    EXPECT(shop != nullptr && man != SIZE_MAX);
    if (!shop || man == SIZE_MAX) return;
    const int g = w.entities().all()[man].gang;
    goc::core::vacate_cell(*grid, *shop);   // the keeper blasted (0x524820 -> 0x5A3830)
    shop->closed_weeks = 0;                 // the closure has run out
    const std::uint16_t fc = shop->fine_col, fr = shop->fine_row;
    w.debug_set_gang_cash(static_cast<std::size_t>(g), 50000);
    EXPECT(w6_park_near(w, man, fc, fr));
    goc::core::Order buy;
    buy.kind = goc::core::OrderKind::BuyPremises;
    buy.dest_col = fc;
    buy.dest_row = fr;
    buy.money = 800;
    w6_run_order(w, man, buy);
    // HUMAN-BUY-SETTLE: the vacant stand's record waits on the +0x258 book until the
    // rollover's 0x49B700 case 6 (@0x49B8B5) settles it through 0x4CC8F0's vacant arm.
    w.debug_settle_week_buys();
    std::printf("  buyer %zu gang %d\n", man, g);
    const Cell* m = grid->at(fc, fr);
    std::printf("  after the buy: type %d gang %d runner %u vacant %d closed %d\n", m->type,
                m->runner_gang, m->runner_entity, m->vacant ? 1 : 0, m->closed_weeks);
    EXPECT_EQ(static_cast<int>(m->type), 1);
    EXPECT_EQ(static_cast<int>(m->runner_gang), g);
    EXPECT_EQ(m->runner_entity, 0u);
    EXPECT(m->vacant);
    EXPECT_EQ(static_cast<int>(m->closed_weeks), 4);
}

// SHOP-VACATE (W6): the quotes. 0x52C8D0 / 0x55EBF0 take their vacant form, 0x626CA0 quotes q
// on a vacant cell and 6q / 5 otherwise; the wealth rating 0x6DD2A0 adds them.
GOC_TEST(w6_vacant_quotes_in_the_wealth_rating) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    const int g = 2;
    for (Cell& c : grid->cells_mutable())   // the gang lists nothing but our cell
        if (c.runner_gang == g) goc::core::set_gang_host(*grid, c, -1);
    Cell* wh = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.type == 6 && c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            wh = &c;
            break;
        }
    EXPECT(wh != nullptr);
    if (!wh) return;
    goc::core::set_gang_host(*grid, *wh, g);
    wh->works_state = 0;
    wh->closed_weeks = 0;
    wh->order_flags = 0x100;
    const std::int64_t base = w.gang_wealth_rating(static_cast<std::size_t>(g));
    wh->vacant = true;
    const std::int64_t vac = w.gang_wealth_rating(static_cast<std::size_t>(g));
    const int lv = wh->land_value;
    const int q0 = goc::core::Economy::quote_premises(lv, false);
    const int q1 = goc::core::Economy::quote_premises(lv, true);
    std::printf("  warehouse quote %d -> vacant %d\n", q0, q1);
    EXPECT_EQ(vac - base, static_cast<std::int64_t>(q1 - q0));
}

// GOCS v89: the vacant flag round-trips; a pre-v89 image derives it (Lots and occupier-less
// masters; the rest keep the scene's bit).
GOC_TEST(w6_save_keeps_the_vacant_flag_v89) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* broke = w6_free_shop(*grid);   // the money tick's mark: a keeper and the flag
    Cell* empty = w6_free_shop(*grid, broke);
    EXPECT(broke && empty);
    if (!broke || !empty) return;
    broke->vacant = true;
    goc::core::vacate_cell(*grid, *empty);
    const std::size_t bi = grid->cell_index_of(*broke), ei = grid->cell_index_of(*empty);
    const std::string path = (fs::temp_directory_path() / "w6_v89.gocs").string();
    EXPECT(goc::core::save_world_state(w, "Scene1", path));
    {
        World w2;
        EXPECT(w6_load(w2));
        EXPECT(goc::core::load_world_state(w2, "Scene1", path));
        EXPECT(w2.grid()->cells()[bi].vacant);
        EXPECT(w2.grid()->cells()[ei].vacant);
    }
    {
        std::ifstream in(path, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        in.close();
        EXPECT(goctest::downgrade_gocs_image(b, 86));
        std::ofstream o(path, std::ios::binary);
        o.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    {
        World w3;
        EXPECT(w6_load(w3));
        EXPECT(goc::core::load_world_state(w3, "Scene1", path));
        EXPECT(!w3.grid()->cells()[bi].vacant);   // a keeper's shop: not recoverable
        EXPECT(w3.grid()->cells()[ei].vacant);    // no occupier: the null arm's mark
    }
    fs::remove(path);
}

// Ruins (W6): 0x527640's state-3 arm on a civilian master tears it down (vt+0xF0 -> the null
// arm: every gang's known bit clears) and sets 0x80; 0x557A40 razes it after the weekly. Each
// new Lot is a copy of the old cell at its slot (0x527A40): the master's Lot keeps its own
// burn state and the count after this week's decrement; a part's Lot keeps its own state (none)
// and takes the master's count. Before W6 every Lot took the master's burn state and the
// master's knowledge survived.
GOC_TEST(w6_ruins_lots_copy_their_own_cell) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* m = nullptr;
    Cell* part = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || c.runner_gang >= 0 || c.premises || c.works_weeks != 0) continue;
        const std::size_t blk = grid->cell_index_of(c) / 25;
        for (int sub = 0; sub < 25; ++sub) {
            Cell& p = grid->cell_at_slot(blk, sub);
            if (&p != &c && p.master_col == c.fine_col && p.master_row == c.fine_row) {
                part = &p;
                break;
            }
        }
        if (part) {
            m = &c;
            break;
        }
    }
    EXPECT(m != nullptr && part != nullptr);
    if (!m || !part) return;
    m->works_state = 3;
    m->works_weeks = 4;
    m->works_marked = true;
    m->known_mask = 0x3;
    m->occupied = 1;   // its keeper (already 1 at load): 0x525710's null arm runs
    const std::uint16_t mc = m->fine_col, mr = m->fine_row;
    const std::uint16_t pc = part->fine_col, pr = part->fine_row;
    w6_roll_weeks(w, 1);
    const Cell* lm = grid->at(mc, mr);
    const Cell* lp = grid->at(pc, pr);
    std::printf("  master lot: type %d state %d weeks %d known %u vacant %d; part lot: type %d "
                "state %d weeks %d\n",
                lm->type, lm->works_state, lm->works_weeks, lm->known_mask, lm->vacant ? 1 : 0,
                lp->type, lp->works_state, lp->works_weeks);
    EXPECT_EQ(static_cast<int>(lm->type), 1);
    EXPECT_EQ(static_cast<int>(lp->type), 1);
    EXPECT_EQ(static_cast<int>(lm->works_state), 3);
    EXPECT_EQ(static_cast<int>(lm->works_weeks), 3);   // 4, less this week's decrement
    EXPECT_EQ(static_cast<int>(lp->works_state), 0);
    EXPECT_EQ(static_cast<int>(lp->works_weeks), 3);   // vt+0xC4(master vt+0xC0)
    EXPECT_EQ(static_cast<int>(lm->known_mask), 0);    // 0x525710's vt+0x9C
    EXPECT(lm->vacant && lp->vacant);
    EXPECT_EQ(static_cast<int>(lm->order_flags), 0x100);
}

// The church / orphanage base twin 0x525570 (W6): no draw for an occupier that is not class 30:
// weeks = count + (skill + 630 * m) / 630 + 1 capped 5, the state never lowered, the flag word
// `& ~0x100 | 0x40`. Before W6 the strike left a church untouched.
GOC_TEST(w6_church_damage_twin_0x525570) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    auto* grid = const_cast<CityGrid*>(w.grid());
    if (!grid) return;
    Cell* ch = w6_church(*grid);
    EXPECT(ch != nullptr);
    if (!ch) return;
    ch->order_flags = 0x100;
    goc::core::FireContext fc = w6_fire_ctx(w);
    goc::core::DefaultRng rng(7);
    w.fire().cell_violence_event(fc, ch->fine_col, ch->fine_row, /*molotov*/ 2, 0, rng);
    std::printf("  molotov: state %d weeks %d flags 0x%03X\n", ch->works_state, ch->works_weeks,
                ch->order_flags);
    EXPECT_EQ(static_cast<int>(ch->works_state), 2);
    EXPECT_EQ(static_cast<int>(ch->works_weeks), 3);   // 0 + (32 + 1260) / 630 + 1
    EXPECT_EQ(static_cast<int>(ch->order_flags & 0x140), 0x40);
    w.fire().cell_violence_event(fc, ch->fine_col, ch->fine_row, /*torch*/ 3, 0, rng);
    EXPECT_EQ(static_cast<int>(ch->works_state), 2);   // a torch does not lower it
    EXPECT_EQ(static_cast<int>(ch->works_weeks), 5);   // 3 + 1 + 1
    w.fire().cell_violence_event(fc, ch->fine_col, ch->fine_row, /*bomb*/ 1, 0, rng);
    EXPECT_EQ(static_cast<int>(ch->works_state), 3);
    EXPECT_EQ(static_cast<int>(ch->works_weeks), 5);   // capped
}

// A charity's body is the Lot pack and three dwords (0x55E810: +0x44, +0x48, +0x4C); +0x44 is
// the subkind 0x55EBD0 returns (0 soup kitchen, 1 church, 2 orphanage). The loader reads it
// (W6); before, every stock charity (all single cells) classified as a soup kitchen.
GOC_TEST(w6_scene1_charities_read_their_subkind) {
    if (!w6_install_present()) { std::printf("  (no install - skip)\n"); return; }
    World w;
    EXPECT(w6_load(w));
    const CityGrid* grid = w.grid();
    if (!grid) return;
    int n[3] = {}, other = 0;
    for (const Cell& c : grid->cells()) {
        if (c.type != 7) continue;
        const int k = grid->charity_subkind(c.fine_col, c.fine_row);
        if (k >= 0 && k <= 2)
            ++n[k];
        else
            ++other;
    }
    std::printf("  Scene1 charities: kitchen %d church %d orphanage %d other %d\n", n[0], n[1],
                n[2], other);
    EXPECT(n[1] + n[2] > 0);
    EXPECT_EQ(other, 0);
}
