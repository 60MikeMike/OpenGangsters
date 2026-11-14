#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/diplomacy_page.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using assets::Rgba;

namespace {
using ui::B;
// 0x4785D0 / 0x478C90, table +5140 = 0x7A9ED8 / 0x7AEBC8. Tooltip row = id - 1.
constexpr B kBGangTabs{11, 41, 11, 50};       // +22 Diplomacy fr0, ids 709-713
constexpr B kBSnitchTabs{11, 302, 11, 379};   // +880 fr35, ids 714-716 "Snitch"
constexpr short kTabY6[5] = {6, 58, 110, 162, 214};
constexpr short kTabY8[5] = {4, 68, 134, 199, 264};
constexpr short kTabX6 = 5, kTabX8 = 2;
constexpr B kBColumn{243, 44, 307, 51};       // +864 fr32, id 708 Map / Gangsters
constexpr B kBPanelSnitch{46, 142, 70, 183};  // +554 Diplomacy1 fr2
constexpr B kBPanelBack{46, 142, 56, 176};    // +204 Diplomacy1 fr0
constexpr B kBPanelFront{46, 142, 70, 183};   // +198 Diplomacy1 fr1
constexpr B kBBtn[5] = {{58, 202, 73, 250},   // +210.. fr17-21, ids 100-104
                        {97, 202, 122, 250},
                        {137, 202, 171, 250},
                        {176, 202, 220, 250},
                        {215, 202, 269, 250}};
constexpr B kBOwnMark[5] = {{53, 192, 66, 237},   // +350.. fr16: my setting
                            {92, 192, 115, 237},
                            {132, 192, 164, 237},
                            {171, 192, 213, 237},
                            {210, 192, 262, 237}};
constexpr B kBTheirMark[5] = {{53, 215, 66, 269},  // +380.. fr11+row: theirs
                              {92, 215, 115, 269},
                              {132, 215, 164, 269},
                              {171, 215, 213, 269},
                              {210, 215, 262, 269}};
constexpr B kBPort{47, 62, 59, 73};           // +44
constexpr B kBPin{44, 60, 56, 77};            // +54 LL1 fr23
constexpr B kBName[3] = {{120, 63, 146, 78}, {120, 78, 146, 96}, {120, 93, 146, 114}};
constexpr B kBBanner{62, 46, 95, 50};         // +120
constexpr B kBList{46, 287, 55, 348};         // +944 Diplomacy1 fr3
constexpr B kBRow0{60, 304, 74, 351};         // +950 + 20i
constexpr int kRows = 7, kRowPitch6 = 13, kRowPitch8 = 16, kRowW6 = 194, kRowW8 = 237;
// The snitch's money clip on the right page (+1090 ...).
constexpr B kBClip{425, 344, 535, 430};       // LL fr97
constexpr B kBClipBills{444, 379, 552, 473};  // LawyerRight1 fr0
constexpr B kBClipTop{436, 328, 543, 407};    // LL1 fr27
constexpr B kBClipAccept{436, 333, 557, 415};  // id 116 LL fr101-103
constexpr B kBClipReject{513, 333, 644, 415};  // id 117 LL fr104-106
constexpr B kBClipOffer{448, 404, 563, 506};
constexpr B kBClipCash{448, 434, 564, 540};

WidgetRect tab_rect(const PageSpace& ps, const B& base, int i) {
    const int x = ps.hi ? base.x8 + kTabX8 : base.x6 + kTabX6;
    const int y = (ps.hi ? base.y8 + kTabY8[i] : base.y6 + kTabY6[i]);
    return {ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
            ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), ps.W(33), ps.W(52)};
}
WidgetRect btn_rect(const PageSpace& ps, const B& b, int w6, int h6) {
    return {ps.BX(b), ps.BY(b), ps.W(w6), ps.W(h6)};
}
B row_b(int i) {
    return {kBRow0.x6, static_cast<short>(kBRow0.y6 + kRowPitch6 * i), kBRow0.x8,
            static_cast<short>(kBRow0.y8 + kRowPitch8 * i)};
}
}  // namespace

std::vector<std::size_t> DiplomacyPage::rival_rows() const {
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    std::vector<std::size_t> rows;
    // Every gang slot is walked; the page's capacity is its three
    // Snitch tabs.
    for (std::size_t g = 0; g < world.gangs().size(); ++g) {
        if (g == human || !world.gangs()[g].active) continue;
        if (rows.size() >= kDiploRivalRows) break;
        rows.push_back(g);
    }
    return rows;
}

