// (wave 43, 2026-11-24): PREMISES-WEEKLY-RESTAMP - the premises weekly 0x6ED000
// re-runs 0x6EC950 on its +0x56 / +0x58 every rollover (@0x6ED304, skipped only on the
// gang branch's sale-pending 0x200 return), so every premises' +0x44 is re-based each week,
// the stock HQs' authored 255 / 254 / 47 / 0 included; and World::premises_suspicion
// aligned with 0x6EC950's arms..
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/map/city_gen.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CellClass;
using goc::core::World;
using goc::data::Bytes;

namespace {

const goc::data::CrimeTable* o5_crime() {
    static const auto crime =
        goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
    return crime ? &*crime : nullptr;
}

// Scene1 with the two tables 0x6EC950 reads (Crime.xtx, Business Suspicion.xtx), handed to
// the world as game/session.cpp does. Nullopt without the install.
std::optional<World> o5_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    const Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const Bytes dec = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(dec, secs);
    if (!o5_crime() || !suspicion_table_for_tests()) return std::nullopt;
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_crime_table(o5_crime());
    w.set_suspicion_table(suspicion_table_for_tests());
    return w;
}

// 0x6EC950's value for a premises off its +0x56 / +0x58 (the 0x5C4610 resolution: a type-3 /
// type-9 part cell answers its master), through the generator's port.
int o5_expected(const World& w, const Cell& prem, std::uint16_t* fc = nullptr,
                std::uint16_t* fr = nullptr) {
    const goc::core::CellPremises& pr = *prem.premises;
    const Cell* front = w.grid()->at(pr.tile_col, pr.tile_row);
    std::uint16_t c = pr.tile_col, r = pr.tile_row;
    if (front && (front->type == 3 || front->type == 9) &&
        (front->master_col != 0xFFFF || front->master_row != 0xFFFF)) {
        c = front->master_col;
        r = front->master_row;
        front = w.grid()->at(c, r);
    }
    if (fc) *fc = c;
    if (fr) *fr = r;
    return goc::core::premises_base_suspicion(front, pr.ill_type, pr.suspicion, *o5_crime(),
                                              *suspicion_table_for_tests());
}

std::vector<Cell*> o5_premises(World& w) {
    std::vector<Cell*> out;
    for (Cell& c : const_cast<goc::core::CityGrid&>(*w.grid()).cells_mutable())
        if (c.type == 2 && c.premises && c.premises->ill_type <= 14) out.push_back(&c);
    return out;
}

}  // namespace

// The first rollover re-bases every Scene1 stock HQ's authored +0x44 (255 x3, the covert
// O'Malley 0) to 0x6EC950's value off its front (0x6ED000 @0x6ED304, rollover step 21), and
// the finance core's launder add (0x6CFB30's tail, step 27) lands on top of the new byte. At
// af4dc204 the authored byte only took the launder add (255 -> 254, 0 -> 255).
GOC_TEST(o5_scene1_stock_hq_restamped_at_first_rollover_0x6ED000) {
    auto w = o5_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<Cell*> hqs = o5_premises(*w);
    EXPECT_EQ(hqs.size(), 4u);
    std::vector<int> base;
    for (Cell* c : hqs) {
        const Cell* f = w->grid()->at(c->premises->tile_col, c->premises->tile_row);
        std::printf("  HQ (%u,%u) ill %u authored %u, front (%u,%u) type %d kind %d works %d "
                    "master (%d,%d), 0x6EC950 -> %d\n",
                    c->fine_col, c->fine_row, c->premises->ill_type, c->premises->suspicion,
                    c->premises->tile_col, c->premises->tile_row, f ? f->type : -1,
                    f ? f->biz_kind : -1, f ? f->works_state : -1,
                    f ? static_cast<int>(f->master_col) : -1,
                    f ? static_cast<int>(f->master_row) : -1, o5_expected(*w, *c));
        base.push_back(o5_expected(*w, *c));
    }
    w->set_ticks_per_week(400);
    const std::uint32_t wk0 = w->week();
    for (int i = 0; i < 8000 && w->week() == wk0; ++i) w->advance(0.05);
    EXPECT(w->week() > wk0);
    for (std::size_t i = 0; i < hqs.size(); ++i) {
        const Cell& c = *hqs[i];
        const int g = c.premises->owner_gang;
        EXPECT(g >= 0 && static_cast<std::size_t>(g) < w->gangs().size());
        if (g < 0 || static_cast<std::size_t>(g) >= w->gangs().size()) continue;
        // 0x6CFB30 L1322-1337: +0x44 += (pool - 1000) / 1000 as a u8 add; the pool is not
        // touched after the add in the rollover.
        const auto pool = w->gangs()[static_cast<std::size_t>(g)].ledger.launder_pool;
        const auto add = static_cast<std::uint8_t>(static_cast<int>((pool - 1000) / 1000));
        const int want = static_cast<std::uint8_t>(base[i] + add);
        std::printf("  HQ (%u,%u) g%d after week 1: %u (0x6EC950 %d + launder %d)\n",
                    c.fine_col, c.fine_row, g, c.premises->suspicion, base[i],
                    static_cast<int>(add));
        EXPECT_EQ(static_cast<int>(c.premises->suspicion), want);
    }
}

