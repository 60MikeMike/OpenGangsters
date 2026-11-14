// Regressions for the bug-review round-1 rendering fixes (fixR lane):
//
// 1. R-01/R-05 -> v0.13.232 — NO junction signal heads. R-01 removed a draw
//    of furniture record 6 (a train carriage) on type-6 cells; R-05 then
//    drew record 10 as "signal heads" at every lane-crossing corner — but
//    records 10/11/12 are the in-flight PROJECTILE sprites (0x721AC0: 10
//    molotov, 11 planted bomb/incendiary, 12 scatter bomb), so the corners
//    showed molotov spin frames on lamp posts (user report 2026-11-02).
//    Retail has no signal heads; pinned behaviourally: static junction
//    views are pixel-identical across anim times.
//
// 2. R-02 — cut-away wedge: the yN/yF band is a FIXED world-space chevron
//    (reference zoom-1 view rect), so see-inside must produce a nonzero
//    cut-vs-normal diff at z1 AND z2 AND z4 (it was 0 at z >= 2 when the
//    band shrank with the world-space window).
//
// 3. R-03/R-04 — train-family movement: the view-side followers this file
//    used to pin were retired at wave 19 for the sim-side RailSystem
//    (W19-1); the movement invariants live in tests/test_rail.cpp now.
//
// 4. R-06 — Damage.dat: the bank parses (2 state records, 16-frame flame
//    set) and a burning cell renders a visible decal, deterministic for a
//    fixed anim time.
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <vector>

#include "assets/damage/damage_dat.h"
#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::optional<goc::core::CityGrid> load_grid(const char* scene) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    auto raw = read_file(root / "Scenarios" / (std::string(scene) + ".dat"));
    if (!raw) return std::nullopt;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    for (const auto& s : secs)
        if (s.id == 2) return goc::core::CityGrid::from_section2(s.data);
    return std::nullopt;
}

struct Banks {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> furn;
    std::optional<goc::assets::DamageBank> damage;
    bool ok = false;

    void load() {
        const fs::path root = fs::path(GOC_GAME_ROOT);
        std::error_code ec;
        if (!fs::is_directory(root / "Graphics", ec)) return;
        pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
        if (!pal) return;
        atlas = goc::assets::TileBank::load_locations(
            (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
        tpl = goc::assets::LocationsDat::load(
            (root / "Graphics" / "Map Graphics" / "locations.dat").string());
        furn = goc::assets::FurnitureBank::load(
            (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(),
            *pal);
        damage = goc::assets::DamageBank::load(
            (root / "Graphics" / "Damage.dat").string(), *pal);
        ok = atlas && tpl && furn && damage;
    }
};

goc::present::Framebuffer render_view(goc::present::IsoView& view, int fc, int fr,
                                      float zoom, int w, int h) {
    goc::present::Camera cam;
    cam.set_zoom(zoom);
    int sx, sy;
    goc::present::IsoView::cell_to_iso(fc, fr, sx, sy);
    cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h,
                 goc::assets::Rgba{10, 12, 18, 255});
    view.render(fb, cam);
    return fb;
}

std::size_t diff_px(const goc::present::Framebuffer& a,
                    const goc::present::Framebuffer& b) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i) {
        const auto& x = a.px[i];
        const auto& y = b.px[i];
        if (x.r != y.r || x.g != y.g || x.b != y.b) ++n;
    }
    return n;
}

}  // namespace

