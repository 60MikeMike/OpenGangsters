#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/accountant_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/spr_font.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

namespace {

// The 0x4747C0 records the page draws beyond the shared card berths
// (ui::kBCard*), as dual 640/800 berths read from the shipped .data tables
// 0x7A8A68 (640) / 0x7AD758 (800).
constexpr B kBAcctHeader{45, 38, 56, 48};       // +22 LL1 fr84 (800 fr85)
constexpr B kBAcctPortrait{47, 62, 59, 73};     // rect +28 (64x64 head)
constexpr B kBAcctNoFace{47, 62, 59, 73};       // +32 AcctLeft1 fr3
constexpr B kBAcctOverlay{47, 62, 59, 73};      // +38 LL fr28 / +44 LL fr29
constexpr B kBAcctFrame{37, 58, 43, 69};        // +56 LL1 fr1
constexpr B kBAcctPip0{119, 110, 147, 139};     // +260 LL1 fr3 / +290 fr4
constexpr int kPipPitch6 = 16, kPipPitch8 = 19;
// Panel C, Tax Evasion (+666 / +724 plates, the WEEK label + value rows,
// the "Not Covered" header + amount, the +730 close button).
constexpr B kBTaxPlate{44, 184, 57, 225};       // AcctLeft1 fr2
constexpr B kBTaxRows{55, 228, 70, 280};        // AcctLeft1 fr0
constexpr short kTaxRowY6[8] = {231, 258, 283, 309, 335, 361, 387, 413};
constexpr short kTaxRowY8[8] = {279, 314, 347, 381, 415, 449, 483, 517};
constexpr short kTaxLabelX6 = 57, kTaxLabelX8 = 75;
constexpr short kTaxValueX6 = 148, kTaxValueX8 = 189;
constexpr B kBTaxHeader{57, 198, 75, 239};      // "Not Covered"
constexpr B kBTaxAmount{57, 211, 75, 257};
constexpr B kBTaxClose{234, 426, 298, 530};     // AcctLeft fr17 21x22
// Panel D, Audit (+1238 backdrop, three AcctLeft1 fr1 boxes, labels,
// values, L's portrait / frame / names / location / wage).
constexpr B kBAudPlate{44, 168, 45, 210};       // LL1 fr19
constexpr B kBAudBox[3] = {{53, 294, 68, 358}, {53, 333, 68, 422},
                           {53, 372, 68, 486}};
constexpr B kBAudLabel[3] = {{55, 297, 72, 362}, {55, 336, 72, 425},
                             {55, 375, 72, 490}};
constexpr B kBAudValue[3] = {{146, 309, 184, 385}, {146, 348, 184, 449},
                             {146, 387, 184, 513}};
constexpr B kBAudPortrait{47, 167, 59, 214};    // rect +1102
constexpr B kBAudFrame{37, 163, 43, 210};       // +1106 LL1 fr1
constexpr B kBAudNick{120, 190, 146, 243};      // +1132
constexpr B kBAudLast{120, 205, 146, 261};      // +1152
constexpr B kBAudPlace{120, 236, 146, 284};     // +1218
constexpr B kBAudWage{209, 258, 258, 329};      // +1198

// A dual berth as a widget rect at a 640-design size (the drawn berth).
WidgetRect berth_widget(const PageSpace& ps, const B& b, int w6, int h6) {
    return {ps.BX(b), ps.BY(b), ps.W(w6), ps.W(h6)};
}

// The t2 strip item berth (the reports / orders column at (243,44) /
// (307,51); the 640 t2 offsets {17, 38+..} = kRepItemY6, the 800 set
// x +20 / kRepItemY8 — the gang page's same strip table).
void strip_item_xy(const PageSpace& ps, int i, int* wx, int* wy) {
    if (ps.hi) {
        *wx = ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s);
        *wy = ps.oy + static_cast<int>(ui::kRepItemY8[i] * ps.s);
    } else {
        *wx = ps.X(ui::kCatColX + ui::kCatSlotX);
        *wy = ps.Y(ui::kRepItemY6[i]);
    }
}

}  // namespace

