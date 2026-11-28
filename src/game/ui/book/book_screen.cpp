#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/book_screen.h"

#include "game/ui/desk_surround.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

// The draw pass (draw_clipboard): the paper when it is up, else the
// spread chrome, then the left page, the right page and the overlays in
// the 0x46FD00 record order.
void BookScreen::draw(FrameContext& fc) {
    present::Framebuffer& out = fc.fb;
    const float mx = mx_, my = my_;
    const BookState& clip = bx_.st;
    const AppAssets& a = bx_.app.assets;
    const auto& mgmt_ok = a.mgmt_ok;
    const auto& mg_lr1 = a.mg_lr1;
    const auto draw_desk_surround = [&](present::Framebuffer& o,
                                        const PageSpace& ps) {
        ui::draw_desk_surround(o, ps, a.desk1024_bmp);
    };
    if (!mgmt_ok) return;
    // U12: retail builds the Business strip's state with the
    // planning HUD (0x5FC220 -> 0x5A9CE0); the book is up from the start of
    // the planning phase, so the week's snapshot is taken then, whichever
    // page shows.
    if (bx_.app.world.planning()) bx_.st.strip_cover.refresh(bx_.app.world);
    if (clip.news) {
        // The paper module (game/ui/newspaper) over the sim-side
        // digest (the shell's hook).
        if (hooks_.draw_news) hooks_.draw_news(out);
        return;
    }
    const PageSpace ps = page_space(out.w, out.h);
    bx_.st.face_hi = ps.hi;
    // W-D: the hi rung composes on the authored desk surround (the
    // retail 1024 model); the 640 rung keeps the plain letterbox.
    if (ps.hi)
        draw_desk_surround(out, ps);
    else
        out.clear(Rgba{12, 10, 8, 255});
    // The paint surface (game/ui/book/book_paint.h) — bank
    // resolve (640 name -> active rung's art) + the draws: put/put_hot
    // paint at a 640-space berth through the default design map;
    // putB/put_hotB take an authored dual berth (ui::B); text tracks the
    // page scale fractionally. The page modules paint through the same
    // object.
    const BookPaint paint{out, ps, a};

    // The spread chrome (game/ui/book/spread_chrome): the
    // spread base + tab strips + curls, the gang page's category /
    // reports column, the spine plate + bookmarks (the 0x46FD00
    // record order).
    chrome.draw_spread(paint);

    // ---- the 2-button confirm dialog (0x406F32 factory,
    // confirm slot book[1327]) — drawn over the whole spread; while up,
    // the book denies everywhere else (the +272 pending-verb model,
    // clip_live_widget + the click chain mirror this rect set).
    // a lambda, so the vault (whose bottom curl raises the begin-week
    // confirm while planning) paints it too.
    const auto draw_book_confirm = [&]() {
        chrome.draw_confirm(paint);
    };
    if (clip.saveload) {
        saveload.draw(paint, mx, my);   // The vault
        draw_book_confirm();
        return;
    }
    // U15: the curl / roster-tab hovers are posted to the book's one Tooltip
    // clock before the pages run it (the verb strip's tip_step, else the curl
    // hint's).
    chrome.post_tips(paint, mx, my);

    if (clip.left_mode == BookLeft::Map ||
        clip.left_mode == BookLeft::Graphs) {
        // City Maps SECTION: the map fills the SPREAD
        // (retail 706 -> setMode(2,2), child rect (44,40,553x419)) —
        // no left-page content; the shared map pass below draws into
        // book_map_rect(). "The City Maps display the City Plan and
        // Rooftop Views full screen within the limits of the
        // journal".
        // Mode 12 (W-C): the GRAPHS spread likewise owns
        // both pages (retail 705 -> setMode(12,12)) — the plate
        // draws from the right-page pass.
    } else if (clip.left_mode == BookLeft::Accountant) {
        // ---- the LEFT accountant page (left 7, 0x4747C0) —
        // game/ui/book/accountant_page.
        accountant.draw(paint, mx, my);
        chrome.draw_spine(paint);
        clipboard_draw(bx_, paint, mx, my);   // Over the spine (0x473150)
    } else if (clip.left_mode == BookLeft::Lawyer) {
        // ---- lawyer page (left, mode 8) —
        // game/ui/book/lawyer_page.
        lawyer.draw(paint);
        chrome.draw_spine(paint);
        clipboard_draw(bx_, paint, mx, my);
        lawyer.draw_card(paint);
    } else if (clip.left_mode == BookLeft::Resources) {
        // The Resources target block (left 10, 0x4766B0).
        resources.draw_left(paint);
        chrome.draw_spine(paint);   // B23: 0x4766B0 draws +2074 / +2088 on top
    } else if (clip.left_mode == BookLeft::Objectives) {
        // ---- objectives page (left, mode 9): 0x704E30 port
        // game/ui/book/objectives_page (read-only, no widgets).
        objectives.draw(paint);
    } else if (clip.left_mode == BookLeft::Diplomacy) {
        // ---- diplomacy page (left, mode 14): rivals + relations —
        // game/ui/book/diplomacy_page.
        diplomacy.draw(paint, mx, my);
    } else {
    // ---- gang page (left, mode 3) — game/ui/book/gang_page
    // (the person card, squad / skills plate, reports pages, orders
    // book + job card, planning rows).
    gang.draw(paint, mx, my);
    }   // end left page (gang vs diplomacy)

    // ---- right page ----
    // B23: the record's dual berth; the 1.25 map painted (403,50) at 800.
    paint.putB(mg_lr1, 0, ui::kBSpreadR);
    if (clip.right_mode == BookRight::Hoods ||
        clip.right_mode == BookRight::Personnel) {
        // The hoods pool (mode 5) / the personnel market (mode 6) —
        // game/ui/book/hire_page.
        hire.draw(paint, mx, my);
    } else if (clip.right_mode == BookRight::Resources) {
        // The Resources sections (right 10, 0x4772B0)
        // game/ui/book/resources_page.
        resources.draw(paint);
    } else if (clip.right_mode == BookRight::Graphs) {
        // Graphs (mode 12) — W-C: the AUTHORED full-spread page;
        // game/ui/book/graphs_page.
        graphs.draw(paint, mx, my);
    } else if (clip.right_mode == BookRight::Diplomacy) {
        // diplomacy.draw_cards runs in the tail below.
    } else if (clip.right_mode == BookRight::Ledger) {
        // Accountant ledger (mode 7 right, §7) — game/ui/book/
        // ledger_page.
        ledger.draw(paint);
    } else if (clip.right_mode == BookRight::Court) {
        // ---- right page 8: the lawyer's Most Wanted report
        // (0x475DA0) — game/ui/book/court_page (no widgets).
        court.draw(paint);
    } else {
    // City map (mode 2 right page / the City Maps spread)
    // game/ui/book/map_page (the tile cache, the unit layer, the
    // viewport rect, the zoom + filter strips).
    map.draw(paint, mx, my);
    // The retail order-VERB picker strip over the map (game/
    // ui/book/gang_page — the orders book's right half).
    gang.draw_verbs(paint, mx, my);
    }   // end right page (map vs ledger)
    // The lawyer's crime-type strip 743-753 rides the right pass
    // (0x471280 psL75-81) over whatever right page is up.
    lawyer.draw_type_strip(paint);
    diplomacy.draw_cards(paint, mx, my);
    diplomacy.draw_right(paint);
    // Hover hint on the curls (game/ui/book/spread_chrome).
    chrome.draw_curl_hint(paint, mx, my);
    // PRE-WEEK PLANNING: the booked-order count rides the gang page
    // (game/ui/book/gang_page).
    draw_book_confirm();   // the 2-button confirm dialog (above)
    // The help banner / topic popup, the spine-tab tooltip and the
    // drag ghost (game/ui/book/spread_chrome).
    chrome.draw_overlays(paint, mx, my);
    // A dragged Resources icon (payload codes 7..33).
    resources.draw_ghost(paint, ch_.drag, mx, my);
}