GOC_TEST(isoview_junction_corners_have_no_signal_heads) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto grid = load_grid("Scene1");
    if (!banks.ok || !grid) { std::printf("  [skip] missing banks\n"); return; }

    // Records 10/11 are projectile art: 8 throw facings x 12 spin frames.
    for (int t : {10, 11}) {
        EXPECT(banks.furn->valid_type(t));
        if (!banks.furn->valid_type(t)) continue;
        const goc::assets::FurnitureType& ft =
            banks.furn->type(static_cast<std::size_t>(t));
        EXPECT(!ft.details.empty());
        if (ft.details.empty()) continue;
        EXPECT_EQ(ft.details[0].size(), 8u);
        for (const auto& f : ft.details[0]) EXPECT_EQ(f.parts.size(), 12u);
    }

    // Every ~211th lane-crossing corner cell (shapes 4..7 minor box, 12..15
    // avenue inner corners — where R-05 mounted a head): the static view
    // must not animate. The removed head stepped phase every 48 ticks.
    goc::present::IsoView view(*grid, *banks.atlas, *banks.tpl);
    view.set_furniture(&*banks.furn);
    int checked = 0;
    std::size_t corner_n = 0, moving = 0;
    for (const auto& c : grid->cells()) {
        if (c.type != 0 || c.shape == 0xFF) continue;
        const bool corner = (c.shape >= 4 && c.shape <= 7) ||
                            (c.shape >= 12 && c.shape <= 15);
        if (!corner || corner_n++ % 211 != 0) continue;
        view.set_anim_time(0);
        const auto a = render_view(view, c.fine_col, c.fine_row, 2.0f, 640, 480);
        view.set_anim_time(240);
        const auto b = render_view(view, c.fine_col, c.fine_row, 2.0f, 640, 480);
        if (diff_px(a, b) != 0) ++moving;
        ++checked;
    }
    std::printf("  %d junction corners rendered at t=0/240: %zu animate\n",
                checked, moving);
    EXPECT(checked >= 10);
    EXPECT_EQ(moving, 0u);
}

GOC_TEST(isoview_cutaway_band_zoom_independent) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto grid = load_grid("Scene1");
    if (!banks.ok || !grid) { std::printf("  [skip] missing banks\n"); return; }

    goc::present::IsoView view(*grid, *banks.atlas, *banks.tpl);
    view.set_furniture(&*banks.furn);
    constexpr int kW = 512, kH = 384;
    for (float z : {1.0f, 2.0f, 4.0f}) {
        view.set_cutaway(false);
        const auto normal = render_view(view, 66, 64, z, kW, kH);
        view.set_cutaway(true);
        const auto cut = render_view(view, 66, 64, z, kW, kH);
        const std::size_t d = diff_px(normal, cut);
        std::printf("  z%.0f cut-vs-normal diff %zu px\n", z, d);
        EXPECT(d > 1000u);   // was 0 at z2/z4 (review4 R-02)
    }
}

// Remove Buildings exposed the single-level block-centre courtyards
// (Scene1 (97,82): type 1, template 307 = a black light well) as black
// squares; 0x5C7430's count==1 arm swaps a core cell's level 0 to its ground
// stub def_tile_hi. Type-0 cells (streets, parks) never cut.
GOC_TEST(isoview_remove_buildings_single_level_core_swaps_to_stub) {
    // The feather's core flag (v137): the 3x3 interior is core, the ring
    // is not.
    bool core = false;
    EXPECT_EQ(goc::present::IsoView::cut_feather(2, 2, false, 0, core), 0);
    EXPECT(core);
    EXPECT_EQ(goc::present::IsoView::cut_feather(0, 2, false, 0, core), 1);
    EXPECT(!core);
    EXPECT_EQ(goc::present::IsoView::cut_feather(1, 3, false, 0, core), 2);
    EXPECT(core);
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto grid = load_grid("Scene1");
    if (!banks.ok || !grid) { std::printf("  [skip] missing banks\n"); return; }
    const goc::core::Cell* c = grid->at(97, 82);
    EXPECT(c != nullptr);
    if (!c) return;
    EXPECT_EQ(c->type, 1);
    EXPECT_EQ(c->levels.size(), std::size_t{1});
    EXPECT(c->def_tile_hi != 0xFFFF);
    goc::present::IsoView view(*grid, *banks.atlas, *banks.tpl);
    view.set_cutaway(true);
    constexpr int kW = 256, kH = 192;
    view.set_buildings_removed(true);
    const auto fixed = render_view(view, 97, 82, 1.0f, kW, kH);
    // The pre-fix look: the same cell drawn bare (no ground stub) — the
    // flattened frame must differ from it (the stub swap happened).
    goc::core::Cell* mc = grid->at_mutable(97, 82);
    const std::uint16_t stub = mc->def_tile_hi;
    mc->def_tile_hi = 0xFFFF;
    goc::present::IsoView bare(*grid, *banks.atlas, *banks.tpl);
    bare.set_cutaway(true);
    bare.set_buildings_removed(true);
    const auto old_look = render_view(bare, 97, 82, 1.0f, kW, kH);
    mc->def_tile_hi = stub;
    const std::size_t d = diff_px(fixed, old_look);
    std::printf("  stub-vs-bare diff %zu px\n", d);
    EXPECT(d > 200u);
}
// (The R-03/R-04 view-side train followers were retired at wave 19: the
// W19-1 sim-side RailSystem moves the real entities — coverage lives in
// tests/test_rail.cpp, which pins determinism, rail confinement, carriage
// spacing, the terminal stop and the mid-route GOCS round-trip.)

