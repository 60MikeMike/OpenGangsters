#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/spread_chrome.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

#include "core/sim/person_identity.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/spr_font.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/graphs_layout.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/verb_picker.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

int confirm_button_frame(int buttons) {
    // MsgBoxWindow_Build 0x4A5830 button-id lists: 0 -> {10}, 9000 -> {4}
    // (4 -> {6, 8}, the pair the recode draws as its YES / NO plates).
    if (buttons == 0) return 10;
    if (buttons == 9000) return 4;
    return -1;
}

WidgetRect confirm_single_rect(const PageSpace& ps, const AppAssets& a,
                               int buttons) {
    const int fr = confirm_button_frame(buttons);
    int w = 55, h = 30;   // Buttons.spr fr 4 / fr 10 (55x30)
    if (a.msgbox_buttons && fr >= 0 &&
        static_cast<std::size_t>(fr) < a.msgbox_buttons->size()) {
        w = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].w;
        h = (*a.msgbox_buttons)[static_cast<std::size_t>(fr)].h;
    }
    return page_widget(ps, kCfPlX + (kCfPlW - w) / 2, kCfYesY, w, h);
}

void SpreadChrome::layout_confirm(const PageSpace& ps, WidgetList& wl) const {
    if (confirm_button_frame(bx_.confirm.buttons) >= 0) {
        // The one-button message box — its button closes it.
        wl.add(kCfOkId,
               confirm_single_rect(ps, bx_.app.assets, bx_.confirm.buttons),
               [this] {
                   auto fn = std::move(bx_.confirm.on_yes);
                   bx_.confirm = BookConfirm{};
                   bx_.cues.play(UiCue::Click);
                   if (fn) fn();
               });
        return;
    }
    // The dialog is modal — YES fires the stored verb
    // commit (the retail book[1327] confirm callback slot), NO tears down.
    wl.add(kCfYesId, page_widget(ps, kCfYesX, kCfYesY, kCfBtnW, kCfBtnH),
           [this] {
               auto fn = std::move(bx_.confirm.on_yes);
               bx_.confirm = BookConfirm{};
               if (fn) fn();
           });
    wl.add(kCfNoId, page_widget(ps, kCfNoX, kCfNoY, kCfBtnW, kCfBtnH),
           [this] {
               bx_.confirm = BookConfirm{};
               bx_.cues.play(UiCue::Click);
               std::printf("[drag] confirm declined\n");
           });
}

void SpreadChrome::layout_tabs(const PageSpace& ps, WidgetList& wl) const {
    BookState& clip = bx_.st;
    BookConfirm& cf = bx_.confirm;
    // Right tab strip (top-tab ids 704-707; every switch clears the pending
    // order-target first — 0x5B1B60(0) in the originals' shared tab map):
    // News (11,9), Graphs (12,12), City Map (2 right), Save&Load (13,13).
    wl.add(kTabRId0, page_widget(ps, ui::tab_rect_r(0)), [this, &clip, &cf] {
        set_pages(clip, cf, BookLeft::News, BookRight::Blank);
        clip.news_tab = 0;
        bx_.cues.play(UiCue::Click);
    });
    wl.add(kTabRId0 + 1, page_widget(ps, ui::tab_rect_r(1)),
           [this, &clip, &cf] {
               set_pages(clip, cf, BookLeft::Graphs, BookRight::Graphs);
               bx_.cues.play(UiCue::Click);
           });
    wl.add(kTabRId0 + 2, page_widget(ps, ui::tab_rect_r(2)),
           [this, &clip, &cf] {
               // City Maps SECTION: the retail 706 tab -> setMode(2,2)
               // full-spread map; re-click returns to the gang
               // spread (the 172-curl leg).
               if (clip.left_mode == BookLeft::Map)
                   set_pages(clip, cf, BookLeft::Gang, BookRight::Map);
               else
                   set_pages(clip, cf, BookLeft::Map, BookRight::Map);
               clip.map_dirty = true;
               bx_.cues.play(UiCue::Click);
           });
    wl.add(kTabRId0 + 3, page_widget(ps, ui::tab_rect_r(3)),
           [this, &clip, &cf] {
               set_pages(clip, cf, BookLeft::SaveLoad, BookRight::SaveLoad);
               clip.sl_status.clear();
               bx_.cues.play(UiCue::Click);
           });
    // Left tab strip (ids 700-703): Gang (3,2) / Accountant (7,2) / Lawyer
    // (8,8) / Diplomacy (14,·).
    wl.add(kTabLId0, page_widget(ps, ui::tab_rect_l(0)), [this, &clip, &cf] {
        set_pages(clip, cf, BookLeft::Gang, BookRight::Map);
        bx_.cues.play(UiCue::Click);
    });
    // Accountant = the LEFT accountant page beside the city map
    // (0x5E5E70 case 701: setMode(7,2)); the accountant handler 0x5E84B0
    // has no 701 arm, so the tab is inert on its own page.
    wl.add(kTabLId0 + 1, page_widget(ps, ui::tab_rect_l(1)),
           [this, &clip, &cf] {
               bx_.cues.play(UiCue::Click);
               if (clip.left_mode == BookLeft::Accountant) return;
               set_pages(clip, cf, ui::kLeftTabPages[1].left,
                         ui::kLeftTabPages[1].right);
           });
    wl.add(kTabLId0 + 2, page_widget(ps, ui::tab_rect_l(2)),
           [this, &clip, &cf] {
               // Lawyer: setMode(8,2); without a lawyer the
               // 0x414BA0 guard keeps right 8. The reports start closed.
               set_pages(clip, cf, BookLeft::Lawyer, BookRight::Map,
                         lawyer_retained(bx_.app.world));
               clip.law_report = -1;
               clip.lawyer_status.clear();
               bx_.cues.play(UiCue::Click);
           });
    wl.add(kTabLId0 + 3, page_widget(ps, ui::tab_rect_l(3)),
           [this, &clip, &cf] {
               clip.dip_list = false;
               set_pages(clip, cf, BookLeft::Diplomacy, BookRight::Diplomacy);
               bx_.cues.play(UiCue::Click);
           });
}