std::vector<std::size_t> DiplomacyPage::prisoner_rows() const {
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const auto& abs = world.orders().abductions();
    const auto& all_p = world.entities().all();
    std::vector<std::size_t> rows;
    for (std::size_t ai = 0; ai < abs.size() && rows.size() < 4; ++ai) {
        const auto& ab = abs[ai];
        if (ab.captor_index1 == 0 || ab.captor_index1 > all_p.size())
            continue;
        if (all_p[ab.captor_index1 - 1].gang != static_cast<int>(human))
            continue;
        if (ab.captive_index1 == 0 || ab.captive_index1 > all_p.size())
            continue;
        if (!all_p[ab.captive_index1 - 1].alive) continue;
        rows.push_back(ai);
    }
    return rows;
}

// The rows of Map / Gangsters: the gang's people the player can name (the
// target gate's identity-known test).
std::vector<std::size_t> DiplomacyPage::known_people(std::size_t g) const {
    const core::World& world = bx_.app.world;
    const int human = human_gang_idx(world);
    std::vector<std::size_t> out;
    const auto& all = world.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < kRows; ++i) {
        if (all[i].kind != core::EntityKind::Person || !all[i].alive) continue;
        if (all[i].gang != static_cast<int>(g)) continue;
        if (static_cast<int>(g) == human || game::stage_person_ok(all[i], human))
            out.push_back(i);
    }
    return out;
}

void DiplomacyPage::layout(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    const core::World& world = bx_.app.world;
    const std::size_t human = human_gang_slot(world);
    const std::vector<std::size_t> rivals = rival_rows();
    // 709-713: the gang tabs (Red, Green, Blue, Orange; 713 Unattached has no
    // recode list). 0x5ECBA0 L165: picks the gang, leaves the snitch.
    for (int i = 0; i < 4 && i < static_cast<int>(world.gangs().size()); ++i) {
        if (!world.gangs()[static_cast<std::size_t>(i)].active) continue;
        wl.add(kDiploTabId0 + i, tab_rect(ps, kBGangTabs, i), [this, i] {
            bx_.st.dip_gang = i;
            bx_.st.dip_snitch = -1;
            bx_.st.dip_offer = -1;
            bx_.cues.play(UiCue::Click);
        });
    }
    // 714-716: the Snitch tabs.
    for (int i = 0; i < static_cast<int>(rivals.size()); ++i)
        wl.add(kDiploSnitchTabId0 + i, tab_rect(ps, kBSnitchTabs, i), [this, i] {
            bx_.st.dip_snitch = i;
            bx_.st.dip_gang = -1;
            bx_.st.dip_offer = -1;
            bx_.cues.play(UiCue::Click);
        });
    // 708: Map / Gangsters.
    wl.add(kDiploListId,
           ps.hi ? WidgetRect{ps.BX(kBColumn) + static_cast<int>(20 * ps.s),
                              ps.BY(kBColumn) + static_cast<int>(51 * ps.s), ps.W(34), ps.W(34)}
                 : WidgetRect{ps.BX(kBColumn) + 17, ps.BY(kBColumn) + 38, ps.W(34), ps.W(34)},
           [this] {
               // 0x5ECBA0 L119-141: 708 (and the corner 165) swap the right page, and
               // coming back from the map opens card +17660.
               BookState& ls = bx_.st;
               ls.dip_list = !ls.dip_list;
               ls.right_mode = ls.dip_list ? BookRight::Map : BookRight::Diplomacy;
               ls.map_dirty = true;
               if (!ls.dip_list && ls.dip_card < 0 && !card_rows().empty()) ls.dip_card = 0;
               bx_.cues.play(UiCue::Click);
           });
    if (st.dip_gang >= 0 && static_cast<std::size_t>(st.dip_gang) != human) {
        const auto g = static_cast<std::size_t>(st.dip_gang);
        // 100-104: Alliance / Peace / Cease Fire / Aggression / War
        // (0x750D70; cmd 45, World::set_player_stance).
        for (int s5 = 0; s5 < 5; ++s5)
            wl.add(kDiploStanceId0 + s5, btn_rect(ps, kBBtn[s5], 38, 35), [this, g, s5] {
                const core::World& w = bx_.app.world;
                bx_.app.cmd.set_stance({static_cast<std::uint32_t>(human_gang_slot(w)),
                                        static_cast<std::uint32_t>(g), s5});
                bx_.cues.play(s5 == 4 ? UiCue::Message : UiCue::Click);
            });
    }
    if (st.dip_snitch >= 0) {
        // The snitch's five "Information on <gang>" buttons, tips 472-476; the
        // recode's purchase is per rival.
        for (const std::size_t g : rivals) {
            if (g >= 5) continue;
            wl.add(kDiploOfferId0 + static_cast<int>(g),
                   btn_rect(ps, kBBtn[g], 38, 35), [this, g] {
                       bx_.st.dip_offer = static_cast<int>(g);
                       bx_.cues.play(UiCue::Click);
                   });
        }
    }
    if (st.dip_offer >= 0) {
        const auto g = static_cast<std::size_t>(st.dip_offer);
        wl.add(kDiploAcceptId, btn_rect(ps, kBClipAccept, 26, 25), [this, g] {
            const core::World& w = bx_.app.world;
            const CmdResult r = bx_.app.cmd.snitch_buy(
                {static_cast<std::uint32_t>(human_gang_slot(w)),
                 static_cast<std::uint32_t>(g)});
            bx_.st.diplo_status =
                r.ok ? "\"I know " + std::to_string(r.amount) + " of " +
                           w.gangs()[g].name + "'s hoods...\""
                     : r.reason;
            bx_.cues.play(r.ok ? UiCue::Message : UiCue::Invalid);
            if (r.ok) bx_.st.dip_offer = -1;
        });
        // No widget for 117 Reject: 0x5ECBA0 has no arm for it (B24, user decision).
    }
    // The left list (the +5088 panel in its page-14 branch); tabs 714-716 close it.
    if (st.dip_snitch < 0 && st.dip_gang >= 0) {
        st.dip_list_target = [this](std::size_t ent) {
            BookState& c = bx_.st;
            const std::vector<std::size_t> rows = card_rows();
            const auto it = std::find(rows.begin(), rows.end(), ent);
            if (it != rows.end()) {
                c.dip_scroll = static_cast<int>(it - rows.begin());
                c.dip_card = 0;
            }
        };
        clipboard_diplomacy_layout(bx_, ps, wl);
    }
    layout_cards(ps, wl);
}

