// The gang page (left mode 3): the person
// card (Team Details Panel, W-B), the squad / skills plate, the
// REPORTS column pages (the 0x4ADxxx family), the orders book (the
// category column 729-732, the job card + its option chips, the
// 736/737 issue / cancel tray) and the right-page order-VERB strip
// (743+i, ui/verb_picker.h) the map page hosts; the PRE-WEEK PLANNING rows
// (booked orders + their [X] chips + the D8 edit-on-click text) and the
// ONE widget list per pass in the click
// chain's order; the cursor pick reads the same list (the
// disagreements stay as `live = false` data, named at their sites).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "game/ui/book/book_page.h"
#include "game/ui/book/edit_line.h"

namespace goc::assets {
struct Sprite;
}
namespace goc::core {
class World;
}

namespace goc::game::ui {
struct DragPayload;
struct Inbox;
}  // namespace goc::game::ui

namespace goc::game::ui::book {

// Which verbs carry which "Special" job-card tri-state —
// the retail panel shows Public/Private on the violent-sabotage cards
// (smash/torch/bomb) and Repeat on the standing-duty cards
// (patrol/collect; guard rides the same weekly-repeat family).
bool kind_has_public_private(int k);
bool kind_has_repeat(int k);

// Widget ids: the retail ids where a record exists (the toggles 118/119,
// the category tabs 729-732, the reports tabs 719-724, the verb slots
// 743+i, the job card's Confirm / Cancel 736/737); recode ids otherwise.
inline constexpr int kTogReportsId = 118, kTogOrdersId = 119;
inline constexpr int kTeamRowId0 = 121;         // + row (121-129)
inline constexpr int kHoodBtnId0 = 108;         // + 0..4 (108-112)
inline constexpr int kSheetBackId = 107;        // 'k': the hood sheet back to the list
inline constexpr int kRepTabId0 = 719;
inline constexpr int kCatTabId0 = 729;
inline constexpr int kTrayIssueId = 736, kTrayCancelId = 737;
inline constexpr int kVerbSlotId0 = 743;
inline constexpr int kCardBtnId0 = 0x2400;      // + 0..4
inline constexpr int kJcEditId = 0x2410, kJcPrevId = 0x2411, kJcNextId = 0x2412;
inline constexpr int kJcPrioId = 0x2430, kJcSpecId = 0x2431,
                     kJcWaitId = 0x2432, kJcMenId = 0x2433;
inline constexpr int kRepPrevId = 223, kRepNextId = 224, kRepEditId = 225, kRepCloseId = 229;
inline constexpr int kRepToldPrevId = 226, kRepToldNextId = 227, kRepRetryId = 228;
inline constexpr int kRepStripId0 = 0x2440;     // retail 743-746, right-page strip
inline constexpr int kTeamNameId = 0x2450;      // UI-TEAMNAME: the team-name line
// U9: Adjust Protection's level buttons (the card table +5092 records +638 /
// +652, ids 197 / 198, tips 141 / 140; 0x5B1600 L156-L230).
inline constexpr int kJcLevelDownId = 197, kJcLevelUpId = 198;
// UI-PAYCLIP (U11.3): the money clip's spinners, right-page-common records +22 /
// +36 (ids 160 / 161, tips 143 / 144; 0x5E6C20 L371-L390).
inline constexpr int kPayClipUpId = 160, kPayClipDownId = 161;
// U13: the hood sheet clip's spinners, records +140 / +154 (ids 162 / 163, the same
// tips; 0x5E6C20 L383-L398, live while the hood row's clip byte is up).
inline constexpr int kHoodClipUpId = 162, kHoodClipDownId = 163;

// U9 (.2): the level caption 0x5B7250 / 0x5B1600 print on the card's
// fourth line for +12604 = 0..4.
const char* prot_level_caption(int level);
// U9.3: Recruit's type strip (right-page-common record +698, ids 754-756 =
// classes 26 / 27 / 29) and the card's second line for a class (0x5BB570:
// "Recruit an accountant" / "Recruit a lawyer" / "Recruit a hood"; "Recruit"
// for none).
inline constexpr int kRecruitTypeId0 = 754;
// U9.1: the Set Up type picker's plate (retail hit 9: it eats the click).
inline constexpr int kSetupBackId = 0x2460;
inline constexpr int kRecruitClassOf[3] = {26, 27, 29};
const char* recruit_class_caption(int cls);

// The shell-owned state the page reads (held by reference).
struct GangShell {
    const DragPayload& drag;   // the drag machine (lifted rows)
};
// The shell's services the page calls back into.
struct GangHooks {
    // The card's demote button rides the drag verbs.
    std::function<void(std::size_t)> demote_lieutenant;
    std::function<void(std::size_t)> demote_member;
    // The composed portrait for an entity (the book's face cache).
    std::function<const assets::Sprite*(std::size_t)> portrait;
    // The retained message log the REPORTS pages read.
    const Inbox* inbox = nullptr;
    // The hood sheet's Promote button rides the drag verb (0x5EDB40).
    std::function<void(std::size_t)> promote_member;
};

// Re-derive the job card's crew cap (+11824) as 0x5B6900 does:
// the selected lieutenant's team count + 1, held to the pending kind's max
// manpower (0x5B6AE0). Run where retail runs 0x5B6900: a card open, a team
// row or a roster tab pressed with a card up, the Edit Order re-open.
void card_crew_cap(BookState& st, const core::World& w);

// 0x5FF5E0 L656: does report tab t (0..5) have anything to show?
bool gang_report_enabled(const BookContext& bx, const Inbox* inbox, int tab);

// UI-TEAMNAME (U8.4). The line's characters: the record's count (gang
// +132, third word: 17 on the 640 rung, 19 on the 800 one).
std::size_t team_line_max(bool hi_rung);
// The lieutenant the gang card shows (a live tag 28 on the gang page), else SIZE_MAX.
std::size_t team_line_subject(const BookState& st, const core::World& w);
// Run every frame: when the card's lieutenant changes (a roster-tab switch, the
// page left, the book shut) the line held commits (0x687030, SimCommands::
// set_team_name) and refills from the new one (0x687170).
// (UI-TEAMNAME-B): the refill is 0x5FB5F0's set text, which copies at
// most the line's capacity (team_line_max of the rung, `hi_rung`), so a longer
// +352 name shows cut and commits cut when the card is left (0x687030 reads the
// control's text back).
void team_line_sync(const BookContext& bx, bool hi_rung = false);
// Typed text, Backspace, Return (gives the keyboard back, 0x5FAAF0 L43-47).
// Typed characters pass 0x5FB7A0's charset (edit_char_ok) first.
void team_line_type(const BookContext& bx, const std::string& text, bool hi_rung);
void team_line_backspace(const BookContext& bx);
// UI-TEAMNAME-B: the caret keys of 0x5FAAF0 - 0x83 Left (one back while
// > 0), 0x84 Right (one on while short of the text and the capacity), 0x80
// Home, 0x85 End - and 0x89 Delete (0x5FB400, the character at the caret).
// Typing inserts at the caret (0x5FB110), Backspace takes the one before it
// (0x5FB280). Every key restarts the blink shown for 500 ms.
// The keys are the shared edit control's (edit_line.h); Delete arrives
// as platform::Key::Delete.
using TeamKey = EditKey;
void team_line_key(const BookContext& bx, TeamKey k, bool hi_rung);
// The press on the line (0x5FAAF0 L90-125): the keyboard, and the caret at the
// first column whose left edge is at or past the press (the start x of each
// character of the space-padded line, in the line's font), held to the text's
// length. `rel_x` < 0 (a press with no pointer: the dumps pass, a scripted
// press) leaves the caret at the end (recode).
void team_line_focus(const BookContext& bx, float rel_x, float scale, bool hi_rung);
// The caret's x offset from the line's origin (0x5FA7B0: column x - 2, 0 at
// column 0) at `scale`.
int team_caret_x(const BookContext& bx, float scale);
// A new store (a load, a restore): the line lets go without a commit.
inline void team_line_drop(BookState& st) {
    st.team_ent = SIZE_MAX;
    st.team_focus = false;
    st.team_text.clear();
    st.team_caret = 0;
}
inline bool team_line_has_keyboard(const BookState& st) {
    return st.team_focus && st.team_ent != SIZE_MAX;
}

// UI-PAYCLIP (U11.3.3). The card's man (the roster selection on the
// gang page), else SIZE_MAX.
std::size_t pay_clip_subject(const BookState& st, const core::World& w);
// 'j' (106, 0x5E5E70): its clip open closes (and commits); else the hood clip closes
// (0x416B20(1), a commit) and this one opens on `ent` with his wage (0x417E40(1)).
void pay_clip_toggle(const BookContext& bx, std::size_t ent);
// U13: the hood sheet's hood (the selected team row while its sheet is up), else
// SIZE_MAX.
std::size_t hood_clip_subject(const BookState& st, const core::World& w);
// U13, 'p' (112, 0x5E5E70 L392-L404): the hood clip open closes (0x416B20(1)); else
// the card clip closes (0x416A70(1)) and the hood clip opens on `ent` (0x417EB0(1)).
void hood_clip_toggle(const BookContext& bx, std::size_t ent);
// Close the clip, committing the staged figure as the man's wage (0x416A70(1) ->
// 0x67FC90 -> 0x40355D). No-op when shut.
void pay_clip_close(const BookContext& bx);
// Run every frame: the clip closes (commits) when its man stops being the card's
// man (the hood clip: the sheet's hood), the page is left or the book shut
// (0x416A70(1) / 0x416B20(1)'s callers: the roster-tab select 0x5EE200, the sheet's
// back 0x417780(1), the other pages' handlers, the drags).
void pay_clip_sync(const BookContext& bx);
// A new store (a load, a restore): the clip lets go without a commit.
inline void pay_clip_drop(BookState& st) {
    st.pay_clip_ent = SIZE_MAX;
    st.pay_clip_hood = false;
}

class GangPage {
public:
    const Inbox* inbox() const { return hooks_.inbox; }

public:
    GangPage(const BookContext& bx, const GangShell& sh) : bx_(bx), sh_(sh) {}