void SpreadChrome::layout_tail(const PageSpace& ps, WidgetList& wl) const {
    BookState& clip = bx_.st;
    // The spine bookmarks 739-741 = Pool / Vehicles
    // / Weapons (0x5E5E70 psL104-153). Closed (latch 0) -> open: 739 the
    // Hoods page (setMode(0,5)); 740 / 741 the Resources page with its
    // vehicle / weapon section up, targeting the selected lieutenant
    // (+15184 = 0, +15172 = +316). Lit (latch 1) -> close: 739 / 740
    // restore the right half (setMode(0,1)), 741 both (setMode(1,1)).
    // Each left page's handler has its own arms, and a page
    // with none lays none out (a press in the gutter there reached the gang
    // page's arms, and over the City Maps spread it took the map's press):
    //  - gang 0x5E5E70 L104-153: all three, as above;
    //  - Accountant 0x5E84B0: 740 only (+15184 = 1, his vehicles; lit ->
    //    setMode(0,1));
    //  - Lawyer 0x5E8D70: 740 only (+15184 = 2, the lawyer's vehicles; lit ->
    //    setMode(0,1));
    //  - Resources 0x5E98F0: 739 unlit -> setMode(3,2) + 0x4181C0 (the gang
    //    page and the Hoods page), lit -> nothing; 740 / 741 unlit -> Enter
    //    Vehicles / Weapons with +15184 = 0, lit -> setMode(1,1);
    //  - City Maps 0x5E52D0, the target map 0x5E5920, Diplomacy 0x5ECBA0,
    //    the graphs 0x5EB900, the paper 0x5EB600, the objectives: none.
    const BookLeft lp = clip.left_mode;
    const bool gang_bm = lp == BookLeft::Gang;
    const bool res_bm = lp == BookLeft::Resources;
    const bool card_bm = lp == BookLeft::Accountant || lp == BookLeft::Lawyer;
    for (int i = 0; i < 3; ++i) {
        if (!gang_bm && !res_bm && !(card_bm && i == 1)) continue;
        wl.add(kBmPoolId + i, page_widget(ps, ui::kBmHit[i]),
               [this, &clip, i] {
                   bx_.cues.play(UiCue::Click);
                   const BookLeft l = clip.left_mode;
                   BookConfirm& cf = bx_.confirm;
                   if (ui::bookmark_lit(i, clip.right_mode,
                                        clip.res_section)) {
                       if (l == BookLeft::Resources) {
                           if (i != 0)
                               set_pages(clip, cf, BookLeft::Restore,
                                         BookRight::Restore);
                           return;
                       }
                       set_pages(clip, cf,
                                 i == 2 ? BookLeft::Restore : l,
                                 BookRight::Restore);
                       return;
                   }
                   if (i == 0) {
                       set_pages(clip, cf,
                                 l == BookLeft::Resources ? BookLeft::Gang : l,
                                 BookRight::Hoods);
                       return;
                   }
                   // Enter Vehicles 0x5312D0 (+15184 = 1 from the
                   // accountant, 2 from the lawyer) / Enter Weapons 0x531030
                   // = setMode(10,10); already on the spread only the
                   // section switches.
                   if (i == 1)
                       ResourcesPage::enter_vehicles(
                           clip, cf,
                           l == BookLeft::Accountant ? 1
                           : l == BookLeft::Lawyer   ? 2
                                                     : 0);
                   else
                       ResourcesPage::enter_weapons(clip, cf);
               });
    }
    // While PLANNING the bottom curl is the retail "Hit
    // the streets!" button — record +350 of the right-page common table
    // (LieutRight fr123/124 at (599,427)), hit test 0x58F100 -> widget
    // 400; every view's dispatcher turns 400 into the week request (+17048
    // = 4), and update 0x5E4500 case 4 raises "Begin the Working Week?"
    // (0x406631 -> 0x5EE370) — the commit waits behind that confirm
    // (wave-11 R1). The Organizer exists only between weeks in retail; the
    // recode's mid-week book keeps the curls' context return / close.
    if (bx_.app.world.planning())
        wl.add(kHitStreetsId, page_widget(ps, ui::kCurlBotHit), [this] {
            if (hooks_.begin_week) hooks_.begin_week();
        });
    // Corner curls (context return, id 172): a sub-page returns to the
    // default gang/map spread first; the spread itself closes to the city.
    const auto curl = [this, &clip] {
        if (clip.left_mode != BookLeft::Gang ||
            clip.right_mode != BookRight::Map) {
            set_pages(clip, bx_.confirm, BookLeft::Gang, BookRight::Map);
        } else {
            // The fold-corner close disarms like the TAB close
            // (close_clipboard_home) — a book close is a page teardown
            // NOT routed through the home path because this
            // close keeps the camera where the player left it.
            drop_job_card(clip);
            clip.target_victim = SIZE_MAX;
            clip.order_status.clear();
            clip.map_dirty = true;
            clip.open = false;
            // Leaving the Organizer shuts the Clipboard
            // (0x5E4500 exit state 7 -> 0x50ED00(0)), and its search box
            // gives the keyboard back with it.
            clipboard_close(bx_);
        }
        bx_.cues.play(UiCue::Click);
    };
    wl.add(kCurlId, page_widget(ps, ui::kCurlTopHit), curl);
    wl.add(kCurlId, page_widget(ps, ui::kCurlBotHit), curl);
    // Roster spine tabs (ids 709-716): only rows that exist are live ids.
    // And only where the strip is drawn. Retail has an arm for
    // them in the gang handler 0x5E5E70 (L619-626 -> 0x5EE200, +316) and the
    // Resources handler 0x5E98F0 (L287-297, +15172) alone: the accountant
    // 0x5E84B0, the lawyer 0x5E8D70, the City Maps 0x5E52D0 and the graphs
    // 0x5EB900 have none, and on Diplomacy 0x5ECBA0 ids 709-713 are that
    // page's own gang tabs (+17076). Laid out on every left page, a press in
    // the strip there changed the selected lieutenant unseen.
    const bool roster_tabs = clip.left_mode == BookLeft::Gang ||
                             clip.left_mode == BookLeft::Resources;
    for (int i = 0; roster_tabs && i < static_cast<int>(clip.roster.size()); ++i)
        wl.add(kRosterId0 + i, page_widget(ps, 16, 47 + 52 * i, 33, 52),
               [this, &clip, i] {
                   clip.roster_sel = i;
                   // "reverting = click the lieutenant's tab".
                   clip.team_sel = SIZE_MAX;
                   clip.order_pref = SIZE_MAX;
                   // With a card up 0x5EE200 -> 0x5B68C0 runs
                   // 0x5B6900(0), which also re-derives the crew cap for
                   // the new lieutenant (the spinner itself stays).
                   if (clip.order_pending >= 0) card_crew_cap(clip, bx_.app.world);
                   bx_.cues.play(UiCue::Click);
               });
    // The spine plate is the Clipboard button (rec +2074: id 230,
    // tooltip 114; 0x5E5E70 / 0x5E84B0 / 0x5E8D70, guard !+11444).
    if (!clip.cb.open && (clip.left_mode == BookLeft::Gang ||
                          clip.left_mode == BookLeft::Accountant ||
                          clip.left_mode == BookLeft::Lawyer)) {
        const auto& spine = book_bank(bx_.app.assets, ps.hi, bx_.app.assets.mg_ll);
        int w = ps.W(24), h = ps.W(24);
        if (spine && 99 < spine->size()) {
            w = static_cast<int>(static_cast<float>((*spine)[99].w) * (ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f));
            h = static_cast<int>(static_cast<float>((*spine)[99].h) * (ps.hi ? ps.s : static_cast<float>(ps.W(1000)) / 1000.0f));
        }
        wl.add(kClipOpenId, WidgetRect{ps.BX(ui::kBSpine), ps.BY(ui::kBSpine), w, h}, [this] {
            bx_.cues.play(UiCue::Click);
            clipboard_open(bx_);
        });
    }
}

