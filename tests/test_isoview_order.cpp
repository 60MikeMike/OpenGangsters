// Regressions for the two city-scene "mess" root causes:
//
// 1. Section-2 in-block walk order. Slot i within a 5x5 block is
//    (subCol = i%5, subRow = i/5) — ROW-major. The old /5-%5 swap transposed
//    every block: the el-track overlay smeared into a dashed 5-column
//    patchwork, lane arrows pointed across their streets, sidewalk/median
//    art ran perpendicular. Locked here by three data invariants that only
//    hold in the correct orientation (proofs,
//    probe_masterlink.py, probe_laneaxis.py):
//      a. the tag-7 rail overlay occupies exactly ONE fine column — the
//         engine fence column 5*map[183]+2 — as a continuous line;
//      b. every secondary cell's master link resolves to a primary cell;
//      c. every directed-lane road cell continues into road along its axis.
//
// 2. Painter's order (09_iso_composition §2): the elevated-track overlay
//    (tag 7) composites IN FRONT of all content at or east of the fence
//    column and BEHIND content west of it. Locked by a pixel probe: the
//    trestle deck at Scene1 (132,8) must survive compositing where the
//    5-storey building at (133,8) overlaps it.
//
// 3. Mobile-vs-prop layering (the "car cuts off under a shadow / tree"
//    report): tag-4 ground slices (tree pits, lamp shadows) always paint
//    UNDER mobiles, and standing prop parts order against mobiles by the
//    shared depth key — prop in front only when its anchor is south of
//    the mobile's. Track pieces (deck + el-cars) instead stay in front of
//    every mobile of their band (matrix rows 6 vs 7/8 — see RA2-01).
//    Locked by synthetic single-cell scenes (deterministic placements,
//    no traffic dependence).
//
// 4. Tag-5/tag-2 style-byte rule (RenderEntry_initFromCell 0x71FDF0,
//): type-0 cells with style byte (+0x29, `Cell::shape`)
//    >= 0x38 — grass/park and river pieces — are tag-2 CONTENT, not
//    ground: mobiles depth-order against them instead of always painting
//    on top.
//
// 5. Selection rings / status markers (sub_5C8F80 §5.5):
//    the marker bank = furniture type record 33 (closed
//    statically); local-gang rings, the 6-phase selection pulse, and the
//    incident/FBI markers draw at the unit anchor under the sprite.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"
#include "util/png.h"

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
}  // namespace

GOC_TEST(section2_row_major_walk_invariants) {
    std::error_code ec;
    if (!fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto grid = load_grid("Scene1");
    EXPECT(grid.has_value());
    if (!grid) return;

    // a. Rail overlay = ONE continuous fine column at the fence column.
    std::set<int> rail_cols;
    std::set<int> rail_rows;
    for (const auto& c : grid->cells())
        if (c.ground_overlay != 0xFF) {
            rail_cols.insert(c.fine_col);
            rail_rows.insert(c.fine_row);
        }
    EXPECT_EQ(rail_cols.size(), 1u);          // transposed walk gave 5 columns
    EXPECT(rail_rows.size() >= 150u);         // continuous line down the map
    if (!rail_cols.empty()) {
        const int col = *rail_cols.begin();
        EXPECT_EQ(col, 5 * (col / 5) + 2);    // railCol = 5*map[183] + 2
    }

    // b. Master links resolve, and the master is itself primary.
    std::size_t secondaries = 0, bad_master = 0;
    for (const auto& c : grid->cells()) {
        if (c.master_col == 0xFFFF) continue;
        ++secondaries;
        const goc::core::Cell* m = grid->at(c.master_col, c.master_row);
        if (!m || m->master_col != 0xFFFF) ++bad_master;
    }
    std::printf("  rail col x%zu rows %zu; secondaries %zu bad-master %zu\n",
                rail_cols.size(), rail_rows.size(), secondaries, bad_master);
    EXPECT(secondaries > 2000u);
    EXPECT_EQ(bad_master, 0u);                // 88%% dangled when transposed

    // c. Directed lanes continue into road along their own axis.
    std::size_t lanes = 0, discontinuous = 0;
    const auto is_road = [&](int fc, int fr) {
        const goc::core::Cell* c = grid->at(static_cast<std::uint32_t>(fc),
                                            static_cast<std::uint32_t>(fr));
        return c && c->cls == goc::core::CellClass::Road;
    };
    for (const auto& c : grid->cells()) {
        if (c.cls != goc::core::CellClass::Road) continue;
        const std::uint8_t s = c.shape;
        int dx = 0, dy = 0;
        if (s == 0 || s == 1 || s == 8 || s == 9) dy = 1;        // N-S lanes
        else if (s == 2 || s == 3 || s == 10 || s == 11) dx = 1; // E-W lanes
        else continue;
        ++lanes;
        if (!is_road(c.fine_col + dx, c.fine_row + dy) &&
            !is_road(c.fine_col - dx, c.fine_row - dy))
            ++discontinuous;
    }
    std::printf("  directed lanes %zu, axis-discontinuous %zu\n", lanes,
                discontinuous);
    EXPECT(lanes > 300u);
    // A handful of lanes legitimately butt into a type-6 crossroad centre
    // (not cls Road); the transposed walk dead-ended 22% of them (79/354).
    EXPECT(discontinuous * 50 <= lanes);
}

GOC_TEST(isoview_track_composites_over_east_content) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto grid = load_grid("Scene1");
    EXPECT(grid.has_value());
    if (!grid) return;
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) { std::printf("  [skip] no palette\n"); return; }
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!atlas || !tpl) { std::printf("  [skip] no location banks\n"); return; }

    goc::present::IsoView view(*grid, *atlas, *tpl);

    // Probe cell: Scene1 (132,8) — a b6=0 trestle piece with a 5-storey
    // building immediately east at (133,8) whose art overlaps the deck. All
    // same-band cells that may legally paint OVER the track (west of the
    // fence, i.e. (129,11)/(130,11) on the near diagonals) only reach the
    // trestle's leg rows, so the upper-deck probe zone below is theirs-free.
    constexpr int kFc = 132, kFr = 8;
    const goc::core::Cell* probe_cell = grid->at(kFc, kFr);
    EXPECT(probe_cell != nullptr);
    if (!probe_cell) return;
    EXPECT_EQ(static_cast<int>(probe_cell->ground_overlay), 0);
    const goc::core::Cell* east = grid->at(kFc + 1, kFr);
    EXPECT(east && east->levels.size() >= 4);   // the occluder that must lose

    const int a3 = 3 * (kFc + kFr);             // 420
    const int num = 3 * (kFr - kFc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;   // -186

    const goc::assets::Rgba bg{10, 12, 18, 255};
    constexpr int kW = 512, kH = 512;
    goc::present::Camera cam;
    // Zone (see below) sits ~8 rows above the anchor; bias the focus up so it
    // lands mid-frame.
    cam.set_focus(static_cast<float>(32 * a3 + 48),
                  static_cast<float>(32 * (a4 - 5) + 16));

    goc::present::Framebuffer fb;
    fb.w = kW;
    fb.h = kH;
    fb.px.assign(static_cast<std::size_t>(kW) * kH, bg);
    view.render(fb, cam);

    // Reference: the track stream alone (overlay templates of the rail cells
    // around the probe), composited in stream order (depth = row ascending)
    // with the exact draw_template placement math.
    goc::present::Framebuffer ref;
    ref.w = kW;
    ref.h = kH;
    ref.px.assign(static_cast<std::size_t>(kW) * kH, bg);
    for (int r = 0; r <= 24; ++r) {
        const goc::core::Cell* c = grid->at(kFc, static_cast<std::uint32_t>(r));
        if (!c || c->ground_overlay == 0xFF) continue;
        const int ov = goc::present::IsoView::overlay_template(c->ground_overlay);
        if (ov < 0 || !tpl->valid(ov)) continue;
        const int ca3 = 3 * (kFc + r);
        const int cnum = 3 * (r - kFc);
        const int ca4 = (cnum >= 0) ? (cnum + 1) / 2 : cnum / 2;
        const goc::assets::TemplateGrid& g =
            (*tpl)[static_cast<std::size_t>(ov)].views[0];
        for (std::int32_t gc = 0; gc < g.cols; ++gc) {
            const int G = ca3 + gc;
            const int even = (gc & 1) == 0 ? 1 : 0;
            const int v51 = (ca3 & 1) ? 0 : even - 1;
            const auto& col = g.grid[static_cast<std::size_t>(gc)];
            for (std::size_t gr = 0; gr < col.size(); ++gr) {
                const std::int32_t at = col[gr];
                if (at <= 0 || static_cast<std::size_t>(at) >= atlas->size()) continue;
                const int row = ca4 - (g.rows - even) - v51 + static_cast<int>(gr);
                float fx, fy;
                cam.world_to_screen(static_cast<float>(32 * G),
                                    static_cast<float>(32 * row - 16 * (G & 1)),
                                    static_cast<float>(kW), static_cast<float>(kH),
                                    fx, fy);
                ref.blit_scaled((*atlas)[static_cast<std::size_t>(at)], fx, fy, 1.0f);
            }
        }
    }

    // Probe zone: the trestle's upper-deck band, east half only — world
    // x in [32*(a3+3), 32*(a3+6)), y in [32*(a4-8), 32*(a4-5)).
    float zx0, zy0, zx1, zy1;
    cam.world_to_screen(static_cast<float>(32 * (a3 + 3)),
                        static_cast<float>(32 * (a4 - 8)),
                        static_cast<float>(kW), static_cast<float>(kH), zx0, zy0);
    cam.world_to_screen(static_cast<float>(32 * (a3 + 6)),
                        static_cast<float>(32 * (a4 - 5)),
                        static_cast<float>(kW), static_cast<float>(kH), zx1, zy1);
    std::size_t deck_px = 0, wrong = 0;
    for (int y = static_cast<int>(zy0); y < static_cast<int>(zy1); ++y) {
        if (y < 0 || y >= kH) continue;
        for (int x = static_cast<int>(zx0); x < static_cast<int>(zx1); ++x) {
            if (x < 0 || x >= kW) continue;
            const std::size_t i = static_cast<std::size_t>(y) * kW + x;
            const goc::assets::Rgba& rp = ref.px[i];
            if (rp.r == bg.r && rp.g == bg.g && rp.b == bg.b) continue;
            ++deck_px;
            const goc::assets::Rgba& fp = fb.px[i];
            if (fp.r != rp.r || fp.g != rp.g || fp.b != rp.b) ++wrong;
        }
    }
    std::printf("  deck probe: %zu px, %zu overpainted\n", deck_px, wrong);
    EXPECT(deck_px > 500u);   // the zone genuinely contains deck art
    EXPECT_EQ(wrong, 0u);     // and content east of the fence never covers it
}

