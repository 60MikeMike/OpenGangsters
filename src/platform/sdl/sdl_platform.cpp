#include "platform/sdl/sdl_platform.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "platform/audio/audio.h"
#include "platform/stall_watchdog.h"

#if GOC_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace goc::platform {

namespace {
// UX8-02 present-path profiler ([pprof]; header note at the declarations).
// Same env gate + ~5 s print cadence as iso_view's [rprof] so one switch
// arms the whole draw-to-flip attribution chain. Terms:
//   ui      - app HUD/panel/book CPU compose after the world render
//   pack    - app fb px -> RGBA byte pack + the fade transfer
//   upload  - SDL_UpdateTexture (CPU -> GPU streaming-texture copy)
//   blit    - render clear + the GPU-scaled texture draw command
//   present - SDL_RenderPresent (queue flush + vsync wait)
// Volumes: streamed MB/f (texture bytes uploaded), tex/out sizes. The
// profiler only reads clocks — pixels are byte-identical either way.
struct PresentProf {
    bool enabled = false;
    double ui = 0.0, pack = 0.0, upload = 0.0, blit = 0.0, present = 0.0;
    long long bytes = 0;
    int frames = 0;
    int tex_w = 0, tex_h = 0, out_w = 0, out_h = 0;
    std::chrono::steady_clock::time_point window_start{};
    bool started = false;

    PresentProf() {
        // getenv_s avoids MSVC's C4996 on getenv (the RA3-01 pattern);
        // only presence matters — GOC_RENDER_PROF=<anything> enables.
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_RENDER_PROF");
        enabled = len != 0;
#else
        enabled = std::getenv("GOC_RENDER_PROF") != nullptr;
#endif
    }
    static PresentProf& inst() {
        static PresentProf p;
        return p;
    }
    void frame_done() {
        const auto now = std::chrono::steady_clock::now();
        if (!started) {
            started = true;
            window_start = now;
        }
        ++frames;
        const double win =
            std::chrono::duration<double>(now - window_start).count();
        if (win < 5.0 || frames <= 0) return;
        const double f = static_cast<double>(frames);
        std::printf(
            "[pprof] %d f | ui %.2f ms | pack %.2f | upload %.2f | "
            "blit %.2f | present %.2f | tail %.2f ms/f | tex %dx%d "
            "(%.1f MB/f) out %dx%d\n",
            frames, ui * 1000.0 / f, pack * 1000.0 / f, upload * 1000.0 / f,
            blit * 1000.0 / f, present * 1000.0 / f,
            (ui + pack + upload + blit + present) * 1000.0 / f, tex_w, tex_h,
            static_cast<double>(bytes) / f / (1024.0 * 1024.0), out_w, out_h);
        ui = pack = upload = blit = present = 0.0;
        bytes = 0;
        frames = 0;
        window_start = now;
    }
};
}  // namespace

bool present_prof_enabled() { return PresentProf::inst().enabled; }
void present_prof_add_ui(double seconds) { PresentProf::inst().ui += seconds; }
void present_prof_add_compose(double seconds) {
    PresentProf::inst().pack += seconds;
}

void show_fatal_error(const std::string& title, const std::string& message) {
#if GOC_HAVE_SDL3
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(),
                             message.c_str(), nullptr);
#else
    (void)title;
    (void)message;
#endif
}

#if GOC_HAVE_SDL3

struct Texture {
    SDL_Texture* tex = nullptr;
    int w = 0;
    int h = 0;
};

Window::Window(const WindowConfig& cfg) {
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return;
    }
    SDL_Window* win = nullptr;
    SDL_Renderer* ren = nullptr;
    const SDL_WindowFlags flags = cfg.resizable ? SDL_WINDOW_RESIZABLE : 0;
    if (!SDL_CreateWindowAndRenderer(cfg.title.c_str(), cfg.width, cfg.height, flags, &win, &ren)) {
        std::fprintf(stderr, "SDL_CreateWindowAndRenderer failed: %s\n", SDL_GetError());
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
        return;
    }
    window_ = win;
    renderer_ = ren;
    valid_ = true;
    headless_ = false;
    // VSync: paces the free-running loop to the display and keeps present
    // latency flat (unpaced SDL_RenderPresent lets the driver queue frames,
    // which reads as input lag).
    SDL_SetRenderVSync(ren, 1);
    SDL_StartTextInput(win);   // menu edit fields (name entry)
    // The gamepad backend. A failed init leaves the pad paths off.
    pad_subsystem_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
}