bool SpreadChrome::help_live(const PageSpace& ps, float mx, float my) const {
    if (!sh_.help_popup.empty()) return true;
    return !bx_.st.news && !bx_.st.saveload &&
           page_hit(ps, mx, my, ui::kHelpPadHit.x, ui::kHelpPadHit.y,
                    ui::kHelpPadHit.w, ui::kHelpPadHit.h);
}

HelpClick SpreadChrome::help_click(const PageSpace& cps, float click_x,
                                   float click_y) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const auto& help_topics = bx_.app.assets.help_topics;
    bool& help_mode = sh_.help_mode;
    std::string& help_popup = sh_.help_popup;
    const ui::PageProbe hit{cps, click_x, click_y};
    // In-game HELP: an open topic popup dismisses on any click; the
    // "?" (baked on the top-right curl, retail widget 438) arms/disarms
    // help mode; with help armed the NEXT click "explains this" — the
    // clicked widget's authored Help.dat topic (record help ids are
    // 1-based: array row = id - 1; anchors pinned live this wave: 99
    // LIEUTENANTS / 131 LIEUTENANT TAB / 398 POOL / 144 REPORTS / 145
    // ORDERS / 115 LIEUTENANT NAME).
    if (!help_popup.empty()) {
        help_popup.clear();
        bx_.cues.play(UiCue::Click);
        return HelpClick::Done;
    }
    bool consumed = false;
    if (!clip.news && !clip.saveload && hit(ui::kHelpPadHit)) {
        help_mode = !help_mode;
        bx_.cues.play(UiCue::Click);
        consumed = true;
    }
    if (!consumed && help_mode && !clip.news && !clip.saveload) {
        int topic = -1;
        for (int i = 0; i < 4 && topic < 0; ++i)
            if (hit(ui::tab_rect_l(i))) topic = 99 + i;
        for (int i = 0; i < 4 && topic < 0; ++i)
            if (hit(ui::tab_rect_r(i))) topic = 103 + i;
        for (int i = 0; i < 8 && topic < 0; ++i)
            if (hit(16, 47 + 52 * i, 33, 52)) topic = 131;
        if (topic < 0 && hit(ui::kTogOrdersHit)) topic = 145;
        if (topic < 0 && hit(ui::kTogReportsHit)) topic = 144;
        // + the id - 1 caption rule: bookmark help 399+i ->
        // Help.dat rows 398+i (Pool / Vehicles / Weapons; the old 399
        // named the Vehicles topic on the Pool clip).
        for (int i = 0; i < 3 && topic < 0; ++i)
            if (hit(ui::kBmHit[i])) topic = ui::kBmHelp0 + i;
        // The accountant page's records (help u16 - 1): the four
        // card buttons 356..359 -> rows 355..358, the Reports strip
        // 360+i -> 359+i, the Orders strip 365 -> 364; the ledger's close
        // control 146 (help 160 -> row 159 "Close Page").
        if (topic < 0 && clip.left_mode == BookLeft::Accountant) {
            for (int k = 0; k < 4 && topic < 0; ++k)
                if (ui::point_in_rect(click_x, click_y,
                                      cps.BX(ui::kBCardBtn[k]),
                                      cps.BY(ui::kBCardBtn[k]), cps.W(26),
                                      cps.W(25)))
                    topic = kAcctBtnCap[k];
            const int n = clip.acct_strip == BookState::kAcctStripReports
                              ? kAcctReports
                              : 1;
            for (int i = 0; i < n && topic < 0; ++i)
                if (hit(ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[i], 34,
                        34))
                    topic = n == 1 ? kAcctAuditOrderCap
                                   : kAcctReportCap0 + i;
            // The name rows +98/+118/+138 (120,63..109) carry help 355
            // (the wplace2 p bytes 0x0163) -> row 354.
            if (topic < 0 && hit(120, 63, 90, 46)) topic = 354;
        }
        if (topic < 0 && clip.right_mode == BookRight::Ledger &&
            ui::point_in_rect(click_x, click_y, cps.BX(ui::kBLedgerClose),
                              cps.BY(ui::kBLedgerClose), cps.W(22),
                              cps.W(21)))
            topic = ui::kLedgerCloseHelp;
        if (topic < 0 && clip.left_mode != BookLeft::Accountant &&
            hit(120, 46, 130, 62))
            topic = 115;
        if (topic < 0 && clip.left_mode == BookLeft::Gang &&
            !clip.book_open) {
            for (int t = 0; t < ui::kRepTabs && topic < 0; ++t)
                if (hit(ui::kCatColX + ui::kCatSlotX,
                        ui::kRepItemY6[t], 34, 34))
                    topic = ui::kRepTipBase + t;
        }
        if (topic < 0 && clip.left_mode == BookLeft::Gang &&
            clip.book_open) {
            for (int i = 0; i < 4 && topic < 0; ++i)
                if (hit(ui::kCatColX + ui::kCatSlotX,
                        ui::kCatColY + ui::kCatSlotY[i], 34,
                        34))
                    topic = 152 + i;
            if (topic < 0 && clip.right_mode == BookRight::Map) {
                const ui::VerbCat& hc =
                    ui::kVerbCats[clip.book_cat];
                for (int j = 0; j < hc.count && topic < 0;
                     ++j)
                    if (hit(ui::kVerbStripX + ui::kVerbSlotX,
                            ui::kVerbStripY +
                                ui::verb_slot_y(j),
                            34, 34))
                        topic = static_cast<int>(
                            hc.verbs[j].caption);
            }
        }
        if (topic < 0 && clip.right_mode == BookRight::Graphs) {
            for (int t = 0; t < 11 && topic < 0; ++t)
                if (hit(ui::graph_icon_x(t),
                        ui::kGraphIconY - 2, ui::kGraphIconW,
                        ui::kGraphIconH))
                    topic = t < 6    ? 442 + t
                            : t == 6 ? -2
                                     : 441 + t;   // 448+ views
        }
        // While planning the bottom curl is record
        // +350 (help 109 "HIT THE STREETS!" = Help.dat row
        // 108); otherwise the curls are the Close Page return.
        if (topic < 0 && world.planning() &&
            hit(ui::kCurlBotHit))
            topic = ui::kHitStreetsHelp;
        if (topic < 0 &&
            (hit(ui::kCurlTopHit) || hit(ui::kCurlBotHit)))
            topic = 159;   // Close Page
        // Open the topic (the 0x589F90 miss string covers
        // unmapped/empty rows) and disarm the mode.
        if (topic >= 0 &&
            static_cast<std::size_t>(topic) <
                help_topics.size() &&
            !help_topics[static_cast<std::size_t>(topic)]
                 .empty())
            help_popup =
                help_topics[static_cast<std::size_t>(topic)];
        else
            help_popup =
                "Sorry, No help available on this topic.";
        help_mode = false;
        bx_.cues.play(UiCue::Click);
        std::printf("[help] topic %d opened\n", topic);
        return HelpClick::Done;
    }
    return consumed ? HelpClick::Toggled : HelpClick::None;
}