// ---------------------------------------------------------------------------
// Synthetic mobile-vs-prop layering rig. One 2x2-block flat grid; a vehicle
// and a prop placed at controlled sub-cell offsets; four renders (ground /
// +prop / +car / full) isolate each layer's pixels so the overlap can be
// asserted pixel-exactly.
namespace {

constexpr int kW = 256, kH = 256;
const goc::assets::Rgba kBg{7, 9, 13, 255};

struct LayerRig {
    const goc::assets::TileBank* atlas;
    const goc::assets::LocationsDat* tpl;
    const goc::assets::FurnitureBank* bank;
    std::vector<goc::core::Cell> base_cells;
    std::uint32_t bw = 2, bh = 2;

    // Dense block-major flat grid (type 0, ground template 1 everywhere).
    void build_base() {
        base_cells.clear();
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
                base_cells.push_back(c);
            }
        }
    }

    goc::core::CityGrid make_grid(const goc::core::CellProp* prop, int pc, int pr,
                                  std::uint8_t overlay, int oc, int orow) const {
        std::vector<goc::core::Cell> cells = base_cells;
        for (goc::core::Cell& c : cells) {
            if (prop && c.fine_col == pc && c.fine_row == pr) c.props = {*prop};
            if (overlay != 0xFF && c.fine_col == oc && c.fine_row == orow)
                c.ground_overlay = overlay;
        }
        return goc::core::CityGrid::from_generated(bw, bh, std::move(cells), {}, {});
    }

    // Render grid+entities with the camera centred on a fine cell.
    goc::present::Framebuffer render(const goc::core::CityGrid& grid,
                                     const goc::core::EntityStore* ents,
                                     int focus_c = 5, int focus_r = 5) const {
        goc::present::IsoView view(grid, *atlas, *tpl);
        view.set_furniture(bank);
        if (ents) view.set_entities(ents);
        goc::present::Camera cam;
        int sx, sy;
        goc::present::IsoView::cell_to_iso(focus_c, focus_r, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        goc::present::Framebuffer fb;
        fb.w = kW;
        fb.h = kH;
        fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
        view.render(fb, cam);
        return fb;
    }
};

goc::core::Entity make_car(int fc, int fr, int sub_x, int sub_y) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Vehicle;
    e.raw_tag = 13;
    e.fine_col = static_cast<std::uint16_t>(fc);
    e.fine_row = static_cast<std::uint16_t>(fr);
    e.sub_x = static_cast<std::int8_t>(sub_x);
    e.sub_y = static_cast<std::int8_t>(sub_y);
    e.sprite_row = 9;   // furniture type 9: 16-facing car
    e.facing = 4;
    return e;
}

bool same_px(const goc::assets::Rgba& a, const goc::assets::Rgba& b) {
    return a.r == b.r && a.g == b.g && a.b == b.b;
}

void mask_bbox(const goc::present::Framebuffer& a,
               const goc::present::Framebuffer& b, const char* name) {
    int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            const std::size_t i = static_cast<std::size_t>(y) * kW + x;
            if (same_px(a.px[i], b.px[i])) continue;
            x0 = std::min(x0, x); y0 = std::min(y0, y);
            x1 = std::max(x1, x); y1 = std::max(y1, y);
        }
    std::printf("    %s bbox: [%d,%d]..[%d,%d]\n", name, x0, y0, x1, y1);
}

// Compare the full composite against per-layer references inside the
// car/prop overlap: `car_on_top` says which reference must win there.
void check_overlap(const goc::present::Framebuffer& ground,
                   const goc::present::Framebuffer& with_prop,
                   const goc::present::Framebuffer& with_car,
                   const goc::present::Framebuffer& full, bool car_on_top,
                   const char* label, std::size_t min_overlap) {
    std::size_t overlap = 0, wrong = 0;
    for (std::size_t i = 0; i < full.px.size(); ++i) {
        const bool car_px = !same_px(with_car.px[i], ground.px[i]);
        const bool prop_px = !same_px(with_prop.px[i], ground.px[i]);
        if (!car_px || !prop_px) continue;
        ++overlap;
        const goc::assets::Rgba& want =
            car_on_top ? with_car.px[i] : with_prop.px[i];
        if (!same_px(full.px[i], want)) ++wrong;
    }
    std::printf("  %s: overlap %zu px, wrong %zu\n", label, overlap, wrong);
    if (overlap < min_overlap) {
        mask_bbox(with_car, ground, "car");
        mask_bbox(with_prop, ground, "prop");
    }
    EXPECT(overlap >= min_overlap);
    EXPECT_EQ(wrong, 0u);
}

}  // namespace

