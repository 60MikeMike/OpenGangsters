//  area bound-box orders.
// The 16-byte order-target bitmap (0x411C90 family), the 0x5B8DC0 one-point
// record for orders issued without a picked area, the per-kind candidate
// test 0x4D8EA0, the nearest-candidate ring 0x4D8950, the Extort cell-area
// machine 0x4D0B10 (the CrimeTime[0x12] = game+0x1938 dwell), the Patrol
// random area point 0x4D9280, and the GOCS v40 (b) ladder.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderArea;
using goc::core::OrderKind;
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

std::vector<char> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

std::size_t spawn(goc::core::World& w, int gang, int c, int r) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity e;
    e.id = 0xEE200000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    e.intimidation = 255;   // every roll lands (resistance < 255 + 108)
    bool ok = false;
    for (int rad = 0; rad <= 10 && !ok; ++rad)
        for (int dy = -rad; dy <= rad && !ok; ++dy)
            for (int dx = -rad; dx <= rad && !ok; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    ok = true;
                }
            }
    if (!ok) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

// Free (unracketed, not gang-run) type-3/9 master business cells, nearest
// first from (c,r) — the Extort candidates of a fresh scene.
std::vector<const Cell*> free_shops(const goc::core::World& w, int c, int r,
                                    std::size_t n) {
    std::vector<const Cell*> out;
    if (!w.grid()) return out;
    for (const Cell& x : w.grid()->cells())
        if ((x.type == 3 || x.type == 9) && x.master_col == 0xFFFF &&
            x.master_row == 0xFFFF && x.racket_gang < 0 && x.runner_gang < 0)
            out.push_back(&x);
    std::sort(out.begin(), out.end(), [&](const Cell* a, const Cell* b) {
        const int da = std::max(std::abs(a->fine_col - c), std::abs(a->fine_row - r));
        const int db = std::max(std::abs(b->fine_col - c), std::abs(b->fine_row - r));
        return da < db;
    });
    if (out.size() > n) out.resize(n);
    return out;
}

}  // namespace

// 0x411C90: bytes = ((w*h - 1) >> 3) + 1; bit index w*y + x, MSB-first
// (128 >> (i & 7)); an Extort record carries 200x160 = 4000 B.
GOC_TEST(sweep17_order_area_bitmap_contract) {
    OrderArea a;
    a.resize(200, 160);
    EXPECT_EQ(a.bits.size(), 4000u);
    OrderArea b;
    b.resize(40, 32);
    EXPECT_EQ(b.bits.size(), 160u);
    EXPECT_EQ(b.count(), 0);
    b.set(3, 0);
    EXPECT_EQ(static_cast<int>(b.bits[0]), 0x10);   // 128 >> 3
    b.set(1, 1);                                     // i = 41 -> byte 5, 0x40
    EXPECT_EQ(static_cast<int>(b.bits[5]), 0x40);
    EXPECT(b.test(3, 0) && b.test(1, 1) && !b.test(0, 0));
    EXPECT(!b.test(40, 0) && !b.test(-1, 0));       // bounds-checked
    b.set(99, 99);                                   // 0x411E80 rejects
    EXPECT_EQ(b.count(), 2);
}

// The 0x5B8DC0 one-point record: block kinds reduce the destination to its
// block (40x32), Extort keeps the raw cell (200x160).
GOC_TEST(sweep17_seed_area_block_and_cell_modes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_tick_orders();
    Order ex;
    ex.kind = OrderKind::ExtortBusiness;
    ex.dest_col = 57;
    ex.dest_row = 33;
    w->orders().seed_area(ex);
    EXPECT_EQ(static_cast<int>(ex.area.w), static_cast<int>(w->grid()->width() * 5));
    EXPECT(ex.area.test(57, 33));
    EXPECT_EQ(ex.area.count(), 1);
    Order co;
    co.kind = OrderKind::Patrol;
    co.dest_col = 57;
    co.dest_row = 33;
    w->orders().seed_area(co);
    EXPECT_EQ(static_cast<int>(co.area.w), static_cast<int>(w->grid()->width()));
    EXPECT(co.area.test(11, 6));
    EXPECT_EQ(co.area.count(), 1);
    Order kill;
    kill.kind = OrderKind::KillPerson;
    kill.dest_col = 57;
    kill.dest_row = 33;
    w->orders().seed_area(kill);
    EXPECT(kill.area.empty());
}

// 0x4D8EA0 kind 0x12: a cell of the bitmap, type 3/9; our own racket sets
// the flag word |= 4 and rejects; flags 4 / 2 reject.
GOC_TEST(sweep17_extort_candidate_test) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_tick_orders();
    const int g = human_gang(*w);
    const auto shops = free_shops(*w, 100, 80, 1);
    EXPECT(!shops.empty());
    if (shops.empty()) return;
    const std::size_t me = spawn(*w, g, shops[0]->fine_col, shops[0]->fine_row);
    EXPECT(me != SIZE_MAX);
    if (me == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    o.dest_col = shops[0]->fine_col;
    o.dest_row = shops[0]->fine_row;
    w->orders().seed_area(o);
    const Entity& e = w->entities().all()[me];
    Cell* c = const_cast<goc::core::CityGrid*>(w->grid())->at_mutable(
        shops[0]->fine_col, shops[0]->fine_row);
    EXPECT(w->orders().area_candidate(e, o, c->fine_col, c->fine_row));
    EXPECT(!w->orders().area_candidate(e, o, c->fine_col + 40, c->fine_row));
    c->order_flags = 2;
    EXPECT(!w->orders().area_candidate(e, o, c->fine_col, c->fine_row));
    c->order_flags = 0;
    c->racket_gang = static_cast<std::int8_t>(g);
    EXPECT(!w->orders().area_candidate(e, o, c->fine_col, c->fine_row));
    EXPECT_EQ(static_cast<int>(c->order_flags), 4);
}

