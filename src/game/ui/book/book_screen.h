// The management book as a ui::Screen of page modules
// (game/ui/book/*_page + the spread chrome) — the web version's
// one-file-per-organizer-tab. The BookScreen owns the shared page context
// and the modules, and runs the three passes the frame driver used to
// carry: draw (the paper or the spread, then the pages in the 0x46FD00
// record order), hit (the cursor pick: arrow 8 over a LIVE widget, deny 9
// over dead paper, the help-armed 20) and click (the precedence chain:
// confirm, help, the paper / vault, the tabs, the pages, the chrome tail,
// the map). Each pass lays the pages' widget lists out afresh against the
// state it runs against. The book's INPUT moved in from run()
// (game/ui/book/book_input.cpp — the Organizer keys, the drag
// machine over the DragVerbs, the click / right-click / right-tap back-out,
// the spine hover), called by the frame driver at the old inline sites.
#pragma once

#include <functional>
#include <optional>
#include <string>

#include "data/xtx/scenario_manifest.h"
#include "game/frame_context.h"
#include "game/input_router.h"
#include "game/modal_stack.h"
#include "game/ui/screen.h"
#include "game/ui/book/accountant_page.h"
#include "game/ui/book/book_page.h"
#include "game/ui/book/court_page.h"
#include "game/ui/book/diplomacy_page.h"
#include "game/ui/book/drag_verbs.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book/graphs_page.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/book/lawyer_page.h"
#include "game/ui/book/ledger_page.h"
#include "game/ui/book/map_page.h"
#include "game/ui/book/news_page.h"
#include "game/ui/book/objectives_page.h"
#include "game/ui/book/resources_page.h"
#include "game/ui/book/saveload_page.h"
#include "game/ui/book/spread_chrome.h"

namespace goc::game::ui {
struct BizHover;
struct DragPayload;
class DragLatch;
}  // namespace goc::game::ui

namespace goc::game::ui::book {

// The shell-owned inputs a few pages read (held by reference: they outlive
// the screen).
struct BookShell {
    const std::optional<data::ScenarioManifest>& manifest;  // objectives
    const std::string& scene_name;                          // the session's scene stem
    Session& session;          // the map: the iso view + extent (+ its cut-away)
};

// The shell's services the screen calls back into.
struct BookHooks {
    // The newspaper page (mode 11): the module over the digest.
    std::function<void(present::Framebuffer&)> draw_news;
    // A plain click on the card photo opens the member's watch
    // window (the world-layer registry; the entity index).
    std::function<void(const FrameContext&, std::size_t)> open_watch;
    // The §1.3 close-to-city with the HQ scroll (the auto paper's Esc).
    std::function<void()> close_home;
};

class BookScreen final : public Screen {
public:
    BookScreen(const BookContext& bx, const BookShell& sh,
               const ChromeShell& ch, const GangShell& gs)
        : bx_(bx), ch_(ch), session_(sh.session), accountant(bx_), lawyer(bx_), objectives(bx_, sh.manifest, sh.scene_name),
          diplomacy(bx_), graphs(bx_), ledger(bx_), court(bx_), hire(bx_),
          resources(bx_), saveload(bx_, sh.scene_name, objectives), news(bx_),
          map(bx_, sh.session), chrome(bx_, ch),
          gang(bx_, gs), verbs(bx_) {}
    // The page modules hold a reference to the screen's context.
    BookScreen(const BookScreen&) = delete;
    BookScreen& operator=(const BookScreen&) = delete;

    const BookContext& context() const { return bx_; }

    void set_hooks(BookHooks h) { hooks_ = std::move(h); }
    void set_close_home(std::function<void()> f) {
        hooks_.close_home = std::move(f);
    }
    // The draw pass's pointer (the hover faces / hints); the dumps pass
    // (-1,-1).
    void set_pointer(float x, float y) {
        mx_ = x;
        my_ = y;
    }

    // ui::Screen: the three passes (the book is up while BookState::open;
    // the frame driver calls them only then).
    void draw(FrameContext& fc) override;
    int hit(const FrameContext& fc, float x, float y) const override;
    bool click(FrameContext& fc, float x, float y) override;
    // The cursor question behind hit(): a LIVE widget at (mx,my)?
    bool live(const PageSpace& cps, float mx, float my) const;
    // The focus ring's list - every widget of the lists live()
    // would ask this frame (same precedence: a pending confirm / the paper
    // / the vault own the book alone), laid out with no pointer.
    void focus_widgets(const FrameContext& fc, WidgetList& out) const;

