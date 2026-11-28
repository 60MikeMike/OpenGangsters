// / 106-107: the person WATCH WINDOWS — retail factory TYPE 6
// (class 0x4A89E0, vtable off_77EBC8; opened by 0x752820 on the tag manager
// game+0x14E0, runtime capture), as a
// Screen for the window stack. A small chrome window FOLLOWING one
// person: title " R. McGhee" (0x4A97F0 "%c%c. %s"), the style-4 strip
// (WindowIcons fr 3, 128x24) at the client top, then the live street
// viewport (124x239 in the first slot) centred on the person.
//
// Placement (0x752820, re-read for):
//  * one window per person (+0x40 id match -> refused, no raise);
//  * the first candidate client rect is (4, 47)-(128, 310) = 124x263
//    (Sprites fr 3 w = 4, fr 2 h + 26 = 47, 2*4+120, WindowIcons fr 4 h
//    140 + 2*47 + 76); the outer window adds the 8x25 chrome = 132x288
//  * the candidate slides right past every overlapping window (L = its
//    right + 1, R = its right + 121 — retail's own constants, so later
//    windows are 120 wide) and, past the screen width, drops 10 px back at
//    x 4; past the screen height the open fails;
//  * at 10 windows (or on that failure) the OLDEST window is retargeted to
//    the new person and moved to the list end (L34-50).
// 107 Clear Tagged Windows (0x753150) closes every type-6 window (the
// type-7 loop is dead: no type-7 class).
// Strip (0x4A97F0 press switch; captions Tooltips 63-67, 0x4A90F0): 100
// 'd' Center centres the main view on the person (vt+0x74 at 96*cell + sub,
// mode 2 - (this[79]==0)); 101 'e' Change View toggles +332 (the
// 0x4A9F60 mini map in place of the street, see draw_mini_map);
// 102 'f' Cancel Order / 103 'g' Wait / Continue / 104 'h' Get
// out of Vehicle send entity sub-commands 14 / 15 / 16 (0x4037BA ->
// 0x487EF0) for the commanded man of 0x4A9DA0 (strip_states), each dead
// (11) while its state byte is 2, with the faces 0x4A8D10 draws for them
// (.5).
// (.1): the strip is on every window; what SetTarget
// 0x4A91C0 drops for a man outside the local gang's 27..31 is the ORDER BAND
// under it (has_band). A right press on the client toggles the skills panel
// (0x4AB670) and a double click on it centres the main view (0x4A97F0).
// (WATCH-STRIP-B): the band reads retail's 0x68E120 line
// (WorldQueries::order_band_text) and the title's first char is 0x4A97F0's
// marker (watch_title_mark).
// Recode reductions: the
// title sits where draw_chrome_window puts it (left of centre); the base
// window's drag / edge resize mechanics are the recode's model.
// Session-transient (never serialized — like the reader/toasts). The pure
// geometry lives in ui/watch_window.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "game/app_assets.h"
#include "game/ui/screen.h"
#include "present/views/iso_view.h"

namespace goc::core {
class World;
class CityGrid;
struct Entity;
}  // namespace goc::core
namespace goc::platform {
struct InputFrame;
}
namespace goc::game {
class WorldQueries;
}