GOC_TEST(isoview_works_mask_draws_backfill_caps) {
    // W19-6: masked (under-works) levels draw the
    // closing-plane back-fill caps (grid 537 ground / 538
    // mid / 539 count-2, unflipped at lift 0) and their own record STILL
    // draws — the pre-W19 "hide this level and above" divergence retired.
    // Pixel proof: masking a tall master CHANGES the render (lift-0 caps
    // show around the lifted level art) but the building does NOT vanish
    // (the delta stays well under the old full-footprint blank).
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto grid_a = load_grid("Scene1");
    auto grid_b = load_grid("Scene1");
    if (!banks.ok || !grid_a || !grid_b) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    int fc = -1, fr = -1;
    for (auto& c : grid_b->cells_mutable())
        if (c.levels.size() >= 4 && c.master_col == 0xFFFF) {
            for (std::size_t i = 0; i < c.levels.size() && i < 8; ++i)
                c.tile_skip_mask |= static_cast<std::uint8_t>(1u << i);
            fc = c.fine_col;
            fr = c.fine_row;
            break;
        }
    EXPECT(fc >= 0);
    if (fc < 0) return;
    goc::present::IsoView va(*grid_a, *banks.atlas, *banks.tpl);
    goc::present::IsoView vb(*grid_b, *banks.atlas, *banks.tpl);
    const auto fa = render_view(va, fc, fr, 1.0f, 384, 384);
    const auto fbm = render_view(vb, fc, fr, 1.0f, 384, 384);
    const std::size_t d = diff_px(fa, fbm);
    std::printf("  masked-vs-clean diff %zu px at (%d,%d)\n", d, fc, fr);
    EXPECT(d > 100u);                    // the caps are visible
    EXPECT(d < 384u * 384u / 4u);        // ...the building did not vanish
}

GOC_TEST(isoview_masked_level_cap_occludes_its_record) {
    // Retail draws a masked level's back-fill cap
    // BEFORE the level's record under top-down first-wins (0x5C7430 L448 ->
    // the cap L659-722 -> goto LABEL_133 L723), so the cap OCCLUDES its own
    // record. Pixel proof on level 0 of a tall master: with only bit 0
    // masked, render A (record + cap) and C (the same with level 0's record
    // dropped); D = record dropped, no mask. On every pixel both the record
    // and the cap cover, A must show the cap (A == C). The old inverted
    // order painted the record there.
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto g_clean = load_grid("Scene1");
    auto g_a = load_grid("Scene1");
    auto g_c = load_grid("Scene1");
    auto g_d = load_grid("Scene1");
    if (!banks.ok || !g_clean || !g_a || !g_c || !g_d) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    std::size_t idx = 0;
    bool found = false;
    {
        const auto& cs = g_a->cells();
        for (std::size_t i = 0; i < cs.size(); ++i)
            if (cs[i].levels.size() >= 4 && cs[i].master_col == 0xFFFF) {
                idx = i;
                found = true;
                break;
            }
    }
    EXPECT(found);
    if (!found) return;
    auto& ca = g_a->cells_mutable()[idx];
    auto& cc = g_c->cells_mutable()[idx];
    auto& cd = g_d->cells_mutable()[idx];
    ca.tile_skip_mask = 1;
    cc.tile_skip_mask = 1;
    cc.levels[0] = 0xFFFF;   // no such template: the record is skipped
    cd.levels[0] = 0xFFFF;
    const int fc = ca.fine_col, fr = ca.fine_row;
    goc::present::IsoView vclean(*g_clean, *banks.atlas, *banks.tpl);
    goc::present::IsoView va(*g_a, *banks.atlas, *banks.tpl);
    goc::present::IsoView vc(*g_c, *banks.atlas, *banks.tpl);
    goc::present::IsoView vd(*g_d, *banks.atlas, *banks.tpl);
    const auto fclean = render_view(vclean, fc, fr, 1.0f, 384, 384);
    const auto fa = render_view(va, fc, fr, 1.0f, 384, 384);
    const auto fcap = render_view(vc, fc, fr, 1.0f, 384, 384);
    const auto fd = render_view(vd, fc, fr, 1.0f, 384, 384);
    // Per pixel: the record's footprint (clean vs D), the cap's footprint
    // (C vs D), their overlap, and the overlap pixels where A shows
    // anything but the cap (A != C) — 0 when the cap wins.
    auto ne = [](const goc::present::Framebuffer& x,
                 const goc::present::Framebuffer& y, std::size_t i) {
        return x.px[i].r != y.px[i].r || x.px[i].g != y.px[i].g ||
               x.px[i].b != y.px[i].b;
    };
    std::size_t rec = 0, cap = 0, overlap = 0, rec_over_cap = 0;
    for (std::size_t i = 0; i < fa.px.size(); ++i) {
        const bool r = ne(fclean, fd, i);
        const bool k = ne(fcap, fd, i);
        rec += r ? 1u : 0u;
        cap += k ? 1u : 0u;
        if (r && k) {
            ++overlap;
            if (ne(fa, fcap, i)) ++rec_over_cap;
        }
    }
    std::printf("  record %zu px, cap %zu px, overlap %zu px, record painted "
                "over the cap %zu px\n",
                rec, cap, overlap, rec_over_cap);
    EXPECT(rec > 100u);
    EXPECT(overlap > 0u);          // the pin discriminates the two orders
    EXPECT_EQ(rec_over_cap, std::size_t{0});
}

