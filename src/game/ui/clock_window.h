// The clock window (0x74DD30 family), moved out of
// app.cpp's run() as a Screen for the window stack: face + 25-angle
// hand + day disc + gauge + speed buttons, all placed by frame hot-offsets
// at the clock origin. Retail draws every part 1:1 through the plain
// blit 0x6A0820 at each retail client (640 / 800 / 1024: 0x74DF90), so the
// clock takes the chrome tier (1 there; 2 only on the recode's larger
// clients, as every other window does). Standalone (no chrome); its state stays
// public — the frame driver's drag follow and press-latch release still
// write it (moves those).
#pragma once

#include <cstddef>

#include "game/app_assets.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"

namespace goc::core {
class World;
}

namespace goc::game {
class SimCommands;
}
namespace goc::platform {
struct InputFrame;
}

namespace goc::game::ui {

struct ClockState {
    float x = -1.0f, y = -1.0f;   // top-left (screen px); -1 = unplaced
    bool dragging = false;
    bool user_moved = false;      // dragged at least once -> keep position
    int anchored_w = 0, anchored_h = 0;  // fb size the berth was placed for
    int scale = 1;                // the chrome tier of the last draw
    float drag_dx = 0.0f, drag_dy = 0.0f;
    // (wave-15): the retail press latch (+0x38 "last pressed") — a
    // speed-lug press draws the PRESSED frame (minus fr 1 / plus fr 4,
    // 0x74DF90 L52-105) while the button is held.
    int pressed_lug = 0;   // 0 none / 1 slower / 2 faster
};

class ClockWindow final : public Screen {
public:
    ClockWindow(const core::World& world, const AppAssets& assets,
                SimCommands& cmd, UiCues& cues)
        : world_(world), assets_(assets), cmd_(cmd), cues_(cues) {}

    ClockState state;

    // Pixel-mask hit against a ClockButtons frame at its hot-offset berth —
    // the original's 0x74E1C0 discipline (sprite_mask_hit_test 0x6A1420).
    bool mask_hit(std::size_t frame, float mx, float my) const;

    void draw(FrameContext& fc) override;
    // The speed lugs step the scheduler speed; the face silhouette starts
    // a drag. true = the press hit the clock.
    bool click(FrameContext& fc, float x, float y) override;
    // The drag follow (the held mouse, clamped to the client; the
    // original latches the offset — wnd_drag 0x735F80) and the lug
    // press latch's release.
    void follow_drag(const platform::InputFrame& in,
                     const present::Framebuffer& fb);

private:
    const core::World& world_;
    const AppAssets& assets_;
    SimCommands& cmd_;
    UiCues& cues_;
};

}  // namespace goc::game::ui
