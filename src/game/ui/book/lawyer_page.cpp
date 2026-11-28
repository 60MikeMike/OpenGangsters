#include "game/ui/book/clipboard_panel.h"
#include "core/sim/person_identity.h"
#include "game/ui/book/lawyer_page.h"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/ui/area_band.h"
#include "game/ui/book_layout.h"
#include "game/ui/drag_payload.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

namespace {

// EMPLOY-POLICE-AREA: the job card page 0x1A builds order kind 0x26.
constexpr int kEmployPoliceKind = static_cast<int>(core::OrderKind::EmployPolice);

// The lawyer's Employ Police card goes down with the map pick it armed.
void drop_area_card(BookState& st) {
    if (st.order_pending == kEmployPoliceKind) drop_job_card(st);
}

// ---- records (table +5104 = 0x7A81F8; view7_8_layout L163-186) ----
struct LRec {
    B b;
    std::uint16_t f[3];   // normal, lit, disabled
};
// The Crimes sub-panel (+14820): LawyerLeft1 fr0 plate + the five text rows
// +502..+582 (colour 87; help caps 321 Recipient / 322 Order / - / - / 335).
constexpr B kLCrimePlate{36, 255, 43, 322};
constexpr B kLCrimeRow[5] = {{64, 272, 84, 339}, {64, 286, 84, 357},
                             {64, 300, 84, 374}, {64, 314, 84, 391},
                             {64, 328, 84, 409}};
// The pager (+432 / +446): Previous / Next Job Card.
constexpr LRec kLPrev{{258, 320, 312, 392}, {26, 27, 44}};
constexpr LRec kLNext{{258, 358, 312, 451}, {24, 25, 43}};
// The in-court sub-panel (+14821): LawyerLeft1 fr17 + rows +1136 / +1156 /
// +1176 (colour 101) + the person pager 226 / 227 (+1108 / +1122).
constexpr B kLCourtPlate{45, 169, 56, 217};
constexpr B kLCourtRow[3] = {{59, 187, 76, 236}, {59, 200, 76, 252},
                             {59, 213, 76, 268}};
constexpr LRec kLPersPrev{{234, 169, 294, 217}, {31, 32, 33}};
constexpr LRec kLPersNext{{234, 214, 294, 274}, {34, 35, 36}};
// The right-page crime-type strip (rec 0x7A885A = +234 of 0x7A8770): t3
// at (324,43), LawyerRight base fr0, lit fr1+i / dim fr12+i, n = 11.
constexpr int kTypeStripX = 324, kTypeStripY = 43;
// Most Wanted (0x475DA0 psL22-103): up to six LieutRight1 fr4 cards.
constexpr int kWantedCards = 6;

WidgetRect lrec_rect(const AppAssets& a, const PageSpace& ps,
                     const std::optional<assets::SpriteBank>& lo,
                     const LRec& r) {
    const auto& bank = book_bank(a, ps.hi, lo);
    int w = 0, h = 0;
    if (bank && r.f[0] < bank->size()) {
        const assets::Sprite& s = (*bank)[r.f[0]];
        w = ps.hi ? static_cast<int>(s.w * ps.s) : ps.W(s.w);
        h = ps.hi ? static_cast<int>(s.h * ps.s) : ps.W(s.h);
    }
    return {ps.BX(r.b), ps.BY(r.b), w, h};
}

// The strip types (caps 342-352: Bribe, Extort, Intimidate, Kidnap, Raid,
// Ambush, Assault, Bomb, Kill, Smash Up, Torch) as recode order kinds.
constexpr core::OrderKind kTypeKinds[kLawTypes] = {
    core::OrderKind::BribePerson,     core::OrderKind::ExtortBusiness,
    core::OrderKind::IntimidatePerson, core::OrderKind::Kidnap,
    core::OrderKind::Raid,            core::OrderKind::Ambush,
    core::OrderKind::AssaultPerson,   core::OrderKind::BombBusiness,
    core::OrderKind::KillPerson,      core::OrderKind::SmashUpBusiness,
    core::OrderKind::TorchBusiness};

// Word-wrap into at most `rows` lines of `w` design px (0x4055C4 reduction).
std::vector<std::string> wrap_lines(const AppAssets& a, const std::string& t,
                                    int w, std::size_t rows) {
    std::vector<std::string> out;
    std::string cur, word;
    const auto width = [&](const std::string& s) {
        return a.ui_font ? a.ui_font->text_width(s, 1.0f)
                         : static_cast<int>(s.size()) * 6;
    };
    std::size_t i = 0;
    while (i <= t.size()) {
        if (i == t.size() || t[i] == ' ') {
            const std::string cand = cur.empty() ? word : cur + " " + word;
            if (!cur.empty() && width(cand) > w) {
                out.push_back(cur);
                cur = word;
            } else {
                cur = cand;
            }
            word.clear();
        } else {
            word += t[i];
        }
        ++i;
    }
    if (!cur.empty()) out.push_back(cur);
    if (out.size() > rows) out.resize(rows);
    return out;
}

}  // namespace

