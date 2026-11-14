// The clock window's default berth.
//
// Retail session init 0x72BA90 creates the 67x88 clock window at
// (screenW - 100, screenH - 100) — 0x72C17C..0x72C18D push w - 0x64 and
// h - 0x64 into sub_40175D (bank loader 0x74DE10) —
// and that clock is the street view's ONLY persistent chrome besides the
// view itself (the recode-only WEEK/SPEED bar, gang scoreboard and world
// minimap were removed with C1TO1-6 = REMOVE ALL). Retail draws it 1:1
// at each of its clients (0x74DF90 -> the plain blit 0x6A0820), so the recode
// passes the chrome tier: scale 1 = retail's anchor at 640 / 800 / 1024; the
// insets scale on the larger clients where the chrome tier is 2.
#pragma once

namespace goc::game::ui {

inline constexpr int kClockAnchorInset = 100;   // retail W-0x64 / H-0x64
inline constexpr int kClockFaceW = 67;          // CLOCK fr 48 (0x74DE10 L41)
inline constexpr int kClockFaceH = 88;

struct ClockBerth {
    int x = 0, y = 0;
};

constexpr ClockBerth clock_default_berth(int fb_w, int fb_h, int scale) {
    return {fb_w - kClockAnchorInset * scale, fb_h - kClockAnchorInset * scale};
}

}  // namespace goc::game::ui