Window::~Window() {
    for (auto& [id, pad] : pads_)
        if (pad) SDL_CloseGamepad(static_cast<SDL_Gamepad*>(pad));
    if (pad_subsystem_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    for (auto& [id, cur] : cursor_slots_)
        if (cur) SDL_DestroyCursor(static_cast<SDL_Cursor*>(cur));
    if (cursor_) SDL_DestroyCursor(static_cast<SDL_Cursor*>(cursor_));
    if (frame_tex_) SDL_DestroyTexture(static_cast<SDL_Texture*>(frame_tex_));
    if (sharp_tex_) SDL_DestroyTexture(static_cast<SDL_Texture*>(sharp_tex_));
    if (renderer_) SDL_DestroyRenderer(static_cast<SDL_Renderer*>(renderer_));
    if (window_) SDL_DestroyWindow(static_cast<SDL_Window*>(window_));
    // Quit only the video subsystem. SDL_Quit() here tore down AUDIO too:
    // AudioSystem (declared before the Window in run(), so destroyed AFTER it)
    // then called SDL_DestroyAudioStream on freed device state -> the 0xC0000005
    // in SDL_UnbindAudioStreams on every exit path (crash_session4_quit.dmp).
    if (valid_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

int Window::width() const {
    int w = 0, h = 0;
    if (renderer_) SDL_GetCurrentRenderOutputSize(static_cast<SDL_Renderer*>(renderer_), &w, &h);
    return w;
}
int Window::height() const {
    int w = 0, h = 0;
    if (renderer_) SDL_GetCurrentRenderOutputSize(static_cast<SDL_Renderer*>(renderer_), &w, &h);
    return h;
}

bool Window::pump(InputFrame& in) {
    // Heartbeat first: every interactive loop pumps once per presented frame,
    // so the stall watchdog's stamp goes stale exactly when the main thread
    // is wedged in a load/save between pumps.
    if (heartbeat_ != nullptr) heartbeat_->stamp();
    in = InputFrame{};
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT) { in.quit = true; return false; }
        // Focus loss silences the game like retail's DirectSound did
        // (WM_ACTIVATE -> SoundStage suspend/resume).
        if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) notify_window_focus(false);
        if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) notify_window_focus(true);
        if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) in.escape = true;
        if (e.type == SDL_EVENT_MOUSE_WHEEL) {
            // RA3-03: scale by the (possibly coalesced, possibly
            // fractional) wheel delta — a fixed 1.1x per EVENT undershot
            // fast multi-detent spins.
            if (e.wheel.y != 0.0f) in.zoom_mul *= std::pow(1.1f, e.wheel.y);
        }
        if (e.type == SDL_EVENT_MOUSE_MOTION) {
            if (e.motion.state & SDL_BUTTON_RMASK) {  // right-drag pans (left = click/select)
                in.pan_x -= e.motion.xrel;
                in.pan_y -= e.motion.yrel;
            }
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_LEFT) {
            in.clicked = true;
            in.click_x = e.button.x;
            in.click_y = e.button.y;
        }
        if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && e.button.button == SDL_BUTTON_RIGHT) {
            in.right_clicked = true;   // armed-mode disarm
            // The book's MEN spinner decrements on right-click
            // Right clicks carry their coords like left ones.
            in.click_x = e.button.x;
            in.click_y = e.button.y;
        }
        if (e.type == SDL_EVENT_KEY_DOWN) {
            if (e.key.key == SDLK_SPACE) in.space = true;
            // The retail Organizer Ctrl+S / Ctrl+L chords (0x593080
            // -> 419 / 418, the save & load spread); Ctrl+Q = the retail
            // quit chord -> the ESC overlay. No F5/F9 quick slot (retail
            // F5-F8 are the reader/section keys below).
            if (e.key.mod & SDL_KMOD_CTRL) {
                if (e.key.key == SDLK_S) in.keys.push_back(Key::CtrlS);
                if (e.key.key == SDLK_L) in.keys.push_back(Key::CtrlL);
                if (e.key.key == SDLK_Q) {
                    in.keys.push_back(Key::CtrlQ);
                    in.escape = true;
                }
            }
            if (e.key.key == SDLK_F12) in.screenshot = true;
            if (e.key.key == SDLK_BACKSPACE) in.backspace = true;
            // Alt+Enter = the window-mode toggle, routed EXCLUSIVELY (never
            // also `enter` — edit-field confirm / reel skip stay separate);
            // repeats dropped so a held chord can't strobe the mode.
            if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
                if (e.key.mod & SDL_KMOD_ALT) {
                    if (!e.key.repeat) in.fullscreen_toggle = true;
                } else {
                    in.enter = true;
                }
            }
            // Named key events (repeats included - a held arrow walks the
            // caret like a Win32 EDIT control).
            if (e.key.key == SDLK_LEFT)  in.keys.push_back(Key::Left);
            if (e.key.key == SDLK_RIGHT) in.keys.push_back(Key::Right);
            if (e.key.key == SDLK_HOME)  in.keys.push_back(Key::Home);
            if (e.key.key == SDLK_END)   in.keys.push_back(Key::End);
            if (e.key.key == SDLK_INSERT) in.keys.push_back(Key::Insert);
            if (e.key.key == SDLK_PAGEUP) in.keys.push_back(Key::PageUp);
            if (e.key.key == SDLK_PAGEDOWN) in.keys.push_back(Key::PageDown);
            if (e.key.key == SDLK_UP)   in.keys.push_back(Key::Up);
            if (e.key.key == SDLK_DOWN) in.keys.push_back(Key::Down);
            if (e.key.key == SDLK_DELETE) in.keys.push_back(Key::Delete);
            // Armed-order arm keys + the glide abort.
            if (e.key.key == SDLK_F1)   in.keys.push_back(Key::F1);
            if (e.key.key == SDLK_F2)   in.keys.push_back(Key::F2);
            if (e.key.key == SDLK_F3)   in.keys.push_back(Key::F3);
            if (e.key.key == SDLK_F4)   in.keys.push_back(Key::F4);
            if (e.key.key == SDLK_KP_5) in.keys.push_back(Key::NumPad5);
            // The Organizer section keys' upper row (D12).
            if (e.key.key == SDLK_F5)   in.keys.push_back(Key::F5);
            if (e.key.key == SDLK_F6)   in.keys.push_back(Key::F6);
            if (e.key.key == SDLK_F7)   in.keys.push_back(Key::F7);
            if (e.key.key == SDLK_F8)   in.keys.push_back(Key::F8);
        }
        if (e.type == SDL_EVENT_TEXT_INPUT && e.text.text) in.text += e.text.text;
        // Pad hot-plug + button presses.
        if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
            if (SDL_Gamepad* gp = SDL_OpenGamepad(e.gdevice.which))
                pads_.emplace_back(e.gdevice.which, gp);
        }
        if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
            for (auto it = pads_.begin(); it != pads_.end(); ++it)
                if (it->first == e.gdevice.which) {
                    SDL_CloseGamepad(static_cast<SDL_Gamepad*>(it->second));
                    pads_.erase(it);
                    break;
                }
            if (pads_.empty()) pad_south_held_ = false;
        }
        if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
            e.type == SDL_EVENT_GAMEPAD_BUTTON_UP) {
            const bool down = e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
            PadButton b{};
            bool known = true;
            switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_SOUTH: b = PadButton::South; break;
                case SDL_GAMEPAD_BUTTON_EAST: b = PadButton::East; break;
                case SDL_GAMEPAD_BUTTON_WEST: b = PadButton::West; break;
                case SDL_GAMEPAD_BUTTON_NORTH: b = PadButton::North; break;
                case SDL_GAMEPAD_BUTTON_BACK: b = PadButton::Back; break;
                case SDL_GAMEPAD_BUTTON_START: b = PadButton::Start; break;
                case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: b = PadButton::LeftShoulder; break;
                case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: b = PadButton::RightShoulder; break;
                case SDL_GAMEPAD_BUTTON_DPAD_UP: b = PadButton::DpadUp; break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: b = PadButton::DpadDown; break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: b = PadButton::DpadLeft; break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: b = PadButton::DpadRight; break;
                case SDL_GAMEPAD_BUTTON_LEFT_STICK: b = PadButton::LeftStick; break;
                case SDL_GAMEPAD_BUTTON_RIGHT_STICK: b = PadButton::RightStick; break;
                default: known = false; break;
            }
            if (known && down) in.pad.push_back(b);
            if (known && b == PadButton::South) pad_south_held_ = down;
        }
    }
    // Arrow-key panning (held).
    const bool* ks = SDL_GetKeyboardState(nullptr);
    const float step = 24.0f;
    if (ks[SDL_SCANCODE_LEFT])  in.pan_x -= step;
    if (ks[SDL_SCANCODE_RIGHT]) in.pan_x += step;
    if (ks[SDL_SCANCODE_UP])    in.pan_y -= step;
    if (ks[SDL_SCANCODE_DOWN])  in.pan_y += step;
    const SDL_MouseButtonFlags mb = SDL_GetMouseState(&in.mouse_x, &in.mouse_y);
    in.lmb_down = (mb & SDL_BUTTON_LMASK) != 0;
    in.ctrl = (SDL_GetModState() & SDL_KMOD_CTRL) != 0;
    in.rmb_down = (mb & SDL_BUTTON_RMASK) != 0;
    // The virtual cursor + pad camera (first open pad only; no pad
    // = nothing below runs, the frame is exactly the keyboard/mouse one).
    if (!pads_.empty()) {
        auto* gp = static_cast<SDL_Gamepad*>(pads_.front().second);
        const auto axis = [&](SDL_GamepadAxis a) {
            const float v = static_cast<float>(SDL_GetGamepadAxis(gp, a)) / 32767.0f;
            constexpr float kDead = 0.2f;   // stick rest noise
            return (v > -kDead && v < kDead) ? 0.0f : v;
        };
        const float lx = axis(SDL_GAMEPAD_AXIS_LEFTX), ly = axis(SDL_GAMEPAD_AXIS_LEFTY);
        if (lx != 0.0f || ly != 0.0f) {
            constexpr float kCursorSpeed = 14.0f;   // px per frame at full tilt
            const float vw = static_cast<float>(width()), vh = static_cast<float>(height());
            in.mouse_x = std::clamp(in.mouse_x + lx * kCursorSpeed, 0.0f, vw - 1.0f);
            in.mouse_y = std::clamp(in.mouse_y + ly * kCursorSpeed, 0.0f, vh - 1.0f);
            SDL_WarpMouseInWindow(static_cast<SDL_Window*>(window_), in.mouse_x, in.mouse_y);
        }
        in.pan_x += axis(SDL_GAMEPAD_AXIS_RIGHTX) * step;
        in.pan_y += axis(SDL_GAMEPAD_AXIS_RIGHTY) * step;
        // The d-pad's HELD state (the app pans the street with it; its
        // presses drive the focus ring over the menu / book widget lists).
        in.pad_dpad_x = (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) ? 1 : 0) -
                        (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_LEFT) ? 1 : 0);
        in.pad_dpad_y = (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_DOWN) ? 1 : 0) -
                        (SDL_GetGamepadButton(gp, SDL_GAMEPAD_BUTTON_DPAD_UP) ? 1 : 0);
        const float zin = axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        const float zout = axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        if (zin > 0.0f) in.zoom_mul *= 1.0f + 0.03f * zin;
        if (zout > 0.0f) in.zoom_mul /= 1.0f + 0.03f * zout;
        for (PadButton b : in.pad) {
            if (b == PadButton::South) {   // left click at the cursor
                in.clicked = true;
                in.click_x = in.mouse_x;
                in.click_y = in.mouse_y;
            }
            if (b == PadButton::West) {    // right click at the cursor
                in.right_clicked = true;
                in.click_x = in.mouse_x;
                in.click_y = in.mouse_y;
            }
        }
        if (pad_south_held_) in.lmb_down = true;
    }
    float fs = 1.0f, fx = 0.0f, fy = 0.0f;
    if (logical_fit(fs, fx, fy)) {
        in.mouse_x = (in.mouse_x - fx) / fs;
        in.mouse_y = (in.mouse_y - fy) / fs;
        in.click_x = (in.click_x - fx) / fs;
        in.click_y = (in.click_y - fy) / fs;
        in.pan_x /= fs;
        in.pan_y /= fs;
    }
    return true;
}

