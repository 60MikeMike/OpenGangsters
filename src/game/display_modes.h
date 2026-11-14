// The window / display service — the options-page Screen
// Resolution cycler's mode list (the retail F7 row, re-armed), the live
// size and window-mode applies, the boot restore and the manual-resize
// persistence, moved verbatim out of app.cpp's run().
//
// Retail offered 640/800/1024 radios filtered by EnumDisplayModes and wrote
// DEFAULT_SCREENRES; the recode window is free-size, so the
// row becomes a cycler over the REAL display's mode list. The whitelist
// keeps the choices sane (the classic tiers + common modern sizes); rebuild()
// filters it to modes the display actually reports and appends the desktop
// size. Headless (menu dumps) keeps the whole whitelist so page dumps stay
// deterministic.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace goc::platform {
class Window;
}

namespace goc::game {

class Settings;

class DisplayModes {
public:
    static constexpr std::pair<int, int> kWhitelist[] = {
        {640, 480},   {800, 600},   {1024, 768},  {1280, 720},
        {1366, 768},  {1600, 900},  {1920, 1080}, {2560, 1440},
        {3440, 1440}, {3840, 2160}};

    DisplayModes() : modes(std::begin(kWhitelist), std::end(kWhitelist)) {}

    // The selectable sizes, ascending by area (the whitelist until the first
    // rebuild on a real display).
    std::vector<std::pair<int, int>> modes;
    int desktop_w = 0, desktop_h = 0;
    // Window mode (the fullscreen system, filed v0.13.72): UI-side mirror of
    // platform::Window::window_mode(), kept in sync by apply_window_mode —
    // the menu layout/render code runs before the window exists, so it reads
    // this instead. false in headless dumps (deterministic pages).
    bool fullscreen = false;

    // The window title (user decision 2026-11-06): the product name alone, for every
    // session. It never names the scene, a save or a generated city.
    static std::string window_title();

    // A client size as the options plaque presents it: list modes plain,
    // the display's native size tagged, anything else (a dragged window)
    // kept and tagged rather than snapped away. Borderless fullscreen tags
    // its (desktop-sized) client explicitly — the row's cycler is greyed
    // there and the plaque says WHY the size reads as it does.
    std::string label(int w, int h) const;

    // The persisted window size for the boot WindowConfig: DEFAULT_SCREENRES
    // is the retail key (width tiers 640/800/1024) so an imported registry
    // preference maps to its retail pair via the height fallback; the
    // recode-new DEFAULT_SCREENRESH completes modern sizes. Explicit
    // --width/--height wins (the QA/scripting surface stays deterministic);
    // the 640x480 floor matches the window's minimum size.
    static void restore_size(const Settings& settings, bool size_from_cli,
                             int& w, int& h);

    // Rebuild the selectable list from the window's CURRENT display: the
    // whitelist filtered to modes the display reports (the desktop size is
    // always windowable), plus the desktop size itself, ascending by area.
    // Re-run on options-page entry/cycle so dragging the window to another
    // monitor refreshes the list. Headless keeps the whitelist seed.
    void rebuild(const platform::Window& window);
    // Apply a size LIVE: clamp to the 640x480 floor and the current display,
    // resize re-centred, persist what the window system actually granted
    // (retail wrote DEFAULT_SCREENRES on the radio click).
    // WINDOWED-mode only: while borderless fullscreen the client is the
    // desktop, a resize would only touch the hidden windowed geometry, and
    // the granted-size readback would persist the DESKTOP size over the
    // saved windowed preference — the cycler is greyed there; this guard is
    // the belt-and-braces for every other caller.
    void apply_resolution(platform::Window& window, Settings& settings,
                          int rw, int rh);
    // Apply a window mode LIVE (options toggle / Alt+Enter / boot restore):
    // platform switch, mirror re-read from the window (a denied request
    // stays truthful), persist. DEFAULT_WINDOWMODE is recode-new (retail had
    // no such choice — exclusive 640x480 was the only mode); 1 = borderless
    // fullscreen. The saved windowed size (DEFAULT_SCREENRES/H) is NOT
    // touched here — entering fullscreen must not clobber it, and restoring
    // returns to the SDL-kept pre-fullscreen geometry (640x480 floor
    // included via set_minimum_size, which fullscreen legitimately ignores).
    void apply_window_mode(platform::Window& window, Settings& settings,
                           bool fs);
    // The post-window boot pass: rebuild + log the mode list, clamp a
    // restored size larger than the display, restore the window mode.
    void boot(platform::Window& window, Settings& settings,
              bool size_from_cli);
    // Manual window resizes persist like a cycler apply — the free-drag is
    // a first-class "custom" resolution that restores at next boot. One ini
    // write once the size holds ~1 s (not per resize event); CLI-sized
    // sessions never auto-persist (QA determinism). GATED while borderless
    // fullscreen: the client reads desktop-sized there and must never
    // clobber the saved WINDOWED size (the v0.13.72 restore contract —
    // leaving fullscreen honors the stored size). Once per frame with the
    // frame's client size and dt.
    void persist_tick(const platform::Window& window, Settings& settings,
                      bool size_from_cli, int vw, int vh, double dt);

private:
    // Manual-resize persistence watcher: last seen client size + how long
    // it has held steady.
    int seen_w_ = 0, seen_h_ = 0;
    double stable_t_ = 0.0;
};

}  // namespace goc::game
