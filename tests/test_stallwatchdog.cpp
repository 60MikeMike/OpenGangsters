// Busy-watch watchdog pins for the platform
// StallWatchdog: the 500 ms staleness detector fires an override episode and
// notes it for the app's cursor re-assert exactly once per stall; a healthy
// stamp cadence never trips it. The cursor swap itself is OS-visual (QA
// captures); these tests pin the
// detector's timing contract, which is what the app logic keys off.
#include <chrono>
#include <thread>

#include "platform/stall_watchdog.h"
#include "test_framework.h"

namespace {

using goc::platform::StallWatchdog;

void sleep_ms(int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// One opaque 8x8 test frame (the watchdog no-ops without frames on Windows;
// the art content is irrelevant to the detector).
void add_test_frame(StallWatchdog& wd) {
    std::uint8_t px[8 * 8 * 4];
    for (std::size_t i = 0; i < sizeof(px); ++i) px[i] = 0xFF;
    wd.add_frame(8, 8, px, 0, 0);
}

}  // namespace

GOC_TEST(stallwatchdog_detects_stall_and_notes_once) {
    StallWatchdog wd;
    add_test_frame(wd);
    wd.start();
    // Healthy cadence first (well under the 500 ms threshold).
    for (int i = 0; i < 5; ++i) {
        wd.stamp();
        sleep_ms(50);
    }
    EXPECT(!wd.take_override_note());
    // Stall: no stamps for ~1.1 s (> 500 ms threshold + poll latency).
    sleep_ms(1100);
    // Resume: the episode ends on the next stamp; the note appears shortly
    // after (the thread polls at 50 ms inside an episode).
    wd.stamp();
    bool noted = false;
    for (int i = 0; i < 40 && !noted; ++i) {
        sleep_ms(50);
        noted = wd.take_override_note();
        wd.stamp();   // keep the loop healthy while polling
    }
    EXPECT(noted);
    // One note per episode: the flag is one-shot.
    EXPECT(!wd.take_override_note());
}

GOC_TEST(stallwatchdog_quiet_on_healthy_cadence) {
    StallWatchdog wd;
    add_test_frame(wd);
    wd.start();
    // 1.5 s of normal frames at ~20 fps: never stale, never an episode.
    for (int i = 0; i < 30; ++i) {
        wd.stamp();
        sleep_ms(50);
    }
    EXPECT(!wd.take_override_note());
}

GOC_TEST(stallwatchdog_unstarted_is_inert) {
    // No frames registered -> start() refuses (nothing to show); stamp and
    // note stay safe no-ops. (The app runs this path when Sprites.spr is
    // missing and the cursor bank never loads.)
    StallWatchdog wd;
    wd.start();
    wd.stamp();
    EXPECT(!wd.take_override_note());
}
