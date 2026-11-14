#include "game/page_transitions.h"

#include <utility>

#include "platform/sdl/sdl_platform.h"

namespace goc::game {

void PageTransitions::begin(int out_step, std::function<void()> swap) {
    if (fade_.active()) {
        // Defensive: transitions can't normally start mid-fade (input is
        // eaten); never LOSE the action if one does.
        swap();
        return;
    }
    pending_ = std::move(swap);
    fade_.begin_out(out_step);
}

std::function<void()> PageTransitions::take_pending() {
    std::function<void()> swap = std::move(pending_);
    pending_ = nullptr;
    return swap;
}

void PageTransitions::filter_input(platform::InputFrame& in) {
    if (fade_.active()) {
        // Buffer the first click of the fade window before the eat
        // (coordinates included — the arrived page hit-tests THERE, not at
        // wherever the cursor sits post-fade); later clicks in the same
        // window are dropped so a double-click delivers once.
        if (in.clicked && !click_pending_) {
            click_pending_ = true;
            click_x_ = in.click_x;
            click_y_ = in.click_y;
        }
        in.clicked = false;
        in.right_clicked = false;
        in.escape = false;
        in.enter = false;
        in.space = false;
        in.qa_book_toggle = false;
        in.backspace = false;
        in.text.clear();
        in.keys.clear();
        // The gamepad is input too (its buttons reach the action
        // table, its d-pad pans the street and walks the focus ring).
        in.pad.clear();
        in.pad_dpad_x = 0;
        in.pad_dpad_y = 0;
        in.pan_x = 0.0f;
        in.pan_y = 0.0f;
        in.zoom_mul = 1.0f;
    } else if (click_pending_) {
        // First post-fade frame: deliver the buffered click through the
        // normal input path — the arrived page's click chain (menu widgets,
        // book, world routing) resolves it exactly like a live press at
        // those coordinates. A real click on this same frame is subsumed
        // (still one delivery, the buffered one wins).
        click_pending_ = false;
        in.clicked = true;
        in.click_x = click_x_;
        in.click_y = click_y_;
    }
}

}  // namespace goc::game
