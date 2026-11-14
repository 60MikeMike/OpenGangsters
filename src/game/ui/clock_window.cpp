#include "game/ui/clock_window.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/sim/world.h"
#include "core/tick/scheduler.h"
#include "game/sim_commands.h"
#include "game/ui/clock_berth.h"
#include "game/ui/scaled_blit.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

void ClockWindow::draw(FrameContext& fc) {
    const auto& clock_bank = assets_.clock_bank;
    const auto& clock_btns = assets_.clock_btns;
    if (!clock_bank || clock_bank->size() < 50 || !clock_btns ||
        clock_btns->size() < 6)
        return;
    present::Framebuffer& out = fc.fb;
    ClockState& clock = state;
    clock.scale = fc.wnd_scale;
    const int scale = clock.scale;
    // Default berth = the retail session-init anchor:
    // 0x72BA90 creates the clock at (screenW - 100, screenH - 100), insets
    // scaled with the chrome tier (ui/clock_berth.h). Re-anchor when the
    // framebuffer size changes (QA f10: after a maximize the clock floated
    // mid-screen); a user drag pins it, then it only clamps.
    if (out.w != clock.anchored_w || out.h != clock.anchored_h) {
        if (clock.x < 0 || !clock.user_moved) {
            const ClockBerth b = clock_default_berth(out.w, out.h, scale);
            clock.x = static_cast<float>(b.x);
            clock.y = static_cast<float>(b.y);
        } else {
            clock.x = std::clamp(clock.x, 0.0f,
                                 static_cast<float>(out.w - 67 * scale));
            clock.y = std::clamp(clock.y, 0.0f,
                                 static_cast<float>(out.h - 88 * scale));
        }
        clock.anchored_w = out.w;
        clock.anchored_h = out.h;
    }
    const int cx = static_cast<int>(clock.x), cy = static_cast<int>(clock.y);
    const auto put = [&](std::size_t frame) {
        if (frame >= clock_bank->size()) return;
        const goc::assets::Sprite& s = (*clock_bank)[frame];
        if (s.w <= 0) return;
        draw_sprite_scaled(out, s, cx + s.hotspot_x * scale,
                           cy + s.hotspot_y * scale, s.w * scale,
                           s.h * scale);
    };
    // Time decode (0x74DF20 + 0x5C3BC0): the week is exactly 1625 display
    // steps (25 hand angles x 13 revolutions/day x 5 day plates) and u
    // counts UP 0 -> 1624 with ELAPSED week time. 0x5C3BC0 returns
    // clockScale*(weekStart + weekLen - simTime) = REMAINING time (simTime
    // +0x16DC ascends 30*speed per tick, 0x663EF0 L827), so 0x74DF20's
    // u = (0xFFFFFFFF - units)/0x285470 ascends. hand = u%25 walks the fr
    // 1-25 ring (authored 12->3->6->9 o'clock) CLOCKWISE, 13 revs/day;
    // disc = (u/25)%13 GROWS through the day; gauge = min(u/325,4) = day
    // plate MON..FRI. Misread u as counting down (its 0x5C3BC0
    // pseudocode swapped the +0x944/+0x16DC roles) — porting that ran the
    // hand counter-clockwise and the day plate FRI->MON. The 1624 clamp
    // mirrors the retail freeze just short of rollover (0x5C3BC0 pins
    // simTime to weekLen-60).
    const std::uint64_t tpw = world_.ticks_per_week();
    const std::uint64_t prog =
        std::min<std::uint64_t>(world_.week_progress_ticks(), tpw);
    const std::uint64_t u =
        tpw ? std::min<std::uint64_t>(prog * 1625 / tpw, 1624) : 0;
    const int hand = static_cast<int>(u % 25);
    const int disc = static_cast<int>((u / 25) % 13);
    const int gauge = static_cast<int>(std::min<std::uint64_t>(u / 325, 4));
    const int idx = std::clamp(world_.scheduler().speed_level(), 0, 4);
    const int mult = core::Scheduler::speed_multiplier(idx);
    put(mult >= 10 ? 49 : 48);            // face (49 = fast-forward)
    if (mult < 10) put(1 + static_cast<std::size_t>(hand));
    put(26 + static_cast<std::size_t>(gauge));
    if (disc != 0) put(30 + static_cast<std::size_t>(disc));
    put(43 + static_cast<std::size_t>(idx));  // speed marker
    // Speed buttons (ClockButtons: 0-2 slower / 3-5 faster).
    const auto put_btn = [&](std::size_t frame) {
        if (frame >= clock_btns->size()) return;
        const goc::assets::Sprite& s = (*clock_btns)[frame];
        if (s.w <= 0) return;
        draw_sprite_scaled(out, s, cx + s.hotspot_x * scale,
                           cy + s.hotspot_y * scale, s.w * scale,
                           s.h * scale);
    };
    // The held press shows the retail PRESSED faces (fr 1/4);
    // otherwise normal/at-limit per the 0x74DF90 release step.
    put_btn(clock.pressed_lug == 1 ? 1 : (idx == 0 ? 2 : 0));
    put_btn(clock.pressed_lug == 2 ? 4 : (idx == 4 ? 5 : 3));
}