namespace goc::game::ui {

// The title's marker +428 (0x4A97F0 L37-62): the glyph 0x8D for a class
// 0x1C..0x1F man of the local gang (+0x84 & 0x1F == game+1285) whose +0x84 has
// bit 0x40 (wanted) and not bit 0x80 (arrested), else " ".
std::string watch_title_mark(const core::World& w, const core::Entity& e);

struct WatchWin {
    std::uint32_t ent_index1 = 0;
    float x = 0.0f, y = 0.0f;     // outer top-left (screen px)
    int cw = 124, ch = 263;       // client size (design px)
    bool dragging = false;
    int resize_code = 0;          // 0 none; else WSS 1..8
    float drag_dx = 0.0f, drag_dy = 0.0f;
    present::Framebuffer wfb;     // client render target
    // ((e)): the per-window rotate flag +0x13C
    // (this[79]) — the ctor 0x706E30 zeroes it, so every window opens
    // UNFLIPPED whatever the others do; its own rotate glide arrival
    // 0x707EB0 toggles it (armed by its strip 108; the recode's style-4
    // watch strip carries no 108 slot). The street-mode draw
    // also writes it every frame from the built cells around the man
    // (0x4A9380 L80-L111, follow_flip) - "only the rotate" was wrong - or
    // around the car he (his leader) rides in (follow_target). The
    // render reads it per window (never a global), and the flip is not
    // persisted (0x707460 hands it to the sound re-listen only).
    bool flipped = false;
    // +332 (this[83]), the 101 Change View toggle (0x4A97F0 'e').
    // The ctor 0x4A89E0 copies byte_7C0084 (never written: 0), so every
    // window opens in the street mode. Set, the client draws the 0x4A9F60
    // mini map in place of the street (0x4A8D10 L37-41).
    bool mini_map = false;
    // The base window's 400 ms colour cycle (0x7368C0, run first by the
    // update 0x4A97F0): this[54] (0 / 1 -> palette this[55] 177 / this[56]
    // 182) and the deadline this[58] as seconds left (0 at the ctor, long
    // past: the first update cycles). The mini map's marker reads it.
    int blink = 0;
    double blink_left = -1.0;
    // The skills panel +408 (0x4AB670), toggled by a right press
    // on the client (hit 9, 0x4A97F0 L174-191). Retail renders it into a
    // bitmap when it opens, so its figures are the ones of that press:
    // `skills_rows` holds the label / star text pairs built then.
    bool skills = false;
    std::vector<std::pair<std::string, std::string>> skills_rows;
};

// 106: the TAGGED CHARACTERS list - retail factory TYPE 8 (class
// 0x68C320, vtable off_780F68). 106 raises it
// when up, else opens it at (400,70) 96x96 when the local gang has members
// (gang+0x108); create 0x68DD00 auto-sizes it to its listbox (width + 3,
// height = list + one TagButtons frame + 4). Rows (mode 1, 0x68C450): one
// per living local-gang character WITH an order: name + order text; mode 0
// (0x68D330) two rows each. No rows -> "No current orders." The two
// TagButtons tabs on the client foot (left fr (mode==0), right fr
// 3-(mode==0); 0x68DF50 / 0x68E010) switch mode 1 / 0 (408 / 409); a row
// press opens that character's watch window (0x68E7C0 -> 0x752820). The
// list re-populates as orders change (0x68EB00; the recode rebuilds per
// frame). Recode reductions: the walk order is the boss first, then entity
// order (retail: boss +0x488, second +0x48C, the lieutenant list +0xFC
// with each one's hood chain); the padding run / colour chars of the row
// format are not drawn; the title is the Tooltips caption; it shares the
// watch windows' screen slot (drawn and asked first).
struct TagList {
    bool open = false;
    int mode = 1;                       // this[71]
    float x = 0.0f, y = 0.0f;           // outer top-left (screen px)
    int cw = 96, ch = 96;               // client (design px)
    std::vector<std::string> rows;      // the listbox text
    std::vector<std::uint32_t> row_ent; // ent_index1 per row (0 = none)
};

class WatchWindows final : public Screen {
public:
    static constexpr int kMaxWindows = 10;   // 0x752820: this[62] >= 10
    static constexpr int kStripH = 24;       // style 4, WindowIcons fr 3
    static constexpr int kStripFrame = 3;
    // The first slot's client rect (0x752820 L63-66, the shipped art).
    static constexpr int kFirstL = 4, kFirstT = 47, kFirstR = 128,
                         kFirstB = 310;

    // `view` is the session's world view (rebuilt with every world build —
    // held by reference to its owner).
    WatchWindows(const core::World& world, const AppAssets& assets,
                 const WorldQueries& wq,
                 const std::unique_ptr<present::IsoView>& view)
        : world_(world), assets_(assets), wq_(wq), view_(view) {}

    std::vector<WatchWin> wins;    // index order = back .. front
    // 100 'd': centre the main view on the watched person.
    std::function<void(std::uint32_t)> locate;
    // 102..104 send sub-command 14 / 15 / 16 for man (entity
    // index) - the frame driver's SimCommands watch verbs.
    std::function<void(int id, std::size_t man)> strip_cmd;
    // WATCH-SCATTER: SetTarget 0x4A91C0 L66-L77 (on) and the window's
    // 0x4A8C90 (off) write the man's +0x84 0x800000 - the frame driver's SimCommands
    // watch_scatter_mark / _clear (the core decides who qualifies).
    std::function<void(std::size_t man, bool on)> scatter_mark;

