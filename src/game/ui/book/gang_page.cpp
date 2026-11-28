#include "game/ui/book/gang_page.h"
#include "game/ui/book/hire_page.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/spr_font.h"
#include "game/ui/area_band.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/hud_style.h"
#include "game/ui/msg_reader.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

// Skill rows (gang page §4.2 label order).
static const char* kSkillNames[11] = {
    "Intelligence", "Organization", "Business", "Firearms", "Fists",
    "Knives", "Arson", "Explosives", "Intimidation", "Driving", "Stealth"};

bool kind_has_public_private(int k) {
    using OK = core::OrderKind;
    return k == static_cast<int>(OK::SmashUpBusiness) ||
           k == static_cast<int>(OK::TorchBusiness) ||
           k == static_cast<int>(OK::BombBusiness);
}
bool kind_has_repeat(int k) {
    using OK = core::OrderKind;
    return k == static_cast<int>(OK::Patrol) ||
           k == static_cast<int>(OK::CollectProtection) ||
           k == static_cast<int>(OK::GuardLocation) ||
           k == static_cast<int>(OK::GuardPosition);
}

// The card button's hit rect = its drawn per-rung berth (the draw's
// (BX, BY) of ui::kBCardBtn at the 26x25 face size).
static WidgetRect card_btn_rect(const PageSpace& ps, int cb) {
    const ui::B& bb = ui::kBCardBtn[cb];
    return {ps.BX(bb), ps.BY(bb), ps.W(26), ps.W(25)};
}

// A job-card button's hit rect = its drawn berth at its frame's size.
static WidgetRect jc_rect(const AppAssets& a, const PageSpace& ps, const ui::B& b,
                          std::size_t fr) {
    const auto& bank = book_bank(a, ps.hi, a.mg_os);
    int w = ps.W(27), h = ps.W(27);
    if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
        const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
        w = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
        h = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
    }
    return {ps.BX(b), ps.BY(b), w, h};
}

// U9 (.2): the card table +5092 (0x7A7F58 / 0x7ACC48) records that
// the right-page pass 0x471280 L125-L145 draws while the level (+12600) or a
// cost (+12609) is up: the plate +506 (LieutLeft fr97), the level buttons +638
// / +652 (LieutLeft piece3 111-113 / 114-116, on the 800 rung 117-119 /
// 120-122), the level face +624 (LieutLeft1 pieceN 79 + level, 800: 80 +
// level), the cost box +540 / +544 (LieutLeft1 $-digits from fr5) and the
// treasury box +568 / +572 (LawyerRight1 $-digits from fr1).
static constexpr ui::B kJcPlate{475, 344, 595, 430};
static constexpr ui::B kJcLvlDown{475, 403, 595, 504};
static constexpr ui::B kJcLvlUp{583, 403, 732, 504};
static constexpr ui::B kJcLvlFace{496, 403, 620, 504};
static constexpr ui::B kJcCostBox{498, 404, 623, 506};
static constexpr ui::B kJcCashBox{498, 432, 624, 540};
// UI-PAYCLIP (U11.3): the money clip, right-page-common table +5064 (0x7A6310 /
// 0x7AB000) records drawn by the right-page pass 0x471280 L101-L116 while the
// man's record +373 is set: the plate +16 (LieutLeft fr97), the spinners +22 /
// +36 (LieutLeft piece3 31 / 32 / 113 and 33 / 34 / 116; the 800 rung's third
// frames 119 / 122; states +5213 / +5214), the staged wage +50 / +5060+1814 /
// +58 (LieutLeft1 $-digits from fr5), the treasury plate +72 (LawyerRight1 fr0)
// and its digits +78 / +82 / +86 (LawyerRight1 from fr1).
static constexpr ui::B kClipPlate{342, 344, 428, 430};
static constexpr ui::B kClipUp{342, 403, 428, 504};
static constexpr ui::B kClipDown{450, 403, 565, 504};
static constexpr ui::B kClipWageBox{365, 404, 456, 506};
static constexpr ui::B kClipCashPlate{361, 377, 445, 473};
static constexpr ui::B kClipCashBox{365, 432, 457, 540};
static std::size_t clip_btn_fr(const PageSpace& ps, bool up, int state) {
    if (state >= 2) return static_cast<std::size_t>(up ? (ps.hi ? 119 : 113) : (ps.hi ? 122 : 116));
    return static_cast<std::size_t>((up ? 31 : 33) + state);
}
static std::size_t lvl_btn_fr(const PageSpace& ps, bool up, int state) {
    return static_cast<std::size_t>((ps.hi ? (up ? 120 : 117) : (up ? 114 : 111)) + state);
}
// A piece's hit rect: its frame at the record plus the frame's hot spot
// (retail paints every piece that way, 0x629820 -> 0x6A0820).
static WidgetRect piece_rect(const AppAssets& a, const PageSpace& ps,
                             const std::optional<assets::SpriteBank>& lo, const ui::B& b,
                             std::size_t fr) {
    int w = ps.W(24), h = ps.W(24), hx = 0, hy = 0;
    const auto& bank = book_bank(a, ps.hi, lo);
    if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
        const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
        w = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
        h = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
        hx = static_cast<int>(static_cast<float>((*bank)[fr].hotspot_x) * sc);
        hy = static_cast<int>(static_cast<float>((*bank)[fr].hotspot_y) * sc);
    }
    return {ps.BX(b) + hx, ps.BY(b) + hy, w, h};
}
static WidgetRect ll_rect(const AppAssets& a, const PageSpace& ps, const ui::B& b,
                          std::size_t fr) {
    return piece_rect(a, ps, a.mg_ll, b, fr);
}

// U9.1: Set Up Business's type picker, the Clipboard table +5088 records
// 0x473A70 draws: plates +0 / +6 (ClipB 244 / 254, the Clipboard's own
// backdrop and list plate), the tab strip +444 (640 (48,258) / 800 (51,323),
// offsTab 5: x +3 / +1, y 4 + 26i / 3 + 32i; ClipB base 229, lit 230+i, cover
// 235+i, ids 792-796), the arrows +474 / +488 (ClipB 240 / 242 and 241 / 243,
// ids 174 / 175) and the rows +514 + 20i ((102,291) 168x16 / (124,364) 196x21,
// inks 87 / 181 hover / 3 selected, ids 176-186).
static constexpr ui::B kSetupStrip{48, 258, 51, 323};
static constexpr ui::B kSetupUp{308, 416, 367, 381};
static constexpr ui::B kSetupDown{308, 446, 367, 430};
static ui::B setup_tab_b(int i) {
    return {static_cast<short>(kSetupStrip.x6 + 3), static_cast<short>(kSetupStrip.y6 + 4 + 26 * i),
            static_cast<short>(kSetupStrip.x8 + 1), static_cast<short>(kSetupStrip.y8 + 3 + 32 * i)};
}
static ui::B setup_row_b(int i) {
    return {102, static_cast<short>(291 + 17 * i), 124, static_cast<short>(364 + 21 * i)};
}
static WidgetRect setup_row_rect(const PageSpace& ps, int i) {
    const ui::B b = setup_row_b(i);
    return {ps.BX(b), ps.BY(b), static_cast<int>((ps.hi ? 196.0f : 168.0f) * ps.s),
            static_cast<int>((ps.hi ? 21.0f : 16.0f) * ps.s)};
}
// The Set Up card is ready to confirm: a type and a site it accepts (retail's
// +11705 is 2 while +12621 / +12640 hold, 0x5B82F0 L44-L56 / L96-L106).
static bool setup_ready(const BookState& st, const core::World& w) {
    return st.setup.kind >= 0 && st.target_staged &&
           setup_site_ok(w, st.setup, st.target_fc, st.target_fr, human_gang_idx(w));
}

// U9.3: Recruit's type strip, right-page-common record +698 (table +5064):
// 640 (329,233) / 800 (410,290), offsTab 9 (x +20 / +23; y 101, 135, 169 /
// 111, 154, 197), LieutRight base 114, lit 115+i, cover 118+i (0x471280
// L66-L82 draws it while the card is up on page 0xB, the class's item lit).
static constexpr ui::B kRecStrip{329, 233, 410, 290};
static constexpr ui::B kRecItem[3] = {
    {349, 334, 433, 401}, {349, 368, 433, 444}, {349, 402, 433, 487}};
static WidgetRect rec_item_rect(const PageSpace& ps, int i) {
    const ui::B& b = kRecItem[i];
    return {ps.BX(b), ps.BY(b), ps.W(34), ps.W(34)};
}

const char* recruit_class_caption(int cls) {
    switch (cls) {
        case 26: return "Recruit an accountant";
        case 27: return "Recruit a lawyer";
        case 29: return "Recruit a hood";
        default: return "Recruit";
    }
}

const char* prot_level_caption(int level) {
    switch (level) {
        case 0: return "Level: Zero";
        case 1: return "Level: Low";
        case 2: return "Level: Normal";
        case 3: return "Level: High";
        case 4: return "Level: Very high";
        default: return "";
    }
}

// The selected card's team, the rows of 0x5FF5E0 L371 (at most nine).
static std::vector<std::size_t> team_members(const core::World& w, std::size_t leader) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < ui::kTeamRows; ++i)
        if (all[i].kind == core::EntityKind::Person && all[i].alive && i != leader &&
            all[i].crew_leader_index1 == static_cast<std::uint32_t>(leader) + 1)
            out.push_back(i);
    return out;
}
static WidgetRect team_row_rect(const PageSpace& ps, int i) {
    const int pitch = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
    const int x = ps.hi ? ui::kBTeamRow0.x8 : ui::kBTeamRow0.x6;
    const int y = (ps.hi ? ui::kBTeamRow0.y8 : ui::kBTeamRow0.y6) + i * pitch;
    const float sc = ps.s;
    return {ps.ox + static_cast<int>(static_cast<float>(x) * sc),
            ps.oy + static_cast<int>(static_cast<float>(y) * sc),
            static_cast<int>(static_cast<float>(ps.hi ? ui::kTeamRowW8 : ui::kTeamRowW6) * sc),
            static_cast<int>(static_cast<float>(pitch) * sc)};
}
// `who` while he is a live member of `leader`'s team, else SIZE_MAX.
static std::size_t on_team(const core::World& w, std::size_t leader,
                           std::size_t who) {
    if (who == SIZE_MAX) return SIZE_MAX;
    const std::vector<std::size_t> team = team_members(w, leader);
    return std::find(team.begin(), team.end(), who) != team.end() ? who
                                                                  : SIZE_MAX;
}
// 0x5B6900 (card mode 1, the lieutenant's card) sets
// +11824 = the roster record's team count (+356, the rows of his team list,
// at most nine) + 1, then lowers it to 0x5B6AE0's value for the card's kind:
// the Crime.xtx row's max manpower (game+0x16F8 + 32 * row + 8). The
// recode reads that column through World::order_crew_range's hi.
void card_crew_cap(BookState& st, const core::World& w) {
    if (st.roster.empty() || st.order_pending < 0) return;
    const std::size_t lead = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    int cap = static_cast<int>(team_members(w, lead).size()) + 1;
    int lo = 1, hi = 4;
    w.order_crew_range(static_cast<core::OrderKind>(st.order_pending), &lo, &hi);
    if (hi < cap) cap = hi;
    st.opt_crew_cap = cap;
}
// The job card's preferred person (0x5B6900) while he is a
// live member of the card leader's team; SIZE_MAX = the leader takes the card.
static std::size_t card_pref(const BookState& st, const core::World& w,
                             std::size_t leader) {
    return on_team(w, leader, st.order_pref);
}
// The booked cards of a tab: its own and its team's (a preferred hood's card).
static bool plan_entry_is_team(const core::World& w, const core::CapturedOrder& c,
                               std::size_t leader) {
    if (c.unit_index1 == static_cast<std::uint32_t>(leader) + 1) return true;
    const auto& all = w.entities().all();
    const std::size_t u = c.unit_index1 > 0 ? c.unit_index1 - 1 : all.size();
    return u < all.size() &&
           all[u].crew_leader_index1 == static_cast<std::uint32_t>(leader) + 1;
}

// The gang block of the click chain, in its precedence order: the five card
// buttons, the orders-mode
// category tabs / verb slots / job-card chips / issue-cancel tray, the
// ORDERS / REPORTS toggles, the reports column tabs + the prisoners chips.
// ---- the Reports card, the retail "rolodex" (0x46FD00 L183-249, rec
// +426 of the lawyer table: LawyerLeft1 fr0). Every report but Recruit shows ONE
// record on it, paged by 223 / 224; the notepad and the team rows are hidden
// (0x417FB0). 0x473A70 (ClipB fr244 + fr254 + strip fr229) is Set Up Business's
// type picker, not a report plate, and rows at (102,291) were its rows.
namespace {
constexpr ui::B kRepPlate{36, 255, 43, 322};
constexpr ui::B kRepPrev{258, 320, 312, 392};      // 223, LawyerLeft 26/27/44
constexpr ui::B kRepNext{258, 358, 312, 451};      // 224, 24/25/43
constexpr ui::B kRepEdit{52, 325, 63, 405};        // 225, 28/29/30
constexpr ui::B kRepRetry{51, 255, 64, 323};       // 228, 37/38/39
constexpr ui::B kRepClose{229, 323, 282, 405};     // 229, 40/41/42
constexpr ui::B kRepPortrait{54, 258, 65, 325};    // +1236
constexpr ui::B kRepFrame{52, 256, 61, 321};       // +1240, LieutLeft1 fr23
constexpr ui::B kRepRowA[5] = {{64, 272, 84, 339}, {64, 286, 84, 357}, {64, 300, 84, 374},
                               {64, 314, 84, 391}, {64, 328, 84, 409}};
constexpr ui::B kRepRowB[4] = {{121, 272, 148, 337}, {121, 286, 148, 355},
                               {121, 300, 148, 372}, {121, 314, 148, 389}};
// The card over the Prisoners rolodex and the 743 reveal (0x46FD00
// L220-247, 0x4AF170; records 0x7A81F8 / 0x7ACEE8).
constexpr ui::B kRepTold{45, 169, 56, 217};          // +1102 LawyerLeft1 fr17
constexpr ui::B kRepToldPrev{234, 169, 294, 217};    // +1108, 226, 31/32/33
constexpr ui::B kRepToldNext{234, 214, 294, 274};    // +1122, 227, 34/35/36
constexpr ui::B kRepToldPortrait{48, 179, 58, 217};  // +1246
constexpr ui::B kRepToldName[3] = {{114, 187, 148, 234}, {114, 200, 148, 250},
                                   {114, 213, 148, 266}};   // +1256 ..
constexpr ui::B kRepToldPlace{59, 187, 76, 236};     // +1136
// The right-page strips: t+5064+238 (deaths, gang tabs) and +270 (the prisoner's
// actions), both at (324,43) / (410,51), tab-3 offsets, ids 743-746.
constexpr ui::B kRepStrip{324, 43, 410, 51};
constexpr ui::B kRepStripItem[4] = {{350, 49, 437, 60}, {350, 83, 437, 103},
                                    {350, 117, 437, 146}, {350, 151, 437, 189}};

struct ReportCard {
    int count = 0;
    int idx = 0;
    std::size_t person = SIZE_MAX;   // rows B with a portrait, else rows A
    std::array<std::string, 5> rows;
    int fc = -1, fr = -1;            // the map location
    std::size_t plan_entry = SIZE_MAX;
    std::size_t abduction = SIZE_MAX;
    std::size_t result = SIZE_MAX;   // result_log index (Last Week's Orders)
    bool deserted = false;
    // The Interrogate card, when read (+17989): one person, or one place's name.
    bool told = false;
    std::size_t told_person = SIZE_MAX;
    std::array<std::string, 3> told_rows;
    int told_cursor = 0, told_count = 0;
};

std::string first_last(const WorldQueries& wq, const core::World& w, std::uint32_t idx1) {
    std::string a, b;
    const auto& all = w.entities().all();
    if (idx1 == 0 || idx1 > all.size() || !wq.person_ident(all[idx1 - 1], a, b)) return {};
    return b.empty() ? a : a + " " + b;
}

std::vector<std::size_t> report_deaths(const core::World& w, int gang_tab) {
    // 0x4AD030 lists a gang's dead and deserted (+18008 by colour; a person still in
    // life state 0 is a deserter: 0x460300 L201-206 logs him at the leave-gang). Reduction:
    // the recode has no per-week list here (0x437D70 empties retail's at each
    // rollover), so this is everyone known since the city began.
    std::vector<std::size_t> out;
    const int h = human_gang_idx(w);
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const core::Entity& e = all[i];
        if (e.kind != core::EntityKind::Person || e.raw_tag < 26 || e.raw_tag > 31) continue;
        const bool deserter = e.alive && e.gang < 0 && e.deserted_gang >= 0;
        if (!deserter && (e.alive || e.gang < 0)) continue;
        const int g = deserter ? e.deserted_gang : e.gang;
        if (w.gangs()[static_cast<std::size_t>(g)].colour_index != gang_tab) continue;
        if (e.identity_known_to(h) || (deserter && g == h)) out.push_back(i);
    }
    return out;
}

// The type-2 event nodes of one gang's colour (0x4AD0C0's +18056, the strip's tabs).
std::vector<std::size_t> report_seen(const core::World& w, int gang_tab) {
    std::vector<std::size_t> out;
    const auto& log = w.orders().seen_rival_log();
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < log.size(); ++i) {
        const std::uint32_t s1 = log[i].seen_index1;
        if (s1 == 0 || s1 > all.size() || all[s1 - 1].gang < 0) continue;
        if (w.gangs()[static_cast<std::size_t>(all[s1 - 1].gang)].colour_index == gang_tab)
            out.push_back(i);
    }
    return out;
}

