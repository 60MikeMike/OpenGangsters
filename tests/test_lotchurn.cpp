// Lot-churn tests: the oracle's headline
// NP == 64 x parsed-masters invariant over our CityGrid + EconState, the
// till money tick, and the city-run 8-week closure rule.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/economy/lot_churn.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"
#include "util/png.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

}  // namespace

// Oracle headline: NumberPresent == 64 x master cells, exactly, for every
// commercial/industrial kind (the oracle validates grp0+grp1; tail groups
// use different NP semantics — e.g. the grp7 residential record counts the
// 489 Scene1 residential blocks). Mirror it by checking every kind that HAS
// masters on the map: NP must equal 64 x that count. Note kind 0x80 (128) is
// a REAL kind (Economics row "Engineers"), not a vacancy sentinel.
GOC_TEST(lotchurn_np_equals_64x_masters) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* scene : {"Scene1", "Scene5"}) {
        auto w = load_world(scene);
        EXPECT(w.has_value());
        if (!w || !w->grid() || !w->econ_state()) continue;
        std::map<int, int> masters;
        for (const auto& c : w->grid()->cells()) {
            if (c.cls != goc::core::CellClass::Business &&
                c.cls != goc::core::CellClass::BusinessB &&
                c.cls != goc::core::CellClass::Type5)
                continue;   // grp0/grp1 kinds live on type-3/5 cells
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            ++masters[c.biz_kind];
        }
        const auto& recs = w->econ_state()->records;
        std::size_t mismatches = 0, checked = 0;
        for (const auto& [kind, count] : masters) {
            if (kind < 0 || static_cast<std::size_t>(kind) >= recs.size()) continue;
            ++checked;
            const int np = recs[static_cast<std::size_t>(kind)].number_present;
            if (np != 64 * count) {
                ++mismatches;
                if (mismatches <= 5)
                    std::printf("  %s kind %d: NP=%d masters=%d\n", scene, kind, np, count);
            }
        }
        std::printf("  %s: %zu kinds with masters checked, %zu mismatches\n",
                    scene, checked, mismatches);
        EXPECT(checked > 100u);
        EXPECT_EQ(mismatches, 0u);
    }
}

GOC_TEST(lotchurn_till_money_tick_and_closure) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    // 200 ticks/week + tiny advance slices => rollovers land one at a time.
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    auto step_one_week = [&]() {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.001);
        return w->week() == wk + 1;
    };

    // Snapshot a healthy master business.
    const goc::core::Cell* target = nullptr;
    for (const auto& c : w->grid()->cells()) {
        if (c.is_business() && c.biz_kind != 0x80 &&
            c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.biz_till > 100) {
            target = &c;
            break;
        }
    }
    EXPECT(target != nullptr);
    if (!target) return;
    const std::int32_t till0 = target->biz_till;
    const std::uint16_t tc = target->fine_col, tr = target->fine_row;

    EXPECT(step_one_week());
    const goc::core::Cell* after = w->grid()->at(tc, tr);
    EXPECT(after != nullptr);
    if (!after) return;
    // Till moved by the (recomputed) weekly profit.
    EXPECT(after->biz_till != till0 || after->biz_profit == 0);
    EXPECT(after->closed_weeks == 0 || after->biz_till == 0);

    // Force a deep negative till: the NEXT single week clamps + closes 8.
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    for (auto& c : cells) {
        if (c.fine_col == tc && c.fine_row == tr) {
            c.biz_till = -100000000;
            break;
        }
    }
    EXPECT(step_one_week());
    const goc::core::Cell* closed = w->grid()->at(tc, tr);
    EXPECT(closed != nullptr);
    if (!closed) return;
    EXPECT_EQ(closed->biz_till, 0);
    EXPECT_EQ(closed->closed_weeks, 8);
    // Shut premises skip the money tick and count down weekly.
    EXPECT(step_one_week());
    closed = w->grid()->at(tc, tr);
    EXPECT_EQ(closed->closed_weeks, 7);
    EXPECT_EQ(closed->biz_till, 0);
}