// 0x74FE30 / 0x74EFA0: the shown gang's hoods the player can name, the boss
// object apart, sorted best first on key +17656.
std::vector<std::size_t> DiplomacyPage::card_rows() const {
    const BookState& st = bx_.st;
    const core::World& w = bx_.app.world;
    const int h = human_gang_idx(w);
    const auto& all = w.entities().all();
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const core::Entity& e = all[i];
        if (e.kind != core::EntityKind::Person || !e.alive || e.gang != st.dip_gang) continue;
        if (e.raw_tag < 26 || e.raw_tag > 30) continue;
        if (e.identity_known_to(h)) out.push_back(i);
    }
    std::stable_sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) {
        return hp_skill(all[a], st.dip_sort) > hp_skill(all[b], st.dip_sort);
    });
    return out;
}

namespace {
constexpr B kCardUp{584, 188, 723, 163};     // +2354 id 231, SP_Res fr7 / 8
constexpr B kCardDown{584, 244, 723, 232};   // +2368 id 232, fr10 / 11
constexpr B kCardDesel{401, 436, 401, 436};  // +2128 id 164, 23x21 on both rungs
constexpr int kCardUpId = 231, kCardDownId = 232, kCardDeselId = 164;
B card_sort_item(int i) {
    return {static_cast<short>(324 + 26), static_cast<short>(43 + 6 + 34 * i),
            static_cast<short>(410 + 27), static_cast<short>(51 + 9 + 43 * i)};
}
}  // namespace

