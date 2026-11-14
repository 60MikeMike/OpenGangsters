// Free pan/zoom camera over the isometric world. Pure math; no platform
// dependency. The street's scroll clamp is not here: retail clamps only the
// map point under the client centre (0x7079B0 / 0x7078E0 / 0x7090C0;
// IsoView::clamp_focus_to_grid). The viewport-box clamp of
// wave-11 R3 (clamp_focus) lost its last caller there and was removed.
// Offscreen fit-to-extent renders (minimap, book map) use
// their own unclamped Camera objects.
#pragma once

namespace goc::present {

class Camera {
public:
    // Relative pan in SCREEN pixels (divided by zoom -> world units).
    void pan(float dx, float dy) { x_ += dx / zoom_; y_ += dy / zoom_; }
    // Absolute focus in world units.
    void set_focus(float x, float y) { x_ = x; y_ = y; }
    void zoom_by(float factor);
    void set_zoom(float z);

    // R7 flipped map: the original's per-view 180-degree rotation flag
    // (street-view window +0x13C, toggled by the rotate command through
    // 0x709380/0x707EB0/0x738070). The focus stays a NORMAL-frame world
    // point in both modes — IsoView derives the mirrored frame internally,
    // so the same city spot stays centred across a toggle (the retail
    // pivot-on-centre-block behaviour). Aux renders (minimap, clipboard
    // map) use their own Camera objects and stay north-up, matching the
    // original's per-window flag.
    void set_flipped(bool f) { flipped_ = f; }
    bool flipped() const { return flipped_; }

    float x() const { return x_; }
    float y() const { return y_; }
    float zoom() const { return zoom_; }

    // Where the focus sits below the viewport's middle, in screen px.
    // The street's client starts under the title bar and the strip, and
    // 0x737F20 centres on the client (0 for every other camera).
    void set_centre_dy(float dy) { centre_dy_ = dy; }
    float centre_dy() const { return centre_dy_; }

    // The window the view is composed for, as retail hands it to
    // the compose 0x5C5400 (the cut-away wedge's inputs). view_w / view_h
    // are 0x5C5400's viewW / viewH: the street passes its OUTER window size
    // (0x7074E0 -> 0x738490, the client + 8 x 25 of frame), a watch window
    // its client (0x4A8D10 -> vt+0x6C). client_w / client_h are the client
    // the scroll centres on (0x737F20, vt+0x6C = 0x737E30, the strip left
    // out). band = 0x5C5400's rebuildPick: 1 for the street (the 45 % / 10 %
    // chevron band), 0 for a watch window (one V at the client centre, no
    // rings). All 0 = unset: IsoView takes the full-screen street window of
    // the frame it draws (fb, chrome scale 1).
    struct ComposeWindow {
        int view_w = 0, view_h = 0;
        int client_w = 0, client_h = 0;
        bool band = true;
    };
    void set_compose_window(const ComposeWindow& w) { window_ = w; }
    const ComposeWindow& compose_window() const { return window_; }

    // World (fine-cell) coordinate -> screen pixel, given the viewport centre.
    void world_to_screen(float wx, float wy, float view_w, float view_h,
                         float& sx, float& sy) const;

private:
    float x_ = 0.0f;      // world focus (fine-cell units)
    float y_ = 0.0f;
    float zoom_ = 1.0f;   // pixels per world unit multiplier
    bool flipped_ = false;
    float centre_dy_ = 0.0f;
    ComposeWindow window_;
    // Low floor: offscreen fit-to-extent renders (minimap) need tiny zooms;
    // the interactive loop applies its own tighter clamp.
    static constexpr float kMinZoom = 0.004f;
    static constexpr float kMaxZoom = 8.0f;
};

}  // namespace goc::present
