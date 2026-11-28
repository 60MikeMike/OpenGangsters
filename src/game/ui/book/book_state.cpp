#include "game/ui/book/book_state.h"

#include <algorithm>

#include "core/sim/world.h"
#include "game/world_queries.h"

namespace goc::game::ui::book {

void rebuild_roster(BookState& st, const core::World& w) {
    // The selection is a person, not a row number. He keeps the
    // selection through a rebuild (a sack, a death or a hire above him moves
    // his row); when he has left the roster the job card staged for him and
    // his team picks go with him, so nothing staged lands on whoever now
    // sits in that row.
    const std::size_t was =
        st.roster_sel >= 0 && static_cast<std::size_t>(st.roster_sel) < st.roster.size()
            ? st.roster[static_cast<std::size_t>(st.roster_sel)]
            : SIZE_MAX;
    st.roster = gang_roster(w);   // world_queries.h
    if (was != SIZE_MAX) {
        const auto it = std::find(st.roster.begin(), st.roster.end(), was);
        if (it != st.roster.end()) {
            st.roster_sel = static_cast<int>(it - st.roster.begin());
        } else {
            drop_job_card(st);
            st.target_victim = SIZE_MAX;
            st.team_sel = SIZE_MAX;
            st.map_dirty = true;
        }
    }
    if (st.roster_sel >= static_cast<int>(st.roster.size())) st.roster_sel = 0;
}

void drop_job_card(BookState& st) {
    st.order_pending = -1;
    st.target_staged = false;
    st.order_pref = SIZE_MAX;
    setup_close(st.setup);   // U9.1: 0x5424B0(0) goes with the card
}

void arm_job_card(BookState& st, int kind) {
    st.order_pending = kind;
    // U9: the card open's per-page defaults (0x5B1D70 case 5 L258: +12604 = 2).
    // An Edit re-open restores the booked value after this (0x5B3440 reads it
    // back from the record's +28).
    st.prot_level = 2;
    st.recruit_class = 29;   // U9.3: 0x5B1D70 case 0xB L371
    setup_close(st.setup);   // U9.1: 0x5B1D70 L125 0x402DBF(0) at every open
    st.map_layers &= ~8u;      // 0x759DA0 / 0x4F03E0: {0x800000, 8} first
    st.lt_area_on = false;
    st.area_band_dead = false;   // The pick-mode message sets +432 again
    st.map_dirty = true;
}

void reset_session(BookState& st) {
    st.cb = {};                 // The Clipboard does not outlive its session
    st.faces.clear();           // G11: keyed by entity id
    st.roster.clear();
    st.roster_sel = 0;
    st.team_sel = SIZE_MAX;
    drop_job_card(st);          // order_pending / target_staged / order_pref
    st.target_victim = SIZE_MAX;
    st.area_sel.clear();
    st.area_sel_kind = -1;
    st.map_label = {};          // The map press label and its request
    st.biz_open_fc = st.biz_open_fr = -1;
    st.area_band = false;
    st.area_click_pending = false;
    st.law_pick = -1;
    st.law_pick_ent = SIZE_MAX;
    st.dip_row = SIZE_MAX;
    st.dip_card = -1;
    st.acct_audit_l = SIZE_MAX;
    st.hood_sel = -1;
    st.pers_sel = -1;
    st.hp_clip = false;
    st.strip_cover = {};        // U12: the next session builds its own HUD
    st.map_dirty = true;
}

void options_reset(BookState& st) {
    OptionsState& o = st.opt;
    o.panel = OptPanel::None;   // +16928 / +16968 / +16973 / +16997 = 0
    o.slot_mode = 0;            // +16952
    o.objectives = false;       // +17037 (the popup window destroyed)
    o.quit_lit = 0;
    o.drag = 0;
    o.test = false;             // +17030 (the shell stops the live stream)
    st.slot_sel = -1;           // +16820
}

void set_pages(BookState& st, BookConfirm& confirm, BookLeft l, BookRight r,
               bool keep_right) {
    // 0x414BA0 runs the Game Options reset 0x703A20 on the way
    // into and out of view 13 (both sites reset).
    if (l == BookLeft::SaveLoad || st.saveload) options_reset(st);
    if (l == BookLeft::Restore) l = st.prev_left;
    if (r == BookRight::Restore) r = st.prev_right;
    // The 0x414BA0 degrade guard: left 8 without a lawyer forces right 8.
    if (l == BookLeft::Lawyer && !keep_right) r = BookRight::Court;
    // W-C: graphs own the SPREAD (retail 705 -> setMode(12,12)). A switch
    // to a left page that would strand a stale graphs right half degrades
    // that half to the map (save&load keeps it so the fold-return restores
    // the spread).
    if (l == BookLeft::Graphs)
        r = BookRight::Graphs;
    else if (r == BookRight::Graphs && l != BookLeft::SaveLoad)
        r = BookRight::Map;
    if (st.left_mode != BookLeft::Map && st.left_mode != BookLeft::TargetMap &&
        st.left_mode != BookLeft::News && st.left_mode != BookLeft::SaveLoad)
        st.prev_left = st.left_mode;
    if (st.right_mode != BookRight::Map &&
        st.right_mode != BookRight::TargetMap &&
        st.right_mode != BookRight::News &&
        st.right_mode != BookRight::SaveLoad)
        st.prev_right = st.right_mode;
    st.left_mode = l;
    st.right_mode = r;
    st.news = (l == BookLeft::News);
    st.saveload = (l == BookLeft::SaveLoad);
    if (l != BookLeft::Gang) st.book_open = false;   // leave-side hook
    if (l != BookLeft::Gang) st.report_tab = -1;     // reports column
    // Leaving the accountant page closes its report panels and
    // drops the selection (0x5207F0 + the +5324=-1 reset); the Finances
    // flag dies with the right-page ledger (0x5207F0 case 0).
    if (l != BookLeft::Accountant) {
        st.acct_report = -1;
        st.acct_tax = false;
        st.acct_audit = false;
    }
    if (r != BookRight::Ledger) st.acct_fin = false;
    // The Resources section latch dies with the page (the
    // +15068..70 restore / leave hooks).
    if (r != BookRight::Resources) st.res_section = BookState::kResSectionNone;
    // Every page switch clears the pending order-target first — 0x5B1B60(0)
    // in the retail shared tab map.
    drop_job_card(st);
    // The targeting status line dies with the arm — a page switch
    // left "City Plan - pick the target." on the card while nothing was
    // armed (stale-coach audit note).
    st.order_status.clear();
    st.map_dirty = true;
    // A page switch tears down the pending confirm verb (the retail dialog
    // is owned by the spread that opened it).
    confirm = BookConfirm{};
}

void tip_post(BookState& st, int id, int x, int y, std::string text, int style) {
    if (!st.tip_post_set || st.tip_post_ms != st.clock_ms) {
        st.tip_posted = BookState::TipPost{};
        st.tip_post_ms = st.clock_ms;
        st.tip_post_set = true;
    }
    if (id != 0 && st.tip_posted.id == 0)
        st.tip_posted = BookState::TipPost{id, x, y, std::move(text), style};
}

int tip_step(BookState& st, int verb_id, int vx, int vy) {
    if (st.tip_step_set && st.tip_step_ms == st.clock_ms) return st.verb_tip.shown;
    const bool posted = st.tip_post_set && st.tip_post_ms == st.clock_ms &&
                        st.tip_posted.id != 0;
    int id = verb_id, x = vx, y = vy;
    if (id == 0 && posted) {
        id = st.tip_posted.id;
        x = st.tip_posted.x;
        y = st.tip_posted.y;
    }
    const int shown = st.verb_tip.update(st.clock_ms, id, x, y);
    // The shown hint's text follows the hovered control while it is the one
    // posted (a toggle's caption can change under the cursor).
    if (posted && shown == st.tip_posted.id) st.tip_shown = st.tip_posted;
    st.tip_step_ms = st.clock_ms;
    st.tip_step_set = true;
    return shown;
}

}  // namespace goc::game::ui::book
