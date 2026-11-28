// Window/renderer backend behind a thin interface. SDL3 concrete backend when
// GOC_HAVE_SDL3=1; otherwise a headless stub so pure layers and CI build without a
// display. Exposes just enough for the P1 city view: upload one RGBA texture and
// present a pan/zoom sub-view of it, plus per-frame input deltas.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace goc::platform {

struct WindowConfig {
    std::string title = "OpenGangsters";
    int width = 1280;
    int height = 720;
    bool resizable = true;
};

// One display mode (client-pixel size). Refresh-rate/format variants of the
// same size are collapsed by the enumeration — the windowed renderer only
// cares about sizes.
struct DisplayMode {
    int w = 0;
    int h = 0;
};

// Window presentation modes. BorderlessFullscreen is SDL3's borderless
// fullscreen-desktop (SDL_SetWindowFullscreen with a NULL fullscreen mode):
// the window covers the desktop at the desktop resolution, no display mode
// switch. TRUE EXCLUSIVE fullscreen is deliberately not offered: it is the
// modern default to skip it — this renderer presents a window-sized
// streaming texture (present_frame) and scales on the GPU, so an exclusive
// mode switch would buy nothing (no fixed-resolution swapchain to speed up)
// while adding real costs: display re-mode on every alt-tab, black-flash
// transitions, and other-monitor disturbance. Retail ran exclusive DirectDraw
// 640x480 because 1998 blitters needed the mode; the recode's free-size
// renderer does not.
enum class WindowMode : std::uint8_t {
    Windowed,
    BorderlessFullscreen,
};

// Named non-text key events (pressed this frame, in press order; key-repeat
// events included, matching Win32 EDIT caret behaviour). Additive: append new
// enumerators as consumers need them - existing consumers switch on the values
// they know and ignore the rest (same growth pattern as the screenshot
// bool, without a new bool per key).
enum class Key : std::uint8_t {
    Left,   // caret left (menu edit fields)
    Right,  // caret right
    Home,   // caret to start of field
    End,    // caret to end of field / in-game STOP-selection
    F1,     // armed-order modes (retail DIK 0x3B-0x3E)
    F2,
    F3,
    F4,
    NumPad5,  // rotate-glide abort (retail DIK 0x4C)
    // The retail F5-F8 — the Organizer's
    // News/Graphs/City Maps/Game Options section keys (0x593080 -> 704-707)
    // and, on the street, the telegram reader per category (0x709380 ->
    // 0x482770; with Ctrl held, centre on the category's newest message).
    F6,
    F7,
    F8,
    F5,
    // The retail Organizer Ctrl+L / Ctrl+S chords (0x593080 ->
    // widgets 418 / 419: the save & load spread).
    CtrlL,
    CtrlS,
    // Ctrl+Q = widget 420 in the Organizer (0x593080): the quit
    // to the main menu with no confirm (street: still the ESC overlay).
    CtrlQ,
    // Insert forces 102 City Plan on the street / Rooftop (retail
    // byte_8FCCE2, sc 0xD2); PgUp arms the City Plan's street footprint
    // (byte_8FCCD9, sc 0xC9; Home = sc 0xC7 the rooftop one).
    Insert,
    PageUp,
    PageDown,
    Up,
    Down,
    // (UI-TEAMNAME-B / UI-SAVENAME-B): the edit control's 0x89 Delete
    // (0x5FAAF0 -> 0x5FB400, the character at the caret).
    Delete,
};

// Gamepad buttons (SDL3 SDL_GamepadButton, positional names —
// South = A on an Xbox pad). Retail had no pad support; the recode's pad is
// a modern-input extension that drives the SAME action table as the keys
// (game/input_router) plus a virtual cursor, and is inert without a pad.
enum class PadButton : std::uint8_t {
    South, East, West, North, Back, Start, LeftShoulder, RightShoulder,
    DpadUp, DpadDown, DpadLeft, DpadRight, LeftStick, RightStick,
};