// The retry gate (0x4AF490): not a completed order, a target that still stands (+24,
// +0x24 & 0x38000000), a selected tab, an order the book can issue. Kinds 7, 18, and 19
// with no target need the node's person list (+18004 = 0x403242, set by 0x4ADB50): retail
// marks the retry's area from where those persons are. The recode's sweep reporters file
// no 5 / 11 lists ('s reduction), so those kinds stay grey here. Nothing limits
// repeats: 0x4AF560 clears the done bit on its copy, not on the node. Returns the verb, or
// null.
const ui::BookVerb* retry_verb(const BookState& st, const core::World& w, const core::OrderResult& r,
                               int* cat_out) {
    if (r.code == core::kResultCompleted || st.roster_sel < 0 ||
        static_cast<std::size_t>(st.roster_sel) >= st.roster.size())
        return nullptr;
    const auto& all = w.entities().all();
    if (r.target_index1 != 0 && (r.target_index1 > all.size() || !all[r.target_index1 - 1].alive))
        return nullptr;
    const auto rk = static_cast<std::uint8_t>(r.kind);
    if ((rk == 7 || rk == 18 || (rk == 19 && r.target_index1 == 0)) && r.names_index1.empty())
        return nullptr;
    for (int c = 0; c < 4; ++c)
        for (int i = 0; i < ui::kVerbCats[c].count; ++i)
            if (ui::kVerbCats[c].verbs[i].kind == static_cast<std::uint8_t>(r.kind)) {
                if (cat_out) *cat_out = c;
                return &ui::kVerbCats[c].verbs[i];
            }
    return nullptr;
}

std::vector<std::size_t> report_prisoners(const core::World& w) {
    std::vector<std::size_t> out;
    const int h = human_gang_idx(w);
    const auto& all = w.entities().all();
    const auto& abs = w.orders().abductions();
    for (std::size_t i = 0; i < abs.size(); ++i) {
        const auto& ab = abs[i];
        if (ab.captor_index1 == 0 || ab.captor_index1 > all.size()) continue;
        if (h < 0 || all[ab.captor_index1 - 1].gang != h) continue;
        if (ab.captive_index1 == 0 || ab.captive_index1 > all.size()) continue;
        out.push_back(i);
    }
    return out;
}

// 0x4AE3A0: all four up; a record that has talked greys Assault, an open card
// greys Interrogate, a closed record greys the lot.
std::array<bool, 4> prisoner_buttons(const core::Abduction& ab) {
    std::array<bool, 4> on{true, true, true, true};
    if (ab.talked) on[1] = false;
    if (ab.read) on[0] = false;
    if (ab.status != 0) on.fill(false);
    return on;
}

ReportCard report_card(const BookContext& bx) {
    const BookState& st = bx.st;
    const core::World& w = bx.app.world;
    const WorldQueries& wq = bx.wq;
    ReportCard c;
    const int h = human_gang_idx(w);
    if (h < 0) return c;
    const auto clamp_idx = [&] {
        c.idx = std::clamp(st.report_idx, 0, std::max(0, c.count - 1));
    };
    const auto person_rows = [&](std::size_t i, const char* status) {
        std::string first, nick, sur;
        c.person = i;
        const core::Entity& e = w.entities().all()[i];
        wq.person_triple(e, first, nick, sur);
        c.rows[0] = first;
        if (!nick.empty()) c.rows[1] = "\"" + nick + "\"";
        c.rows[2] = sur;
        c.rows[3] = status;
        if (e.on_map()) {
            c.fc = e.fine_col;
            c.fr = e.fine_row;
        }
    };
    if (st.report_tab == 0) {    // 0x4AD920 / 0x6C8710
        if (!w.planning()) return c;
        const auto& es = w.week_plan(static_cast<std::size_t>(h)).entries;
        c.count = static_cast<int>(es.size());
        clamp_idx();
        if (c.count == 0) return c;
        const core::CapturedOrder& ce = es[static_cast<std::size_t>(c.idx)];
        c.plan_entry = static_cast<std::size_t>(c.idx);
        c.rows[0] = first_last(wq, w, ce.unit_index1);
        c.rows[1] = std::string("Order: ") + core::order_name(ce.order.kind);
        if (ce.order.target_index1 > 0)
            c.rows[2] = first_last(wq, w, ce.order.target_index1);
        else if (ce.order.dest_col != 0xFFFF)
            c.rows[2] = wq.place_label(ce.order.dest_col, ce.order.dest_row);
        if (ce.order.money > 0) c.rows[3] = "Cost " + format_money(ce.order.money);
        if (ce.order.dest_col != 0xFFFF) {
            c.fc = ce.order.dest_col;
            c.fr = ce.order.dest_row;
        }
    } else if (st.report_tab == 1) {   // 0x4ACFF0 / 0x4ADB50
        std::vector<std::size_t> rs;
        const auto& rlog = w.orders().result_log();
        for (std::size_t i = 0; i < rlog.size(); ++i)
            if (rlog[i].gang == h) rs.push_back(i);
        c.count = static_cast<int>(rs.size());
        clamp_idx();
        if (c.count == 0) return c;
        c.result = rs[static_cast<std::size_t>(c.idx)];
        const core::OrderResult& r = rlog[c.result];
        c.rows[0] = first_last(wq, w, r.reporter_index1);
        c.rows[1] = std::string("Order: ") + core::order_name(r.kind);
        if (r.dest_col != 0xFFFF) {
            c.rows[2] = wq.place_label(r.dest_col, r.dest_row);
            c.fc = r.dest_col;
            c.fr = r.dest_row;
        }
        const auto name1 = [&](std::uint32_t i1) { return first_last(wq, w, i1); };
        c.rows[4] = core::format_order_result(r, bx.app.assets.last_week_report, name1);
    } else if (st.report_tab == 2) {   // 0x4AD030 / 0x4ADD10
        const auto d = report_deaths(w, st.report_gang);
        c.count = static_cast<int>(d.size());
        clamp_idx();
        if (c.count) {
            const std::size_t di = d[static_cast<std::size_t>(c.idx)];
            c.deserted = w.entities().all()[di].alive;
            person_rows(di, c.deserted ? "(DESERTED)" : "(DEAD)");   // 0x4ADD10 L79-82
        }
    } else if (st.report_tab == 3) {   // 0x4AD0C0 / 0x4ADFD0
        // Who was seen, and where (0x4386E0 from the street look: {looker id, the
        // seen person's cell, his id}; 0x4ADFD0's no-order arm). A sighting with an order
        // copy (0x4C9A60 case 20) takes the other arm, L57-77: his names and portrait on the
        // upper card (+1256.., +18048) and the order sheet on the rolodex (0x6C8710).
        const auto seen = report_seen(w, st.report_gang);
        c.count = static_cast<int>(seen.size());
        clamp_idx();
        if (c.count) {
            const core::SeenRival& sr =
                w.orders().seen_rival_log()[seen[static_cast<std::size_t>(c.idx)]];
            if (sr.has_order) {
                std::string first, nick, sur;
                wq.person_triple(w.entities().all()[sr.seen_index1 - 1], first, nick, sur);
                c.told = true;
                c.told_person = sr.seen_index1 - 1;
                c.told_rows[0] = first;
                if (!nick.empty()) c.told_rows[1] = "\"" + nick + "\"";
                c.told_rows[2] = sur;
                c.told_count = 1;
                c.rows[0] = first_last(wq, w, sr.seen_index1);
                c.rows[1] = std::string("Order: ") + core::order_name(sr.kind);
                if (sr.target_index1 > 0)
                    c.rows[2] = first_last(wq, w, sr.target_index1);
                else if (sr.dest_col != 0xFFFF)
                    c.rows[2] = wq.place_label(sr.dest_col, sr.dest_row);
                if (sr.money > 0) c.rows[3] = "Cost " + format_money(sr.money);
                c.fc = sr.dest_col != 0xFFFF ? sr.dest_col : sr.col;
                c.fr = sr.dest_col != 0xFFFF ? sr.dest_row : sr.row;
            } else {
                person_rows(sr.seen_index1 - 1, "");
                c.fc = sr.col;
                c.fr = sr.row;
            }
        }
    } else if (st.report_tab == 4) {   // 0x4AD150 / 0x4AE3A0
        const auto pr = report_prisoners(w);
        c.count = static_cast<int>(pr.size());
        clamp_idx();
        if (c.count) {
            const std::size_t ai = pr[static_cast<std::size_t>(c.idx)];
            const auto& ab = w.orders().abductions()[ai];
            c.abduction = ai;
            person_rows(ab.captive_index1 - 1,
                        ab.status == 2 ? "(Killed)" : ab.status == 1 ? "(Released)" : "");
            // 743's card (0x4AFAD0, 0x4AF170): persons, then cells.
            if (ab.read) {
                const int np = static_cast<int>(ab.told_persons.size());
                c.told_count = np + static_cast<int>(ab.told_cells.size());
                if (c.told_count > 0) {
                    c.told = true;
                    c.told_cursor = std::clamp(ab.read_cursor, 0, c.told_count - 1);
                    if (c.told_cursor < np) {
                        const std::uint32_t t1 = ab.told_persons[static_cast<std::size_t>(c.told_cursor)];
                        c.told_person = t1 - 1;
                        std::string first, nick, sur;
                        wq.person_triple(w.entities().all()[c.told_person], first, nick, sur);
                        c.told_rows[0] = first;
                        if (!nick.empty()) c.told_rows[1] = "\"" + nick + "\"";
                        c.told_rows[2] = sur;
                    } else {
                        const auto& cell = ab.told_cells[static_cast<std::size_t>(c.told_cursor - np)];
                        c.told_rows[0] = wq.place_label(cell.first, cell.second);
                        c.fc = cell.first;
                        c.fr = cell.second;
                    }
                }
            }
        }
    }
    return c;
}
}  // namespace

// 0x5FF5E0 L656: a report with nothing to show greys its tab. Recruit stays.
bool gang_report_enabled(const BookContext& bx, const Inbox* /*inbox*/, int tab) {
    if (tab == 5) return true;
    const core::World& w = bx.app.world;
    const int h = human_gang_idx(w);
    if (h < 0) return false;
    if (tab == 0) return w.planning() && !w.week_plan(static_cast<std::size_t>(h)).entries.empty();
    if (tab == 1) {
        for (const core::OrderResult& r : w.orders().result_log())
            if (r.gang == h) return true;
        return false;
    }
    if (tab == 2) {
        for (int k = 0; k < 4; ++k)
            if (!report_deaths(w, k).empty()) return true;
        return false;
    }
    if (tab == 3) {
        for (int k = 0; k < 4; ++k)
            if (!report_seen(w, k).empty()) return true;
        return false;
    }
    return !report_prisoners(w).empty();
}

// The hood whose sheet is up (0x46FD00 L491-513), SIZE_MAX = none.
// The sheet shows a picked member of the SELECTED leader's team while the
// notepad's team rows do (no skill sheet, no report card, the orders book
// closed). The layout's five buttons and the right-click pay step both ask
// here, so a button exists exactly where it is drawn.
std::size_t GangPage::hood_sheet() const {
    const BookState& clip = bx_.st;
    if (clip.team_sel == SIZE_MAX || clip.book_open || clip.show_skills ||
        clip.report_tab >= 0 || clip.roster.empty())
        return SIZE_MAX;
    const std::size_t lead = clip.roster[static_cast<std::size_t>(std::clamp(
        clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
    const std::vector<std::size_t> team = team_members(bx_.app.world, lead);
    return std::find(team.begin(), team.end(), clip.team_sel) != team.end()
               ? clip.team_sel
               : SIZE_MAX;
}

// ---- UI-TEAMNAME (U8.4): the gang card's team-name line ----------
// 0x687170 builds the text-entry control (0x62A1D0 over record gang+132: 640
// (62,46) width 169, count 17; 800 (95,50) width 195, count 19) while the card
// shows a lieutenant and fills it from his +352 ("No name" when unset); 0x687030
// reads up to 50 characters back into +352 on the roster-tab select 0x5EE200, the
// page leave 0x414BA0 and every roster apply (thunk 0x4081FC callers).
std::size_t team_line_max(bool hi_rung) { return hi_rung ? 19u : 17u; }

std::size_t team_line_subject(const BookState& st, const core::World& w) {
    if (!st.open || st.left_mode != BookLeft::Gang || st.roster.empty()) return SIZE_MAX;
    const std::size_t ei = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    const auto& all = w.entities().all();
    if (ei >= all.size() || !all[ei].alive || all[ei].raw_tag != 28) return SIZE_MAX;
    return ei;
}

void team_line_sync(const BookContext& bx, bool hi_rung) {
    BookState& st = bx.st;
    const std::size_t cur = team_line_subject(st, bx.app.world);
    if (cur == st.team_ent) return;
    if (st.team_ent != SIZE_MAX)   // 0x687030: the line held goes back to +352
        (void)bx.app.cmd.set_team_name(
            {static_cast<std::uint32_t>(st.team_ent), st.team_text});
    st.team_ent = cur;
    st.team_focus = false;
    st.team_text.clear();
    std::string fill;
    if (cur != SIZE_MAX) {   // 0x687170: "No name" when +352 is unset
        const std::string& nm = bx.app.world.entities().all()[cur].team_name;
        fill = nm.empty() ? std::string("No name") : nm;
    }
    // U15: 0x5FB5F0 (the set text) leaves the caret at the text's end. U17
    // (UI-TEAMNAME-B): it copies at most the capacity +288 (strncpy, length :=
    // capacity), so a longer name is cut here and the cut line is what 0x687030
    // commits back.
    edit_set(st.team_text, st.team_caret, team_line_max(hi_rung), fill);
}

// U15: a key read by 0x5FAAF0 (L40-42): +312 = now + 500, +316 = 1.
static void team_blink_restart(BookState& st) {
    st.team_blink_ms = st.clock_ms + 500;
    st.team_caret_on = true;
}

// ---- UI-PAYCLIP (U11.3.3): the card Pay button's money clip ----
// 'j' (106) toggles it (0x5E5E70: open -> 0x416A70(1); shut -> the other editors
// close, 0x417E40(1) opens it with +16696 := the man's wage +0x7E). 160 / 161
// step +16696 by one, clamped 0..999 (0x5E6C20 L371-L390; retail repeats while
// held, +9800 - the recode steps once per press, as the hire page's arrows).
// 0x416A70(1) shuts it and commits through 0x67FC90 (0x40355D: the wage).
std::size_t pay_clip_subject(const BookState& st, const core::World& w) {
    if (!st.open || st.left_mode != BookLeft::Gang || st.roster.empty() || st.saveload ||
        st.news)
        return SIZE_MAX;
    const std::size_t ei = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    const auto& all = w.entities().all();
    if (ei >= all.size() || !all[ei].alive) return SIZE_MAX;
    return ei;
}

std::size_t hood_clip_subject(const BookState& st, const core::World& w) {
    if (pay_clip_subject(st, w) == SIZE_MAX) return SIZE_MAX;
    if (st.team_sel == SIZE_MAX || st.book_open || st.show_skills || st.report_tab >= 0)
        return SIZE_MAX;
    const std::size_t lead = st.roster[static_cast<std::size_t>(
        std::clamp(st.roster_sel, 0, static_cast<int>(st.roster.size()) - 1))];
    return on_team(w, lead, st.team_sel);
}

// 0x416A70(1) -> 0x67FC90 (the card clip) and 0x416B20(1) -> 0x67FE60 (the hood
// clip) commit the same way: SP 0x40355D(+16696) on the man, then the "$%i" line.
void pay_clip_close(const BookContext& bx) {
    BookState& st = bx.st;
    if (st.pay_clip_ent == SIZE_MAX) return;
    const std::size_t ent = st.pay_clip_ent;
    st.pay_clip_ent = SIZE_MAX;
    st.pay_clip_hood = false;
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size() || !all[ent].alive) return;
    const CmdResult pr = bx.app.cmd.set_pay(
        {static_cast<std::uint32_t>(ent), std::clamp(st.pay_clip_value, 0, 999)});
    if (pr.ok) {
        char ws[40];
        std::snprintf(ws, sizeof(ws), "Pay set to $%u/wk.", static_cast<unsigned>(pr.amount));
        st.order_status = ws;
    }
}

// The open of either clip (0x417E40(1) / 0x417EB0(1)): the man, his wage staged.
static void pay_clip_open(const BookContext& bx, std::size_t ent, bool hood) {
    BookState& st = bx.st;
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size()) return;
    st.pay_clip_ent = ent;
    st.pay_clip_hood = hood;
    // CHOICE: the clip starts from the wage the card shows. Retail reads +0x7E; the
    // recode's authored members carry wage 0 and show the $40 placeholder
    // (ui::pay_step), so a 0 here starts at 40.
    st.pay_clip_value = all[ent].wage > 0 ? std::min<int>(all[ent].wage, 999) : 40;
}

void pay_clip_toggle(const BookContext& bx, std::size_t ent) {
    BookState& st = bx.st;
    const bool own = st.pay_clip_ent != SIZE_MAX && !st.pay_clip_hood;
    pay_clip_close(bx);   // its own clip (0x416A70(1)) or the hood clip (0x416B20(1))
    if (own) return;
    hp_clip_close(bx);    // U13: 0x4020C2 = 0x416BF0, the HOODS page's clip
    pay_clip_open(bx, ent, false);
}

void hood_clip_toggle(const BookContext& bx, std::size_t ent) {
    BookState& st = bx.st;
    const bool own = st.pay_clip_ent != SIZE_MAX && st.pay_clip_hood;
    pay_clip_close(bx);   // its own clip (0x416B20(1)) or the card clip (0x416A70(1))
    if (own) return;
    hp_clip_close(bx);    // 0x4020C2 = 0x416BF0
    pay_clip_open(bx, ent, true);
}

void pay_clip_sync(const BookContext& bx) {
    BookState& st = bx.st;
    if (st.pay_clip_ent == SIZE_MAX) return;
    const std::size_t subject = st.pay_clip_hood ? hood_clip_subject(st, bx.app.world)
                                                 : pay_clip_subject(st, bx.app.world);
    if (subject != st.pay_clip_ent || bx.confirm.active) pay_clip_close(bx);
}

void team_line_type(const BookContext& bx, const std::string& text, bool hi_rung) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    const std::size_t max = team_line_max(hi_rung);
    edit_for_each_cp(text, [&](unsigned cp) {
        // U15: every key restarts the blink; 0x5FB110 inserts at the caret
        // and steps it, refusing a full line. U17: a character outside
        // 0x5FB7A0's charset (off_7A5954) is dropped before the insert.
        team_blink_restart(st);
        if (cp > 0xFFu || cp <= 0x1Fu || !edit_char_ok(cp)) return;
        (void)edit_insert(st.team_text, st.team_caret, max,
                          static_cast<char>(static_cast<unsigned char>(cp)));
    });
}