    // 0x4A9DA0: the strip state bytes +348 / +349 / +350 (102 / 103 / 104:
    // 0 live, 1 lit, 2 dead) and the man they command (+344; SIZE_MAX none)
    // for the watched entity `watched` (index). The man: a 28 himself, a 29
    // his +0xBC (squad_leader1), a 31 himself when he heads his crew, else
    // his +0xBC. With him of the human gang, not arrested and on a current
    // order: 102 live unless the order is ReturnToBase (0x10); 103 lit on a
    // Stand (kind 4, verbatim), else live; 104 live while he rides a car
    // (sub-goal type 10; the recode's `aboard` on a bound car).
    struct StripStates {
        std::uint8_t s102 = 2, s103 = 2, s104 = 2;
        std::size_t man = SIZE_MAX;
    };
    static StripStates strip_states(const core::World& world,
                                    std::size_t watched);

    // 0x752820: open a window following entity ent_index1 on a screen of
    // `scr_w` x `scr_h` design px at chrome scale S. False when refused
    // (already watched) or when the oldest window was retargeted.
    bool open(std::uint32_t ent_index1, int scr_w, int scr_h, int S);
    // 0x752820's slot search (pure; test-pinned): the client rect (L,T,R,B
    // design px) for a new window given the open windows' outer rects.
    // False when the slot falls past the screen height.
    struct Rect { int l, t, r, b; };
    static bool find_slot(const std::vector<Rect>& outers, int scr_w,
                          int scr_h, Rect& out);
    // The follow view's camera focus for person `e` (0x4A9380; test-pinned):
    // his map point lands 48 view px below the client centre, plain or
    // flipped.
    static void follow_focus(const core::Entity& e, bool flipped, float& wx,
                             float& wy);
    // The window's own flip for a man at (col, row) (0x4A9380 L80-L111;
    // test-pinned): a built cell at col - 1 / row + 1 flips, at col + 1 /
    // row - 1 unflips (the last hit wins), distance 2 only when distance 1
    // has none, else `flipped` unchanged.
    static bool follow_flip(const core::CityGrid& grid, int col, int row,
                            bool flipped);
    // The entity whose position the follow step asks for the watched man
    // `man` (entity index; test-pinned): his own index, or the car
    // of this[86] (0x4A9DA0: a 28 himself, a 29 his +0xBC, a 31 himself when
    // his own +0xC0 head, else his +0xBC) while that man rides in it
    // (goal (10, 2), 0x4A9380 L69-L81).
    static std::size_t follow_target(const std::vector<core::Entity>& all,
                                     std::size_t man);
    // The mini map's camera (rooftop map px, 20 per cell) for the
    // follow target `at` in a view of vw x vh (the client less the strip,
    // vt+0x6C): 0x4A9380 L41-57, 20 * cell + sub / 5 - view / 2 (C integer
    // division), every frame; no scroll, no clamp. test-pinned.
    static void mini_map_camera(const core::Entity& at, int vw, int vh,
                                int& cam_x, int& cam_y);
    // The 0x7368C0 colour cycle of every window (seconds).
    // Also the clock of the double-click latch (see track).
    void tick(double dt);

