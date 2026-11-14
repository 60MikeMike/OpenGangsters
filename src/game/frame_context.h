// (the CHANGED-SCOPE remainder): the per-frame
// context the screen modules take — the run() locals whose only consumers
// were the draw / hover / click lambdas: the composition target, the street
// camera, the floating-window chrome tier and the street selection. The
// frame driver builds one after the client resize has picked the tier and
// passes it to every screen call; the headless dumps build their own over
// their private framebuffer / camera / selection.
//
// AppContext (game/app_context.h) is the long-lived half — the services that
// outlive every frame; FrameContext is what changes from frame to frame.
#pragma once

#include <string>

#include "game/cell_info.h"

namespace goc::present {
struct Framebuffer;
class Camera;
}  // namespace goc::present

namespace goc::game {

// The street selection: the inspected cell (the business popup's target).
struct Selection {
    bool active = false;
    int fc = 0, fr = 0;
    CellInfo info;
    // Retail street-grammar line for the cell (0x60C590 via
    // World::location_text) — the panel's place row (no raw cells, U1).
    std::string location;
};

// UX8-03: the floating-window chrome scale is a client-size TIER, like
// retail's two interface banks (Interface\640 vs \800 select by resolution):
// 1x below the certified 1280x720 baseline, 2x from 1280x720 up.
inline int wnd_tier(int w, int h) { return (w >= 1280 && h >= 720) ? 2 : 1; }

struct FrameContext {
    present::Framebuffer& fb;   // the frame's composition target
    present::Camera& cam;       // the street camera
    int wnd_scale = 2;          // the chrome tier (wnd_tier of the client)
    Selection& sel;             // the street selection
};

}  // namespace goc::game