std::uint8_t law_type_order(int t) {
    return (t >= 0 && t < kLawTypes) ? static_cast<std::uint8_t>(kTypeKinds[t])
                                     : 0;
}

int law_order_type(std::uint8_t order_type) {
    for (int t = 0; t < kLawTypes; ++t)
        if (static_cast<std::uint8_t>(kTypeKinds[t]) == order_type) return t;
    return -1;
}

// Recorded reduction: retail fills the per-type lists
// (counts +14880+4t) from the gang's last-week crimes; the recode lists the
// human gang's crimes on the justice docket (CrimeEvent, lead-suspect gang).
std::vector<const core::CrimeEvent*> LawyerPage::crimes_of_type(int t) const {
    const core::World& w = bx_.app.world;
    const int human = static_cast<int>(human_gang_slot(w));
    std::vector<const core::CrimeEvent*> out;
    if (t < 0 || t >= kLawTypes) return out;
    for (const core::CrimeEvent& c : w.justice().crimes())
        if (c.gang == human && law_order_type(c.order_type) == t)
            out.push_back(&c);
    return out;
}

// Recorded reduction: the lawyer's case nodes are built from the docket —
// one record per (crime, human-gang suspect); dropped -> 2, in court -> 3,
// an arrested suspect -> 1, else wanted (0). The court status comes from
// the crime's CourtCase record (state byte 0 / verdict byte +3).
std::vector<LegalCase> LawyerPage::legal_cases() const {
    const core::World& w = bx_.app.world;
    const int human = static_cast<int>(human_gang_slot(w));
    const auto& all = w.entities().all();
    std::vector<LegalCase> out;
    for (const core::CrimeEvent& c : w.justice().crimes()) {
        if (c.state == core::CrimeState::Deleting) continue;
        std::vector<std::size_t> ours;
        for (const std::uint32_t s1 : c.suspects)
            if (s1 > 0 && s1 <= all.size() && all[s1 - 1].alive &&
                all[s1 - 1].gang == human)
                ours.push_back(s1 - 1);
        for (const std::size_t pi : ours) {
            LegalCase lc;
            lc.fbi = c.owner == 1;
            lc.person = pi;
            lc.order_type = c.order_type;
            lc.judge1 = c.judge_index1;
            lc.attorney1 = c.attorney_index1;
            lc.people = ours;
            if (c.state == core::CrimeState::Dropped)
                lc.state = 2;
            else if (c.state == core::CrimeState::InCourt ||
                     c.state == core::CrimeState::Concluded)
                lc.state = 3;
            else if (all[pi].arrested || all[pi].custody)
                lc.state = 1;
            else
                lc.state = 0;
            for (const core::CourtCase& cc : w.justice().court_cases())
                if (cc.crime_serial == c.serial) {
                    lc.court_state = cc.state;
                    lc.verdict = cc.verdict;
                }
            out.push_back(std::move(lc));
        }
    }
    return out;
}

void LawyerPage::open_report(int rep) const {
    BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    // Clicking the open report again closes it (0x6C7A90).
    if (st.law_report == rep) {
        st.law_report = kLawRepNone;
        if (rep == kLawRepMostWanted)
            set_pages(st, bx_.confirm, BookLeft::Lawyer, BookRight::Map,
                      lawyer_retained(w));
        bx_.cues.play(UiCue::Click);
        return;
    }
    st.law_report = rep;
    st.law_idx = 0;
    st.law_person = 0;
    if (rep == kLawRepMostWanted) {
        // 719: +14786 = 1; setMode(0, 8).
        set_pages(st, bx_.confirm, BookLeft::Lawyer, BookRight::Court);
        st.law_report = rep;
    } else if (rep == kLawRepCrimes) {
        // 721: +14628 = the first type with records, +14936 = 0.
        st.law_type = 0;
        for (int t = 0; t < kLawTypes; ++t)
            if (!crimes_of_type(t).empty()) {
                st.law_type = t;
                break;
            }
    }
    bx_.cues.play(UiCue::Click);
}

bool lawyer_retained(const core::World& w) {
    if (w.gangs().empty()) return false;
    const std::uint32_t l1 = w.gangs()[human_gang_slot(w)].attorney_index1;
    const auto& all = w.entities().all();
    return l1 > 0 && l1 <= all.size() && all[l1 - 1].alive;
}

