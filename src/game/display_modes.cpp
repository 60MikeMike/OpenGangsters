// The window / display service (display_modes.h), moved verbatim out
// of app.cpp's run() (the res_* state, res_mode_label, rebuild_res_modes,
// apply_resolution, apply_window_mode, the boot restore and the manual-resize
// persistence watcher).
#include "game/display_modes.h"

#include <algorithm>
#include <cstdio>
#include <initializer_list>
#include <string>

#include "game/settings.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game {

std::string DisplayModes::window_title() { return "OpenGangsters"; }

std::string DisplayModes::label(int w, int h) const {
    std::string t = std::to_string(w) + "x" + std::to_string(h);
    if (fullscreen) return t + " (Fullscreen)";
    if (w == desktop_w && h == desktop_h) return t + " (Desktop)";
    for (const auto& m : modes)
        if (m.first == w && m.second == h) return t;
    return t + " (Custom)";
}

void DisplayModes::restore_size(const Settings& settings, bool size_from_cli,
                                int& w, int& h) {
    if (!size_from_cli) {
        const int rw = settings.get_int("DEFAULT_SCREENRES", 0);
        int rh = settings.get_int("DEFAULT_SCREENRESH", 0);
        if (rh <= 0) rh = Settings::retail_screenres_height(rw);
        if (rw >= 640 && rh >= 480) {
            w = rw;
            h = rh;
        }
    }
}

void DisplayModes::rebuild(const platform::Window& window) {
    if (window.headless()) return;
    const platform::DisplayMode desk = window.desktop_mode();
    desktop_w = desk.w;
    desktop_h = desk.h;
    const std::vector<platform::DisplayMode> dm = window.display_modes();
    if (dm.empty() && desk.w <= 0) return;   // no display info at all
    std::vector<std::pair<int, int>> out;
    for (const auto& [mw, mh] : kWhitelist) {
        bool ok = mw == desk.w && mh == desk.h;
        for (std::size_t i = 0; !ok && i < dm.size(); ++i)
            ok = dm[i].w == mw && dm[i].h == mh;
        if (ok && (desk.w <= 0 || (mw <= desk.w && mh <= desk.h)))
            out.emplace_back(mw, mh);
    }
    if (desk.w >= 640 && desk.h >= 480) {
        bool present = false;
        for (const auto& m : out)
            present = present ||
                      (m.first == desk.w && m.second == desk.h);
        if (!present) out.emplace_back(desk.w, desk.h);
    }
    std::sort(out.begin(), out.end(),
              [](const std::pair<int, int>& a,
                 const std::pair<int, int>& b) {
                  const long long aa =
                      static_cast<long long>(a.first) * a.second;
                  const long long bb =
                      static_cast<long long>(b.first) * b.second;
                  return aa != bb ? aa < bb : a.first < b.first;
              });
    if (!out.empty()) modes = std::move(out);
}

void DisplayModes::apply_resolution(platform::Window& window,
                                    Settings& settings, int rw, int rh) {
    if (window.headless()) return;
    if (fullscreen) {
        std::printf("[options] resolution %dx%d ignored (fullscreen)\n",
                    rw, rh);
        return;
    }
    rw = std::max(rw, 640);
    rh = std::max(rh, 480);
    if (desktop_w > 0) rw = std::min(rw, desktop_w);
    if (desktop_h > 0) rh = std::min(rh, desktop_h);
    window.set_window_size(rw, rh);
    const int gw = window.width() > 0 ? window.width() : rw;
    const int gh = window.height() > 0 ? window.height() : rh;
    settings.set_int("DEFAULT_SCREENRES", gw);
    settings.set_int("DEFAULT_SCREENRESH", gh);
    std::printf("[options] resolution %dx%d -> applied %dx%d\n", rw, rh,
                gw, gh);
}

void DisplayModes::apply_window_mode(platform::Window& window,
                                     Settings& settings, bool fs) {
    if (window.headless()) return;
    const platform::WindowMode want =
        fs ? platform::WindowMode::BorderlessFullscreen
           : platform::WindowMode::Windowed;
    if (window.window_mode() != want) window.set_window_mode(want);
    fullscreen = window.window_mode() ==
                 platform::WindowMode::BorderlessFullscreen;
    settings.set_int("DEFAULT_WINDOWMODE", fullscreen ? 1 : 0);
    std::printf("[options] window mode -> %s (%dx%d)\n",
                fullscreen ? "borderless fullscreen" : "windowed",
                window.width(), window.height());
}

void DisplayModes::boot(platform::Window& window, Settings& settings,
                        bool size_from_cli) {
    rebuild(window);
    if (!window.headless()) {
        std::string ml;
        for (const auto& m : modes)
            ml += (ml.empty() ? "" : " ") + std::to_string(m.first) + "x" +
                  std::to_string(m.second);
        std::printf("[options] display %dx%d, modes: %s\n", desktop_w,
                    desktop_h, ml.c_str());
        // Boot clamp: a restored size larger than the display shrinks to
        // fit (a stored 4K preference on a 1080p panel). CLI sizes are the
        // QA surface and stay untouched (window managers cope).
        if (!size_from_cli && desktop_w > 0 && desktop_h > 0 &&
            (window.width() > desktop_w ||
             window.height() > desktop_h))
            apply_resolution(window, settings, window.width(),
                             window.height());
        // Window-mode restore (after the windowed size/clamp settled, so
        // leaving fullscreen later returns to the restored size). CLI-sized
        // sessions stay windowed like they ignore the size keys — the
        // QA/scripting surface keeps deterministic client dimensions.
        if (!size_from_cli &&
            settings.get_int("DEFAULT_WINDOWMODE", 0) == 1)
            apply_window_mode(window, settings, true);
    }
}

void DisplayModes::persist_tick(const platform::Window& window,
                                Settings& settings, bool size_from_cli,
                                int vw, int vh, double dt) {
    if (!window.headless() && !size_from_cli && !fullscreen &&
        vw > 0 && vh > 0) {
        if (vw != seen_w_ || vh != seen_h_) {
            seen_w_ = vw;
            seen_h_ = vh;
            stable_t_ = 0.0;
        } else if (stable_t_ <= 1.0) {
            stable_t_ += dt;
            if (stable_t_ > 1.0 &&
                (settings.get_int("DEFAULT_SCREENRES", 0) != vw ||
                 settings.get_int("DEFAULT_SCREENRESH", 0) != vh)) {
                settings.set_int("DEFAULT_SCREENRES", vw);
                settings.set_int("DEFAULT_SCREENRESH", vh);
            }
        }
    }
}

}  // namespace goc::game