std::size_t AccountantPage::accountant() const {
    const core::World& w = bx_.app.world;
    const int hgi = human_gang_idx(w);
    if (hgi < 0) return SIZE_MAX;
    const std::uint32_t a1 =
        w.gangs()[static_cast<std::size_t>(hgi)].accountant_index1;
    const auto& all = w.entities().all();
    if (a1 == 0 || a1 > all.size() || !all[a1 - 1].alive) return SIZE_MAX;
    return a1 - 1;
}

namespace {
// The VM +37 / +38 portrait states (0x6004C0 psL155-159 over person +0x84):
// bit 0x80000 -> +38 (LL fr29, no portrait), else bit 0x80 -> +37 (LL
// fr28 over the portrait). The recode's states for those bits are the gang
// card's captivity pair: arrested / jailed = 0x80 (the
// app.cpp "arrested (0x80)" selection rule), kidnap captive = 0x80000
// (the bit's meaning is inference, recorded).
bool acct_jailed(const core::Entity& e) {
    return e.arrested || e.custody || e.jail_weeks > 0;
}
bool acct_kidnapped(const core::World& w, std::size_t ei) {
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == static_cast<std::uint32_t>(ei) + 1)
            return true;
    return false;
}
}  // namespace

std::array<int, kAcctReports> AccountantPage::report_states() const {
    const core::World& w = bx_.app.world;
    // 0x6004C0 psL161-187: all five start disabled (2), Finances always
    // enables.
    std::array<int, kAcctReports> st{0, 2, 2, 2, 2};
    // 720 Bribes: enabled while the Clipboard's +11611 != 2 (0x507920: 2 = every
    // mode-3 list is empty).
    if (clipboard_bribed_any(bx_)) st[1] = 0;
    // 721 Police on Payroll: panel+10520 (list 8's count) && +14596 (gang+0x48C,
    // the attorney).
    const int hgi = human_gang_idx(w);
    if (hgi >= 0 &&
        w.gangs()[static_cast<std::size_t>(hgi)].attorney_index1 != 0 &&
        clipboard_payroll_any(bx_))
        st[2] = 0;
    const std::size_t ai = accountant();
    if (ai != SIZE_MAX) {
        const core::Entity& e = w.entities().all()[ai];
        if (!acct_kidnapped(w, ai) && !acct_jailed(e)) {
            st[3] = 0;   // 722 Tax Evasion
            // 723 Audit results: acct+0xF4 (the audited lieutenant) != 0.
            if (bx_.st.acct_audit_l != SIZE_MAX) st[4] = 0;
        }
    }
    return st;
}

int AccountantPage::audit_order_state() const {
    // VM +477: 0 when (+312 || 0x4034F4()==0), else 2; 2 without an
    // accountant (and left stale-2 in the captive states). REDUCTION: the
    // +312 / 0x4125F0 list gate is unread — the recode's once-a-week audit
    // availability (World::audit_available) stands in.
    const core::World& w = bx_.app.world;
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) return 2;
    if (acct_kidnapped(w, ai) || acct_jailed(w.entities().all()[ai])) return 2;
    return w.audit_available(human_gang_slot(w)) ? 0 : 2;
}

void AccountantPage::close_report() const {
    BookState& st = bx_.st;
    switch (st.acct_report) {
        case 0:   // Finances: the ledger closes, the map returns (setMode(0,2))
            st.acct_fin = false;
            set_pages(st, bx_.confirm, st.left_mode, BookRight::Map);
            break;
        case 3:
            st.acct_tax = false;
            break;
        case 4:
            st.acct_audit = false;
            break;
        case 1:
        case 2:   // 0x5207F0 cases 1, 2: the Clipboard they opened
            clipboard_close(bx_);
            break;
        default:
            break;
    }
}