// The job card's Confirm (736): the action the old chip ran, through the
// same gates and dialogs. A blocker refuses with the invalid cue and keeps the
// card up; the reason shows on the card's fourth row.
void LawyerPage::confirm_order() const {
    using BT = core::World::BribeTarget;
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const auto human32 = static_cast<std::uint32_t>(human);
    const auto done = [this] {
        bx_.st.law_order = -1;
        bx_.st.law_pick = -1;
        drop_area_card(bx_.st);
    };
    switch (st.law_order) {
        case 0: {
            static constexpr BT kOfficials[5] = {BT::Mayor, BT::Chief, BT::Judge, BT::DA, BT::FbiHead};
            if (st.law_pick < 0) {
                bx_.cues.play(UiCue::Invalid);
                return;
            }
            // A D.A. with a case marks its witnesses and jurors (0x75F940 L133-201);
            // without one it is the ordinary favour bribe (L204-212). World rule.
            const CmdResult r = bx_.app.cmd.bribe_official(
                {human32, kOfficials[st.law_pick],
                 st.law_pick_ent != SIZE_MAX ? static_cast<std::uint32_t>(st.law_pick_ent) + 1 : 0u});
            st.lawyer_status = r.ok ? std::string() : r.reason;
            bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
            if (r.ok) done();
            return;
        }
        case 1: {
            // EMPLOY-POLICE-AREA: 0x5B8DC0 case 0x1A builds a fresh record of
            // kind 0x26 and copies the picked cells block-reduced into OTGT
            // +0x24; the lawyer runs it (0x75FFF0, whose ring search fills the
            // officer, +28). No pick, no order ("Select territory").
            const std::uint32_t law1 =
                human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
            const bool picked = st.order_pending == kEmployPoliceKind && st.target_staged &&
                                st.area_sel_kind == kEmployPoliceKind &&
                                !st.area_sel.empty() && world.grid();
            if (!picked || law1 == 0 || law1 > world.entities().all().size()) {
                bx_.cues.play(UiCue::Invalid);
                return;
            }
            core::Order o;
            o.kind = core::OrderKind::EmployPolice;
            o.area = ui::area_from_selection(
                kEmployPoliceKind, st.area_sel,
                static_cast<int>(world.grid()->fine_width()),
                static_cast<int>(world.grid()->fine_height()));
            const CmdResult r = bx_.app.cmd.issue_order({human32, law1 - 1, o});
            st.lawyer_status = r.ok ? std::string() : r.reason;
            bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
            if (r.ok) done();
            return;
        }
        case 2:
            // Go Straight / Resume Crime (82; codes 30 / 27).
            if (world.politics().straight[human]) {
                bx_.app.cmd.resume_crime({human32});
                bx_.cues.play(UiCue::Click);
                done();
            } else if (const char* b = world.go_straight_blocker(human)) {
                st.lawyer_status = b;
                bx_.cues.play(UiCue::Invalid);
            } else {
                bx_.confirm.active = true;
                bx_.confirm.text =
                    "Go straight? All rackets end, and the other outfits will "
                    "not take kindly to a reformed man. Three clean weeks win "
                    "the city.";
                bx_.confirm.on_yes = [this, human32, done]() {
                    if (bx_.app.cmd.go_straight({human32}).ok) {
                        bx_.cues.play(UiCue::Message);
                        done();
                    }
                };
                bx_.cues.play(UiCue::Click);
            }
            return;
        case 3:
            // Run for Office / Withdraw (codes 29 / 28).
            if (world.politics().campaigning[human]) {
                bx_.app.cmd.withdraw_campaign({human32});
                bx_.cues.play(UiCue::Click);
                done();
            } else if (const char* b = world.run_for_office_blocker(human)) {
                st.lawyer_status = b;
                bx_.cues.play(UiCue::Invalid);
            } else {
                bx_.confirm.active = true;
                bx_.confirm.text =
                    "Enter the mayoral race? The $1,000 entry and weekly "
                    "campaign costs come out of the treasury.";
                bx_.confirm.on_yes = [this, human32, done]() {
                    if (bx_.app.cmd.run_for_office({human32}).ok) {
                        bx_.cues.play(UiCue::Message);
                        done();
                    }
                };
                bx_.cues.play(UiCue::Click);
            }
            return;
        default:
            return;
    }
}

void LawyerPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& so = bx_.st;
    // The job card is painted over the Clipboard (draw_card runs
    // after clipboard_draw), so its Cancel / Confirm take the press ahead of
    // the Clipboard's plate - the gang page's order. Behind the plate the
    // Bribe Officials card (the one that opens the Clipboard) had no Confirm.
    if (so.law_orders && so.law_order >= 0) {
        const auto btn = [&](const ui::B& b, std::size_t fr) -> WidgetRect {
            const auto& bank = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_os);
            int w = ps.W(27), h = ps.W(27);
            if (bank && fr < bank->size() && (*bank)[fr].w > 0) {
                const float sc = ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f;
                w = static_cast<int>(static_cast<float>((*bank)[fr].w) * sc);
                h = static_cast<int>(static_cast<float>((*bank)[fr].h) * sc);
            }
            return {ps.BX(b), ps.BY(b), w, h};
        };
        wl.add(kLawCancelId, btn(ui::kBJcCancel, 0), [this] {
            bx_.st.law_order = -1;
            bx_.st.law_pick = -1;
            drop_area_card(bx_.st);
            bx_.cues.play(UiCue::Click);
        });
        wl.add(kLawConfirmId, btn(ui::kBJcConfirm, 4), [this] { confirm_order(); });
    }
    clipboard_layout(bx_, ps, wl);   // 0x5E8D70 hosts it on page 8
    // ---- 0x475570 / 0x5E8D70: the header buttons, the column toggles,
    // then the Orders column (its job card's buttons are laid out above) ----
    const core::World& wo = bx_.app.world;
    const std::size_t lhuman = human_gang_slot(wo);
    const std::uint32_t law1o =
        lhuman < wo.gangs().size() ? wo.gangs()[lhuman].attorney_index1 : 0;
    if (law1o > 0 && law1o <= wo.entities().all().size() &&
        wo.entities().all()[law1o - 1].alive) {
        const std::size_t ent = law1o - 1;
        const auto fire = [this, ent](bool kill) {
            char msg[128];
            std::snprintf(msg, sizeof(msg), "Do you really want to %s %s?",
                          kill ? "kill" : "sack",
                          bx_.wq.person_nick_sur(ent).c_str());
            bx_.confirm.active = true;
            bx_.confirm.text = msg;
            bx_.confirm.on_yes = [this, ent, kill]() {
                if (kill)
                    bx_.app.cmd.kill_member({static_cast<std::uint32_t>(ent)});
                else
                    bx_.app.cmd.dismiss({static_cast<std::uint32_t>(ent)});
                bx_.cues.play(UiCue::Click);
            };
            bx_.cues.play(UiCue::Click);
        };
        const auto cb = [&](int i) -> WidgetRect {
            return {ps.BX(ui::kBCardBtn[i]), ps.BY(ui::kBCardBtn[i]), ps.W(26), ps.W(25)};
        };
        wl.add(kLawSackId, cb(0), [fire] { fire(false); });
        wl.add(kLawKillId, cb(1), [fire] { fire(true); });
        wl.add(kLawPayId, cb(2), [this, ent] {
            const auto& all = bx_.app.world.entities().all();
            bx_.app.cmd.set_pay({static_cast<std::uint32_t>(ent),
                                 ui::pay_step(all[ent].wage, true)});
            bx_.cues.play(UiCue::Click);
        });
    }
    wl.add(kLawTogReportsId, page_widget(ps, ui::kTogReportsHit), [this] {
        bx_.st.law_orders = false;
        bx_.st.law_order = -1;
        bx_.st.law_pick = -1;
        drop_area_card(bx_.st);
        bx_.cues.play(UiCue::Click);
    });
    wl.add(kLawTogOrdersId, page_widget(ps, ui::kTogOrdersHit), [this] {
        bx_.st.law_orders = true;
        bx_.cues.play(UiCue::Click);
    });
    if (so.law_orders) {
        for (int i = 0; i < 4; ++i)
            wl.add(kLawOrderId0 + i,
                   ps.hi ? grid_widget(ps, ui::kBCatCol.x8 + ui::kCatItemX8,
                                       ui::kRepItemY8[i], 34, 34)
                         : page_widget(ps, ui::kCatColX + ui::kCatSlotX,
                                       ui::kRepItemY6[i], 34, 34),
                   [this, i] {
                       BookState& c = bx_.st;
                       c.law_order = c.law_order == i ? -1 : i;
                       c.law_pick = -1;
                       c.lawyer_status.clear();
                       bx_.cues.play(UiCue::Click);
                       // Bribe Officials (kind 25) picks its target on the
                       // Clipboard's Dignitaries (0x6C97D0, 0x5BC170 table 12901).
                       clipboard_close(bx_);
                       if (c.law_order == 0) clipboard_open(bx_);
                       // EMPLOY-POLICE-AREA: 730 opens job card page 0x1A
                       // (0x5E8D70 L201-L222 -> 0x407680 = 0x5B1D70 case 0x1A),
                       // whose 0x5B6DA0 sends the map children op 0x409: the
                       // cell pick, mode 3 ("Select territory"). Any other
                       // card, or the same one again, takes it down.
                       if (c.law_order == 1) {
                           arm_job_card(c, kEmployPoliceKind);
                           c.target_staged = false;
                           c.area_sel.clear();
                           c.area_sel_kind = -1;
                       } else {
                           drop_area_card(c);
                       }
                   });
    }
    // ---- the Reports strip (ids 719-724; the click arms of
    // 0x5E8D70 psL235-297). Squealers / Election / Employed Police light
    // their tab only (recorded reduction: the target-map person list and
    // the race record are not ported here).
    const AppAssets& a = bx_.app.assets;
    BookState& st = bx_.st;
    for (int rep = 0; rep < ui::kRepTabs && !st.law_orders; ++rep)
        wl.add(kLawReportId0 + rep,
               ps.hi ? grid_widget(ps, ui::kBCatCol.x8 + ui::kCatItemX8,
                                   ui::kRepItemY8[rep], 34, 34)
                     : page_widget(ps, ui::kCatColX + ui::kCatSlotX,
                                   ui::kRepItemY6[rep], 34, 34),
               [this, rep] { open_report(rep); });
    // The pager 223 / 224 (release 0x5E9640 psL48-80): Legal Proceedings
    // steps the case node, Crimes steps +14936 (0x6C8650 / 0x6C8680).
    const bool crimes = st.law_report == kLawRepCrimes;
    const bool legal = st.law_report == kLawRepLegal;
    if (crimes || legal) {
        const int n = crimes ? static_cast<int>(crimes_of_type(st.law_type).size())
                             : static_cast<int>(legal_cases().size());
        if (n > 0 && st.law_idx > 0)
            wl.add(kLawPrevId, lrec_rect(a, ps, a.mg_lwl, kLPrev), [this] {
                --bx_.st.law_idx;
                bx_.st.law_person = 0;
                bx_.cues.play(UiCue::Click);
            });
        if (n > 0 && st.law_idx < n - 1)
            wl.add(kLawNextId, lrec_rect(a, ps, a.mg_lwl, kLNext), [this] {
                ++bx_.st.law_idx;
                bx_.st.law_person = 0;
                bx_.cues.play(UiCue::Click);
            });
    }
    // The in-court person pager 226 / 227 (0x6C86F0 / 0x6C8700 ->
    // 0x6C8570): 226 off at index 0, 227 at count - 1.
    if (legal) {
        const std::vector<LegalCase> cs = legal_cases();
        if (st.law_idx >= 0 && st.law_idx < static_cast<int>(cs.size()) &&
            cs[static_cast<std::size_t>(st.law_idx)].state == 3) {
            const int np = static_cast<int>(
                cs[static_cast<std::size_t>(st.law_idx)].people.size());
            if (np > 0 && st.law_person > 0)
                wl.add(kLawPersPrevId, lrec_rect(a, ps, a.mg_lwl, kLPersPrev),
                       [this] {
                           --bx_.st.law_person;
                           bx_.cues.play(UiCue::Click);
                       });
            if (np > 0 && st.law_person < np - 1)
                wl.add(kLawPersNextId, lrec_rect(a, ps, a.mg_lwl, kLPersNext),
                       [this] {
                           ++bx_.st.law_person;
                           bx_.cues.play(UiCue::Click);
                       });
        }
    }
    // The right-page crime-type strip 743-753 (psL357-376): a type with
    // records relights the strip and restarts the Crimes list at 0.
    if (crimes) {
        for (int t = 0; t < kLawTypes; ++t) {
            if (crimes_of_type(t).empty()) continue;   // dim fr12+i
            wl.add(kLawTypeId0 + t,
                   page_widget(ps, kTypeStripX + ui::kVerbSlotX,
                               kTypeStripY + ui::verb_slot_y(t), 34, 34),
                   [this, t] {
                       bx_.st.law_type = t;
                       bx_.st.law_idx = 0;
                       bx_.cues.play(UiCue::Click);
                   });
        }
    }
}