void SpreadChrome::draw_spread(const BookPaint& p) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const auto& mg_ll = a.mg_ll; const auto& mg_ll1 = a.mg_ll1;
    const auto& mg_lr = a.mg_lr; const auto& mg_lr1 = a.mg_lr1;
    // Spread background + page furniture (§3). At 800 the LL1 fr0
    // base is the LEFT page only and LR1 fr0 completes the spread
    // (the recode draws both on both rungs — same composition).
    p.put_hotB(mg_ll1, 0, ui::kBSpreadL);
    if (ps.hi) p.put_hotB(mg_lr1, 0, ui::kBSpreadR);
    p.put_hotB(mg_ll, 0, ui::kBTabL);          // left tab strip base
    const auto tab_lit = [&](const std::optional<assets::SpriteBank>& bank,
                             const ui::B& base, int i) {
        const ui::B it{static_cast<short>(base.x6 + ui::kTabOffX6[i]), ui::kTabOffY6,
                       static_cast<short>(base.x8 + ui::kTabOffX8[i]), ui::kTabOffY8};
        p.put_hotB(bank, 1 + static_cast<std::size_t>(i), it);
    };
    {   // active left tab (t4 offsets 0/68/136/204, y 2)
        // B23: 0x477E70 and 0x4780F0 force no left tab lit; 0x4766B0 (Resources)
        // lights its target's tab (+15184).
        const int lt = clip.saveload || clip.left_mode == BookLeft::Graphs ? -1
                       : clip.left_mode == BookLeft::Resources             ? clip.res_target
                       : clip.left_mode == BookLeft::Diplomacy             ? 3
                       : clip.left_mode == BookLeft::Lawyer                ? 2
                       : clip.left_mode == BookLeft::Accountant            ? 1
                                                                           : 0;
        if (lt >= 0 && lt < 4) tab_lit(mg_ll, ui::kBTabL, lt);
    }
    p.put_hotB(mg_lr, 0, ui::kBTabR);          // right tab strip base
    if (clip.saveload)   // Save&Load tab active (i=3)
        tab_lit(mg_lr, ui::kBTabR, 3);
    else if (clip.right_mode == BookRight::Graphs)   // Graphs (i=1)
        tab_lit(mg_lr, ui::kBTabR, 1);
    else if (clip.right_mode == BookRight::Map)      // City Map (i=2)
        tab_lit(mg_lr, ui::kBTabR, 2);
    p.putB(mg_lr, 121, ui::kBCurlTop);         // top curl
    p.put_hotB(mg_lr, 123, ui::kBCurlBot);     // bottom curl (B23: hot (1,-13) at 800)
    // Orders-mode category column (the retail 729-732 tab strip:
    // LieutLeft fr83 plate at (243,44)/(307,51), offsTab-2 slots, lit
    // fr53+i on the selected tab — state-0 tabs show their baked
    // faces). Drawn BEFORE the spine plate, the 0x46FD00 record
    // order, so the binding art overlays the column's right band.
    if (!clip.saveload && clip.left_mode == BookLeft::Gang &&
        clip.book_open && !clip.roster.empty()) {
        p.put_hotB(mg_ll, ui::kCatBaseFr, ui::kBCatCol);
        if (ps.hi)
            p.put_at(mg_ll,
                   ui::kCatLitFr + static_cast<std::size_t>(clip.book_cat),
                   ps.BX(ui::kBCatCol) +
                       static_cast<int>(ui::kCatItemX8 * ps.s),
                   ps.oy + static_cast<int>(
                               ui::kCatItemY8[clip.book_cat] * ps.s),
                   true);
        else
            p.put_hot(mg_ll,
                    ui::kCatLitFr +
                        static_cast<std::size_t>(clip.book_cat),
                    ui::kCatColX + ui::kCatSlotX,
                    ui::kCatColY + ui::kCatSlotY[clip.book_cat]);
    } else if (!clip.saveload && clip.left_mode == BookLeft::Gang &&
               !clip.roster.empty()) {
        // REPORTS BOOK column (retail widget-118 state, ids
        // 719-724): the fr82 plate carries the six baked tab faces
        // (order sheets / sheet pair / gravestone / rival / jail
        // bars / recruits); the authored lit face fr41+t marks the
        // selected report. Shown while the orders book is CLOSED —
        // the retail default left-column state (+5217=1).
        p.put_hotB(mg_ll, ui::kRepBaseFr, ui::kBCatCol);
        if (clip.report_tab >= 0) {
            if (ps.hi)
                p.put_at(mg_ll,
                       ui::kRepLitFr +
                           static_cast<std::size_t>(clip.report_tab),
                       ps.BX(ui::kBCatCol) +
                           static_cast<int>(ui::kCatItemX8 * ps.s),
                       ps.oy +
                           static_cast<int>(
                               ui::kRepItemY8[clip.report_tab] * ps.s),
                       true);
            else
                p.put_hot(mg_ll,
                        ui::kRepLitFr +
                            static_cast<std::size_t>(clip.report_tab),
                        ui::kCatColX + ui::kCatSlotX,
                        ui::kRepItemY6[clip.report_tab]);
        }
        // An empty report's tab is greyed, frB = LL fr47+i (0x5FF5E0).
        if (report_enabled_)
            for (int t = 0; t < ui::kRepTabs; ++t) {
                if (report_enabled_(t) || t == clip.report_tab) continue;
                if (ps.hi)
                    p.put_at(mg_ll, 47 + static_cast<std::size_t>(t),
                             ps.BX(ui::kBCatCol) + static_cast<int>(ui::kCatItemX8 * ps.s),
                             ps.oy + static_cast<int>(ui::kRepItemY8[t] * ps.s), true);
                else
                    p.put_hot(mg_ll, 47 + static_cast<std::size_t>(t),
                              ui::kCatColX + ui::kCatSlotX, ui::kRepItemY6[t]);
            }
    }
    // Spine plate + bookmark clips (W-A, -row-1): the
    // capsule base fr0 carries the three PLAIN circles (the ref4 idle
    // look); a red-ring lit face fr1+i draws ONLY while that clip's
    // section is open (ref3: one ring). The old unconditional loop
    // stamped all three lit faces every frame — three permanent
    // "deny" medallions down the gutter. fr100 lights the order-sheet
    // medallion while the orders panel is up. The gun clip (i=2) has
    // no surface and never lights (identity note)
    // the three clips are Pool / Vehicles / Weapons.
    draw_spine(p);
}