GOC_TEST(isoview_mobile_prop_shadow_layering) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    LayerRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();

    // Round-canopy tree (type 30, kind 1): d0 = canopy 113, d1 = ground
    // slice 115-118. Anchor spans: canopy y [anchor-100, anchor-10],
    // slice y [anchor-29, anchor+4] — both overlap a car whose anchor sits
    // 30-60 px deeper on the same diagonal.
    goc::core::CellProp tree;
    tree.type_idx = 30;
    tree.kind = 1;
    tree.facing = 1;
    tree.sub_x = 48;
    tree.sub_y = 24;

    // Case 1+2 — car SOUTH of the tree on the same cell (deeper diagonal:
    // dw car = +24 > dw tree = -24): the car must paint over BOTH the tag-4
    // ground slice and the standing canopy.
    {
        goc::core::EntityStore cars;
        cars.add(make_car(5, 5, 48, 72));
        const auto grid_g = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);
        const auto grid_p = rig.make_grid(&tree, 5, 5, 0xFF, 0, 0);
        const auto ground = rig.render(grid_g, nullptr);
        const auto with_prop = rig.render(grid_p, nullptr);
        const auto with_car = rig.render(grid_g, &cars);
        const auto full = rig.render(grid_p, &cars);
        check_overlap(ground, with_prop, with_car, full, /*car_on_top=*/true,
                      "car south of tree (car wins slice+canopy)", 100);
    }

    // Case 3 — car NORTH of the tree (tree deeper: dw tree = +24 > car
    // -24): the standing canopy must paint over the car.
    {
        goc::core::EntityStore cars;
        cars.add(make_car(5, 5, 48, 24));
        goc::core::CellProp tree_s = tree;
        tree_s.sub_y = 72;
        const auto grid_g = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);
        const auto grid_p = rig.make_grid(&tree_s, 5, 5, 0xFF, 0, 0);
        const auto ground = rig.render(grid_g, nullptr);
        const auto with_prop = rig.render(grid_p, nullptr);
        const auto with_car = rig.render(grid_g, &cars);
        const auto full = rig.render(grid_p, &cars);
        check_overlap(ground, with_prop, with_car, full, /*car_on_top=*/false,
                      "car north of tree (canopy wins)", 100);
    }

    // Case 4 — lamp shadow (type 0 streetlamp, d1 = cast shadow slice):
    // the flat shadow decal must stay under a car passing over it even at
    // an exact depth TIE (car dw = lamp dw = +24), where the matrix keeps
    // STANDING content in front of the mobile — i.e. depth/tie ordering
    // alone would paint the whole lamp (shadow included) over the car; the
    // tag-4 slab rule must split the shadow out UNDER it. The probe only
    // asserts inside the shadow slice's own pixels below the pole foot.
    {
        goc::core::EntityStore cars;
        cars.add(make_car(5, 5, 48, 72));
        goc::core::CellProp lamp;
        lamp.type_idx = 0;
        lamp.kind = 2;
        lamp.facing = 2;
        lamp.sub_x = 24;
        lamp.sub_y = 48;
        const auto grid_g = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);
        const auto grid_p = rig.make_grid(&lamp, 5, 5, 0xFF, 0, 0);
        const auto ground = rig.render(grid_g, nullptr);
        const auto with_car = rig.render(grid_g, &cars);
        const auto full = rig.render(grid_p, &cars);

        // Shadow-only reference: same lamp with the standing part clipped
        // out by comparing against a pole-less render is impractical, so
        // approximate: the d1 slice for facing 2 is sprite 5, drawn at the
        // lamp anchor; recompute its box and assert the car wins there.
        const goc::assets::FurnitureSprite& sh = bank->sprite(5);
        int a3 = 3 * (5 + 5);
        int num = 3 * (5 - 5);
        int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
        const int ax = 32 * a3 + lamp.sub_x + lamp.sub_y;
        const int ay = 32 * (a4 - 2) + ((lamp.sub_y - lamp.sub_x) >> 1) + 25 -
                       16 * (a3 & 1);
        const int sel = (sh.wsel != 0) ? sh.wsel : sh.w;
        const int ix = ax + sh.xoff - (sel >> 1);
        const int iy = ay + sh.yoff - sh.ybase;
        goc::present::Camera cam;
        int sx, sy;
        goc::present::IsoView::cell_to_iso(5, 5, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        float fx0, fy0;
        cam.world_to_screen(static_cast<float>(ix), static_cast<float>(iy),
                            static_cast<float>(kW), static_cast<float>(kH),
                            fx0, fy0);
        std::size_t overlap = 0, wrong = 0;
        // Skip the slice's top rows: the lamp's own standing pole foot
        // reaches into them and legitimately wins over the car (depth tie,
        // matrix keeps content in front) — the probe is about the SHADOW.
        for (int y = 6; y < sh.tile.h; ++y) {
            for (int x = 0; x < sh.tile.w; ++x) {
                if (sh.tile.pixels[static_cast<std::size_t>(y) * sh.tile.w + x].a == 0)
                    continue;
                const int px = static_cast<int>(fx0) + x;
                const int py = static_cast<int>(fy0) + y;
                if (px < 0 || py < 0 || px >= kW || py >= kH) continue;
                const std::size_t i = static_cast<std::size_t>(py) * kW + px;
                if (same_px(with_car.px[i], ground.px[i])) continue;  // car absent
                ++overlap;
                if (!same_px(full.px[i], with_car.px[i])) ++wrong;
            }
        }
        std::printf("  car over lamp shadow: overlap %zu px, wrong %zu\n",
                    overlap, wrong);
        if (overlap < 15u) {
            std::printf("    shadow box at screen [%d,%d] w %d h %d\n",
                        static_cast<int>(fx0), static_cast<int>(fy0),
                        sh.tile.w, sh.tile.h);
            mask_bbox(with_car, ground, "car");
        }
        EXPECT(overlap >= 15u);
        EXPECT_EQ(wrong, 0u);
    }

    // Case 5 — el-deck piece (tag-7 template 549, trestle half with
    // ground-level legs) vs mobiles: the matrix's constant rows (6 vs 7/8
    // = tags 7/8 paint first under first-wins) put the TRACK in front of
    // every mobile of its band, wherever the mobile stands — a car south
    // of the trestle clips behind the leg art exactly like one crossing
    // under the arch (RA2-01 fix: the previous depth-gated merge is gone).
    {
        const auto grid_g = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);
        const auto grid_t = rig.make_grid(nullptr, 0, 0, 0x00, 5, 5);

        // Camera per placement keeps both sprites fully inside the window.
        const auto ground_s = rig.render(grid_g, nullptr, 5, 6);
        const auto track_s = rig.render(grid_t, nullptr, 5, 6);
        goc::core::EntityStore south;
        south.add(make_car(5, 6, 24, 24));
        const auto car_s = rig.render(grid_g, &south, 5, 6);
        const auto full_s = rig.render(grid_t, &south, 5, 6);
        check_overlap(ground_s, track_s, car_s, full_s, /*car_on_top=*/false,
                      "car south of deck piece (deck wins, matrix 6v7)", 25);

        // North = up-LEFT on screen; (6,5) shares the deck's art columns so
        // the car body lands inside the girder band one diagonal back.
        const auto ground_n = rig.render(grid_g, nullptr, 6, 5);
        const auto track_n = rig.render(grid_t, nullptr, 6, 5);
        goc::core::EntityStore north;
        north.add(make_car(6, 5, 48, 48));
        const auto car_n = rig.render(grid_g, &north, 6, 5);
        const auto full_n = rig.render(grid_t, &north, 6, 5);
        check_overlap(ground_n, track_n, car_n, full_n, /*car_on_top=*/false,
                      "car north of deck piece (deck wins)", 25);
    }
}

