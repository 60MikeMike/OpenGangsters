#include "platform/stall_watchdog.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace goc::platform {

namespace {

std::uint64_t now_ms() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// Retail constants (0x62EFB8): stall threshold 500 ms, watch phase 200 ms.
constexpr std::uint64_t kStallMs = 500;
constexpr std::uint64_t kPhaseMs = 200;
// Detector poll cadence. 100 ms keeps the worst-case detection latency at
// ~600 ms for a 500 ms threshold and costs one clock read per tick.
constexpr int kPollMs = 100;
// Animation cadence while overriding (phase advances at kPhaseMs).
constexpr int kAnimMs = 50;

#ifdef _WIN32
// RGBA -> HCURSOR (32bpp ARGB DIB + 1bpp mask through CreateIconIndirect;
// per-pixel alpha rides the V5 alpha mask, same look as the SDL colour
// cursors the slot API builds from the identical pixels).
HCURSOR cursor_from_rgba(int w, int h, const std::uint8_t* rgba, int hot_x,
                         int hot_y) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = w;
    bi.bV5Height = -h;   // top-down
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000u;
    bi.bV5GreenMask = 0x0000FF00u;
    bi.bV5BlueMask = 0x000000FFu;
    bi.bV5AlphaMask = 0xFF000000u;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP colour = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi),
                                      DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (colour == nullptr || bits == nullptr) {
        if (colour != nullptr) DeleteObject(colour);
        return nullptr;
    }
    auto* dst = static_cast<std::uint8_t*>(bits);
    const std::size_t n = static_cast<std::size_t>(w) * h;
    for (std::size_t i = 0; i < n; ++i) {
        dst[i * 4 + 0] = rgba[i * 4 + 2];   // B
        dst[i * 4 + 1] = rgba[i * 4 + 1];   // G
        dst[i * 4 + 2] = rgba[i * 4 + 0];   // R
        dst[i * 4 + 3] = rgba[i * 4 + 3];   // A
    }
    HBITMAP mask = CreateBitmap(w, h, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = FALSE;
    ii.xHotspot = static_cast<DWORD>(hot_x);
    ii.yHotspot = static_cast<DWORD>(hot_y);
    ii.hbmMask = mask;
    ii.hbmColor = colour;
    HCURSOR cur = reinterpret_cast<HCURSOR>(CreateIconIndirect(&ii));
    if (mask != nullptr) DeleteObject(mask);
    DeleteObject(colour);
    return cur;
}
#endif  // _WIN32

}  // namespace

struct StallWatchdog::Impl {
    std::atomic<std::uint64_t> stamp{0};
    std::atomic<bool> stop{false};
    std::atomic<bool> override_note{false};
    std::thread thread;
    bool started = false;
#ifdef _WIN32
    std::vector<HCURSOR> frames;   // fr 25..36 in bank order
    DWORD main_tid = 0;
#endif
};

StallWatchdog::Impl& StallWatchdog::impl() {
    if (impl_ == nullptr) impl_ = new Impl();
    return *impl_;
}

#ifdef _WIN32

void StallWatchdog::add_frame(int w, int h, const std::uint8_t* rgba,
                              int hot_x, int hot_y) {
    if (rgba == nullptr || w <= 0 || h <= 0) return;
    Impl& im = impl();
    if (im.started) return;   // frames are fixed once the thread runs
    HCURSOR cur = cursor_from_rgba(w, h, rgba, hot_x, hot_y);
    if (cur != nullptr) im.frames.push_back(cur);
}

