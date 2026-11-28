#include "game/ui/book/hire_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/sim/world.h"
#include "game/cell_info.h"
#include "game/sim_commands.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/drag_payload.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

// The +35 / +36 slot overlays (0x601390 over person +0x84): bit 0x80 jail
// (LieutLeft fr28 over the portrait), bit 0x80000 kidnapped (fr29 instead
// of it) — the recode's captivity pair, as the accountant page reads it.
bool hp_jailed(const core::Entity& e) {
    return e.arrested || e.custody || e.jail_weeks > 0;
}
bool hp_kidnapped(const core::World& w, std::size_t ei) {
    for (const auto& ab : w.orders().abductions())
        if (ab.status == 0 && ab.captive_index1 == static_cast<std::uint32_t>(ei) + 1)
            return true;
    return false;
}

namespace {

// The card's name triple (first / `nick' / surname) from the recode's
// name strings: `First "Nick" Last`, `"Nick" Last` or the two-part roll
// `Nick Last`.
struct NameTriple {
    std::string first, nick, last;
};
NameTriple split_name(const std::string& full) {
    NameTriple t;
    const std::size_t q0 = full.find('"');
    const std::size_t q1 =
        q0 == std::string::npos ? std::string::npos : full.find('"', q0 + 1);
    if (q1 != std::string::npos) {
        t.first = full.substr(0, q0);
        while (!t.first.empty() && t.first.back() == ' ') t.first.pop_back();
        t.nick = full.substr(q0 + 1, q1 - q0 - 1);
        t.last = full.substr(q1 + 1);
        while (!t.last.empty() && t.last.front() == ' ') t.last.erase(0, 1);
        return t;
    }
    const std::size_t sp = full.find(' ');
    if (sp == std::string::npos) {
        t.last = full;
    } else {
        t.nick = full.substr(0, sp);
        t.last = full.substr(sp + 1);
    }
    return t;
}

}  // namespace

// The PERSONNEL card's value 0x4607B0(person):
// base 100 (types 0x1A / 0x1B / 0x1F) or 50 (0x1C / 0x1D) + (vt+268 - fear(g) +
// hostility(g) + vt+272 + Intelligence) / 4 + 10 * vt+316, g = his faction bits,
// which a listed man carries as the recruiter's (0x4CF0A0 L862): 0x460A20's quote
// toward the human gang (core::wage_quote).
int hp_hire_cost(const core::World& w, const core::Entity& e) {
    core::Entity as_listed = e;
    as_listed.gang = human_gang_idx(w);
    return core::wage_quote(as_listed);
}

namespace {

int human_lieutenants(const core::World& w) {
    const int hg = human_gang_idx(w);
    return hg < 0 ? 0 : lieutenant_count(w.entities().all(), hg);
}

}  // namespace

std::vector<std::size_t> pool_hoods(const core::World& w) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].raw_tag == 29 && all[i].crew_leader_index1 == 0 &&
            w.human_member_live(i))
            out.push_back(i);
    return out;
}

std::vector<std::size_t> hoods_sorted(const core::World& w, int key) {
    std::vector<std::size_t> out = pool_hoods(w);
    const auto& all = w.entities().all();
    std::stable_sort(out.begin(), out.end(),
                     [&](std::size_t a, std::size_t b) {
                         return hp_skill(all[a], key) > hp_skill(all[b], key);
                     });
    if (out.size() > 96) out.resize(96);
    return out;
}

// The list build 0x602230 walks playerGang+636, the human's
// +0x27C (World::human_listed), and splits it by the type byte +10.
std::vector<std::size_t> personnel_rows(const core::World& w, int tab) {
    std::vector<std::size_t> out;
    const std::uint8_t ty = kHpTabType[std::clamp(tab, 0, 2)];
    const auto& all = w.entities().all();
    for (const std::size_t i : w.human_listed())
        if (all[i].raw_tag == ty) out.push_back(i);
    return out;
}