// Also redrawn after the Accountant / Lawyer column plates (0x4747C0 /
// 0x475570 draw the strip first, then +2074 and +2088).
void SpreadChrome::draw_spine(const BookPaint& p) const {
    const BookState& clip = bx_.st;
    const AppAssets& a = bx_.app.assets;
    const auto& mg_ll = a.mg_ll;
    const auto& mg_spres = a.mg_spres;
    p.putB(mg_ll,
         ui::spine_plate_fr(clip.cb.open),
         ui::kBSpine);
    if (mg_spres) {
        p.putB(mg_spres, 0, ui::kBBmBase);
        for (int i = 0; i < 3; ++i)
            if (ui::bookmark_lit(i, clip.right_mode, clip.res_section))
                p.putB(mg_spres, 1 + static_cast<std::size_t>(i),
                     ui::kBBmItem[i]);
    }
}

void SpreadChrome::draw_confirm(const BookPaint& p) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const BookConfirm& book_confirm = bx_.confirm;
    const auto& ui_font = a.ui_font;
    if (!book_confirm.active) return;
    fill_rect_alpha(out, ps.X(kCfPlX), ps.Y(kCfPlY), ps.W(kCfPlW),
                    ps.W(kCfPlH), Rgba{212, 196, 160, 255}, 245);
    outline_rect(out, ps.X(kCfPlX), ps.Y(kCfPlY), ps.W(kCfPlW),
                 ps.W(kCfPlH), std::max(1, ps.W(2)),
                 Rgba{74, 58, 30, 255});
    if (ui_font) {
        // Greedy word wrap into the plaque width; each line drawn
        // CENTRED in the plaque (P3). Corpus note: the
        // retail type-14 dialog left-anchors its wrapped text
        // (0x6A3380 draws at cursor+margin, space-justify only
        // when a line nearly fills), but its window HUGS the
        // prompt (0x5EE370 spawns 200x100 for this text) so the
        // block reads balanced; the recode's fixed 300-wide
        // plaque centres the line block to reproduce that look.
        int ty = ps.Y(kCfPlY + 8);
        std::istringstream ws(book_confirm.text);
        std::string word, line;
        const int avail = ps.W(kCfPlW - 20);
        const auto flush = [&]() {
            if (line.empty()) return;
            ui_font->draw_centred(out, ps.X(kCfPlX + kCfPlW / 2),
                                  ty, line, Rgba{40, 28, 12, 255},
                                  ps.ts);
            ty += ui_font->line_height(ps.ts) + 2;
            line.clear();
        };
        while (ws >> word) {
            const std::string cand =
                line.empty() ? word : line + " " + word;
            if (!line.empty() &&
                ui_font->text_width(cand, ps.ts) > avail) {
                flush();
                line = word;
            } else {
                line = cand;
            }
        }
        flush();
    }
    // A one-button message box paints its Buttons.spr face (the
    // normal frame; the red-ringed +1 twin is not wired to a state here).
    if (const int fr = confirm_button_frame(book_confirm.buttons); fr >= 0) {
        const WidgetRect r = confirm_single_rect(ps, a, book_confirm.buttons);
        if (a.msgbox_buttons &&
            static_cast<std::size_t>(fr) < a.msgbox_buttons->size())
            draw_sprite_scaled(out,
                               (*a.msgbox_buttons)[static_cast<std::size_t>(fr)],
                               r.x, r.y, r.w, r.h);
        return;
    }
    const auto cf_btn = [&](int x, int y, const char* lbl,
                            Rgba face) {
        fill_rect_alpha(out, ps.X(x), ps.Y(y), ps.W(kCfBtnW),
                        ps.W(kCfBtnH), face, 240);
        outline_rect(out, ps.X(x), ps.Y(y), ps.W(kCfBtnW),
                     ps.W(kCfBtnH), 1, Rgba{60, 44, 20, 255});
        if (ui_font)
            ui_font->draw_centred(
                out, ps.X(x + kCfBtnW / 2),
                ps.Y(y) +
                    (ps.W(kCfBtnH) - ui_font->line_height(ps.ts)) / 2,
                lbl, Rgba{34, 24, 10, 255}, ps.ts);
    };
    cf_btn(kCfYesX, kCfYesY, "YES", Rgba{170, 178, 128, 255});
    cf_btn(kCfNoX, kCfNoY, "NO", Rgba{188, 138, 118, 255});
}