void StallWatchdog::start() {
    Impl& im = impl();
    if (im.started || im.frames.empty()) return;
    im.main_tid = GetCurrentThreadId();
    im.stamp.store(now_ms(), std::memory_order_relaxed);
    im.started = true;
    im.thread = std::thread([&im]() {
        // Materialize this thread's message queue so AttachThreadInput has
        // an input state to share.
        MSG msg;
        PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kPollMs));
            if (im.stop.load(std::memory_order_acquire)) return;
            const std::uint64_t last =
                im.stamp.load(std::memory_order_relaxed);
            if (last == 0) continue;   // frame loop not running yet
            if (now_ms() - last <= kStallMs) continue;
            // User-modal loops park the main thread inside one pump without
            // being stalls: window move/size and native menus keep
            // processing input. Skip them.
            GUITHREADINFO gti{};
            gti.cbSize = sizeof(gti);
            if (GetGUIThreadInfo(im.main_tid, &gti) &&
                (gti.flags & (GUI_INMOVESIZE | GUI_INMENUMODE)))
                continue;
            // ---- stall episode ---------------------------------------------
            const std::uint64_t t0 = now_ms();
            const DWORD self = GetCurrentThreadId();
            const BOOL attached = AttachThreadInput(self, im.main_tid, TRUE);
            const HCURSOR saved = attached ? GetCursor() : nullptr;
            std::uint64_t shown = 0;
            while (!im.stop.load(std::memory_order_acquire) &&
                   im.stamp.load(std::memory_order_relaxed) == last) {
                if (attached) {
                    const std::size_t phase = static_cast<std::size_t>(
                        ((now_ms() - t0) / kPhaseMs) % im.frames.size());
                    SetCursor(im.frames[phase]);
                    ++shown;
                }
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(kAnimMs));
            }
            if (attached) {
                // Put the pre-stall cursor back before detaching; the app
                // also re-asserts its slot next frame (take_override_note).
                SetCursor(saved);
                AttachThreadInput(self, im.main_tid, FALSE);
            }
            // Note every episode (a re-assert after a non-shown episode is
            // harmless; a missed one after a shown episode is a stuck watch).
            im.override_note.store(true, std::memory_order_release);
            // Episodes are rare and load-bearing (loads/saves): always log.
            std::fprintf(
                stderr,
                "[watchdog] main-loop stall %llu ms (watch cursor %s)\n",
                static_cast<unsigned long long>(now_ms() - last),
                shown != 0 ? "shown" : "unavailable");
        }
    });
}

StallWatchdog::~StallWatchdog() {
    if (impl_ == nullptr) return;
    if (impl_->started) {
        impl_->stop.store(true, std::memory_order_release);
        impl_->thread.join();
    }
    for (HCURSOR cur : impl_->frames)
        if (cur != nullptr) DestroyCursor(cur);
    delete impl_;
}

#else  // non-Windows: detector only (no cross-thread cursor path)

void StallWatchdog::add_frame(int, int, const std::uint8_t*, int, int) {}

void StallWatchdog::start() {
    Impl& im = impl();
    if (im.started) return;
    im.stamp.store(now_ms(), std::memory_order_relaxed);
    im.started = true;
    im.thread = std::thread([&im]() {
        for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kPollMs));
            if (im.stop.load(std::memory_order_acquire)) return;
            const std::uint64_t last =
                im.stamp.load(std::memory_order_relaxed);
            if (last == 0 || now_ms() - last <= kStallMs) continue;
            while (!im.stop.load(std::memory_order_acquire) &&
                   im.stamp.load(std::memory_order_relaxed) == last)
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(kAnimMs));
            std::fprintf(stderr, "[watchdog] main-loop stall %llu ms\n",
                         static_cast<unsigned long long>(now_ms() - last));
        }
    });
}

StallWatchdog::~StallWatchdog() {
    if (impl_ == nullptr) return;
    if (impl_->started) {
        impl_->stop.store(true, std::memory_order_release);
        impl_->thread.join();
    }
    delete impl_;
}

#endif

void StallWatchdog::stamp() {
    if (impl_ != nullptr)
        impl_->stamp.store(now_ms(), std::memory_order_relaxed);
}

bool StallWatchdog::take_override_note() {
    return impl_ != nullptr &&
           impl_->override_note.exchange(false, std::memory_order_acq_rel);
}

}  // namespace goc::platform
