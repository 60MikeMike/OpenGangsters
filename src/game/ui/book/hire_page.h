// The HOODS page (right page mode 5, draw
// 0x471AD0 / table 0x7A6770, input 0x5E7530 press + HoodsPage_Track
// 0x5E7990: the human gang's unassigned-hood pool — live tag-29 members
// with no crew leader, gang+0x13C) and the PERSONNEL hire market (mode 6,
// draw 0x473B40 / table 0x7A70F8, input 0x5E7E50 + PersonnelPage_Track
// 0x5E8140: the recruitment pool split by type 26 / 27 / 29). Four card
// slots at y = 49 + 69k (800: 59 + 86k; the authored dual records), the
// sort-key / type strips 743-753 / 743-745, the slot select 166-169, the
// selected slot's detail notepad (11 skill rows + stars, or the
// specialists' one Intelligence row) with the button column 155-159, the
// money clip (162 / 163 spinners, HOODS only), the page corner 165, the
// personnel hood tab's "Move all hoods to pool" 233 (net cmd 47) and the
// SP_Res scroll arrows 231 / 232.
//
// Documented reductions: the recode book acts on PRESS (the retail
// press-latch / release split collapses into one click; the pressed face
// shows while LMB is held over a button); the 162 / 163 spinners step
// once per click (retail auto-repeats while held, +9800); the hire-card
// value is 0x4607B0's cost (the PERSONNEL rows are the men on the
// human's +0x27C list, real persons); the 0x8D undercover badge prefix is
// not drawn (no undercover state).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "game/ui/book/book_page.h"
#include "game/ui/verb_picker.h"

namespace goc::core {
class World;
}