// Develop/demolition cycle (spec §3/§5/§7, oracle §12.6-12.7): the stock city
// churns NOTHING (all 489 lots are excluded block centers); forcing negative
// tills on GANG-RUN masters (the reachable path — their tick never clamps)
// demolishes them to Lots with exact NP bookkeeping, and the freed ring cells
// develop under the zone/demand/LV picker in later weeks.
GOC_TEST(lotchurn_demolition_and_redevelop_cycle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->econ_state()) return;

    // Group partition parsed from section 1 (spec §1.3 stock constants).
    EXPECT_EQ(w->econ_state()->group_counts[0], 117);
    EXPECT_EQ(w->econ_state()->group_counts[1], 33);
    EXPECT_EQ(w->econ_state()->group_starts[4], 152);   // Warehouse
    EXPECT_EQ(w->econ_state()->group_starts[7], 170);   // Interactive residential
    EXPECT_EQ(w->econ_state()->empty_land_index(), 150);

    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    auto step_one_week = [&]() {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.001);
        return w->week() == wk + 1;
    };

    // Week 1 on stock data: mature city, zero develops/demolitions.
    const auto masters_now = [&]() {
        int n = 0;
        for (const auto& c : w->grid()->cells())
            if ((c.type == 3 || c.type == 5 || c.type == 9) &&
                c.master_col == 0xFFFF && c.master_row == 0xFFFF)
                ++n;
        return n;
    };
    const int m0 = masters_now();
    EXPECT(step_one_week());
    EXPECT_EQ(masters_now(), m0);
    EXPECT(w->grid()->churn_log().empty());

    // Mark 20 masters gang-run with a deep negative till (crime writes).
    auto& cells = const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable();
    long long np_before = 0;
    for (const auto& r : w->econ_state()->records) np_before += r.number_present;
    int marked = 0;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> marked_at;
    for (auto& c : cells) {
        if (marked >= 20) break;
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF)
            continue;
        if (c.biz_kind == 0x80 || c.closed_weeks != 0) continue;
        c.runner_gang = 1;
        c.biz_till = -1;
        marked_at.push_back({c.fine_col, c.fine_row});
        ++marked;
    }
    EXPECT_EQ(marked, 20);

    // One week: gang-run tick posts profit to the gang (till stays negative
    // unless the profit repays it) -> demolition converts the footprint.
    EXPECT(step_one_week());
    int demolished = 0;
    for (const auto& [fc, fr] : marked_at) {
        const goc::core::Cell* c = w->grid()->at(fc, fr);
        if (c && c->type == 1) ++demolished;
    }
    std::printf("  demolished %d of 20 marked masters; churn log %zu cells\n",
                demolished, w->grid()->churn_log().size());
    EXPECT(demolished > 10);   // profitable ones may repay the $1 hole
    EXPECT(w->grid()->churn_log().size() >= static_cast<std::size_t>(demolished));

    // NP invariant holds through demolition + any later develops.
    long long np_after = 0;
    for (const auto& r : w->econ_state()->records) np_after += r.number_present;
    EXPECT(np_after < np_before);
    EXPECT_EQ((np_before - np_after) % 64, 0);

    // Following weeks: freed ring lots develop (NP += 64 each, masters grow).
    const int m_low = masters_now();
    int develops_seen = 0;
    for (int i = 0; i < 3; ++i) {
        EXPECT(step_one_week());
        develops_seen = masters_now() - m_low;
        if (develops_seen > 0) break;
    }
    std::printf("  develops after demolition: %d (masters %d -> %d)\n",
                develops_seen, m_low, masters_now());
    EXPECT(develops_seen > 0);

    // The rebuilt kinds keep the NP == 64 x masters invariant per kind.
    std::map<int, int> per_kind;
    for (const auto& c : w->grid()->cells())
        if ((c.type == 3 || c.type == 5) && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF)
            ++per_kind[c.biz_kind];
    const auto& recs = w->econ_state()->records;
    int mism = 0;
    for (const auto& [kind, count] : per_kind) {
        if (kind < 0 || static_cast<std::size_t>(kind) >= recs.size()) continue;
        if (static_cast<std::size_t>(kind) >=
            static_cast<std::size_t>(w->econ_state()->empty_land_index()))
            continue;   // tail groups use different NP semantics
        if (recs[static_cast<std::size_t>(kind)].number_present != 64 * count) ++mism;
    }
    EXPECT_EQ(mism, 0);
}