std::vector<std::size_t> hire_page_rows(const BookState& st,
                                        const core::World& w) {
    return st.right_mode == BookRight::Personnel
               ? personnel_rows(w, st.pers_tab)
               : hoods_sorted(w, st.hood_key);
}

void HirePage::deselect() const {
    BookState& st = bx_.st;
    close_clip();
    if (st.right_mode == BookRight::Personnel)
        st.pers_sel = -1;
    else
        st.hood_sel = -1;
}

void HirePage::close_clip() const { hp_clip_close(bx_); }

void hp_clip_close(const BookContext& bx_) {
    BookState& st = bx_.st;
    if (!st.hp_clip) return;
    st.hp_clip = false;
    // 0x416BF0 (HOODS): a changed pay commits through 0x680090 (cmd 12).
    // 0x416C50 (PERSONNEL) closes without a commit.
    if (st.right_mode != BookRight::Hoods || st.hood_sel < 0) return;
    const std::vector<std::size_t> rows = hire_page_rows(st, bx_.app.world);
    const std::size_t r =
        static_cast<std::size_t>(st.pers_scroll + st.hood_sel);
    if (r >= rows.size()) return;
    const core::Entity& e = bx_.app.world.entities().all()[rows[r]];
    if (st.hp_clip_val != e.paid_wage())
        bx_.app.cmd.set_pay({static_cast<std::uint32_t>(rows[r]),
                             st.hp_clip_val});
}

int HirePage::button_state(int id) const {
    const BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    // 159: the gang page's selected lieutenant has a full team (9) or no
    // unit list; 157: the gang holds 8 lieutenants.
    if (id == kHpTeamId) {
        if (st.roster.empty()) return 2;
        const std::size_t leader = st.roster[static_cast<std::size_t>(
            std::clamp(st.roster_sel, 0,
                       static_cast<int>(st.roster.size()) - 1))];
        if (team_size(w.entities().all(), leader) >= 9) return 2;
    }
    if (id == kHpPromoteId && human_lieutenants(w) >= 8) return 2;
    // A jailed / kidnapped selected HOODS slot forces 156 / 157 / 159.
    if (st.right_mode == BookRight::Hoods && st.hood_sel >= 0 &&
        (id == kHpKillId || id == kHpPromoteId || id == kHpTeamId)) {
        const std::vector<std::size_t> rows = hire_page_rows(st, w);
        const std::size_t r =
            static_cast<std::size_t>(st.pers_scroll + st.hood_sel);
        if (r < rows.size() &&
            (hp_jailed(w.entities().all()[rows[r]]) ||
             hp_kidnapped(w, rows[r])))
            return 2;
    }
    return 0;
}

namespace {

// The selected slot's button column: {id, row, normal frame}. HOODS:
// 155 sack (6), 156 kill (9), 157 promote (25), 158 pay (18), 159 team
// (79). PERSONNEL hood: 157 lieutenant (25), 158 pay demand (18), 159 team
// (79), 155 pool (22); specialists: 158 (18) row 1, 155 "Recruit" (79)
// row 4. Pressed = +1, disabled = +2 (800: fr111).
struct HpButton {
    int id, row;
    std::size_t fr;
};
std::vector<HpButton> hp_buttons(const BookState& st, const core::World& w,
                                 std::size_t row) {
    if (st.right_mode == BookRight::Hoods)
        return {{kHpSackId, 0, 6},
                {kHpKillId, 1, 9},
                {kHpPromoteId, 2, 25},
                {kHpPayId, 3, 18},
                {kHpTeamId, 4, 79}};
    const auto& all = w.entities().all();
    if (row < all.size() && all[row].raw_tag == 29)
        return {{kHpPromoteId, 0, 25},
                {kHpPayId, 1, 18},
                {kHpTeamId, 2, 79},
                {kHpSackId, 3, 22}};
    return {{kHpPayId, 1, 18}, {kHpSackId, 4, 79}};
}

}  // namespace

