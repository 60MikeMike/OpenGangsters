// The telegram reader window (factory type 21.2 — the
// reader panel 0x69A8E0, draw 0x69B070). Retail's page, top to bottom:
// the title bar (the category's title, centred), the 240-px icon strip (style
// 82), the body (pal 251, at first 91 px, re-laid to the wrapped text), the
// 24-px MessageButtons bar with the "%d / %d" counter. First placed at
// (screenW-300, 70) (0x482770, 240x115 with the strip).
//
// The message inbox (Inbox 0x47FF60, enqueue 0x481C20,
// reader panel 21 0x69A8E0) and its three street surfaces — the reader
// window, the arrival toast and the scout-reveal toast — moved out of
// app.cpp's run() as Screens for the window stack. Types 0-11 map onto 4
// categories (0-2 -> 0 violence, 3-7 -> 1 business, 8 -> 2 police, 9-11 ->
// 3 civic); arrivals set the category's 5 s blink deadline,
// ring the telegram cue and slam the game speed to 1 (0x74E470) unless
// muted. The inbox state stays
// public: the book's REPORTS pages read the retained log (the retail
// 0x4ADxxx report pages read the same per-gang inbox lists), and the frame
// driver's Esc ladder / session reset still write it.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "game/app_context.h"
#include "game/input_router.h"
#include "game/ui/screen.h"
#include "game/ui/ui_cues.h"
#include "game/ui/widget.h"
#include "game/ui/world_strip.h"

namespace goc::game::ui {

struct Msg {
    int id = 0;
    std::uint8_t type = 0;
    std::string title, body;
    int cell_c = -1, cell_r = -1;   // -1 = no map anchor
    std::uint32_t week = 0;
    bool read = false;
    // The core feed record's id (core::Telegram::id) — the key the
    // feed's retired() drain and the reader's delete use; 0 = an
    // app-originated message (weekly report / police case / new mayor).
    std::uint32_t feed_id = 0;
};
struct Inbox {
    std::vector<Msg> msgs;          // newest at the back
    int next_id = 1;
    bool unread[4] = {false, false, false, false};
    bool filter[4] = {false, false, false, false};   // muted categories
    bool mute_all = false;
    // inbox+0xAC = one blink deadline per category
    // (GetTickCount + 5000 at every player arrival, set BEFORE the mute
    // test, so a muted category still blinks) and the strip draw 0x482800's
    // global 1 s blink clock (dword_7C4744 flips when now > dword_7C4748,
    // which then moves to now + 1000). The recode's clock is the frame
    // driver's real-time dt (MsgReader::tick; --fixed-dt runs stay
    // deterministic), running while the game is paused like retail's.
    double clock_ms = 0.0;
    std::array<double, 4> deadline_ms{};
    double blink_next_ms = 0.0;
    bool blink_on = false;
    // Reader window (factory type 21; opens at (screenW-300, 70)).
    bool open = false;
    float x = -1.0f, y = -1.0f;
    bool dragging = false;
    float drag_dx = 0.0f, drag_dy = 0.0f;
    int cur = -1;                   // current message index into msgs
    // The ONE category the reader shows (panel +432, 0x69BF60) and
    // the body's height (+440; +452 = kRdBodyH0, the first layout).
    int shown_cat = 0;
    int body_h = 91;
    int latch = 0;                  // the pressed bar button (+412), 0 = none
    bool lmb = false;               // the held button and pointer of the
    float mx = 0.0f, my = 0.0f;     // frame (the strip's held face, L316-455)
};

inline constexpr const char* kMsgCatNames[4] = {"VIOLENCE", "BUSINESS",
                                                "POLICE", "CIVIC"};
// The reader's window title of a record (+4), by its category
// (0x47FE00, set on every record before the insert).
inline constexpr const char* kMsgCatTitles[4] = {
    "Combat Messages", "Gangsters and Police", "Failed Orders",
    "Waiting/Priority"};
// Message type 0-11 -> reader category 0-3.
int msg_category(std::uint8_t type);

inline constexpr int kRdW = 240;        // client width (design px)
inline constexpr int kRdStripH = 24;    // WindowIcons fr 81 (style 82)
inline constexpr int kRdBarH = 24;      // MessageButtons fr0 height
inline constexpr int kRdBodyH0 = 91;    // 0x69AB50: the 115 less the strip
inline constexpr int kRdBaseX = 300;    // first berth: screenW - 300 ...
inline constexpr int kRdBaseY = 70;     // ... and y 70 (inbox+0xD0/+0xD4)

// Widget ids: retail's. The strip's slots are the hit codes 100 + n of
// wnd_hit_test 0x735820: 100-103 the category mutes (0x69B4B0 'd'-'g' ->
// 0x482B80), 104-109 the gang / police / FBI mutes ('h'-'m', inbox +146..151).
// The bar is 408-413 (first / prev / next / last / view event / clear).
inline constexpr int kRdFilterId0 = 100;    // 4 category mutes
inline constexpr int kRdGenMuteId0 = 104;   // 6 generation mutes
inline constexpr int kRdNavId0 = 408;       // 6 bar buttons

// The client height (strip + body + bar) of a body of body_h px.
inline constexpr int reader_client_h(int body_h) {
    return kRdStripH + body_h + kRdBarH;
}

// The control rect of widget `id` at chrome scale S, relative to the
// reader's OUTER top-left (inside the 4S border and the 21S title bar).
// {} for an id the reader does not carry.
inline WidgetRect reader_control_rect(int id, int S, int body_h = kRdBodyH0) {
    if (id >= kRdFilterId0 && id < kRdGenMuteId0 + 6)
        return {4 * S + 24 * (id - kRdFilterId0) * S, 21 * S, 24 * S,
                kRdStripH * S};
    if (id >= kRdNavId0 && id < kRdNavId0 + 6) {
        // (0x69AE90): the 24-px bar at the client foot: 408-411 at
        // x 0 / 24 / 48 / 72 (the fr1 nav plate), 412 eye at w - 48, 413 bin
        // at w - 24 (the fr0 plate).
        const int i = id - kRdNavId0;
        const int x = i < 4 ? 24 * i : kRdW - 48 + 24 * (i - 4);
        return {4 * S + x * S, 21 * S + (kRdStripH + body_h) * S, 24 * S,
                kRdBarH * S};
    }
    return {};
}

// The inbox model + the reader window.
class MsgReader final : public Screen {
public:
    MsgReader(const AppContext& app, UiCues& cues) : app_(app), cues_(cues) {}