// Buttons test their own frame masks, everything else tests fr 9, the 67x88
// full-face silhouette. The old body test used the UN-hotted 67x88
// box, which starts 2 px left of the drawn face and ends 2 px short of its
// right bezel — clicks on visible clock art fell through to city
// selection and popped building chips under the clock.
bool ClockWindow::mask_hit(std::size_t frame, float mx, float my) const {
    const auto& clock_btns = assets_.clock_btns;
    if (!clock_btns || frame >= clock_btns->size()) return false;
    const goc::assets::Sprite& s = (*clock_btns)[frame];
    if (s.w <= 0 || s.h <= 0) return false;
    const int scale = state.scale;
    const float ox = state.x + static_cast<float>(s.hotspot_x * scale);
    const float oy = state.y + static_cast<float>(s.hotspot_y * scale);
    const int gx = static_cast<int>(std::floor((mx - ox) / scale));
    const int gy = static_cast<int>(std::floor((my - oy) / scale));
    if (gx < 0 || gx >= s.w || gy < 0 || gy >= s.h) return false;
    return s.pixels[static_cast<std::size_t>(gy) * s.w + gx].a != 0;
}

bool ClockWindow::click(FrameContext& fc, float mx, float my) {
    (void)fc;
    const auto& clock_btns = assets_.clock_btns;
    if (!clock_btns || clock_btns->size() < 10 || state.x < 0) return false;
    if (mask_hit(0, mx, my)) {          // slower lug (upper-left)
        cmd_.set_speed({std::max(0, world_.scheduler().speed_level() - 1)});
        state.pressed_lug = 1;   // Retail press latch (fr 1)
        cues_.play(UiCue::Click);
        return true;
    }
    if (mask_hit(3, mx, my)) {          // faster lug (upper-right)
        cmd_.set_speed({std::min(4, world_.scheduler().speed_level() + 1)});
        state.pressed_lug = 2;   // Retail press latch (fr 4)
        cues_.play(UiCue::Click);
        return true;
    }
    // Body = the fr 9 face silhouette -> start a drag (§9.3). The lower
    // decorative lug pair is part of this mask in the original too —
    // dragging (not speed) on those is FAITHFUL.
    if (mask_hit(9, mx, my)) {
        state.dragging = true;
        state.drag_dx = mx - state.x;
        state.drag_dy = my - state.y;
        return true;
    }
    return false;
}

// Moved verbatim from the frame driver.
void ClockWindow::follow_drag(const platform::InputFrame& in,
                              const present::Framebuffer& fb) {
    ClockState& clock = state;
    const int scale = clock.scale;
    if (clock.dragging) {
        if (!in.lmb_down) {
            clock.dragging = false;
        } else {
            clock.user_moved = true;
            clock.x = std::clamp(in.mouse_x - clock.drag_dx, 0.0f,
                                 static_cast<float>(fb.w - 67 * scale));
            clock.y = std::clamp(in.mouse_y - clock.drag_dy, 0.0f,
                                 static_cast<float>(fb.h - 88 * scale));
        }
    }
    // The lug press latch drops on release (0x74DF90's
    // release step redraws normal/at-limit).
    if (!in.lmb_down) clock.pressed_lug = 0;
}

}  // namespace goc::game::ui