bool Window::logical_fit(float& scale, float& dx, float& dy) const {
    if (logical_w_ <= 0 || logical_h_ <= 0) return false;
    const int ww = width(), wh = height();
    if (ww <= 0 || wh <= 0 || (ww == logical_w_ && wh == logical_h_))
        return false;
    const float sx = static_cast<float>(ww) / static_cast<float>(logical_w_);
    const float sy = static_cast<float>(wh) / static_cast<float>(logical_h_);
    scale = sx < sy ? sx : sy;
    dx = (static_cast<float>(ww) - static_cast<float>(logical_w_) * scale) * 0.5f;
    dy = (static_cast<float>(wh) - static_cast<float>(logical_h_) * scale) * 0.5f;
    return true;
}

void Window::warp_cursor(float x, float y) {
    float fs = 1.0f, fx = 0.0f, fy = 0.0f;
    if (logical_fit(fs, fx, fy)) {
        x = x * fs + fx;
        y = y * fs + fy;
    }
    SDL_WarpMouseInWindow(static_cast<SDL_Window*>(window_), x, y);
}

Texture* Window::upload_rgba(int w, int h, const std::uint8_t* rgba) {
    auto* ren = static_cast<SDL_Renderer*>(renderer_);
    SDL_Texture* tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
                                         SDL_TEXTUREACCESS_STATIC, w, h);
    if (!tex) { std::fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError()); return nullptr; }
    SDL_UpdateTexture(tex, nullptr, rgba, w * 4);
    SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    auto* t = new Texture{tex, w, h};
    return t;
}

