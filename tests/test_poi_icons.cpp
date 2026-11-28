// T17 medium-map POI art (RA2-05/R-15 art half) — pins for the
// wave-6 render/minimap lane:
//   1. frame-pick semantics (poi_icons.h) against the IDA-adjudicated draw
//      sites 0x4EE5B0 / 0x756FE0 / 0x4A9F60 (LUTs, colour rows, civic map);
//   2. the shipped banks' shapes (Dots.spr 23 fr, Headquarters.spr 39 fr —
//      probe, contact sheets qa6art_probe);
//   3. the type-8 municipal sub-kind byte parse (CellType8 +0x44, deser
//      0x6FD790 "Lot + 1 byte") — Scene1/Scene2 block-centre census matches
//   4. the overview-band POI pass: band gate at kTerritoryTintZoom, icon art
//      drawn upright + position-mirrored in flip mode, frame pick per cell
//      class (civic / HQ circle / gang star).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_grid.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/gang_text.h"
#include "present/views/iso_view.h"
#include "present/views/poi_icons.h"
#include "test_framework.h"

namespace fs = std::filesystem;
namespace poi = goc::present::poi;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)),
                 std::istreambuf_iterator<char>());
}
fs::path gfx() { return fs::path(GOC_GAME_ROOT) / "Graphics"; }

std::optional<goc::core::CityGrid> load_scene_grid(const char* scene) {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" /
                         (std::string(scene) + ".dat"));
    if (!raw) return std::nullopt;
    Bytes d = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(d, secs);
    for (const auto& sec : secs)
        if (sec.id == 2) return goc::core::CityGrid::from_section2(sec.data);
    return std::nullopt;
}

}  // namespace

GOC_TEST(poi_frame_semantics) {
    // Colour rows: bank order red/green/blue/orange; recode binding
    // red/blue/green/yellow -> rows {0, 2, 1, 3} (poi_icons.h header note).
    EXPECT_EQ(poi::gang_colour_row(0), 0);
    EXPECT_EQ(poi::gang_colour_row(1), 2);
    EXPECT_EQ(poi::gang_colour_row(2), 1);
    EXPECT_EQ(poi::gang_colour_row(3), 3);
    // Dots.spr: rings 0-3 = gang rows; police 4, unknown 5, FBI 6; crowd
    // dots 7 + (id & 15) (0x4A9F60 L484-601).
    EXPECT_EQ(poi::dots_ring_gang(1), 2);
    EXPECT_EQ(poi::kDotsRingPolice, 4);
    EXPECT_EQ(poi::kDotsRingUnknown, 5);
    EXPECT_EQ(poi::kDotsRingFbi, 6);
    EXPECT_EQ(poi::dots_crowd(0x12345670u), 7);
    EXPECT_EQ(poi::dots_crowd(0x1234567Fu), 22);
    // Headquarters.spr: HQ circles 9+row (strategic twin 13+row), stars
    // 34+row (twin 17+row) — the kind-10 switch of 0x756FE0 @0x757E00.
    EXPECT_EQ(poi::hq_circle(0), 9);
    EXPECT_EQ(poi::hq_circle(1), 11);
    EXPECT_EQ(poi::hq_circle(1, true), 15);
    EXPECT_EQ(poi::gang_star(2), 35);
    EXPECT_EQ(poi::gang_star(3, true), 20);
    // Civic icon switch (0x756FE0/0x4A9F60 cases 0..0xC): Railroad Terminal
    // (10) and Water Plant (13) draw NOTHING in the original.
    const int want[14] = {21, 28, 24, 31, 25, 22, 27, 23, 33, 29, -1, 32, 26, -1};
    for (int k = 0; k < 14; ++k) EXPECT_EQ(poi::civic_icon(k), want[k]);
    EXPECT_EQ(poi::civic_icon(-1), -1);
    EXPECT_EQ(poi::civic_icon(14), -1);
    EXPECT_EQ(poi::civic_icon(0xFF), -1);
}