// The cursor pass (clip_live_widget, MgmtBook_CursorForHit 0x5FF080): is
// the point on a LIVE widget of the pass's lists?
bool BookScreen::live(const PageSpace& cps, float mx, float my) const {
    const BookState& clip = bx_.st;
    const BookConfirm& book_confirm = bx_.confirm;
    // over(x,y,w,h) / over(rect): the page-space rect test;
    // over.grid(...): the rung-NATIVE grid probe (authored 800
    // berths that moved off the 1.25 line). Shared with the click
    // chain's `hit` (ui/page_space.h).
    const ui::PageProbe over{cps, mx, my};
    // + §1.4: a pending confirm verb denies the WHOLE
    // book except the dialog's two buttons (the retail "+272 net
    // verb pending" window — live here whenever a drag/sack confirm
    // is up; the SP recode posts every other verb synchronously).
    if (book_confirm.active)
        return page_live(
            chrome.confirm(), cps, mx, my);
    // help: an open popup dismisses anywhere (all live);
    // the "?" pad is always live on the book spreads.
    if (chrome.help_live(cps, mx, my)) return true;
    // Newspaper: the auto-presented paper dismisses on a click
    // anywhere -> the whole page is live; a reader-opened one has
    // the section tabs + the corner fold (game/ui/book/
    // news_page; its top tab strip takes clicks under the deny
    // cursor — the preserved quirk).
    if (clip.news)
        return page_live(news, cps,
                                               mx, my);
    // The Save & Load vault: the slot rows, the SAVE / LOAD plates and
    // the curls (game/ui/book/saveload_page; its tab strip
    // takes clicks under the deny cursor — the preserved quirk).
    if (clip.saveload)
        return page_live(saveload,
                                               cps, mx, my);
    // Book spread chrome: tab strips (700-707), spine bookmarks
    // (739-741), corner curls (172 / the planning gate 400), the
    // roster spine tabs (709-716) — game/ui/book/
    // spread_chrome.
    if (page_live(chrome.tabs(), cps,
                                        mx, my) ||
        page_live(chrome.tail(), cps,
                                        mx, my))
        return true;
    // The Clipboard's bare plate (0x5903D0 -> 9, the deny
    // cursor of 0x5FF080) - where the hosting page's press goes to the plate,
    // nothing under it reads live.
    const auto on_plate = [&](const auto& page) {
        WidgetList wl;
        page_layout(page, cps, wl, mx, my);
        const Widget* w = wl.at(mx, my);
        return w != nullptr && w->id == kClipBackId;
    };
    if (clip.cb.open &&
        ((clip.left_mode == BookLeft::Lawyer && on_plate(lawyer)) ||
         (clip.left_mode == BookLeft::Accountant && on_plate(accountant)) ||
         (clip.left_mode == BookLeft::Gang && on_plate(gang))))
        return false;
    // Lawyer page: the member rows + the order chips
    // (game/ui/book/lawyer_page).
    if (clip.left_mode == BookLeft::Lawyer &&
        page_live(lawyer, cps, mx,
                                        my))
        return true;
    // The accountant page's card buttons, column toggles,
    // report / order strips and the Tax panel close (0x591250).
    if (clip.left_mode == BookLeft::Accountant &&
        page_live(accountant, cps, mx, my))
        return true;
    // The ledger (right mode 7): the 146 close control + the W19-5
    // page markers — game/ui/book/ledger_page.
    if (clip.right_mode == BookRight::Ledger &&
        page_live(ledger, cps, mx,
                                        my))
        return true;
    // W-C graphs controls: the 11 authored icon slots
    // (game/ui/book/graphs_page).
    if (clip.right_mode == BookRight::Graphs &&
        page_live(graphs, cps, mx,
                                        my))
        return true;
    // Gang page: the toggles, the card buttons, the planning [X]
    // chips, the reports column + prisoners chips, the open orders
    // book (game/ui/book/gang_page; the job-card chips and
    // the booked-row edit text take clicks under the deny cursor —
    //).
    if (clip.left_mode == BookLeft::Gang &&
        page_live(gang, cps, mx, my))
        return true;
    // Diplomacy: the five-level bar + snitch chip per
    // rival row, then the prisoner action chips (game/ui/
    // book/diplomacy_page).
    if (clip.left_mode == BookLeft::Diplomacy &&
        page_live(diplomacy, cps,
                                        mx, my))
        return true;
    // Hire / personnel: the scroll pair + the per-row action buttons
    // (game/ui/book/hire_page).
    if ((clip.right_mode == BookRight::Hoods ||
         clip.right_mode == BookRight::Personnel) &&
        page_live(hire, cps, mx, my))
        return true;
    if (clip.right_mode == BookRight::Resources &&
        page_live(resources, cps,
                                        mx, my))
        return true;   // The Resources buttons + picks
    // City-map page/spread: zoom strip (779-781), filter strip
    // (782-785 + 791 clear-all), and the map client itself with the
    // armed-order grading cursor (game/ui/book/map_page).
    if (map.up() &&
        page_live(map, cps, mx, my))
        return true;
    return false;
}