    Inbox inbox;

    // The inbox follows retail's insert
    // 0x481C20 -> 0x481E20. The dedupe lives INSIDE the insert — the core
    // feed's (TelegramFeed::insert: only types 0 / 2 / 7, a same-kind
    // record within 1000 px drops the new one, a farther one is replaced) —
    // so the reader takes every record the feed lets through. Every insert
    // evicts the category's oldest once it holds 10 (`cmp edx, 0Ah`); an
    // evicted feed record leaves the feed's live list too. `quiet`
    // suppresses the telegram cue when another event sound already rang for
    // the same beat (toast + speed slam still apply); `feed_id` = the core
    // record's id (0 = app-originated).
    void enqueue(std::uint8_t type, std::string title, std::string body,
                 int cc = -1, int cr = -1, bool quiet = false,
                 std::uint32_t feed_id = 0);
    // Remove one record (feed retire / player delete), keeping `cur` valid.
    void remove_at(std::size_t i);
    // The reader shows ONE category (panel +432, 0x69BF60), its list
    // in arrival order. The strip's category buttons 100-103 only toggle the
    // per-category mute bytes +140[cat] (0x482B80: no toast / cue / slam;
    // the message is still stored and still shown here).
    bool shown(int i) const;
    // The displayed list: its size, and cur's 1-based place (0 = none); the
    // counter "%d / %d" (0x69C450).
    int shown_count() const;
    int shown_pos() const;
    // dir: -2 first / -1 prev / +1 next / +2 last, inside the shown list.
    void nav(int dir);
    // The retail F5-F8 street keys and the strip's 408-411 (0x709380
    // -> Inbox_OpenReaderOnCategory 0x482770: create the reader window if it
    // is not up, then 0x69BF60(cat, -1) — show category `cat` at its newest
    // message; an empty category shows "0 / 0").
    void open_on_category(int cat);
    // The bar button's state byte (+404..+409, 0x69B070): 0 up, 1 pressed,
    // 2 disabled (0x69BF60 / 0x69C3F0: first and prev at the list's start,
    // next and last at its end; 0x69C5A0: the bin needs a message, the eye
    // one with a map position).
    int bar_state(int id) const;
    // Ctrl+F5-F8 (0x482960): the map anchor of category `cat`'s newest
    // message — false when it has none (retail: empty list). Messages
    // without an anchor are skipped (recode messages may carry none).
    bool latest_anchor(int cat, int& cell_c, int& cell_r) const;
    // The street's F5-F8 keys (plain = open_on_category, Ctrl =
    // centre `cam` on latest_anchor); the caller gates on the closed book.
    void street_keys(const ActionFrame& act, const platform::InputFrame& in,
                     present::Camera& cam);
    // Advance the real-time blink clock by dt seconds.
    void tick(double dt);
    // The Esc ladder's Reader verb — ESC closes the front window.
    void cancel() { inbox.open = false; }
    // The message strip face of slot 0..3 (the categories) / 4 (the
    // Override toggle) — the WindowIcons frame 0x482800 lays over the fr5
    // base, -1 = none: a muted category shows fr 57+i (red cross), a
    // category inside its 5 s deadline shows fr 49+i (lit) on the blink's
    // lit phase; slot 4 = fr 53 (telegram) with Override off, fr 61 on.
    int strip_face(int slot) const;
    // The title drag follows the held mouse (x quantised to 4 px — the
    // wnd_drag 0x735F80 semantics). A latched bar button fires here,
    // on the release over itself (0x69B4B0's second half).
    void follow_drag(bool lmb_down, float mouse_x, float mouse_y);

    void layout(const FrameContext& fc) override;
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;

    // The outer height at chrome scale S.
    int outer_h(int S) const {
        return (reader_client_h(inbox.body_h) + 25) * S;
    }

    // The reader body's word-wrap (the 0x02 ink escapes are
    // stripped; inks, when given, receives each line's flushed ink, -1 =
    // the reader default).
    std::vector<std::string> wrap_to_width(const std::string& text, int wpx,
                                           float ts,
                                           std::vector<int>* inks = nullptr) const;

private:

    const AppContext& app_;
    UiCues& cues_;
};

// UX10-01(c) reveal toast: the sim's W1/W2 flip feed surfaces as a subtle
// plaque when a HUMAN-gang scout/arrival flips a venue known (the loop's
// reward moment used to land silently). One plaque, newest flip wins
// (rate-limited by construction); stacks under the telegram toast when both
// are live; not clickable.
class RevealToast final : public Screen {
public:
    RevealToast(const Inbox& inbox, const AppAssets& assets)
        : inbox_(inbox), assets_(assets) {}

    double t = 0.0;     // seconds left
    std::string text;   // the revealed venue

    void draw(FrameContext& fc) override;

private:
    const Inbox& inbox_;
    const AppAssets& assets_;
};

}  // namespace goc::game::ui