// T22 gang text-colour LUT (wave-7 port): byte_7AF9FC =
// {188, 8, 227, 209} in bank-row order; gang_text.h bakes the game.pal
// resolution. This pins (a) the pal indices, (b) the baked RGBAs against
// the INSTALLED game.pal (bake equivalence — the header constants ARE the
// palette entries), (c) the gang->row indirection matching the poi row
// binding (one gang = one colour family across text and art).
GOC_TEST(gang_text_lut_bake_equivalence) {
    namespace gp = goc::present;
    // (c) indirection — same rows as the Dots/Headquarters art picks.
    for (int g = 0; g < 4; ++g) {
        const auto want = gp::kGangTextRowRgba[poi::gang_colour_row(g)];
        const auto got = gp::gang_text_colour(static_cast<std::size_t>(g));
        EXPECT_EQ(got.r, want.r);
        EXPECT_EQ(got.g, want.g);
        EXPECT_EQ(got.b, want.b);
    }
    // (a)+(b) against the install.
    std::error_code ec;
    if (!fs::exists(gfx() / "game.pal", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((gfx() / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    for (int row = 0; row < 4; ++row) {
        const auto live = (*pal)[gp::kGangTextPalIndex[row]];
        const auto baked = gp::kGangTextRowRgba[row];
        EXPECT_EQ(live.r, baked.r);
        EXPECT_EQ(live.g, baked.g);
        EXPECT_EQ(live.b, baked.b);
    }
}

GOC_TEST(poi_banks_shapes) {
    std::error_code ec;
    if (!fs::exists(gfx() / "game.pal", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((gfx() / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto dots = goc::assets::SpriteBank::load((gfx() / "Dots.spr").string(),
                                              *pal);
    auto hq = goc::assets::SpriteBank::load(
        (gfx() / "Headquarters.spr").string(), *pal);
    EXPECT(dots.has_value());
    EXPECT(hq.has_value());
    if (!dots || !hq) return;
    // Dots.spr: 23 frames — fr 0-6 6x6 rings, fr 7-22 4x4 crowd dots.
    EXPECT_EQ(dots->size(), 23u);
    for (std::size_t i = 0; i <= 6 && i < dots->size(); ++i) {
        EXPECT_EQ((*dots)[i].w, 6);
        EXPECT_EQ((*dots)[i].h, 6);
    }
    for (std::size_t i = 7; i < dots->size(); ++i) {
        EXPECT_EQ((*dots)[i].w, 4);
        EXPECT_EQ((*dots)[i].h, 4);
    }
    // Headquarters.spr: 39 frames — badges 4-7 ~20px, legend 8 = 28x106,
    // circles/stars/POIs 9-37 = 20x20, fr 38 = 22x22; the strategic twin
    // sets 13-20 carry the (6,6) hotspot.
    EXPECT_EQ(hq->size(), 39u);
    if (hq->size() == 39u) {
        EXPECT_EQ((*hq)[8].w, 28);
        EXPECT_EQ((*hq)[8].h, 106);
        for (std::size_t i = 9; i <= 37; ++i) {
            EXPECT_EQ((*hq)[i].w, 20);
            EXPECT_EQ((*hq)[i].h, 20);
        }
        for (std::size_t i = 13; i <= 20; ++i) {
            EXPECT_EQ((*hq)[i].hotspot_x, 6);
            EXPECT_EQ((*hq)[i].hotspot_y, 6);
        }
        EXPECT_EQ((*hq)[38].w, 22);
        EXPECT_EQ((*hq)[38].h, 22);
    }
}

GOC_TEST(civic_kind_block_centre_census) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    // Census oracle: (reference codec walk).
    // Scene1 block-centre type-8 sub-kinds: one each of 0-8/10/12/13,
    // four Schools (11), NO Public Baths (9). Scene2 swaps 2 -> 9.
    struct Want {
        const char* scene;
        int counts[14];
    } wants[] = {
        {"Scene1", {1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 4, 1, 1}},
        {"Scene2", {1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 4, 1, 1}},
    };
    for (const Want& w : wants) {
        auto grid = load_scene_grid(w.scene);
        EXPECT(grid.has_value());
        if (!grid) continue;
        int got[14] = {};
        int stray = 0;   // type-8 centre with sub-kind outside 0..13
        for (std::uint32_t br = 0; br < grid->height(); ++br)
            for (std::uint32_t bc = 0; bc < grid->width(); ++bc) {
                const goc::core::Cell* c = grid->at(bc * 5 + 2, br * 5 + 2);
                if (!c || c->type != 8) continue;
                if (c->civic_kind < 14)
                    ++got[c->civic_kind];
                else
                    ++stray;
            }
        for (int k = 0; k < 14; ++k) EXPECT_EQ(got[k], w.counts[k]);
        EXPECT_EQ(stray, 0);
        // Only municipal (type 8) and charity (type 7: 0x55E810's +0x44, 0x55EBD0) cells carry a
        // sub-kind; a charity's is one of 0x55EBD0's three.
        for (const goc::core::Cell& c : grid->cells()) {
            if (c.type != 8 && c.type != 7) EXPECT_EQ(c.civic_kind, 0xFFu);
            if (c.type == 7) EXPECT(c.civic_kind <= 2u);
        }
    }
}

// ---- overview-band render pins -------------------------------------------

namespace {

constexpr int kW = 400, kH = 300;
constexpr goc::assets::Rgba kBg{10, 12, 18, 255};

// Synthetic city: flat template-1 ground everywhere (uniform at any zoom, so
// flip equality is exact), with POI features stamped on block centres.
struct PoiRig {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::SpriteBank> hq;

    bool load() {
        std::error_code ec;
        if (!fs::exists(gfx() / "game.pal", ec)) return false;
        pal = goc::assets::Palette::load_jasc((gfx() / "game.pal").string());
        if (!pal) return false;
        atlas = goc::assets::TileBank::load_locations(
            (gfx() / "Map Graphics" / "locations.tyl").string(), *pal);
        tpl = goc::assets::LocationsDat::load(
            (gfx() / "Map Graphics" / "locations.dat").string());
        hq = goc::assets::SpriteBank::load(
            (gfx() / "Headquarters.spr").string(), *pal);
        return atlas && tpl && hq;
    }

    static goc::core::CityGrid make_grid(int civic_bc, int civic_br,
                                         int civic_kind, int star_bc,
                                         int star_br, int hq_bc, int hq_br,
                                         int hq_gang) {
        constexpr std::uint32_t bw = 4, bh = 4;
        std::vector<goc::core::Cell> cells;
        for (std::uint32_t blk = 0; blk < bw * bh; ++blk) {
            const std::uint32_t bc = blk % bw, br = blk / bw;
            for (std::uint32_t sub = 0; sub < 25; ++sub) {
                goc::core::Cell c;
                c.type = 0;
                c.cls = goc::core::CellClass::EmptyLot;
                c.fine_col = static_cast<std::uint16_t>(bc * 5 + sub % 5);
                c.fine_row = static_cast<std::uint16_t>(br * 5 + sub / 5);
                c.levels = {1};
                c.level_lifts = {0};
                const bool centre = (sub % 5 == 2 && sub / 5 == 2);
                if (centre && static_cast<int>(bc) == civic_bc &&
                    static_cast<int>(br) == civic_br && civic_kind >= 0) {
                    c.type = 8;
                    c.cls = goc::core::CellClass::Variant8;
                    c.civic_kind = static_cast<std::uint8_t>(civic_kind);
                }
                if (centre && static_cast<int>(bc) == star_bc &&
                    static_cast<int>(br) == star_br) {
                    c.type = 3;
                    c.cls = goc::core::CellClass::Business;
                    c.runner_gang = 1;   // gang site -> star fr 34+row(1)=36
                }
                if (centre && static_cast<int>(bc) == hq_bc &&
                    static_cast<int>(br) == hq_br) {
                    c.type = 2;
                    c.cls = goc::core::CellClass::Building;
                    goc::core::CellPremises pr;
                    pr.ill_type = 10;    // the HQ office
                    pr.owner_gang = static_cast<std::int8_t>(hq_gang);
                    c.premises = pr;
                }
                cells.push_back(c);
            }
        }
        return goc::core::CityGrid::from_generated(bw, bh, std::move(cells),
                                                   {}, {});
    }

    goc::present::Framebuffer render(const goc::core::CityGrid& grid,
                                     int focus_c, int focus_r, float zoom,
                                     bool flipped) const {
        goc::present::IsoView view(grid, *atlas, *tpl);
        goc::present::Camera cam;
        cam.set_zoom(zoom);
        int sx, sy;
        goc::present::IsoView::cell_to_iso(focus_c, focus_r, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48),
                      static_cast<float>(sy + 16));
        cam.set_flipped(flipped);
        goc::present::Framebuffer fb;
        fb.w = kW;
        fb.h = kH;
        fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
        view.render(fb, cam);
        return fb;
    }
};

bool same_px(const goc::assets::Rgba& a, const goc::assets::Rgba& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

struct Mask {
    int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
    long long cx = 0, cy = 0, n = 0;
    bool empty() const { return n == 0; }
    double cxf() const { return n ? static_cast<double>(cx) / n : -1.0; }
    double cyf() const { return n ? static_cast<double>(cy) / n : -1.0; }
};
Mask diff_mask(const goc::present::Framebuffer& a,
               const goc::present::Framebuffer& b) {
    Mask m;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kW + x;
            if (same_px(a.px[i], b.px[i])) continue;
            m.x0 = std::min(m.x0, x);
            m.y0 = std::min(m.y0, y);
            m.x1 = std::max(m.x1, x);
            m.y1 = std::max(m.y1, y);
            m.cx += x;
            m.cy += y;
            ++m.n;
        }
    return m;
}

}  // namespace

GOC_TEST(street_view_draws_no_building_icons) {
    // User report 2026-11-12: the zoomed-out street view drew Headquarters.spr
    // building icons (civic icons, gang-HQ circles, gang-site stars) over the
    // city. Retail draws them only in its Rooftop view (0x756FE0) and the
    // squad-watch window (0x4A9F60); its street view has a fixed zoom and no
    // such pass. The frame picks above (poi_frame_semantics) stay: the
    // Rooftop window, the City Plan window and the book's city map use them.
    // Here: a City Hall on the focus block, a gang-1 site and a gang-2 HQ next
    // to it; at every zoom, plain and flipped, none of their icon frames
    // (21 the City Hall flag, 36 the gang-1 star, 10 the gang-2 circle) is
    // painted where the old pass put it.
    PoiRig rig;
    if (!rig.load()) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::core::CityGrid grid = PoiRig::make_grid(1, 1, 0, 2, 1, 1, 2, 2);
    const int fc = 1 * 5 + 2, fr = 1 * 5 + 2;
    // Fraction of an icon's opaque pixels found, unchanged, at the point the
    // removed pass would have drawn it (block-centre master cell, screen
    // space, dest = pos - (hot + (dim+1)/2)).
    const auto icon_share = [&](const goc::present::Framebuffer& fbuf,
                                std::size_t frame, int bc, int br, float z,
                                bool flipped) {
        const goc::assets::Sprite& s = (*rig.hq)[frame];
        int ax, ay, fx, fy;
        goc::present::IsoView::cell_to_iso(bc * 5 + 2, br * 5 + 2, ax, ay);
        goc::present::IsoView::cell_to_iso(fc, fr, fx, fy);
        const float sgn = flipped ? -1.0f : 1.0f;
        const float px_c = kW * 0.5f + sgn * ((ax + 48) - (fx + 48)) * z;
        const float py_c = kH * 0.5f + sgn * ((ay + 16) - (fy + 16)) * z;
        const int dx0 = static_cast<int>(px_c) - (s.hotspot_x + (s.w + 1) / 2);
        const int dy0 = static_cast<int>(py_c) - (s.hotspot_y + (s.h + 1) / 2);
        int match = 0, opq = 0;
        for (int py = 0; py < s.h; ++py)
            for (int px = 0; px < s.w; ++px) {
                const goc::assets::Rgba sp =
                    s.pixels[static_cast<std::size_t>(py) * s.w + px];
                if (sp.a == 0) continue;
                const int ox = dx0 + px, oy = dy0 + py;
                if (ox < 0 || oy < 0 || ox >= kW || oy >= kH) continue;
                ++opq;
                if (same_px(fbuf.px[static_cast<std::size_t>(oy) * kW + ox], sp))
                    ++match;
            }
        return opq > 0 ? static_cast<double>(match) / opq : 0.0;
    };
    for (float z : {0.25f, 0.5f})
        for (bool flipped : {false, true}) {
            const auto fb = rig.render(grid, fc, fr, z, flipped);
            EXPECT(icon_share(fb, 21, 1, 1, z, flipped) < 0.5);
            EXPECT(icon_share(fb, 36, 2, 1, z, flipped) < 0.5);
            EXPECT(icon_share(fb, 10, 1, 2, z, flipped) < 0.5);
        }
}

// ---- MEDMAP vehicle frames (part c; the Rooftop window's) -----

GOC_TEST(medmap_frame_semantics) {
    // The two retail mobile passes agree byte-for-byte (rooftop 0x756FE0
    // @0x75821B/0x7582B2/0x758356, squad-watch 0x4A9F60 @0x4AA7A6/0x4AA837/
    // 0x4AA8D5) — these pins are the decompiled switch, case by case.
    // Thing type 12 (car family A), base by furniture type rec (word +0xC):
    // 8 -> 0x50, 16 -> 0x40, 17 -> 0x30, 18 -> 0x20, other recs (9-15) 0x50;
    // frame = base + ((facing + 8) & 15).
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 8, 8), 80);
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 8, 0), 88);
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 8, 15), 87);   // wrap (23 & 15)
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 16, 8), 64);
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 17, 8), 48);
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 18, 8), 32);
    EXPECT_EQ(poi::medmap_vehicle_frame(12, 12, 8), 80);   // default arm
    // Thing type 13 (car family B): rec 9 -> 0, 13 -> 0x60, 14 -> 0x10,
    // else 0.
    EXPECT_EQ(poi::medmap_vehicle_frame(13, 9, 8), 0);
    EXPECT_EQ(poi::medmap_vehicle_frame(13, 13, 8), 96);
    EXPECT_EQ(poi::medmap_vehicle_frame(13, 14, 8), 16);
    EXPECT_EQ(poi::medmap_vehicle_frame(13, 8, 8), 0);     // else arm
    // Thing type 8 (boulevard tram): 0x70 + ((facing + 1) & 1) — the long
    // pair only. Recode axis rows: 0 = E-W -> 113 (21x7), 1 = N-S -> 112.
    EXPECT_EQ(poi::medmap_vehicle_frame(8, 7, 0), 113);
    EXPECT_EQ(poi::medmap_vehicle_frame(8, 7, 1), 112);
    // El-train cars (9/10) route to the retail jump-table default: no blip.
    EXPECT_EQ(poi::medmap_vehicle_frame(9, 6, 0), -1);
    EXPECT_EQ(poi::medmap_vehicle_frame(10, 6, 0), -1);
    EXPECT_EQ(poi::medmap_vehicle_frame(16, 0, 0), -1);    // person tag
}