// ---------------------------------------------------------------------------
// RA2-01 regression (synthetic): a track piece far NORTH of a mobile must
// not defer the mobile past the content that occludes it. The buggy merge
// gated every mobile behind the GLOBAL track head by depth
// (mob.dw <= 96*track_head.d); with any deck piece in-window whose depth
// key sits below the mobile's, the mobile skipped the content interleave
// and painted over buildings it stands BEHIND (the Scene1 zoom-1 "ghost
// car on the tenement roof"). Rig: the proven tag-2 slab occlusion (a
// shape-0x38 cell claims the pixels of a car at its own centre — depth
// tie keeps content in front) must hold identically when a deck overlay
// sits far north IN the window (at (9,3): depth key 96*(-6) = -576, well
// below the car's -192 — exactly the poisoned-gate configuration).
GOC_TEST(isoview_ra201_far_track_never_defers_mobiles) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    LayerRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();

    // Slab cell (8,6) (tag-2 content via shape 0x38); optional deck overlay
    // at (9,3) — rail fence column 5*(9/5)+2 = 7, so slab and car are both
    // east-band entries like the Scene1 repro; (9,3) stays inside the
    // 256x256 window of a camera at (8,6).
    const auto grid_with = [&](bool slab, bool overlay) {
        std::vector<goc::core::Cell> cells = rig.base_cells;
        for (goc::core::Cell& c : cells) {
            if (slab && c.fine_col == 8 && c.fine_row == 6) c.shape = 0x38;
            if (overlay && c.fine_col == 9 && c.fine_row == 3)
                c.ground_overlay = 0;
        }
        return goc::core::CityGrid::from_generated(rig.bw, rig.bh,
                                                   std::move(cells), {}, {});
    };
    goc::core::EntityStore car;
    car.add(make_car(8, 6, 24, 24));   // dw -192, tie vs the slab: slab wins
    const auto visible = [&](const goc::core::CityGrid& g) {
        const auto with = rig.render(g, &car, 8, 6);
        const auto without = rig.render(g, nullptr, 8, 6);
        std::size_t n = 0;
        for (std::size_t i = 0; i < with.px.size(); ++i)
            if (!same_px(with.px[i], without.px[i])) ++n;
        return n;
    };
    const std::size_t car_flat = visible(grid_with(false, false));
    const std::size_t car_slab = visible(grid_with(true, false));
    const std::size_t car_slab_ov = visible(grid_with(true, true));
    std::printf("  car px: flat %zu, slab %zu, slab+far-deck %zu\n", car_flat,
                car_slab, car_slab_ov);
    EXPECT(car_flat > 200u);                // sanity: car fully visible on flat
    EXPECT(car_slab + 30u <= car_flat);     // slab occludes (depth tie)
    EXPECT_EQ(car_slab_ov, car_slab);       // a far deck piece changes nothing
}

// ---------------------------------------------------------------------------
// RA2-01 regression (the committed Scene1 repro): goc_render_scene --scene
// Scene1 --focus 136 70 --ticks 712 painted the ambient car at (135,70)
// sub (95,24) ON the tenement roof at zoom 1 while zoom 2/4 (correctly)
// hid it behind the building. The flip key was the northmost VISIBLE deck
// piece of the rail column — cells (132,66)/(132,67), diagonals s=198/199 —
// whose depth key gated the buggy merge. Assert: at both zooms, and across
// the camera sweep that crosses the flip band, mobiles change NO pixel
// inside the tenement-stack window where the ghost painted (every mobile
// there stands behind the buildings).
GOC_TEST(isoview_ra201_scene1_ghost_car_repro) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto raw = read_file(root / "Scenarios" / "Scene1.dat");
    EXPECT(raw.has_value());
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World world;
    EXPECT(world.load(secs));
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank || !people) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    world.debug_run_ticks(712);   // the committed repro tick (deterministic)
    // S27 (set-up, on main's ruling): the repro car alone, at its committed position, as
    // the far_track rig builds its car. The live store at tick 712 follows the sim's draw
    // stream, which moved with e15e9382 (the L5 hoods' errands, 0x6F22D0 L4068-L4093):
    // the section-14 van 16579 then stands at (135,69) sub (72,72) on the street behind
    // the hipped roof, correctly drawn above the roofline, inside this padded window.
    goc::core::EntityStore repro_car;
    repro_car.add(make_car(135, 70, 95, 24));

    constexpr int kFbW = 1280, kFbH = 720;
    const goc::assets::Rgba bg{10, 12, 18, 255};
    const auto render = [&](float zoom, int focus_c, int focus_r, bool ents) {
        goc::present::IsoView view(*world.grid(), *atlas, *tpl);
        view.set_furniture(&*bank);
        view.set_people(&*people);
        if (ents) view.set_entities(&repro_car);
        view.set_anim_time(712 + world.sim_ticks());
        goc::present::Camera cam;
        cam.set_zoom(zoom);
        int sx, sy;
        goc::present::IsoView::cell_to_iso(focus_c, focus_r, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        goc::present::Framebuffer fb;
        fb.w = kFbW;
        fb.h = kFbH;
        fb.px.assign(static_cast<std::size_t>(kFbW) * kFbH, bg);
        view.render(fb, cam);
        return fb;
    };
    // Tenement-stack window in WORLD px (the ghost painted at iso
    // x 19754..19854, y -3252..-3167; pad a little on every side).
    const float wx0 = 19740.0f, wx1 = 19880.0f;
    const float wy0 = -3270.0f, wy1 = -3150.0f;
    struct Probe {
        float zoom;
        int fc, fr;
    };
    // Zoom pair at the repro focus + the sweep that crosses s=198/199.
    const Probe probes[] = {
        {1.0f, 136, 70}, {2.0f, 136, 70}, {1.0f, 134, 70}, {1.0f, 137, 70},
        {1.0f, 139, 70},
    };
    for (const Probe& p : probes) {
        const auto with = render(p.zoom, p.fc, p.fr, true);
        const auto without = render(p.zoom, p.fc, p.fr, false);
        goc::present::Camera cam;
        cam.set_zoom(p.zoom);
        int sx, sy;
        goc::present::IsoView::cell_to_iso(p.fc, p.fr, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        float px0, py0, px1, py1;
        cam.world_to_screen(wx0, wy0, static_cast<float>(kFbW),
                            static_cast<float>(kFbH), px0, py0);
        cam.world_to_screen(wx1, wy1, static_cast<float>(kFbW),
                            static_cast<float>(kFbH), px1, py1);
        std::size_t mob_px = 0;
        for (int y = std::max(0, static_cast<int>(py0));
             y < std::min(kFbH, static_cast<int>(py1)); ++y)
            for (int x = std::max(0, static_cast<int>(px0));
                 x < std::min(kFbW, static_cast<int>(px1)); ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * kFbW + x;
                if (!same_px(with.px[i], without.px[i])) ++mob_px;
            }
        std::printf("  zoom %.0f focus (%d,%d): mobile px in roof window %zu\n",
                    p.zoom, p.fc, p.fr, mob_px);
        EXPECT_EQ(mob_px, 0u);
    }
}

// ---------------------------------------------------------------------------
// RA2-03 regression (round-1 R-14): map-overview zooms (<= ~0.13) showed
// full-height dark vertical hairlines with a 96-dest-px period — the
// half-open world-box blit dropped the sub-pixel interlock of the diamond
// art, leaving whole dest columns unwritten (background bleed). Fixed by
// the overview-gated one-pixel box extension in Framebuffer::blit_scaled.
// Detector: no interior column may be darker than 72% of its +-2px
// neighbours' mean through the city band.
GOC_TEST(isoview_ra203_overview_zoom_no_hairlines) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto grid = load_grid("Scene1");
    EXPECT(grid.has_value());
    if (!grid) return;
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!pal || !atlas || !tpl) { std::printf("  [skip] no banks\n"); return; }

    goc::present::IsoView view(*grid, *atlas, *tpl);
    constexpr int kVw = 640, kVh = 360;
    goc::present::Camera cam;
    cam.set_zoom(0.12f);
    int sx, sy;
    goc::present::IsoView::cell_to_iso(100, 100, sx, sy);
    cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
    goc::present::Framebuffer fb;
    fb.w = kVw;
    fb.h = kVh;
    fb.px.assign(static_cast<std::size_t>(kVw) * kVh,
                 goc::assets::Rgba{10, 12, 18, 255});
    view.render(fb, cam);

    // Column brightness means across the mid band (avoids map edges).
    std::vector<double> mean(kVw, 0.0);
    constexpr int kYy0 = 40, kYy1 = 320;
    for (int x = 0; x < kVw; ++x) {
        double s = 0.0;
        for (int y = kYy0; y < kYy1; ++y) {
            const goc::assets::Rgba& p =
                fb.px[static_cast<std::size_t>(y) * kVw + x];
            s += p.r + p.g + p.b;
        }
        mean[static_cast<std::size_t>(x)] = s / (kYy1 - kYy0);
    }
    std::size_t hairlines = 0;
    for (int x = 10; x < kVw - 10; ++x) {
        const double nb = (mean[static_cast<std::size_t>(x - 2)] +
                           mean[static_cast<std::size_t>(x + 2)]) *
                          0.5;
        if (mean[static_cast<std::size_t>(x)] < nb * 0.72) ++hairlines;
    }
    std::printf("  overview z0.12: %zu hairline column(s)\n", hairlines);
    EXPECT_EQ(hairlines, 0u);
}