void Window::destroy(Texture* t) {
    if (t) { if (t->tex) SDL_DestroyTexture(t->tex); delete t; }
}

void Window::present_city(Texture* t, float fx, float fy, float zoom,
                          std::uint8_t br, std::uint8_t bg, std::uint8_t bb) {
    auto* ren = static_cast<SDL_Renderer*>(renderer_);
    SDL_SetRenderDrawColor(ren, br, bg, bb, 255);
    SDL_RenderClear(ren);
    if (t && t->tex) {
        const float vw = static_cast<float>(width());
        const float vh = static_cast<float>(height());
        // Show a vw/zoom x vh/zoom window of the texture centred on (fx,fy).
        SDL_FRect src{fx - vw / (2 * zoom), fy - vh / (2 * zoom), vw / zoom, vh / zoom};
        SDL_FRect dst{0, 0, vw, vh};
        SDL_RenderTexture(ren, t->tex, &src, &dst);
    }
    SDL_RenderPresent(ren);
}

void Window::present_frame(int w, int h, const std::uint8_t* rgba) {
    auto* ren = static_cast<SDL_Renderer*>(renderer_);
    auto* tex = static_cast<SDL_Texture*>(frame_tex_);
    PresentProf& prof = PresentProf::inst();
    if (tex == nullptr || frame_w_ != w || frame_h_ != h) {
        if (tex) SDL_DestroyTexture(tex);
        // Forget the destroyed texture before the create can
        // fail. The early return below used to leave it stored, so the next
        // frame of the old size drew through it and ~Window destroyed it
        // a second time (sharp_tex_ below already stores its null).
        frame_tex_ = nullptr;
        frame_w_ = 0;
        frame_h_ = 0;
        tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
                                SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!tex) { std::fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError()); return; }
        SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
        frame_tex_ = tex;
        frame_w_ = w;
        frame_h_ = h;
        if (prof.enabled)
            std::printf("[pprof] streaming texture %dx%d (%s)\n", w, h,
                        SDL_GetRendererName(ren));
    }
    const auto t0 = prof.enabled ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point{};
    SDL_UpdateTexture(tex, nullptr, rgba, w * 4);
    const auto t1 = prof.enabled ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point{};
    // Black clear + aspect-preserving fit: a frame the size of the window is an
    // exact fill. A 4:3 logical page or video reel letterboxes or
    // pillarboxes at the desktop aspect, as on retail's 4:3 mode.
    int ow = 0, oh = 0;
    SDL_GetCurrentRenderOutputSize(ren, &ow, &oh);
    SDL_FRect dst{0.0f, 0.0f, static_cast<float>(ow), static_cast<float>(oh)};
    float fit = 1.0f;
    if (ow > 0 && oh > 0 && (w != ow || h != oh)) {
        const float sx = static_cast<float>(ow) / static_cast<float>(w);
        const float sy = static_cast<float>(oh) / static_cast<float>(h);
        fit = sx < sy ? sx : sy;
        const float dw = static_cast<float>(w) * fit;
        const float dh = static_cast<float>(h) * fit;
        dst = SDL_FRect{(static_cast<float>(ow) - dw) * 0.5f,
                        (static_cast<float>(oh) - dh) * 0.5f, dw, dh};
    }
    // Non-integer nearest scaling doubles some art pixels and not others,
    // the "grainy" look. Only a frame that is actually scaled is filtered.
    SDL_Texture* src = tex;
    const bool scaled = fit != 1.0f;
    const bool integral = fit == static_cast<float>(static_cast<int>(fit));
    if (scaled && !integral && present_filter_ == PresentFilter::Sharp && fit > 1.0f) {
        const int k = static_cast<int>(fit) + 1;
        auto* st = static_cast<SDL_Texture*>(sharp_tex_);
        if (st == nullptr || sharp_w_ != w * k || sharp_h_ != h * k) {
            if (st) SDL_DestroyTexture(st);
            st = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888,
                                   SDL_TEXTUREACCESS_TARGET, w * k, h * k);
            if (st) SDL_SetTextureScaleMode(st, SDL_SCALEMODE_LINEAR);
            sharp_tex_ = st;
            sharp_w_ = w * k;
            sharp_h_ = h * k;
        }
        if (st && SDL_SetRenderTarget(ren, st)) {
            SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
            SDL_RenderTexture(ren, tex, nullptr, nullptr);
            SDL_SetRenderTarget(ren, nullptr);
            src = st;
        }
    } else {
        SDL_SetTextureScaleMode(tex, scaled && !integral &&
                                             present_filter_ == PresentFilter::Linear
                                         ? SDL_SCALEMODE_LINEAR
                                         : SDL_SCALEMODE_NEAREST);
    }
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    SDL_RenderTexture(ren, src, nullptr, &dst);
    const auto t2 = prof.enabled ? std::chrono::steady_clock::now()
                                 : std::chrono::steady_clock::time_point{};
    SDL_RenderPresent(ren);
    if (prof.enabled) {
        const auto t3 = std::chrono::steady_clock::now();
        prof.upload += std::chrono::duration<double>(t1 - t0).count();
        prof.blit += std::chrono::duration<double>(t2 - t1).count();
        prof.present += std::chrono::duration<double>(t3 - t2).count();
        prof.bytes += static_cast<long long>(w) * h * 4;
        prof.tex_w = w;
        prof.tex_h = h;
        prof.out_w = ow;
        prof.out_h = oh;
        prof.frame_done();
    }
}