// One premises weekly on a stock HQ (the gang branch: no stationed runner, the owner's
// command): the restamp; and the sale-pending return (0x200 after the flag step,
// @0x6ED2B7-@0x6ED2E9) skips it, so the authored byte stays.
GOC_TEST(o5_premises_weekly_restamp_and_the_sale_return) {
    auto w = o5_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<Cell*> hqs = o5_premises(*w);
    EXPECT(!hqs.empty());
    if (hqs.empty()) return;
    Cell* hq = nullptr;
    for (Cell* c : hqs)
        if (c->premises->suspicion == 255) hq = c;
    EXPECT(hq != nullptr);
    if (!hq) return;
    EXPECT_EQ(hq->runner_entity, 0u);   // HQ-hosted: the command is the occupier
    const int want = o5_expected(*w, *hq);
    EXPECT(want != 255);
    // Booked for sale: the weekly returns before the restamp.
    hq->order_flags = static_cast<std::uint16_t>(hq->order_flags | 0x200);
    w->debug_run_premises_cell(*hq);
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), 255);
    // No booking: re-based.
    hq->order_flags = static_cast<std::uint16_t>(hq->order_flags & ~0x200u);
    w->debug_run_premises_cell(*hq);
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), want);
    // A covert byte written mid-week is re-based again at the next weekly.
    hq->premises->suspicion = 0;
    w->debug_run_premises_cell(*hq);
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), want);
}

// 0x6EC950 writes the 0x5C4610-resolved point back to +0x56 / +0x58: a front record on a
// type-3 part cell becomes its master's, and +0x44 is the master's arm. A premises with no
// front record (0xFFFF, test-staged only) is left alone (REDUCTION).
GOC_TEST(o5_restamp_resolves_the_front_to_its_master_0x5C4610) {
    auto w = o5_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<Cell*> hqs = o5_premises(*w);
    EXPECT(!hqs.empty());
    if (hqs.empty()) return;
    Cell* hq = hqs.front();
    const Cell* part = nullptr;
    for (const Cell& c : w->grid()->cells())
        if (c.type == 3 && c.master_col != 0xFFFF && c.master_row != 0xFFFF) {
            const Cell* m = w->grid()->at(c.master_col, c.master_row);
            if (m && m->type == 3 && m->works_state == 0 && m->biz_kind < 150) {
                part = &c;
                break;
            }
        }
    EXPECT(part != nullptr);
    if (!part) return;
    hq->premises->tile_col = part->fine_col;
    hq->premises->tile_row = part->fine_row;
    std::uint16_t mc = 0, mr = 0;
    const int want = o5_expected(*w, *hq, &mc, &mr);
    EXPECT_EQ(mc, part->master_col);
    EXPECT_EQ(mr, part->master_row);
    w->debug_run_premises_cell(*hq);
    EXPECT_EQ(hq->premises->tile_col, part->master_col);
    EXPECT_EQ(hq->premises->tile_row, part->master_row);
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), want);
    // No front record: untouched.
    hq->premises->tile_col = 0xFFFF;
    hq->premises->tile_row = 0xFFFF;
    hq->premises->suspicion = 123;
    w->debug_run_premises_cell(*hq);
    EXPECT_EQ(static_cast<int>(hq->premises->suspicion), 123);
}

// World::premises_suspicion on 0x6EC950's arms (staged fronts, the install's tables). The
// three arms the recode had wrong: a type-3 front under works (4x; the recode read the
// cover), a type-9 front (the +0x54 list; the recode read the cover when classed business,
// else 4x) and a type-5 front (4x; the recode read the cover). The last block is
// commerce_premises_suspicion_cover_semantics's staged front with the type byte a real
// business master carries (type 3).
GOC_TEST(o5_world_premises_suspicion_arms_0x6EC950) {
    auto w = o5_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::CrimeTable& crime = *o5_crime();
    const goc::data::IntTable& cov = *suspicion_table_for_tests();
    const int s44 = crime[44].suspicion, s45 = crime[45].suspicion, s48 = crime[48].suspicion,
              s57 = crime[57].suspicion;
    EXPECT_EQ(cov.at(0, 10), 2);   // Accountants: the Office's perfect cover
    // Type-3 master, no works: the cover.
    Cell shop;
    shop.type = 3;
    shop.cls = CellClass::Business;
    shop.biz_kind = 0;
    EXPECT_EQ(w->premises_suspicion(shop, 10), s44);
    // Under works (vt+0xC8 = 0x5268B0 != 0): 4x, no cover read.
    shop.works_state = 4;
    EXPECT_EQ(w->premises_suspicion(shop, 10), 4 * s44);
    // Type-9 master, no works: ill 0 / 3 / 4 / 5 / 7 / 9 -> 2x, else 4x; under works 4x.
    Cell res;
    res.type = 9;
    res.cls = CellClass::Variant9;
    res.biz_kind = 0;
    EXPECT_EQ(w->premises_suspicion(res, 3), 2 * s48);
    EXPECT_EQ(w->premises_suspicion(res, 0), 2 * s45);
    EXPECT_EQ(w->premises_suspicion(res, 10), 4 * s44);
    res.works_state = 1;
    EXPECT_EQ(w->premises_suspicion(res, 3), 4 * s48);
    // Type 5: the default arm, 4x.
    Cell t5;
    t5.type = 5;
    t5.cls = CellClass::Type5;
    t5.biz_kind = 0;
    EXPECT_EQ(w->premises_suspicion(t5, 10), 4 * s44);
    // The Building (an HQ's own cell): 4x.
    const std::vector<Cell*> hqs = o5_premises(*w);
    EXPECT(!hqs.empty());
    if (!hqs.empty()) EXPECT_EQ(w->premises_suspicion(*hqs.front(), 10), 4 * s44);
    // commerce_premises_suspicion_cover_semantics's fake front, as a type-3 master.
    Cell fake;
    fake.type = 3;
    fake.cls = CellClass::Business;
    fake.biz_kind = 0;
    const int cover_val = cov.at(0, 12);
    const int mult = cover_val == 2 ? 1 : (cover_val == 1 ? 2 : 4);
    EXPECT_EQ(w->premises_suspicion(fake, 12), mult * s57);
    EXPECT_EQ(w->premises_suspicion(fake, 10), s44);
}