    void set_hooks(GangHooks h) { hooks_ = std::move(h); }

    void layout(const PageSpace& ps, WidgetList& wl) const;
    // U15: the click chain's layout with the press point (the team-name line
    // puts its caret at the pressed column, 0x5FAAF0 L90-125).
    void layout(const PageSpace& ps, WidgetList& wl, float x, float y) const {
        (void)y;
        press_x_ = x;
        layout(ps, wl);
        press_x_ = -1.0f;
    }
    // The right-click verbs (the MEN spinner's decrement; the Pay buttons' -$5 steps
    // went to the money clips, U11.3 / U13); true = consumed.
    bool right_click(const PageSpace& ps, float x, float y) const;

    // The left page; the right-page verb strip (the map page hosts it).
    void draw(const BookPaint& p, float mx, float my) const;
    void draw_verbs(const BookPaint& p, float mx, float my) const;

private:
    // The sack / kill confirm for a team member (ids 109 / 110; 0x67CAA0 /
    // 0x67CED0 dialog flow).
    void confirm_fire(std::size_t ent, bool kill) const;
    // The hood whose sheet is up (SIZE_MAX none).
    std::size_t hood_sheet() const;

    const BookContext& bx_;
    GangShell sh_;
    GangHooks hooks_;
    mutable float press_x_ = -1.0f;   // U15: the layout's press x (-1 none)
};

}  // namespace goc::game::ui::book