// W20-2 (§5 Size 8/9 @0x5503E6; 2.4/2.5/12.8): the large-block
// family builders — warehouse (9 type-6 subcells, NP -= 512, zone 10),
// industrial ring (master + 7 linked parts + centre Lot, kind zone), and
// residential (type-9 tenement estate on grp7start). Blocks are staged as
// cleared 9-Lot rings in their family zones; ONE churn week rebuilds them.
GOC_TEST(lotchurn_size89_family_builders) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid() || !w->econ_state()) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    auto* st = const_cast<goc::data::EconState*>(w->econ_state());
    const int g4s = static_cast<int>(st->group_starts[4]);   // 152
    const int g7s = static_cast<int>(st->group_starts[7]);   // 170

    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    auto step_one_week = [&]() {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 100000) w->advance(0.001);
        return w->week() == wk + 1;
    };

    // Stage: pick three blocks by zone and clear their inner rings to Lots.
    const auto stage_block = [&](std::uint32_t zone_want) -> int {
        const std::size_t blocks =
            static_cast<std::size_t>(grid->width()) * grid->height();
        for (std::size_t blk = 0; blk < blocks; ++blk) {
            if (grid->block_zone(blk) != zone_want) continue;
            bool ok = true;
            for (int a = 1; a <= 3 && ok; ++a)
                for (int b = 1; b <= 3 && ok; ++b) {
                    const auto ty = grid->cell_at_slot(blk, 5 * a + b).type;
                    if (ty > 10) ok = false;   // rail/river furniture
                }
            if (!ok) continue;
            for (int a = 1; a <= 3; ++a)
                for (int b = 1; b <= 3; ++b) {
                    goc::core::Cell& c = grid->cell_at_slot(blk, 5 * a + b);
                    c.type = 1;
                    c.kind_code = 1;
                    c.cls = goc::core::CellClass::Lot;
                    c.master_col = 0xFFFF;
                    c.master_row = 0xFFFF;
                    c.biz_kind = 0x80;
                    c.closed_weeks = 0;
                    c.runner_gang = -1;
                    c.works_state = 0;
                    c.works_weeks = 0;
                    c.premises.reset();
                }
            return static_cast<int>(blk);
        }
        return -1;
    };
    const int wh_blk = stage_block(10);
    const int ind_blk = stage_block(11);
    const int res_blk = stage_block(1);
    std::printf("  staged blocks: warehouse %d industrial %d residential %d\n",
                wh_blk, ind_blk, res_blk);
    EXPECT(wh_blk >= 0);
    EXPECT(res_blk >= 0);

    // Industrial demand: make one grp1 kind pass demand + LV for sure.
    if (ind_blk >= 0) {
        auto& r = st->records[120];
        r.city_capacity = 100000;
        r.number_present = 0;
        r.lv_min = 0;
        r.lv_max = 255;
    }
    const int np_wh_before =
        st->records[static_cast<std::size_t>(g4s)].number_present;

    EXPECT(step_one_week());

    // Warehouse: 9 type-6 subcells, NP -= 512, zone stays 10.
    if (wh_blk >= 0) {
        int t6 = 0;
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b)
                if (grid->cell_at_slot(static_cast<std::size_t>(wh_blk),
                                       5 * a + b).type == 6)
                    ++t6;
        const int np_wh_after =
            st->records[static_cast<std::size_t>(g4s)].number_present;
        std::printf("  warehouse rebuild: %d/9 type-6, NP %d -> %d, zone %u\n",
                    t6, np_wh_before, np_wh_after,
                    grid->block_zone(static_cast<std::size_t>(wh_blk)));
        EXPECT_EQ(t6, 9);
        EXPECT_EQ(np_wh_after, np_wh_before - 512);
        EXPECT_EQ(grid->block_zone(static_cast<std::size_t>(wh_blk)), 10u);
    }

    // Residential: a type-9 estate keyed to grp7start with a centre Lot.
    if (res_blk >= 0) {
        int t9 = 0, masters = 0, lots = 0;
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b) {
                const goc::core::Cell& c = grid->cell_at_slot(
                    static_cast<std::size_t>(res_blk), 5 * a + b);
                if (c.type == 9) ++t9;
                if (c.type == 9 && c.master_col == 0xFFFF &&
                    c.master_row == 0xFFFF) {
                    ++masters;
                    EXPECT_EQ(static_cast<int>(c.biz_kind), g7s);
                }
                if (c.type == 1) ++lots;
            }
        std::printf("  residential rebuild: %d type-9 (%d master) + %d lots\n",
                    t9, masters, lots);
        EXPECT_EQ(t9, 8);
        EXPECT_EQ(masters, 1);
        EXPECT_EQ(lots, 1);   // the centre Lot survives the estate
    }

    // Industrial: retail's 0x552170 ring builds
    // 9/9 inner cells — one master + 7 ring parts + the CENTRE as an 8th
    // linked part (this[12] @0x5526D4; the W20-2 estate stand-in kept a
    // centre Lot). Kind zone left in the industrial band (11..14) or the
    // anchor zones 4/7/9.
    if (ind_blk >= 0) {
        int masters = 0, parts = 0, lots = 0;
        for (int a = 1; a <= 3; ++a)
            for (int b = 1; b <= 3; ++b) {
                const goc::core::Cell& c = grid->cell_at_slot(
                    static_cast<std::size_t>(ind_blk), 5 * a + b);
                if (c.type == 3 && c.master_col == 0xFFFF &&
                    c.master_row == 0xFFFF)
                    ++masters;
                else if (c.type == 3)
                    ++parts;
                else if (c.type == 1)
                    ++lots;
            }
        const std::uint32_t z =
            grid->block_zone(static_cast<std::size_t>(ind_blk));
        std::printf("  industrial rebuild: %d master %d parts %d lots zone %u\n",
                    masters, parts, lots, z);
        EXPECT_EQ(masters, 1);
        EXPECT_EQ(parts, 8);
        EXPECT_EQ(lots, 0);
        EXPECT((z >= 11 && z <= 14) || z == 4 || z == 7 || z == 9);
    }

    // Visual smoke artifact (viewed at the wave close): the rebuilt
    // residential + industrial blocks rendered to
    {
        const fs::path root = fs::path(GOC_GAME_ROOT);
        auto pal = goc::assets::Palette::load_jasc(
            (root / "Graphics" / "game.pal").string());
        auto atlas = pal ? goc::assets::TileBank::load_locations(
                               (root / "Graphics" / "Map Graphics" /
                                "locations.tyl").string(), *pal)
                         : std::nullopt;
        auto tpl = goc::assets::LocationsDat::load(
            (root / "Graphics" / "Map Graphics" / "locations.dat").string());
        if (pal && atlas && tpl) {
            std::error_code ec;
            fs::create_directories("_tmpobj/wave20", ec);
            goc::present::IsoView view(*w->grid(), *atlas, *tpl);
            const auto shoot = [&](int blk, const char* name) {
                if (blk < 0) return;
                const int fc = (blk % static_cast<int>(grid->width())) * 5 + 2;
                const int fr = (blk / static_cast<int>(grid->width())) * 5 + 2;
                goc::present::Camera cam;
                cam.set_zoom(1.5f);
                int sx, sy;
                goc::present::IsoView::cell_to_iso(fc, fr, sx, sy);
                cam.set_focus(static_cast<float>(sx + 48),
                              static_cast<float>(sy + 16));
                goc::present::Framebuffer fb;
                fb.w = 420;
                fb.h = 320;
                fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                             goc::assets::Rgba{10, 12, 18, 255});
                view.render(fb, cam);
                std::vector<std::uint8_t> rgba;
                rgba.reserve(fb.px.size() * 4);
                for (const auto& px : fb.px) {
                    rgba.push_back(px.r); rgba.push_back(px.g);
                    rgba.push_back(px.b); rgba.push_back(px.a);
                }
                const std::string p =
                    std::string("_tmpobj/wave20/") + name + ".png";
                if (goc::util::write_png_rgba(p, fb.w, fb.h, rgba))
                    std::printf("  wrote %s\n", p.c_str());
            };
            shoot(res_blk, "churn89_residential");
            shoot(ind_blk, "churn89_industrial");
            shoot(wh_blk, "churn89_warehouse");
        }
    }
}

