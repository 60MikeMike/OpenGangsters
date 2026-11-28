// The --qa-script driver — synthetic input executed on the
// real frame loop (clicks travel the exact interactive handlers; independent
// of desktop focus), moved out of app.cpp's run(): the parser and the
// one-step-per-frame executor. The op grammar is START_HERE §4's list (the
// per-op notes are the executor's comments); QA-only surface.
//
// The executor reaches the app only through QaHooks: the view's facade-aware
// pick, the book's popup unit and city-map projection, and SimCommands' QA
// verbs for the three evidence ops that write the sim (simorder, its bomb
// stock, simworks) — no raw subsystem handle.
//
// The op grammar (the inline parser's own note, verbatim):
// --qa-script: synthetic input executed on the real frame loop (clicks
// travel the exact interactive handlers; independent of desktop focus).
// Lines: "wait N" frames / "click X Y" client px / "shot FILE" /
// "move X Y" (latches the synthetic cursor for hover states
// tooltip verification needs a held hover without a click) / "quit"
// (clean exit so --frames 0 interactive scripts can end themselves) /
// "waitweek W" (block until world.week() >= W — frame-count waits are
// fps-fragile for sim-timed beats like the rollover toast) /
// "type STR" (STR fed to the frame's text input; '_' = space) /
// "key backspace|enter|f5|tab|left|right|home|end|f1|f2|f3|f4|kp5|
// escape|space" (edit-field keys, the retail F5 and the QA book toggle —
// the caret verification and the happy-path regression both
// drive the real input path; the arrow/home/end quartet rides the
// platform Key events; f1-f4/end/kp5/escape = the armed-
// order + rotate-glide surface) / "rclick" (right-button press: the
// armed-mode disarm path) / "clickent rival|civ|law|own" (QA6 §2 aiming
// aid: synthesizes the click at the nearest matching on-map person's
// projected plot point — persons MOVE, so a static script cannot land
// a person-target click; the synthesized click still travels the real
// world-click path: pick gates, armed consumption, order issue) /
// "holdplaque" (QA6 lane-T hook: latches OFF the autoplay 9 s
// auto-advance of the week-end plaque so a scripted hover can land on
// its non-movable title — the fr 9 deny cursor had no live capture in
// two rounds because the plaque auto-committed first. The plaque stays
// fully interactive: OK / RETURN still dismiss it. Test-only surface;
// interactive play never auto-advances anyway) /
// "down X Y" + "up" (drag surface: down = an LMB press at
// X,Y that STAYS held across frames — the press click fires like a
// real button-down and the held state feeds the drag latch; up =
// release, the one-frame drop window. Compose with "move" steps
// between them to walk a drag path; the holdplaque-style latch keeps
// the button held through waits/shots) /
// "stall N" (busy-watch QA: block the MAIN thread for N ms
// — a synthetic load/crunch so the stall watchdog's pocket watch can be
// exercised deterministically; test-only surface) /
// "simorder KIND FC FR" (QA surface: issue explore/goto/extort/
// collect/bribe to the first free human field unit at fine cell FC,FR,
// bypassing the book UI — kind 12 now ALSO has its retail book row,
// Personnel Orders item 2 on the verb-picker strip; wave-17 adds
// collect (the till-exchange bark lane) and bribe (targets the nearest
// non-police civilian to FC,FR at a deliberately unaffordable authored
// price — the deterministic sim-side -7 refusal-voice lane); wave-18
// adds bomb (BombBusiness at FC,FR — buys one armoury bomb first when
// the slot is empty so the exec's -6 gate passes; the detonation-blast
// smoke) and assault (AssaultPerson on the nearest non-police civilian
// to FC,FR — the Man/WomanAssault voice smoke);
// test-only surface) /
// "clickcell FC FR" (the clickent aiming aid for CELLS: centre the
// camera on the fine cell and click its projected diamond centre —
// the click travels the real pick/popup path; test-only surface) /
// "clickbiz unknown|known|centre" (evidence aid: clickcell on the
// nearest business MASTER, by world distance from the camera focus,
// whose human-gang knownness matches the filter — 'centre' = unknown
// AND its block's centre master, the scout-evidence target; prints the
// chosen cell and latches it as the "-1 -1" target for simorder/
// clickcell; test-only surface) /
// "simworks FC FR" (newspaper evidence: plant an active works
// machine — state 4 new construction, 3 weeks — on the master at
// FC,FR ("-1 -1" = the last click target), a synthetic stand-in for
// an organic develop/burn so the WEEKLY paper pass has a venue to
// name inside a short scripted window; the reveal itself still runs
// the real rollover writer; test-only surface) /
// "clickmap FC FR" (the wave-9 target-gate evidence aid: click the
// BOOK's right-page city map at the projected page position of fine
// cell FC,FR — the exact inverse of the staging handler's
// screen_to_cell, so armed picks land on a NAMED cell; "-1 -1" = the
// last clickcell/clickbiz target; test-only surface) /
// "rclick X Y" (wave-15: the coordinate-carrying right
// press — lands at X,Y so the MEN-spinner decrement and the pay -$5
// become auditable; the bare "rclick" keeps the coordinate-less
// disarm semantics) /
// "wheel N" (wave-15: N wheel detents through the real
// in.zoom_mul path — wheel-zoom becomes auditable) /
// "pan DX DY" (wave-22: one frame of drag-pan deltas through the real
// in.pan_x/pan_y path — the RMB-drag / held-arrow feed the street view
// AND the book map consume; map panning becomes auditable) /
// "dumpblock BX BY" (wave-15 diagnostic: print block BX,BY's 25 cells
// type/master/knownness/business — coordinate identification only,
// nothing graded; the l12 clickcell-probe convention) /
// "camunit" (wave-17 evidence aid: centre the camera on the popup
// unit and print its cell — the bark smoke keeps the 535px speech
// gate satisfied at issue time and learns where to stage; pure
// camera + a [qa] line, no state; test-only surface).

