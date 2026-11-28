// 102: the City Plan window — see city_plan_window.h.
#include "game/ui/city_plan_window.h"

#include <algorithm>

#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"

namespace goc::game::ui {

using present::CityPlanView;

void CityPlanWindow::clamp(const core::CityGrid& grid, int cw, int ch) {
    CityPlanView::clamp_camera(static_cast<int>(grid.width()),
                               static_cast<int>(grid.height()), cw, ch,
                               kStripH, cam_x_, cam_y_);
}

void CityPlanWindow::set_fp_size(int cw, int ch, int mode) {
    // 0x4EBCD0: modes 1/2 measure a Street view, the others a Rooftop.
    const bool street = mode == 1 || mode == 2;
    fp_w_ = CityPlanView::footprint_w(cw, street);
    fp_h_ = CityPlanView::footprint_h(ch, street);
}

void CityPlanWindow::open(const core::CityGrid& grid, int world_x,
                          int world_y, int fbw, int fbh, int S, int mode) {
    const int s = std::max(1, S);
    const int cw = fbw / s - kFrameW, ch = fbh / s - kFrameH;
    last_cw_ = cw;
    last_ch_ = ch;
    // A new window (ctor 0x4EAD90 -> base 0x736DA0: this[54] = 0,
    // this[58] = 0). A re-centre of the open plan (vt+0x74 0x4EBB10) keeps
    // its cycle.
    if (!active_) {
        blink_ = 0;
        blink_left_ = -1.0;
    }
    active_ = true;
    fp_armed_ = false;   // 0x4EBB10: this[74] = 0, this[75] = -1
    fp_x0_ = -1;
    dragging_ = false;
    set_fp_size(cw, ch, mode);
    CityPlanView::centre_camera(world_x, world_y, cw, ch - kStripH, cam_x_,
                                cam_y_);
    clamp(grid, cw, ch);
    flash_ = mode == 1 || mode == 2 || mode == 3;
    flash_t_ = 0.0;
    if (flash_) {
        const int px = CityPlanView::kBlock * world_x / 480;
        const int py = CityPlanView::kBlock * world_y / 480;
        fl_x0_ = px - fp_w_ / 2;
        fl_x1_ = fl_x0_ + fp_w_;
        fl_y0_ = py - fp_h_ / 2;
        fl_y1_ = fl_y0_ + fp_h_;
    }
}

void CityPlanWindow::toggle_footprint(bool rooftop) {
    const int cw = last_cw_, ch = last_ch_;
    if (rooftop) {
        // 103: disarm when a rooftop footprint is up, else arm one (mode 3).
        if (fp_armed_ && fp_rooftop_) {
            fp_armed_ = false;
            fp_x0_ = -1;
        } else {
            fp_armed_ = true;
            fp_rooftop_ = true;
            set_fp_size(cw, ch, 3);
        }
        return;
    }
    // 104: arm a street footprint unless one is already up (mode 1).
    if (!fp_armed_ || fp_rooftop_) {
        fp_armed_ = true;
        fp_rooftop_ = false;
        set_fp_size(cw, ch, 1);
    } else {
        fp_armed_ = false;
        fp_x0_ = -1;
    }
}

void CityPlanWindow::tick(const core::CityGrid& grid, double dt, float mx,
                          float my, bool rmb, int fbw, int fbh, int S) {
    if (!active_) return;
    // 0x4EC770 runs 0x7368C0 first (L38); its L55-62 colour cycle
    // (this[57] = -1 ends the two-entry list, so it alternates 1 / 0).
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
    // 0x4EB4E0: while the drag latch holds, cam += mouse - anchor.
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
    // 0x4EB9C0: the footprint follows the pointer over the client; hidden
    // on the strip or while dragging.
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
    if (!label_.empty()) {
        label_t_ += dt;
        if (label_t_ >= kLabelLife) label_.clear();   // this[126] < now
    }
    if (layers & CityPlanView::kLayerTerritory) {
        phase_t_ += dt;
        while (phase_t_ >= 0.5) {   // +412 = now + 500, +408 cycles 0..3
            phase_t_ -= 0.5;
            phase_ = (phase_ + 1) & 3;
        }
    }
}

CityPlanWindow::Press CityPlanWindow::click(const core::CityGrid& grid,
                                            float x, float y, int S, int& wx,
                                            int& wy) {
    if (!active_) return Press::None;
    const int s = std::max(1, S);
    const int dx = static_cast<int>(x / static_cast<float>(s)) - kOriginX;
    const int dy = static_cast<int>(y / static_cast<float>(s)) - kOriginY - kStripH;
    if (dy < 0) return Press::None;
    if (fp_armed_) {
        // 0x4EB730: the footprint centre's world point (480 px per block).
        wx = 480 * (dx + fp_w_ / 2 + cam_x_) / CityPlanView::kBlock;
        wy = 480 * (dy + fp_h_ / 2 + cam_y_) / CityPlanView::kBlock;
        return fp_rooftop_ ? Press::OpenRooftop : Press::OpenStreet;
    }
    // 0x4EC770 L156-168: select the block under the pointer, 4-s label.
    const int bc = (cam_x_ + dx) >> 5;
    const int br = (cam_y_ + dy) >> 5;
    if (bc < 0 || br < 0 || bc >= static_cast<int>(grid.width()) ||
        br >= static_cast<int>(grid.height()))
        return Press::None;
    const std::size_t blk = static_cast<std::size_t>(br) * grid.width() +
                            static_cast<std::size_t>(bc);
    label_ = CityPlanView::zone_label(grid.block_zone(blk));
    label_t_ = 0.0;
    // 0x4EC3D0: w = text + 6, h = font + 6, above the pointer, clamped to
    // the map client (map px).
    const SprFont* f = assets_.tip_font  ? &*assets_.tip_font
                       : assets_.ui_font ? &*assets_.ui_font
                                         : nullptr;
    const int cw = last_cw_ > 0 ? last_cw_ : 0;
    const int mh = (last_ch_ > 0 ? last_ch_ : 0) - kStripH;
    lb_w_ = (f ? f->text_width(label_) : static_cast<int>(label_.size()) * 6) + 6;
    lb_h_ = (f ? f->line_height() : 8) + 6;
    lb_x_ = cam_x_ + dx - (lb_w_ >> 1);
    lb_y_ = cam_y_ + dy - lb_h_ - 5;
    if (lb_w_ + lb_x_ - cam_x_ > cw) lb_x_ = cam_x_ + cw - lb_w_;
    if (lb_h_ + lb_y_ - cam_y_ > mh) lb_y_ = cam_y_ + mh - lb_h_;
    if (lb_x_ - cam_x_ < 0) lb_x_ = cam_x_ + 4;
    if (lb_y_ - cam_y_ < 0) lb_y_ = cam_y_;
    return Press::Label;
}

void CityPlanWindow::draw(present::Framebuffer& fb, int S,
                          const core::CityGrid& grid, int local_gang) const {
    if (!active_) return;
    const int s = std::max(1, S);
    const int cw = fb.w / s - kFrameW, ch = fb.h / s - kFrameH;
    present::CityPlanArt art;
    art.tiles = assets_.plan_tiles ? &*assets_.plan_tiles : nullptr;
    art.eco = assets_.eco_tiles ? &*assets_.eco_tiles : nullptr;
    art.borders = assets_.low_borders ? &*assets_.low_borders : nullptr;
    art.hq = assets_.hq_bank ? &*assets_.hq_bank : nullptr;
    art.pal = assets_.pal ? &*assets_.pal : nullptr;
    present::CityPlanFrame f;
    f.cam_x = cam_x_;
    f.cam_y = cam_y_;
    f.layers = layers;
    f.local_gang = local_gang;
    f.plane_phase = phase_;
    if (fp_x0_ != -1) {
        f.fp_x0 = fp_x0_;
        f.fp_y0 = fp_y0_;
        f.fp_x1 = fp_x0_ + fp_w_;
        f.fp_y1 = fp_y0_ + fp_h_;
    }
    f.flash = flash_;
    f.fl_x0 = fl_x0_;
    f.fl_y0 = fl_y0_;
    f.fl_x1 = fl_x1_;
    f.fl_y1 = fl_y1_;
    f.flash_colour = blink_ == 0 ? CityPlanView::kFlashColour
                                 : CityPlanView::kFlashColour1;
    const CityPlanView view(grid, art);
    // Design-px render (+ the label), then the nearest-neighbour S upscale.
    present::Framebuffer& out = s == 1 ? fb : scratch_;
    int ox = kOriginX;
    int oy = kOriginY + kStripH;
    if (s != 1) {
        scratch_.w = cw;
        scratch_.h = ch - kStripH;
        if (scratch_.h <= 0) return;
        scratch_.px.assign(static_cast<std::size_t>(scratch_.w) * scratch_.h,
                           assets::Rgba{0, 0, 0, 255});
        ox = 0;
        oy = 0;
    }
    view.render(out, ox, oy, cw, ch - kStripH, f);
    if (!label_.empty() && assets_.pal) {
        // The 0x4EC3D0 plate: fill 253, rule 213, text 134 at (3,3).
        const auto& pal = *assets_.pal;
        const SprFont* ft = assets_.tip_font  ? &*assets_.tip_font
                            : assets_.ui_font ? &*assets_.ui_font
                                              : nullptr;
        const int lx = ox + lb_x_ - cam_x_, ly = oy + lb_y_ - cam_y_;
        fill_rect_alpha(out, lx, ly, lb_w_, lb_h_, pal[253], 255);
        outline_rect(out, lx, ly, lb_w_, lb_h_, 1, pal[213]);
        hud_text(out, ft, lx + 3, ly + 3, 1, pal[134], label_);
    }
    if (s == 1) return;
    const int px0 = kOriginX * s;
    const int py0 = (kOriginY + kStripH) * s;
    for (int y = py0; y < fb.h; ++y) {
        const int sy = (y - py0) / s;
        if (sy >= scratch_.h) break;
        assets::Rgba* row = fb.px.data() + static_cast<std::size_t>(y) * fb.w;
        const assets::Rgba* src =
            scratch_.px.data() + static_cast<std::size_t>(sy) * scratch_.w;
        for (int x = px0; x < fb.w; ++x) {
            const int sx = (x - px0) / s;
            row[x] = sx < scratch_.w ? src[sx] : assets::Rgba{0, 0, 0, 255};
        }
    }
}

}  // namespace goc::game::ui