void Window::set_minimum_size(int w, int h) {
    if (window_ && w > 0 && h > 0)
        SDL_SetWindowMinimumSize(static_cast<SDL_Window*>(window_), w, h);
}

void Window::set_vsync(bool on) {
    if (renderer_)
        SDL_SetRenderVSync(static_cast<SDL_Renderer*>(renderer_), on ? 1 : 0);
}

namespace {
// The window's display, falling back to the primary (SDL returns 0 for a
// window mid-drag between displays).
SDL_DisplayID display_for(void* window) {
    SDL_DisplayID d = 0;
    if (window) d = SDL_GetDisplayForWindow(static_cast<SDL_Window*>(window));
    if (d == 0) d = SDL_GetPrimaryDisplay();
    return d;
}
}  // namespace

std::vector<DisplayMode> Window::display_modes() const {
    std::vector<DisplayMode> out;
    if (!window_) return out;
    const SDL_DisplayID d = display_for(window_);
    if (d == 0) return out;
    int n = 0;
    SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(d, &n);
    if (modes) {
        for (int i = 0; i < n; ++i) {
            if (!modes[i] || modes[i]->w <= 0 || modes[i]->h <= 0) continue;
            bool seen = false;
            for (const DisplayMode& m : out)
                if (m.w == modes[i]->w && m.h == modes[i]->h) {
                    seen = true;
                    break;
                }
            if (!seen) out.push_back(DisplayMode{modes[i]->w, modes[i]->h});
        }
        SDL_free(modes);
    }
    std::sort(out.begin(), out.end(),
              [](const DisplayMode& a, const DisplayMode& b) {
                  const long long aa = static_cast<long long>(a.w) * a.h;
                  const long long bb = static_cast<long long>(b.w) * b.h;
                  return aa != bb ? aa < bb : a.w < b.w;
              });
    return out;
}