void SpreadChrome::draw_curl_hint(const BookPaint& p, float mx,
                                  float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    (void)mx;
    (void)my;
    const auto& ui_font = a.ui_font; const auto& tip_font = a.tip_font;
    const auto& pal = a.pal;
    // Hover hint on the curls (posted by post_tips). U15: the hint is the
    // book's Tooltip (1000 ms, ui/tip_clock.h); the clock runs here once for
    // the frame unless the verb strip ran it (tip_step), then the curl's
    // text shows at the recode's bottom-centre berth (its record anchor was
    // not read).
    BookState& st = bx_.st;
    const int shown = tip_step(st, 0, 0, 0);
    // U17 (TIP-CHIPS): on the Tooltip's own surface (0x42B0B0) at the anchor
    // the curl's button record gave when it showed (post_tips).
    if (shown != 0 && shown == st.tip_shown.id &&
        st.tip_shown.style == BookState::kTipCurl && pal) {
        const SprFont* hf = tip_font ? &*tip_font
                                     : (ui_font ? &*ui_font : nullptr);
        if (hf)
            draw_tip_surface(out, *hf, *pal, st.verb_tip.ax, st.verb_tip.ay,
                             st.tip_shown.text, ps.ts);
    }
}

std::string roster_tab_tip(const BookContext& bx, std::size_t ent) {
    const auto& all = bx.app.world.entities().all();
    if (ent >= all.size()) return {};
    const core::Entity& e = all[ent];
    const AppAssets& a = bx.app.assets;
    core::PersonName n;
    if (!core::person_name_parts(a.names_dat ? &*a.names_dat : nullptr, e, n)) {
        n.first = bx.wq.person_name(e);
        n.nick.clear();
        n.sur.clear();
    }
    return n.first + " \"" + n.nick + "\" " + n.sur + '\n' + e.team_name;
}

