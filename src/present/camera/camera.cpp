#include "present/camera/camera.h"

#include <algorithm>

namespace goc::present {

void Camera::set_zoom(float z) {
    zoom_ = std::clamp(z, kMinZoom, kMaxZoom);
}

void Camera::zoom_by(float factor) {
    set_zoom(zoom_ * factor);
}

void Camera::world_to_screen(float wx, float wy, float view_w, float view_h,
                            float& sx, float& sy) const {
    if (flipped_) {
        // 180-degree rotated view: IsoView draws the mirrored frame from the
        // mirrored focus M(cam), and a world point P lands at M(P); since
        // M(P) - M(cam) = cam - P the composed projection is a pure offset
        // negation — app overlays anchored on world points coincide exactly
        // with the mirrored render without knowing the mirror constants.
        sx = (x_ - wx) * zoom_ + view_w * 0.5f;
        sy = (y_ - wy) * zoom_ + view_h * 0.5f + centre_dy_;
        return;
    }
    sx = (wx - x_) * zoom_ + view_w * 0.5f;
    sy = (wy - y_) * zoom_ + view_h * 0.5f + centre_dy_;
}

}  // namespace goc::present