void DiplomacyPage::layout_cards(const PageSpace& ps, WidgetList& wl) const {
    BookState& st = bx_.st;
    if (st.right_mode != BookRight::Diplomacy) return;
    const std::vector<std::size_t> rows = card_rows();
    const int n = static_cast<int>(rows.size());
    st.dip_scroll = std::clamp(st.dip_scroll, 0, std::max(0, n - 1));
    for (int k = 0; k < 4 && st.dip_scroll + k < n; ++k) {
        const B pb = hp_slot(kBHpPortrait, k);
        wl.add(kHpSlotId0 + k, WidgetRect{ps.BX(pb), ps.BY(pb), ps.W(64), ps.W(64)}, [this, k] {
            bx_.st.dip_card = k;
            bx_.cues.play(UiCue::Click);
        });
    }
    if (st.dip_scroll > 0)
        wl.add(kCardUpId, WidgetRect{ps.BX(kCardUp), ps.BY(kCardUp), ps.W(20), ps.W(30)}, [this] {
            BookState& c = bx_.st;
            c.dip_card = -1;
            c.dip_scroll = std::max(0, c.dip_scroll - 4);
            bx_.cues.play(UiCue::Click);
        });
    if (n - st.dip_scroll > 4)
        wl.add(kCardDownId, WidgetRect{ps.BX(kCardDown), ps.BY(kCardDown), ps.W(20), ps.W(30)}, [this] {
            BookState& c = bx_.st;
            c.dip_card = -1;
            c.dip_scroll += 4;
            bx_.cues.play(UiCue::Click);
        });
    if (st.dip_card >= 0)
        wl.add(kCardDeselId, WidgetRect{ps.BX(kCardDesel), ps.BY(kCardDesel), ps.W(23), ps.W(21)}, [this] {
            bx_.st.dip_card = -1;
            bx_.cues.play(UiCue::Click);
        });
    for (int i = 0; i < 11; ++i) {
        const B b = card_sort_item(i);
        wl.add(kHpStripId0 + i, WidgetRect{ps.BX(b), ps.BY(b), ps.W(34), ps.W(34)}, [this, i] {
            BookState& c = bx_.st;
            if (c.dip_sort != i) {
                c.dip_sort = i;
                c.dip_scroll = 0;
                c.dip_card = -1;
            }
            bx_.cues.play(UiCue::Click);
        });
    }
    wl.add(kHpCloseId, WidgetRect{ps.BX(kBHpCorner), ps.BY(kBHpCorner), ps.W(22), ps.W(21)}, [this] {
        BookState& c = bx_.st;
        c.dip_list = true;
        c.right_mode = BookRight::Map;
        c.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
}

// 0x478C90 (table +5068, the Hoods page's records): up to four cards,
// the notepad with the selected card's skills, the arrows, the corner, the strip.
void DiplomacyPage::draw_cards(const BookPaint& p, float mx, float my) const {
    const BookState& st = bx_.st;
    if (st.right_mode != BookRight::Diplomacy || st.left_mode != BookLeft::Diplomacy) return;
    const core::World& w = bx_.app.world;
    const WorldQueries& wq = bx_.wq;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const auto& all = w.entities().all();
    const Rgba ink = (*a.pal)[21];
    const Rgba red = (*a.pal)[176];
    const std::vector<std::size_t> rows = card_rows();
    const int n = static_cast<int>(rows.size());
    const auto stars = [&](int hs, B b0, int step6, int step8) {
        for (int k = 0; k < hs / 2 + (hs & 1); ++k) {
            const B b{static_cast<short>(b0.x6 + step6 * k), b0.y6,
                      static_cast<short>(b0.x8 + step8 * k), b0.y8};
            p.put_hotB(a.mg_ll1, k < hs / 2 ? 3u : 4u, b);
        }
    };
    for (int k = 0; k < 4 && st.dip_scroll + k < n; ++k) {
        const std::size_t r = rows[static_cast<std::size_t>(st.dip_scroll + k)];
        const core::Entity& e = all[r];
        p.put_hotB(a.mg_lr1, 4, hp_slot(kBHpPlate, k));
        const bool jailed = hp_jailed(e), kidnapped = hp_kidnapped(w, r);
        const bool selected = st.dip_card == k;
        const B pb = hp_slot(kBHpPortrait, k);
        const auto portrait = [&] {
            if (portrait_)
                if (const assets::Sprite* pt = portrait_(r))
                    draw_sprite_scaled(p.out, *pt, ps.BX(pb), ps.BY(pb), ps.W(64), ps.W(64));
        };
        if (kidnapped) {
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
            p.put_hotB(a.mg_ll, 29, pb);
        } else if (jailed) {
            portrait();
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
            p.put_hotB(a.mg_ll, 28, pb);
        } else {
            portrait();
            p.put_hotB(a.mg_ll1, 23, hp_slot(kBHpPin, k));
            if (selected) p.put_hotB(a.mg_ll1, 55, hp_slot(kBHpSelect, k));
        }
        // 0x603030: only the player's own hoods can read red.
        const bool own_red = st.dip_gang == human_gang_idx(w) && e.paid_wage() + 20 < e.wage_demand;
        const Rgba c = own_red ? red : ink;
        std::string first, nick, sur;
        if (wq.person_triple(e, first, nick, sur)) {
            p.textB(hp_slot(kBHpName, k), first, c);
            if (!nick.empty()) p.textB(hp_slot(kBHpNick, k), "\"" + nick + "\"", c);
            p.textB(hp_slot(kBHpSurname, k), sur, c);
        }
        stars(hp_half_stars(st.dip_sort, hp_skill(e, st.dip_sort)), hp_slot(kBHpStar0, k), 16, 19);
    }
    p.put_hotB(a.mg_ll1, 53, kBHpNotepad);
    const auto arrow = [&](const B& b, std::size_t fr) {
        const bool h = st.lmb && point_in_rect(mx, my, ps.BX(b), ps.BY(b), ps.W(20), ps.W(30));
        p.put_hotB(a.mg_spres, h ? fr + 1 : fr, b);
    };
    if (st.dip_scroll > 0) arrow(kCardUp, 7);
    if (n - st.dip_scroll > 4) arrow(kCardDown, 10);
    if (st.dip_card >= 0 && st.dip_scroll + st.dip_card < n) {
        const core::Entity& e = all[rows[static_cast<std::size_t>(st.dip_scroll + st.dip_card)]];
        for (int i = 0; i < 11; ++i) {
            p.textB(B{kHpLabelX6, kHpLabelY6[i], kHpLabelX8, kHpLabelY8[i]}, kHpSkillNames[i], ink);
            stars(hp_half_stars(i, hp_skill(e, i)), B{kHpStarX6, kHpStarY6[i], kHpStarX8, kHpStarY8[i]}, 14, 19);
        }
        // Five buttons, always state 2 and never hit-tested on this page (0x592EE0).
        static constexpr std::size_t kDisabled6[5] = {8, 11, 27, 20, 81};
        for (int i = 0; i < 5; ++i)
            p.put_hotB(a.mg_ll, ps.hi ? 111 : kDisabled6[i],
                       B{568, static_cast<short>(319 + 27 * i), 711, static_cast<short>(395 + 36 * i)});
    }
    p.put_hotB(a.mg_ll, 62, kBHpCorner);
    p.put_hotB(a.mg_lr, 66, kBHpStrip);
    p.put_hotB(a.mg_lr, 67 + static_cast<std::size_t>(st.dip_sort), card_sort_item(st.dip_sort));
}

void DiplomacyPage::draw(const BookPaint& p, float mx_, float my_) const {
    const core::World& world = bx_.app.world;
    BookState& st = bx_.st;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const AppAssets& a = bx_.app.assets;
    const std::size_t human = human_gang_slot(world);
    const Rgba ink = bx_.inks.ink;
    // ---- the tab strips (0x4785D0 L53, L121): a cover on an empty slot ----
    p.put_hotB(a.mg_dp, 0, kBGangTabs);
    const auto item = [&](const B& base, int i, std::size_t fr) {
        const int x = ps.hi ? base.x8 + kTabX8 : base.x6 + kTabX6;
        const int y = ps.hi ? base.y8 + kTabY8[i] : base.y6 + kTabY6[i];
        p.put_at(a.mg_dp, fr, ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
                 ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), true);
    };
    for (int i = 0; i < 5; ++i) {
        const bool live = i < 4 && static_cast<std::size_t>(i) < world.gangs().size() &&
                          world.gangs()[static_cast<std::size_t>(i)].active;
        if (!live) item(kBGangTabs, i, 6 + static_cast<std::size_t>(i));
        else if (st.dip_gang == i) item(kBGangTabs, i, 1 + static_cast<std::size_t>(i));
    }
    const std::vector<std::size_t> rivals = rival_rows();
    p.put_hotB(a.mg_dp, 35, kBSnitchTabs);
    for (int i = 0; i < 3; ++i) {
        if (i >= static_cast<int>(rivals.size())) item(kBSnitchTabs, i, 42 + static_cast<std::size_t>(i));
        else if (st.dip_snitch == i) item(kBSnitchTabs, i, 39 + static_cast<std::size_t>(i));
    }
    p.put_hotB(a.mg_dp, 32, kBColumn);
    if (st.dip_list) {
        const int x = ps.hi ? kBColumn.x8 + 20 : kBColumn.x6 + 17;
        const int y = ps.hi ? kBColumn.y8 + 51 : kBColumn.y6 + 38;
        p.put_at(a.mg_dp, 33, ps.ox + static_cast<int>(static_cast<float>(x) * ps.s),
                 ps.oy + static_cast<int>(static_cast<float>(y) * ps.s), true);
    }
    p.put_hotB(a.mg_ll1, 29, ui::kBCardPlate);
    // ---- the gang: the boss's card, the five settings, both sides' marks ----
    if (st.dip_gang >= 0 && static_cast<std::size_t>(st.dip_gang) < world.gangs().size()) {
        const auto g = static_cast<std::size_t>(st.dip_gang);
        const core::GangDef& gd = world.gangs()[g];
        p.textB(kBBanner, gd.name, ink);
        const auto& all = world.entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            if (all[i].gang != static_cast<int>(g) || all[i].raw_tag != 31 || !all[i].alive)
                continue;
            if (const assets::Sprite* pt = portrait_ ? portrait_(i) : nullptr)
                draw_sprite_scaled(out, *pt, ps.BX(kBPort), ps.BY(kBPort), ps.W(64), ps.W(64));
            p.put_hotB(a.mg_ll1, 23, kBPin);
            if (a.names_dat) {
                const std::uint32_t ns = all[i].id * 2654435761u + 12345u;
                const std::string full = a.names_dat->pick_full_name(ns, false);
                const std::size_t sp = full.find(' ');
                p.textB(kBName[0], full.substr(0, sp), ink);
                const std::string nk = a.names_dat->pick_nickname(ns);
                if (!nk.empty()) p.textB(kBName[1], "'" + nk + "'", ink);
                if (sp != std::string::npos) p.textB(kBName[2], full.substr(sp + 1), ink);
            }
            break;
        }
        p.put_hotB(a.mg_dp1, 0, kBPanelBack);
        p.put_hotB(a.mg_dp1, 1, kBPanelFront);
        for (int s5 = 0; s5 < 5; ++s5)
            p.put_hotB(a.mg_dp, 17 + static_cast<std::size_t>(s5), kBBtn[s5]);
        if (g != human) {
            const int mine = human < 4 ? std::clamp<int>(world.gangs()[human].stance[g], 0, 4) : 2;
            p.put_hotB(a.mg_dp, 16, kBOwnMark[mine]);
            const int theirs = std::clamp(world.rival_stance_lagged(g, human), 0, 4);
            p.put_hotB(a.mg_dp, 11 + std::min<std::size_t>(g, 3), kBTheirMark[theirs]);
        }
        clipboard_diplomacy_draw(bx_, p, mx_, my_);
    }
    // ---- a snitch: "Information on" the gangs he can sell ----
    if (st.dip_snitch >= 0) {
        p.put_hotB(a.mg_dp1, 2, kBPanelSnitch);
        for (int i = 0; i < 5; ++i) {
            const bool sold = std::find(rivals.begin(), rivals.end(),
                                        static_cast<std::size_t>(i)) != rivals.end();
            p.put_hotB(a.mg_dp, 22 + 2 * static_cast<std::size_t>(i) + (sold ? 0 : 1), kBBtn[i]);
            if (st.dip_offer == i)
                p.put_hotB(a.mg_dp, 11 + std::min<std::size_t>(static_cast<std::size_t>(i), 4),
                           kBTheirMark[i]);
        }
    }
}