void roster_tab_anchor(const AppAssets& a, const PageSpace& ps, int i, int& x, int& y) {
    static constexpr short kYOff6[8] = {6, 58, 110, 162, 214, 266, 318, 370};
    static constexpr short kYOff8[8] = {4, 68, 134, 199, 264, 329, 394, 459};
    const int k = std::clamp(i, 0, 7);
    // Frame 63 of the rung's LieutenantsLeftScreen bank (0x6A08C0 / 0x6A08D0:
    // the frame's width / height words).
    int fw = 33, fh = 52;
    const auto& bank = book_bank(a, ps.hi, a.mg_ll);
    if (bank && 63 < bank->size() && (*bank)[63].w > 0) {
        fw = (*bank)[63].w;
        fh = (*bank)[63].h;
    }
    const int rx = 11, ry = ps.hi ? 48 : 41;
    const int ux = rx + fw + 10;
    const int uy = ry + (fh >> 1) + (ps.hi ? kYOff8[k] : kYOff6[k]);
    // Rung pixels -> screen: the 640 rung's design map, the 800 set raw * s.
    x = ps.hi ? ps.ox + static_cast<int>(static_cast<float>(ux) * ps.s) : ps.X(ux);
    y = ps.hi ? ps.oy + static_cast<int>(static_cast<float>(uy) * ps.s) : ps.Y(uy);
}

void SpreadChrome::post_tips(const BookPaint& p, float mx, float my) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    const AppAssets& a = bx_.app.assets;
    const PageSpace& ps = p.ps;
    const ui::PageProbe mouse_on{ps, mx, my};
    const auto& tooltips = a.tooltips;
    // The curls (while PLANNING the bottom curl is the retail "Hit the
    // streets!" button, record +350, widget 400, tooltip 109 - Tooltips.dat
    // row 108; else the curls are the recode's context return / close).
    if (mouse_on(ui::kCurlTopHit) || mouse_on(ui::kCurlBotHit)) {
        std::string curl_hint = "RETURN TO CITY";
        if (world.planning() && mouse_on(ui::kCurlBotHit)) {
            const std::size_t ht =
                static_cast<std::size_t>(ui::kHitStreetsTip);
            curl_hint = ht < tooltips.size() && !tooltips[ht].empty()
                            ? tooltips[ht]
                            : std::string("HIT THE STREETS!");
        }
        // U17 (TIP-CHIPS): the curls are button records of the right-page
        // common table: +350 the bottom (640 (599,427), 800 (747,555); id 400's
        // record, tooltip 109) and +364 the top (640 (598,0), 800 (748,0);
        // tooltip 108). 0x62A6C0 anchors the tip at (x + 5, y - 10); the
        // surface then clamps to the screen (0x42B600's tail). The texts other
        // than "Hit the streets!" stay the recode's (its curl return / close).
        const bool bot = mouse_on(ui::kCurlBotHit);
        const ui::B rec = bot ? ui::B{599, 427, 747, 555} : ui::B{598, 0, 748, 0};
        const ui::B at{static_cast<short>(rec.x6 + 5), static_cast<short>(rec.y6 - 10),
                       static_cast<short>(rec.x8 + 5), static_cast<short>(rec.y8 - 10)};
        tip_post(clip, bot ? kTipCurlBotId : kTipCurlTopId, ps.BX(at), ps.BY(at),
                 std::move(curl_hint), BookState::kTipCurl);
    }
    // UX8-05: the roster tab's identity tip (0x58EFD0 gives a hovered roster
    // tab a text tip through 0x4081D9). U17 (TIP-CHIPS): its text and anchor
    // are retail's (roster_tab_tip, roster_tab_anchor).
    const BizHover& spine_hover = sh_.spine_hover;
    if (spine_hover.id > 0 && !clip.news && !clip.saveload &&
        clip.left_mode == BookLeft::Gang && !sh_.drag.active()) {
        const std::size_t ti = static_cast<std::size_t>(spine_hover.id - 1);
        if (ti < clip.roster.size()) {
            int ax = 0, ay = 0;
            roster_tab_anchor(a, ps, static_cast<int>(ti), ax, ay);
            tip_post(clip, kTipSpineId0 + static_cast<int>(ti), ax, ay,
                     roster_tab_tip(bx_, clip.roster[ti]), BookState::kTipPlate);
        }
    }
}