void team_line_backspace(const BookContext& bx) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    // U15: 0x5FB280 takes the character before the caret (none at column 0).
    team_blink_restart(st);
    edit_backspace(st.team_text, st.team_caret);
}

void team_line_key(const BookContext& bx, TeamKey k, bool hi_rung) {
    BookState& st = bx.st;
    if (!team_line_has_keyboard(st)) return;
    team_blink_restart(st);
    // 0x5FB400 (Delete): length > 0 and the caret on a character.
    edit_key(st.team_text, st.team_caret, team_line_max(hi_rung), k);
}

void team_line_focus(const BookContext& bx, float rel_x, float scale, bool hi_rung) {
    BookState& st = bx.st;
    st.team_focus = true;
    const std::size_t len = st.team_text.size();
    const SprFont* f = bx.app.assets.ui_font ? &*bx.app.assets.ui_font : nullptr;
    if (rel_x < 0.0f || f == nullptr) {
        st.team_caret = len;
        return;
    }
    // 0x5FAAF0 L104-123 over the column table +320 (0x5FB5F0: the line padded
    // with spaces to its capacity, each column the sum of the widths before
    // it): the first column at or past the press.
    const std::size_t cap = team_line_max(hi_rung);
    std::string padded = st.team_text;
    if (padded.size() < cap) padded.append(cap - padded.size(), ' ');
    std::size_t k = 0;
    while (k < cap && static_cast<float>(f->text_width(padded.substr(0, k), scale)) < rel_x)
        ++k;
    st.team_caret = std::min(k, len);
}

int team_caret_x(const BookContext& bx, float scale) {
    const BookState& st = bx.st;
    const SprFont* f = bx.app.assets.ui_font ? &*bx.app.assets.ui_font : nullptr;
    const std::size_t c = std::min(st.team_caret, st.team_text.size());
    if (c == 0 || f == nullptr) return 0;
    return f->text_width(st.team_text.substr(0, c), scale) - static_cast<int>(2.0f * scale);
}

void GangPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    const PageSpace& cps = ps;
    // U12: this week's strip snapshot, before any press reads it.
    clip.strip_cover.refresh(world);
    if (!clip.roster.empty()) {
        const std::size_t sel_ent =
            clip.roster[static_cast<std::size_t>(std::clamp(
                clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
        const int hgi = human_gang_idx(world);
        const std::size_t hg = hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
        // The five card ACTION buttons: sack / kill /
        // demote / team-attrs / pay. (The old (48,179) 64x64 toggle is gone
        // — that berth is the captivity STATE plate.)
        // settled: the hit rect is the DRAWN per-rung berth
        // (ui::kBCardBtn — 640 (54+31i,132), 800 (62+39i,165)): retail
        // hit-tests the active rung's own layout record; the old 640 rect
        // scaled 1.25 sat 4-5 px off the 800 art.
        // UI-PAYCLIP (U11.3): the clip's spinners 160 / 161 (+1 / -1 on the
        // staged wage, 0..999; 0x5E6C20 L371-L390).
        // U13: the hood clip lays the same records out as 162 / 163 (+140 / +154).
        if (clip.pay_clip_ent != SIZE_MAX) {
            const AppAssets& pa = bx_.app.assets;
            const int up_id = clip.pay_clip_hood ? kHoodClipUpId : kPayClipUpId;
            const int down_id = clip.pay_clip_hood ? kHoodClipDownId : kPayClipDownId;
            wl.add(up_id, ll_rect(pa, ps, kClipUp, clip_btn_fr(ps, true, 0)), [this] {
                BookState& c = bx_.st;
                if (c.pay_clip_value < 999) ++c.pay_clip_value;
                bx_.cues.play(UiCue::Click);
            });
            wl.add(down_id, ll_rect(pa, ps, kClipDown, clip_btn_fr(ps, false, 0)), [this] {
                BookState& c = bx_.st;
                if (c.pay_clip_value > 0) --c.pay_clip_value;
                bx_.cues.play(UiCue::Click);
            });
        }
        // UI-TEAMNAME: a press on the team-name line gives it the keyboard.
        if (clip.team_ent != SIZE_MAX && clip.team_ent == sel_ent)
            wl.add(kTeamNameId,
                   {ps.BX(ui::kBCardBanner), ps.BY(ui::kBCardBanner),
                    ps.hi ? static_cast<int>(195.0f * ps.s) : ps.W(169),
                    ps.hi ? static_cast<int>(16.0f * ps.s) : ps.W(16)},
                   // U15 (UI-TEAMNAME-B): the keyboard and the caret at the
                   // pressed column (0x5FAAF0 L90-125; 0x40886E takes it
                   // from the other edits - the recode's line and boxes
                   // are exclusive through `typing`).
                   [this,
                    rel = press_x_ < 0.0f
                              ? -1.0f
                              : std::max(0.0f, press_x_ - static_cast<float>(
                                                              ps.BX(ui::kBCardBanner))),
                    sc = ps.ts, hi = ps.hi] { team_line_focus(bx_, rel, sc, hi); });
        for (int cb = 0; cb < 5; ++cb)
            wl.add(kCardBtnId0 + cb, card_btn_rect(ps, cb),
                   [this, cb, sel_ent] {
                       BookState& clip = bx_.st;
                       const core::World& world = bx_.app.world;
                       BookConfirm& book_confirm = bx_.confirm;
                       const WorldQueries& wq = bx_.wq;
                       const core::Entity& me = world.entities().all()[sel_ent];
                       // Sack / Kill / Demote are drawn disabled
                       // (piece3 frame 2) while a job card is up; a disabled
                       // piece takes the press as dead paper. The plate stays
                       // in the list so the press goes no further.
                       if (cb < 3 && clip.book_open && clip.order_pending >= 0)
                           return;
                       if (cb == 0 || cb == 1) {
                           // Sack / kill confirms (the retail 'e'/'f'
                           // dialog verbs; boss refuses).
                           if (me.raw_tag == 31) {
                               clip.order_status.clear();
                               bx_.cues.play(UiCue::Invalid);
                               return;
                           }
                           char msg[128];
                           std::snprintf(msg, sizeof(msg),
                                         "Do you really want to %s %s?",
                                         cb == 0 ? "sack" : "kill",
                                         wq.member_label(sel_ent,
                                                         clip.roster)
                                             .c_str());
                           book_confirm.active = true;
                           book_confirm.text = msg;
                           if (cb == 0) {
                               book_confirm.on_yes = [this, sel_ent]() {
                                   bx_.app.cmd.dismiss(
                                       {static_cast<std::uint32_t>(sel_ent)});
                                   bx_.cues.play(UiCue::Click);
                                   std::printf("[card] sacked entity %zu\n",
                                               sel_ent);
                               };
                           } else {
                               // SimCommands::kill_member: the execution +
                               // its RE-findings C1 voice-only death mark.
                               book_confirm.on_yes = [this, sel_ent]() {
                                   bx_.app.cmd.kill_member(
                                       {static_cast<std::uint32_t>(sel_ent)});
                                   bx_.cues.play(UiCue::Message);
                                   std::printf("[card] killed entity %zu\n",
                                               sel_ent);
                               };
                           }
                           bx_.cues.play(UiCue::Click);
                       } else if (cb == 2) {
                           // Demote: lieutenant -> hood (team disperses)
                           // or team member -> pool.
                           if (me.raw_tag == 28) {
                               if (hooks_.demote_lieutenant) hooks_.demote_lieutenant(sel_ent);
                               clip.order_status = "Demoted to the pool.";
                           } else if (me.raw_tag == 29 &&
                                      me.crew_leader_index1 != 0) {
                               if (hooks_.demote_member) hooks_.demote_member(sel_ent);
                               clip.order_status = "Sent back to the pool.";
                           } else {
                               clip.order_status =
                                   me.raw_tag == 31
                                       ? ""   // Refused without text
                                       : "Already in the pool.";
                               bx_.cues.play(UiCue::Invalid);
                           }
                       } else if (cb == 3) {
                           // Team/attributes toggle.
                           clip.show_skills = !clip.show_skills;
                           bx_.cues.play(UiCue::Click);
                       } else {
                           // UI-PAYCLIP (U11.3): 'j' opens the money clip on
                           // him, or shuts (commits) the open one (0x5E5E70).
                           pay_clip_toggle(bx_, sel_ent);
                           bx_.cues.play(UiCue::Click);
                       }
                   })
                // G2 (the cursor): a greyed Sack / Kill / Demote is
                // dead paper to the pointer too. Retail's button hit test
                // 0x62A6C0 answers 0 for a state-2 button, 0x58F810 hands
                // these three their state bytes (+5201 / +5202 / +5204, set
                // to 2 by 0x5E6C20 while a job card is up) and the cursor
                // pick 0x5FF080 turns hit 0 into the deny cursor 9.
                .live = !(cb < 3 && clip.book_open && clip.order_pending >= 0);
        if (clip.book_open) {
            // Category tabs (retail ids 729-732: the left-page (243,44)
            // column — the +5344 writer: picking a tab selects the
            // right-page strip VARIANT and clears the armed item, 0x5E5E70
            // '+5340=-1').
            for (int i = 0; i < 4; ++i)
                wl.add(kCatTabId0 + i,
                       page_widget(ps, ui::kCatColX + ui::kCatSlotX,
                                   ui::kCatColY + ui::kCatSlotY[i], 34, 34),
                       [this, i] {
                           BookState& clip = bx_.st;
                           clip.book_cat = i;
                           drop_job_card(clip);
                           clip.map_dirty = true;
                           // The verb strip lives on the map page — keep it
                           // up (the retail right orders page).
                           if (clip.right_mode != BookRight::Map)
                               set_pages(clip, bx_.confirm, clip.left_mode,
                                         BookRight::Map);
                           bx_.cues.play(UiCue::Click);
                       });
            // Verb slots (retail ids 743+i: the RIGHT-page strip at
            // (324,43), offsTab-3 34-px column; the map page hosts it).
            const ui::VerbCat& bc = ui::kVerbCats[clip.book_cat];
            // U12: the planning-HUD build's strip state
            // (0x5AB220). A covered item (state 2) is dead paper: retail's hit
            // test 0x62A6C0 answers 0 for it, so the press does nothing.
            const game::StripCover& cover = clip.strip_cover.refresh(bx_.app.world);
            for (int j = 0; j < bc.count && clip.right_mode == BookRight::Map;
                 ++j) {
                if (game::strip_item_covered(cover, clip.book_cat, j)) {
                    wl.add(kVerbSlotId0 + j,
                           page_widget(ps, ui::kVerbStripX + ui::kVerbSlotX,
                                       ui::kVerbStripY + ui::verb_slot_y(j), 34, 34))
                        .live = false;
                    continue;
                }
                wl.add(kVerbSlotId0 + j,
                       page_widget(ps, ui::kVerbStripX + ui::kVerbSlotX,
                                   ui::kVerbStripY + ui::verb_slot_y(j), 34,
                                   34),
                       [this, &bc, j, sel_ent] {
                           BookState& clip = bx_.st;
                           const core::World& world = bx_.app.world;
                           const ui::BookVerb& it = bc.verbs[j];
                           // A verb opens a NEW card.
                           // Retail's card open 0x5B1D70 calls 0x5B6900(0),
                           // which sets the preferred person (+11820)
                           // afresh: the team row whose sheet is up (the row
                           // flag +32, set by 0x417AF0) or nobody. A row
                           // picked on the previous card went through
                           // 0x5B6900(1), which never sets that flag, so it
                           // does not carry. The handler then runs
                           // 0x417780(1): the team list back, the flag down.
                           clip.order_pref = on_team(world, sel_ent, clip.team_sel);
                           clip.team_sel = SIZE_MAX;
                           if (it.needs_target) {
                               // Arm the map pick; the right page is
                               // already the order-target surface. The
                               // valid-target overlay bakes on rebuild
                               // (blue highlight).
                               arm_job_card(clip, it.kind);   // The layer off
                               clip.target_staged = false;
                               clip.map_dirty = true;
                               // A fresh job card - options reset.
                               // Crew 1 (0x5B1D70 tail: +11706 =
                               // 0), the cap from 0x5B6900(0).
                               clip.opt_priority = false;
                               clip.opt_private = false;
                               clip.opt_repeat = false;
                               clip.opt_wait = false;
                               clip.opt_crew = 1;
                               card_crew_cap(clip, world);
                               clip.order_status =
                                   "Pick a target on the map.";
                               // U9.1: 0x5B1D70 case 2 opens the type picker
                               // (0x5BAE40's sequence: 0x541260 lists,
                               // 0x5424B0(1), 0x5419A0 / 0x5419F0 tabs).
                               if (it.kind == static_cast<std::uint8_t>(
                                                  core::OrderKind::SetUpBusiness) &&
                                   world.econ_state())
                                   setup_open(clip.setup, *world.econ_state(),
                                              bx_.wq.economics(), clip.strip_cover);
                               bx_.cues.play(UiCue::Click);
                           } else {
                               // Immediate kinds stage the job
                               // card too (the retail card moment — the
                               // options row + the typewriter confirm);
                               // the tray issues at the unit's own cell.
                               const core::Entity& e =
                                   world.entities().all()[sel_ent];
                               arm_job_card(clip, it.kind);   // The layer off
                               clip.target_staged = true;
                               clip.map_dirty = true;
                               clip.target_fc = e.fine_col;
                               clip.target_fr = e.fine_row;
                               clip.target_victim = SIZE_MAX;
                               clip.opt_priority = false;
                               clip.opt_private = false;
                               clip.opt_repeat = false;
                               clip.opt_wait = false;
                               clip.opt_crew = 1;   // As above
                               card_crew_cap(clip, world);
                               clip.order_status =
                                   "Set the options, then confirm.";
                               bx_.cues.play(UiCue::Click);
                           }
                       });
            }
            // The job card's own buttons (0x4735E0
            // records): Priority, Public/Private or Repeat, Wait, Manpower
            // (left-click up; right-click down rides right_click below),
            // then Confirm 736 and the thumbs-down Cancel 737.
            const AppAssets& jca = bx_.app.assets;
            if (clip.order_pending >= 0) {
                wl.add(kJcPrioId, jc_rect(jca, ps, ui::kBJcPrio, 1), [this] {
                    bx_.st.opt_priority = !bx_.st.opt_priority;
                    bx_.cues.play(UiCue::Click);
                });
                if (kind_has_public_private(clip.order_pending))
                    wl.add(kJcSpecId, jc_rect(jca, ps, ui::kBJcSpec, 2), [this] {
                        bx_.st.opt_private = !bx_.st.opt_private;
                        bx_.cues.play(UiCue::Click);
                    });
                else if (kind_has_repeat(clip.order_pending))
                    wl.add(kJcSpecId, jc_rect(jca, ps, ui::kBJcSpec, 93), [this] {
                        bx_.st.opt_repeat = !bx_.st.opt_repeat;
                        bx_.cues.play(UiCue::Click);
                    });
                wl.add(kJcWaitId, jc_rect(jca, ps, ui::kBJcWait, 3), [this] {
                    bx_.st.opt_wait = !bx_.st.opt_wait;
                    bx_.cues.play(UiCue::Click);
                });
                wl.add(kJcMenId, jc_rect(jca, ps, ui::kBJcMen, 103), [this] {
                    // 0x5B10E0 case 0xC0 - one up while the
                    // spinner is under the cap less one (crew < cap); no wrap.
                    BookState& clip = bx_.st;
                    if (clip.opt_crew < clip.opt_crew_cap) {
                        ++clip.opt_crew;
                        bx_.cues.play(UiCue::Click);
                    }
                });
                // U9: Adjust Protection's level buttons (0x5B1600 L156-L230:
                // 197 one down, 198 one up, +12604 held to 0..4; a button at its
                // end is state 2 and takes no press, 0x590940 L19-L24).
                if (clip.order_pending ==
                        static_cast<int>(core::OrderKind::AdjustProtection) &&
                    clip.right_mode == BookRight::Map) {
                    if (clip.prot_level > 0)
                        wl.add(kJcLevelDownId,
                               ll_rect(jca, ps, kJcLvlDown, lvl_btn_fr(ps, false, 0)),
                               [this] {
                                   BookState& c = bx_.st;
                                   if (c.prot_level > 0) --c.prot_level;
                                   bx_.cues.play(UiCue::Click);
                               });
                    if (clip.prot_level < 4)
                        wl.add(kJcLevelUpId,
                               ll_rect(jca, ps, kJcLvlUp, lvl_btn_fr(ps, true, 0)),
                               [this] {
                                   BookState& c = bx_.st;
                                   if (c.prot_level < 4) ++c.prot_level;
                                   bx_.cues.play(UiCue::Click);
                               });
                }
                // U9.3: Recruit's type strip, 754 / 755 / 756 = classes 26 /
                // 27 / 29 (0x5B10E0 L104-L170). A press that changes the class
                // re-masks the Clipboard (0x5BB160) and drops the pick
                // (0x403DC8(0); 0x5B6DA0 "Select territory").
                if (clip.order_pending == static_cast<int>(core::OrderKind::Recruit) &&
                    clip.right_mode == BookRight::Map)
                    for (int i = 0; i < 3; ++i)
                        wl.add(kRecruitTypeId0 + i, rec_item_rect(ps, i), [this, i] {
                            BookState& c = bx_.st;
                            const int cls = kRecruitClassOf[i];
                            if (c.recruit_class != cls) {
                                c.recruit_class = cls;
                                c.target_staged = false;
                                c.target_victim = SIZE_MAX;
                                c.area_sel.clear();
                                c.map_dirty = true;
                                clipboard_refresh(bx_);
                            }
                            bx_.cues.play(UiCue::Click);
                        });
            }
            if (clip.order_pending >= 0)
            wl.add(kTrayIssueId, jc_rect(jca, ps, ui::kBJcConfirm, 4), [this, hg, sel_ent] {
                BookState& clip = bx_.st;
                const core::World& world = bx_.app.world;
                SimCommands& cmd = bx_.app.cmd;
                const WorldQueries& wq = bx_.wq;
                // U9.1: the Set Up card confirms only with a type and a site
                // it accepts (+11705 = 2 otherwise, 0x5B82F0).
                const bool card_ready =
                    clip.order_pending != static_cast<int>(core::OrderKind::SetUpBusiness) ||
                    setup_ready(clip, world);
                if (clip.order_pending >= 0 && clip.target_staged && card_ready) {
                    core::Order o;
                    o.kind = static_cast<core::OrderKind>(
                        clip.order_pending);
                    // Adjust Protection is a self-command (the
                    // lieutenant executes it, OTGT dest unset);
                    // Patrol anchors at the staged cell with
                    // the standing radius.
                    if (o.kind !=
                        core::OrderKind::AdjustProtection) {
                        o.dest_col = static_cast<std::uint16_t>(
                            clip.target_fc);
                        o.dest_row = static_cast<std::uint16_t>(
                            clip.target_fr);
                    }
                    if (o.kind == core::OrderKind::Patrol ||
                        o.kind == core::OrderKind::GuardPosition)
                        o.patrol_radius = 6;
                    // (8): the area pick, reduced as 0x5B8DC0 does.
                    if (!clip.area_sel.empty() && world.grid() &&
                        clip.area_sel_kind == clip.order_pending)
                        o.area = ui::area_from_selection(
                            clip.order_pending, clip.area_sel,
                            static_cast<int>(world.grid()->fine_width()),
                            static_cast<int>(world.grid()->fine_height()));
                    if (clip.target_victim != SIZE_MAX) {
                        const auto& all = world.entities().all();
                        o.target_id =
                            all[clip.target_victim].id;
                        o.target_index1 = static_cast<std::uint32_t>(
                                              clip.target_victim) +
                                          1;
                    }
                    // The job card's options land on
                    // the order record (0x5B8DC0 packs the
                    // four option bytes into flags bits
                    // 1/2/9/8 + crew byte +13).
                    if (clip.opt_priority)
                        o.flags |= core::kOrderAggressive;
                    if (clip.opt_private &&
                        kind_has_public_private(
                            clip.order_pending))
                        o.flags |= core::kOrderAreaSmall;
                    if (clip.opt_repeat &&
                        kind_has_repeat(clip.order_pending))
                        o.flags |= core::kOrderWeeklyRepeat;
                    if (clip.opt_wait)
                        o.flags |= core::kOrderNoDistract;
                    // The crew byte +13 = +11706 + 1, as it
                    // stands (0x5B8DC0 L523; no band).
                    o.crew = static_cast<std::uint8_t>(std::max(1, clip.opt_crew));
                    // The confirm stamps the purchase
                    // price on the record like retail 0x5B8DC0
                    // packs the job-card cost (+12612 quote,
                    // Property_QuoteOrderPrice 0x5271C0) into
                    // order+0x20 — the settle debits exactly
                    // this.
                    if (o.kind == core::OrderKind::BuyPremises)
                        o.money = wq.buy_quote_at(
                            clip.target_fc, clip.target_fr);
                    // U9: 0x5B8DC0 case 5 L227: +28 = +12604, the level the
                    // card's 197 / 198 set (the executor 0x4C9820 stamps it).
                    if (o.kind == core::OrderKind::AdjustProtection)
                        o.money = std::clamp(clip.prot_level, 0, 4);
                    // U9.4: 0x5B8DC0 case 7 L251: +28 = +12612, the amount
                    // 0x5B8920 quoted for the target (0x55EC80).
                    if (o.kind == core::OrderKind::DeliverMoney)
                        o.money = wq.donate_quote_at(clip.target_fc, clip.target_fr);
                    // U9.1: 0x5B8DC0 case 2: +68 = +12628 (mode), +69 = +12624
                    // (kind), +28 = +12612 (the quote 0x5B82F0 showed).
                    if (o.kind == core::OrderKind::SetUpBusiness) {
                        o.setup_mode = static_cast<std::uint8_t>(clip.setup.mode);
                        o.bkind = static_cast<std::uint8_t>(clip.setup.kind);
                        o.money = setup_quote(world, clip.setup, clip.target_fc,
                                              clip.target_fr);
                        // UI-SETUP-B (2): +70 / +72 = the front 0x69DAB0 picked
                        // (+12632 / +12636), which 0x4CD2E0 case 2 copies into
                        // the premises cell.
                        int front_c = 0, front_r = 0;
                        if (clip.setup.mode == 2 && world.grid() &&
                            game::setup_front(*world.grid(), world.entities().all(),
                                              human_gang_idx(world), clip.target_fc,
                                              clip.target_fr, &front_c, &front_r)) {
                            o.front_col = static_cast<std::uint16_t>(front_c);
                            o.front_row = static_cast<std::uint16_t>(front_r);
                        }
                    }
                    // PLANNING: staged-target orders book into
                    // the week plan too (SimCommands' one
                    // planning-vs-live routing).
                    const bool planned = world.planning();
                    // / 0x5B6900: a preferred hood takes the card itself
                    // (while he is still on this team).
                    const std::size_t pref = card_pref(clip, world, sel_ent);
                    const CmdResult booked = cmd.issue_order(
                        {static_cast<std::uint32_t>(hg),
                         static_cast<std::uint32_t>(pref != SIZE_MAX ? pref : sel_ent),
                         o});
                    // A GroupTime refusal (0x5B9C00) keeps
                    // nothing and voices the reason (0x5BBEE0).
                    if (!booked.ok && booked.refusal != core::kRefusalNone &&
                        bx_.refusal_voice)
                        bx_.refusal_voice(booked.refusal);
                    // U12: 0x5B9C00 case 2 (@0x5BA250): a booked Set Up at a
                    // block centre drops that site from the phase's +0x10C.
                    if (booked.ok && o.kind == core::OrderKind::SetUpBusiness)
                        clip.strip_cover.note_setup_booked(clip.target_fc, clip.target_fr);
                    clip.order_status =
                        !booked.ok ? std::string("Refused: ") +
                                         core::order_name(o.kind)
                        : std::string(planned ? "Planned: "
                                              : "Order issued: ") +
                              core::order_name(o.kind);
                    drop_job_card(clip);
                    clip.target_victim = SIZE_MAX;
                    clip.map_dirty = true;
                    bx_.cues.play(UiCue::Click);
                } else {
                    clip.order_status =
                        clip.order_pending >= 0
                            ? "Pick a target first."
                            : "Pick an order first.";
                    bx_.cues.play(UiCue::Invalid);
                }
            });
            if (clip.order_pending >= 0)
            wl.add(kTrayCancelId, jc_rect(jca, ps, ui::kBJcCancel, 0), [this] {
                BookState& clip = bx_.st;
                drop_job_card(clip);
                clip.target_victim = SIZE_MAX;
                clip.map_dirty = true;
                clip.order_status = "Order cancelled.";
                bx_.cues.play(UiCue::Click);
            });
            // Browsing the booked cards ("scroll through the
            // confirmed job cards... the Edit Order button"; 0x4735E0's
            // +11828 == 0 variant): Previous / Next / Edit. Edit pops the card
            // open again: the row unbooks and the confirm re-books it.
            if (clip.order_pending < 0 && world.planning() && hgi >= 0) {
                std::vector<std::size_t> mine;
                const auto& pes = world.week_plan(hg).entries;
                for (std::size_t k = 0; k < pes.size(); ++k)
                    if (plan_entry_is_team(world, pes[k], sel_ent))
                        mine.push_back(k);
                if (!mine.empty()) {
                    const int n = static_cast<int>(mine.size());
                    clip.card_idx = std::clamp(clip.card_idx, 0, n - 1);
                    const std::size_t mi =
                        mine[static_cast<std::size_t>(clip.card_idx)];
                    wl.add(kJcPrevId, jc_rect(jca, ps, ui::kBJcPrev, 47), [this] {
                        if (bx_.st.card_idx > 0) --bx_.st.card_idx;
                        bx_.cues.play(UiCue::Click);
                    });
                    wl.add(kJcNextId, jc_rect(jca, ps, ui::kBJcNext, 48), [this, n] {
                        if (bx_.st.card_idx + 1 < n) ++bx_.st.card_idx;
                        bx_.cues.play(UiCue::Click);
                    });
                    wl.add(kJcEditId, jc_rect(jca, ps, ui::kBJcEdit, 56),
                           [this, hg, mi] {
                               BookState& clip = bx_.st;
                               SimCommands& cmd = bx_.app.cmd;
                               const core::CapturedOrder ce =
                                   bx_.app.world.week_plan(hg).entries[mi];
                               cmd.plan_remove(
                                   {static_cast<std::uint32_t>(hg),
                                    static_cast<std::uint32_t>(mi)});
                               const core::Order& bo = ce.order;
                               arm_job_card(clip, static_cast<int>(bo.kind));
                               clip.target_staged = true;
                               clip.map_dirty = true;
                               clip.target_fc = bo.dest_col == 0xFFFF
                                                    ? clip.target_fc
                                                    : bo.dest_col;
                               clip.target_fr = bo.dest_row == 0xFFFF
                                                    ? clip.target_fr
                                                    : bo.dest_row;
                               clip.target_victim =
                                   bo.target_index1 > 0
                                       ? static_cast<std::size_t>(
                                             bo.target_index1) -
                                             1
                                       : SIZE_MAX;
                               clip.opt_priority =
                                   (bo.flags & core::kOrderAggressive) != 0;
                               clip.opt_private =
                                   (bo.flags & core::kOrderAreaSmall) != 0;
                               clip.opt_repeat =
                                   (bo.flags & core::kOrderWeeklyRepeat) != 0;
                               clip.opt_wait =
                                   (bo.flags & core::kOrderNoDistract) != 0;
                               // The card's crew back, its cap
                               // re-derived. CHOICE: the Edit re-open's
                               // retail path is not read; 0x5B3440, a
                               // 0x5B6900 caller, writes +11706 = a
                               // record's crew - 1 (L1120).
                               clip.opt_crew = std::max<int>(1, bo.crew);
                               card_crew_cap(clip, bx_.app.world);
                               // U9: the booked level back (0x5B3440's type-5
                               // arm prints the record's level caption).
                               if (bo.kind == core::OrderKind::AdjustProtection)
                                   clip.prot_level = std::clamp<int>(bo.money, 0, 4);
                               // U9.1: the type picker back on the booked type.
                               if (bo.kind == core::OrderKind::SetUpBusiness &&
                                   bx_.app.world.econ_state() &&
                                   setup_open(clip.setup, *bx_.app.world.econ_state(),
                                              bx_.wq.economics(), clip.strip_cover))
                                   setup_restore(clip.setup, bo.setup_mode, bo.bkind);
                               // The card comes back with its
                               // territory (0x5B8DC0's bitmap), as it does
                               // with its place and options: an edit that
                               // changes nothing re-books the same order.
                               clip.area_sel.clear();
                               clip.area_sel_kind = clip.order_pending;
                               if (const core::CityGrid* g = bx_.app.world.grid())
                                   clip.area_sel = ui::selection_from_area(
                                       clip.order_pending, bo.area,
                                       static_cast<int>(g->fine_width()),
                                       static_cast<int>(g->fine_height()));
                               clip.order_status = "Editing the booked order.";
                               bx_.cues.play(UiCue::Click);
                           });
                }
            }
        }
    }
    // U2: the (243,44) "!" button IS the retail ORDERS
    // button (widget 119 — "Click on the Orders button. This changes the
    // Reports Panel to the Orders Panel"): it toggles orders mode
    // (category tabs + verb strip + job card), never a roster list.
    // Opening keeps the map up on the right (the retail target surface).
    // settled: the toggles (118/119, in 0x5FF080's 100-298 arrow
    // band) are live whenever they take the click, roster or not.
    // U9.1: Set Up Business's type picker (hit 0x590D40: the tab strip, the
    // arrows when not state 2, the rows, then the plate's dead 9), over the
    // Clipboard (0x473A70 draws after 0x473150).
    if (bx_.st.setup.open) {
        const AppAssets& sa = bx_.app.assets;
        const SetupPicker& sp = bx_.st.setup;
        for (int i = 0; i < kSetupCats; ++i)
            if (sp.cat_state[static_cast<std::size_t>(i)] != 2)
                wl.add(kSetupCatId0 + i,
                       piece_rect(sa, ps, sa.mg_cb, setup_tab_b(i), 230u + static_cast<unsigned>(i)),
                       [this, i] {
                           setup_tab(bx_.st.setup, i);
                           bx_.cues.play(UiCue::Click);
                       });
        if (setup_can_up(sp))
            wl.add(kSetupUpId, piece_rect(sa, ps, sa.mg_cb, kSetupUp, 240), [this] {
                setup_page(bx_.st.setup, -1);
                bx_.cues.play(UiCue::Click);
            });
        if (setup_can_down(sp))
            wl.add(kSetupDownId, piece_rect(sa, ps, sa.mg_cb, kSetupDown, 241), [this] {
                setup_page(bx_.st.setup, 1);
                bx_.cues.play(UiCue::Click);
            });
        for (int i = 0; i < kSetupRows && sp.scroll + i < static_cast<int>(sp.rows().size()); ++i)
            wl.add(kSetupRowId0 + i, setup_row_rect(ps, i), [this, i] {
                BookState& c = bx_.st;
                if (!setup_pick_row(c.setup, i)) return;
                // 0x542540: the new type's site mask; a staged site the new
                // type does not accept goes (retail keeps it and holds the
                // confirm off, +12640; the recode re-picks).
                if (c.target_staged &&
                    !setup_site_ok(bx_.app.world, c.setup, c.target_fc, c.target_fr,
                                   human_gang_idx(bx_.app.world)))
                    c.target_staged = false;
                c.map_dirty = true;
                bx_.cues.play(UiCue::Click);
            });
        wl.add(kSetupBackId, piece_rect(sa, ps, sa.mg_cb, ui::kBOrdBackdrop, 244), [] {})
            .live = false;
    }
    // The Clipboard sits over the notepad and under the job card.
    clipboard_layout(bx_, ps, wl);
    wl.add(kTogOrdersId, page_widget(ps, ui::kTogOrdersHit), [this] {
        BookState& clip = bx_.st;
        clip.book_open = !clip.book_open;
        drop_job_card(clip);
        // 0x5E5E70 case 119 runs 0x417780(1) on the way
        // into the Orders column: the team list back, a hood's sheet down.
        // So a sheet left up on the reports side does not address the first
        // card (0x5B6900(0) reads that row flag).
        if (clip.book_open) clip.team_sel = SIZE_MAX;
        clip.map_dirty = true;
        clip.order_status.clear();
        if (clip.book_open && clip.right_mode != BookRight::Map)
            set_pages(clip, bx_.confirm, clip.left_mode, BookRight::Map);
        bx_.cues.play(UiCue::Click);
    });
    wl.add(kTogReportsId, page_widget(ps, ui::kTogReportsHit), [this] {
        BookState& clip = bx_.st;
        if (clip.book_open) {
            clip.book_open = false;
            drop_job_card(clip);
            clip.report_tab = -1;
            clip.map_dirty = true;
            clip.order_status.clear();
        }
        bx_.cues.play(UiCue::Click);
    });
    // REPORTS BOOK: the six column tabs (ids 719-724; book
    // closed). Re-click deselects; Recruit (t5) routes the right page to
    // the hire market like retail's t5 and deselecting routes it back to
    // the map.
    if (!clip.book_open && !clip.roster.empty()) {
        for (int t = 0; t < ui::kRepTabs; ++t)
            wl.add(kRepTabId0 + t,
                   cps.hi ? grid_widget(cps, ui::kBCatCol.x8 + ui::kCatItemX8,
                                        ui::kRepItemY8[t], 34, 34)
                          : page_widget(ps, ui::kCatColX + ui::kCatSlotX,
                                        ui::kRepItemY6[t], 34, 34),
                   [this, t] {
                       BookState& clip = bx_.st;
                       if (!gang_report_enabled(bx_, hooks_.inbox, t)) return;
                       clip.report_idx = 0;
                       // 0x5E5E70 cases 2, 3: the first colour with a record.
                       if (t == 2 || t == 3)
                           for (int k = 0; k < 4; ++k)
                               if (!(t == 2 ? report_deaths(bx_.app.world, k)
                                            : report_seen(bx_.app.world, k)).empty()) {
                                   clip.report_gang = k;
                                   break;
                               }
                       const bool deselect = clip.report_tab == t;
                       const int prev_tab = clip.report_tab;
                       clip.report_tab = deselect ? -1 : t;
                       // The market is right page 6.
                       if (!deselect && t == 5 &&
                           clip.right_mode != BookRight::Personnel) {
                           clip.right_mode = BookRight::Personnel;
                           clip.hire_scroll = 0;
                       } else if ((deselect ? t : prev_tab) == 5 &&
                                  clip.right_mode == BookRight::Personnel &&
                                  clip.report_tab != 5) {
                           clip.right_mode = BookRight::Map;
                           clip.map_dirty = true;
                       }
                       bx_.cues.play(UiCue::Click);
                   });
        if (clip.report_tab >= 0 && clip.report_tab < 5) {
            const ReportCard rc = report_card(bx_);
            const auto btn = [&](const ui::B& b, std::size_t fr) -> WidgetRect {
                const auto& bk = book_bank(bx_.app.assets, cps.hi, bx_.app.assets.mg_lwl);
                int w = ps.W(27), h2 = ps.W(27);
                if (bk && fr < bk->size()) {
                    const float sc = cps.hi ? cps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                    w = static_cast<int>(static_cast<float>((*bk)[fr].w) * sc);
                    h2 = static_cast<int>(static_cast<float>((*bk)[fr].h) * sc);
                }
                return {ps.BX(b), ps.BY(b), w, h2};
            };
            if (rc.idx > 0)
                wl.add(kRepPrevId, btn(kRepPrev, 26), [this] {
                    --bx_.st.report_idx;
                    bx_.cues.play(UiCue::Click);
                });
            if (rc.idx + 1 < rc.count)
                wl.add(kRepNextId, btn(kRepNext, 24), [this] {
                    ++bx_.st.report_idx;
                    bx_.cues.play(UiCue::Click);
                });
            if (rc.person != SIZE_MAX)
                wl.add(kRepCloseId, btn(kRepClose, 40), [this] {   // 0x416EB0
                    bx_.st.report_tab = -1;
                    bx_.cues.play(UiCue::Click);
                });
            // 225 Edit Order: the booked card comes back up in the orders panel.
            if (clip.report_tab == 0 && rc.plan_entry != SIZE_MAX) {
                const core::CapturedOrder& ce =
                    world.week_plan(static_cast<std::size_t>(human_gang_idx(world)))
                        .entries[rc.plan_entry];
                const std::uint32_t unit1 = ce.unit_index1;
                wl.add(kRepEditId, btn(kRepEdit, 28), [this, unit1] {
                    BookState& c = bx_.st;
                    const core::World& w = bx_.app.world;
                    for (std::size_t i = 0; i < c.roster.size(); ++i) {
                        const std::size_t lead = c.roster[i];
                        if (lead + 1 == unit1 ||
                            w.entities().all()[unit1 - 1].crew_leader_index1 == lead + 1)
                            c.roster_sel = static_cast<int>(i);
                    }
                    c.report_tab = -1;
                    c.book_open = true;
                    c.card_idx = 0;
                    bx_.cues.play(UiCue::Click);
                });
            }
            // 228 Retry Order (0x5E6C20 L315, 0x4AF560): the same job card comes
            // back up for the selected tab, with the order copy's target (L149-151).
            if (clip.report_tab == 1 && rc.result != SIZE_MAX) {
                const std::size_t ri = rc.result;
                int cat = 0;
                if (const ui::BookVerb* v =
                        retry_verb(clip, world, world.orders().result_log()[ri], &cat))
                    wl.add(kRepRetryId, btn(kRepRetry, 37), [this, ri, cat, v] {
                        BookState& c = bx_.st;
                        const core::World& w = bx_.app.world;
                        const core::OrderResult& r = w.orders().result_log()[ri];
                        c.report_tab = -1;
                        c.book_open = true;
                        c.book_cat = cat;
                        arm_job_card(c, v->kind);
                        c.target_staged = false;
                        c.target_victim = SIZE_MAX;
                        if (v->needs_target && !v->person_target && r.dest_col != 0xFFFF) {
                            c.target_fc = r.dest_col;
                            c.target_fr = r.dest_row;
                            c.target_staged = true;
                        }
                        if (v->person_target && r.target_index1 != 0) {
                            const core::Entity& t = w.entities().all()[r.target_index1 - 1];
                            c.target_victim = r.target_index1 - 1;
                            c.target_fc = t.fine_col;
                            c.target_fr = t.fine_row;
                            c.target_staged = true;
                        }
                        c.map_dirty = true;
                        bx_.cues.play(UiCue::Click);
                    });
            }
            // 226 / 227 page the Interrogate card (0x4AEBE0, 0x4AE8D0).
            if (rc.told) {
                const std::size_t ai = rc.abduction;
                if (rc.told_cursor > 0)
                    wl.add(kRepToldPrevId, btn(kRepToldPrev, 31), [this, ai] {
                        bx_.app.cmd.set_prisoner_read_cursor({static_cast<std::uint32_t>(ai), -1});
                        bx_.cues.play(UiCue::Click);
                    });
                if (rc.told_cursor + 1 < rc.told_count)
                    wl.add(kRepToldNextId, btn(kRepToldNext, 34), [this, ai] {
                        bx_.app.cmd.set_prisoner_read_cursor({static_cast<std::uint32_t>(ai), 1});
                        bx_.cues.play(UiCue::Click);
                    });
            }
            // The right-page strips (0x471280 L47-54, hit 0x58FE00 L52-54).
            if (clip.report_tab == 2 || clip.report_tab == 3)
                for (int g = 0; g < 4; ++g)
                    wl.add(kRepStripId0 + g, WidgetRect{ps.BX(kRepStripItem[g]), ps.BY(kRepStripItem[g]),
                                                        ps.W(36), ps.W(36)},
                           [this, g] {
                               bx_.st.report_gang = g;
                               bx_.st.report_idx = 0;
                               bx_.cues.play(UiCue::Click);
                           });
            if (clip.report_tab == 4 && rc.abduction != SIZE_MAX) {
                const std::size_t ai = rc.abduction;
                const int hgi4 = human_gang_idx(world);
                const auto bstate = prisoner_buttons(world.orders().abductions()[ai]);
                for (int a2 = 0; a2 < 4; ++a2)
                    if (bstate[static_cast<std::size_t>(a2)])
                    wl.add(kRepStripId0 + a2,
                           WidgetRect{ps.BX(kRepStripItem[a2]), ps.BY(kRepStripItem[a2]), ps.W(36), ps.W(36)},
                           [this, ai, a2, hgi4] {
                               const bool ok = bx_.app.cmd.set_prisoner_action(
                                   {static_cast<std::uint32_t>(ai), a2 + 1,
                                    static_cast<std::uint32_t>(hgi4)}).ok;
                               bx_.cues.play(ok ? UiCue::Click : UiCue::Invalid);
                           });
            }
        }
    }
    // The team rows 121-129 (0x5E5E70 L628: L[+40] = id - 121, then with
    // a job card up 0x5B6900 the preferred person, else 0x417AF0 the hood's
    // sheet) and that sheet's five buttons 108-112.
    if (!clip.roster.empty() && !clip.show_skills &&
        (clip.report_tab < 0 || clip.book_open)) {
        const std::size_t lead = clip.roster[static_cast<std::size_t>(std::clamp(
            clip.roster_sel, 0, static_cast<int>(clip.roster.size()) - 1))];
        const std::vector<std::size_t> team = team_members(world, lead);
        // The hit pre-pass 0x58F810 L36-L38 tests the
        // rows only while the list is shown and the selected row's sheet flag
        // (+32) is down - `if (!rec[62] || row[32] || rec[32] <= 0)` skips
        // them - so with a hood's sheet up no row takes a press, the same row
        // or another. (The draw 0x46FD00 L462-L489 still paints the rows,
        // the sheet over them.)
        const std::size_t sheet = hood_sheet();
        for (std::size_t r = 0; sheet == SIZE_MAX && r < team.size(); ++r) {
            const std::size_t m = team[r];
            wl.add(kTeamRowId0 + static_cast<int>(r),
                   team_row_rect(ps, static_cast<int>(r)), [this, m] {
                       BookState& c = bx_.st;
                       // With a job card up the row SETS the
                       // card's person - 0x5B6900(1) writes +11820 = the
                       // row's person every time. With no card it opens the
                       // row's sheet: 0x417AF0(1) sets the row flag (+32),
                       // never clears it (the sheet goes through
                       // 107 below; 0x5E5E70 L628-L640).
                       if (c.order_pending >= 0) {
                           c.order_pref = m;
                           card_crew_cap(c, bx_.app.world);   // 0x5B6900(1)
                       } else {
                           c.team_sel = m;
                       }
                       bx_.cues.play(UiCue::Click);
                   });
        }
        // With no sheet up the list is shown (rec+62), so
        // 0x58F810 L41-L43 hit-tests 107 too, and 0x5E5E70 case 107 (@0x5E6198)
        // runs 0x417390(1): the list flag and the row's sheet flag go down
        // and, the lieutenant (rec+20) being there, the skills sheet comes up
        // (rec+50 = 1, +5203 = 1: the 103 toggle lit). The recode's list-shown
        // state is this block's; the skills sheet is show_skills.
        if (sheet == SIZE_MAX) {
            const auto& ll = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
            int w = ps.W(24), h = ps.W(24);
            if (ll && 21 < ll->size() && (*ll)[21].w > 0) {
                const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                w = static_cast<int>(static_cast<float>((*ll)[21].w) * sc);
                h = static_cast<int>(static_cast<float>((*ll)[21].h) * sc);
            }
            wl.add(kSheetBackId, WidgetRect{ps.BX(ui::kBWatermark), ps.BY(ui::kBWatermark), w, h},
                   [this] {
                       bx_.st.team_sel = SIZE_MAX;
                       bx_.st.show_skills = true;
                       bx_.cues.play(UiCue::Click);
                   });
        }
        if (const std::size_t m = sheet; m != SIZE_MAX) {
            // Widget 107 'k' (record +5060+1228 = 0x7A5F8C: (49,412),
            // LieutLeft fr21, hit while the list or a sheet is up, 0x58F810):
            // with the row's sheet flag up 0x5E5E70 calls 0x417780(1), which
            // takes the flag down and shows the team list again. Its arm with
            // no sheet up is above.
            {
                const auto& ll = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
                int w = ps.W(24), h = ps.W(24);
                if (ll && 21 < ll->size() && (*ll)[21].w > 0) {
                    const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                    w = static_cast<int>(static_cast<float>((*ll)[21].w) * sc);
                    h = static_cast<int>(static_cast<float>((*ll)[21].h) * sc);
                }
                wl.add(kSheetBackId, WidgetRect{ps.BX(ui::kBWatermark), ps.BY(ui::kBWatermark), w, h},
                       [this] {
                           bx_.st.team_sel = SIZE_MAX;
                           bx_.cues.play(UiCue::Click);
                       });
            }
            const auto hb = [&](int i) -> WidgetRect {
                return {ps.BX(ui::kBHoodBtn[i]), ps.BY(ui::kBHoodBtn[i]), ps.W(26), ps.W(25)};
            };
            wl.add(kHoodBtnId0, hb(0), [this, m] {
                if (hooks_.demote_member) hooks_.demote_member(m);
                bx_.st.team_sel = SIZE_MAX;
                bx_.cues.play(UiCue::Click);
            });
            wl.add(kHoodBtnId0 + 1, hb(1), [this, m] { confirm_fire(m, false); });
            wl.add(kHoodBtnId0 + 2, hb(2), [this, m] { confirm_fire(m, true); });
            wl.add(kHoodBtnId0 + 3, hb(3), [this, m] {
                if (hooks_.promote_member) hooks_.promote_member(m);
                bx_.st.team_sel = SIZE_MAX;
                bx_.cues.play(UiCue::Click);
            });
            // U13: 'p' (112) toggles the hood clip (0x5E5E70 L392-L404); the old
            // +$5 / -$5 steps (left / right click, the pay_step) are gone.
            wl.add(kHoodBtnId0 + 4, hb(4), [this, m] {
                hood_clip_toggle(bx_, m);
                bx_.cues.play(UiCue::Click);
            });
        }
    }
}

// The book's right-click verbs (the page consumes pointer input while
// open): the card's PAY slot decrements (pay editor; -$5), then the
// MEN spinner decrements ("right click to decrease").
void GangPage::confirm_fire(std::size_t ent, bool kill) const {
    char msg[128];
    std::snprintf(msg, sizeof(msg), "Do you really want to %s %s?",
                  kill ? "kill" : "sack",
                  bx_.wq.member_label(ent, bx_.st.roster).c_str());
    bx_.confirm.active = true;
    bx_.confirm.text = msg;
    bx_.confirm.on_yes = [this, ent, kill]() {
        if (kill) {
            bx_.app.cmd.kill_member({static_cast<std::uint32_t>(ent)});
            bx_.cues.play(UiCue::Message);
        } else {
            bx_.app.cmd.dismiss({static_cast<std::uint32_t>(ent)});
            bx_.cues.play(UiCue::Click);
        }
        bx_.st.team_sel = SIZE_MAX;
    };
    bx_.cues.play(UiCue::Click);
}

bool GangPage::right_click(const PageSpace& ps, float x, float y) const {
    BookState& clip = bx_.st;
    const PageSpace& cps = ps;
    const float click_x = x, click_y = y;
    // UI-PAYCLIP (U11.3): the card's Pay button no longer steps -$5 on a right
    // click; its editor is the money clip (106 'j', spinner 161 steps down).
    // U13: nor does the hood sheet's (112 'p', its clip's 163).
    if (clip.order_pending >= 0 && !clip.saveload && !clip.news &&
        clip.left_mode == BookLeft::Gang && clip.book_open) {
        const WidgetRect men = jc_rect(bx_.app.assets, cps, ui::kBJcMen, 103);
        if (ui::point_in_rect(click_x, click_y, men.x, men.y, men.w, men.h)) {
            // 0x5B1600 - one down while the spinner is above 0
            // (crew > 1); no wrap.
            if (clip.opt_crew > 1) {
                --clip.opt_crew;
                bx_.cues.play(UiCue::Click);
            }
            return true;
        }
    }
    return false;
}

void GangPage::draw(const BookPaint& p, float mx, float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] const WorldQueries& wq = bx_.wq;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    [[maybe_unused]] const auto& ui_font = a.ui_font;
    [[maybe_unused]] const auto& tip_font = a.tip_font;
    [[maybe_unused]] const auto& tooltips = a.tooltips;
    [[maybe_unused]] const auto& pal = a.pal;
    [[maybe_unused]] const auto& mg_ll = a.mg_ll;
    [[maybe_unused]] const auto& mg_ll1 = a.mg_ll1;
    [[maybe_unused]] const auto& mg_lr = a.mg_lr;
    [[maybe_unused]] const auto& mg_cb = a.mg_cb;
    [[maybe_unused]] const auto& names_dat = a.names_dat;
    [[maybe_unused]] const Rgba kInk = bx_.inks.ink;
    [[maybe_unused]] const Rgba kInkBlue = bx_.inks.blue;
    [[maybe_unused]] const Rgba kInkRed = bx_.inks.red;
    const ui::PageProbe mouse_on{ps, mx, my};
    [[maybe_unused]] const DragPayload& drag = sh_.drag;
    static const Inbox kNoInbox{};
    [[maybe_unused]] const Inbox& inbox = hooks_.inbox ? *hooks_.inbox : kNoInbox;
    const auto clip_portrait = [this](std::size_t ent_idx) -> const assets::Sprite* {
        return hooks_.portrait ? hooks_.portrait(ent_idx) : nullptr;
    };
    const auto bk = [&](const std::optional<assets::SpriteBank>& b)
        -> const std::optional<assets::SpriteBank>& { return p.bk(b); };
    // ---- gang page (left, mode 3) ----
    // PRE-WEEK PLANNING surfaces (week_plan.h contract): the held plan
    // is edited here while World::planning() — booked-order rows with
    // remove chips, per-tab count badges, and the begin-week gate.
    const int plan_hgi = human_gang_idx(world);
    const core::WeekPlan* plan =
        (world.planning() && plan_hgi >= 0)
            ? &world.week_plan(static_cast<std::size_t>(plan_hgi))
            : nullptr;
    // Row label: order verb + destination cell / person-target initial.
    const auto plan_row_label =
        [&](const core::CapturedOrder& c) -> std::string {
        std::string s = core::order_name(c.order.kind);
        if (c.order.target_index1 > 0) {
            const auto& pall = world.entities().all();
            const std::size_t ti =
                static_cast<std::size_t>(c.order.target_index1) - 1;
            const std::string nm =
                ti < pall.size() ? wq.person_name(pall[ti]) : std::string();
            if (!nm.empty())
                s += std::string(" ") + nm[0] + ".";
        } else if (c.order.dest_col != 0xFFFF) {
            // U1: the rolodex row's target detail is
            // the venue name / street form, never raw cells.
            s += " - " + wq.place_label(c.order.dest_col, c.order.dest_row);
        }
        // The booked card's option letters + crew count (the
        // rolodex readout — P priority, V private, R repeat, W wait).
        std::string opts;
        if (c.order.flags & core::kOrderAggressive) opts += 'P';
        if (c.order.flags & core::kOrderAreaSmall) opts += 'V';
        if (c.order.flags & core::kOrderWeeklyRepeat) opts += 'R';
        if (c.order.flags & core::kOrderNoDistract) opts += 'W';
        if (c.order.crew > 1)
            opts += 'x' + std::to_string(
                              static_cast<unsigned>(c.order.crew));
        if (!opts.empty()) s += " [" + opts + "]";
        return s;
    };
    // Clip a row label to a page-space column width (".." tail).
    const auto plan_fit = [&](const std::string& s,
                              int w640) -> std::string {
        if (!ui_font || ui_font->text_width(s, ps.ts) <= ps.W(w640))
            return s;
        std::string t = s;
        while (t.size() > 1 &&
               ui_font->text_width(t + "..", ps.ts) > ps.W(w640))
            t.pop_back();
        return t + "..";
    };
    // `nick' surname, the retail row and job-card form ('Silent'
    // Bassett, capture sweep17_*), from the card's own name source.
    const auto nick_sur = [&](const core::Entity& m) -> std::string {
        std::string fore, nick, sur;   // T1: retail's getters (WorldQueries::person_triple)
        if (!wq.person_triple(m, fore, nick, sur)) return wq.person_name(m);
        if (sur.empty()) sur = fore;
        return nick.empty() ? sur : "'" + nick + "' " + sur;
    };
    p.putB(mg_ll, 30, ui::kBRosterBase);       // roster strip base
    // Roster strip t0 (QA7-03; the retail state model, mgmt spec §2.2 +
    // §4.1): fr30 ships EVERY slot card authored OCCUPIED — a generic
    // hood portrait is baked into the base art. Per-item states: an
    // occupied unselected slot draws NOTHING (the baked card IS the
    // occupied look), the selected slot draws the red-wrap card fr63+i,
    // and an EMPTY slot draws the fr71+i cover plate that hides the
    // baked face. Items are hotspot-authored (fr63 −5,−5 overhang,
    // fr71 +1,0 inset) — put_hot, the original piece-strip draw.
    // W-D: the 800 t0 item table is non-uniform — resolve per rung.
    const auto roster_item_xy = [&](int i, int* wx, int* wy) {
        if (ps.hi) {
            *wx = ps.ox + static_cast<int>(ui::kRosterItemX8 * ps.s);
            *wy = ps.oy + static_cast<int>(ui::kRosterItemY8[i] * ps.s);
        } else {
            *wx = ps.X(ui::kRosterItemX6);
            *wy = ps.Y(ui::kRosterItemY6[i]);
        }
    };
    // 0x46FD00 L152-164 draws NO faces on the tabs: the baked hood of
    // fr30 (and of the red-wrap fr63+i) IS the occupied look. The W-E member
    // portraits were an invention (pale opaque boxes over the art). Every
    // occupied tab carries its 13-state time pie, empty or not (v91[i] != 2).
    const int plan_g = human_gang_idx(world);
    for (std::size_t i = 0; i < 8; ++i) {
        int wx = 0, wy = 0;
        roster_item_xy(static_cast<int>(i), &wx, &wy);
        if (i < clip.roster.size()) {
            if (static_cast<int>(i) == clip.roster_sel)
                p.put_at(mg_ll, 63 + i, wx, wy, true);
            const int t = plan && plan_g >= 0
                              ? world.team_time_used(
                                    static_cast<std::size_t>(plan_g),
                                    clip.roster[i])
                              : 0;
            const ui::B pie{17, ui::kRosterPieY6[i], 22, ui::kRosterPieY8[i]};
            p.put_hotB(mg_ll1,
                       (ps.hi ? 67u : 66u) +
                           static_cast<std::size_t>(ui::card_dial_state(t)),
                       pie);
        } else {
            p.put_at(mg_ll, 71 + i, wx, wy, true);
        }
    }
    // ---- the person card (Team Details Panel) — W-B (rows 2/6/7/8):
    // the AUTHORED plate composition. The
    // fr29 card plate carries the banner strip, the 3-row ruled name
    // box, the portrait pane, the baked hat/revolver/truck icon band,
    // the dial ring and the money box — content prints INTO the baked
    // furniture (the retail composition model; the old floating
    // text/digits on bare paper are gone). Drawn after the category
    // column + spine, the 0x46FD00 record order (the card plate
    // overlays the column's left band).
    p.putB(mg_ll1, 29, ui::kBCardPlate);
    if (!clip.roster.empty()) {
        const std::size_t ei = clip.roster[static_cast<std::size_t>(
            std::clamp(clip.roster_sel, 0,
                       static_cast<int>(clip.roster.size()) - 1))];
        const core::Entity& e = world.entities().all()[ei];
        // The member portrait, then the photo slip with its baked paperclip
        // over it (0x46FD00 L257-258). The drag registrar mirrors the
        // portrait rect.
        if (const goc::assets::Sprite* pt = clip_portrait(ei))
            draw_sprite_scaled(out, *pt, ps.BX(ui::kBCardPort),
                               ps.BY(ui::kBCardPort),
                               ps.W(ui::kCardPortS),
                               ps.W(ui::kCardPortS));
        p.put_hotB(mg_ll1, 1, ui::kBCardSlip);
        // TIME DIAL (pieceN fr30+state at the baked ring): "fills
        // with red as the week is allocated" (37); the
        // state reads the team's +0x174 GroupTime share (0x5FF5E0).
        {
            const int used =
                plan ? world.team_time_used(static_cast<std::size_t>(plan_hgi), ei)
                     : 0;
            p.putB(mg_ll1,
                 30 + static_cast<std::size_t>(
                          ui::card_dial_state(used)),
                 ui::kBCardDial);
        }
        // Banner = the TEAM name (34: "the team name above the
        // lieutenant's own name"; rec 0x7A5B30). Boss teams carry the
        // gang name; a hood shows his leader's team.
        {
            std::string team;
            std::size_t leader = ei;
            if (e.raw_tag != 28 && e.raw_tag != 31 &&
                e.crew_leader_index1 != 0)
                leader = e.crew_leader_index1 - 1;
            const core::Entity& le = world.entities().all()[leader];
            const int hg3 = human_gang_idx(world);
            // UI-TEAMNAME: a lieutenant's line is his +352 name (0x687170,
            // "No name" when unset), the edit text while the line holds him.
            const bool line = clip.team_ent != SIZE_MAX && clip.team_ent == leader;
            if (le.raw_tag == 31) {
                if (hg3 >= 0)
                    team = world.gangs()[static_cast<std::size_t>(hg3)]
                               .name;
            } else if (line) {
                team = clip.team_text;
            } else if (le.raw_tag == 28) {
                team = le.team_name.empty() ? std::string("No name") : le.team_name;
            }
            if (team.empty() && !line && hg3 >= 0)
                team = world.gangs()[static_cast<std::size_t>(hg3)].name;
            p.textB(ui::kBCardBanner, team, kInk);
            // UI-TEAMNAME-B: the caret (0x5FA7B0 L46-62) while the line
            // has the keyboard: flipped every 500 ms of the book clock, a
            // 2-px bar the text's height in its ink at column x - 2 (x 0 at
            // column 0). The recode's old fixed "_" is gone.
            if (line && clip.team_focus) {
                if (clip.clock_ms > clip.team_blink_ms) {
                    clip.team_blink_ms = clip.clock_ms + 500;
                    clip.team_caret_on = !clip.team_caret_on;
                }
                if (clip.team_caret_on && ui_font) {
                    const int cx = ps.BX(ui::kBCardBanner) + team_caret_x(bx_, ps.ts);
                    fill_rect(out, cx, ps.BY(ui::kBCardBanner) + p.text_dy(),
                              std::max(1, static_cast<int>(2.0f * ps.ts)),
                              ui_font->line_height(ps.ts), kInk);
                }
            }
        }
        // The three name rows: first / 'nick' / last (the 0x5FF5E0
        // name triple into the baked ruled box; the nickname from the
        // authored Names.dat pool, the retail card's own quote form).
        // NO rank word and NO location line on the card (rank reads
        // from the roster context, location is map
        // highlight + street grammar elsewhere).
        if (names_dat) {
            std::string fore, nick, sur;   // T1: retail's getters (vt+0x70 / +0x74, 0x461AF0)
            (void)wq.person_triple(e, fore, nick, sur);
            p.textB(ui::kBCardName[0], fore, kInk);
            if (!nick.empty())
                p.textB(ui::kBCardName[1], "'" + nick + "'", kInk);
            if (!sur.empty()) p.textB(ui::kBCardName[2], sur, kInk);
        } else {
            p.textB(ui::kBCardName[0],
                  std::string(e.raw_tag == 31   ? "Boss "
                              : e.raw_tag == 28 ? "Lieutenant "
                                                : "Hood ") +
                      std::to_string(clip.roster_sel + 1),
                  kInk);
        }
        // $pay / $demand stacked on the fr65 money plate (red
        // when the demand outstrips the pay). The gang wage ladder
        // (full/half/none — ledger.pay_level) is the recode's pay
        // model; the demand is the member's wage bill line.
        p.putB(mg_ll1, 65, ui::kBCardMoneyPlate);
        {
            const int demand =
                e.wage > 0 ? static_cast<int>(e.wage) : 40;
            const int hg3 = human_gang_idx(world);
            const int lvl =
                hg3 >= 0
                    ? world.gangs()[static_cast<std::size_t>(hg3)]
                          .ledger.pay_level
                    : 2;
            const int pay =
                lvl >= 2 ? demand : (lvl == 1 ? demand / 2 : 0);
            char m1[16], m2[16];
            std::snprintf(m1, sizeof(m1), "$%d", pay);
            std::snprintf(m2, sizeof(m2), "$%d", demand);
            const Rgba mink = pay < demand ? kInkRed : kInk;
            p.textB(ui::kBCardPay, m1, mink);
            p.textB(ui::kBCardDemand, m2, mink);
        }
        // Count digits on the baked icon band: hoods in the team /
        // weapons / vehicles. Weapons+vehicles read the gang
        // armoury stock (per-person carried weapons = the register-F
        // reduction of record).
        if (mg_ll1) {
            const int hg3 = human_gang_idx(world);
            long weapons = 0, vehicles = 0;
            if (hg3 >= 0) {
                const std::int32_t* ar =
                    world.armory(static_cast<std::size_t>(hg3));
                static const int kWpnSlots[6] = {0, 1, 2, 4, 6, 7};
                static const int kVehSlots[3] = {3, 8, 9};
                for (int ws : kWpnSlots) weapons += ar[ws];
                for (int vs : kVehSlots) vehicles += ar[vs];
            }
            const assets::SpriteBank& dg = *bk(mg_ll1);
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[0]),
                        ps.BY(ui::kBCardDigit[0]), ps.W(18), ps.W(13),
                        ui::team_size(world.entities().all(), ei),
                        false, ps.s);
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[1]),
                        ps.BY(ui::kBCardDigit[1]), ps.W(18), ps.W(13),
                        weapons, false, ps.s);
            draw_digits(out, dg, 43, ps.BX(ui::kBCardDigit[2]),
                        ps.BY(ui::kBCardDigit[2]), ps.W(18), ps.W(13),
                        vehicles, false, ps.s);
        }
        // Captivity STATE plate (★correction of [MSS] §4.1's
        // "order-book icon pair"): LieutLeft fr28 = face behind bars
        // (arrested/jailed), fr29 = person tied to a chair (kidnapped)
        // — "If any member of the team has been kidnapped or arrested,
        // they are shown as a person tied to a chair or a face behind
        // bars respectively". Empty paper otherwise; the plate
        // is not a button (U3 root cause: it used to be the only
        // orders-mode toggle).
        {
            bool captive_kidnap = false;
            for (const auto& ab : world.orders().abductions())
                if (ab.captive_index1 ==
                    static_cast<std::uint32_t>(ei) + 1) {
                    captive_kidnap = true;
                    break;
                }
            if (e.arrested || e.custody || e.jail_weeks > 0)
                p.putB(mg_ll, 28, ui::kBCaptivity);
            else if (captive_kidnap)
                p.putB(mg_ll, 29, ui::kBCaptivity);
        }
        // Retail prints no status or planning text on this page (no
        // such string in the exe); clip.order_status stays a log value.
        // The selected member's booked entries (indices into the full
        // WeekPlan.entries vector — plan_remove takes these).
        std::vector<std::size_t> plan_mine;
        if (plan) {
            for (std::size_t k = 0; k < plan->entries.size(); ++k)
                if (plan_entry_is_team(world, plan->entries[k], ei))
                    plan_mine.push_back(k);
        }
        {
            // The lower-left plate is ALWAYS the team notepad (fr2 and
            // its dog-ear fr21, 0x46FD00 L465-481): the team's names (rows
            // +1242, colour 136), or the skill sheet with the crowd button
            // (L292-304). Orders mode keeps it (capture sweep17_*):
            // the job card sits above it. W-D: the authored 800 berths (fr2
            // (44,340), rows (88,359) pitch 16).
            // A report (not Recruit) hides the notepad for its card.
            const bool rolodex =
                clip.report_tab >= 0 && clip.report_tab < 5 && !clip.book_open;
            if (rolodex) {
                const ReportCard rc = report_card(bx_);
                const auto& mg_lwl_ = a.mg_lwl;
                p.put_hotB(a.mg_lwl1, 0, kRepPlate);
                p.put_hotB(mg_lwl_, rc.idx > 0 ? 26u : 44u, kRepPrev);
                p.put_hotB(mg_lwl_, rc.idx + 1 < rc.count ? 24u : 43u, kRepNext);
                if (clip.report_tab == 0)
                    p.put_hotB(mg_lwl_, rc.plan_entry != SIZE_MAX ? 28u : 30u, kRepEdit);
                // 228 Retry Order: state 2 when 0x4AF490 says no.
                if (clip.report_tab == 1) {
                    const bool on = rc.result != SIZE_MAX &&
                                    retry_verb(clip, world, world.orders().result_log()[rc.result],
                                               nullptr) != nullptr;
                    p.put_hotB(mg_lwl_, on ? 37u : 39u, kRepRetry);
                }
                // 0x46FD00 L220-247: the Interrogate card above the rolodex.
                if (rc.told) {
                    p.put_hotB(a.mg_lwl1, 17, kRepTold);
                    if (rc.told_cursor > 0) p.put_hotB(mg_lwl_, 31, kRepToldPrev);
                    if (rc.told_cursor + 1 < rc.told_count) p.put_hotB(mg_lwl_, 34, kRepToldNext);
                    const Rgba c87t = (*a.pal)[87];
                    if (rc.told_person != SIZE_MAX) {
                        if (hooks_.portrait)
                            if (const assets::Sprite* port = hooks_.portrait(rc.told_person))
                                draw_sprite_scaled(out, *port, ps.BX(kRepToldPortrait), ps.BY(kRepToldPortrait),
                                                   ps.W(64), ps.W(64));
                        for (int r = 0; r < 3; ++r)
                            if (!rc.told_rows[static_cast<std::size_t>(r)].empty())
                                p.textB(kRepToldName[r], rc.told_rows[static_cast<std::size_t>(r)], c87t);
                    } else {
                        p.textB(kRepToldPlace, rc.told_rows[0], c87t);
                    }
                }
                const Rgba c87 = (*a.pal)[87];
                if (rc.person != SIZE_MAX) {
                    if (hooks_.portrait)
                        if (const assets::Sprite* port = hooks_.portrait(rc.person))
                            draw_sprite_scaled(out, *port, ps.BX(kRepPortrait), ps.BY(kRepPortrait),
                                               ps.W(64), ps.W(64));
                    p.put_hotB(mg_ll1, 23, kRepFrame);
                    for (int r = 0; r < 4; ++r)
                        if (!rc.rows[static_cast<std::size_t>(r)].empty())
                            p.textB(kRepRowB[r], rc.rows[static_cast<std::size_t>(r)], c87);
                    p.put_hotB(mg_lwl_, 40, kRepClose);
                } else {
                    for (int r = 0; r < 5; ++r)
                        if (!rc.rows[static_cast<std::size_t>(r)].empty())
                            p.textB(kRepRowA[r], plan_fit(rc.rows[static_cast<std::size_t>(r)],
                                                          r == 4 ? 175 : 168), c87);
                }
            } else {
                p.putB(mg_ll1, 2, ui::kBSquadPlate);
                p.put_hotB(mg_ll, 21, ui::kBWatermark);
            }
            const int sq_y0 = ps.hi ? ui::kBSquadRow0.y8 : ui::kBSquadRow0.y6;
            const int sq_p = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
            // Row helper in WINDOW space over the authored grid (the
            // ROW COORDS below are grid indices, not 640-space ys).
            const auto sq_text = [&](int col_x, int row, int dy,
                                     const std::string& t, Rgba ink) {
                if (ui_font)
                    ui_font->draw(
                        out, ps.ox + static_cast<int>(col_x * ps.s),
                        ps.oy + p.text_dy() +
                            static_cast<int>((sq_y0 + row * sq_p + dy) * ps.s),
                        t, ink, ps.ts);
            };
            if (clip.report_tab >= 0 && !clip.book_open) {
                // Drawn above, on the card.
            } else if (!clip.show_skills) {
                // Rows: colour 136, 181 on the chosen one (+97, 0x46FD00 L481).
                const std::vector<std::size_t> team = team_members(world, ei);
                const std::size_t picked =
                    clip.order_pending >= 0 ? clip.order_pref : clip.team_sel;
                const int pitch = ps.hi ? ui::kSquadRowPitch8 : ui::kSquadRowPitch6;
                for (std::size_t r = 0; r < team.size(); ++r) {
                    const int dy = static_cast<int>(r) * pitch;
                    const ui::B row{ui::kBTeamRow0.x6,
                                    static_cast<short>(ui::kBTeamRow0.y6 + dy),
                                    ui::kBTeamRow0.x8,
                                    static_cast<short>(ui::kBTeamRow0.y8 + dy)};
                    p.textB(row, nick_sur(world.entities().all()[team[r]]),
                            pal ? (*pal)[team[r] == picked ? 181 : 136] : kInk);
                }
                // The hood's sheet (0x46FD00 L491-513).
                if (clip.team_sel != SIZE_MAX && !clip.book_open &&
                    std::find(team.begin(), team.end(), clip.team_sel) != team.end()) {
                    const core::Entity& h = world.entities().all()[clip.team_sel];
                    p.put_hotB(mg_ll1, 54, ui::kBDetailPlate);
                    if (const goc::assets::Sprite* pt = clip_portrait(clip.team_sel))
                        draw_sprite_scaled(out, *pt, ps.BX(ui::kBHoodPort),
                                           ps.BY(ui::kBHoodPort),
                                           ps.W(ui::kCardPortS), ps.W(ui::kCardPortS));
                    p.put_hotB(mg_ll1, 1, ui::kBHoodSlip);
                    if (names_dat) {
                        std::string hf, nk, hs;   // T1: retail's getters
                        (void)wq.person_triple(h, hf, nk, hs);
                        p.textB(ui::kBHoodName[0], hf, kInk);
                        if (!nk.empty())
                            p.textB(ui::kBHoodName[1], "'" + nk + "'", kInk);
                        if (!hs.empty()) p.textB(ui::kBHoodName[2], hs, kInk);
                    }
                    p.put_hotB(mg_ll1, 65, ui::kBHoodMoney);
                    // The card's own effective wage (wage-0 members read $40).
                    const int hwage = h.wage > 0 ? static_cast<int>(h.wage) : 40;
                    p.textB(ui::kBHoodPay, "$" + std::to_string(hwage), kInk);
                    p.textB(ui::kBHoodDemand, "$" + std::to_string(hwage), kInk);
                    for (int hb = 0; hb < 5; ++hb) {
                        const ui::B& bb = ui::kBHoodBtn[hb];
                        // U13: 'p' reads lit while its clip is open (+5211 = 1,
                        // 0x46FD00 L504).
                        const bool hov = ui::point_in_rect(mx, my, ps.BX(bb), ps.BY(bb),
                                                           ps.W(26), ps.W(25)) ||
                                         (hb == 4 && clip.pay_clip_hood &&
                                          clip.pay_clip_ent == clip.team_sel);
                        p.put_hotB(mg_ll, static_cast<std::size_t>(ui::kHoodBtnFr[hb] + (hov ? 1 : 0)),
                                   bb);
                    }
                }
            } else {
                // The skill sheet (0x46FD00 L294-L460): label rows +304 +
                // 24i, half-star rows of 0x601E80, LL1 fr3 full / fr4 half at
                // (166 + 14n, 278 + 13r) / (202 + 19n, 358 + 16r) (+568 ..).
                for (int i = 0; i < 11; ++i) {
                    const ui::B lb{70, static_cast<short>(282 + 13 * i), 88,
                                   static_cast<short>(359 + 16 * i)};
                    p.textB(lb, kSkillNames[i], kInk);
                    const int hs = hp_half_stars(i, hp_skill(e, i));
                    for (int n = 0; n < hs / 2 + (hs & 1); ++n) {
                        const ui::B st{static_cast<short>(166 + 14 * n),
                                       static_cast<short>(278 + 13 * i),
                                       static_cast<short>(202 + 19 * n),
                                       static_cast<short>(358 + 16 * i)};
                        p.put_hotB(mg_ll1, n < hs / 2 ? 3u : 4u, st);
                    }
                }
            }
        }
        // The Clipboard (0x473150), drawn after the page and before
        // the job card.
        clipboard_draw(bx_, p, mx, my);
        // U9.1: Set Up Business's type picker (0x473A70), after the Clipboard.
        if (clip.setup.open) {
            const SetupPicker& sp = clip.setup;
            p.put_hotB(a.mg_cb, 244, ui::kBOrdBackdrop);
            p.put_hotB(a.mg_cb, 254, ui::kBOrdListPlate);
            p.put_hotB(a.mg_cb, 229, kSetupStrip);
            for (int i = 0; i < kSetupCats; ++i) {
                const int st = sp.cat_state[static_cast<std::size_t>(i)];
                if (st == 1) p.put_hotB(a.mg_cb, 230u + static_cast<unsigned>(i), setup_tab_b(i));
                else if (st == 2) p.put_hotB(a.mg_cb, 235u + static_cast<unsigned>(i), setup_tab_b(i));
            }
            const auto over = [&](const WidgetRect& r) {
                return ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h);
            };
            if (setup_can_up(sp))
                p.put_hotB(a.mg_cb,
                           clip.lmb && over(piece_rect(a, ps, a.mg_cb, kSetupUp, 240)) ? 242u : 240u,
                           kSetupUp);
            if (setup_can_down(sp))
                p.put_hotB(a.mg_cb,
                           clip.lmb && over(piece_rect(a, ps, a.mg_cb, kSetupDown, 241)) ? 243u : 241u,
                           kSetupDown);
            if (a.pal) {
                const auto& rows = sp.rows();
                for (int i = 0; i < kSetupRows && sp.scroll + i < static_cast<int>(rows.size()); ++i) {
                    // 0x5420B0 L24-L35: state 1 = pressed on (the id under
                    // the mouse with the button down), 2 = the selection.
                    int ink = 87;
                    if (clip.lmb && over(setup_row_rect(ps, i))) ink = 181;
                    if (sp.sel == sp.scroll + i) ink = 3;
                    p.textB(setup_row_b(i), rows[static_cast<std::size_t>(sp.scroll + i)].name,
                            (*a.pal)[static_cast<std::uint8_t>(ink)]);
                }
            }
        }
        // ---- the job card (0x4735E0, primary 3). Retail's order panel
        // is this card over the team notepad.
        if (clip.book_open) {
            const bool editing = clip.order_pending >= 0;
            clip.card_idx = std::clamp(
                clip.card_idx, 0,
                std::max(0, static_cast<int>(plan_mine.size()) - 1));
            const bool browsing = !editing && plan && !plan_mine.empty();
            if ((editing || browsing) && a.mg_os1) {
                const auto hov = [&](const ui::B& b, std::size_t fr) {
                    const WidgetRect r = jc_rect(a, ps, b, fr);
                    return ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h);
                };
                // piece3: state 0 normal, 1 lit, 2 disabled.
                const auto piece3 = [&](const ui::B& b, std::size_t f0,
                                        std::size_t f1, std::size_t f2, int st) {
                    p.put_hotB(a.mg_os, st == 2 ? f2 : st == 1 ? f1 : f0, b);
                };
                std::uint32_t card_flags = 0;
                int card_kind = clip.order_pending, crew = clip.opt_crew;
                const core::CapturedOrder* ce =
                    browsing ? &plan->entries[plan_mine[static_cast<std::size_t>(
                                   clip.card_idx)]]
                             : nullptr;
                if (ce) {
                    card_flags = ce->order.flags;
                    card_kind = static_cast<int>(ce->order.kind);
                    crew = ce->order.crew;
                } else {
                    crew = clip.opt_crew;   // Drawn as it stands
                }
                const bool prio = ce ? (card_flags & core::kOrderAggressive) != 0
                                     : clip.opt_priority;
                const bool priv = ce ? (card_flags & core::kOrderAreaSmall) != 0
                                     : clip.opt_private;
                const bool rep = ce ? (card_flags & core::kOrderWeeklyRepeat) != 0
                                    : clip.opt_repeat;
                const bool wait = ce ? (card_flags & core::kOrderNoDistract) != 0
                                     : clip.opt_wait;
                p.put_hotB(a.mg_os1, 3, ui::kBJobCard);
                if (editing)
                    piece3(ui::kBJcCancel, 0, 5, 10,
                           hov(ui::kBJcCancel, 0) ? 1 : 0);
                else
                    piece3(ui::kBJcEdit, 56, 57, 58,
                           hov(ui::kBJcEdit, 56) ? 1 : 0);
                piece3(ui::kBJcPrio, 1, 6, 11, prio ? 1 : 0);
                if (kind_has_public_private(card_kind))
                    piece3(ui::kBJcSpec, 2, 7, 12, priv ? 1 : 0);
                else
                    piece3(ui::kBJcSpec, 93, 94, 95,
                           kind_has_repeat(card_kind) ? (rep ? 1 : 0) : 2);
                piece3(ui::kBJcWait, 3, 8, 13, wait ? 1 : 0);
                if (editing)
                    piece3(ui::kBJcConfirm, 4, 9, 14,
                           !clip.target_staged ||
                                   (card_kind ==
                                        static_cast<int>(core::OrderKind::SetUpBusiness) &&
                                    !setup_ready(clip, world))
                               ? 2
                           : hov(ui::kBJcConfirm, 4) ? 1
                                                     : 0);
                else {
                    const int n = static_cast<int>(plan_mine.size());
                    piece3(ui::kBJcPrev, 47, 49, 51, clip.card_idx > 0 ? 0 : 2);
                    piece3(ui::kBJcNext, 48, 50, 52,
                           clip.card_idx + 1 < n ? 0 : 2);
                }
                p.put_hotB(a.mg_os,
                           103 + static_cast<std::size_t>(std::max(1, crew) - 1),
                           ui::kBJcMen);
                // The back sheet with its paperclip. Deliberate deviation: 0x4735E0
                // L73 draws it AFTER the text, and at 800 the clip's tip then hides
                // the row's opening quote and touches its first letter (user report).
                // Drawn before the text; the 640 berths do not overlap either way.
                p.putB(a.mg_os1, 2, ui::kBJobSheet);
                // The four rows (colour 87): the member, the order, the target
                // or the retail prompt (0x5B6DA0 family; reduction: the prompt
                // keys on the recode's target class), the cost.
                int row = 0;
                const auto card_row = [&](const std::string& t) {
                    p.textB(ui::kBJobLine[row++], plan_fit(t, ui::kJcTextW6),
                            kInkBlue);
                };
                card_row(nick_sur(
                    ce && ce->unit_index1 > 0
                        ? world.entities().all()[ce->unit_index1 - 1]
                    : card_pref(clip, world, ei) != SIZE_MAX
                        ? world.entities().all()[clip.order_pref]
                        : e));
                // U9.3: an open Recruit card names its class on line 2
                // (0x5BB4C0 / 0x5B10E0 -> 0x5BB570).
                const bool setup_card =
                    !ce && card_kind == static_cast<int>(core::OrderKind::SetUpBusiness);
                if (!ce && card_kind == static_cast<int>(core::OrderKind::Recruit))
                    card_row(recruit_class_caption(clip.recruit_class));
                else if (setup_card)
                    // U9.1: 0x5B82F0 L43-L46 / L68-L70: the type's name once a
                    // site holds, else "Set up business".
                    card_row(clip.setup.kind >= 0 && clip.target_staged ? clip.setup.name
                                                                        : "Set up business");
                else
                    card_row(core::order_name(static_cast<core::OrderKind>(card_kind)));
                if (ce) {
                    if (ce->order.target_index1 > 0)
                        card_row(wq.person_rank_name(
                            static_cast<std::size_t>(ce->order.target_index1) - 1));
                    else if (ce->order.dest_col != 0xFFFF)
                        card_row(wq.place_label(ce->order.dest_col,
                                                ce->order.dest_row));
                    if (ce->order.kind == core::OrderKind::AdjustProtection) {
                        // U9: +28 is the level here, not a cost (0x5B3440
                        // type 5: the level caption on the fourth line).
                        row = 3;
                        card_row(prot_level_caption(ce->order.money));
                    } else if (ce->order.money > 0)
                        card_row("Cost $" + std::to_string(ce->order.money));
                } else if (setup_card) {
                    // U9.1: a site: line 3 "Behind %s" for an illegal type
                    // (0x5B8B90, the front's name) else blank, line 4 "Cost
                    // $%i" (0x5B82F0 L74-L83); no site: "Select location".
                    if (clip.setup.kind >= 0 && clip.target_staged) {
                        // U12: the site is the block centre; the name is its
                        // front's (0x69DAB0 -> +12632 / +12636, game::setup_front;
                        // the booked order carries it at +70 / +72, S37).
                        int front_c = clip.target_fc, front_r = clip.target_fr;
                        if (clip.setup.mode == 2 && world.grid())
                            game::setup_front(*world.grid(), world.entities().all(),
                                              human_gang_idx(world), clip.target_fc,
                                              clip.target_fr, &front_c, &front_r);
                        if (clip.setup.mode == 2)
                            card_row("Behind " + wq.cell_place_name(front_c, front_r));
                        row = 3;
                        const std::int32_t q = setup_quote(world, clip.setup, clip.target_fc,
                                                           clip.target_fr);
                        if (q > 0) card_row("Cost $" + std::to_string(q));
                    } else {
                        card_row("Select location");
                    }
                } else if (clip.target_staged) {
                    card_row(ui::area_pick_mode(card_kind) != 0 &&
                                     !clip.area_sel.empty()
                                 ? std::string("Territory selected")
                             : clip.target_victim != SIZE_MAX
                                 ? wq.person_rank_name(clip.target_victim)
                                 : wq.place_label(clip.target_fc, clip.target_fr));
                    // The staged purchase's price (0x5271C0 quote).
                    if (card_kind ==
                        static_cast<int>(core::OrderKind::BuyPremises)) {
                        const std::int32_t q =
                            wq.buy_quote_at(clip.target_fc, clip.target_fr);
                        if (q > 0) card_row("Cost $" + std::to_string(q));
                    }
                    // U9.4: Donate's amount on the fourth line (0x5B8920
                    // L95-L99: "$%i").
                    if (card_kind == static_cast<int>(core::OrderKind::DeliverMoney)) {
                        const std::int32_t q =
                            wq.donate_quote_at(clip.target_fc, clip.target_fr);
                        if (q > 0) {
                            row = 3;
                            card_row("$" + std::to_string(q));
                        }
                    }
                    // U9: the level caption on the fourth line (0x5B7250 at
                    // the open, 0x5B1600 on each step; record +226).
                    if (card_kind ==
                        static_cast<int>(core::OrderKind::AdjustProtection)) {
                        row = 3;
                        card_row(prot_level_caption(clip.prot_level));
                    }
                } else {
                    const auto tc = game::stage_target_class(
                        static_cast<core::OrderKind>(card_kind));
                    card_row(ui::area_pick_mode(card_kind) != 0
                                 ? "Select territory"
                             : tc == game::StageTargetClass::Person
                                 ? "Select person"
                                 : "Select location");
                }
            }
        }
    } else {
        p.put_hotB(mg_ll, 21, ui::kBWatermark);   // "no lieutenant" dog-ear
        p.text(62, 46, "No field units", kInk);
    }
    // The five card ACTION buttons (★correction of the
    // [MSS] "skill-tab" label: sack / kill / demote /
    // team-attributes toggle / edit pay). piece3 triplets — the +1
    // frame is the authored lit face (hover/active).
    static const int kCardBtnFr[5] = {6, 9, 15, 12, 18};
    // U17 (TIP-CHIPS): each button record's tooltip id (gang table +228 / +242 /
    // +256 / +270 / +284, 640 0x7A5BA4..: ids 101 / 102 / 104 / 103 / 106, tips
    // 118 / 119 / 121 / 120 / 123), as Tooltips.dat rows (id - 1): "Sack
    // Lieutenant", "Kill Lieutenant", "Demote Lieutenant", "Lieutenant's Team /
    // Attributes", "Lieutenant's Pay". The recode's own SACK / KILL / ... are gone.
    static const int kCardBtnTipRow[5] = {117, 118, 120, 119, 122};
    int card_btn_hover = -1;
    for (int i = 0; i < 5; ++i) {
        // W-D: the authored per-rung berths (the baked white boxes on
        // the card plate: 640 (54+31i,132), 800 (62+39i,165)).
        const ui::B& bb = ui::kBCardBtn[i];
        const int wx = ps.BX(bb), wy = ps.BY(bb);
        const bool hov5 = ui::point_in_rect(mx, my, wx, wy, ps.W(26), ps.W(25));
        if (hov5) card_btn_hover = i;
        // UI-PAYCLIP: 'j' reads lit while its clip is open (+5206 = 1, 0x417E40).
        const bool lit5 = hov5 || (i == 3 && clip.show_skills && !clip.book_open) ||
                          (i == 4 && clip.pay_clip_ent != SIZE_MAX && !clip.pay_clip_hood);
        // Sack / Kill / Demote read disabled (piece3 third frame) while
        // a job card is up (capture sweep17_extort_jobcard vs _business_orders).
        const bool off5 = i < 3 && clip.book_open && clip.order_pending >= 0;
        p.put_at(mg_ll,
               static_cast<std::size_t>(kCardBtnFr[i] + (off5 ? 2 : lit5 ? 1 : 0)),
               wx, wy, false);
    }
    // The column-toggle button pair (OPEN(b) SETTLED by
    // the authored Tooltips.dat rows 144/145): (243,44) "!" = ORDERS
    // MODE (retail widget 119 — "Click on the Orders button. This
    // changes the Reports Panel to the Orders Panel"); (268,44)
    // = REPORTS (widget 118). 0x46FD00 draws the two records +2012 /
    // +1998 with the column state bytes +5218 / +5217, so each lights
    // while its column is up — the reports face follows the
    // reports column (the orders book closed), no longer the hire /
    // personnel right page.
    p.put_hotB(mg_ll, clip.book_open ? 39 : 38, ui::kBTogOrders);
    p.put_hotB(mg_ll, clip.book_open ? 35 : 36, ui::kBTogReports);
    // Hover hints (the curl-hint surface): name the hovered control.
    {
        const char* hint = nullptr;
        std::string hint_owned;
        // U15: the hovered control's id for the book's Tooltip clock (the
        // toggles are widgets 119 / 118; the card buttons and the report
        // tabs take recode keys - only the id's identity matters).
        int hint_id = 0;
        // U17 (TIP-CHIPS): the anchor 0x58EFD0 hands the tooltip is the panel's
        // +260 / +264, set by the record's hit test: a button record through
        // 0x62A6C0 (thunk 0x4032B0) gives (x + 5, y - 10); a strip through
        // 0x62A940 per its offsTab (case 2: x - 55, y + the table's y offset).
        int ax = 0, ay = 0;
        const auto button_anchor = [&](const ui::B& b) {
            ax = ps.BX(ui::B{static_cast<short>(b.x6 + 5), static_cast<short>(b.y6 - 10),
                             static_cast<short>(b.x8 + 5), static_cast<short>(b.y8 - 10)});
            ay = ps.BY(ui::B{static_cast<short>(b.x6 + 5), static_cast<short>(b.y6 - 10),
                             static_cast<short>(b.x8 + 5), static_cast<short>(b.y8 - 10)});
        };
        const auto row_caption = [&](int row, const char* fallback) {
            const std::size_t r = static_cast<std::size_t>(row);
            hint_owned = r < tooltips.size() && !tooltips[r].empty() ? tooltips[r]
                                                                    : std::string(fallback);
            hint = hint_owned.c_str();
        };
        if (mouse_on(ui::kTogOrdersHit)) {
            // U17: record +2012 (0x7A629C: (243,44), id 119, tooltip 146 ->
            // Tooltips.dat row 145 "Orders"), whichever column is up.
            row_caption(ui::kTogReportsTip + 1, "Orders");
            hint_id = 119;
            button_anchor(ui::kBTogOrders);
        } else if (mouse_on(ui::kTogReportsHit)) {
            hint_id = 118;
            // The record's authored caption (Tooltips.dat row
            // 144 "Reports"; the old roster-flip hints are gone). U17: record
            // +1998 (0x7A628E: (268,44), id 118, tooltip 145).
            row_caption(ui::kTogReportsTip, "Reports");
            button_anchor(ui::kBTogReports);
        }
        else if (card_btn_hover >= 0) {
            row_caption(kCardBtnTipRow[card_btn_hover], "");
            hint_id = kTipCardBtnId0 + card_btn_hover;
            button_anchor(ui::kBCardBtn[card_btn_hover]);
        }
        // Reports column: name the hovered tab (the authored
        // Tooltips.dat captions 146-151).
        if (!hint && !clip.book_open && !clip.roster.empty()) {
            for (int t = 0; t < ui::kRepTabs; ++t) {
                const int wx =
                    ps.hi ? ps.ox + static_cast<int>(
                                        (ui::kBCatCol.x8 +
                                         ui::kCatItemX8) *
                                        ps.s)
                          : ps.X(ui::kCatColX + ui::kCatSlotX);
                const int wy =
                    ps.hi ? ps.oy + static_cast<int>(
                                        ui::kRepItemY8[t] * ps.s)
                          : ps.Y(ui::kRepItemY6[t]);
                if (ui::point_in_rect(mx, my, wx, wy, ps.W(34), ps.W(34))) {
                    row_caption(ui::kRepTipBase + t, ui::kRepTabNames[t]);
                    hint_id = kTipRepTabId0 + t;
                    // U17: the strip record +2026 (640 0x7A62AA: (243,44),
                    // offsTab 2, ids 719-724; 800 (307,51)) -> 0x62A940 case 2:
                    // (x - 55, y + the offsTab-2 y offset = the item's y).
                    ax = ps.hi ? ps.ox + static_cast<int>((ui::kBCatCol.x8 - 55) * ps.s)
                               : ps.X(ui::kBCatCol.x6 - 55);
                    ay = wy;
                    break;
                }
            }
        }
        if (hint) {
            // U15: posted to the book's Tooltip clock (1000 ms, ui/tip_clock.h)
            // and drawn by SpreadChrome::draw_overlays when it shows; U17: at
            // the record's anchor, on the 0x42B0B0 surface.
            tip_post(clip, hint_id, ax, ay, hint, BookState::kTipPlate);
        }
    }
}