GOC_TEST(isoview_fire_decal_draws) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    if (!banks.ok) { std::printf("  [skip] missing banks\n"); return; }

    // Bank shape: 2 damage-state records + the 16-frame flame set (§5
    // cursor-exact structure).
    EXPECT_EQ(banks.damage->states().size(), 2u);
    EXPECT_EQ(banks.damage->framesets().size(), 1u);
    EXPECT(banks.damage->frames() && banks.damage->frames()->size() == 16u);
    if (banks.damage->frames() && !banks.damage->frames()->empty()) {
        const auto& f0 = (*banks.damage->frames())[0];
        EXPECT_EQ(f0.w, 28);
        EXPECT_EQ(f0.h, 28);
    }

    // Synthetic flat 2x2-block grid; ignite the focus cell and expect decal
    // pixels, identical across two renders at the same anim time.
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t blk = 0; blk < 4; ++blk) {
        const std::uint32_t bc = blk % 2, br = blk / 2;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            goc::core::Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    auto grid_cold =
        goc::core::CityGrid::from_generated(2, 2, std::move(cells), {}, {});
    auto cells_hot = grid_cold.cells();   // copy
    for (auto& c : cells_hot)
        if (c.fine_col == 5 && c.fine_row == 5) {
            c.fire_flags = 0x04;
            c.works_state = 2;
            c.works_weeks = 2;
        }
    auto grid_hot = goc::core::CityGrid::from_generated(
        2, 2, std::move(cells_hot), {}, {});

    goc::present::IsoView cold(grid_cold, *banks.atlas, *banks.tpl);
    cold.set_damage(&*banks.damage);
    goc::present::IsoView hot(grid_hot, *banks.atlas, *banks.tpl);
    hot.set_damage(&*banks.damage);
    hot.set_anim_time(120);
    const auto fb_cold = render_view(cold, 5, 5, 1.0f, 256, 256);
    const auto fb_hot1 = render_view(hot, 5, 5, 1.0f, 256, 256);
    const auto fb_hot2 = render_view(hot, 5, 5, 1.0f, 256, 256);
    const std::size_t d = diff_px(fb_cold, fb_hot1);
    std::printf("  burning-cell decal: %zu px, repeat-render diff %zu\n", d,
                diff_px(fb_hot1, fb_hot2));
    EXPECT(d > 200u);                       // the flame is visible
    EXPECT_EQ(diff_px(fb_hot1, fb_hot2), 0u);   // deterministic at fixed t
}