void DiplomacyPage::draw_right(const BookPaint& p) const {
    const BookState& st = bx_.st;
    if (st.left_mode != BookLeft::Diplomacy || st.dip_offer < 0) return;
    const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const std::size_t human = human_gang_slot(world);
    p.put_hotB(a.mg_ll, 97, kBClip);
    p.put_hotB(a.mg_lwr1, 0, kBClipBills);
    p.put_hotB(a.mg_ll1, 27, kBClipTop);
    p.put_hotB(a.mg_ll, world.snitch_available(human) ? 101u : 103u, kBClipAccept);
    // Reject's art stays, as in 0x4785D0 L117: its state byte +17761 has no writer
    // and 0x5ECBA0 has no arm for the id, so it draws and does nothing.
    p.put_hotB(a.mg_ll, 104, kBClipReject);
    if (const auto& d = p.bk(a.mg_ll1))
        draw_digits(p.out, *d, 5, ps.BX(kBClipOffer), ps.BY(kBClipOffer), ps.W(84), ps.W(19),
                    world.snitch_quote(human, static_cast<std::size_t>(st.dip_offer)), true, ps.s);
    if (const auto& d = p.bk(a.mg_lwr1))
        draw_digits(p.out, *d, 1, ps.BX(kBClipCash), ps.BY(kBClipCash), ps.W(85), ps.W(21),
                    world.gangs()[human].cash, true, ps.s);
}

}  // namespace goc::game::ui::book