void BookScreen::focus_widgets(const FrameContext& fc,
                               WidgetList& out) const {
    const BookState& clip = bx_.st;
    const PageSpace cps = page_space(fc.fb.w, fc.fb.h);
    const auto add = [&](const auto& page) {
        WidgetList wl;
        page_layout(page, cps, wl, -1.0f, -1.0f);
        for (const Widget& w : wl.widgets())
            // The actions are NOT carried (they may capture the pass's
            // locals): the ring only needs "has an action"; the press goes
            // through the real click path at the cursor.
            out.add(w.id, w.rect,
                    w.on_click ? std::function<void()>([] {})
                               : std::function<void()>{},
                    w.focus_order)
                .live = w.live;
    };
    if (bx_.confirm.active) {
        add(chrome.confirm());
        return;
    }
    if (clip.news) {
        add(news);
        return;
    }
    if (clip.saveload) {
        add(saveload);
        return;
    }
    add(chrome.tabs());
    add(chrome.tail());
    if (clip.left_mode == BookLeft::Lawyer) add(lawyer);
    if (clip.left_mode == BookLeft::Accountant) add(accountant);
    if (clip.right_mode == BookRight::Ledger) add(ledger);
    if (clip.right_mode == BookRight::Graphs) add(graphs);
    if (clip.left_mode == BookLeft::Gang) add(gang);
    if (clip.left_mode == BookLeft::Diplomacy) add(diplomacy);
    if (clip.right_mode == BookRight::Hoods ||
        clip.right_mode == BookRight::Personnel)
        add(hire);
    if (clip.right_mode == BookRight::Resources) add(resources);
    if (map.up()) add(map);
}