void SpreadChrome::draw_overlays(const BookPaint& p, float mx,
                                 float my) const {
    // The moved bodies keep the run() names they were written against.
    [[maybe_unused]] const BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    [[maybe_unused]] const AppAssets& a = bx_.app.assets;
    [[maybe_unused]] present::Framebuffer& out = p.out;
    [[maybe_unused]] const PageSpace& ps = p.ps;
    const auto& ui_font = a.ui_font; const auto& tip_font = a.tip_font;
    const auto& pal = a.pal; const auto& ui_chrome = a.ui_chrome;
    const Rgba kInkRed = bx_.inks.red;
    const bool help_mode = sh_.help_mode;
    const std::string& help_popup = sh_.help_popup;
    const DragPayload& drag = sh_.drag;
    const auto cached_portrait = [this](std::uint32_t seed) {
        return hooks_.portrait ? hooks_.portrait(seed) : nullptr;
    };
    // In-game HELP surfaces: the armed-mode banner + the
    // topic popup (the retail case-11 popup: growing wrap, <= 6
    // lines — 0x589D80; the topic's ALL-CAPS heading is baked into
    // the Help.dat text). Any click dismisses (the input side).
    if (help_mode && ui_font)
        ui_font->draw_centred(out, ps.X(320), ps.Y(468),
                              "HELP: click anything on the book",
                              kInkRed, ps.ts);
    if (!help_popup.empty() && ui_font) {
        // Wrap to the plaque width; grow the height to the line
        // count (cap ~10 — authored topics run longer than the
        // retail 6-line tutor snippets).
        const int plw = 340;
        std::vector<std::string> hl;
        {
            std::istringstream hs(help_popup);
            std::string ln;
            while (std::getline(hs, ln)) {
                std::istringstream wsv(ln);
                std::string w, cur;
                while (wsv >> w) {
                    const std::string cand =
                        cur.empty() ? w : cur + " " + w;
                    if (!cur.empty() &&
                        ui_font->text_width(cand, ps.ts) >
                            ps.W(plw - 24)) {
                        hl.push_back(cur);
                        cur = w;
                    } else {
                        cur = cand;
                    }
                }
                if (!cur.empty()) hl.push_back(cur);
                if (hl.size() >= 10) break;
            }
        }
        const int lh = ui_font->line_height(ps.ts);
        const int plh_px =
            static_cast<int>(hl.size()) * (lh + 2) + ps.W(24);
        const int px0 = ps.X(320) - ps.W(plw) / 2;
        const int py0 = ps.Y(240) - plh_px / 2;
        fill_rect_alpha(out, px0, py0, ps.W(plw), plh_px,
                        Rgba{212, 196, 160, 255}, 248);
        outline_rect(out, px0, py0, ps.W(plw), plh_px,
                     std::max(1, ps.W(2)), Rgba{74, 58, 30, 255});
        int hy = py0 + ps.W(10);
        for (std::size_t li = 0; li < hl.size(); ++li) {
            ui_font->draw(out, px0 + ps.W(12), hy, hl[li],
                          li == 0 ? Rgba{120, 30, 20, 255}
                                  : Rgba{40, 28, 12, 255},
                          ps.ts);
            hy += lh + 2;
        }
    }
    // UX8-05: the spine-tab identity tooltip (the popup caption plate style)
    // names the hovered roster tab's member in the telegram form so the tabs
    // read as PEOPLE without clicking.
    // U15: and the gang page's hover hints - the book's Tooltip (posted by
    // post_tips / GangPage::draw, shown by the clock tip_step ran this
    // frame) on the recode's plate at the anchor taken when it showed.
    if (clip.verb_tip.shown != 0 && clip.verb_tip.shown == clip.tip_shown.id &&
        clip.tip_shown.style == BookState::kTipPlate && !clip.news && !clip.saveload &&
        !drag.active() && pal) {
        // U17 (TIP-CHIPS): the Tooltip's own surface (0x42B0B0) in place of
        // the recode's caption plate.
        const SprFont* cf =
            tip_font ? &*tip_font : (ui_font ? &*ui_font : nullptr);
        if (cf)
            draw_tip_surface(out, *cf, *pal, clip.verb_tip.ax, clip.verb_tip.ay,
                             clip.tip_shown.text, ps.ts);
    }
    // ---- the drag ghost (0x62F470 @0x62F693) — each
    // present draws the ghost at the mouse point, the cursor rides on
    // top (the OS cursor here, so the ghost anchors just south-east of
    // the hotspot). Portrait ghost by default; the byte-true
    // Sprites.spr frame path stays one switch away (kDragGhostPortrait
    // — the retail frame-0 art identity is MED, verdict).
    if (drag.active() && !is_resource_drag(drag.code) && mx >= 0.0f &&
        my >= 0.0f) {
        const int gx = static_cast<int>(mx) + ps.W(6);
        const int gy = static_cast<int>(my) + ps.W(6);
        const assets::Sprite* gs = nullptr;
        if (kDragGhostPortrait) {
            gs = cached_portrait(drag.ghost_seed);
        } else if (ui_chrome &&
                   static_cast<std::size_t>(drag.ghost_frame) <
                       ui_chrome->size()) {
            const assets::Sprite& fr = (*ui_chrome)[static_cast<
                std::size_t>(drag.ghost_frame)];
            if (fr.w > 0) gs = &fr;
        }
        if (gs) {
            const int gw = ps.W(kDragGhostPortrait ? 40 : gs->w);
            const int gh = ps.W(kDragGhostPortrait ? 40 : gs->h);
            fill_rect_alpha(out, gx - 2, gy - 2, gw + 4, gh + 4,
                            Rgba{40, 30, 16, 255}, 120);
            draw_sprite_scaled(out, *gs, gx, gy, gw, gh);
            outline_rect(out, gx - 2, gy - 2, gw + 4, gh + 4, 1,
                         Rgba{212, 196, 160, 255});
        }
    }
}

}  // namespace goc::game::ui::book