namespace {

// Synthetic flat 2x2-block grid (all type-0 EmptyLot cells, template 1).
goc::core::CityGrid make_flat_grid() {
    std::vector<goc::core::Cell> cells;
    for (std::uint32_t blk = 0; blk < 4; ++blk) {
        const std::uint32_t bc = blk % 2, br = blk / 2;
        for (std::uint32_t sub = 0; sub < 25; ++sub) {
            goc::core::Cell c;
            c.type = 0;
            c.cls = goc::core::CellClass::EmptyLot;
            c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
            c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
            c.levels = {1};
            c.level_lifts = {0};
            cells.push_back(c);
        }
    }
    return goc::core::CityGrid::from_generated(2, 2, std::move(cells), {}, {});
}

goc::core::Entity make_prop(std::uint16_t fc, std::uint16_t fr) {
    goc::core::Entity e;
    e.id = 9001;
    e.kind = goc::core::EntityKind::Prop;
    e.raw_tag = 24;          // building-site marker (kind 0x18)
    e.source_section = 15;
    e.fine_col = fc;
    e.fine_row = fr;
    e.sub_x = 48;
    e.sub_y = 48;
    e.sprite_row = 0xFFFF;   // no person art: the ellipse is the whole draw
    return e;
}

}  // namespace

GOC_TEST(isoview_marker_shadow_ellipse_static_family) {
    // W20: a static marker-family entity on a FLAT cell draws
    // the shared shadow.spr selection ellipse (map+0x844, tag 4 under kinds
    // 0x10..0x24); on a CONTENT cell the populate
    // branch A draws nothing for building-family statics.
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    if (!banks.ok || !pal) { std::printf("  [skip] missing banks\n"); return; }
    auto shadow = goc::assets::SpriteBank::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "shadow.spr").string(), *pal);
    EXPECT(shadow && shadow->size() == 1u);
    if (!shadow) return;
    EXPECT_EQ((*shadow)[0].w, 29);
    EXPECT_EQ((*shadow)[0].h, 16);

    auto grid = make_flat_grid();
    goc::core::EntityStore empty, flat;
    flat.add(make_prop(5, 5));

    goc::present::IsoView view(grid, *banks.atlas, *banks.tpl);
    view.set_furniture(&*banks.furn);
    view.set_shadow(&*shadow);

    view.set_entities(&empty);
    const auto fb_none = render_view(view, 5, 5, 1.0f, 256, 256);
    view.set_entities(&flat);
    const auto fb_flat = render_view(view, 5, 5, 1.0f, 256, 256);
    const std::size_t d_flat = diff_px(fb_none, fb_flat);
    std::printf("  flat-cell marker ellipse: %zu px\n", d_flat);
    EXPECT(d_flat > 60u);           // the 29x16 dither ellipse is visible
    EXPECT(d_flat < 29u * 16u + 1u);   // ...and nothing else changed

    // Content-cell variant on a REAL city: the same marker on a built master
    // draws nothing (branch A: it is inside the building).
    auto scene = load_grid("Scene1");
    if (scene) {
        int cc = -1, cr = -1;
        for (const auto& c : scene->cells())
            if (c.levels.size() >= 2 && c.type >= 1 && c.type <= 10 &&
                c.master_col == 0xFFFF) {
                cc = c.fine_col;
                cr = c.fine_row;
                break;
            }
        EXPECT(cc >= 0);
        if (cc >= 0) {
            goc::core::EntityStore inside, none2;
            inside.add(make_prop(static_cast<std::uint16_t>(cc),
                                 static_cast<std::uint16_t>(cr)));
            goc::present::IsoView v2(*scene, *banks.atlas, *banks.tpl);
            v2.set_furniture(&*banks.furn);
            v2.set_shadow(&*shadow);
            v2.set_entities(&none2);
            const auto fa = render_view(v2, cc, cr, 1.0f, 256, 256);
            v2.set_entities(&inside);
            const auto fbm = render_view(v2, cc, cr, 1.0f, 256, 256);
            const std::size_t d_in = diff_px(fa, fbm);
            std::printf("  content-cell marker (branch A): %zu px\n", d_in);
            EXPECT_EQ(d_in, 0u);
        }
    }
}