void AccountantPage::layout(const PageSpace& ps, WidgetList& wl) const {
    clipboard_layout(bx_, ps, wl);   // 0x5E84B0 hosts it on page 7
    BookState& st = bx_.st;
    const std::size_t ai = accountant();
    const auto click = [this] { bx_.cues.play(UiCue::Click); };
    if (ai != SIZE_MAX) {
        // 'e' / 'f' (0x5E84B0 psL104-124): the sack / kill confirms.
        for (int k = 0; k < 2; ++k)
            wl.add(k == 0 ? kAcctSackId : kAcctKillId,
                   berth_widget(ps, ui::kBCardBtn[k], k == 0 ? 28 : 26, 25),
                   [this, k, ai] {
                       const WorldQueries& wq = bx_.wq;
                       std::string nick, sur;
                       wq.person_ident(bx_.app.world.entities().all()[ai],
                                       nick, sur);
                       char msg[160];
                       std::snprintf(msg, sizeof(msg),
                                     "Do you really want to %s \"%s\" %s?",
                                     k == 0 ? "sack" : "kill", nick.c_str(),
                                     sur.c_str());
                       bx_.confirm.active = true;
                       bx_.confirm.text = msg;
                       bx_.confirm.buttons = 4;
                       if (k == 0)
                           bx_.confirm.on_yes = [this, ai] {
                               bx_.app.cmd.dismiss(
                                   {static_cast<std::uint32_t>(ai)});
                               bx_.cues.play(UiCue::Click);
                           };
                       else
                           bx_.confirm.on_yes = [this, ai] {
                               bx_.app.cmd.kill_member(
                                   {static_cast<std::uint32_t>(ai)});
                               bx_.cues.play(UiCue::Message);
                           };
                       bx_.cues.play(UiCue::Click);
                   });
        // 'j' Accountant's Pay: retail opens / closes the MoneyClip
        // (+5206). REDUCTION (the gang card's): +$5 per click on the
        // effective wage (ui::pay_step).
        wl.add(kAcctPayId, berth_widget(ps, ui::kBCardBtn[2], 26, 25),
               [this, ai] {
                   const core::Entity& e = bx_.app.world.entities().all()[ai];
                   bx_.app.cmd.set_pay({static_cast<std::uint32_t>(ai),
                                        ui::pay_step(e.wage, true)});
                   bx_.cues.play(UiCue::Click);
               });
    }
    // 'v' / 'w': the column toggles (the shared gang-page berths).
    wl.add(kAcctReportsTogId, page_widget(ps, ui::kTogReportsHit),
           [&st, click] {
               click();
               if (st.acct_strip != BookState::kAcctStripReports) {
                   drop_job_card(st);   // 0x403E45(0)
                   st.acct_strip = BookState::kAcctStripReports;
                   st.acct_report = -1;
               }
           });
    wl.add(kAcctOrdersTogId, page_widget(ps, ui::kTogOrdersHit),
           [this, &st, click] {
               click();
               if (st.acct_strip != BookState::kAcctStripOrders) {
                   close_report();
                   st.acct_fin = false;
                   st.acct_tax = false;
                   st.acct_strip = BookState::kAcctStripOrders;
               }
           });
    // The Reports strip (719-723, while +5217): disabled items hit 11
    // (no id, 0x62ACA0 tail) — they take no widget.
    if (st.acct_strip == BookState::kAcctStripReports) {
        const auto rs = report_states();
        for (int i = 0; i < kAcctReports; ++i) {
            if (rs[static_cast<std::size_t>(i)] == 2) continue;
            int wx = 0, wy = 0;
            strip_item_xy(ps, i, &wx, &wy);
            wl.add(kAcctReportId0 + i, {wx, wy, ps.W(34), ps.W(34)},
                   [this, &st, i, ai, click] {
                       click();
                       // psL223-279: the open report closes first; the lit
                       // item again deselects.
                       const int was = st.acct_report;
                       if (ai != SIZE_MAX || was == 1 || was == 2) close_report();
                       if (was == i) {
                           st.acct_report = -1;
                           return;
                       }
                       st.acct_report = i;
                       switch (i) {
                           case 0:   // Finances -> the right-page ledger
                               if (st.right_mode != BookRight::Ledger)
                                   set_pages(st, bx_.confirm, st.left_mode,
                                             BookRight::Ledger);
                               st.acct_report = 0;
                               st.acct_fin = true;
                               break;
                           case 1:
                           case 2:
                               // 0x5E84B0 cases 1, 2: the Clipboard in mode 3, or
                               // People masked to Police > On Payroll. An empty
                               // list shuts it again. Retail then shows its
                               // target-map child, setMode(0,4); the recode's map
                               // page hosts the Clipboard's highlight.
                               if (i == 1 ? !clipboard_open_bribed(bx_)
                                          : !clipboard_open_payroll(bx_))
                                   st.acct_report = -1;
                               else if (st.right_mode != BookRight::Map)
                                   set_pages(st, bx_.confirm, st.left_mode, BookRight::Map);
                               break;
                           case 3:
                               st.acct_tax = true;
                               break;
                           case 4:
                               st.acct_audit = true;
                               break;
                           default:
                               break;
                       }
                   });
        }
    }
    // The Orders strip (729 Audit, while +5218): retail opens the job card
    // for the Audit order (+5336=24, 0x5B1B60(1)). REDUCTION: the recode's
    // audit is the World::politics_audit levy settle ('s AUDIT verb).
    if (st.acct_strip == BookState::kAcctStripOrders &&
        audit_order_state() != 2) {
        int wx = 0, wy = 0;
        strip_item_xy(ps, 0, &wx, &wy);
        wl.add(kAcctAuditOrderId, {wx, wy, ps.W(34), ps.W(34)}, [this] {
            const std::size_t hg = human_gang_slot(bx_.app.world);
            if (bx_.app.cmd.audit({static_cast<std::uint32_t>(hg)}).ok)
                bx_.cues.play(UiCue::Message);
            else
                bx_.cues.play(UiCue::Invalid);
        });
    }
    // 'g' Evade Tax (+246 AcctLeft 14-16): the accountant's evade toggle.
    if (ai != SIZE_MAX)
        wl.add(kAcctEvadeId, berth_widget(ps, ui::kBCardBtn[3], 26, 25),
               [this] {
                   const core::World& w = bx_.app.world;
                   const std::size_t hg = human_gang_slot(w);
                   bx_.app.cmd.set_evade_tax(
                       {static_cast<std::uint32_t>(hg),
                        !w.politics().tax_evading[hg]});
                   bx_.cues.play(UiCue::Click);
               });
    // 'n' the Tax Evasion panel's close (+730, while +14558).
    if (st.acct_tax)
        wl.add(kAcctTaxCloseId, berth_widget(ps, kBTaxClose, 21, 22),
               [this, &st, click] {
                   click();
                   close_report();
                   st.acct_report = -1;
               });
}

