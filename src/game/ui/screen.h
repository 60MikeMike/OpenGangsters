// The screen contract. A screen builds ONE widget list per
// frame in layout() and every later pass of that frame consumes it: draw
// paints it, hit answers the cursor pick, click routes the press. The
// floating windows are the first implementers (a Window is a Screen
// in the z-ordered stack); the menu, the book and the street view follow.
#pragma once

#include "game/frame_context.h"
#include "game/ui/widget.h"

namespace goc::game::ui {

class Screen {
public:
    virtual ~Screen() = default;

    // Lay out this frame's widget list. Runs once per frame once the frame's
    // constants are known (client size, chrome tier, fonts) and reads ONLY
    // those: state a later phase of the same frame can still change (a
    // timer, an arrival, a drag follow) is read live by draw / hit / click
    // (immediate mode), so every pass sees the state it runs against.
    virtual void layout(const FrameContext& fc) { (void)fc; }
    // Paint into fc.fb; a no-op while the screen is down.
    virtual void draw(FrameContext& fc) = 0;
    // The cursor slot the screen shows at window point (x,y) — the
    // wnd_cursor_for_hit 0x735F80 mapping: 8 arrow (live widgets, close
    // boxes), 9 deny (dead slots, an immovable title), 10 the client
    // crosshair, 11 move (a movable title); -1 = the point misses it.
    virtual int hit(const FrameContext& fc, float x, float y) const {
        (void)fc; (void)x; (void)y;
        return -1;
    }
    // Route a press at (x,y); true = consumed (the routing walk stops).
    virtual bool click(FrameContext& fc, float x, float y) {
        (void)fc; (void)x; (void)y;
        return false;
    }

    // This frame's widget list (empty for a screen without widgets).
    const WidgetList& widgets() const { return widgets_; }

protected:
    // mutable: hit() is the hover pass and refreshes the widgets' hover
    // flags — presentation state, not the screen's model.
    mutable WidgetList widgets_;
};

}  // namespace goc::game::ui