// The +3 kerb drop SETTLED retail 0x5C8F80
// @0x5C9342 draws actor kinds 0x10..0x24 (and their tag-4 ellipse) 3 px
// LOWER unless walk_IsQuadrantWalkable passes (T:0x4080DF -> 0x606450:
// type-0 cell AND section-11 plane[shape][subX/48][subY/48] raised); the
// peoplesprites §4.1 "timer bob" reading of the same site is dead. Pin over
// the marker ellipse: unwired view = legacy anchor; wired + quadrant-less
// shape = the whole ellipse EXACTLY 3 rows lower (zoom 1 = 1:1 px); wired +
// raised quadrant under the entity = the legacy anchor again.
GOC_TEST(isoview_kerb_drop_settled_three_px) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    if (!banks.ok || !pal) { std::printf("  [skip] missing banks\n"); return; }
    auto shadow = goc::assets::SpriteBank::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "shadow.spr").string(), *pal);
    EXPECT(shadow && shadow->size() == 1u);
    if (!shadow) return;

    auto grid = make_flat_grid();
    // Through-lane shape 54: stays tag-5 ground class (< 0x38, so the cell
    // template cannot paint over the ellipse) and its stock quadrant mask
    // is EMPTY — every position is off-kerb.
    for (std::uint32_t r = 0; r < grid.fine_height(); ++r)
        for (std::uint32_t c = 0; c < grid.fine_width(); ++c)
            if (auto* cell = grid.at_mutable(c, r)) cell->shape = 54;

    goc::core::EntityStore empty, flat;
    flat.add(make_prop(5, 5));
    goc::present::IsoView view(grid, *banks.atlas, *banks.tpl);
    view.set_furniture(&*banks.furn);
    view.set_shadow(&*shadow);

    view.set_entities(&empty);
    const auto fb_none = render_view(view, 5, 5, 1.0f, 256, 256);
    view.set_entities(&flat);
    const auto fb_legacy = render_view(view, 5, 5, 1.0f, 256, 256);

    std::array<std::uint8_t, 94> rows{};
    rows[20] = 0x0F;   // kerb bulb: all four quadrants raised
    view.set_walk_quadrants(rows.data());
    const auto fb_drop = render_view(view, 5, 5, 1.0f, 256, 256);

    // Off-quadrant (shape 60, mask 0): the ellipse set translated EXACTLY
    // (0,+3) — same count, same colours, three rows lower.
    std::size_t n_legacy = 0, n_drop = 0, misplaced = 0;
    for (int y = 0; y < fb_legacy.h; ++y)
        for (int x = 0; x < fb_legacy.w; ++x) {
            const std::size_t i =
                static_cast<std::size_t>(y) * fb_legacy.w + x;
            const auto& l = fb_legacy.px[i];
            const auto& n0 = fb_none.px[i];
            const bool lit = l.r != n0.r || l.g != n0.g || l.b != n0.b;
            if (!lit) continue;
            ++n_legacy;
            if (y + 3 >= fb_drop.h) { ++misplaced; continue; }
            const auto& d =
                fb_drop.px[static_cast<std::size_t>(y + 3) * fb_drop.w + x];
            if (d.r != l.r || d.g != l.g || d.b != l.b) ++misplaced;
        }
    for (int y = 0; y < fb_drop.h; ++y)
        for (int x = 0; x < fb_drop.w; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * fb_drop.w + x;
            const auto& d = fb_drop.px[i];
            const auto& n0 = fb_none.px[i];
            if (d.r != n0.r || d.g != n0.g || d.b != n0.b) ++n_drop;
        }
    std::printf("  ellipse px legacy %zu / dropped %zu / misplaced %zu\n",
                n_legacy, n_drop, misplaced);
    EXPECT(n_legacy > 60u);
    EXPECT_EQ(n_drop, n_legacy);
    EXPECT_EQ(misplaced, 0u);

    // Raised quadrant under the entity (shape 20, mask 0x0F, sub 48/48 ->
    // quadrant bit 3): the legacy anchor returns.
    for (std::uint32_t r = 0; r < grid.fine_height(); ++r)
        for (std::uint32_t c = 0; c < grid.fine_width(); ++c)
            if (auto* cell = grid.at_mutable(c, r)) cell->shape = 20;
    goc::present::IsoView v2(grid, *banks.atlas, *banks.tpl);
    v2.set_furniture(&*banks.furn);
    v2.set_shadow(&*shadow);
    v2.set_entities(&flat);
    v2.set_walk_quadrants(rows.data());
    const auto fb_raised = render_view(v2, 5, 5, 1.0f, 256, 256);
    EXPECT_EQ(diff_px(fb_legacy, fb_raised), 0u);
}

