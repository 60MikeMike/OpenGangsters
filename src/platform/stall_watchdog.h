// Main-loop stall watchdog — the retail busy pocket-watch.
//
// Retail model (cursor_render_thread 0x62EED0 @0x62EFB8): the frame driver
// stamps dword_80CA08 = GetTickCount() every frame (0x62D850); a dedicated
// thread watches the stamp and, when it goes stale by > 500 ms (main thread
// blocked in a load/crunch), saves the live cursor id (dword_80C3C0), swaps
// to id 25 and animates 25 + dword_7B3BB8 with the phase advancing every
// 200 ms (12 phases = Sprites.spr fr 25-36), restoring the saved id when
// frames resume.
//
// Recode port: same watchdog shape over the SDL frame loop.
// The main loop stamps once per frame; the thread detects staleness and
// swaps the OS cursor to the animated watch. The OS cursor is owned by the
// window's (main) thread, so the swap rides Win32 AttachThreadInput — while
// attached the two threads share one input state (including the cursor) and
// SetCursor from the watchdog takes effect even though the main thread is
// blocked; on resume the pre-stall cursor is restored, input detached, and
// take_override_note() tells the app to re-assert its cursor slot (the
// change-only slot select would otherwise never repaint after the override).
// Zero steady-state cost: stamp() is one relaxed atomic store; the thread
// sleeps 100 ms between staleness checks. User-interactive modal loops
// (window move/size, menus) hold the main thread inside one pump without
// being stalls — GetGUIThreadInfo's INMOVESIZE/INMENUMODE flags gate them
// out (no false positive while dragging the title bar).
//
// Non-Windows builds keep the detector (episode notes + log) and skip the
// cursor swap (no portable way to touch another thread's cursor).
#pragma once

#include <cstdint>

namespace goc::platform {

class StallWatchdog {
public:
    StallWatchdog() = default;
    ~StallWatchdog();

    StallWatchdog(const StallWatchdog&) = delete;
    StallWatchdog& operator=(const StallWatchdog&) = delete;

    // Register one watch frame (RGBA row-major w*h*4; hotspot in cursor px,
    // the pointed-at pixel). Call for Sprites.spr fr 25..36 in bank order,
    // from the main thread, before start().
    void add_frame(int w, int h, const std::uint8_t* rgba, int hot_x, int hot_y);

    // Arm the watchdog. Must be called from the MAIN (window-owning) thread —
    // it captures the caller's thread id as the cursor owner. No-op when no
    // frames were registered (nothing to show) or when already started.
    void start();

    // Main-loop heartbeat: one relaxed atomic store. Call once per pumped
    // frame (every interactive loop that presents frames).
    void stamp();

    // One-shot: true when the watchdog overrode the OS cursor since the last
    // call. The app answers by re-asserting its current cursor slot.
    bool take_override_note();

private:
    struct Impl;
    Impl* impl_ = nullptr;
    Impl& impl();
};

}  // namespace goc::platform