// The body below is the spread's draw verbatim (the report panels
// replace the recode's exposure block and member rows); the preamble binds
// its names to this page's context.
void LawyerPage::draw(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    BookState& clip = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& mg_lwl1 = bx_.app.assets.mg_lwl1;
    // ---- lawyer page (left, mode 8; 0x475570, table +5104) ----
    // The header block from its records, the two column strips, the job
    // card. The old text buttons and status lines were the recode's.
    const std::size_t human = human_gang_slot(world);
    const auto& all = world.entities().all();
    const auto& a8 = bx_.app.assets;
    const std::uint32_t law1 =
        human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
    const bool has_lawyer =
        law1 > 0 && law1 <= all.size() && all[law1 - 1].alive;
    p.put_hotB(a8.mg_ll1, ps.hi ? 85u : 84u, ui::kBCardPlate);
    p.put_hotB(a8.mg_ll1, 30, ui::kBCardDial);
    if (has_lawyer) {
        const std::size_t le = law1 - 1;
        const core::Entity& lp = all[le];
        if (const assets::Sprite* pt = portrait_ ? portrait_(le) : nullptr)
            draw_sprite_scaled(out, *pt, ps.BX(ui::kBCardPort), ps.BY(ui::kBCardPort),
                               ps.W(ui::kCardPortS), ps.W(ui::kCardPortS));
        p.put_hotB(a8.mg_ll1, 1, ui::kBCardSlip);
        const Rgba c101 = (*a8.pal)[101];
        if (a8.names_dat) {
            core::PersonName pn;   // T1: retail's getters (person_identity.h)
            (void)core::person_name_parts(&*a8.names_dat, lp, pn);
            p.textB(ui::kBCardName[0], pn.first, c101);
            if (!pn.nick.empty()) p.textB(ui::kBCardName[1], "'" + pn.nick + "'", c101);
            if (!pn.sur.empty()) p.textB(ui::kBCardName[2], pn.sur, c101);
        }
        p.put_hotB(a8.mg_ll1, 65, ui::kBCardMoneyPlate);
        const std::string wage = "$" + std::to_string(lp.wage > 0 ? static_cast<int>(lp.wage) : 40);
        p.textB(ui::kBCardPay, wage, c101);
        p.textB(ui::kBCardDemand, wage, c101);
        p.put_hotB(a8.mg_ll, 6, ui::kBCardBtn[0]);
        p.put_hotB(a8.mg_ll, 9, ui::kBCardBtn[1]);
        p.put_hotB(a8.mg_ll, 18, ui::kBCardBtn[2]);
    }
    // ---- the Reports strip (LawyerLeft fr0 at the gang column
    // berth; the open report's lit face fr2+i) ----
    const auto& mg_lwl = bx_.app.assets.mg_lwl;
    p.put_hotB(mg_lwl, clip.law_orders ? 1 : 0, ui::kBCatCol);
    p.put_hotB(a8.mg_ll, clip.law_orders ? 39 : 38, ui::kBTogOrders);
    p.put_hotB(a8.mg_ll, clip.law_orders ? 35 : 36, ui::kBTogReports);
    if (clip.law_orders && clip.law_order >= 0) {
        const auto ord = static_cast<std::size_t>(clip.law_order);
        if (ps.hi)
            p.put_at(mg_lwl, 14 + ord,
                     ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                     ps.oy + static_cast<int>(ui::kRepItemY8[ord] * ps.s), true);
        else
            p.put_hot(mg_lwl, 14 + ord, ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[ord]);
    }
    if (!clip.law_orders && clip.law_report >= 0) {
        const auto rep = static_cast<std::size_t>(clip.law_report);
        if (ps.hi)
            p.put_at(mg_lwl, 2 + rep,
                     ps.BX(ui::kBCatCol) +
                         static_cast<int>(ui::kCatItemX8 * ps.s),
                     ps.oy + static_cast<int>(ui::kRepItemY8[rep] * ps.s),
                     true);
        else
            p.put_hot(mg_lwl, 2 + rep, ui::kCatColX + ui::kCatSlotX,
                      ui::kRepItemY6[rep]);
    }
    const auto& pal = *bx_.app.assets.pal;
    const Rgba kCol87 = pal[87], kCol101 = pal[101];
    const auto pager = [&](const LRec& r, bool on) {
        p.putB(mg_lwl, r.f[on ? 0 : 2], r.b);
    };
    if (clip.law_orders) {
        // The report plates give way to the Orders column.
    } else if (clip.law_report == kLawRepCrimes) {
        // The Crimes sub-panel (+14820; 0x6C7CB0): rows 1-2 = the record's
        // recipient + order (recorded reduction: the first human-gang
        // suspect and the order name; rows 3-4 stay blank), row 5 = "Risk:
        // poor/fair/high" at <= 3 / <= 7 / above (reduction: the witness
        // count stands in for the unmodelled risk byte +0x0E).
        p.putB(mg_lwl1, 0, kLCrimePlate);
        const auto recs = crimes_of_type(clip.law_type);
        const int n = static_cast<int>(recs.size());
        if (clip.law_idx >= n) clip.law_idx = n > 0 ? n - 1 : 0;
        if (n > 0) {
            const core::CrimeEvent& c =
                *recs[static_cast<std::size_t>(clip.law_idx)];
            std::string who;
            for (const std::uint32_t s1 : c.suspects)
                if (s1 > 0 && s1 <= all.size() &&
                    all[s1 - 1].gang == static_cast<int>(human)) {
                    who = wq.person_nick_sur(s1 - 1);
                    break;
                }
            p.textB(kLCrimeRow[0], who, kCol87);
            p.textB(kLCrimeRow[1],
                    core::order_name(static_cast<core::OrderKind>(c.order_type)),
                    kCol87);
            const std::size_t risk = c.witnesses.size();
            p.textB(kLCrimeRow[4],
                    risk > 7 ? "Risk: high" : risk > 3 ? "Risk: fair"
                                                       : "Risk: poor",
                    kCol87);
        }
        pager(kLPrev, n > 0 && clip.law_idx > 0);
        pager(kLNext, n > 0 && clip.law_idx < n - 1);
    } else if (clip.law_report == kLawRepLegal) {
        // Legal Proceedings (0x6C7D50 psL40-210): states 0/1/2 print one
        // line; in court the Judge / Attorney / person rows + the status.
        p.putB(mg_lwl1, 0, kLCrimePlate);
        const std::vector<LegalCase> cs = legal_cases();
        const int n = static_cast<int>(cs.size());
        if (clip.law_idx >= n) clip.law_idx = n > 0 ? n - 1 : 0;
        if (n > 0) {
            const LegalCase& cse = cs[static_cast<std::size_t>(clip.law_idx)];
            const std::string nm = wq.person_nick_sur(cse.person);
            const std::string agency = cse.fbi ? "the FBI" : "the police";
            const std::string crime =
                core::order_name(static_cast<core::OrderKind>(cse.order_type));
            std::string line;
            std::string status;
            if (cse.state == 0) {
                line = nm + " wanted by " + agency + " for " + crime;
            } else if (cse.state == 1) {
                line = nm + " arrested by " + agency + " for " + crime;
            } else if (cse.state == 2) {
                line = agency + " have dropped the case against " + nm +
                       " for " + crime;
                line[0] = static_cast<char>(
                    std::toupper(static_cast<unsigned char>(line[0])));
            } else {
                line = "For " + crime + ".";
                static constexpr const char* kStatus[3] = {
                    "Status: Interrogating", "Status: Part read",
                    "Status: Adjourned"};
                static constexpr const char* kVerdict[4] = {
                    "Status: No verdict", "Verdict: Not guilty",
                    "Verdict: Guilty", "Status: Case dropped"};
                status = cse.court_state < 3
                             ? kStatus[cse.court_state < 0 ? 0 : cse.court_state]
                             : kVerdict[cse.verdict & 3];
                // The in-court sub-panel (+14821).
                p.putB(mg_lwl1, 17, kLCourtPlate);
                const int np = static_cast<int>(cse.people.size());
                if (clip.law_person >= np) clip.law_person = np > 0 ? np - 1 : 0;
                if (np > 0)
                    p.textB(kLCourtRow[0],
                            wq.person_nick_sur(
                                cse.people[static_cast<std::size_t>(
                                    clip.law_person)]),
                            kCol101);
                if (cse.judge1 > 0 && cse.judge1 <= all.size())
                    p.textB(kLCourtRow[1],
                            "Judge: " + wq.person_nick_sur(cse.judge1 - 1),
                            kCol101);
                if (cse.attorney1 > 0 && cse.attorney1 <= all.size())
                    p.textB(kLCourtRow[2],
                            "Attorney: " +
                                wq.person_nick_sur(cse.attorney1 - 1),
                            kCol101);
                p.putB(mg_lwl, kLPersPrev.f[np > 0 && clip.law_person > 0 ? 0 : 2],
                       kLPersPrev.b);
                p.putB(mg_lwl,
                       kLPersNext.f[np > 0 && clip.law_person < np - 1 ? 0 : 2],
                       kLPersNext.b);
            }
            const auto lines = wrap_lines(bx_.app.assets, line, 168, 4);
            for (std::size_t i = 0; i < lines.size(); ++i)
                p.textB(kLCrimeRow[i], lines[i], kCol87);
            if (!status.empty()) p.textB(kLCrimeRow[4], status, kCol87);
        }
        pager(kLPrev, n > 0 && clip.law_idx > 0);
        pager(kLNext, n > 0 && clip.law_idx < n - 1);
    }
}