GOC_TEST(isoview_door_state_interior_variants) {
    // RE-PINNED by U3-2 (2026-11-12). This test pinned the W20
    // stand-in: a hood walking on a built cell drew its ground floor's
    // variant A (views[2]), a hood standing variant B (views[3]) and the
    // furnished floor 540. Retail keys those grids on the cell alone:
    // 0x5C7430 L452-459 wants cell+0x38 bit 14 (0x529110; set by the fire's
    // block notify 0x528170 @0x5281A4) and the works state +0x38 & 7 in
    // {1, 2}. The vt+204 calls W20 read as "a walk step pushes the door
    // state" (0x5DE990 / 0x5DF4C0 / 0x5E03A0) are calls on the person. So
    // nobody on the cell changes it: the two deltas below are 0 (they were
    // 11415 px and 11387 px at Scene1 (3,1)), as the resident's always was.
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    Banks banks;
    banks.load();
    auto scene = load_grid("Scene1");
    if (!banks.ok || !scene) { std::printf("  [skip] missing banks\n"); return; }

    // A master business cell whose ground-level template ships door-open art.
    int fc = -1, fr = -1;
    for (const auto& c : scene->cells()) {
        if (c.type < 1 || c.type > 10 || c.levels.empty()) continue;
        if (c.master_col != 0xFFFF) continue;
        const int t0 = c.levels[0];
        if (!banks.tpl->valid(t0)) continue;
        if ((*banks.tpl)[static_cast<std::size_t>(t0)].views[2].cols > 0) {
            fc = c.fine_col;
            fr = c.fine_row;
            break;
        }
    }
    EXPECT(fc >= 0);
    if (fc < 0) return;

    goc::core::Entity person;
    person.id = 9002;
    person.kind = goc::core::EntityKind::Person;
    person.raw_tag = 29;   // a hood — a walk-in ACTOR (residents never arm)
    person.fine_col = static_cast<std::uint16_t>(fc);
    person.fine_row = static_cast<std::uint16_t>(fr);
    person.sub_x = 48;
    person.sub_y = 48;
    person.sprite_row = 0xFFFF;   // no doll pixels: isolate the CELL variant
    person.action = static_cast<std::uint8_t>(goc::data::PersonAction::Walk);

    goc::core::EntityStore none, walking, standing;
    walking.add(person);
    person.action = static_cast<std::uint8_t>(goc::data::PersonAction::Stand);
    standing.add(person);

    goc::present::IsoView view(*scene, *banks.atlas, *banks.tpl);
    view.set_furniture(&*banks.furn);
    view.set_entities(&none);
    const auto fb_none = render_view(view, fc, fr, 1.0f, 320, 320);
    view.set_entities(&walking);
    const auto fb_a = render_view(view, fc, fr, 1.0f, 320, 320);
    view.set_entities(&standing);
    const auto fb_b = render_view(view, fc, fr, 1.0f, 320, 320);

    const std::size_t d_a = diff_px(fb_none, fb_a);
    const std::size_t d_b = diff_px(fb_none, fb_b);
    std::printf("  a hood walking %zu px / standing %zu px at (%d,%d)\n",
                d_a, d_b, fc, fr);
    EXPECT_EQ(d_a, 0u);   // U3-2: was > 50 (variant A)
    EXPECT_EQ(d_b, 0u);   // U3-2: was > 50 (variant B + the 540 floor)

    // An ambient RESIDENT on the same cell changes nothing either.
    person.raw_tag = 16;
    goc::core::EntityStore resident;
    resident.add(person);
    view.set_entities(&resident);
    const auto fb_res = render_view(view, fc, fr, 1.0f, 320, 320);
    const std::size_t d_res = diff_px(fb_none, fb_res);
    std::printf("  resident-at-home variant delta %zu px\n", d_res);
    EXPECT_EQ(d_res, 0u);
}