    // One pass over one page: lay its widgets out on `ps` (the state the
    // pass runs against) and ask the cursor question / route the press.
    // A page whose widgets read the pass's point (the map client's armed
    // grading) lays out with it.
    // ---- input (game/ui/book/book_input.cpp) ----
    // RETURN = YES on a pending book confirm (the type-14 first option).
    void confirm_key(ActionFrame& act);
    // Ctrl+Q in the open book (widget 420): eats the chord and its twin Esc;
    // true = leave for the main menu (false while the Clipboard's search box
    // has the keyboard: 0x593080 fires nothing then).
    bool quit_chord(ActionFrame& act);
    // The Esc ladder's book layers (BookConfirm / BookAutoPaper /
    // BookSubPage / BookTargeting / Book outside PLANNING); false = the
    // layer is the session's (the planning book's Esc goes to the menu).
    bool cancel(ModalLayer top);
    // The Organizer keys while the book is up
    // (the section keys + chords, the map level / pan / wheel, the team
    // and C/H/V/W keys); `mouse_rev` = SP_MOUSE (I6).
    void key_input(FrameContext& frame, ActionFrame& act,
                   platform::InputFrame& in, bool mouse_rev);
    // One frame of the book's pointer: the drag machine (latch
    // step, the watch opener, the registrars, the drop, the frame-driver
    // cancel), the click chain, the Game Options track, the gang page's
    // right-click verbs and the right-tap back-out.
    void input(FrameContext& frame, platform::InputFrame& in,
               DragLatch& drag_latch, DragPayload& drag);
    // UX8-05: the spine-tab hover arm/decay (gang page only).
    void spine_hover_step(const FrameContext& frame,
                          const platform::InputFrame& in, double dt,
                          BizHover& spine_hover) const;
    // The draw pass's per-frame mirrors (the pressed faces, the
    // viewport rect, the pointer).
    void begin_draw(FrameContext& frame, const platform::InputFrame& in);

    template <typename Page>
    static void page_layout(const Page& page, const PageSpace& ps,
                            WidgetList& wl, float x, float y) {
        if constexpr (requires { page.layout(ps, wl, x, y); })
            page.layout(ps, wl, x, y);
        else
            page.layout(ps, wl);
    }
    template <typename Page>
    static bool page_live(const Page& page, const PageSpace& ps, float x,
                          float y) {
        WidgetList wl;
        page_layout(page, ps, wl, x, y);
        return live_at(wl, x, y);
    }
    template <typename Page>
    static bool page_click(const Page& page, const PageSpace& ps, float x,
                           float y) {
        WidgetList wl;
        page_layout(page, ps, wl, x, y);
        return wl.click(x, y);
    }

private:
    // Run chrome-tail widget `id` as a press on it would
    // (0x593080 hands its key ids to the page handler); false = the id is not
    // laid out on this page.
    bool press_chrome(const PageSpace& ps, int id) const;

    BookContext bx_;
    ChromeShell ch_;   // the help-armed cursor
    Session& session_;   // the map extent the book map pans within
    BookHooks hooks_;
    float mx_ = -1.0f, my_ = -1.0f;
    // Right-click TAP vs DRAG discrimination for the book's
    // back-out gesture. A press latches; motion past the threshold marks
    // it a drag (the RMB drag-pan must stay free while an order is armed
    // — panning-while-picking is the point); a still release backs the
    // targeting out one stage. The street view keeps its press-fires
    // disarm (retail feel). (run()'s historical names.)
    bool book_rmb_latch = false;
    bool book_rmb_moved = false;
    float book_rmb_x = 0.0f, book_rmb_y = 0.0f;

public:
    AccountantPage accountant;  // left 7
    LawyerPage lawyer;          // left 8
    ObjectivesPage objectives;  // left 9
    DiplomacyPage diplomacy;    // left 14
    GraphsPage graphs;          // the 12,12 spread
    LedgerPage ledger;          // right 7
    CourtPage court;            // right 8
    HirePage hire;              // right 5 / 6
    ResourcesPage resources;    // right 10
    SaveLoadPage saveload;      // the 13,13 spread
    NewsPage news;              // the paper's input (11)
    MapPage map;                // right 2 / the 2,2 City Maps spread
    SpreadChrome chrome;        // tabs, spine, curls, confirm, help, ghost
    GangPage gang;              // left 3 + the orders book's verb strip
    DragVerbs verbs;            // the drop verbs
};

}  // namespace goc::game::ui::book