void HirePage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const bool pers = st.right_mode == BookRight::Personnel;
    const std::vector<std::size_t> rows = hire_page_rows(st, world);
    const int total = static_cast<int>(rows.size());
    const auto scroll_ref = [this, pers]() -> int& {
        return pers ? bx_.st.hire_scroll : bx_.st.pers_scroll;
    };
    const int scroll = hire_fill_clamp(scroll_ref(), total);
    int& sel_ref = pers ? st.pers_sel : st.hood_sel;
    const int sel = sel_ref;
    const std::size_t sel_row =
        sel >= 0 && scroll + sel < total
            ? rows[static_cast<std::size_t>(scroll + sel)]
            : SIZE_MAX;
    const auto& a = bx_.app.assets;
    // 0x58F810 (right 5 only): the clip spinners 162 / 163 first, then any
    // other point inside the clip piece is swallowed.
    if (!pers && st.hp_clip && sel_row != SIZE_MAX) {
        wl.add(kHpPayUpId,
               {ps.BX(ui::kBMoneyBtnL), ps.BY(ui::kBMoneyBtnL), ps.W(24),
                ps.W(24)},
               [this] {
                   bx_.st.hp_clip_val = std::min(999, bx_.st.hp_clip_val + 1);
                   bx_.cues.play(UiCue::Click);
               });
        wl.add(kHpPayDownId,
               {ps.BX(ui::kBMoneyBtnR), ps.BY(ui::kBMoneyBtnR), ps.W(24),
                ps.W(24)},
               [this] {
                   bx_.st.hp_clip_val = std::max(0, bx_.st.hp_clip_val - 1);
                   bx_.cues.play(UiCue::Click);
               });
        wl.add(kHpClipId,
               {ps.BX(ui::kBMoneyPlate), ps.BY(ui::kBMoneyPlate), ps.W(130),
                ps.W(132)});
    }
    // The strip: HOODS sort keys 743-753 (none disabled), PERSONNEL type
    // tabs 743-745 (2 = no candidates of that type).
    const int strip_n = pers ? 3 : 11;
    for (int i = 0; i < strip_n; ++i) {
        if (pers && personnel_rows(world, i).empty()) continue;
        wl.add(kHpStripId0 + i,
               page_widget(ps, kBHpStrip.x6 + ui::kVerbSlotX,
                           kBHpStrip.y6 + ui::verb_slot_y(i), 34, 34),
               [this, pers, i] {
                   BookState& s = bx_.st;
                   int& cur = pers ? s.pers_tab : s.hood_key;
                   if (cur == i) return;
                   deselect();
                   (pers ? s.hire_scroll : s.pers_scroll) = 0;
                   cur = i;
                   bx_.cues.play(UiCue::Click);
               });
    }
    // 165 "Close Page": setMode(0, 1) — the right page restores.
    wl.add(kHpCloseId,
           {ps.BX(kBHpCorner), ps.BY(kBHpCorner), ps.W(22), ps.W(21)},
           [this] {
               deselect();
               set_pages(bx_.st, bx_.confirm, bx_.st.left_mode,
                         BookRight::Restore);
               bx_.cues.play(UiCue::Click);
           });
    // The selected slot's buttons (hit-tested for the selected slot only;
    // a state-2 button is dead to 0x62A6C0).
    if (sel_row != SIZE_MAX) {
        for (const HpButton& b : hp_buttons(st, world, sel_row)) {
            if (button_state(b.id) == 2) continue;
            const B bb = hp_button(b.row);
            const WidgetRect r{ps.BX(bb), ps.BY(bb), ps.W(24), ps.W(24)};
            const int id = b.id;
            wl.add(id, r, [this, id, sel_row, pers] {
                BookState& s = bx_.st;
                const core::World& w = bx_.app.world;
                if (id == kHpPayId) {   // 158: the money clip toggle
                    if (s.hp_clip) {
                        close_clip();
                    } else {
                        // U13: HOODS 0x5E7E50 case 0x9E closes the gang page's
                        // clips first (0x416A70(1), 0x416B20(1): each commits).
                        // PERSONNEL's handler 0x5E8140 was not read for it.
                        if (!pers) pay_clip_close(bx_);
                        s.hp_clip = true;
                        s.hp_clip_val =
                            pers ? hp_hire_cost(w, w.entities().all()[sel_row])
                                 : w.entities().all()[sel_row].paid_wage();
                    }
                    bx_.cues.play(UiCue::Click);
                    return;
                }
                if (!pers) {
                    const std::size_t mi = sel_row;
                    if (id == kHpSackId || id == kHpKillId) {
                        // The factory 2-button dialog: "Do you really want
                        // to sack / kill \"%s\" %s?" (nick, surname).
                        std::string nick, sur;
                        const bool named =
                            bx_.wq.person_ident(w.entities().all()[mi], nick,
                                                sur);
                        char msg[160];
                        if (named)
                            std::snprintf(msg, sizeof(msg),
                                          "Do you really want to %s \"%s\" %s?",
                                          id == kHpSackId ? "sack" : "kill",
                                          nick.c_str(), sur.c_str());
                        else
                            std::snprintf(
                                msg, sizeof(msg), "Do you really want to %s %s?",
                                id == kHpSackId ? "sack" : "kill",
                                bx_.wq.member_label(mi, s.roster).c_str());
                        bx_.confirm.active = true;
                        bx_.confirm.text = msg;
                        const bool kill = id == kHpKillId;
                        bx_.confirm.on_yes = [this, mi, kill]() {
                            if (kill)
                                bx_.app.cmd.kill_member(
                                    {static_cast<std::uint32_t>(mi)});
                            else
                                bx_.app.cmd.dismiss(
                                    {static_cast<std::uint32_t>(mi)});
                            bx_.st.hood_sel = -1;
                            bx_.cues.play(UiCue::Click);
                        };
                        bx_.cues.play(UiCue::Click);
                        return;
                    }
                    deselect();
                    if (id == kHpPromoteId && hooks_.promote) hooks_.promote(mi);
                    if (id == kHpTeamId && hooks_.assign) hooks_.assign(mi);
                    return;
                }
                const int row = static_cast<int>(sel_row);
                deselect();
                if (id == kHpPromoteId) {
                    if (hooks_.hire_as_lieutenant) hooks_.hire_as_lieutenant(row);
                    return;
                }
                if (id == kHpTeamId) {
                    if (hooks_.hire_as_member) hooks_.hire_as_member(row);
                    return;
                }
                // 155: recruit to the pool, cmd 26 (0x5EE040: a tag 26 / 27
                // with the gang's slot filled raises the replace-confirm first).
                const std::uint8_t cand_tag = w.entities().all()[sel_row].raw_tag;
                const int hgi2 = human_gang_idx(w);
                const bool replacing =
                    hgi2 >= 0 &&
                    ((cand_tag == 26 &&
                      w.gangs()[static_cast<std::size_t>(hgi2)]
                              .accountant_index1 != 0) ||
                     (cand_tag == 27 &&
                      w.gangs()[static_cast<std::size_t>(hgi2)]
                              .attorney_index1 != 0));
                const auto commit_hire = [this, row]() {
                    const CmdResult r = bx_.app.cmd.hire_to_pool({row});
                    if (r.ok) {
                        bx_.cues.play(UiCue::Message);
                    } else {
                        bx_.cues.play(UiCue::Invalid);
                        // Order-refused voice, -7 (0x5BBEE0).
                        if (bx_.refusal_voice) bx_.refusal_voice(r.refusal);
                    }
                };
                if (replacing) {
                    bx_.confirm.active = true;
                    bx_.confirm.text =
                        cand_tag == 26
                            ? "Do you really want to replace your current "
                              "accountant?"
                            : "Do you really want to replace your current "
                              "lawyer?";
                    bx_.confirm.on_yes = commit_hire;
                    bx_.cues.play(UiCue::Click);
                } else {
                    commit_hire();
                }
            });
        }
    }
    // 233 (the hood tab only): "Move all hoods to pool", net cmd 47.
    if (pers && st.pers_tab == 2 && a.mg_lr && a.mg_lr->size() > 125) {
        const assets::Sprite& f = (*a.mg_lr)[125];
        wl.add(kHpAllPoolId,
               {ps.BX(kBHpAllPool), ps.BY(kBHpAllPool), ps.W(f.w),
                ps.W(f.h)},
               [this] {
                   deselect();
                   const CmdResult r = bx_.app.cmd.hire_all_to_pool();
                   if (r.ok) {
                       bx_.cues.play(UiCue::Message);
                   } else {
                       bx_.cues.play(UiCue::Invalid);
                       if (bx_.refusal_voice) bx_.refusal_voice(r.refusal);
                   }
               });
    }
    // The 231 / 232 arrows, present only while enabled
    // (a state-2 arrow is dead to 0x62A6C0); one click = four cards.
    if (hire_up_enabled(scroll))
        wl.add(kHireUpId,
               {ps.BX(kBHireUp), ps.BY(kBHireUp), ps.W(kHireArrowW),
                ps.W(kHireArrowH)},
               [this, scroll_ref] {
                   deselect();
                   int& s = scroll_ref();
                   s = hire_scroll_up(s);
                   bx_.cues.play(UiCue::Click);
               });
    if (hire_down_enabled(scroll, total))
        wl.add(kHireDownId,
               {ps.BX(kBHireDown), ps.BY(kBHireDown), ps.W(kHireArrowW),
                ps.W(kHireArrowH)},
               [this, scroll_ref, total, pers] {
                   deselect();
                   int& s = scroll_ref();
                   s = hire_scroll_down(s, total, pers);
                   bx_.cues.play(UiCue::Click);
               });
    // 166-169: the portrait rects select the slot.
    for (int k = 0; k < 4; ++k) {
        if (scroll + k >= total) break;
        wl.add(kHpSlotId0 + k, hp_portrait_widget(ps, k), [this, k, pers] {
            BookState& s = bx_.st;
            deselect();
            (pers ? s.pers_sel : s.hood_sel) = k;
            bx_.cues.play(UiCue::Click);
        });
    }
    (void)sel_ref;
}