// ---------------------------------------------------------------------------
// RA3-02 regression: the SAME edge-texel skip that caused the overview
// hairlines bites at interactive fractional zooms — the half-open dest box's
// last pixel centre-samples source column floor((floor(sx+w*z)-0.5-sx)/z),
// which can skip column w-1 whenever z < 1.5, and where the diamond art's
// boundary coverage lives in exactly that column a full-height 1-px
// background seam appears (round-3 repro: z≈0.7513, wheel 3 notches out
// from z1). Fixed by engaging the overview +1px box extension for every
// fractional zoom below 1.5. Detector: a mid-city window must paint every
// column — count columns whose background-colour share exceeds 50%. Sweeps
// the reported zooms, both wheel-ladder sides of z1, and the repro zoom.
GOC_TEST(isoview_ra302_fractional_zoom_no_seams) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto grid = load_grid("Scene1");
    EXPECT(grid.has_value());
    if (!grid) return;
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    if (!pal || !atlas || !tpl) { std::printf("  [skip] no banks\n"); return; }

    goc::present::IsoView view(*grid, *atlas, *tpl);
    const goc::assets::Rgba bg{10, 12, 18, 255};
    constexpr int kVw = 1280, kVh = 720;
    std::size_t total_seams = 0;
    for (float z : {0.6f, 0.75f, 0.7513f, 0.9f, 1.1f, 1.21f, 1.4f}) {
        goc::present::Camera cam;
        cam.set_zoom(z);
        int sx, sy;
        goc::present::IsoView::cell_to_iso(100, 100, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        goc::present::Framebuffer fb;
        fb.w = kVw;
        fb.h = kVh;
        fb.px.assign(static_cast<std::size_t>(kVw) * kVh, bg);
        view.render(fb, cam);
        std::size_t seams = 0;
        for (int x = 0; x < kVw; ++x) {
            std::size_t nbg = 0;
            for (int y = 0; y < kVh; ++y) {
                const goc::assets::Rgba& p =
                    fb.px[static_cast<std::size_t>(y) * kVw + x];
                if (p.r == bg.r && p.g == bg.g && p.b == bg.b) ++nbg;
            }
            if (nbg * 2 > static_cast<std::size_t>(kVh)) ++seams;
        }
        std::printf("  z%.4f: %zu seam column(s)\n", static_cast<double>(z),
                    seams);
        total_seams += seams;
    }
    EXPECT_EQ(total_seams, 0u);
}

// ---------------------------------------------------------------------------
// Tag-5/tag-2 style-byte rule (RenderEntry_initFromCell 0x71FDF0
// T2): a type-0 cell with shape >= 0x38 is tag-2 CONTENT — its art depth-
// orders against mobiles (slab paints OVER a mobile at the same-or-lesser
// depth) instead of tag-5 ground that everything paints on top of. Same
// template art in both grids, so the only difference is the classification.
GOC_TEST(isoview_tag5_style_byte_slab_occludes_mobiles) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    LayerRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();

    // Grid variants: identical art; (5,5) keeps shape 0xFF (unset -> ground)
    // vs shape 0x38 (grass/park style -> tag-2 content).
    const auto grid_with_shape = [&](std::uint8_t shape) {
        std::vector<goc::core::Cell> cells = rig.base_cells;
        for (goc::core::Cell& c : cells)
            if (c.fine_col == 5 && c.fine_row == 5) c.shape = shape;
        return goc::core::CityGrid::from_generated(rig.bw, rig.bh,
                                                   std::move(cells), {}, {});
    };
    const auto count_car_px = [&](const goc::present::Framebuffer& with,
                                  const goc::present::Framebuffer& without) {
        std::size_t n = 0;
        for (std::size_t i = 0; i < with.px.size(); ++i)
            if (!same_px(with.px[i], without.px[i])) ++n;
        return n;
    };

    // Car at the slab cell's centre: dw_car == dw_slab (subs 48/48 cancel;
    // 24/24 keeps the difference 0 too) — the comparator tie keeps CONTENT
    // in front, so the slab must paint over the car.
    {
        goc::core::EntityStore cars;
        cars.add(make_car(5, 5, 24, 24));
        const auto flat = grid_with_shape(0xFF);
        const auto slab = grid_with_shape(0x38);
        const auto flat_none = rig.render(flat, nullptr);
        const auto flat_car = rig.render(flat, &cars);
        const auto slab_none = rig.render(slab, nullptr);
        const auto slab_car = rig.render(slab, &cars);
        // The no-car renders may differ at diamond SEAMS only (the content-
        // classified cell paints after its neighbours and wins the shared
        // edge pixels); the car-visibility deltas below are computed within
        // each classification pair, so seams cancel.
        std::printf("  seam-ownership diff (no car): %zu px\n",
                    count_car_px(slab_none, flat_none));
        const std::size_t visible_flat = count_car_px(flat_car, flat_none);
        const std::size_t visible_slab = count_car_px(slab_car, slab_none);
        std::printf("  tie: car px on flat %zu, on slab %zu\n", visible_flat,
                    visible_slab);
        EXPECT(visible_flat > 200u);                       // car fully visible
        // The slab diamond claims the car pixels inside its opaque art.
        EXPECT(visible_slab + 30u <= visible_flat);
    }

    // Car SOUTH of the slab anchor (dw_car = +24 > 0): the car paints over
    // the slab — no occlusion.
    {
        goc::core::EntityStore cars;
        cars.add(make_car(5, 5, 48, 72));
        const auto flat = grid_with_shape(0xFF);
        const auto slab = grid_with_shape(0x38);
        const std::size_t visible_flat =
            count_car_px(rig.render(flat, &cars), rig.render(flat, nullptr));
        const std::size_t visible_slab =
            count_car_px(rig.render(slab, &cars), rig.render(slab, nullptr));
        std::printf("  south: car px on flat %zu, on slab %zu\n", visible_flat,
                    visible_slab);
        EXPECT(visible_slab >= visible_flat);   // nothing newly hidden
        EXPECT(visible_slab > 200u);
    }
}