DisplayMode Window::desktop_mode() const {
    if (!window_) return DisplayMode{};
    const SDL_DisplayID d = display_for(window_);
    if (d == 0) return DisplayMode{};
    const SDL_DisplayMode* dm = SDL_GetDesktopDisplayMode(d);
    return dm ? DisplayMode{dm->w, dm->h} : DisplayMode{};
}

void Window::set_window_size(int w, int h) {
    if (!window_ || w <= 0 || h <= 0) return;
    auto* win = static_cast<SDL_Window*>(window_);
    const SDL_DisplayID d = display_for(window_);
    SDL_SetWindowSize(win, w, h);
    // Re-centre on the display so a grown window doesn't hang off-screen
    // (the retail mode switch re-created the fullscreen surface; windowed,
    // centring is the equivalent "the whole client stays visible" move).
    if (d != 0)
        SDL_SetWindowPosition(win, SDL_WINDOWPOS_CENTERED_DISPLAY(d),
                              SDL_WINDOWPOS_CENTERED_DISPLAY(d));
    // Some window managers apply resizes asynchronously; settle so the
    // caller's next width()/height() read the granted size.
    SDL_SyncWindow(win);
}

WindowMode Window::window_mode() const {
    if (!window_) return WindowMode::Windowed;
    const SDL_WindowFlags f =
        SDL_GetWindowFlags(static_cast<SDL_Window*>(window_));
    return (f & SDL_WINDOW_FULLSCREEN) != 0 ? WindowMode::BorderlessFullscreen
                                            : WindowMode::Windowed;
}