void HirePage::draw(const BookPaint& p, float mx, float my) const {
    const core::World& world = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    BookState& st = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const Rgba kInk = bx_.inks.ink;
    const Rgba kInkRed = bx_.inks.red;
    const auto& a = bx_.app.assets;
    const bool pers = st.right_mode == BookRight::Personnel;
    const std::vector<std::size_t> rows = hire_page_rows(st, world);
    const int total = static_cast<int>(rows.size());
    int& scroll = pers ? st.hire_scroll : st.pers_scroll;
    scroll = hire_fill_clamp(scroll, total);
    int& sel = pers ? st.pers_sel : st.hood_sel;
    if (sel >= 0 && scroll + sel >= total) {
        sel = -1;
        st.hp_clip = false;
    }
    const auto held = [&](int x, int y, int w, int h) {
        return st.lmb && point_in_rect(mx, my, x, y, w, h);
    };
    // The strip: base plate + the lit key / tab, PERSONNEL's empty types
    // covered (0x471AD0 / 0x473B40 strip records +2318 / +2368).
    {
        const std::size_t base = pers ? 107 : 66, lit = pers ? 108 : 67,
                          dis = pers ? 111 : 78;
        p.put_hot(a.mg_lr, base, kBHpStrip.x6, kBHpStrip.y6);
        const int n = pers ? 3 : 11;
        const int cur = pers ? st.pers_tab : st.hood_key;
        for (int i = 0; i < n; ++i) {
            const int sx = kBHpStrip.x6 + ui::kVerbSlotX;
            const int sy = kBHpStrip.y6 + ui::verb_slot_y(i);
            const auto ui_ = static_cast<std::size_t>(i);
            if (pers && personnel_rows(world, i).empty())
                p.put_hot(a.mg_lr, dis + ui_, sx, sy);
            else if (i == cur)
                p.put_hot(a.mg_lr, lit + ui_, sx, sy);
        }
    }
    const auto stars = [&](int hs, B b0, int step6, int step8) {
        for (int n = 0; n < hs / 2 + (hs & 1); ++n) {
            const B b{static_cast<short>(b0.x6 + step6 * n), b0.y6,
                      static_cast<short>(b0.x8 + step8 * n), b0.y8};
            p.putB(a.mg_ll1, n < hs / 2 ? 3u : 4u, b);
        }
    };
    const auto money = [](int v) { return "$" + std::to_string(v); };
    for (int k = 0; k < 4; ++k) {
        if (scroll + k >= total) break;
        const std::size_t r = rows[static_cast<std::size_t>(scroll + k)];
        p.putB(a.mg_lr1, 4, hp_slot(kBHpPlate, k));
        NameTriple nm;
        std::uint32_t seed = 0;
        bool jailed = false, kidnapped = false, red = false;
        int key_byte_hs = 0;
        {
            const core::Entity& e = world.entities().all()[r];
            std::string first, nick, sur;
            if (wq.person_triple(e, first, nick, sur)) {
                nm.first = first;
                nm.nick = nick;
                nm.last = sur;
            } else if (pers) {
                nm = split_name(wq.person_name(e));
            } else {
                nm.last = wq.member_label(r, st.roster);
            }
            seed = e.id + 1;
        }
        if (!pers) {
            const core::Entity& e = world.entities().all()[r];
            jailed = hp_jailed(e);
            kidnapped = hp_kidnapped(world, r);
            red = e.paid_wage() + 20 < e.wage_demand;
            key_byte_hs = hp_half_stars(st.hood_key, hp_skill(e, st.hood_key));
        }
        const B pb = hp_slot(kBHpPortrait, k);
        if (kidnapped) {
            p.putB(a.mg_ll, 29, pb);
        } else {
            if (const assets::Sprite* pt =
                    cached_portrait(bx_.st, bx_.app.assets, seed))
                draw_sprite_scaled(out, *pt, ps.BX(pb), ps.BY(pb), ps.W(64),
                                   ps.W(64));
            if (jailed) p.putB(a.mg_ll, 28, pb);
        }
        // The pin rides normal portraits (HOODS); PERSONNEL always.
        if (pers || (!jailed && !kidnapped))
            p.putB(a.mg_ll1, 23, hp_slot(kBHpPin, k));
        if (sel == k) p.putB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
        const Rgba ink = red ? kInkRed : kInk;
        if (!nm.first.empty()) p.textB(hp_slot(kBHpName, k), nm.first, ink);
        if (!nm.nick.empty())
            p.textB(hp_slot(kBHpNick, k), "`" + nm.nick + "'", ink);
        p.textB(hp_slot(kBHpSurname, k), nm.last, ink);
        // The sort-key stars on the card top. B23: Hoods only: 0x473B40 draws none.
        if (!pers) stars(key_byte_hs, hp_slot(kBHpStar0, k), 16, 19);
        p.putB(a.mg_ll1, 63, hp_slot(kBHpPayBox, k));
        if (pers) {
            p.textB(hp_slot(kBHpPay, k),
                    money(hp_hire_cost(world, world.entities().all()[r])), kInk);
        } else {
            const core::Entity& e = world.entities().all()[r];
            p.textB(hp_slot(kBHpDemand, k), money(e.wage_demand), ink);
            p.textB(hp_slot(kBHpPay, k), money(e.paid_wage()), ink);
        }
    }
    p.putB(a.mg_ll, 62, kBHpCorner);
    // 233 on the hood tab (LieutRight fr125, pressed 126).
    if (pers && st.pers_tab == 2 && a.mg_lr && a.mg_lr->size() > 126) {
        const assets::Sprite& f = (*a.mg_lr)[125];
        p.putB(a.mg_lr,
               held(ps.BX(kBHpAllPool), ps.BY(kBHpAllPool), ps.W(f.w),
                    ps.W(f.h))
                   ? 126u
                   : 125u,
               kBHpAllPool);
    }
    // The SP_Res arrows (fr7 / fr10, pressed fr8 / fr11 while
    // LMB is held over them); a disabled arrow is not drawn.
    const auto arrow = [&](const B& b, std::size_t fr) {
        const bool h = held(ps.BX(b), ps.BY(b), ps.W(kHireArrowW),
                            ps.W(kHireArrowH));
        p.put_hotB(a.mg_spres, h ? fr + 1 : fr, b);   // B23: retail adds the hot spot
    };
    if (hire_up_enabled(scroll)) arrow(kBHireUp, kHireUpFr);
    if (hire_down_enabled(scroll, total)) arrow(kBHireDown, kHireDownFr);
    // B23: the notepad is drawn whatever is selected: Hoods always (0x7A6C1E, L329),
    // Personnel while its first slot is filled (0x7A75A6).
    if (!pers || total > scroll) p.putB(a.mg_ll1, 53, kBHpNotepad);
    // The detail panel for the selected slot.
    if (sel < 0) return;
    const std::size_t r = rows[static_cast<std::size_t>(scroll + sel)];
    const bool specialist = pers && world.entities().all()[r].raw_tag != 29;
    const auto skill_row = [&](int row, int i, std::uint8_t b) {
        const B lb{kHpLabelX6, kHpLabelY6[row], kHpLabelX8, kHpLabelY8[row]};
        p.textB(lb, kHpSkillNames[i], kInk);
        stars(hp_half_stars(i, b),
              B{kHpStarX6, kHpStarY6[row], kHpStarX8, kHpStarY8[row]}, 14,
              19);
    };
    if (specialist) {
        // Types 26 / 27: one row — Intelligence at the +1444 berth.
        skill_row(10, 0, world.entities().all()[r].intelligence);
    } else {
        for (int i = 0; i < 11; ++i)
            skill_row(i, i, hp_skill(world.entities().all()[r], i));
    }
    for (const HpButton& b : hp_buttons(st, world, r)) {
        const B bb = hp_button(b.row);
        std::size_t fr = b.fr;
        if (button_state(b.id) == 2)
            fr = ps.hi ? kHpDisabled8 : b.fr + 2;
        else if (held(ps.BX(bb), ps.BY(bb), ps.W(24), ps.W(24)) ||
                 (b.id == kHpPayId && st.hp_clip))
            fr = b.fr + 1;
        p.putB(a.mg_ll, fr, bb);
    }
    // The money clip (slot +48): HOODS = the pay being edited, PERSONNEL =
    // the hire value (read-only: 0x58F810 hit-tests 162 / 163 on right 5
    // only); the gang cash under it.
    if (!st.hp_clip) return;
    // B23: the order is plate, L, R, tally, bills, cash (0x471AD0 L2248-2304).
    p.putB(a.mg_ll, 97, ui::kBMoneyPlate);
    p.putB(a.mg_ll, 31, ui::kBMoneyBtnL);
    p.putB(a.mg_ll, 33, ui::kBMoneyBtnR);
    if (a.mg_ll1)
        draw_digits(out, *p.bk(a.mg_ll1), 5, ps.BX(ui::kBMoneyTally),
                    ps.BY(ui::kBMoneyTally), ps.W(84), ps.W(19),
                    st.hp_clip_val, true, ps.s);
    p.putB(a.mg_lwr1, 0, ui::kBMoneyBills);
    const int hgi = human_gang_idx(world);
    if (a.mg_lwr1 && hgi >= 0)
        draw_digits(out, *p.bk(a.mg_lwr1), 1, ps.BX(ui::kBMoneyCash),
                    ps.BY(ui::kBMoneyCash), ps.W(85), ps.W(21),
                    world.gangs()[static_cast<std::size_t>(hgi)].cash, true,
                    ps.s);
}

}  // namespace goc::game::ui::book
