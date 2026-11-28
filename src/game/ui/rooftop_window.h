// The ROOFTOP VIEW window (retail factory type 1, class
// 0x7534F0; -§9.3). The views
// are mutually exclusive full-screen windows: the Street view's 103 (and
// Space, 0x709380 L366-394) replaces the street by a Rooftop centred on the
// street camera's world point (0x707B80 L60-85 -> vt+0x74 0x754180 mode 1,
// the 2-s flash of the street footprint); on the Rooftop, Space (0x754E30
// L184-207) and a 104-armed footprint click (0x753FD0) replace it by a
// Street view centred on the view centre / the footprint centre.
//
// The window owns the type-1 object's state (camera this[70]/[71], filter
// word +0x200, footprint this[74..78]/[86]/[87], flash this[80..85], the
// 0x800 plane phase +484) and draws the map below the strip through
// present::RooftopView at the HUD scale S (design px x S). Recode
// reductions:
//  * the window frame (8x25 border + title bar) is not drawn —
//    the recode's Street view has none either; the strip sits at the
//    screen top like the street's and the map starts under it;
//  * the drag-pan rides the recode's map-drag button (RMB, as the street)
//    with retail's sign (0x753C80: cam += mouse - anchor);
//  * the per-click name label / business popup (0x754420 -> 0x754570 /
//    0x752BD0) and the picker modes (+528) are not ported;
//  * the view centre for Space is the map rect's centre.
#pragma once

#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "game/app_assets.h"
#include "game/ui/legend_windows.h"
#include "present/views/iso_view.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui {

class RooftopWindow {
public:
    static constexpr int kStripH = 24;   // the style-2 strip (WindowIcons fr 1)
    // The window's frame (ctor 0x7534F0, as the street's): the strip
    // starts at (4,21), cw = screen - 8 and ch = screen - 25 with the strip in.
    static constexpr int kOriginX = 4, kOriginY = 21;
    static constexpr int kFrameW = 8, kFrameH = 25;

    explicit RooftopWindow(const AppAssets& assets)
        : legends(assets), assets_(assets) {}

    bool active() const { return active_; }
    std::uint32_t layers = 0;   // +0x200 (the 108-117 filter word)

    // Open centred on a world point (96 px per cell). `flash` = 0x754180
    // modes 1/2 (the street footprint flash, 2 s).
    void open(const core::CityGrid& grid, int world_x, int world_y, int fbw,
              int fbh, int S, bool flash);
    void close() { active_ = false; fp_armed_ = false; fp_x0_ = -1; }
    // The world point at the map's centre (Space -> the Street view).
    void centre_world(int fbw, int fbh, int S, int& wx, int& wy) const;

    // 104: toggle the street-footprint tool (0x753DD0 L27-49).
    void toggle_footprint() { fp_armed_ = !fp_armed_; if (!fp_armed_) fp_x0_ = -1; }
    bool footprint_armed() const { return fp_armed_; }

    // Per frame: the drag-pan, the footprint follow (0x754E30 L102-120),
    // the clamp, the flash timer and the 0x800 plane phase.
    void tick(const core::CityGrid& grid, double dt, float mx, float my,
              bool rmb, int fbw, int fbh, int S);
    // A client press at screen (x,y): with the footprint armed this is
    // 0x753FD0 — true + the world point the Street view opens on.
    bool click(float x, float y, int S, int& wx, int& wy);

    void draw(present::Framebuffer& fb, int S, const core::CityGrid& grid,
              const std::vector<core::Entity>* entities, int local_gang) const;

    // The 109 / 110 / 114 legend windows + the mask-8 grid the street
    // screen resolves for the picked lieutenant.
    LegendWindows legends;
    const std::vector<std::uint8_t>* lt_blocks = nullptr;

    // Pure conversions (test-pinned): the recode's street camera focus
    // (the view-world point) <-> a world (map px) point, through
    // IsoView::map_to_view / view_to_map.
    static void focus_to_world(float fx, float fy, int& wx, int& wy);
    static void world_to_focus(int wx, int wy, float& fx, float& fy);

    int cam_x() const { return cam_x_; }
    int cam_y() const { return cam_y_; }

private:
    void clamp(const core::CityGrid& grid, int cw, int ch);

    const AppAssets& assets_;
    bool active_ = false;
    int cam_x_ = 0, cam_y_ = 0;
    bool fp_armed_ = false;
    int fp_x0_ = -1, fp_y0_ = 0;          // footprint rect origin (map px)
    bool flash_ = false;
    double flash_t_ = 0.0;
    int fl_x0_ = 0, fl_y0_ = 0, fl_x1_ = 0, fl_y1_ = 0;
    int phase_ = 0;
    double phase_t_ = 0.0;
    // The base window's 400 ms colour cycle (0x7368C0, run first by
    // the update 0x754E30): this[54] 0 / 1 -> palette 177 / 182, the deadline
    // this[58] as seconds left (0 at the ctor 0x736DA0, so the first update
    // steps it). The flash rect reads it.
    int blink_ = 0;
    double blink_left_ = -1.0;
    bool dragging_ = false;
    float drag_x_ = 0.0f, drag_y_ = 0.0f;
    int last_cw_ = 0, last_ch_ = 0;
    mutable present::Framebuffer scratch_;
};

}  // namespace goc::game::ui