// ---------------------------------------------------------------------------
// Selection rings + status markers (sub_5C8F80 §5.5). The
// marker bank = furniture type record 33 (mk = map+0x940ptr+532 =
// &typeRecords[33].details — closed statically): D[p] person
// static ring / D[p+6] pulse, D[4] FBI marker, D[10] incident, D[p+12]
// vehicle brackets / D[p+16] vehicle pulse.
GOC_TEST(isoview_selection_rings_and_markers) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank || !people) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    // The marker bank itself: type 33 must carry the §5.5 slots.
    EXPECT(bank->valid_type(33));
    const goc::assets::FurnitureType& mk = bank->type(33);
    EXPECT(mk.details.size() >= 20u);
    if (mk.details.size() < 20u) return;
    EXPECT_EQ(mk.details[6][0].parts.size(), 6u);    // person pulse: 6 phases
    EXPECT_EQ(mk.details[16][0].parts.size(), 6u);   // vehicle pulse: 6 phases
    EXPECT_EQ(mk.details[12][0].parts[0].size(), 4u);  // 4 corner brackets

    LayerRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();
    const auto grid = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);

    const auto render_with = [&](const goc::core::EntityStore& ents,
                                 const std::vector<std::uint32_t>* sel,
                                 goc::present::Framebuffer* second = nullptr,
                                 const std::vector<std::uint32_t>* guard = nullptr) {
        goc::present::IsoView view(grid, *atlas, *tpl);
        view.set_furniture(&*bank);
        view.set_people(&*people);
        view.set_entities(&ents);
        if (sel) view.set_selection(*sel);
        if (guard) view.set_guard_markers(*guard);
        goc::present::Camera cam;
        int sx, sy;
        goc::present::IsoView::cell_to_iso(5, 5, sx, sy);
        cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
        goc::present::Framebuffer fb;
        fb.w = kW;
        fb.h = kH;
        fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
        view.render(fb, cam);
        if (second) {   // same view again: the pulse must advance
            second->w = kW;
            second->h = kH;
            second->px.assign(static_cast<std::size_t>(kW) * kH, kBg);
            view.render(*second, cam);
        }
        return fb;
    };
    const auto diff_px = [&](const goc::present::Framebuffer& a,
                             const goc::present::Framebuffer& b) {
        std::size_t n = 0;
        for (std::size_t i = 0; i < a.px.size(); ++i)
            if (!same_px(a.px[i], b.px[i])) ++n;
        return n;
    };
    const auto make_person = [](std::uint32_t id, std::uint8_t tag, int gang) {
        goc::core::Entity e;
        e.id = id;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = tag;
        e.gang = gang;
        e.fine_col = 5;
        e.fine_row = 5;
        e.sub_x = 48;
        e.sub_y = 48;
        e.sprite_row = 1620;   // police/uniformed appearance row (spec §2.1)
        e.anim_id = 16;        // stand
        e.facing = 0;
        e.frame = 0;
        return e;
    };

    // (a) Local-gang person: static ring D[0] (gang 0 == default local gang).
    {
        goc::core::EntityStore ring, none;
        ring.add(make_person(7, 26, 0));
        none.add(make_person(7, 16, -1));   // same doll, no gang
        const std::size_t d = diff_px(render_with(ring, nullptr),
                                      render_with(none, nullptr));
        std::printf("  local static ring px %zu\n", d);
        EXPECT(d >= 8u);
    }
    // (b) FBI person (tag 19): unconditional D[4] marker vs a constable.
    {
        goc::core::EntityStore fbi, cop;
        fbi.add(make_person(7, 19, -1));
        cop.add(make_person(7, 17, -1));
        const std::size_t d = diff_px(render_with(fbi, nullptr),
                                      render_with(cop, nullptr));
        std::printf("  fbi marker px %zu\n", d);
        EXPECT(d >= 8u);
    }
    // (c) Incident marker D[10]: escorted arrest (flags84 bit 7) on a local
    // gang person adds pixels over the plain static-ring render.
    {
        goc::core::EntityStore arr, plain;
        goc::core::Entity a = make_person(7, 26, 0);
        a.arrested = true;
        arr.add(a);
        plain.add(make_person(7, 26, 0));
        const std::size_t d = diff_px(render_with(arr, nullptr),
                                      render_with(plain, nullptr));
        std::printf("  incident marker px %zu\n", d);
        EXPECT(d >= 8u);
    }
    // (c2) the D[11] guard / stand hand on a local unit the app
    // flags (GuardPosition / Stand), and the incident marker's precedence
    // (an arrested unit draws D[10] only).
    {
        goc::core::EntityStore plain, arr;
        plain.add(make_person(7, 26, 0));
        goc::core::Entity a = make_person(7, 26, 0);
        a.arrested = true;
        arr.add(a);
        const std::vector<std::uint32_t> g7{7};
        const std::size_t d = diff_px(render_with(plain, nullptr, nullptr, &g7),
                                      render_with(plain, nullptr));
        std::printf("  guard marker px %zu\n", d);
        EXPECT(d >= 8u);
        EXPECT_EQ(diff_px(render_with(arr, nullptr, nullptr, &g7),
                          render_with(arr, nullptr)),
                  std::size_t{0});
    }
    // (d) Vehicle brackets D[12] via the bound driver, and the selection
    // pulse D[16]: two renders of the SAME view advance the phase.
    {
        goc::core::EntityStore with_drv, no_gang;
        goc::core::Entity drv = make_person(3, 26, 0);
        drv.aboard = true;                    // riding: hidden, ring on the car
        goc::core::Entity car = make_car(5, 5, 48, 48);
        car.id = 9;
        car.driver_index1 = 1;
        with_drv.add(drv);
        with_drv.add(car);
        goc::core::Entity drv2 = drv;
        drv2.gang = -1;
        no_gang.add(drv2);
        no_gang.add(car);
        const std::size_t st = diff_px(render_with(with_drv, nullptr),
                                       render_with(no_gang, nullptr));
        std::printf("  vehicle static brackets px %zu\n", st);
        EXPECT(st >= 8u);

        const std::vector<std::uint32_t> sel{9};
        goc::present::Framebuffer second;
        const auto first = render_with(with_drv, &sel, &second);
        const std::size_t pulse_diff = diff_px(first, second);
        std::printf("  pulse phase advance px %zu\n", pulse_diff);
        EXPECT(pulse_diff >= 4u);   // parts[0] vs parts[1] patterns differ
    }
    // (e) Visual evidence sheet: all four marker cases in one
    // frame.
    {
        goc::core::EntityStore all;
        goc::core::Entity p0 = make_person(11, 26, 0);        // static ring
        goc::core::Entity fbi = make_person(12, 19, -1);      // FBI marker
        fbi.fine_col = 5; fbi.fine_row = 4;
        goc::core::Entity arr = make_person(13, 26, 0);       // ring + incident
        arr.fine_col = 5; arr.fine_row = 6;
        arr.arrested = true;
        goc::core::Entity drv = make_person(14, 26, 1);       // rival driver
        drv.aboard = true;
        goc::core::Entity car = make_car(6, 5, 48, 48);       // selected car
        car.id = 15;
        car.driver_index1 = 4;
        all.add(p0); all.add(fbi); all.add(arr); all.add(drv); all.add(car);
        const std::vector<std::uint32_t> sel{15};
        const auto fb = render_with(all, &sel);
        std::vector<std::uint8_t> rgba;
        rgba.reserve(fb.px.size() * 4);
        for (const auto& p : fb.px) {
            rgba.push_back(p.r); rgba.push_back(p.g);
            rgba.push_back(p.b); rgba.push_back(p.a);
        }
        const fs::path out = fs::path("scripts") / "asset_probe" / "audit";
        std::error_code wec;
        fs::create_directories(out, wec);
        const std::string path = (out / "fixD_t11_markers.png").string();
        EXPECT(goc::util::write_png_rgba(path, fb.w, fb.h, rgba));
        std::printf("  wrote %s\n", path.c_str());
    }
}

