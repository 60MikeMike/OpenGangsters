// "Do you really want to quit?", the dialog behind the close box of the
// street, the Rooftop and the City Plan (0x738EB0: at most one, factory type 17,
// then centred by 0x4A6010). Seen live: ui23_retail_x_button.png.
//
//  - Text and buttons: 0x5A8D00 -> 0x4A5800 (+0x3C, the modal grab) -> 0x4A5830
//    (text, no title, mode 4 = Buttons.spr fr 6 and fr 8). No client art: pal 245
//    with the text in pal 76 (ctor 0x4A5480).
//  - Size (0x4A5830 + 0x736B90): cw = both buttons + 8 between + 4 + 4, down to a
//    multiple of 4. ch = 32 + the height of Buttons.spr fr 0, then one line at a
//    time until the wrapped text fits. Stock art gives 124x109 and (256,185) at 640,
//    which the capture shows pixel for pixel.
//  - Input (0x5A8D40, polled): Esc = No at once; RETURN = Yes; a press on the box
//    closes (0x4A5E60); a press anywhere inside then a release over 408 = Yes
//    (+0x16D0 + a step-10 fade), over 409 = No. The title drags it (+0x2C), on 4-px
//    x steps (0x736110).
//  - Retail fires RETURN on the key's release; the recode has only the press.
//  - Nothing in the game stops for it: dword_7B3B84, the grab, is read by the
//    window driver alone (0x62D850, 0x62E360, 0x62ECA0), so the clock runs on.
#pragma once

#include <functional>

#include "game/app_assets.h"
#include "game/ui/screen.h"

namespace goc::platform {
struct InputFrame;
}

namespace goc::game::ui {

class QuitDialogWindow final : public Screen {
public:
    static constexpr int kYesId = 408, kNoId = 409;
    static constexpr int kFaceYes = 6, kFaceNo = 8;   // Buttons.spr, +1 pressed
    static constexpr int kInk = 76, kFill = 245;      // palette indices

    // Everything in design px, on a design screen of (sw, sh).
    struct Geometry {
        int x = 0, y = 0, cw = 0, ch = 0;
        int yes_x = 0, no_x = 0, btn_y = 0;   // client-relative
    };
    static Geometry measure(int sw, int sh, int w_yes, int w_no, int h0,
                            int line_h, int lines);

    explicit QuitDialogWindow(const AppAssets& assets) : assets_(assets) {}

    std::function<void()> on_yes;   // +0x16D0 + the fade: leave for the menu

    bool active() const { return active_; }
    const Geometry& geometry() const { return geo_; }
    bool face_pressed(int id) const { return active_ && held_ == id; }

    void raise();                   // 0x738EB0
    void cancel() { close(); }      // Esc, the box, 409
    void confirm();                 // RETURN
    void close();
    // A frame's pointer while the dialog is up: the press, the drag, the release.
    void pointer(const FrameContext& fc, const platform::InputFrame& in);
    // The hit code at screen (x,y): 0 outside, 1-8 edges, 9 client, 400 box,
    // 402 title, 408 Yes, 409 No (0x4A5EE0).
    int code_at(int S, float x, float y) const;

    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;

private:
    void place();

    const AppAssets& assets_;
    Geometry geo_;
    bool active_ = false;
    int sw_ = 640, sh_ = 480;
    int held_ = 0;         // the button the press latched (its face shows)
    bool pressed_ = false; // +392: a press inside is waiting for its release
    bool dragging_ = false;
    int last_x_ = 0, last_y_ = 0;
};

}  // namespace goc::game::ui