bool Window::set_window_mode(WindowMode m) {
    if (!window_) return false;
    auto* win = static_cast<SDL_Window*>(window_);
    bool ok;
    if (m == WindowMode::BorderlessFullscreen) {
        // NULL fullscreen mode = borderless fullscreen desktop (no display
        // mode switch — see the WindowMode note in the header for why
        // exclusive fullscreen is deliberately not offered).
        ok = SDL_SetWindowFullscreenMode(win, nullptr) &&
             SDL_SetWindowFullscreen(win, true);
    } else {
        // Leaving fullscreen restores the pre-fullscreen windowed geometry
        // (SDL keeps it), which already honored the 640x480 minimum.
        ok = SDL_SetWindowFullscreen(win, false);
    }
    // Settle so the caller's next width()/height() read the new client size
    // (the app resizes its framebuffer off those the very next frame).
    SDL_SyncWindow(win);
    // The transition can hold the main thread past the 500 ms stall
    // threshold on a slow window manager; a mode switch is not a stall —
    // re-stamp so the StallWatchdog never false-positives off it.
    if (heartbeat_ != nullptr) heartbeat_->stamp();
    if (!ok)
        std::fprintf(stderr, "SDL_SetWindowFullscreen: %s\n", SDL_GetError());
    return ok;
}

void Window::set_cursor(int w, int h, const std::uint8_t* rgba, int hot_x, int hot_y) {
    if (!rgba) {
        SDL_SetCursor(SDL_GetDefaultCursor());
        if (cursor_) { SDL_DestroyCursor(static_cast<SDL_Cursor*>(cursor_)); cursor_ = nullptr; }
        return;
    }
    SDL_Surface* surf = SDL_CreateSurfaceFrom(
        w, h, SDL_PIXELFORMAT_ABGR8888,
        const_cast<std::uint8_t*>(rgba), w * 4);
    if (!surf) { std::fprintf(stderr, "SDL_CreateSurfaceFrom: %s\n", SDL_GetError()); return; }
    SDL_Cursor* cur = SDL_CreateColorCursor(surf, hot_x, hot_y);
    SDL_DestroySurface(surf);
    if (!cur) { std::fprintf(stderr, "SDL_CreateColorCursor: %s\n", SDL_GetError()); return; }
    SDL_SetCursor(cur);
    if (cursor_) SDL_DestroyCursor(static_cast<SDL_Cursor*>(cursor_));
    cursor_ = cur;
}

