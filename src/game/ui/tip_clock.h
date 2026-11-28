// U13 (U8-TIP.4 / U13): the retail tooltip clock, Tooltip_Update
// 0x42B600 on an id tip (the 0x42B4C0 setter: the hovered id +0x74 and the
// caller's anchor +0x78 / +0x7C, the text pointer +0x84 cleared).
//
// Fields (the Tooltip object): shown id +100, show deadline +104, the fast window
// +108 with its high-dword latch +112 (while the latch is 1 the qword compare
// `+108 < now` is false). Per update:
//  - the shown id equals the hovered one: nothing changes (a pending deadline
//    still runs out first);
//  - else, the latch clear and the fast window passed (`+108 < now`): the
//    deadline becomes now + 1000 and the latch is set - the change waits;
//  - else (inside the 500 ms after a tip closed, or a wait already armed): once
//    the deadline has passed the hovered id is shown (0 = the tip closes, and
//    the fast window becomes now + 500), with the anchor the caller passed on
//    that update.
// So a tip shows after a 1000 ms hover, at once within 500 ms of the last one
// closing; leaving a tip (id 0) keeps it up for the same 1000 ms, and a new id
// hovered meanwhile shows when that wait ends. The surface is then clamped to
// the screen (x + w > screen w -> x = screen w - w, the same for y, then >= 0).
#pragma once

#include <cstdint>

namespace goc::game::ui {

struct TipClock {
    int shown = 0;                  // +100 (0 = no tip)
    std::uint32_t deadline = 0;     // +104
    std::uint32_t fast_until = 0;   // +108
    bool latch = false;             // +112
    int ax = 0, ay = 0;             // +92 / +96: the shown tip's anchor

    // One 0x42B4C0 + 0x42B600 pass: `id` hovered (0 none) with anchor (x, y) at
    // `now` ms. Returns the id shown after it.
    int update(std::uint32_t now, int id, int x, int y) {
        if (shown != id && !latch && fast_until < now) {
            deadline = now + 1000;
            latch = true;
            return shown;
        }
        if (deadline > now) return shown;
        latch = false;
        if (shown == id) return shown;
        shown = id;
        if (id == 0) fast_until = now + 500;
        ax = x;
        ay = y;
        return shown;
    }
    // 0x42B600's tail: the surface (w x h) placed at the anchor inside the screen.
    void place(int w, int h, int screen_w, int screen_h, int& x, int& y) const {
        x = ax;
        y = ay;
        if (x + w > screen_w) x = screen_w - w;
        if (y + h > screen_h) y = screen_h - h;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
    }
};

}  // namespace goc::game::ui
