// The StreetScreen: the open city's world pass, moved out
// of run()'s PLAYING branch verbatim. Retail's street view is window type 2
// (ctor 0x706E30, draw 0x709380); the full-screen Rooftop (type 1, 0x756FE0)
// and City Plan (type 0, 0x4EE5B0) replace its render while they are up.
//
// One frame of the street, in the frame driver's order:
//   feed_markers()   — the selected roster unit's pulse ring (§5.5) and the
//                      guard hands;
//   clamp_camera()   — the map point under the client centre onto the
//                      map (0x7079B0 / 0x7078E0 / 0x7090C0);
//   draw()           — the clear + the view render (Street / Rooftop /
//                      City Plan) + the person labels that are live (the
//                      list 0x70E160 paints);
// Nothing is painted for the inspected cell: retail's street draw 0x7074E0
// has no selection outline.
// and the street's input phases, in the same order (part 2):
//   arm_keys()       — right-click disarm, F1-F4 arm modes 0-3,
//                      End = STOP on the selection (0x70D680);
//   camera_input()   — the cursor-anchored wheel zoom + the drag/arrow pan
//                      (SP_MOUSE reversal, the QA5-01 flip negation);
//   glide_step()     — the rotate glide flight (0x707EB0);
//   view_input()     — the view-swap keys + the Rooftop /
//                      City Plan client (after the window routing);
//   armed_click() / world_click() — the press the windows left: the armed
//                      machines first, else a drawn person (his label), else
//                      the chip / business popup;
//   label_input()    — the label list's 4 s deadline, Esc, and its
//                      other triggers.
// The drag machine, the world click and the feeds still run in the frame
// driver (their state is the book's and the session's).
#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "game/input_router.h"
#include "game/pick_mode.h"
#include "game/ui/person_chip.h"
#include "game/ui/screen.h"

namespace goc::core {
class World;
struct Entity;
}
namespace goc::present {
class IsoView;
}

namespace goc::game {
struct AppAssets;
class WorldQueries;
class SimCommands;
}  // namespace goc::game

namespace goc::game::ui {

class RooftopWindow;
class CityPlanWindow;
class UiCues;
class BizPopupWindow;
struct ChipState;

// The view switches the street input asks the frame driver for (they move
// the street camera / the strip / the session view: run()'s own state).
struct StreetHooks {
    std::function<void()> open_city_plan;                     // id 102
    std::function<void(bool to_rooftop, int wx, int wy)> leave_city_plan;
    std::function<void()> open_rooftop;                       // id 103
    std::function<void(int wx, int wy)> close_rooftop;
    // W19-5: the outcome overlay's R / G (the session's own city fresh /
    // a new city), each behind the R-11 fade.
    std::function<void()> restart_same;
    std::function<void()> restart_new;
};

class StreetScreen final : public Screen {
public:
    StreetScreen(const core::World& world, const WorldQueries& wq,
                 const AppAssets& assets, RooftopWindow& rooftop,
                 CityPlanWindow& city_plan)
        : world_(world), wq_(wq), assets_(assets), rooftop_(rooftop),
          city_plan_(city_plan) {}

    // The session's world view (rebuilt with every world build, so the
    // driver re-points it each frame).
    present::IsoView* view = nullptr;

    // The ring + guard-hand feed: `roster` = the book's human-gang unit
    // entity indices, `roster_sel` its selected row.
    void feed_markers(const std::vector<std::size_t>& roster,
                      int roster_sel) const;
    // The frame's camera clamp (after ALL the frame's focus writers).
    void clamp_camera(FrameContext& fc) const;
    void draw(FrameContext& fc) override;

    // ---- input (part 2) ----
    // The roster-selected unit the armed verbs act on: SIZE_MAX for an
    // empty roster or a dead / arrested / held member (the retail issue
    // walk drops 0x38000000 / 0x80 members first).
    std::size_t selected_unit(const std::vector<std::size_t>& roster,
                              int roster_sel) const;
    // The street's arm keys (call with the book closed): a right-click
    // disarms an armed pick; F1-F4 arm modes 0-3; End stops `actor`.
    void arm_keys(const ActionFrame& act, PickMode& pick, std::size_t actor,
                  SimCommands& cmd, UiCues& cues) const;
    // The wheel zoom (anchored at the cursor) + the drag / arrow pan (call
    // with the book closed). `zoom` = the street zoom, clamped 0.25..4.
    static void camera_input(FrameContext& fc,
                             const platform::InputFrame& in, float& zoom,
                             bool mouse_reversal);
    // One frame of the rotate glide (no-op unless `pick` is a PickGlide).
    static void glide_step(PickMode& pick, double dt, present::Camera& cam);
    void set_hooks(StreetHooks h) { hooks_ = std::move(h); }
    // Esc disarms the armed order mode / the rotate arm
    // (StreetView_DisarmOrderMode 0x70DA90) — the PickMode layer's verb.
    static void cancel_pick(PickMode& pick);
    void set_restart(std::function<void()> same, std::function<void()> fresh) {
        hooks_.restart_same = std::move(same);
        hooks_.restart_new = std::move(fresh);
    }
    // The street's session keys through the action table — the
    // clock speed step (0x74E2C0, street-only), the LMB+RMB slam
    // (0x74E470; not in `autoplay`), P pause (0x46AF90), the W19-5 outcome
    // restarts (`session_restart_pick` = the play-again target), the
    // cheat matcher (0x62D850) and the B cut-away on `view_ptr`.
    void session_keys(const ActionFrame& act, const platform::InputFrame& in,
                      bool book_open, bool autoplay,
                      const std::string& session_restart_pick,
                      present::IsoView* view_ptr, SimCommands& cmd);
    // An unclaimed city press while a pick is armed — the
    // rotate pivot pick (Rotate -> Glide) or the armed order on the
    // person / cell under the press for `actor`; true = the armed machines
    // own the press (always, once called).
    bool armed_click(FrameContext& ctx, const platform::InputFrame& in,
                     PickMode& pick, std::size_t actor, float zoom,
                     SimCommands& cmd, UiCues& ui_cues) const;
    // The plain city press (0x754420): the chip hit / same-cell re-click
    // opens the business popup on the cell; a fresh cell arms the tooltip
    // chip; off-map clears the selection. `qa_diag` = the qa-script
    // inspect diagnostic line.
    void world_click(FrameContext& ctx, const platform::InputFrame& in,
                     ChipState& chip, BizPopupWindow& popup, bool qa_diag);

