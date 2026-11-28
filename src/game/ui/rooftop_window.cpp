// The Rooftop view window — see rooftop_window.h.
#include "game/ui/rooftop_window.h"

#include <algorithm>
#include <cmath>

namespace goc::game::ui {

using present::RooftopView;

// Retail's map <-> view transform (0x7381B0 / 0x7380D0 through
// IsoView::view_to_map / map_to_view). The old pair measured
// from the convention point cell_to_iso + (48, 16), 48 px left of and 65 px
// below the map point, so a Rooftop round trip moved the
// street camera by that much.
void RooftopWindow::focus_to_world(float fx, float fy, int& wx, int& wy) {
    float mx = 0.0f, my = 0.0f;
    present::IsoView::view_to_map(fx, fy, mx, my);
    wx = static_cast<int>(std::lround(mx));
    wy = static_cast<int>(std::lround(my));
}

void RooftopWindow::world_to_focus(int wx, int wy, float& fx, float& fy) {
    present::IsoView::map_to_view(wx, wy, fx, fy);
}

void RooftopWindow::clamp(const core::CityGrid& grid, int cw, int ch) {
    RooftopView::clamp_camera(static_cast<int>(grid.fine_width()),
                              static_cast<int>(grid.fine_height()), cw, ch,
                              kStripH, cam_x_, cam_y_);
}

void RooftopWindow::open(const core::CityGrid& grid, int world_x, int world_y,
                         int fbw, int fbh, int S, bool flash) {
    const int s = std::max(1, S);
    const int cw = fbw / s - kFrameW, ch = fbh / s - kFrameH;
    // A new window (ctor 0x7534F0 -> base 0x736DA0): this[54] = 0,
    // this[58] = 0. A re-centre of the open window (vt+0x74
    // 0x754180: 105, the watch strip's 100) keeps its cycle.
    if (!active_) {
        blink_ = 0;
        blink_left_ = -1.0;
    }
    active_ = true;
    fp_armed_ = false;   // 0x754180: this[74] = 0, this[75] = -1
    fp_x0_ = -1;
    dragging_ = false;
    RooftopView::centre_camera(world_x, world_y, cw, ch - kStripH, cam_x_,
                               cam_y_);
    clamp(grid, cw, ch);
    flash_ = flash;
    flash_t_ = 0.0;
    if (flash) {
        const int fpw = RooftopView::footprint_w(cw);
        const int fph = RooftopView::footprint_h(ch);
        const int px = RooftopView::kCell * world_x / 96;
        const int py = RooftopView::kCell * world_y / 96;
        fl_x0_ = px - fpw / 2;
        fl_y0_ = py - fph / 2;
        fl_x1_ = fl_x0_ + fpw;
        fl_y1_ = fl_y0_ + fph;
    }
}

void RooftopWindow::centre_world(int fbw, int fbh, int S, int& wx,
                                 int& wy) const {
    const int s = std::max(1, S);
    const int cw = fbw / s - kFrameW, ch = fbh / s - kFrameH;
    wx = (cw / 2 + cam_x_) * 96 / RooftopView::kCell;
    wy = ((ch - kStripH) / 2 + cam_y_) * 96 / RooftopView::kCell;
}

void RooftopWindow::tick(const core::CityGrid& grid, double dt, float mx,
                         float my, bool rmb, int fbw, int fbh, int S) {
    if (!active_) return;
    // 0x754E30 runs 0x7368C0 first; its L55-62 colour cycle.
    blink_left_ -= dt;
    if (blink_left_ < 0.0) {
        blink_left_ = 0.4;
        blink_ = blink_ == 0 ? 1 : 0;
    }
    const int s = std::max(1, S);
    const int cw = fbw / s - kFrameW, ch = fbh / s - kFrameH;
    last_cw_ = cw;
    last_ch_ = ch;
    const float dmx = mx / static_cast<float>(s) - kOriginX;
    const float dmy = my / static_cast<float>(s) - kOriginY;
    // 0x753C80: while the drag latch holds, cam += mouse - anchor.
    if (rmb) {
        if (dragging_) {
            cam_x_ += static_cast<int>(dmx) - static_cast<int>(drag_x_);
            cam_y_ += static_cast<int>(dmy) - static_cast<int>(drag_y_);
        }
        dragging_ = true;
        drag_x_ = dmx;
        drag_y_ = dmy;
    } else {
        dragging_ = false;
    }
    clamp(grid, cw, ch);
    // The footprint follows the pointer over the client, hidden on the
    // strip or while dragging (0x754E30 L102-120).
    if (fp_armed_ && !dragging_ && dmy >= static_cast<float>(kStripH)) {
        fp_x0_ = static_cast<int>(dmx);
        fp_y0_ = static_cast<int>(dmy) - kStripH;
    } else {
        fp_x0_ = -1;
    }
    if (flash_) {
        flash_t_ += dt;
        if (flash_t_ >= 2.0) flash_ = false;   // GetTickCount()+2000
    }
    if (layers & RooftopView::kLayerTerritory) {
        phase_t_ += dt;
        while (phase_t_ >= 0.5) {   // +472 = now + 500, +484 cycles 0..3
            phase_t_ -= 0.5;
            phase_ = (phase_ + 1) & 3;
        }
    }
}

bool RooftopWindow::click(float x, float y, int S, int& wx, int& wy) {
    if (!active_ || !fp_armed_) return false;
    const int s = std::max(1, S);
    const int dx = static_cast<int>(x / static_cast<float>(s)) - kOriginX;
    const int dy = static_cast<int>(y / static_cast<float>(s)) - kOriginY - kStripH;
    if (dy < 0) return false;
    const int cw = last_cw_ > 0 ? last_cw_ : 0;
    const int ch = last_ch_ > 0 ? last_ch_ : 0;
    const int fpw = RooftopView::footprint_w(cw);
    const int fph = RooftopView::footprint_h(ch);
    // 0x753FD0: the footprint centre's world point.
    wx = (dx + fpw / 2 + cam_x_) * 96 / RooftopView::kCell;
    wy = (dy + fph / 2 + cam_y_) * 96 / RooftopView::kCell;
    return true;
}

void RooftopWindow::draw(present::Framebuffer& fb, int S,
                         const core::CityGrid& grid,
                         const std::vector<core::Entity>* entities,
                         int local_gang) const {
    if (!active_) return;
    const int s = std::max(1, S);
    const int cw = fb.w / s - kFrameW, ch = fb.h / s - kFrameH;
    present::RooftopArt art;
    art.roofs = assets_.roof_tiles ? &*assets_.roof_tiles : nullptr;
    art.borders = assets_.med_borders ? &*assets_.med_borders : nullptr;
    art.templates = assets_.templates ? &*assets_.templates : nullptr;
    art.dots = assets_.dots_bank ? &*assets_.dots_bank : nullptr;
    art.hq = assets_.hq_bank ? &*assets_.hq_bank : nullptr;
    art.medmap = assets_.medmap_bank ? &*assets_.medmap_bank : nullptr;
    art.pal = assets_.pal ? &*assets_.pal : nullptr;
    present::RooftopFrame f;
    f.cam_x = cam_x_;
    f.cam_y = cam_y_;
    f.layers = layers;
    f.local_gang = local_gang;
    f.plane_phase = phase_;
    f.kind_pick = legends.kind_pick();
    f.control_mode = legends.control_mode();
    f.lt_blocks = lt_blocks;
    f.econ = assets_.econ ? &*assets_.econ : nullptr;
    if (fp_x0_ != -1) {
        f.fp_x0 = fp_x0_;
        f.fp_y0 = fp_y0_;
        f.fp_x1 = fp_x0_ + RooftopView::footprint_w(cw);
        f.fp_y1 = fp_y0_ + RooftopView::footprint_h(ch);
    }
    f.flash = flash_;
    f.fl_x0 = fl_x0_;
    f.fl_y0 = fl_y0_;
    f.fl_x1 = fl_x1_;
    f.fl_y1 = fl_y1_;
    f.flash_colour = blink_ == 0 ? present::RooftopFrame::kMarkerColour0
                                 : present::RooftopFrame::kMarkerColour1;
    const RooftopView view(grid, art);
    if (s == 1) {
        view.render(fb, kOriginX, kOriginY + kStripH, cw, ch - kStripH, f,
                    entities);
        return;
    }
    // Design-px render, then the nearest-neighbour S upscale.
    scratch_.w = cw;
    scratch_.h = ch - kStripH;
    if (scratch_.h <= 0) return;
    scratch_.px.assign(static_cast<std::size_t>(scratch_.w) * scratch_.h,
                       assets::Rgba{0, 0, 0, 255});
    view.render(scratch_, 0, 0, scratch_.w, scratch_.h, f, entities);
    const int ox = kOriginX * s;
    const int oy = (kOriginY + kStripH) * s;
    for (int y = oy; y < fb.h; ++y) {
        const int sy = (y - oy) / s;
        if (sy >= scratch_.h) break;
        assets::Rgba* row = fb.px.data() + static_cast<std::size_t>(y) * fb.w;
        const assets::Rgba* src =
            scratch_.px.data() + static_cast<std::size_t>(sy) * scratch_.w;
        for (int x = ox; x < fb.w; ++x) {
            const int sx = (x - ox) / s;
            row[x] = sx < scratch_.w ? src[sx] : assets::Rgba{0, 0, 0, 255};
        }
    }
}

}  // namespace goc::game::ui