void GangPage::draw_verbs(const BookPaint& p, float mx, float my) const {
    {
        // The report's strip over the right page. Deaths: LieutRight bg
        // 19, lit 20+i, disabled 24+i, the four gangs. Prisoners: bg 10, lit 11+i,
        // disabled 15+i: Interrogate, Assault, Kill, Release (tips 164-167).
        const BookState& rs = bx_.st;
        const AppAssets& ra = bx_.app.assets;
        if (!rs.book_open && rs.left_mode == BookLeft::Gang &&
            (rs.report_tab == 2 || rs.report_tab == 3 || rs.report_tab == 4)) {
            const bool gangs = rs.report_tab != 4;
            p.put_hotB(ra.mg_lr, gangs ? 19u : 10u, kRepStrip);
            const ReportCard rc = report_card(bx_);
            std::array<bool, 4> on{};
            if (!gangs && rc.abduction != SIZE_MAX)
                on = prisoner_buttons(bx_.app.world.orders().abductions()[rc.abduction]);
            for (int i = 0; i < 4; ++i) {
                const ui::B& b = kRepStripItem[i];
                const bool over = ui::point_in_rect(mx, my, p.ps.BX(b), p.ps.BY(b), p.ps.W(36), p.ps.W(36));
                if (gangs) {
                    // 0x4ADD10 / 0x4ADFD0 L1-6: a colour with no record greys.
                    bool any = !(rs.report_tab == 2 ? report_deaths(bx_.app.world, i)
                                                    : report_seen(bx_.app.world, i)).empty();
                    if (!any) p.put_hotB(ra.mg_lr, 24u + static_cast<unsigned>(i), b);
                    else if (rs.report_gang == i) p.put_hotB(ra.mg_lr, 20u + static_cast<unsigned>(i), b);
                } else if (!on[static_cast<std::size_t>(i)]) {
                    p.put_hotB(ra.mg_lr, 15u + static_cast<unsigned>(i), b);
                } else if (rs.lmb && over) {
                    p.put_hotB(ra.mg_lr, 11u + static_cast<unsigned>(i), b);
                }
            }
        }
    }
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] const WorldQueries& wq = bx_.wq;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    [[maybe_unused]] const auto& ui_font = a.ui_font;
    [[maybe_unused]] const auto& tip_font = a.tip_font;
    [[maybe_unused]] const auto& tooltips = a.tooltips;
    [[maybe_unused]] const auto& pal = a.pal;
    [[maybe_unused]] const auto& mg_ll = a.mg_ll;
    [[maybe_unused]] const auto& mg_ll1 = a.mg_ll1;
    [[maybe_unused]] const auto& mg_lr = a.mg_lr;
    [[maybe_unused]] const auto& mg_cb = a.mg_cb;
    [[maybe_unused]] const auto& names_dat = a.names_dat;
    [[maybe_unused]] const Rgba kInk = bx_.inks.ink;
    [[maybe_unused]] const Rgba kInkBlue = bx_.inks.blue;
    [[maybe_unused]] const Rgba kInkRed = bx_.inks.red;
    const ui::PageProbe mouse_on{ps, mx, my};
    // U13 (U8-TIP): the hovered verb's id and the anchor 0x62A940 gives an
    // offsTab-3 strip (case 3: x + item width 34 + offs_x + 5, y + offs_y).
    int tip_id = 0, tip_x = 0, tip_y = 0;
    // ---- retail order-VERB picker strip (finisher + this
    // lane's +5344 resolution; ui/verb_picker.h) -------------------
    // ONE of four per-CATEGORY variants at the right-page-common
    // record +286+16k: LieutRight base plate (verb faces baked) +
    // lit run on the armed/pressed slot, offsTab-3 column at
    // (324,43), widget ids 743+i. k = the selected category tab —
    // NOT unit kind (0x5E5E70: ids 729-732 → +5336=+5344=id−729).
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        !clip.roster.empty()) {
        const ui::VerbCat& vc = ui::kVerbCats[clip.book_cat];
        p.put_hot(mg_lr, vc.base_fr, ui::kVerbStripX, ui::kVerbStripY);
        for (int i = 0; i < vc.count; ++i) {
            const ui::BookVerb& v = vc.verbs[i];
            const int sx = ui::kVerbStripX + ui::kVerbSlotX;
            const int sy = ui::kVerbStripY + ui::verb_slot_y(i);
            const bool hov = mouse_on(sx, sy, 34, 34);
            // State 1 (lit face, red-ring authored): the armed verb +
            // the pressed slot (LMB held over it). State 0 = the baked
            // base face. State 2 = the parchment cover (vc.cover_fr + i):
            // U12, the Business strip's Set Up / Export per 0x5AB220.
            if (game::strip_item_covered(clip.strip_cover.refresh(bx_.app.world),
                                         clip.book_cat, i))
                p.put_hot(mg_lr, vc.cover_fr + static_cast<std::size_t>(i), sx, sy);
            else if (clip.order_pending == v.kind || (hov && clip.lmb))
                p.put_hot(mg_lr, vc.lit_fr + static_cast<std::size_t>(i),
                        sx, sy);
            // U8 (user report: the caption read bare over the map tiles):
            // retail shows a verb's caption as a TOOLTIP on the Tooltip
            // object's own surface (Tooltip_Ctor 0x42AD10 loads the tooltip
            // font; the surface build 0x42B0B0, book_paint draw_tip_surface).
            if (hov) {
                tip_id = kVerbSlotId0 + i;
                tip_x = ps.X(sx + 34 + 5);
                tip_y = ps.Y(sy);
            }
        }
    }
    // U13 (U8-TIP): 0x58EFD0 hands the hovered id and its anchor to the tooltip
    // (0x42B4C0) every frame; Tooltip_Update 0x42B600 shows it after 1000 ms, at
    // once within 500 ms of the last tip closing, and keeps a left tip up for the
    // same wait (ui/tip_clock.h). The chip clamps to the frame (0x42B600's tail).
    {
        // U15: the one clock of the frame (the posted non-verb hint when no
        // verb is hovered; book_state tip_step).
        const int shown = tip_step(clip, tip_id, tip_x, tip_y);
        const int si = shown - kVerbSlotId0;
        if (shown != 0 && pal && clip.book_open && clip.left_mode == BookLeft::Gang &&
            !clip.roster.empty()) {
            const ui::VerbCat& vc = ui::kVerbCats[clip.book_cat];
            const SprFont* tf = tip_font ? &*tip_font : ui_font ? &*ui_font : nullptr;
            if (tf && si >= 0 && si < vc.count)
                draw_tip_surface(out, *tf, *pal, clip.verb_tip.ax, clip.verb_tip.ay,
                                  verb_caption(vc.verbs[si], tooltips), ps.ts);
        }
    }
    // U9: the right-page pass 0x471280 L125-L131 - Adjust Protection's level
    // plate (+12600, set by 0x5B1D70 case 5): the plate, the two buttons
    // (state 2 at an end, 1 while pressed, 0x5B1600) and the level face.
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::AdjustProtection)) {
        const int lvl = std::clamp(clip.prot_level, 0, 4);
        p.put_hotB(mg_ll, 97, kJcPlate);
        const auto btn_state = [&](const ui::B& b, bool up, bool at_end) {
            if (at_end) return 2;
            const WidgetRect r = ll_rect(a, ps, b, lvl_btn_fr(ps, up, 0));
            return clip.lmb && ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h) ? 1 : 0;
        };
        p.put_hotB(mg_ll, lvl_btn_fr(ps, false, btn_state(kJcLvlDown, false, lvl == 0)),
                   kJcLvlDown);
        p.put_hotB(mg_ll, lvl_btn_fr(ps, true, btn_state(kJcLvlUp, true, lvl == 4)),
                   kJcLvlUp);
        p.put_hotB(mg_ll1, static_cast<std::size_t>((ps.hi ? 80 : 79) + lvl), kJcLvlFace);
    }
    // U9.3: Recruit's type strip (0x471280 L66-L82), the class's item lit.
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::Recruit)) {
        p.put_hotB(mg_lr, 114, kRecStrip);
        for (int i = 0; i < 3; ++i)
            if (clip.recruit_class == kRecruitClassOf[i])
                p.put_hotB(mg_lr, 115u + static_cast<unsigned>(i), kRecItem[i]);
    }
    // U9.4: the cost plate (+12609, 0x471280 L132-L145) while a card holds a
    // cost: the plate, the cost in LieutLeft1 $-digits (+540 / +544 / +548,
    // digit 0 = fr5) and the gang's treasury in LawyerRight1 $-digits (+568 /
    // +572 / +576, fr1). Donate sets it with its picked target (0x5B8920 L87).
    std::int32_t plate_cost = 0;
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map && clip.target_staged &&
        clip.order_pending == static_cast<int>(core::OrderKind::DeliverMoney))
        plate_cost = wq.donate_quote_at(clip.target_fc, clip.target_fr);
    // U9.1: Set Up's site staged (0x5B82F0 L60-L62: +12609 = 1).
    if (clip.book_open && clip.left_mode == BookLeft::Gang &&
        clip.right_mode == BookRight::Map &&
        clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
        setup_ready(clip, world))
        plate_cost = setup_quote(world, clip.setup, clip.target_fc, clip.target_fr);
    const int hgi = human_gang_idx(world);
    // UI-PAYCLIP (U11.3): the money clip (0x471280 L101-L116), on any right page
    // while it is open: plate, spinners (1 while held over), the staged wage, the
    // treasury plate and the treasury.
    if (clip.pay_clip_ent != SIZE_MAX && hgi >= 0) {
        p.put_hotB(mg_ll, 97, kClipPlate);
        const auto spin = [&](const ui::B& b, bool up) {
            const WidgetRect r = ll_rect(a, ps, b, clip_btn_fr(ps, up, 0));
            const int s = clip.lmb && ui::point_in_rect(mx, my, r.x, r.y, r.w, r.h) ? 1 : 0;
            p.put_hotB(mg_ll, clip_btn_fr(ps, up, s), b);
        };
        spin(kClipUp, true);
        spin(kClipDown, false);
        if (const auto& d = p.bk(mg_ll1))
            draw_digits(out, *d, 5, ps.BX(kClipWageBox), ps.BY(kClipWageBox),
                        ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(84),
                        ps.hi ? static_cast<int>(23.0f * ps.s) : ps.W(19),
                        clip.pay_clip_value, true, ps.s);
        p.put_hotB(a.mg_lwr1, 0, kClipCashPlate);
        if (const auto& d = p.bk(a.mg_lwr1))
            draw_digits(out, *d, 1, ps.BX(kClipCashBox), ps.BY(kClipCashBox),
                        ps.hi ? static_cast<int>(105.0f * ps.s) : ps.W(85),
                        ps.hi ? static_cast<int>(28.0f * ps.s) : ps.W(21),
                        world.gangs()[static_cast<std::size_t>(hgi)].cash, true, ps.s);
    }
    if (plate_cost > 0 && hgi >= 0) {
        p.put_hotB(mg_ll, 97, kJcPlate);
        if (const auto& d = p.bk(mg_ll1))
            draw_digits(out, *d, 5, ps.BX(kJcCostBox), ps.BY(kJcCostBox), ps.W(84),
                        ps.W(19), plate_cost, true, ps.s);
        if (const auto& d = p.bk(a.mg_lwr1))
            draw_digits(out, *d, 1, ps.BX(kJcCashBox), ps.BY(kJcCashBox), ps.W(85),
                        ps.W(21), world.gangs()[static_cast<std::size_t>(hgi)].cash, true,
                        ps.s);
    }
}

}  // namespace goc::game::ui::book
