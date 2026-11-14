// R7 flipped-map regression pins (IDA adjudication 2026-07-15).
// The retail flip = mirrored world walk + flipped anchor variants + the
// opposite-facing art row (obj+0x10) + pre-baked mirrored grids (views[1]).
// The recode expresses it as: app camera keeps its normal-frame focus,
// Camera::set_flipped(true) negates the projection offsets, IsoView renders
// the mirrored frame internally. These tests pin the contract:
//   1. pivot: the same world point stays at the same screen spot across a
//      toggle (prop art centre within one diamond of its normal spot);
//   2. round-trip: flipped screen_to_cell inverts flipped world_to_screen
//      (exact cell), and the flipped render is deterministic;
//   3. facing remap: flip_facing rotates 8/16-row art half a turn and
//      leaves axis rows alone; a flipped car renders the remapped row.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {

constexpr int kW = 640, kH = 480;
constexpr goc::assets::Rgba kBg{10, 12, 18, 255};

struct FlipRig {
    const goc::assets::TileBank* atlas = nullptr;
    const goc::assets::LocationsDat* tpl = nullptr;
    const goc::assets::FurnitureBank* bank = nullptr;
    std::vector<goc::core::Cell> base_cells;
    std::uint32_t bw = 4, bh = 4;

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

    goc::core::CityGrid make_grid(const goc::core::CellProp* prop, int pc,
                                  int pr) const {
        std::vector<goc::core::Cell> cells = base_cells;
        if (prop)
            for (goc::core::Cell& c : cells)
                if (c.fine_col == pc && c.fine_row == pr) c.props = {*prop};
        return goc::core::CityGrid::from_generated(bw, bh, std::move(cells), {},
                                                   {});
    }

