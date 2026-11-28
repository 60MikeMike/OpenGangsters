// 102: retail's CITY PLAN (factory window type 0, class 0x4EAD90,
// vtable off_77F120, draw vt+0x14 0x4EE5B0) — the strategic 32-px-per-block
// map the Street view's 102 (0x707B80 L34-59) and the Rooftop's 102 / Insert
// (0x753DD0 L52-76) open full screen. Spec
// §9.1 / §9.4, (the window rect (0,0,W-8,H-25), the client below
// the style-3 strip as for type 1).
//
// Geometry (design px; re-read from the corpus):
//   * one 32x32 tile per 5x5 BLOCK (0x4EE5B0's cell loop; the world point
//     is 480 px per block, 0x4EBB10: point = 32*world/480);
//   * the off-map margin (ctor 0x4EAD90 tail): mx = ((clientW/32)>>1)+1,
//     my = ((clientH/32)>>1)+1 blocks (no rounding, unlike type 1);
//   * camera clamp 0x4EB1A0 (= the 0x4EBB10 / 0x4EB4E0 tails): X in
//     [-32mx, 32(W+mx) - clientW], Y in [-32my, 32(H+my) + stripH -
//     clientH] (stripH = 0x6A08D0(style-1));
//   * centre 0x4EBB10(worldX, worldY, mode): cam = 32*world/480 - client/2,
//     clamped; the footprint size this[92]/[93] is set from the mode first
//     (0x4EBCD0) and modes 1/2/3 arm the 2-s flash rect of that size;
//   * footprint size 0x4EBCD0: modes 1/2 (a Street view) w = ((w<<12)/192
//     *32/5)>>12, h = ((h<<12)/96*32/5)>>12; else (a Rooftop) w =
//     ((w<<12)/100*32)>>12, h likewise.
//
// Draw order (0x4EE5B0):
//   1. the block loop, rows outer, ceil(h/32)+1 x ceil(w/32)+1 blocks from
//      the camera's block (the sub-pixel remainder offsets the grid):
//      - off-map: lowborders fr 0 L / 1 R / 2 T / 3 B / 4 TL / 5 TR / 6 BL
//        / 7 BR (map+0x764) on the ring col -1 / W, row -1 / H (retail
//        hard-codes the stock -1/40/-1/32), a black COLORFILL beyond;
//      - the tint chain (first match wins, L446-713) — see the .cpp notes;
//      - the ground (L715-743): z = block+0x64 (the block zone). Untinted,
//        or EcoOverlay[z] empty -> maptiles[z] opaque (BltFast 16); tinted
//        -> COLORFILL of the tint + EcoOverlay[z] keyed (BltFast 17);
//      - the HQ marker (L744-779): the block's centre cell (block+48 =
//        cell 12 = sub (2,2)) when it is a type-2 lot the local gang can see
//        (vt+0x90) owned by a gang boss (vt+0xA8 -> kind 0x1E, through
//        +0x74 for kind 0x1C): Headquarters fr colour+13 for the HQ office
//        (lot byte +84 == 10), else colour+17, at the block's top-left
//        (0x6A0820 adds the frame's +4/+6 offset);
//      - layer 0x800: the four territory planes (map[610..613], 0x5C3C80):
//        2-px edges 1 top / 2 bottom / 4 left / 8 right and 2x2 inner
//        corners 0x10 TL / 0x20 BL / 0x40 TR / 0x80 BR, each from the first
//        plane carrying it in the +408 rotation, coloured by the gang LUT.
//   2. the tail (L1085-1172): the flash rect (2 px, colour this[55 +
//      this[54]]: 177 / 182), the
//      0x690 scale legend (Headquarters fr 8 at clipR-w-16, clipT), the
//      block label (the window draws it — game/ui/city_plan_window), the
//      footprint rect (1 px, colour 188).
#pragma once

#include <cstdint>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "data/xtx/xtx_tables.h"
#include "present/views/iso_view.h"