#pragma once

#include <cstddef>
#include <functional>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

namespace goc::core {
class World;
}
namespace goc::platform {
struct InputFrame;
}
namespace goc::present {
class Camera;
}

namespace goc::game {

class SimCommands;

struct QaStep {
    enum Kind : int {
        Wait = 0, Click = 1, Shot = 2, Move = 3, Quit = 4, WaitWeek = 5,
        Type = 6, Key = 7, HoldPlaque = 8, RClick = 9, Down = 10, Up = 11,
        ClickEnt = 12, Stall = 13, SimOrder = 14, ClickCell = 15,
        ClickBiz = 16, SimWorks = 17, ClickMap = 18, Wheel = 19,
        DumpBlock = 20, CamUnit = 21, Pan = 22,
    };
    int kind = Wait;
    int a = 0, b = 0;
    std::string path;
};

// One op per line, whitespace-separated; blank lines, '#' comments and
// unknown ops are skipped (as the inline parser did).
std::vector<QaStep> parse_qa_script(std::istream& in);

struct QaHooks {
    // IsoView::pick_cell at screen (x, y) under the frame's camera.
    std::function<bool(float x, float y, int& fc, int& fr)> pick_cell;
    // The book roster's popup unit (WorldQueries::popup_unit); SIZE_MAX =
    // none.
    std::function<std::size_t()> popup_unit;
    // clickmap: the screen point of fine cell (fc, fr) on the book's city
    // map; false = the book map is not up.
    std::function<bool(int fc, int fr, float& x, float& y)> book_map_point;
    // The QA-only sim verbs (SimCommands::qa_*).
    SimCommands* cmd = nullptr;
};

class QaScript {
public:
    // Parse `path` (prints the "[qa] script ... steps" line).
    void load(const std::string& path);
    void set_steps(std::vector<QaStep> steps) { steps_ = std::move(steps); }
    const std::vector<QaStep>& steps() const { return steps_; }
    std::size_t ip() const { return ip_; }
    // Every step ran (a non-empty script).
    bool finished() const { return !steps_.empty() && ip_ >= steps_.size(); }
    // A step is due this frame: script steps remain and no shot is waiting
    // for the present tail (a "shot" holds the script until it is taken).
    bool pending() const { return ip_ < steps_.size() && shot_path_.empty(); }

    // The per-frame inputs the executor drives.
    struct Frame {
        platform::InputFrame& in;
        present::Camera& cam;
        int fb_w = 0, fb_h = 0;   // the last presented frame's size
        const core::World& world;
        bool& running;            // "quit" clears it
    };
    // Run (at most) the current step. The caller runs it once per frame,
    // menu frames included, when pending().
    void step(Frame& f, const QaHooks& hooks);
    // The scripted cursor persists across frames so hover states hold
    // through waits/shots (the OS cursor would otherwise reset it); a
    // scripted "down" keeps the button held until "up".
    void apply_latches(platform::InputFrame& in) const;

    // holdplaque latch (the autoplay week-end plaque auto-advance stays off).
    bool hold_plaque() const { return hold_plaque_; }
    // The "shot FILE" waiting for the present tail ("" = none); the tail
    // writes the frame it just presented and calls take_shot().
    const std::string& shot_path() const { return shot_path_; }
    void take_shot() { shot_path_.clear(); }

private:
    std::vector<QaStep> steps_;
    std::size_t ip_ = 0;
    int wait_ = 0;
    bool mouse_latched_ = false;   // a move/click pins the cursor
    float mouse_x_ = 0.0f, mouse_y_ = 0.0f;
    bool lmb_latched_ = false;     // "down" holds LMB until "up" (§1 drags)
    bool hold_plaque_ = false;     // holdplaque latch (autoplay only)
    int last_cc_ = -1, last_cr_ = -1;   // last clickcell/clickbiz target
                                        // (simorder/clickcell -1 -1)
    std::string shot_path_;   // consumed after present
};

}  // namespace goc::game