// 0x4D0B10 end to end: the extorter works his cell area nearest-first,
// rolls each shop on the first dwell tick and waits CrimeTime[0x12]
// (game+0x1938: 166) before the next; the order ends (ph4) when
// no candidate is left (every shop ours or flagged |= 4).
GOC_TEST(sweep17_extort_works_the_cell_area) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const auto shops = free_shops(*w, 100, 80, 2);
    EXPECT_EQ(shops.size(), 2u);
    if (shops.size() < 2) return;
    const std::size_t me = spawn(*w, g, shops[0]->fine_col, shops[0]->fine_row);
    EXPECT(me != SIZE_MAX);
    if (me == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::ExtortBusiness;
    o.area.resize(static_cast<std::uint16_t>(w->grid()->width() * 5),
                  static_cast<std::uint16_t>(w->grid()->height() * 5));
    for (const Cell* s : shops) o.area.set(s->fine_col, s->fine_row);
    o.dest_col = shops[0]->fine_col;
    o.dest_row = shops[0]->fine_row;
    w->orders().assign(me, o);
    int t = 0;
    while (w->orders().queue(me)->has_current() && t < 8000) {
        w->debug_run_ticks(10);
        t += 10;
    }
    EXPECT(!w->orders().queue(me)->has_current());
    std::printf("  extort area of 2 done after %d ticks\n", t);
    EXPECT(t >= 2 * 166);   // one CrimeTime[0x12] dwell per shop
    for (const Cell* s : shops) {
        const bool settled =
            s->racket_gang == g || (s->order_flags & 4) != 0;
        EXPECT(settled);
    }
}

// 0x4D9280: a Patrol leg target lies in a set block of blob A and is
// walkable.
GOC_TEST(sweep17_patrol_random_area_point) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_tick_orders();
    Order o;
    o.kind = OrderKind::Patrol;
    o.area.resize(static_cast<std::uint16_t>(w->grid()->width()),
                  static_cast<std::uint16_t>(w->grid()->height()));
    // Two blocks that hold a walkable cell (the 0x4D9280 cell draw needs one).
    int got = 0;
    for (int r = 0; r < static_cast<int>(w->grid()->height() * 5) && got < 2; r += 5)
        for (int c = 0; c < static_cast<int>(w->grid()->width() * 5) && got < 2; c += 7)
            if (w->movement().walkable(c, r) && !o.area.test(c / 5, r / 5)) {
                o.area.set(c / 5, r / 5);
                ++got;
            }
    EXPECT_EQ(got, 2);
    goc::core::DefaultRng rng(7);
    for (int k = 0; k < 20; ++k) {
        int c = -1, r = -1;
        const bool ok = w->orders().random_area_point(o, w->movement(), rng, c, r);
        EXPECT(ok);
        if (!ok) break;
        EXPECT(o.area.test(c / 5, r / 5));
        EXPECT(w->movement().walkable(c, r));
    }
    Order none;
    none.kind = OrderKind::Patrol;
    int c = 0, r = 0;
    EXPECT(!w->orders().random_area_point(none, w->movement(), rng, c, r));
}

// ---- GOCS v40 ladder: (b) order areas + cell flags ------
GOC_TEST(savestate_v40_sweep17_area_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int g = human_gang(*w);
    const auto shops = free_shops(*w, 100, 80, 1);
    EXPECT(!shops.empty());
    if (shops.empty()) return;
    // A stock person with a queued area order (stock persons round-trip).
    std::size_t who = SIZE_MAX;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size() && who == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].gang == g && all[i].alive)
            who = i;
    EXPECT(who != SIZE_MAX);
    if (who == SIZE_MAX) return;
    Order hold;
    hold.kind = OrderKind::Stand;
    Order o;
    o.kind = OrderKind::Patrol;
    o.area.resize(40, 32);
    o.area.set(5, 6);
    o.area.set(7, 8);
    w->orders().assign(who, hold);
    w->orders().assign(who, o);   // pending behind the Stand
    Cell* c = const_cast<goc::core::CityGrid*>(w->grid())->at_mutable(
        shops[0]->fine_col, shops[0]->fine_row);
    c->order_flags = 0x14;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v40b_b2");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto* q = w2->orders().queue(who);
        EXPECT(q && q->pending_count() == 1u);
        if (q && q->pending_count() == 1u) {
            const Order& p = q->pending().front();
            EXPECT_EQ(static_cast<int>(p.area.w), 40);
            EXPECT(p.area.test(5, 6) && p.area.test(7, 8));
            EXPECT_EQ(p.area.count(), 2);
        }
        const Cell* c2 = w2->grid()->at(shops[0]->fine_col, shops[0]->fine_row);
        EXPECT(c2 && c2->order_flags == 0x14);
    }
    EXPECT(restamp(tmp, 39));   // a v39 file: no areas, no flags
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto* q = w3->orders().queue(who);
        if (q && q->pending_count() == 1u)
            EXPECT(q->pending().front().area.empty());
        const Cell* c3 = w3->grid()->at(shops[0]->fine_col, shops[0]->fine_row);
        // S43 FLAG-100 (main's approval): a pre-v40 file has no low flags; the pre-v86 arm
        // restores 0x100 (0x5275A0's 11-bit word).
        EXPECT(c3 && (c3->order_flags & 0xFF) == 0 && (c3->order_flags & 0x100) != 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