namespace goc::present {

// The art banks the view reads (all optional except tiles / pal).
struct CityPlanArt {
    const goc::assets::TileBank* tiles = nullptr;     // maptiles.tyl (map+0x52C)
    const goc::assets::TileBank* eco = nullptr;       // EcoOverlay.tyl (map+0x648)
    const goc::assets::TileBank* borders = nullptr;   // lowborders.tyl (header skipped)
    const goc::assets::SpriteBank* hq = nullptr;      // Headquarters.spr
    const goc::assets::Palette* pal = nullptr;        // game.pal
};

// The per-frame window state the draw reads (the type-0 object's fields).
struct CityPlanFrame {
    int cam_x = 0, cam_y = 0;    // this[70]/[71], map px
    std::uint32_t layers = 0;    // +456, the 108-117 filter bits
    int local_gang = -1;         // map+0x505
    int plane_phase = 0;         // +408, the 0x800 rotation (0..3)
    // The rest of the tint chain (0x4EE5B0 L446-713, the Rooftop's picks).
    int kind_pick = -1;
    int control_mode = 0;
    const std::vector<std::uint8_t>* lt_blocks = nullptr;
    const goc::data::EconomicsTable* econ = nullptr;
    const std::vector<goc::core::Entity>* entities = nullptr;
    // The footprint rect this[75..78] (client px, x0 = -1 hidden).
    int fp_x0 = -1, fp_y0 = 0, fp_x1 = 0, fp_y1 = 0;
    // The 2-s flash rect this[88..91] (map px) while `flash` (this[86]),
    // in palette `flash_colour`: this[55 + this[54]] (0x4EE5B0 L1099-1122,
    // +216 / +220). The plan's update 0x4EC770 runs the base update
    // 0x7368C0 first (L38), so the rect cycles 177 / 182 every 400 ms as the
    // Rooftop's does.
    bool flash = false;
    int fl_x0 = 0, fl_y0 = 0, fl_x1 = 0, fl_y1 = 0;
    std::uint8_t flash_colour = 177;
};

class CityPlanView {
public:
    static constexpr int kBlock = 32;   // px per 5x5 block
    static constexpr std::uint32_t kLayerLandValue = 0x10;
    static constexpr std::uint32_t kLayerTerritory = 0x800;
    static constexpr std::uint8_t kFlashColour = 177;      // base ctor this[55]
    static constexpr std::uint8_t kFlashColour1 = 182;     // base ctor this[56]
    static constexpr std::uint8_t kFootprintColour = 188;  // 0x4EE5B0 tail

    CityPlanView(const goc::core::CityGrid& grid, const CityPlanArt& art)
        : grid_(grid), art_(art) {}

    // ---- the retail geometry (pure; test-pinned) ----
    // The off-map margin in blocks for a client extent (ctor 0x4EAD90).
    static int margin_blocks(int client_px) {
        return ((client_px / kBlock) >> 1) + 1;
    }
    // 0x4EB1A0: clamp a camera for a city of `bw` x `bh` blocks.
    static void clamp_camera(int bw, int bh, int client_w, int client_h,
                             int strip_h, int& cam_x, int& cam_y);
    // 0x4EBB10 (without the clamp): the camera that centres the world
    // point (96 px per cell, 480 per block) in a map of `map_w` x `map_h`.
    static void centre_camera(int world_x, int world_y, int map_w, int map_h,
                              int& cam_x, int& cam_y);
    // 0x4EBCD0: the footprint size of a target view of client extent `c`
    // (`street` = modes 1/2, the Street view; else the Rooftop).
    static int footprint_w(int client_w, bool street);
    static int footprint_h(int client_h, bool street);
    // The lowborders frame of an off-map block (-1 = black fill).
    static int border_frame(int col, int row, int bw, int bh);
    // The 0x5C3C80 inner-corner bits of gang g's plane at block (bc, br):
    // 0x10 TL, 0x20 BL, 0x40 TR, 0x80 BR (0 when g does not hold the block).
    int corner_bits(int g, int bc, int br, int local) const;
    // 0x4EC3D0: the click label of a block zone (block+0x64); "" = none.
    static const char* zone_label(std::uint32_t zone);
    // The HQ-marker frame of block (bc, br) for the local gang (-1 = none).
    int hq_marker_frame(int bc, int br, int local) const;

    // Draw the map into fb's rect (x0,y0,w,h) — the map client below the
    // strip — at 1:1 design px.
    void render(Framebuffer& fb, int x0, int y0, int w, int h,
                const CityPlanFrame& f) const;

private:
    bool holds(int g, int bc, int br, int local) const;

    const goc::core::CityGrid& grid_;
    CityPlanArt art_;
};

}  // namespace goc::present