// ---------------------------------------------------------------------------
// The in-flight projectiles. Retail registers a projectile on its
// cell's STATIC chain with object subtype 5 (0x7219F0 @0x721A38, attach
// cell vt+0x30 = 0x61EEA0), so populate 0x5C2C30 emits it only on a FLAT
// cell (one tag-0 entry, no tag-4 slice) and 0x5C8F80's case 5 anchors it
// +5 px (flipped -105) and LIFTS it by the arc byte +0x1E. Pins: drawn on
// a type-0 cell inside the generic-body descriptor rect, lifted exactly by
// the altitude, never on a built cell, drawn in the flipped view, the burst
// row (+0x11 = 1) draws its own art. GOC_RND4_SHOT_DIR=<dir> writes the
// renders for a visual check.
GOC_TEST(isoview_rnd4_projectiles_draw_on_flat_cells) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    LayerRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();
    const auto grid = rig.make_grid(nullptr, 0, 0, 0xFF, 0, 0);
    std::vector<goc::core::Cell> built_cells = rig.base_cells;
    for (goc::core::Cell& c : built_cells)
        if (c.fine_col == 5 && c.fine_row == 5) c.type = 3;
    const auto built = goc::core::CityGrid::from_generated(
        rig.bw, rig.bh, std::move(built_cells), {}, {});

    const auto render = [&](const goc::core::CityGrid& g,
                            const std::vector<goc::core::Projectile>* list,
                            bool flipped) {
        goc::present::IsoView view(g, *atlas, *tpl);
        view.set_furniture(&*bank);
        view.set_projectiles(list);
        goc::present::Camera cam;
        int sx, sy;
        goc::present::IsoView::cell_to_iso(5, 5, sx, sy);
        // Focus a little above the cell: standing art hangs above its anchor
        // (the flipped frame reflects the ground plane, so its focus sits
        // below the cell to land the same art mid-frame).
        cam.set_focus(static_cast<float>(sx + 48),
                      static_cast<float>(flipped ? sy + 96 : sy - 64));
        cam.set_flipped(flipped);
        goc::present::Framebuffer fb;
        fb.w = kW;
        fb.h = kH;
        fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
        view.render(fb, cam);
        return fb;
    };
    struct Box {
        int x0 = kW, y0 = kH, x1 = -1, y1 = -1;
        std::size_t n = 0;
    };
    const auto diff = [](const goc::present::Framebuffer& a,
                         const goc::present::Framebuffer& b) {
        Box bx;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * kW + x;
                if (same_px(a.px[i], b.px[i])) continue;
                ++bx.n;
                bx.x0 = std::min(bx.x0, x);
                bx.y0 = std::min(bx.y0, y);
                bx.x1 = std::max(bx.x1, x);
                bx.y1 = std::max(bx.y1, y);
            }
        return bx;
    };
    const auto dump = [](const goc::present::Framebuffer& fb, const char* name) {
        std::string dir;
#ifdef _MSC_VER
        char* v = nullptr;
        std::size_t n = 0;
        if (_dupenv_s(&v, &n, "GOC_RND4_SHOT_DIR") == 0 && v != nullptr) {
            dir = v;
            std::free(v);
        }
#else
        if (const char* v = std::getenv("GOC_RND4_SHOT_DIR")) dir = v;
#endif
        if (dir.empty()) return;
        std::vector<std::uint8_t> rgba;
        rgba.reserve(fb.px.size() * 4);
        for (const auto& p : fb.px) {
            rgba.push_back(p.r); rgba.push_back(p.g);
            rgba.push_back(p.b); rgba.push_back(p.a);
        }
        const std::string path = (fs::path(dir) / name).string();
        if (goc::util::write_png_rgba(path, fb.w, fb.h, rgba))
            std::printf("  wrote %s\n", path.c_str());
    };

    goc::core::Projectile p;
    p.kind = 0;
    p.sprite = 10;   // the molotov record
    p.col = 5;
    p.row = 5;
    p.sub_x = 48;
    p.sub_y = 48;
    p.facing = 2;
    p.frame = 3;
    const std::vector<goc::core::Projectile> none;
    const auto ground = render(grid, &none, false);
    std::vector<goc::core::Projectile> one{p};
    const auto at_rest = render(grid, &one, false);
    const Box b0 = diff(ground, at_rest);
    // The generic body: details[0].facings[2].parts[3] = descriptor 543
    // (11x4), anchored per §5.2 at x = 32*30 + 96, y = 32*(0-2) + 5.
    const auto& d = bank->sprite(bank->type(10).details[0][2].parts[3][0]);
    goc::present::Camera cam0;
    int fx, fy;
    goc::present::IsoView::cell_to_iso(5, 5, fx, fy);
    cam0.set_focus(static_cast<float>(fx + 48), static_cast<float>(fy - 64));
    const int ax = 32 * 30 + 96, ay = 32 * (0 - 2) + 5;
    const int sel = d.wsel != 0 ? d.wsel : d.w;
    float rx = 0.0f, ry = 0.0f;
    cam0.world_to_screen(static_cast<float>(ax + d.xoff - (sel >> 1)),
                         static_cast<float>(ay + d.yoff - d.ybase),
                         static_cast<float>(kW), static_cast<float>(kH), rx, ry);
    std::printf("  at rest: %zu px in [%d,%d]..[%d,%d], desc rect @(%.0f,%.0f) "
                "%dx%d\n",
                b0.n, b0.x0, b0.y0, b0.x1, b0.y1, rx, ry, d.w, d.h);
    EXPECT(b0.n > 0u);
    EXPECT(b0.x0 >= static_cast<int>(rx) && b0.x1 < static_cast<int>(rx) + d.w);
    EXPECT(b0.y0 >= static_cast<int>(ry) && b0.y1 < static_cast<int>(ry) + d.h);
    dump(at_rest, "rnd4_at_rest.png");

    // In flight: the arc byte lifts the same art exactly that many px.
    one[0].altitude = 30;
    const auto aloft = render(grid, &one, false);
    const Box b1 = diff(ground, aloft);
    EXPECT_EQ(b1.n, b0.n);
    EXPECT_EQ(b1.x0, b0.x0);
    EXPECT_EQ(b1.x1, b0.x1);
    EXPECT_EQ(b1.y0, b0.y0 - 30);
    EXPECT_EQ(b1.y1, b0.y1 - 30);
    dump(aloft, "rnd4_aloft30.png");

    // A built cell (type 3, populate branch A): never drawn.
    const auto built_ground = render(built, &none, false);
    const auto built_with = render(built, &one, false);
    EXPECT_EQ(diff(built_ground, built_with).n, 0u);

    // The flipped view draws it too (mirrored anchor, flip-facing byte).
    one[0].facing_flip = 6;
    const auto fground = render(grid, &none, true);
    const auto fwith = render(grid, &one, true);
    const Box bf = diff(fground, fwith);
    std::printf("  flipped: %zu px in [%d,%d]..[%d,%d]\n", bf.n, bf.x0, bf.y0,
                bf.x1, bf.y1);
    EXPECT(bf.n > 0u);
    dump(fwith, "rnd4_flipped_aloft30.png");

    // The burst row (+0x11 = 1, facing 0): record 10's 38x29 frame-4 art.
    one[0].landed = 1;
    one[0].facing = 0;
    one[0].frame = 4;
    one[0].altitude = 0;
    const auto burst = render(grid, &one, false);
    const Box b2 = diff(ground, burst);
    std::printf("  burst: %zu px in [%d,%d]..[%d,%d]\n", b2.n, b2.x0, b2.y0,
                b2.x1, b2.y1);
    EXPECT(b2.n > b0.n);
    dump(burst, "rnd4_burst.png");

    // No list / an empty list draws nothing extra.
    EXPECT_EQ(diff(ground, render(grid, nullptr, false)).n, 0u);
}