int BookScreen::hit(const FrameContext& fc, float x, float y) const {
    // (0x5FF080): pending confirm verb -> whole book denies;
    // live widget -> arrow 8; dead paper -> deny 9. Help mode ("?"
    // armed): the next click is "explain this" — the retail
    // pending-tutorial cursor (fr 20, [WSS] §6.3: "tutorial pending ->
    // 20").
    const int want = live(page_space(fc.fb.w, fc.fb.h), x, y) ? 8 : 9;
    return ch_.help_mode ? 20 : want;
}

// The click chain (the precedence order of the passes above); the book
// consumes every press while open.
bool BookScreen::click(FrameContext& fc, float click_x, float click_y) {
    BookState& clip = bx_.st;
    const BookConfirm& book_confirm = bx_.confirm;
    const PageSpace cps = page_space(fc.fb.w, fc.fb.h);
    bool consumed = false;
    // The 2-button confirm dialog is modal —
    // it consumes every book click (the +272 pending-verb
    // window). YES fires the stored verb commit (the retail
    // book[1327] confirm callback slot), NO tears down.
    if (book_confirm.active) {
        page_click(chrome.confirm(),
                                         cps, click_x,
                                         click_y);
        return true;
    }
    // In-game HELP (game/ui/book/spread_chrome):
    // an open topic popup dismisses on any click, the "?" pad
    // (retail widget 438) arms/disarms help mode, an armed click
    // opens the clicked widget's Help.dat topic.
    switch (chrome.help_click(cps, click_x,
                                          click_y)) {
        case HelpClick::Done:
            return true;
        case HelpClick::Toggled:
            consumed = true;
            break;
        case HelpClick::None:
            break;
    }
    // Newspaper: the section tabs, the reader-opened paper's tab
    // map, the corner fold, the auto paper's click-anywhere
    // dismiss (game/ui/book/news_page) — the paper
    // consumes every click.
    if (clip.news) {
        page_click(news, cps,
                                         click_x, click_y);
        return true;
    }
    // Save&Load spread input: the shared tab map, the slots, the
    // SAVE / LOAD plates, the curls (game/ui/book/
    // saveload_page) — the vault consumes every click.
    if (clip.saveload) {
        page_click(saveload, cps,
                                         click_x, click_y);
        return true;
    }
    // The two top tab strips (right 704-707: News / Graphs /
    // City Maps / Save&Load; left 700-703: Gang / Accountant /
    // Lawyer / Diplomacy — every switch clears the pending
    // order-target first, 0x5B1B60(0)): game/ui/book/
    // spread_chrome.
    if (!consumed)
        consumed = page_click(
            chrome.tabs(), cps, click_x,
            click_y);
    // Lawyer page: the order chips + row selection
    // (game/ui/book/lawyer_page).
    if (!consumed && clip.left_mode == BookLeft::Lawyer)
        consumed = page_click(
            lawyer, cps, click_x, click_y);
    // W-C graphs page controls: the ELEVEN authored icon
    // buttons (widget ids 100..110 — seven series pickers +
    // Line/Bar/Your/All: game/ui/book/graphs_page).
    if (!consumed && clip.right_mode == BookRight::Graphs)
        consumed = page_click(
            graphs, cps, click_x, click_y);
    // The ledger (right mode 7): the 146 close control (0x5E4500
    // psL495-505) + the W19-5 page markers (game/ui/
    // book/ledger_page).
    if (!consumed && clip.right_mode == BookRight::Ledger)
        consumed = page_click(
            ledger, cps, click_x, click_y);
    // Gang page (game/ui/book/gang_page): the planning
    // [X] chips + booked-row edit text, the five card buttons,
    // the orders book (category tabs 729-732, verb slots 743+i,
    // the job-card chips, the 736/737 tray), the ORDERS /
    // REPORTS toggles (119/118) and the reports column (719-724)
    // + the prisoners chips.
    if (!consumed && clip.left_mode == BookLeft::Gang)
        consumed = page_click(
            gang, cps, click_x, click_y);
    // The accountant page (0x5E84B0 over the 0x591250 hits).
    if (!consumed && clip.left_mode == BookLeft::Accountant)
        consumed = page_click(
            accountant, cps, click_x, click_y);
    // ---- [gang-AI/diplomacy] war/truce APPLY (cmd 45) ---------
    // The five-level setting bar commits through
    // World::set_player_stance (the 0x74EF40 stance-setter at
    // all five retail levels: it writes only the player's
    // own stance byte, War included - the rival answers through
    // its weekly stance machine). The snitch purchase.
    // The prisoner action chips.
    if (!consumed && clip.left_mode == BookLeft::Diplomacy)
        consumed = page_click(
            diplomacy, cps, click_x, click_y);
    // ---- [/gang-AI/diplomacy] ---------------------------------
    // Hire / personnel page rows + scroll (game/ui/book/
    // hire_page).
    if (!consumed && (clip.right_mode == BookRight::Hoods ||
                      clip.right_mode == BookRight::Personnel))
        consumed = page_click(
            hire, cps, click_x, click_y);
    // Resources page: buy buttons (game/ui/book/
    // resources_page).
    if (!consumed && clip.right_mode == BookRight::Resources)
        consumed = page_click(
            resources, cps, click_x, click_y);
    // The spread chrome's tail slot (game/ui/book/
    // spread_chrome): the spine bookmarks (739 pool / 740 vehicles /
    // 741 weapons), the planning "Hit the streets!" curl
    // (400 -> "Begin the Working Week?"), the corner curls'
    // context return / close (172) and the roster spine tabs
    // (709-716).
    if (!consumed)
        consumed = page_click(
            chrome.tail(), cps, click_x,
            click_y);
    // The city map (game/ui/book/map_page): the zoom strip
    // (779-781, 0x5E52D0), the filter strip (782-785 + 791) and
    // the map client — an armed order grades / stages its target;
    // unarmed, the press moves nothing.
    if (!consumed && map.up())
        consumed = page_click(
            map, cps, click_x, click_y);
    return true;
}

}  // namespace goc::game::ui::book
