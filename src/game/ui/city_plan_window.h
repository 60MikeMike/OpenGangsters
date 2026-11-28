// 102: the CITY PLAN window (retail factory type 0, class 0x4EAD90;
// ). The views are mutually
// exclusive full-screen windows:
//   * the Street view's 102 (0x707B80 L34-59) replaces the street by a City
//     Plan centred on the street camera's world point (vt+0x74 0x4EBB10
//     mode 1: the street footprint flash), carrying the layer word;
//   * the Rooftop's 102 (0x753DD0 L52-76) replaces the Rooftop by a City
//     Plan centred on the Rooftop's view centre (mode 3: the rooftop
//     footprint flash);
//   * Insert (byte_8FCCE2, sc 0xD2) forces 102 in both (0x709380 L402 /
//     0x754E30 L157);
//   * on the plan, 103 / Home (sc 0xC7) arm the ROOFTOP footprint and 104 /
//     PgUp (sc 0xC9) the STREET footprint (0x4EB620 / 0x4EC770 L57-68,
//     this[74] / this[79]); a client press while armed (0x4EB9C0 ->
//     0x4EB730) opens that view centred on the footprint centre (vt+0x74
//     mode 4: no flash). The plan has no Space swap.
//
// The window owns the type-0 object's state (camera this[70]/[71], filter
// word +456, footprint this[74..79]/[92]/[93], flash this[86..91], the
// 0x800 plane phase +408, the block label this[120..126]) and draws the map
// below the strip through present::CityPlanView at the HUD scale S.
// Recode reductions (the Rooftop's, game/ui/rooftop_window.h):
//  * the window frame (8x25 border + title bar) is not drawn; the strip sits
//    at the screen top and the map starts under it;
//  * the drag-pan rides the map-drag button (RMB) with retail's sign
//    (0x4EB4E0: cam += mouse - anchor; the Mouse Reversal flip is not read);
//  * the label font is the strip caption's (the 0x40384B font handle is
//    not traced); its plate keeps the 253 / 213 / 134 colours;
//  * the client press is not gated on the speed byte (+0x16D8 < 5).
#pragma once

#include <cstdint>
#include <string>

#include "core/map/city_grid.h"
#include "game/app_assets.h"
#include "present/views/city_plan_view.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

class CityPlanWindow {
public:
    static constexpr int kStripH = 24;   // the style-3 strip (WindowIcons fr 2)
    // The window's frame (ctor 0x4EAD90, as the street's): the strip
    // starts at (4,21), cw = screen - 8 and ch = screen - 25 with the strip in.
    static constexpr int kOriginX = 4, kOriginY = 21;
    static constexpr int kFrameW = 8, kFrameH = 25;
    static constexpr double kLabelLife = 4.0;   // this[126] = now + 4000

    explicit CityPlanWindow(const AppAssets& assets) : assets_(assets) {}

    bool active() const { return active_; }
    std::uint32_t layers = 0;   // +456 (the 108-117 filter word)

    // vt+0x74 0x4EBB10: open (or re-centre) on a world point (96 px per
    // cell). `mode` 1/2 = a Street footprint flash, 3 = a Rooftop
    // footprint flash, 4 = no flash.
    void open(const core::CityGrid& grid, int world_x, int world_y, int fbw,
              int fbh, int S, int mode);
    void close() {
        active_ = false;
        fp_armed_ = false;
        fp_x0_ = -1;
        label_.clear();
    }

    // 0x4EB620: 103 (rooftop = true) / 104 toggle the footprint tool.
    void toggle_footprint(bool rooftop);
    bool footprint_armed() const { return fp_armed_; }
    bool footprint_rooftop() const { return fp_rooftop_; }

    // Per frame: the drag-pan, the footprint follow (0x4EB9C0), the clamp,
    // the flash / label timers and the 0x800 plane phase.
    void tick(const core::CityGrid& grid, double dt, float mx, float my,
              bool rmb, int fbw, int fbh, int S);

    // A client press at screen (x,y).
    enum class Press { None, Label, OpenStreet, OpenRooftop };
    Press click(const core::CityGrid& grid, float x, float y, int S, int& wx,
                int& wy);

    void draw(present::Framebuffer& fb, int S, const core::CityGrid& grid,
              int local_gang) const;

    int cam_x() const { return cam_x_; }
    int cam_y() const { return cam_y_; }
    const std::string& label() const { return label_; }
    int fp_w() const { return fp_w_; }
    int fp_h() const { return fp_h_; }

private:
    void clamp(const core::CityGrid& grid, int cw, int ch);
    void set_fp_size(int cw, int ch, int mode);

    const AppAssets& assets_;
    bool active_ = false;
    int cam_x_ = 0, cam_y_ = 0;
    bool fp_armed_ = false;     // this[74]
    bool fp_rooftop_ = false;   // this[79]
    int fp_w_ = 0, fp_h_ = 0;   // this[92]/[93]
    int fp_x0_ = -1, fp_y0_ = 0;
    bool flash_ = false;
    double flash_t_ = 0.0;
    int fl_x0_ = 0, fl_y0_ = 0, fl_x1_ = 0, fl_y1_ = 0;
    int phase_ = 0;
    double phase_t_ = 0.0;
    // The base window's 400 ms colour cycle (0x7368C0, run first by
    // the update 0x4EC770): this[54] 0 / 1 -> palette 177 / 182, the deadline
    // this[58] as seconds left (0 at the base ctor 0x736DA0, so the first
    // update steps it). The flash rect reads it.
    int blink_ = 0;
    double blink_left_ = -1.0;
    bool dragging_ = false;
    float drag_x_ = 0.0f, drag_y_ = 0.0f;
    int last_cw_ = 0, last_ch_ = 0;
    // The block label (0x4EC3D0): text, map-px origin, size, age.
    std::string label_;
    int lb_x_ = 0, lb_y_ = 0, lb_w_ = 0, lb_h_ = 0;
    double label_t_ = 0.0;
    mutable present::Framebuffer scratch_;
};

}  // namespace goc::game::ui