// The card goes over the Clipboard (0x473150, then 0x4735E0), so the
// screen draws it after the page, the spine and the plate.
void LawyerPage::draw_card(const BookPaint& p) const {
    const core::World& world = bx_.app.world;
    const BookState& clip = bx_.st;
    const auto& a8 = bx_.app.assets;
    const WorldQueries& wq = bx_.wq;
    const std::size_t human = human_gang_slot(world);
    const auto& all = world.entities().all();
    const std::uint32_t law1 =
        human < world.gangs().size() ? world.gangs()[human].attorney_index1 : 0;
    const bool has_lawyer = law1 > 0 && law1 <= all.size() && all[law1 - 1].alive;
    // The job card (0x4735E0, primary 8): the plate, Cancel / Confirm, the rows.
    if (clip.law_orders && clip.law_order >= 0) {
        const auto& os = a8.mg_os;
        p.put_hotB(a8.mg_os1, 3, ui::kBJobCard);
        p.put_hotB(os, 0, ui::kBJcCancel);
        const bool area_picked = clip.order_pending == kEmployPoliceKind &&
                                 clip.target_staged && !clip.area_sel.empty();
        const bool ready = clip.law_order == 1   ? area_picked
                           : clip.law_order == 0 ? clip.law_pick >= 0
                                                 : true;
        p.put_hotB(os, ready ? 4u : 14u, ui::kBJcConfirm);
        p.putB(a8.mg_os1, 2, ui::kBJobSheet);
        static constexpr const char* kOrderName[4] = {"Bribe Officials", "Employ Police",
                                                      "Go Straight", "Run for Office"};
        const Rgba c87 = (*a8.pal)[87];
        const bool stra = world.politics().straight[human];
        const bool camp = world.politics().campaigning[human];
        std::string nm;
        if (has_lawyer) nm = wq.person_nick_sur(law1 - 1);
        p.textB(ui::kBJobLine[0], nm, c87);
        p.textB(ui::kBJobLine[1],
                clip.law_order == 2 && stra ? "Resume Crime"
                : clip.law_order == 3 && camp ? "Withdraw"
                                              : kOrderName[clip.law_order],
                c87);
        if (clip.law_order == 0) {
            // 0x5B8920: the target row is "%s %s", the person's two names.
            std::string first, nick, sur;
            std::string who;
            if (clip.law_pick >= 0) {
                const auto& ents = world.entities().all();
                if (clip.law_pick_ent != SIZE_MAX && clip.law_pick_ent < ents.size()) {
                    if (wq.person_triple(ents[clip.law_pick_ent], first, nick, sur))
                        who = first + " " + sur;
                } else if (world.official_name(clip.law_pick == kClipOfficialMayor
                                                   ? core::World::kOfficialMayor
                                                   : core::World::kOfficialFbiHead,
                                               first, sur)) {
                    who = first + " " + sur;
                }
            } else {
                who = "Select person";
            }
            p.textB(ui::kBJobLine[2], who, c87);
        } else if (clip.law_order == 1) {
            // 0x5B6DA0 at the open: "Select territory" (+11716); the gang
            // card's reading once cells are picked. 0x5B8920 writes no cost
            // row for page 0x1A.
            p.textB(ui::kBJobLine[2], area_picked ? "Territory selected" : "Select territory",
                    c87);
        }
        if (!clip.lawyer_status.empty()) {
            p.textB(ui::kBJobLine[3], clip.lawyer_status, c87);
        } else if (clip.law_order == 0 && clip.law_pick >= 0) {
            using BT = core::World::BribeTarget;
            static constexpr BT kWho[5] = {BT::Mayor, BT::Chief, BT::Judge, BT::DA, BT::FbiHead};
            // 0x5B8920 L80: "With $%i", the person's quote vt+0x64.
            p.textB(ui::kBJobLine[3],
                    "With $" + std::to_string(world.bribe_official_quote(human, kWho[clip.law_pick])),
                    c87);
        }
    }
}

void LawyerPage::draw_type_strip(const BookPaint& p) const {
    const BookState& st = bx_.st;
    if (st.left_mode != BookLeft::Lawyer || st.law_report != kLawRepCrimes)
        return;
    // 0x471280 psL75-81: the base plate, the selected type lit (fr1+t), the
    // types without records dimmed (fr12+t).
    const auto& mg_lwr = bx_.app.assets.mg_lwr;
    p.put_hot(mg_lwr, 0, kTypeStripX, kTypeStripY);
    for (int t = 0; t < kLawTypes; ++t) {
        const int sx = kTypeStripX + ui::kVerbSlotX;
        const int sy = kTypeStripY + ui::verb_slot_y(t);
        const auto ut = static_cast<std::size_t>(t);
        if (crimes_of_type(t).empty())
            p.put_hot(mg_lwr, 12 + ut, sx, sy);
        else if (t == st.law_type)
            p.put_hot(mg_lwr, 1 + ut, sx, sy);
    }
}

}  // namespace goc::game::ui::book