void AccountantPage::draw(const BookPaint& p, float mx, float my) const {
    const BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const WorldQueries& wq = bx_.wq;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const auto& pal = a.pal;
    const auto ink = [&](int idx) {
        return (*pal)[static_cast<std::uint8_t>(idx)];
    };
    const auto portrait = [this](std::size_t e) -> const assets::Sprite* {
        return hooks_.portrait ? hooks_.portrait(e) : nullptr;
    };
    // Header plate (+22): LL1 fr84 on the 640 set, fr85 on the 800 set.
    p.putB(a.mg_ll1, ps.hi ? 85u : 84u, kBAcctHeader);
    // The Reports strip (+478, while +5217): AcctLeft fr0 column; items lit
    // fr2+i (the selected report) / disabled fr7+i (0x629B10 states).
    if (st.acct_strip == BookState::kAcctStripReports) {
        p.put_hotB(a.mg_al, 0, ui::kBCatCol);
        auto rs = report_states();
        if (st.acct_report >= 0 && st.acct_report < kAcctReports)
            rs[static_cast<std::size_t>(st.acct_report)] = 1;
        for (int i = 0; i < kAcctReports; ++i) {
            const int s = rs[static_cast<std::size_t>(i)];
            if (s == 0) continue;
            int wx = 0, wy = 0;
            strip_item_xy(ps, i, &wx, &wy);
            p.put_at(a.mg_al,
                     static_cast<std::size_t>((s == 1 ? 2 : 7) + i), wx, wy,
                     true);
        }
    }
    // The Orders strip (+494, while +5218): AcctLeft fr1; the Audit item
    // dim fr13 while disabled (lit fr12 only while its job card is pending
    // — +5336=24 — which the recode's audit reduction never holds).
    if (st.acct_strip == BookState::kAcctStripOrders) {
        p.put_hotB(a.mg_al, 1, ui::kBCatCol);
        if (audit_order_state() == 2) {
            int wx = 0, wy = 0;
            strip_item_xy(ps, 0, &wx, &wy);
            p.put_at(a.mg_al, 13, wx, wy, true);
        }
    }
    // The column toggles (+450 Reports LL 35/36/37 by +5217, +464 Orders
    // LL 38/39/40 by +5218) at the gang page's berths.
    p.put_hotB(a.mg_ll, st.acct_strip == BookState::kAcctStripOrders ? 39 : 38,
               ui::kBTogOrders);
    p.put_hotB(a.mg_ll, st.acct_strip == BookState::kAcctStripReports ? 36 : 35,
               ui::kBTogReports);
    const std::size_t ai = accountant();
    if (ai == SIZE_MAX) {
        // No accountant: the +32 face (AcctLeft1 fr3) instead of the card.
        p.putB(a.mg_al1, 3, kBAcctNoFace);
    } else {
        const core::Entity& e = world.entities().all()[ai];
        const bool kidnapped = acct_kidnapped(world, ai);
        const bool jailed = !kidnapped && acct_jailed(e);
        const auto draw_face = [&](std::size_t ent, const B& b) {
            if (const assets::Sprite* pt = portrait(ent))
                draw_sprite_scaled(out, *pt, ps.BX(b), ps.BY(b), ps.W(64),
                                   ps.W(64));
        };
        if (jailed) {
            draw_face(ai, kBAcctPortrait);
            p.putB(a.mg_ll, 28, kBAcctOverlay);
        } else if (kidnapped) {
            p.putB(a.mg_ll, 29, kBAcctOverlay);
        } else {
            draw_face(ai, kBAcctPortrait);
            p.put_hotB(a.mg_ll1, 1, kBAcctFrame);
        }
        // Progress badge (+62 pieceN LL1 fr30+n): n from person +0x10C
        // over city dword 0x86E4 (0x6004C0 psL146-154). The recode carries
        // neither field: REDUCTION n = 0, the empty badge.
        p.putB(a.mg_ll1, 30, ui::kBCardDial);
        // Names (+98 first / +118 'nick' / +138 last): colour 101, state 2
        // (colour 3) when wage + 20 < demand (psL127-128). The names are
        // the gang card's Names.dat roll (the same person reads the same).
        const int wage = e.paid_wage();
        const int demand = e.wage_demand;
        const Rgba nink = wage + 20 < demand ? ink(3) : ink(101);
        if (a.names_dat) {
            const std::uint32_t nseed = e.id * 2654435761u + 12345u;
            const std::string full = a.names_dat->pick_full_name(nseed, false);
            const std::string nick = a.names_dat->pick_nickname(nseed);
            std::string fore = full, sur;
            const std::size_t sp = full.find(' ');
            if (sp != std::string::npos) {
                fore = full.substr(0, sp);
                sur = full.substr(sp + 1);
            }
            p.textB(ui::kBCardName[0], fore, nink);
            if (!nick.empty())
                p.textB(ui::kBCardName[1], "`" + nick + "'", nink);
            if (!sur.empty()) p.textB(ui::kBCardName[2], sur, nink);
        }
        // Stat plate (+158 LL1 fr65) + demand (+164, y 132) / wage (+184,
        // y 146), "$%i".
        p.putB(a.mg_ll1, 65, ui::kBCardMoneyPlate);
        p.textB(ui::kBCardPay, "$" + std::to_string(demand), nink);
        p.textB(ui::kBCardDemand, "$" + std::to_string(wage), nink);
        // The four card buttons (piece3 normal faces; Evade Tax shows the
        // accountant's evade toggle — +469 = acct+0xF8, the recode's
        // gang-level OrderSystem/politics tax_evading flag).
        const bool evading =
            world.politics().tax_evading[human_gang_slot(world)];
        p.putB(a.mg_ll, 6, ui::kBCardBtn[0]);
        p.putB(a.mg_ll, 9, ui::kBCardBtn[1]);
        p.putB(a.mg_ll, 18, ui::kBCardBtn[2]);
        p.putB(a.mg_al, evading ? 15u : 14u, ui::kBCardBtn[3]);
        // The counter digit (+90/+94/+76, LL1 d0 fr43): person +0xAC != 0
        // — the personal-car pointer (0x4BFE00), the recode's bound
        // car (Entity::vehicle_index1).
        if (a.mg_ll1)
            draw_digits(out, *p.bk(a.mg_ll1), 43,
                        ps.BX(ui::kBCardDigit[2]), ps.BY(ui::kBCardDigit[2]),
                        ps.W(18), ps.W(13), e.vehicle_index1 != 0 ? 1 : 0,
                        false, ps.s);
        // Intelligence pips (+260+6k LL1 fr3 full, +290+6k fr4 half).
        const int pips = kAcctIntPips[static_cast<std::size_t>(
            e.intelligence >> 4)];
        const int full = pips >> 1;
        const auto pip_at = [&](int k, std::size_t fr) {
            const int wx = ps.hi ? ps.ox + static_cast<int>(
                                               (kBAcctPip0.x8 + kPipPitch8 * k) *
                                               ps.s)
                                 : ps.X(kBAcctPip0.x6 + kPipPitch6 * k);
            p.put_at(a.mg_ll1, fr, wx, ps.BY(kBAcctPip0), false);
        };
        for (int k = 0; k < full; ++k) pip_at(k, 3);
        if (pips & 1) pip_at(full, 4);
    }
    // ---- Panel C, Tax Evasion (+14558; 0x51F450 fill) ----
    if (st.acct_tax) {
        p.putB(a.mg_al1, 2, kBTaxPlate);
        p.putB(a.mg_al1, 0, kBTaxRows);
        const core::Entity* acc =
            ai != SIZE_MAX ? &world.entities().all()[ai] : nullptr;
        for (int w = 0; w < 8; ++w) {
            const B lb{kTaxLabelX6, kTaxRowY6[w], kTaxLabelX8, kTaxRowY8[w]};
            const B vb{kTaxValueX6, kTaxRowY6[w], kTaxValueX8, kTaxRowY8[w]};
            p.textB(lb, "WEEK " + std::to_string(w + 1), ink(177));
            if (acc) {
                const int v = acc->evasion_ring[static_cast<std::size_t>(
                    acct_ring_index(acc->evasion_slot, w))];
                p.textB(vb, format_money(v), ink(12));
            }
        }
        p.textB(kBTaxHeader, "Not Covered", ink(177));
        const int hgi = human_gang_idx(world);
        const long long pool =
            hgi >= 0 ? world.gangs()[static_cast<std::size_t>(hgi)]
                           .ledger.launder_pool
                     : 0;
        p.textB(kBTaxAmount, format_money(std::max<long long>(pool, 0)),
                ink(176));
        p.putB(a.mg_al, 17, kBTaxClose);
    }
    // ---- Panel D, Audit (+14555; 0x51F620 fill) over L = acct+0xF4 ----
    if (st.acct_audit) {
        p.putB(a.mg_ll1, 19, kBAudPlate);
        for (int k = 0; k < 3; ++k) p.putB(a.mg_al1, 1, kBAudBox[k]);
        static const char* kAudLabels[3] = {"TAKINGS", "DECLARED",
                                            "SHORTFALL"};
        for (int k = 0; k < 3; ++k)
            p.textB(kBAudLabel[k], kAudLabels[k], ink(74));
        const auto& all = world.entities().all();
        if (st.acct_audit_l < all.size()) {
            const core::Entity& l = all[st.acct_audit_l];
            // SHORTFALL = L+0x13C (Entity::skim_kept). TAKINGS = L+0x138 and
            // DECLARED = +0x138 - +0x13C need the lieutenant's week take,
            // which the recode does not carry (6.12 GAP): those
            // two value boxes stay empty — recorded, not invented.
            p.textB(kBAudValue[2], format_money(l.skim_kept), ink(74));
            if (const assets::Sprite* lp = portrait(st.acct_audit_l))
                draw_sprite_scaled(out, *lp, ps.BX(kBAudPortrait),
                                   ps.BY(kBAudPortrait), ps.W(64), ps.W(64));
            p.put_hotB(a.mg_ll1, 1, kBAudFrame);
            std::string nick, sur;
            wq.person_ident(l, nick, sur);
            p.textB(kBAudNick, nick, ink(101));
            p.textB(kBAudLast, sur, ink(101));
            if (l.has_home)
                p.textB(kBAudPlace, wq.place_label(l.home_col, l.home_row),
                        ink(101));
            p.textB(kBAudWage, "$" + std::to_string(l.paid_wage()),
                    ink(101));
        }
    }
    // Hover captions (the Tooltips.dat rows at record tip - 1).
    const auto& tooltips = a.tooltips;
    int cap = -1;
    const ui::PageProbe on{ps, mx, my};
    for (int k = 0; k < 4 && cap < 0 && ai != SIZE_MAX; ++k)
        if (ui::point_in_rect(mx, my, ps.BX(ui::kBCardBtn[k]),
                              ps.BY(ui::kBCardBtn[k]), ps.W(26), ps.W(25)))
            cap = kAcctBtnCap[k];
    if (cap < 0 && on(ui::kTogReportsHit)) cap = ui::kTogReportsTip;
    if (cap < 0 && on(ui::kTogOrdersHit)) cap = ui::kTogOrdersTip;
    for (int i = 0; i < kAcctReports && cap < 0; ++i) {
        if (st.acct_strip == BookState::kAcctStripOrders && i > 0) break;
        int wx = 0, wy = 0;
        strip_item_xy(ps, i, &wx, &wy);
        if (ui::point_in_rect(mx, my, wx, wy, ps.W(34), ps.W(34)))
            cap = st.acct_strip == BookState::kAcctStripReports
                      ? kAcctReportCap0 + i
                      : kAcctAuditOrderCap;
    }
    if (cap >= 0 && static_cast<std::size_t>(cap) < tooltips.size() &&
        !tooltips[static_cast<std::size_t>(cap)].empty()) {
        const std::string& hint = tooltips[static_cast<std::size_t>(cap)];
        const SprFont* hf = a.tip_font   ? &*a.tip_font
                            : a.ui_font  ? &*a.ui_font
                                         : nullptr;
        if (hf) {
            const int tw = hf->text_width(hint, 1);
            const int th = hf->line_height(1);
            int ax = static_cast<int>(mx) + ps.W(10);
            int ay = static_cast<int>(my) - th - 10;
            ax = std::clamp(ax, 0, std::max(0, out.w - tw - 12));
            ay = std::clamp(ay, 0, std::max(0, out.h - th - 8));
            fill_rect_alpha(out, ax, ay, tw + 12, th + 8, ink(253), 245);
            outline_rect(out, ax, ay, tw + 12, th + 8, 1, ink(213));
            hud_text(out, hf, ax + 6, ay + 4, 2, ink(134), hint);
        }
    }
}

}  // namespace goc::game::ui::book
