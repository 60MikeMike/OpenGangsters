// (feature, UI-ORDERBOX): the street view's ORDER BOX - the
// floating button column retail pops at the cursor when you select one of
// your men on the street (manual p80: "When you have selected your first
// hoods, an Order Box appears"). "U10".
//
// Retail (window type 2, the street view; all fields on the view object):
//  * open 0x70DA90(1) (thunk 0x4049F8): the box's top-left this[103] /
//    this[104] = the mouse (dword_80C9D0 / D4), held inside the view's
//    client rect this[42..45] (left, top, right, bottom) for the box size
//    this[105] / this[106] (the ctor 0x706E30 L302-307: WindowIcons
//    (dword_80CA24) fr 4's width / height); then, if it overlaps the clock
//    window's rect (dword_7C0020 +0..+12 = x, y, w, h; 0x74DE10 sets them:
//    the berth and Clock.spr fr 48's size), it moves beside the clock - to
//    its left (x = clock.x - w - 1) when the clock's x is at or past half
//    the screen width (word_7C0028 >> 1), else to its right (clock.x +
//    clock.w + 1) - and is clamped into the client again;
//  * close 0x70DA90(0): this[103] = -1 and this[120] (the armed order mode)
//    = -1 - one call disarms AND closes;
//  * draw 0x7074E0 L107-127: when this[103] != -1, fr 4 at (x, y), then for
//    each of the five mode buttons i (0..4) whose state byte +428+i is 1 the
//    lit face fr 38+i at (x + 4, y + 4 + 22 i) (state 2 would be fr 44, the
//    disabled face; nothing in the street class writes 2);
//  * states 0x709380 L597-607: each frame with the left button up and the
//    box open, every state goes to 0 and the armed mode's button to 1;
//  * hit 0x70BC00 L44-103: x in [x + 4, x + 26], y in 22-px bands from
//    y + 4: 413 Kill, 414 Assault, 415 Tail, 416 Go to, 417 Flee, 418
//    Cancel (to y + 136), each with its Tooltips caption row 50..55 at
//    (x + 34, band top); state 2 answers 11 (dead) instead;
//  * press 0x709380 L757-778: 413..417 set this[120] = 0..4 (the F1-F4 /
//    End modes); 418 = 0x70DA90(0) + the selection emptied.
// Coordinates here are framebuffer px; the art terms are times the chrome
// scale S. Session-transient (never serialized), like retail's view fields.
#pragma once

#include <string>

#include "game/app_assets.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

class OrderBox {
public:
    static constexpr int kFrameBase = 4;     // WindowIcons fr 4
    static constexpr int kFrameLit0 = 38;    // fr 38 + i: mode i lit
    static constexpr int kFrameDead = 44;    // the disabled face (unused)
    static constexpr int kFirstId = 413;     // 413..417 modes 0..4
    static constexpr int kCancelId = 418;
    static constexpr int kCaptionRow0 = 50;  // Tooltips rows 50..55 (1-based)
    static constexpr int kInset = 4;         // the button column's inset
    static constexpr int kButtonW = 22;      // x band [x+4, x+26]
    static constexpr int kButtonH = 22;
    static constexpr int kCaptionDx = 34;    // the caption anchor x offset

    struct Rect {
        int l = 0, t = 0, r = 0, b = 0;      // left, top, right, bottom
    };
    struct ClockRect {
        int x = 0, y = 0, w = 0, h = 0;      // dword_7C0020 +0..+12
    };

    bool open() const { return x_ != -1; }
    int x() const { return x_; }
    int y() const { return y_; }
    // The box size this[105] / this[106] (fr 4 times S; 0 without art).
    int w() const { return w_; }
    int h() const { return h_; }
    void set_size(int w, int h) {
        w_ = w;
        h_ = h;
    }
    // fr 4's size times S from the bank (0x706E30 L302-307).
    void size_from(const AppAssets& assets, int S);

    // 0x70DA90(1): place the box at the mouse inside `client`, clear of the
    // clock. `screen_w` = word_7C0028 (the screen width).
    void open_at(int mx, int my, const Rect& client, const ClockRect& clock,
                 int screen_w);
    // The box half of 0x70DA90(0).
    void close() { x_ = -1; }
    // UI-ORDERBOX-B: 0x7073D0's restore writes this[103] / this[104]
    // straight (x -1 = closed again).
    void place(int x, int y) {
        x_ = x;
        y_ = y;
    }

    // 0x70BC00 L44-103 at chrome scale S: 413..418 for a button, 0 off the
    // column (and while closed). No button is ever in state 2 here, so the
    // 11 answer never arises.
    int hit(float mx, float my, int S) const;
    // The Tooltips caption row (1-based) for a box id, 0 for none.
    static int caption_row(int id) {
        return (id >= kFirstId && id <= kCancelId) ? id - kFirstId + kCaptionRow0
                                                   : 0;
    }
    // The armed mode a press sets (413..417 -> 0..4), -1 for 418 / others.
    static int press_mode(int id) {
        return (id >= kFirstId && id < kCancelId) ? id - kFirstId : -1;
    }

    // 0x7074E0 L107-127: fr 4 and the lit face of `armed_mode` (-1 none).
    void draw(present::Framebuffer& out, const AppAssets& assets, int S,
              int armed_mode) const;
    // The hover caption (the 0x70BC00 anchor) of `id` at scale S.
    void draw_caption(present::Framebuffer& out, const AppAssets& assets,
                      int S, int id) const;

private:
    int x_ = -1, y_ = -1;   // this[103] / this[104]; x -1 = closed
    int w_ = 0, h_ = 0;     // this[105] / this[106]
};

}  // namespace goc::game::ui