GOC_TEST(medmap_bank_shape) {
    auto pal = goc::assets::Palette::load_jasc((gfx() / "game.pal").string());
    if (!pal) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto bank = goc::assets::SpriteBank::load(
        (gfx() / "MEDMAP_VEHICLES.spr").string(), *pal);
    EXPECT(bank.has_value());
    if (!bank) return;
    // 120 frames (probe): 7 x 16-facing car
    // rows (0-111, all <= 15x15) + 4 long train/tram pairs (112-119); only
    // the first pair is live (frame pick never passes 113).
    EXPECT_EQ(bank->size(), 120u);
    if (bank->size() != 120u) return;
    for (std::size_t i = 0; i < 112; ++i) {
        EXPECT((*bank)[i].w >= 5 && (*bank)[i].w <= 15);
        EXPECT((*bank)[i].h >= 5 && (*bank)[i].h <= 15);
    }
    EXPECT_EQ((*bank)[112].w, 7);    // N-S tram blip
    EXPECT_EQ((*bank)[112].h, 20);
    EXPECT_EQ((*bank)[113].w, 21);   // E-W tram blip
    EXPECT_EQ((*bank)[113].h, 7);
}

GOC_TEST(street_view_draws_no_vehicle_blips) {
    // User report 2026-11-12: the zoomed-out street view drew MEDMAP vehicle
    // blips over the cars. Retail draws MEDMAP_VEHICLES only in its Rooftop
    // view (0x756FE0) and the squad-watch window (0x4A9F60); its street view
    // has a fixed zoom and no such pass. The street render (IsoView::render)
    // must draw nothing for a vehicle at any zoom: the same frame with and
    // without the cars in the wired entity store. (The frame table above is
    // kept: the Rooftop window and the book's city map still use it.)
    PoiRig rig;
    if (!rig.load()) {
        std::printf("  [skip] no install\n");
        return;
    }
    goc::core::CityGrid grid = PoiRig::make_grid(-1, -1, -1, -1, -1, -1, -1, 0);
    const int fc = 1 * 5 + 2, fr = 1 * 5 + 2;
    goc::core::EntityStore cars, none;
    {
        goc::core::Entity car;
        car.id = 42;
        car.kind = goc::core::EntityKind::Vehicle;
        car.raw_tag = 12;
        car.sprite_row = 8;
        car.facing = 4;
        car.fine_col = static_cast<std::uint16_t>(fc);
        car.fine_row = static_cast<std::uint16_t>(fr);
        car.sub_x = 48;
        car.sub_y = 48;
        cars.add(car);
        goc::core::Entity tram = car;   // a boulevard tram (frames 112/113)
        tram.id = 43;
        tram.raw_tag = 8;
        tram.sprite_row = 7;
        tram.facing = 0;
        tram.fine_col = static_cast<std::uint16_t>(fc + 2);
        cars.add(tram);
    }
    const auto render = [&](const goc::core::EntityStore& ents, float zoom,
                            bool flipped) {
        goc::present::IsoView view(grid, *rig.atlas, *rig.tpl);
        view.set_entities(&ents);
        goc::present::Camera cam;
        cam.set_zoom(zoom);
        int sx, sy;
        goc::present::IsoView::cell_to_iso(fc, fr, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48),
                      static_cast<float>(sy + 16));
        cam.set_flipped(flipped);
        goc::present::Framebuffer fb;
        fb.w = kW;
        fb.h = kH;
        fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
        view.render(fb, cam);
        return fb;
    };
    for (float z : {0.25f, 0.5f, 1.0f})
        for (bool flipped : {false, true})
            EXPECT(diff_mask(render(none, z, flipped),
                             render(cars, z, flipped)).empty());
}
