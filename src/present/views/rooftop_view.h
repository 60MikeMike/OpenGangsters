// Retail's ROOFTOP VIEW (factory window type 1, class
// 0x7534F0, draw vt+0x14 0x756FE0) — the top-down 20-px-per-cell map that
// the Street view's 103 "Rooftop View" (0x707B80) and Space open. Spec:
// -§9.3 (+ the RE-E closures §9.10)
// (window rects, filter bits, legend binding, palette-exact reference frames
// *.png).
//
// Geometry (design px; the window's client is 632x455 at 640x480, the strip
// rows sit at the client top and the MAP starts below them):
//   * 20 px per fine cell, 100 px per 5x5 block; extent 5W x 5H cells;
//   * the off-map margin (ctor 0x7534F0 L96-104): mx = ((clientW/20)>>1)+1,
//     my = ((clientH/20)>>1)+1, each rounded UP to a multiple of 5;
//   * camera clamp 0x753910: X in [-20mx, 20(5W+mx) - clientW], Y in
//     [-20my, 20(5H+my) + stripH - clientH];
//   * centre 0x754180(worldX, worldY): point = 20*world/96, cam = point -
//     client/2, clamped; modes 1/2 arm the 2-s flash rect of the street
//     footprint (w*20/192 x h*20/96, 12-bit fixed point).
//
// Draw order (0x756FE0):
//   1. the cell loop, rows outer, ceil(h/20)+1 x ceil(w/20)+1 cells from
//      the camera's cell (sub-pixel remainder offsets the grid):
//      - off-map: medborders fr 0 L / 1 R / 2 T / 3 B / 4 TL / 5 TR / 6 BL
//        / 7 BR on the ring col -1 / 5W, row -1 / 5H (retail hard-codes
//        the stock -1/200/-1/160), black COLORFILL beyond;
//      - base: the TOP level template's roof byte (+48 of the 52-byte
//        locations.dat record) -> mediumroofs A opaque; a tinted cell is a
//        COLORFILL of the tint + mediumroofs B keyed (index 0);
//      - the block-centre icon (sub 2,2; Headquarters.spr, at the cell's
//        top-left, row-major so later cells overdraw).
//   2. the mobile pass (cells x+2 / y+2 past the view): trams 8, trucks
//      0xC, cars 0xD from MEDMAP_VEHICLES; people from Dots.spr on street
//      cells only (type 0) — crowd dot (id&15)+7, police ring 4, FBI ring 6,
//      gang members by the colour binding when own / identified, else the
//      crowd dot (unknown-gang members ring 5 when identified).
//   3. the elevated-rail deck (column 5*map[183]+2, byte +6 through the
//      map+0x828 LUT [549,550] -> mediumroofs A keyed).
//   4. the el-train cars on that column (type 9 -> 114 / 116, 10 -> 118).
//   5. layer 0x800: the per-gang territory edge planes map[610..613]
//      (built by 0x5C3C80), 2-px block edges, the gang order rotating
//      every 500 ms (+484).
//   6. the tail: the flash rect (2 px, colour this[55+this[54]] = 177 at
//      the base ctor's this[54]=0, 0x736DA0), the scale legend
//      (Headquarters fr 8 at clipR-w-16, clipT while layers & 0x690), the
//      footprint rect (1 px, colour 188).
//
// Tint picks implemented (the 0x756FE0 L456-679 first-match chain; the
// others are gated off — see the recode notes in rooftop_view.cpp):
//   * 0x10 Land Value: content cells, ramp[block+0x68 >> 5];
//   * 0x80 Security / 0x200 Hostility / 0x400 Crime Hot Spots and the 0x40
//     event icons (Q7);
//   * 8 Lieutenant's Area (0xFF), 0x20 Controlled Businesses and 0x100
//     Business Types (8).
#pragma once

#include <cstdint>
#include <vector>

#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "assets/tyl/tyl.h"
#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "data/xtx/xtx_tables.h"
#include "present/views/iso_view.h"