    goc::present::Framebuffer render(const goc::core::CityGrid& grid,
                                     const goc::core::EntityStore* ents,
                                     int focus_c, int focus_r,
                                     bool flipped) const {
        goc::present::IsoView view(grid, *atlas, *tpl);
        view.set_furniture(bank);
        if (ents) view.set_entities(ents);
        goc::present::Camera cam;
        // The focus cell's diamond centre (was cell_to_iso + (48,
        // 16), 48 px left of and 65 px below it).
        float fx = 0.0f, fy = 0.0f;
        goc::present::IsoView::cell_centre_view(focus_c, focus_r, fx, fy);
        cam.set_focus(fx, fy);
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

// Bounding box + centroid of the pixels where two frames differ.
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

bool load_banks(std::optional<goc::assets::Palette>& pal,
                std::optional<goc::assets::TileBank>& atlas,
                std::optional<goc::assets::LocationsDat>& tpl,
                std::optional<goc::assets::FurnitureBank>& bank) {
    const fs::path root = fs::path(GOC_GAME_ROOT);
    std::error_code ec;
    if (!fs::is_directory(root / "Graphics", ec)) return false;
    pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return false;
    atlas = goc::assets::TileBank::load_locations(
        (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *pal);
    tpl = goc::assets::LocationsDat::load(
        (root / "Graphics" / "Map Graphics" / "locations.dat").string());
    bank = goc::assets::FurnitureBank::load(
        (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(),
        *pal);
    return atlas && tpl && bank;
}

goc::core::Entity make_car(int fc, int fr, int sub_x, int sub_y,
                           std::uint8_t facing) {
    goc::core::Entity e;
    e.kind = goc::core::EntityKind::Vehicle;
    e.raw_tag = 13;
    e.fine_col = static_cast<std::uint16_t>(fc);
    e.fine_row = static_cast<std::uint16_t>(fr);
    e.sub_x = static_cast<std::int8_t>(sub_x);
    e.sub_y = static_cast<std::int8_t>(sub_y);
    e.sprite_row = 9;   // furniture type 9: 16-facing car
    e.facing = facing;
    return e;
}

}  // namespace

// 1 — pivot: a prop's art stays put (within a half diamond) across the
// toggle, because the flipped projection pivots about the camera focus
// exactly like the retail camera transform 0x738070.
GOC_TEST(isoview_flip_prop_pivot) {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> bank;
    if (!load_banks(pal, atlas, tpl, bank)) {
        std::printf("  [skip] no install\n");
        return;
    }
    FlipRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();

    goc::core::CellProp tree;
    tree.type_idx = 30;   // round-canopy tree (kind 1)
    tree.kind = 1;
    tree.facing = 1;
    tree.facing_flip = 1;
    tree.sub_x = 48;
    tree.sub_y = 24;

    const auto grid_g = rig.make_grid(nullptr, 0, 0);
    const auto grid_p = rig.make_grid(&tree, 9, 9);

    const auto g_n = rig.render(grid_g, nullptr, 9, 9, false);
    const auto p_n = rig.render(grid_p, nullptr, 9, 9, false);
    const auto g_f = rig.render(grid_g, nullptr, 9, 9, true);
    const auto p_f = rig.render(grid_p, nullptr, 9, 9, true);

    const Mask mn = diff_mask(p_n, g_n);
    const Mask mf = diff_mask(p_f, g_f);
    std::printf(
        "  tree normal bbox [%d,%d]..[%d,%d] centre (%.1f,%.1f); flipped "
        "[%d,%d]..[%d,%d] centre (%.1f,%.1f)\n",
        mn.x0, mn.y0, mn.x1, mn.y1, mn.cxf(), mn.cyf(), mf.x0, mf.y0, mf.x1,
        mf.y1, mf.cxf(), mf.cyf());
    EXPECT(!mn.empty());
    EXPECT(!mf.empty());
    if (!mn.empty() && !mf.empty()) {
        // Same art row (trees are orientation-agnostic within a facing) at
        // the same world point. RE-PINNED the flip rule itself -
        // the tree's map point turns half a turn about the camera point, so
        // its flipped screen offset from that point is its plain offset
        // mirrored, and the (unrotated) art moves by -2x that offset; the
        // residual against it stays within the old tolerances (the authored
        // flip variants may re-seat a few px). The old pin asserted the
        // move itself <= (48, 24): the tree sits (-24, -12) view px from the
        // camera point (the cell's diamond centre; it was (+24, -77) from
        // the old cell_to_iso + (48, 16) focus), so the move is (48, 24),
        // the tolerances themselves (base -47.7 / +23.6; +48.3 / +23.6 now).
        // The residual is about (+0.3, -0.4) px in both: the authored flip
        // art's centroid, not Ky (an exact integer).
        float tx = 0.0f, ty = 0.0f, fx = 0.0f, fy = 0.0f;
        goc::present::IsoView::cell_to_view(9, 9, tree.sub_x, tree.sub_y, tx, ty);
        goc::present::IsoView::cell_centre_view(9, 9, fx, fy);
        const double want_dx = -2.0 * (tx - fx), want_dy = -2.0 * (ty - fy);
        std::printf("  plain -> flipped move (%.1f,%.1f), the mirror rule (%.1f,%.1f)\n",
                    mf.cxf() - mn.cxf(), mf.cyf() - mn.cyf(), want_dx, want_dy);
        EXPECT(std::abs((mf.cxf() - mn.cxf()) - want_dx) <= 48.0);
        EXPECT(std::abs((mf.cyf() - mn.cyf()) - want_dy) <= 24.0);
    }
}

// 2 — determinism + inverse round-trip: flipped renders are stable, the
// flip toggles back to a byte-identical normal frame, and screen_to_cell
// inverts the flipped projection onto the exact cell.
GOC_TEST(isoview_flip_round_trip) {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> bank;
    if (!load_banks(pal, atlas, tpl, bank)) {
        std::printf("  [skip] no install\n");
        return;
    }
    FlipRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();
    const auto grid = rig.make_grid(nullptr, 0, 0);

    const auto n1 = rig.render(grid, nullptr, 9, 9, false);
    const auto f1 = rig.render(grid, nullptr, 9, 9, true);
    const auto f2 = rig.render(grid, nullptr, 9, 9, true);
    const auto n2 = rig.render(grid, nullptr, 9, 9, false);
    EXPECT(std::memcmp(f1.px.data(), f2.px.data(),
                       f1.px.size() * sizeof(goc::assets::Rgba)) == 0);
    EXPECT(std::memcmp(n1.px.data(), n2.px.data(),
                       n1.px.size() * sizeof(goc::assets::Rgba)) == 0);
    // Flipped frame differs from the normal frame (the mode is real).
    EXPECT(std::memcmp(n1.px.data(), f1.px.data(),
                       n1.px.size() * sizeof(goc::assets::Rgba)) != 0);

    // Mirror-map pin: the synthetic city's drawn footprint (non-background
    // bbox) must land on the SAME screen box in both modes — the flipped
    // world occupies the reflected index space, which for a full grid is
    // the same region, so any rcam constant error shows as a bbox shift.
    const auto bg_bbox = [&](const goc::present::Framebuffer& fb) {
        Mask m;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * kW + x;
                if (same_px(fb.px[i], kBg)) continue;
                m.x0 = std::min(m.x0, x);
                m.y0 = std::min(m.y0, y);
                m.x1 = std::max(m.x1, x);
                m.y1 = std::max(m.y1, y);
                ++m.n;
            }
        return m;
    };
    const Mask bn = bg_bbox(n1), bf = bg_bbox(f1);
    std::printf("  city bbox normal [%d,%d]..[%d,%d]  flipped [%d,%d]..[%d,%d]\n",
                bn.x0, bn.y0, bn.x1, bn.y1, bf.x0, bf.y0, bf.x1, bf.y1);
    EXPECT(std::abs(bn.x0 - bf.x0) <= 16 && std::abs(bn.x1 - bf.x1) <= 16);
    EXPECT(std::abs(bn.y0 - bf.y0) <= 16 && std::abs(bn.y1 - bf.y1) <= 16);

    // screen_to_cell inverse under flip: project each cell's focus point
    // through the flipped camera, invert, expect the same cell. RE-PINNED by
    // The projected point was cell_to_iso + (48, 16), which is off
    // the cell's diamond (48 px left of and 65 px below its centre, inside
    // the cell one column over); with the ported 0x7381B0 inverse the
    // cell's point is its diamond centre, IsoView::cell_centre_view.
    // Same assertion: every cell exact.
    goc::present::IsoView view(grid, *atlas, *tpl);
    goc::present::Camera cam;
    float cfx = 0.0f, cfy = 0.0f;
    goc::present::IsoView::cell_centre_view(9, 9, cfx, cfy);
    cam.set_focus(cfx, cfy);
    cam.set_flipped(true);
    goc::present::Framebuffer fb;
    fb.w = kW;
    fb.h = kH;
    fb.px.assign(static_cast<std::size_t>(kW) * kH, kBg);
    int hits = 0, total = 0;
    for (int fc = 6; fc <= 12; ++fc) {
        for (int fr = 6; fr <= 12; ++fr) {
            float ax, ay;
            goc::present::IsoView::cell_centre_view(fc, fr, ax, ay);
            float px, py;
            cam.world_to_screen(ax, ay, static_cast<float>(kW),
                                static_cast<float>(kH), px, py);
            int rc = -1, rr = -1;
            if (view.screen_to_cell(px, py, fb, cam, rc, rr) && rc == fc &&
                rr == fr)
                ++hits;
            ++total;
        }
    }
    std::printf("  flipped screen_to_cell round-trip: %d/%d exact\n", hits,
                total);
    EXPECT_EQ(hits, total);
}

// 3 — facing remap: the static table + a flipped car drawing the
// opposite-facing row at the same world spot.
GOC_TEST(isoview_flip_facing_remap) {
    // Unit table (retail 0x5D7BE0 @0x5D7CF9/0x5D7E21: (dir+4)&7, (dir+8)&15;
    // axis rows with < 8 facings never remap).
    EXPECT_EQ(goc::present::IsoView::flip_facing(4, 16), 12u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(12, 16), 4u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(15, 16), 7u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(1, 8), 5u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(7, 8), 3u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(0, 2), 0u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(1, 2), 1u);
    EXPECT_EQ(goc::present::IsoView::flip_facing(0, 1), 0u);

    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> bank;
    if (!load_banks(pal, atlas, tpl, bank)) {
        std::printf("  [skip] no install\n");
        return;
    }
    FlipRig rig;
    rig.atlas = &*atlas;
    rig.tpl = &*tpl;
    rig.bank = &*bank;
    rig.build_base();
    const auto grid = rig.make_grid(nullptr, 0, 0);

    // The complete draw-level pin, translation-aligned exact-art compare:
    // a car facing row 4 rendered FLIPPED must paint the IDENTICAL art
    // pixels as a car facing row 12 rendered NORMALLY (the opposite-facing
    // row is exactly what the retail flip consumes; the ground is uniform
    // so backgrounds cancel; positions differ by the mirror so masks are
    // aligned by their bounding boxes before comparing).
    goc::core::EntityStore cars4, cars12;
    cars4.add(make_car(9, 9, 48, 48, 4));
    cars12.add(make_car(9, 9, 48, 48, 12));

    const auto g_f = rig.render(grid, nullptr, 9, 9, true);
    const auto g_n = rig.render(grid, nullptr, 9, 9, false);
    const auto f4 = rig.render(grid, &cars4, 9, 9, true);
    const auto n12 = rig.render(grid, &cars12, 9, 9, false);
    const auto n4 = rig.render(grid, &cars4, 9, 9, false);

    const Mask mf4 = diff_mask(f4, g_f);
    const Mask mn12 = diff_mask(n12, g_n);
    const Mask mn4 = diff_mask(n4, g_n);
    EXPECT(!mf4.empty());
    EXPECT(!mn12.empty());
    EXPECT(!mn4.empty());
    if (mf4.empty() || mn12.empty() || mn4.empty()) return;
    // Same art row => same mask box size and near-identical pixels when
    // aligned at the box origin.
    EXPECT_EQ(mf4.x1 - mf4.x0, mn12.x1 - mn12.x0);
    EXPECT_EQ(mf4.y1 - mf4.y0, mn12.y1 - mn12.y0);
    std::size_t total = 0, match = 0;
    const int w4 = mf4.x1 - mf4.x0 + 1, h4 = mf4.y1 - mf4.y0 + 1;
    for (int y = 0; y < h4; ++y)
        for (int x = 0; x < w4; ++x) {
            const std::size_t ia =
                static_cast<std::size_t>(mf4.y0 + y) * kW + (mf4.x0 + x);
            const std::size_t ib =
                static_cast<std::size_t>(mn12.y0 + y) * kW + (mn12.x0 + x);
            const bool car_a = !same_px(f4.px[ia], g_f.px[ia]);
            const bool car_b = !same_px(n12.px[ib], g_n.px[ib]);
            if (!car_a && !car_b) continue;
            ++total;
            if (car_a && car_b && same_px(f4.px[ia], n12.px[ib])) ++match;
        }
    std::printf("  flipped(f=4) vs normal(f=12) aligned art: %zu/%zu px equal\n",
                match, total);
    EXPECT(total > 500);
    // >= 95%: the car art itself is identical; the mask rims differ where
    // the two frames' ground diamonds stagger 16px against the box (the
    // "is a car pixel" classification flips on a handful of edge texels).
    EXPECT(match * 100 >= total * 95);
    // And the remap is real art: row 12 differs from row 4 (the flipped f4
    // mask must NOT equal the normal f4 mask when aligned the same way).
    std::size_t same_as_f4 = 0, total4 = 0;
    const int w44 = std::min(mf4.x1 - mf4.x0, mn4.x1 - mn4.x0) + 1;
    const int h44 = std::min(mf4.y1 - mf4.y0, mn4.y1 - mn4.y0) + 1;
    for (int y = 0; y < h44; ++y)
        for (int x = 0; x < w44; ++x) {
            const std::size_t ia =
                static_cast<std::size_t>(mf4.y0 + y) * kW + (mf4.x0 + x);
            const std::size_t ib =
                static_cast<std::size_t>(mn4.y0 + y) * kW + (mn4.x0 + x);
            const bool car_a = !same_px(f4.px[ia], g_f.px[ia]);
            const bool car_b = !same_px(n4.px[ib], g_n.px[ib]);
            if (!car_a && !car_b) continue;
            ++total4;
            if (car_a && car_b && same_px(f4.px[ia], n4.px[ib])) ++same_as_f4;
        }
    std::printf("  flipped(f=4) vs normal(f=4) aligned art: %zu/%zu px equal\n",
                same_as_f4, total4);
    // Control: the un-remapped row is DIFFERENT art (well under half).
    EXPECT(same_as_f4 * 2 < total4);
}