    // ---- the person labels ----
    // The live list (retail view +0x1D0) and the seconds left on its
    // deadline (view +0x174 = GetTickCount() + 4000).
    const std::vector<PersonLabel>& labels() const { return labels_; }
    double labels_left() const { return labels_left_; }
    // Append a label for entity `ent` and re-arm the deadline (0x70E340 +
    // the push 0x710900 + this[93]); no-op for a slot that is not a person.
    void show_label(std::size_t ent);
    void clear_labels();
    // 0x709380 L119: the deadline; every label goes at once.
    void tick_labels(double dt);
    // 0x5C6010: the drawn person under a framebuffer point, front-most
    // first; SIZE_MAX none. "Drawn" = on the map, on a single-level cell
    // (the view keeps no hit-rect list; a fixed body box stands for the
    // sprite's rect - recorded reduction).
    // `skip` = an entity the pick passes over (the armed verbs' actor).
    std::size_t person_at(const FrameContext& fc, float x, float y,
                          std::size_t skip = SIZE_MAX) const;
    // The same person's body box in framebuffer px; false when not drawn.
    bool person_box(const FrameContext& fc, std::size_t ent, int& x0, int& y0,
                    int& x1, int& y1) const;
    // T1 (0x708470 L230-L415): a press on a drawn person empties the list
    // and labels him. False = no person under the press.
    bool person_click(const FrameContext& fc, float x, float y);
    // T2 (0x709380 L148-L358): key n (0-7) steps through lieutenant n and
    // his team, centres the camera on the man and adds his label. False =
    // no such lieutenant / nobody to show.
    bool team_key(int n, present::Camera& cam);
    // T3 (0x709380 L610-L634 + 0x70DC10): one frame of the drag box. The
    // press world_click took anchors it; a held, moved pointer grows it
    // (not while `armed`: this[120] != -1); the release labels every drawn
    // person wholly inside (at most 30), after emptying the list unless
    // `in.ctrl`.
    void box_track(const FrameContext& fc, const platform::InputFrame& in,
                   bool armed);
    bool box_live() const { return box_live_; }
    // The frame's label input on the open street: Esc (0x709380 L449: the
    // list is emptied) and the deadline, with the list's other triggers.
    void label_input(const FrameContext& fc, const ActionFrame& act,
                     const platform::InputFrame& in, bool armed, double dt);
    // The full-screen view keys (Insert / Home / PgUp /
    // Space) and the Rooftop / City Plan client input; while either view is
    // up it owns the client and eats the frame's pointer (`in`).
    // `window_hit` = a floating window took this frame's press.
    void view_input(FrameContext& fc, const ActionFrame& act,
                    platform::InputFrame& in, bool book_open, bool playing,
                    bool window_hit, double dt);

private:
    void draw_person_chips(FrameContext& fc);
    void draw_box(FrameContext& fc) const;
    // The person's map point (0x7380D0) in framebuffer px.
    void map_point(const FrameContext& fc, const core::Entity& e, float& sx,
                   float& sy) const;

    const core::World& world_;
    const WorldQueries& wq_;
    const AppAssets& assets_;
    RooftopWindow& rooftop_;
    CityPlanWindow& city_plan_;
    StreetHooks hooks_;
    // The retail cheat matcher — 0x62D850 walks the
    // typed-char queue (0x765370) against the 13-entry dword table at
    // 0x7B3BC8, verbatim "I LOVE HANSON" (uppercase — the CAPS LOCK of
    // the guides; dumped from the shipped exe). On the 13th match the
    // LOCAL gang treasury is SET to $50,000 (`*(gang+0x514) = 50000` — an
    // assignment, not the guides' "top-up"), and the cursor resets on any
    // mismatch (no partial re-match). The guides' second code (hold
    // D+A+R+T for $3,000) has NO binary trace — adjudicated guide-lore,
    // not built (addendum).
    static constexpr char kCheatHanson[] = "I LOVE HANSON";
    int cheat_pos = 0;
    // The label list (view +0x1D0) and its deadline (+0x174).
    std::vector<PersonLabel> labels_;
    double labels_left_ = 0.0;
    // The team keys' cycle indices (view +0x1F4, one per key).
    int team_cycle_[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    // The drag box (view +0x1B4..+0x1C4), framebuffer px.
    bool box_armed_ = false;   // an unclaimed city press is held
    bool box_live_ = false;    // ... and the pointer has moved (byte +0x1C4)
    float box_x0_ = 0.0f, box_y0_ = 0.0f, box_x1_ = 0.0f, box_y1_ = 0.0f;
};

}  // namespace goc::game::ui