// Per-frame input deltas (camera control) + click events.
struct InputFrame {
    bool quit = false;      // window close (pump also returns false)
    bool escape = false;    // Esc pressed this frame (app decides: menu/quit)
    // Space pressed this frame: the book map's City Plan <-> Rooftop key
    // (retail ReadMe; dropped the recode Space pause — retail's
    // street Space is the street/rooftop view swap, the view).
    bool space = false;
    // QA-ONLY: no key sets this — retail opens the management
    // book only through the week-ended interstitial (0x738AA0
    // 4.1), so the recode's TAB-anytime binding is gone. The --qa-script
    // driver's `key tab` still raises it so the golden in-week leg can shoot
    // the book over a running week (tooling, not gameplay).
    bool qa_book_toggle = false;
    // A Ctrl key is held this frame (retail DIK 0x1D / 0x9D, byte_8FCC2D /
    // byte_8FCCAD — the street F5-F8 centre modifier, 0x709380).
    bool ctrl = false;
    bool screenshot = false;    // F12 pressed this frame (frame dump to %TEMP%)
    std::vector<Key> keys;  // named key events this frame (see enum Key)
    float pan_x = 0.0f;     // world px to move the focus this frame
    float pan_y = 0.0f;
    float zoom_mul = 1.0f;  // multiplicative zoom this frame (1 = none)
    bool clicked = false;   // a left-click (press) happened this frame
    float click_x = 0.0f;   // screen px of the click
    float click_y = 0.0f;
    // Right-button PRESS this frame (armed-order/rotate disarm).
    // Fires at right-drag-pan start too — disarm-on-pan is acceptable; the
    // pan itself still rides the motion path.
    bool right_clicked = false;
    float mouse_x = 0.0f;   // current cursor position (hover states)
    float mouse_y = 0.0f;
    bool lmb_down = false;  // left button currently held (drags)
    // Right button currently held (wave-22): lets the book map tell an RMB
    // drag-pan from a right-click TAP (tap = back out one targeting stage;
    // drag must NOT back out, or panning-while-armed dies).
    bool rmb_down = false;
    std::string text;       // UTF-8 text typed this frame (menu edit fields)
    bool backspace = false; // Backspace pressed this frame
    bool enter = false;     // Return pressed this frame (WITHOUT Alt held)
    // Alt+Enter pressed this frame (window-mode toggle; the modern standard
    // binding — free in both keymaps: retail used no Alt chords, the recode
    // uses none either). Routed EXCLUSIVELY: an Alt+Enter never also sets
    // `enter`, so edit-field confirms / reel skips can't fire off the mode
    // toggle. Key-repeat is ignored (a held chord must not strobe the mode).
    bool fullscreen_toggle = false;
    // Gamepad button PRESSES this frame (repeat-free, press order),
    // routed through the action table. The positional pad inputs fold into
    // the mouse fields above instead (the virtual cursor: left stick moves
    // the OS cursor, South = left click/hold, West = right click; the right
    // stick pans like the arrows; triggers zoom like the wheel).
    std::vector<PadButton> pad;
    // The d-pad's held directions (-1/0/1): the street pans with them; the
    // presses (in `pad`) walk the focus ring (game/ui/focus_ring.h).
    int pad_dpad_x = 0;
    int pad_dpad_y = 0;
};

// Opaque GPU texture handle.
struct Texture;
// Main-loop stall watchdog (stall_watchdog.h) — pump() stamps it when set.
class StallWatchdog;

// UX8-02 present-path profiler (QA TOOLING, env-gated GOC_RENDER_PROF=1 —
// the RA3-01 [rprof] pattern extended into the present tail). The app frame
// tail reports its CPU terms here (ui = HUD/panel/book overlay draws after
// the world render; pack = fb px -> RGBA byte pack + fade transfer) and
// present_frame() adds its own texture-upload / GPU-blit / present-flip
// timings, printing one [pprof] line per ~5 s with per-frame averages and
// the streamed volume. Off (default) the cost is one bool check per call
// site — no clocks, no prints, and rendered output is byte-identical either
// way (the profiler only ever reads timestamps).
bool present_prof_enabled();

// A visible, modal error box for a fatal boot failure
// (SDL_ShowSimpleMessageBox, no parent window — it works before / without
// a window). Blocks until dismissed; the caller still exits non-zero. A
// no-op in the headless build (the stderr line is the whole report there).
void show_fatal_error(const std::string& title, const std::string& message);
void present_prof_add_ui(double seconds);       // HUD/book CPU compose
void present_prof_add_compose(double seconds);  // px->RGBA pack + fade

class Window {
public:
    explicit Window(const WindowConfig& cfg);
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    bool valid() const { return valid_; }
    bool headless() const { return headless_; }
    int width() const;
    int height() const;

    // Pump events into `in`; returns false when the user requests close.
    bool pump(InputFrame& in);

    // Upload an RGBA8888 image (row-major w*h*4). Caller owns lifetime via destroy.
    Texture* upload_rgba(int w, int h, const std::uint8_t* rgba);
    // Move the OS cursor to window point (x,y) (the focus ring's
    // virtual-cursor jump). No-op headless.
    void warp_cursor(float x, float y);
    void destroy(Texture* t);

    // Present one frame: clear, draw the texture centred on world focus (fx,fy) at
    // `zoom`, then flip. (fx,fy) are in texture-pixel space.
    void present_city(Texture* t, float fx, float fy, float zoom,
                      std::uint8_t br, std::uint8_t bg, std::uint8_t bb);

    // Present a CPU-rendered RGBA frame (w*h*4, row-major), stretched to fill the
    // window (GPU scaling provides the zoom). Reuses an internal streaming texture.
    void present_frame(int w, int h, const std::uint8_t* rgba);

