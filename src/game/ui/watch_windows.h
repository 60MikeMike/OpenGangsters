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
// Strip (0x4A97F0 press switch): 100 'd' centres the main view on the
// person (vt+0x74 at 96*cell + sub, mode 2 - (this[79]==0)); 101 toggles
// +332 and 102..104 post the 14/15/16 person requests (0x4037BA) — not
// modelled: their consumers are unread (documented no-ops).
// Recode reductions: the 0x8D marker glyph (local-gang members with +0x84
// bit 6) is not drawn (the title's first char is the plain space); the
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
    // a strip slot fires its action, any hit raises.
    bool click(FrameContext& fc, float x, float y) override;

private:
    void draw_tags(FrameContext& fc);
    bool click_tags(FrameContext& fc, float x, float y);

    const core::World& world_;
    const AppAssets& assets_;
    const WorldQueries& wq_;
    const std::unique_ptr<present::IsoView>& view_;
};

}  // namespace goc::game::ui