void Window::register_cursor(int id, int w, int h, const std::uint8_t* rgba,
                             int hot_x, int hot_y) {
    if (!rgba || w <= 0 || h <= 0) return;
    SDL_Surface* surf = SDL_CreateSurfaceFrom(
        w, h, SDL_PIXELFORMAT_ABGR8888,
        const_cast<std::uint8_t*>(rgba), w * 4);
    if (!surf) { std::fprintf(stderr, "SDL_CreateSurfaceFrom: %s\n", SDL_GetError()); return; }
    SDL_Cursor* cur = SDL_CreateColorCursor(surf, hot_x, hot_y);
    SDL_DestroySurface(surf);
    if (!cur) { std::fprintf(stderr, "SDL_CreateColorCursor: %s\n", SDL_GetError()); return; }
    for (auto& [sid, sc] : cursor_slots_) {
        if (sid == id) {
            if (sc) SDL_DestroyCursor(static_cast<SDL_Cursor*>(sc));
            sc = cur;
            if (cursor_slot_ == id) SDL_SetCursor(cur);
            return;
        }
    }
    cursor_slots_.emplace_back(id, cur);
}

void Window::select_cursor(int id) {
    if (id == cursor_slot_) return;   // change-only: no per-frame churn
    if (id < 0) {
        SDL_SetCursor(SDL_GetDefaultCursor());
        cursor_slot_ = -1;
        return;
    }
    for (const auto& [sid, sc] : cursor_slots_) {
        if (sid == id && sc) {
            SDL_SetCursor(static_cast<SDL_Cursor*>(sc));
            cursor_slot_ = id;
            return;
        }
    }
    // Unknown id: keep the current cursor (caller registered nothing for it).
}

void Window::reassert_cursor() {
    if (cursor_slot_ < 0) {
        SDL_SetCursor(SDL_GetDefaultCursor());
        return;
    }
    for (const auto& [sid, sc] : cursor_slots_)
        if (sid == cursor_slot_ && sc) {
            SDL_SetCursor(static_cast<SDL_Cursor*>(sc));
            return;
        }
}

#else  // headless stub

struct Texture { int w = 0, h = 0; };

Window::Window(const WindowConfig&) {
    valid_ = true;
    headless_ = true;
    std::fprintf(stderr, "[platform] built without SDL3 - headless stub window\n");
}
Window::~Window() = default;
int Window::width() const { return 0; }
int Window::height() const { return 0; }
bool Window::pump(InputFrame& in) {
    if (heartbeat_ != nullptr) heartbeat_->stamp();
    in = InputFrame{};
    in.quit = true;
    return false;
}
void Window::warp_cursor(float, float) {}
Texture* Window::upload_rgba(int, int, const std::uint8_t*) { return nullptr; }
void Window::destroy(Texture*) {}
void Window::present_city(Texture*, float, float, float, std::uint8_t, std::uint8_t, std::uint8_t) {}
void Window::present_frame(int, int, const std::uint8_t*) {}
bool Window::logical_fit(float&, float&, float&) const { return false; }
void Window::set_cursor(int, int, const std::uint8_t*, int, int) {}
void Window::register_cursor(int, int, int, const std::uint8_t*, int, int) {}
void Window::select_cursor(int) {}
void Window::reassert_cursor() {}
void Window::set_minimum_size(int, int) {}
void Window::set_vsync(bool) {}
std::vector<DisplayMode> Window::display_modes() const { return {}; }
DisplayMode Window::desktop_mode() const { return DisplayMode{}; }
void Window::set_window_size(int, int) {}
WindowMode Window::window_mode() const { return WindowMode::Windowed; }
bool Window::set_window_mode(WindowMode) { return false; }

#endif

}  // namespace goc::platform