    // The order band this[91] / this[93]. SetTarget 0x4A91C0 keeps
    // it only for a 27..31 person (tag > 0x1A, <= 0x1F) of the local gang;
    // any other target gets this[93] = 0 and no band (the style-4 strip is
    // set at the open, 0x752820 -> 0x62EA80(4), and stays on every window).
    // The band (0x4AB250): 0x68E120's line less its leading tab, in the
    // tooltip font, on palette 251 at the client width and the font's
    // height, ink palette 136, centred when narrower than the client, else
    // at x 0. It is blitted at the client origin below the strip, and the
    // view moves down by its height (0x4A8D10 L31-35; the view keeps its
    // size and is clipped at the client bottom).
    static bool has_band(const core::World& world, std::size_t watched);
    // The skills panel's rows (0x4AB480 / 0x4AB670): none unless
    // the man is of the local gang; a 26 / 27 has one (Intelligence), a
    // 28..31 has eleven. Each row: the label and 0x4ABAF0's star string
    // (glyph 142 a full star, 141 a half).
    static std::vector<std::pair<std::string, std::string>> skills_lines(
        const core::World& world, std::size_t watched);
    // The right press: on a window's client (hit 9) it toggles
    // +408 when the panel has rows (0x4A97F0 L174-191; +420 the panel
    // width, 0 for every other man). True = a window took the press.
    // Any hit raises that window (0x7357E0, the base vt+0x2C: a
    // left or right press over a window with this[14] set - the watch ctor
    // 0x4A89E0 sets it - writes this[2]; 0x62D850 then raises it, 0x62E830).
    bool right_press(const FrameContext& fc, float x, float y);
    // (WATCH-STRIP-B.3): the frame's right button as the
    // window manager 0x62D850 routes it. Only the top window under the pointer
    // gets this[3] (the walk's first vt+0x28 hit), and the street / Rooftop /
    // City Plan updates return before their input without it (0x709380 L591,
    // 0x754E30 L405, 0x4EC770). So a right press on a watch window is the
    // window's (right_press), and `in` loses it (right_clicked); the button
    // held from that press, while the pointer stays over a watch window, is
    // not the street's either (rmb_down and the frame's drag pan cleared). Off
    // the windows the hold is the street's again (each view's right press
    // 0x736740 runs every held frame and starts its drag where it is top).
    // True = a window took this frame's right press.
    bool route_right(const FrameContext& fc, platform::InputFrame& in);
    // Any watch window's outer frame under (x, y) (hit code != 0).
    bool over(const FrameContext& fc, float x, float y) const;
    // The double-click latch dword_7B3B78 of this frame (0x765550,
    // set by track): a left press before the deadline the previous release
    // armed (GetDoubleClickTime).
    bool double_click() const { return dbl_; }
    static constexpr double kDoubleClickS = 0.5;
    // Destroy window idx.
    void close(std::size_t idx);
    // 107 (0x753150): close every watch window.
    void close_all() { wins.clear(); }

    TagList tags;
    // 106: raise / open the tagged-characters list (false = no members).
    bool open_tag_list(int S);
    // Rebuild the list rows + size from the world (0x68C450 / 0x68D330).
    void populate_tags();
    // Per-frame drag/resize follow (the 0x736110/0x736230 model: x-drag
    // quantised & ~3; resize min client 96x96, max = the window).
    void track(const platform::InputFrame& in, const FrameContext& fc);

    // Draw back-to-front; windows whose person died close themselves.
    void draw(FrameContext& fc) override;
    // Front-to-back: consume any press inside a window; close box closes,
    // title starts the 4-px quantised drag, an edge band starts the resize,
    // a strip slot fires its action, a double click on the client centres
    // Any hit raises.
    bool click(FrameContext& fc, float x, float y) override;

private:
    void draw_mini_map(present::Framebuffer& fbr, int S, WatchWin& w,
                       const core::Entity& at, const core::Entity& watched,
                       int cx0, int my0, int clip_b);
    void draw_tags(FrameContext& fc);
    bool click_tags(FrameContext& fc, float x, float y);
    void draw_band(present::Framebuffer& fbr, int S, const WatchWin& w,
                   std::size_t watched, int cx0, int y0, int band_h) const;
    void draw_skills(present::Framebuffer& fbr, int S, const WatchWin& w,
                     int cx0, int y0, int clip_b) const;

    // The 0x765550 double-click state (seconds on clock_).
    double clock_ = 0.0;
    bool held_ = false;          // dword_902C80
    double dbl_until_ = -1.0;    // dword_902C7C
    double dbl_lock_ = -1.0;     // dword_902C78
    bool dbl_ = false;           // dword_7B3B78, this frame
    // The right button held since a press on a watch window
    // (route_right).
    bool right_held_ = false;

    const core::World& world_;
    const AppAssets& assets_;
    const WorldQueries& wq_;
    const std::unique_ptr<present::IsoView>& view_;
};

}  // namespace goc::game::ui