// In a real street: Scene1, a molotov thrown along a street through
// FireSystem's own targeted spawn + tick, rendered by a session-wired view
// at three moments (rising, apex, burst). Pins that the flight draws over
// the city composition while over flat cells; GOC_RND4_SHOT_DIR writes the
// frames for a visual check.
GOC_TEST(isoview_rnd4_scene1_thrown_molotov) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Scenarios", ec)) {
        std::printf("  [skip] no install\n");
        return;
    }
    auto raw = read_file(root / "Scenarios" / "Scene1.dat");
    EXPECT(raw.has_value());
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World world;
    EXPECT(world.load(secs));
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    auto atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    auto tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    auto bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *pal);
    if (!pal || !atlas || !tpl || !bank) {
        std::printf("  [skip] missing banks\n");
        return;
    }
    // A straight run of 7 flat street cells along a row (road / pavement
    // style bytes, no furniture).
    int c0 = -1, r0 = -1;
    for (const goc::core::Cell& c : world.grid()->cells()) {
        bool ok = c.fine_col + 6u < world.grid()->fine_width();
        for (std::uint32_t k = 0; ok && k <= 6; ++k) {
            const goc::core::Cell* n = world.grid()->at(c.fine_col + k, c.fine_row);
            ok = n && n->type == 0 && n->props.empty() && n->shape < 0x38;
        }
        if (ok && c.fine_col > 60 && c.fine_row > 60) {
            c0 = c.fine_col;
            r0 = c.fine_row;
            break;
        }
    }
    EXPECT(c0 >= 0);
    if (c0 < 0) return;
    world.fire().spawn_thrown_projectile(
        0, static_cast<std::uint16_t>(c0), static_cast<std::uint16_t>(r0), 48,
        48, static_cast<std::uint16_t>(c0 + 6), static_cast<std::uint16_t>(r0),
        48, 48, 0, true);
    goc::core::FireContext none;   // no landing strike (gridless context)
    goc::core::DefaultRng rng(1);
    const auto shot = [&](const char* name) {
        goc::present::IsoView view(*world.grid(), *atlas, *tpl);
        view.set_furniture(&*bank);
        view.set_projectiles(&world.fire().projectiles());
        goc::present::Camera cam;
        cam.set_zoom(2.0f);
        // Centre on the projectile's own anchor (sub-cell + arc).
        const goc::core::Projectile& q = world.fire().projectiles()[0];
        int sx, sy;
        goc::present::IsoView::cell_to_iso(q.col, q.row, sx, sy);
        cam.set_focus(static_cast<float>(sx + q.sub_x + q.sub_y),
                      static_cast<float>(sy + ((q.sub_y - q.sub_x) >> 1) -
                                         60 - q.altitude));
        goc::present::Framebuffer fb;
        fb.w = 640;
        fb.h = 400;
        fb.px.assign(static_cast<std::size_t>(fb.w) * fb.h,
                     goc::assets::Rgba{10, 12, 18, 255});
        view.render(fb, cam);
        goc::present::IsoView bare(*world.grid(), *atlas, *tpl);
        bare.set_furniture(&*bank);
        goc::present::Framebuffer fb0 = fb;
        fb0.px.assign(fb0.px.size(), goc::assets::Rgba{10, 12, 18, 255});
        bare.render(fb0, cam);
        std::size_t n = 0;
        for (std::size_t i = 0; i < fb.px.size(); ++i)
            if (!same_px(fb.px[i], fb0.px[i])) ++n;
        std::string dir;
#ifdef _MSC_VER
        char* v = nullptr;
        std::size_t vn = 0;
        if (_dupenv_s(&v, &vn, "GOC_RND4_SHOT_DIR") == 0 && v != nullptr) {
            dir = v;
            std::free(v);
        }
#else
        if (const char* v = std::getenv("GOC_RND4_SHOT_DIR")) dir = v;
#endif
        if (!dir.empty()) {
            std::vector<std::uint8_t> rgba;
            rgba.reserve(fb.px.size() * 4);
            for (const auto& p : fb.px) {
                rgba.push_back(p.r); rgba.push_back(p.g);
                rgba.push_back(p.b); rgba.push_back(p.a);
            }
            const std::string path = (fs::path(dir) / name).string();
            if (goc::util::write_png_rgba(path, fb.w, fb.h, rgba))
                std::printf("  wrote %s\n", path.c_str());
        }
        return n;
    };
    const int T = world.fire().projectiles()[0].fuse;   // 566 / 12 = 47
    for (int k = 0; k < 8; ++k) world.fire().tick(none, rng, 1);
    const auto& p = world.fire().projectiles()[0];
    std::printf("  T %d; t 8: cell (%u,%u) sub %d alt %u frame %u\n", T,
                static_cast<unsigned>(p.col), static_cast<unsigned>(p.row),
                static_cast<int>(p.sub_x), static_cast<unsigned>(p.altitude),
                static_cast<unsigned>(p.frame));
    EXPECT(shot("rnd4_scene1_rising.png") > 0u);
    while (world.fire().projectiles()[0].elapsed < T / 2)
        world.fire().tick(none, rng, 1);
    EXPECT(world.fire().projectiles()[0].altitude >= 36);
    EXPECT(shot("rnd4_scene1_apex.png") > 0u);
    while (!world.fire().projectiles().empty() &&
           world.fire().projectiles()[0].landed == 0)
        world.fire().tick(none, rng, 1);
    EXPECT(!world.fire().projectiles().empty());
    for (int k = 0; k < 4 && !world.fire().projectiles().empty(); ++k)
        world.fire().tick(none, rng, 1);
    EXPECT(shot("rnd4_scene1_burst.png") > 0u);
}