namespace goc::present {

// The art banks the view reads (all optional except roofs / templates).
struct RooftopArt {
    const goc::assets::TileBank* roofs = nullptr;     // mediumroofs.tyl (2i A, 2i+1 B)
    const goc::assets::TileBank* borders = nullptr;   // medborders.tyl (header skipped)
    const goc::assets::LocationsDat* templates = nullptr;
    const goc::assets::SpriteBank* dots = nullptr;    // Dots.spr
    const goc::assets::SpriteBank* hq = nullptr;      // Headquarters.spr
    const goc::assets::SpriteBank* medmap = nullptr;  // MEDMAP_VEHICLES.spr
    const goc::assets::Palette* pal = nullptr;        // game.pal
};

// The per-frame window state the draw reads (the type-1 object's fields).
struct RooftopFrame {
    int cam_x = 0, cam_y = 0;    // this[70]/[71], map px
    std::uint32_t layers = 0;    // +0x200, the 108-117 filter bits
    int local_gang = -1;         // map+0x505
    int plane_phase = 0;         // +484, the 0x800 rotation (0..3)
    // The legend picks (0x756FE0 L77-115). Rows of the shared kind
    // index (core/sim/business_rows.h): -1 v199 = all for 0x20, none for
    // 0x100; v198 0 All / 1 Owned / 2 Protected. `lt_blocks` = the mask-8
    // follow target's block grid (+356).
    int kind_pick = -1;
    int control_mode = 0;
    const std::vector<std::uint8_t>* lt_blocks = nullptr;
    const goc::data::EconomicsTable* econ = nullptr;
    // The footprint rect this[75..78] (client px, x0 = -1 hidden).
    int fp_x0 = -1, fp_y0 = 0, fp_x1 = 0, fp_y1 = 0;
    // The 2-s flash rect this[80..83] (map px) while `flash`, in palette
    // `flash_colour`: this[55 + this[54]] (L1606-1611). The
    // Rooftop's update 0x754E30 runs the base update 0x7368C0 first, so the
    // rect cycles 177 / 182 every 400 ms as the watch marker does.
    bool flash = false;
    int fl_x0 = 0, fl_y0 = 0, fl_x1 = 0, fl_y1 = 0;
    std::uint8_t flash_colour = 177;
    // +444 == 8 (L1613-1640): a second rect 20 px inside the flash
    // rect, same colour. Only the book map's Set Up hover sets +444 (0x759DA0
    // mode 6 <- 0x542540, a size-8 row); the street's Rooftop leaves it 0.
    bool flash_inner = false;
    // The watch window's Change View mini map (0x4A9F60) runs this
    // draw's passes with two changes. `borders` false: no medborders ring,
    // every off-map cell is the black COLORFILL (L237-246). `marker`: the
    // watched man (this[82]); when the mobile pass meets him in a cell's
    // chain it draws an 8x8 2-px rect at the cell's left + sub / 5 - 4
    // (L606-613) in palette `marker_colour` (this[55 + this[54]]).
    static constexpr std::uint8_t kMarkerColour0 = 177;   // base ctor this[55]
    static constexpr std::uint8_t kMarkerColour1 = 182;   // base ctor this[56]
    bool borders = true;
    const goc::core::Entity* marker = nullptr;
    std::uint8_t marker_colour = kMarkerColour0;
};

class RooftopView {
public:
    static constexpr int kCell = 20;     // px per fine cell
    static constexpr int kBlock = 100;   // px per 5x5 block
    static constexpr std::uint32_t kLayerLandValue = 0x10;
    static constexpr std::uint32_t kLayerTerritory = 0x800;
    static constexpr std::uint32_t kLayerEvents = 0x40;      // 116
    static constexpr std::uint32_t kLayerLieutenant = 0x8;   // 109
    static constexpr std::uint32_t kLayerControlled = 0x20;  // 110
    static constexpr std::uint32_t kLayerTypes = 0x100;      // 114
    static constexpr std::uint32_t kLayerSecurity = 0x80;    // 112
    static constexpr std::uint32_t kLayerHostility = 0x200;  // 113
    static constexpr std::uint32_t kLayerHotSpots = 0x400;   // 115
    // The 8-step tint ramp (0x756FF9-0x757041).
    static constexpr std::uint8_t kRamp[8] = {0x7C, 0x7C, 0x08, 0x04,
                                              0x07, 0xF7, 0x03, 0x03};
    // The gang colour LUT {BC,08,7B,D1} (@00756FF0) by colour row.
    static constexpr std::uint8_t kGangLut[4] = {0xBC, 0x08, 0x7B, 0xD1};
    static constexpr std::uint8_t kFlashColour = 177;      // base ctor this[55]
    static constexpr std::uint8_t kFootprintColour = 188;  // 0x756FE0 tail

    RooftopView(const goc::core::CityGrid& grid, const RooftopArt& art)
        : grid_(grid), art_(art) {}

    // ---- the retail geometry (pure; test-pinned) ----
    // The off-map margin in cells for a client extent (ctor L96-104).
    static int margin_cells(int client_px);
    // 0x753910: clamp a camera for a city of `fine_w` x `fine_h` cells.
    static void clamp_camera(int fine_w, int fine_h, int client_w,
                             int client_h, int strip_h, int& cam_x,
                             int& cam_y);
    // 0x754180 (without the clamp): the camera that centres the world
    // point (96 px per cell) in a map of `map_w` x `map_h` px.
    static void centre_camera(int world_x, int world_y, int map_w, int map_h,
                              int& cam_x, int& cam_y);
    // The street footprint size this[86]/[87] for a client (0x754180 /
    // 0x753DD0: 12-bit fixed point w*20/192, h*20/96).
    static int footprint_w(int client_w);
    static int footprint_h(int client_h);
    // The medborders frame of an off-map cell (-1 = black fill).
    static int border_frame(int col, int row, int fine_w, int fine_h);
    // The 0x5C3C80 edge bits of gang g's territory around block (bc, br):
    // 1 top, 2 bottom, 4 left, 8 right (0 = not g's block).
    int edge_bits(int g, int bc, int br) const;

    // Draw the map into fb's rect (x0,y0,w,h) — the map client below the
    // strip — at 1:1 design px. `entities` may be null (no mobile pass).
    void render(Framebuffer& fb, int x0, int y0, int w, int h,
                const RooftopFrame& f,
                const std::vector<goc::core::Entity>* entities) const;

    // Lot vt+0xE4 0x524720 (security 0..15) on a master cell, and
    // 0x5A4400 on its vt+0xA8 record toward gang g (-1 = no record).
    static int security(const goc::core::Cell& m,
                        const std::vector<goc::core::Entity>* entities);
    static int hostility(const goc::core::Cell& m, int g,
                         const std::vector<goc::core::Entity>* entities);

private:
    bool claim_visible(int g, int bc, int br, int local) const;
    int rail_col() const;

    const goc::core::CityGrid& grid_;
    RooftopArt art_;
};

}  // namespace goc::present