// (055/00550A70.txt L130-145): a demolished building's
// cells become Lots that KEEP the whole appearance stack (the 0x7264F0 deep
// copy) with the 0x7265D0 mask — bit 0 only (the 537 ground slab under the
// old upper floors), or every level bit when the damage state is 3.
GOC_TEST(lotchurn_rnd2_churned_lot_keeps_stack_under_mask) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const int state : {0, 3}) {
        auto w = load_world("Scene1");
        EXPECT(w.has_value());
        if (!w || !w->grid() || !w->econ_state()) return;
        auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
        auto& cells = grid->cells_mutable();
        std::size_t ci = cells.size();
        for (std::size_t i = 0; i < cells.size(); ++i) {
            const auto& c = cells[i];
            if (c.type == 3 && c.master_col == 0xFFFF && c.master_row == 0xFFFF &&
                c.levels.size() >= 3) { ci = i; break; }
        }
        EXPECT(ci < cells.size());
        if (ci >= cells.size()) return;
        cells[ci].works_state = static_cast<std::uint8_t>(state);
        const auto levels = cells[ci].levels;
        const auto lifts = cells[ci].level_lifts;
        const auto w0c = cells[ci].word_0c, lo = cells[ci].def_tile_lo,
                   hi = cells[ci].def_tile_hi;
        EXPECT(goc::core::demolish_master(
            *grid, const_cast<goc::data::EconState&>(*w->econ_state()), ci));
        const auto& c = grid->cells()[ci];
        EXPECT_EQ(static_cast<int>(c.type), 1);
        EXPECT(c.levels == levels);                  // no truncation
        EXPECT(c.level_lifts == lifts);
        EXPECT_EQ(c.word_0c, w0c);
        EXPECT_EQ(c.def_tile_lo, lo);
        EXPECT_EQ(c.def_tile_hi, hi);
        const unsigned all_bits = (1u << levels.size()) - 1u;
        EXPECT_EQ(static_cast<unsigned>(c.tile_skip_mask), state == 3 ? all_bits : 1u);
    }
}