    // How a frame that is not window-sized reaches the window.
    // Linear = plain bilinear; Sharp = nearest to an integer multiple, then
    // bilinear down to the window; Nearest = the raw blocks.
    enum class PresentFilter { Nearest = 0, Sharp = 1, Linear = 2 };
    void set_present_filter(PresentFilter f) { present_filter_ = f; }
    // The frame size the app renders this page at (0,0 = window-sized).
    // pump() and warp_cursor() map pointer coordinates through the same
    // aspect fit present_frame() draws with, so the app works in frame px.
    void set_logical_size(int w, int h) {
        logical_w_ = w;
        logical_h_ = h;
    }

    // Set a custom mouse cursor from RGBA pixels (row-major w*h*4); the hotspot
    // is in cursor pixels. nullptr restores the system arrow.
    void set_cursor(int w, int h, const std::uint8_t* rgba, int hot_x, int hot_y);

    // Cursor slots: register a reusable cursor image under a small id, then
    // select per frame. Registered cursors stay alive until the Window dies
    // (re-registering an id replaces it), and select_cursor() only touches the
    // OS cursor on an actual change - per-context switching at 60 fps never
    // recreates cursors, so it cannot flicker. id -1 = the system arrow (the
    // original front-end used IDC_ARROW, 0x62E520).
    void register_cursor(int id, int w, int h, const std::uint8_t* rgba,
                         int hot_x, int hot_y);
    void select_cursor(int id);
    // Re-apply the selected slot unconditionally. The stall watchdog swaps
    // the OS cursor behind the slot machine's back (busy watch);
    // the app calls this once on resume so the change-only select repaints.
    void reassert_cursor();

    // Optional frame heartbeat: every pump() stamps the watchdog, covering
    // each interactive loop that presents frames (main loop, video playback)
    // without per-loop wiring. The pointer must outlive the Window's use.
    void set_heartbeat(StallWatchdog* wd) { heartbeat_ = wd; }

    // Minimum client size the window manager will allow on user resizes
    // (SDL_SetWindowMinimumSize). Tiny clients drove HUD panel origins
    // negative; the app also clamps, this keeps the window usable.
    void set_minimum_size(int w, int h);

    // (wave-15): present vsync on/off — the retail SP_VSYNC toggle's
    // live consumer (SDL_SetRenderVSync; boot default ON). No-op headless.
    void set_vsync(bool on);


    // Display modes of the window's current display (fullscreen mode list),
    // deduped by size, sorted ascending by area. The options page filters its
    // resolution list to these. Headless: empty.
    std::vector<DisplayMode> display_modes() const;
    // Desktop (native) size of the window's current display. Headless: 0x0.
    DisplayMode desktop_mode() const;
    // Resize the client area and re-centre the window on its display (the
    // options-page resolution apply). Waits for the window system to settle
    // so width()/height() reflect the new size on return. No-op headless.
    // Callers apply sizes in WINDOWED mode only — while fullscreen the
    // client is the desktop and a resize would only touch the hidden
    // windowed geometry (the app's options row greys its cycler there).
    void set_window_size(int w, int h);

    // Current window mode. Headless: Windowed.
    WindowMode window_mode() const;
    // Switch windowed <-> borderless-fullscreen-desktop. Waits for the
    // window system to settle (so width()/height() read the new client on
    // return) and re-stamps the heartbeat — a slow window-manager
    // transition must not read as a main-loop stall (StallWatchdog).
    // Restoring to windowed returns to the pre-fullscreen client size and
    // honors the 640x480 minimum (set_minimum_size applies to the windowed
    // geometry; fullscreen legitimately ignores it). Returns false when the
    // request failed (state re-read from the window either way). Headless:
    // no-op, false.
    bool set_window_mode(WindowMode m);

private:
    bool valid_ = false;
    bool headless_ = true;
    void* window_ = nullptr;
    void* renderer_ = nullptr;
    void* frame_tex_ = nullptr;  // cached streaming texture for present_frame
    int frame_w_ = 0;
    int frame_h_ = 0;
    void* sharp_tex_ = nullptr;  // the integer-multiple target (Sharp filter)
    int sharp_w_ = 0;
    int sharp_h_ = 0;
    PresentFilter present_filter_ = PresentFilter::Linear;
    int logical_w_ = 0;
    int logical_h_ = 0;
    // The logical frame's rect in the window (false = no mapping).
    bool logical_fit(float& scale, float& dx, float& dy) const;
    void* cursor_ = nullptr;     // active custom SDL_Cursor (set_cursor path)
    std::vector<std::pair<int, void*>> cursor_slots_;  // registered SDL_Cursors
    int cursor_slot_ = -1;       // selected slot id (-1 = system arrow)
    StallWatchdog* heartbeat_ = nullptr;   // stamped once per pump()
    // The open SDL_Gamepads (opened on GAMEPAD_ADDED, closed on
    // REMOVED; empty = no pad, every pad path inert).
    std::vector<std::pair<std::uint32_t, void*>> pads_;
    bool pad_subsystem_ = false;
    bool pad_south_held_ = false;   // the virtual cursor's left button
};

}  // namespace goc::platform