namespace goc::game::ui::book {

// The card slot pitch (640 / 800 records: +214 B per slot).
inline constexpr int kHpPitch6 = 69, kHpPitch8 = 86;
inline constexpr B hp_slot(const B& b, int k) {
    return {static_cast<short>(b.x6), static_cast<short>(b.y6 + kHpPitch6 * k),
            static_cast<short>(b.x8), static_cast<short>(b.y8 + kHpPitch8 * k)};
}
// Per-slot records (slot 0; the 0x7A6770 / 0x7AB460 dumps).
inline constexpr B kBHpPlate{387, 49, 480, 59};       // +6 LieutRight1 fr4
inline constexpr B kBHpSelect{382, 39, 479, 51};      // +12 LieutLeft1 fr55
inline constexpr B kBHpPortrait{383, 44, 484, 56};    // +18 64x64
inline constexpr B kBHpName{460, 58, 569, 69};        // +22 first
inline constexpr B kBHpNick{460, 73, 569, 88};        // +42 `nick'
inline constexpr B kBHpSurname{460, 89, 569, 108};    // +62 surname
inline constexpr B kBHpStar0{455, 40, 567, 52};       // +82 / +112, step 16 / 19
inline constexpr B kBHpPin{379, 40, 479, 52};         // +168 LieutLeft1 fr23
inline constexpr B kBHpPayBox{540, 70, 669, 88};      // +174 LieutLeft1 fr63
inline constexpr B kBHpDemand{545, 74, 676, 87};      // +180 $demand
inline constexpr B kBHpPay{545, 89, 676, 106};        // +200 $pay / hire cost
// Page records.
inline constexpr B kBHpStrip{324, 43, 410, 51};       // +2318 / +2368 strips
inline constexpr B kBHpCorner{578, 40, 718, 48};      // +2334 LieutLeft fr62
inline constexpr B kBHpNotepad{384, 312, 481, 386};   // +1198 LieutLeft1 fr53
inline constexpr B kBHpAllPool{349, 402, 435, 489};   // P +2468 LieutRight 125/126
// The detail rows (+1204 + 24i labels, +1468 + 60i stars; the 640 / 800
// rows are authored, not a pitch).
inline constexpr short kHpLabelY6[11] = {317, 330, 343, 356, 369, 382,
                                         395, 408, 421, 434, 447};
inline constexpr short kHpLabelY8[11] = {388, 404, 421, 436, 452, 468,
                                         485, 501, 517, 533, 549};
inline constexpr short kHpStarY6[11] = {312, 325, 338, 351, 365, 377,
                                        390, 403, 416, 429, 442};
inline constexpr short kHpStarY8[11] = {388, 404, 420, 436, 452, 468,
                                        484, 501, 517, 533, 549};
inline constexpr short kHpLabelX6 = 396, kHpLabelX8 = 494;
inline constexpr short kHpStarX6 = 496, kHpStarX8 = 615;   // step 14 / 19
// The button column x 568 / 711, rows 319 + 27i / 395 + 36i.
inline constexpr B hp_button(int row) {
    return {568, static_cast<short>(319 + 27 * row), 711,
            static_cast<short>(395 + 36 * row)};
}
inline constexpr std::size_t kHpDisabled8 = 111;   // the 800 disabled face

// Retail widget ids.
inline constexpr int kHpSackId = 155, kHpKillId = 156, kHpPromoteId = 157,
                     kHpPayId = 158, kHpTeamId = 159;
inline constexpr int kHpPayUpId = 162, kHpPayDownId = 163;
inline constexpr int kHpCloseId = 165;
inline constexpr int kHpSlotId0 = 166;   // 166..169
inline constexpr int kHpStripId0 = 743;
inline constexpr int kHpAllPoolId = 233;
inline constexpr int kHpClipId = 0x2520;   // recode: the clip's swallow zone

// The 11 skill rows / sort keys 0..10 (0x602560: person +128, +181,
// +175, +179, +173, +180, +172, +177, +178, +174, +176).
inline constexpr const char* kHpSkillNames[11] = {
    "Intelligence", "Organization", "Business",     "Firearms",
    "Fists",        "Knives",       "Arson",        "Explosives",
    "Intimidation", "Driving",      "Stealth"};
// 0x601E80: the half-star count of a skill byte (Intelligence = T[b >> 4],
// the rest T[b >> 2]; an index past the 16-entry table — a byte over 63 —
// clamps to the last entry, a recode guard for retail's stack over-read).
inline int hp_half_stars(int key, std::uint8_t b) {
    static constexpr int kT[16] = {1, 2, 2, 3, 3, 4, 4, 5,
                                   6, 7, 8, 8, 8, 9, 10, 10};
    int i = key == 0 ? b >> 4 : b >> 2;
    if (i > 15) i = 15;
    return kT[i];
}
// The skill byte of sort key `key` of a person (core::Entity's skill
// fields; skills_aux = +0xAC Arson, +0xAD Fists, +0xAE Driving, +0xB1
// Explosives, +0xB4 Knives).
template <typename P>
std::uint8_t hp_skill(const P& p, int key) {
    switch (key) {
        case 0: return p.intelligence;
        case 1: return p.organisation;
        case 2: return p.business;
        case 3: return p.firearms;
        case 4: return p.skills_aux[1];
        case 5: return p.skills_aux[4];
        case 6: return p.skills_aux[0];
        case 7: return p.skills_aux[3];
        case 8: return p.intimidation;
        case 9: return p.skills_aux[2];
        default: return p.stealth;
    }
}
// The personnel type tabs 743-745: 0 accountant (26), 1 lawyer (27), 2 hood
// (29) — the 0x602230 split by the type byte +10.
inline constexpr std::uint8_t kHpTabType[3] = {26, 27, 29};

// The list scroll arrows are piece3 BUTTON
// records — HOODS 0x7A6770 +2354 / +2368, PERSONNEL 0x7A70F8 +2384 /
// +2398 (800: 0x7ABD92 / 0x7ABDA0, 0x7AC738 / 0x7AC746): SP_Res fr7 / 8
// (up, 27x46) at 640 (584,188) / 800 (723,163) and fr10 / 11 (down) at
// (584,244) / (723,232), ids 231 / 232, no caption (help / tip 0). A state-2
// arrow is neither drawn (0x471AD0 L330-336 / 0x473B40 L147-153) nor hit
// (0x62A6C0): disabled = invisible and dead.
inline constexpr int kHireUpId = 231;
inline constexpr int kHireDownId = 232;
inline constexpr B kBHireUp{584, 188, 723, 163};
inline constexpr B kBHireDown{584, 244, 723, 232};
inline constexpr int kHireArrowW = 27, kHireArrowH = 46;
inline constexpr std::size_t kHireUpFr = 7, kHireDownFr = 10;   // +1 pressed
// One click scrolls one page of four cards (no key-repeat).
inline constexpr int kHireScrollStep = 4;
// The arrow enable rule of the fills 0x601390 (L143-153) / 0x601760
// (L156-165): up while scroll > 0; down while count - scroll > 4 (HOODS
// caps the count at its 96-entry sort lists).
inline bool hire_up_enabled(int scroll) { return scroll > 0; }
inline bool hire_down_enabled(int scroll, int count) {
    return count - scroll > 4;
}
// The release arms (0x5E7990 L88-120 HOODS / 0x5E8140 L69-84 PERSONNEL):
// up = scroll - 4 floored at 0; down = scroll + 4, and PERSONNEL clamps
// to count - 4 when that passes the end. The HOODS fill clamps instead
// (0x601390: scroll >= count steps back by 4).
inline int hire_scroll_up(int scroll) {
    return scroll - kHireScrollStep < 0 ? 0 : scroll - kHireScrollStep;
}
inline int hire_scroll_down(int scroll, int count, bool personnel) {
    const int s = scroll + kHireScrollStep;
    if (personnel && s + 4 > count) return count - 4 < 0 ? 0 : count - 4;
    return s;
}
inline int hire_fill_clamp(int scroll, int count) {
    if (scroll >= count) scroll -= kHireScrollStep;
    return scroll < 0 ? 0 : scroll;
}

// The human gang's pool hoods (live tag 29, crew_leader_index1 == 0:
// the pool gang+0x13C that 0x67ED30 unlinks from), in entity order.
std::vector<std::size_t> pool_hoods(const core::World& w);
// The HOODS list under sort key `key` (0x602560: descending by the raw
// skill byte, capped at the 96-entry lists; ties keep entity order).
std::vector<std::size_t> hoods_sorted(const core::World& w, int key);
// The PERSONNEL rows of type tab `tab`, the entity indices of the men
// on the human's +0x27C list (0x602230 walks playerGang+636), list order.
std::vector<std::size_t> personnel_rows(const core::World& w, int tab);
// The PERSONNEL card's hire cost 0x4607B0 (the quote toward the human gang).
int hp_hire_cost(const core::World& w, const core::Entity& e);
// The current page's rows (entity indices on both pages) - the page, the
// slot select and the drag registrar share it.
std::vector<std::size_t> hire_page_rows(const BookState& st,
                                        const core::World& w);
// The right pages' clip shut (0x416BF0 HOODS: a changed pay commits; 0x416C50
// PERSONNEL: no commit). HirePage::close_clip, and U13: the gang page's 'j' / 'p'
// opens (0x5E5E70 call 0x4020C2 = 0x416BF0 before opening theirs).
void hp_clip_close(const BookContext& bx);
bool hp_jailed(const core::Entity& e);
bool hp_kidnapped(const core::World& w, std::size_t ei);
// Slot k's portrait rect (the 166-169 select / drag source), window px.
inline WidgetRect hp_portrait_widget(const PageSpace& ps, int k) {
    const B b = hp_slot(kBHpPortrait, k);
    return {ps.BX(b), ps.BY(b), ps.W(64), ps.W(64)};
}
// The HOODS demote drop zone (0x5E7990 @0x5E7A43 / @0x5E7A78): mouse x
// right of the common record +238 (640 x 324, 800 x 410) — NO y bound
// (§1.4, correcting).
inline constexpr B kBHoodsDemoteX{324, 0, 410, 0};

// The shell's verbs the buttons reuse (the drag machine's confirms and
// gates live in app.cpp; empty = the direct SimCommands path).
struct HireHooks {
    std::function<void(std::size_t)> promote;          // 157 HOODS
    std::function<void(std::size_t)> assign;           // 159 HOODS
    std::function<void(int)> hire_as_lieutenant;       // 157 PERSONNEL
    std::function<void(int)> hire_as_member;           // 159 PERSONNEL
};

class HirePage {
public:
    explicit HirePage(const BookContext& bx) : bx_(bx) {}
    void set_hooks(HireHooks h) { hooks_ = std::move(h); }

    // Click precedence = the 0x5901A0 / 0x590FD0 hit order: the clip
    // spinners (HOODS, 0x58F810 pre-pass) + the clip swallow, the strip,
    // 165, the selected slot's buttons, 233, 231 / 232, the portraits
    // 166-169.
    void layout(const PageSpace& ps, WidgetList& wl) const;
    // (mx,my) = the draw pass's pointer (the pressed faces).
    void draw(const BookPaint& p, float mx = -1.0f, float my = -1.0f) const;

    // The per-frame enable ladder (0x5E7990 L19-46 / 0x5E8140): the state
    // of button `id` for the selected slot — 0 enabled, 2 disabled.
    int button_state(int id) const;

private:
    void deselect() const;
    void close_clip() const;   // 0x416BF0: commits a changed pay (HOODS)
    const BookContext& bx_;
    HireHooks hooks_;
};

}  // namespace goc::game::ui::book
