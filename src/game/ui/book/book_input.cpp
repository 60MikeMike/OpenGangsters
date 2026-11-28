// The book's INPUT, moved out of run()'s PLAYING branch
// verbatim — the Organizer keys, the drag machine, the click /
// right-click / right-tap back-out, the spine hover and the draw
// pass's per-frame mirrors. The locals alias the book context under run()'s
// historical names.
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/book_screen.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/session.h"
#include "game/ui/biz_popup.h"
#include "game/ui/book/book_faces.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "game/ui/book_map.h"
#include "game/ui/book_tables.h"
#include "game/ui/drag_payload.h"
#include "game/ui/page_space.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"

namespace goc::game::ui::book {

// Retail type-14 dialog keyboard: RETURN presses the FIRST
// option (0x4A6060 — widgets 408..411, RETURN =
// first) = YES on the book confirm (begin-week / drag verbs).
void BookScreen::confirm_key(ActionFrame& act) {
    const BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    if (act.fired(Action::Confirm) && clip.open &&
        book_confirm.active) {
        auto fn = std::move(book_confirm.on_yes);
        book_confirm = BookConfirm{};
        if (fn) fn();
        act.consume(Action::Confirm);
    }
}

// The Organizer's Ctrl+Q (widget 420, 0x593080 -> 0x5E4500
// L405-430: exit state 4 + the quit latch) leaves for the main menu with no
// confirm. The platform's Ctrl+Q also raises Esc (the street's overlay); the
// book eats that one. Like every key of 0x593080 it does nothing while the
// Clipboard's search box has the keyboard (`!dword_7B3B80`).
bool BookScreen::quit_chord(ActionFrame& act) {
    if (!bx_.st.open || !act.fired(Action::BookQuitChord, kCtxBookPage))
        return false;
    act.consume(Action::BookQuitChord);
    act.consume(Action::Cancel);
    return !ui::book::clipboard_has_keyboard(bx_.st) &&
           !ui::book::team_line_has_keyboard(bx_.st) &&
           !ui::book::save_name_has_keyboard(bx_.st);
}

// The Esc ladder's book layers, moved verbatim (the dispatch lives
// in ModalStack::dispatch_cancel).
bool BookScreen::cancel(ModalLayer top) {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    UiCues& ui_cues = bx_.cues;
    auto clip_set_pages = [&](BookLeft l, BookRight r) {
        ui::book::set_pages(clip, book_confirm, l, r);
    };
    auto clip_rebuild_roster = [&]() { ui::book::rebuild_roster(clip, world); };
    if (top == ModalLayer::BookConfirm) {
        // The pending confirm (begin-week / drag verbs) is the
        // front-most modal: ESC = the NO option (tear down,
        // stay on the spread — retail dialog option != 1).
        book_confirm = BookConfirm{};
        ui_cues.play(ui::UiCue::Click);
    } else if (top == ModalLayer::BookAutoPaper) {
        // During planning Esc does nothing to the auto-presented paper (seen
        // live); its own buttons fold it into the book.
        if (!world.planning()) {
            // Auto-presented week-end paper: dismiss straight
            // back to the city (it re-fires at the next
            // rollover only).
            hooks_.close_home();
        }
    } else if (top == ModalLayer::BookSubPage) {
        // ESC: sub-page -> book -> city.
        clip_set_pages(BookLeft::Restore, BookRight::Restore);
    } else if (top == ModalLayer::BookTargeting) {
        // Esc backs the targeting out ONE STAGE
        // before it closes anything — staged pick -> re-pick,
        // armed order -> cancel (the job card's cancel-737
        // verb on the key, mirroring the street view's
        // disarm-first Esc above). The audit's
        // Esc mid-flow closed the WHOLE book and threw away
        // the page + category context. A further Esc closes
        // the book as before. Right-click TAP walks the same
        // ladder (the book input block below).
        if (ui::book_backout_step(true, clip.target_staged) ==
            2) {
            clip.target_staged = false;
            clip.target_victim = SIZE_MAX;
            clip.map_dirty = true;
            clip.order_status = "Pick a target on the map.";
        } else {
            ui::book::drop_job_card(clip);
            clip.target_victim = SIZE_MAX;
            clip.map_dirty = true;
            clip.order_status = "Order cancelled.";
        }
        ui_cues.play(ui::UiCue::Click);
    } else if (top == ModalLayer::Book && !world.planning()) {
        clip.open = false;
        // Leaving the Organizer shuts the Clipboard
        // (0x5E4500 exit state 7 -> 0x50ED00(0)).
        ui::book::clipboard_close(bx_);
    } else {
        return false;   // ModalLayer::Session (and the planning book)
    }
    return true;
}

// The retail Organizer SECTION KEYS while
// the book is open (0x593080 -> 700-707) — F1 Lieutenants / F2
// Accountant / F3 Lawyer / F4 Diplomacy / F5 Newspaper (no
// longer ceded to a quick slot) / F6 Graphs / F7 City Maps /
// F8 Game Options (the save vault), Ctrl+L / Ctrl+S (418 / 419:
// the save & load spread; recorded reduction — the recode vault
// has no load-vs-save column pre-select), and the retail 1-8
// team keys as roster-row selection (the recode's per-member
// pages ride the roster strip, C3). The handler runs
// in every view, the Game Options vault included (F1-F8 leave /
// re-enter it through setMode); Ctrl+S / Ctrl+L inject 100 /
// 101 — the save / load list opens unless it is already lit
// (Load greyed without a save: nothing); Ctrl+Q (420) is handled
// ahead of the Esc ladder.
void BookScreen::key_input(FrameContext& frame, ActionFrame& act,
                           platform::InputFrame& in, bool mouse_rev) {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    UiCues& ui_cues = bx_.cues;
    const present::Framebuffer& fb = frame.fb;
    auto clip_set_pages = [&](BookLeft l, BookRight r) {
        ui::book::set_pages(clip, book_confirm, l, r);
    };
    if (clip.open && !clip.news && !book_confirm.active) {
        // The Clipboard's search box has the keyboard: none of the hotkeys of
        // 0x593080 fires (its whole body sits under `!dword_7B3B80`): the
        // section keys and chords here, the team and C / H / V / W keys below.
        // Read once for the frame (the Return that gives the keyboard back
        // is the last key the box takes).
        // UI-TEAMNAME: the card's team-name line is the same kind of edit box.
        ui::book::team_line_sync(bx_, page_space(fb.w, fb.h).hi);
        ui::book::pay_clip_sync(bx_);   // UI-PAYCLIP (U11.3)
        // U13 (UI-SAVENAME): the vault's save-name edit too.
        const bool typing = ui::book::clipboard_has_keyboard(clip) ||
                            ui::book::team_line_has_keyboard(clip) ||
                            ui::book::save_name_has_keyboard(clip);
        for (const ActionEvent& e : act.events()) {
            if (!(e.ctx & kCtxBookPage) || typing) continue;
            bool hitk = true;
            switch (e.action) {
                case Action::BookLieutenants:
                    clip_set_pages(BookLeft::Gang, BookRight::Map);
                    break;
                case Action::BookAccountant:
                    // Tab 701's pages (7,2).
                    clip_set_pages(ui::kLeftTabPages[1].left,
                                   ui::kLeftTabPages[1].right);
                    break;
                case Action::BookLawyer:
                    clip_set_pages(BookLeft::Lawyer, BookRight::Court);
                    clip.lawyer_status.clear();
                    break;
                case Action::BookDiplomacy:
                    clip_set_pages(BookLeft::Diplomacy, BookRight::Map);
                    break;
                case Action::BookNewspaper:
                    // 704 = the News tab (11,9).
                    clip_set_pages(BookLeft::News, BookRight::Blank);
                    clip.news_tab = 0;
                    break;
                case Action::BookGraphs:
                    // W-C: graphs = the full spread (retail 705
                    // -> setMode(12,12)).
                    clip_set_pages(BookLeft::Graphs, BookRight::Graphs);
                    break;
                case Action::BookCityMaps:
                    // City Maps section = the full-spread map
                    // (retail F7).
                    clip_set_pages(BookLeft::Map, BookRight::Map);
                    break;
                case Action::BookOptions:
                    clip_set_pages(BookLeft::SaveLoad, clip.right_mode);
                    break;
                case Action::BookLoadChord:
                case Action::BookSaveChord: {
                    // 418/419 -> setMode(13,13) when the view is
                    // not up (step 7), then the 100 /
                    // 101 injection (+17905 = 2 / 1).
                    if (!clip.saveload)
                        clip_set_pages(BookLeft::SaveLoad,
                                       BookRight::SaveLoad);
                    clip.sl_status.clear();
                    const bool save =
                        e.action == Action::BookSaveChord;
                    const int mode = save ? 4 : 1;
                    ui::book::OptionsState& o = clip.opt;
                    const bool lit =
                        o.panel == ui::book::OptPanel::SlotList &&
                        o.slot_mode == mode;
                    if (!lit && (save ||
                                 saveload.any_slot())) {
                        ui::book::options_reset(clip);
                        o.panel = ui::book::OptPanel::SlotList;
                        o.slot_mode = mode;
                    }
                    break;
                }
                default: hitk = false; break;
            }
            if (hitk) ui_cues.play(ui::UiCue::Click);
        }
        // Retail Organizer hotkey (GOG ReadMe §IV): Space toggles
        // the book map City Plan <-> Rooftop (ui/book_map.h levels
        // 1/2); consumed here so it never reaches the pause toggle.
        // Not while the Clipboard's search box has the keyboard
        // (the map child's key block 0x754E30 sits under `!dword_7B3B80`):
        // Space is then a character of the box.
        if (act.fired(Action::BookMapLevel, kCtxBookPage) && !typing &&
            (clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map)) {
            clip.map_zoom = clip.map_zoom == 2 ? 1 : 2;
            clip.map_dirty = true;
            act.consume(Action::BookMapLevel);
            ui_cues.play(ui::UiCue::Click);
        }
        // Map-view controls: the retail map-window SCROLL
        // INPUTS, live on the book map. Retail scrolls its map
        // children by RMB-drag (view_drag_scroll 0x7079B0 /
        // RooftopCam_drag 0x753C80) and held arrow keys
        // (view_key_scroll 0x708190); the recode's book map had
        // neither — the only scroll was the unarmed
        // click-recentre, so an ARMED order (every click stages or
        // deny-beeps) left NO pan affordance at all. The platform
        // layer already merges both sources into in.pan_x/pan_y
        // (the street view's feed, consumed there under
        // !clip.open); the book consumes them whenever a map page
        // is up. Mouse Reversal (SP_MOUSE I6) applies like the
        // street drag; no flip term — the book map is an aux
        // camera and stays north-up (camera.h note).
        if ((clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map) &&
            (in.pan_x != 0.0f || in.pan_y != 0.0f) &&
            clip.map_scale > 0.0f && world.grid()) {
            const float rev =
                mouse_rev ? -1.0f : 1.0f;
            // World px on the flat view; rebuild clamps (0x4EB1A0 /
            // 0x753910) and writes the clamped centre back.
            clip.map_cx += rev * in.pan_x / clip.map_scale;
            clip.map_cy += rev * in.pan_y / clip.map_scale;
            clip.map_dirty = true;
            in.pan_x = 0.0f;
            in.pan_y = 0.0f;
        }
        // Wheel over the map rect steps the SAME level ladder as
        // the zoom strip (City Plan / Rooftop) —
        // DEVIATION-INTENTIONAL (QoL): retail bound no wheel
        // anywhere (1998), but the recode's street view zooms on
        // wheel and the one-binary inconsistency (wheel dead over
        // the book map only) read as a broken control in the
        // wave-22 audit. No new zoom values, just the authored
        // rungs — CURSOR-ANCHORED (the world point under the
        // wheel stays put; the strip buttons keep their
        // centre-held step).
        if (in.zoom_mul != 1.0f &&
            (clip.right_mode == BookRight::Map ||
             clip.left_mode == BookLeft::Map)) {
            const PageSpace bps = page_space(fb.w, fb.h);
            const WidgetRect mr = book_map_wrect(clip, bps);
            if (ui::point_in_rect(in.mouse_x, in.mouse_y, mr.x, mr.y, mr.w, mr.h)) {
                const int nz = std::clamp(
                    clip.map_zoom + (in.zoom_mul > 1.0f ? 1 : -1),
                    ui::kBookMapPlanLevel, ui::kBookMapRoofLevel);
                if (nz != clip.map_zoom && clip.map_scale > 0.0f) {
                    const float ns = ui::book_map_zoom(nz) * bps.s;
                    clip.map_cx = ui::book_zoom_recentre(
                        clip.map_cx,
                        in.mouse_x - (static_cast<float>(mr.x) + mr.w * 0.5f),
                        clip.map_scale, ns);
                    clip.map_cy = ui::book_zoom_recentre(
                        clip.map_cy,
                        in.mouse_y - (static_cast<float>(mr.y) + mr.h * 0.5f),
                        clip.map_scale, ns);
                    clip.map_zoom = nz;
                    clip.map_dirty = true;
                }
                in.zoom_mul = 1.0f;
            }
        }
        ui::book::clipboard_track(bx_);
        if (typing && ui::book::save_name_has_keyboard(clip)) {
            // U13: the save-name edit's keys (the same 0x5FAAF0 edit).
            ui::book::save_name_type(clip, in.text);
            if (in.backspace) ui::book::save_name_backspace(clip);
            // U17 (UI-SAVENAME-B): the caret keys and Delete.
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek)) ui::book::save_name_key(clip, ek);
            }
            if (in.enter) clip.save_name_focus = false;
        } else if (typing && ui::book::team_line_has_keyboard(clip)) {
            // UI-TEAMNAME: the line's keys (the 0x5FAAF0 edit, as the box's).
            const bool hi_rung = page_space(fb.w, fb.h).hi;
            ui::book::team_line_type(bx_, in.text, hi_rung);
            if (in.backspace) ui::book::team_line_backspace(bx_);
            // U15 (UI-TEAMNAME-B): the caret keys 0x83 / 0x84 / 0x80 / 0x85;
            // U17: and 0x89 Delete (platform::Key::Delete).
            for (const platform::Key k : in.keys) {
                ui::book::EditKey ek{};
                if (ui::book::edit_key_from(k, ek)) ui::book::team_line_key(bx_, ek, hi_rung);
            }
            if (in.enter) clip.team_focus = false;
        } else if (typing) {
            ui::book::clipboard_type(bx_, in.text, page_space(fb.w, fb.h).hi);
            // The edit box's Backspace (0x5FAAF0 case 8).
            if (in.backspace) ui::book::clipboard_backspace(bx_);
            // Return gives the keyboard back (0x5FAAF0 L43-47).
            if (in.enter) ui::book::clipboard_return(bx_);
        }
        for (const ActionEvent& e : act.events()) {
            // The team / C-H-V-W keys belong to views 3/7/8/10
            // (0x593080's per-view switch) — not the vault.
            if (!(e.ctx & kCtxBookPage) || clip.saveload) continue;
            // The Clipboard's list keys (0x50E330). Nothing else in
            // the book takes PgUp / PgDn (B24 removed the recode's ledger paging).
            if (e.action == Action::BookListUp || e.action == Action::BookListDown ||
                e.action == Action::BookPrevPage || e.action == Action::BookNextPage) {
                const bool up = e.action == Action::BookListUp ||
                                e.action == Action::BookPrevPage;
                const bool page = e.action == Action::BookPrevPage ||
                                  e.action == Action::BookNextPage;
                if (clip.cb.open)
                    ui::book::clipboard_step(bx_, (up ? -1 : 1) * (page ? 11 : 1));
                continue;
            }
            // The search box has the keyboard (+11588, 0x593080's
            // dword_7B3B80 gate): typed keys are not hotkeys.
            const int slot =
                static_cast<int>(e.action) -
                static_cast<int>(Action::RosterSlot1);
            const bool team_key = slot >= 0 && slot < 8;
            if (typing && (team_key || e.action == Action::BookClipboard ||
                           e.action == Action::BookHoods ||
                           e.action == Action::BookVehicles ||
                           e.action == Action::BookArmoury))
                continue;
            // The team and C / H / V / W keys are the per-view
            // switch of 0x593080 on the left view (this+276; the byte array is
            // the DirectInput key state, 0x8FCC10 + scan code):
            //  - view 3 (gang) and view 10 (Resources): key n (DIK 2..9) ->
            //    709 + n while n is under the lieutenant count (+312) and is
            //    not the page's own pick (+316 / +15172); C (0x2E) -> 230;
            //    H (0x23) -> 739; V (0x2F) -> 740; W (0x11) -> 741;
            //  - views 7 and 8 (Accountant, Lawyer): C -> 230 and V -> 740;
            //  - every other view: none of them.
            // The id then goes to the page's own handler, the one a press on
            // that widget reaches: the chrome tail lays out each id only on the
            // pages whose handler has an arm for it.
            const BookLeft lv = clip.left_mode;
            const bool team_view =
                lv == BookLeft::Gang || lv == BookLeft::Resources;
            const bool card_view =
                lv == BookLeft::Accountant || lv == BookLeft::Lawyer;
            int id = 0;
            if (team_key) {
                if (team_view && slot < static_cast<int>(clip.roster.size()) &&
                    slot != clip.roster_sel)
                    id = kRosterId0 + slot;
            } else if (e.action == Action::BookClipboard) {
                if (team_view || card_view) id = kClipOpenId;
            } else if (e.action == Action::BookHoods) {
                if (team_view) id = kBmPoolId;
            } else if (e.action == Action::BookVehicles) {
                if (team_view || card_view) id = kBmVehId;
            } else if (e.action == Action::BookArmoury) {
                if (team_view) id = kBmWpnId;
            }
            if (id != 0) press_chrome(page_space(fb.w, fb.h), id);
        }
    }
}

bool BookScreen::press_chrome(const PageSpace& ps, int id) const {
    WidgetList wl;
    page_layout(chrome.tail(), ps, wl, -1.0f, -1.0f);
    for (const Widget& w : wl.widgets())
        if (w.id == id) {
            if (w.on_click) w.on_click();
            return true;
        }
    return false;
}

// ---- the drag machine (latch -> registrar -> drop).
// Runs every frame the book is up, BEFORE the click chain — the
// retail page tracks run inside the same frame pass that later
// clears the payload (0x62D850 @0x62DCF1). Order per frame:
// latch step (0x765550), registrars (0x5ED7A0 gate: latch on +
// no payload + page enabled), drop consumption on the release
// edge (0x62F830 — the ONE-frame window), then the frame-driver
// cancel: any payload still alive while LMB is up dies silently
// (no sound, no snap-back). The recode's clicks fire on the
// PRESS edge, so a completed drag cannot double-fire a widget —
// the retail click-consume maps onto "no release-click exists".
void BookScreen::input(FrameContext& frame, platform::InputFrame& in,
                       DragLatch& drag_latch, DragPayload& drag) {
    const core::World& world = bx_.app.world;
    BookState& clip = bx_.st;
    BookConfirm& book_confirm = bx_.confirm;
    UiCues& ui_cues = bx_.cues;
    const present::Framebuffer& fb = frame.fb;
    drag_latch.step(in.lmb_down, in.mouse_x, in.mouse_y);
    // UI-TEAMNAME: commit on a switch / leave; U17: the refill is cut to the
    // rung's capacity (0x5FB5F0).
    ui::book::team_line_sync(bx_, page_space(fb.w, fb.h).hi);
    ui::book::pay_clip_sync(bx_);    // UI-PAYCLIP (U11.3): likewise
    // (8): the armed area pick's band (0x754E30 L548-597).
    if (clip.open && !clip.news && !clip.saveload && !book_confirm.active &&
        map.band_step(page_space(fb.w, fb.h), drag_latch.press_x(),
                      drag_latch.press_y(), in.mouse_x, in.mouse_y,
                      drag_latch.latched(), drag_latch.released(), in.lmb_down))
        in.clicked = false;
    if (!clip.open || clip.news || clip.saveload ||
        book_confirm.active) {
        // Sources live on the regular book spread only (the retail
        // this+0xC page-enabled gate); page teardown loses the
        // payload exactly like the retail mode switch.
        drag.clear();
    } else {
        const PageSpace dps = page_space(fb.w, fb.h);
        const float dmx = in.mouse_x, dmy = in.mouse_y;
        const ui::PageProbe dover{dps, dmx, dmy};
        // Watch-window opener: a PLAIN CLICK on the card
        // photo (press+release on the pane with no drag) opens
        // the member's watch window — the retail photo widgets
        // 218/219 (0x5ED7A0) double as the drag registrar and
        // the watch opener; the window lives on the WORLD layer
        // and appears when the book closes (the retail layer-1
        // model: world panels persist under the book).
        if (drag_latch.released() && !drag.active() &&
            clip.left_mode == BookLeft::Gang && !clip.roster.empty()) {
            const float pxp = drag_latch.press_x(),
                        pyp = drag_latch.press_y();
            const ui::PageProbe pover{dps, pxp, pyp};
            if (pover(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS) &&
                dover(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS)) {
                const std::size_t sel_e = clip.roster
                    [static_cast<std::size_t>(std::clamp(
                        clip.roster_sel, 0,
                        static_cast<int>(clip.roster.size()) -
                            1))];
                if (hooks_.open_watch) hooks_.open_watch(frame, sel_e);
            }
        }
        const auto& all_d = world.entities().all();
        // Registrars — the four live sources (§1.2) mapped onto the
        // recode's book surfaces:
        //   gang page selected portrait (221,70,64x64) = retail
        //     widgets 218/219 (payload 2 lieutenant / 3 member by
        //     the selectee's rank; the tag-31 boss never drags —
        //     retail's 218 is the TAB lieutenant, not the boss);
        //   personnel-page row portraits = the retail hoods-page
        //     pool slots (payload 1 for tag-29 pool hoods; a tag-28
        //     row arms payload 2 so the demote verbs reach it);
        //   hire-page row portraits = the retail hire-market rows
        //     (payload 6, pool_row).
        if (drag_latch.latched() && !drag.active()) {
            // Portrait berth mirrors the draw pass (W-B: the
            // card plate's photo pane — one constant rect, clear
            // of the category column).
            if (clip.left_mode == BookLeft::Gang &&
                !clip.roster.empty() &&
                dover(ui::kCardPortX, ui::kCardPortY,
                      ui::kCardPortS, ui::kCardPortS)) {
                const std::size_t sel_e =
                    clip.roster[static_cast<std::size_t>(std::clamp(
                        clip.roster_sel, 0,
                        static_cast<int>(clip.roster.size()) - 1))];
                const std::uint8_t tag = all_d[sel_e].raw_tag;
                if (tag == 28 || tag == 29) {
                    drag.code = tag == 28 ? ui::kDragLieutenant
                                          : ui::kDragMember;
                    drag.person = sel_e;
                    drag.ghost_frame = 0;
                    drag.ghost_seed = all_d[sel_e].id + 1;
                    std::printf("[drag] payload %d armed "
                                "(entity %zu)\n", drag.code, sel_e);
                }
            }
            if (!drag.active() &&
                (clip.right_mode == BookRight::Hoods ||
                 clip.right_mode == BookRight::Personnel)) {
                // Right 6 = the market (source 6), right 5 =
                // the hoods pool (source 1, 0x418170).
                const bool hire_page =
                    clip.right_mode == BookRight::Personnel;
                const int scroll = hire_page ? clip.hire_scroll
                                             : clip.pers_scroll;
                // The page's own rows (HOODS sorted by the
                // key, PERSONNEL by the type tab) under the slot
                // portraits (+18, 64x64 at y 44 + 69k).
                const std::vector<std::size_t> rows_d =
                    ui::book::hire_page_rows(clip, world);
                const int total = static_cast<int>(rows_d.size());
                for (int row = 0; row < 4; ++row) {
                    const int i = scroll + row;
                    if (i >= total) break;
                    const ui::WidgetRect pr =
                        ui::book::hp_portrait_widget(dps, row);
                    if (!ui::point_in_rect(dmx, dmy, pr.x, pr.y,
                                           pr.w, pr.h))
                        continue;
                    if (hire_page) {
                        const int pi = static_cast<int>(
                            rows_d[static_cast<std::size_t>(i)]);
                        drag.code = ui::kDragHireRow;
                        drag.pool_row = pi;
                        drag.ghost_frame = 0;
                        drag.ghost_seed =   // A listed person
                            all_d[static_cast<std::size_t>(pi)].id + 1;
                    } else {
                        const std::size_t ei =
                            rows_d[static_cast<std::size_t>(i)];
                        drag.code = ui::kDragPoolHood;
                        drag.person = ei;
                        drag.ghost_frame = 0;
                        drag.ghost_seed = all_d[ei].id + 1;
                    }
                    std::printf("[drag] payload %d armed (row %d)\n",
                                drag.code, i);
                    break;
                }
            }
            // The Resources row icons (0x5ED2E0, payload
            // codes 7..33; the left / right page tracks 0x5E9FD0 /
            // 0x5EAB70).
            if (!drag.active() &&
                clip.right_mode == BookRight::Resources) {
                const int rc = resources.drag_source(
                    dps, dmx, dmy);
                if (rc != 0) {
                    drag.code = rc;
                    drag.ghost_frame = 0;
                    drag.ghost_seed = 0;
                    std::printf("[drag] payload %d armed "
                                "(resources)\n", rc);
                }
            }
        }
        // Drop consumption — the one-frame window (§1.1). Zones
        // (§1.3) mapped onto the recode spread: the roster-tab
        // strip (the 8 lieutenant tabs 709-716), the spine plate
        // 739 (the drawn spine + bookmark column), the gang page's
        // team band (the squad-plate body under the portrait), and
        // the hoods/personnel page itself (payloads 2/3 below the
        // title = the demote drop, §1.3's extra zone). Anything
        // else = silent cancel.
        if (drag_latch.released() && drag.active()) {
            const bool left_gang = clip.left_mode == BookLeft::Gang;
            const bool on_tabs =
                left_gang && dover(16, 47, 33, 52 * 8);
            const bool on_spine = dover(255, 285, 38, 150);
            // §1.3's extra zone is the HOODS page (0x5E7990
            // @0x5E7A43/0x5E7A78): mouse x past the common
            // record +238 (640 x 324 / 800 x 410) — no y bound
            // (§1.4 corrects).
            const bool on_pers =
                clip.right_mode == BookRight::Hoods &&
                dmx > static_cast<float>(
                          dps.BX(ui::book::kBHoodsDemoteX));
            const bool on_band = left_gang && !on_tabs &&
                                 !on_spine &&
                                 dover(49, 265, 251, 193);
            const int hgi_d = human_gang_idx(world);
            const int lieuts =
                hgi_d < 0 ? 0
                          : ui::lieutenant_count(all_d, hgi_d);
            bool consumed_drop = true;
            switch (drag.code) {
                case ui::kDragPoolHood:
                    if (on_tabs)
                        verbs.drag_promote_member(drag.person);
                    else if (on_band)
                        verbs.drag_assign_to_team(drag.person);
                    else
                        consumed_drop = false;
                    break;
                case ui::kDragLieutenant:
                    if (on_spine || on_pers)
                        verbs.drag_demote_lieutenant(drag.person);
                    else
                        consumed_drop = false;
                    break;
                case ui::kDragMember:
                    if (on_tabs)
                        verbs.drag_promote_member(drag.person);
                    else if (on_spine || on_pers)
                        verbs.drag_demote_member(drag.person);
                    else
                        consumed_drop = false;
                    break;
                case ui::kDragHireRow:
                    if (on_tabs || (on_band && lieuts == 0))
                        // §1.3 special: with NO lieutenant the
                        // hire-as-lieutenant verb fires anywhere
                        // in the band.
                        verbs.drag_hire_as_lieutenant(drag.pool_row);
                    else if (on_band)
                        verbs.drag_hire_as_member(drag.pool_row);
                    else if (on_spine)
                        verbs.drag_hire_to_pool(drag.pool_row);
                    else
                        consumed_drop = false;
                    break;
                default:
                    // The Resources drop decoder.
                    consumed_drop =
                        ui::book::is_res_drag(drag.code) &&
                        clip.right_mode == BookRight::Resources &&
                        resources.drop(drag.code, dps,
                                                   dmx, dmy);
                    break;
            }
            if (!consumed_drop)
                std::printf("[drag] payload %d cancelled "
                            "(silent)\n", drag.code);
        }
    }
    // Frame-driver cancel (0x62DCF1): consumers had their one frame.
    if (!in.lmb_down) drag.clear();

    // Clipboard input: consumes all pointer input while open.
    if (clip.open && in.clicked) {
        // The book's click chain (game/ui/book/book_screen —
        // confirm, help, the paper / vault, the tab strips, the
        // pages, the chrome tail, the map).
        click(frame, in.click_x, in.click_y);
        // UX9-01: the book had this click — spend it for the rest
        // of the frame. The world click chain below guards on
        // !clip.open, which correctly walls off every click while
        // the book STAYS open but re-admits the SAME press when a
        // handler closes the book mid-frame (begin-week gate, the
        // auto paper's dismiss-to-city): the release then fell
        // through to the world inspect and popped a "Nothing of
        // interest here." chip as the week's first frame. The
        // block's contract is "consumes all pointer input while
        // open" — enforce it at the exit.
        in.clicked = false;
    }
    // The Game Options view's per-frame service (the
    // knob drag while LMB holds, the Quit lits, the CD panel's
    // tail, the Test.wav stream following its lit byte — closed
    // once the view or the book is left).
    saveload.track(page_space(fb.w, fb.h), in.mouse_x,
                               in.mouse_y, in.lmb_down);
    // The gang page's right-click verbs (game/ui/book/
    // gang_page): the card's PAY slot -$5, then the
    // MEN spinner's decrement ("right click to decrease").
    if (clip.open && in.right_clicked) {
        const PageSpace cps = page_space(fb.w, fb.h);
        if (gang.right_click(cps, in.click_x, in.click_y))
            in.right_clicked = false;
    }
    // Right-click TAP backs the targeting out one stage
    // (staged pick -> re-pick, armed order -> cancel) — the Esc
    // ladder's pointer twin, so back-out is consistent at every
    // stage of the two-stage pick. TAP only: the press latches,
    // motion past 6 px marks a DRAG (the RMB drag-pan while armed
    // is the wave's headline fix — it must never disarm), a still
    // release fires. The PAY/MEN spinners above consumed their
    // right-clicks already; sub-page/confirm states stay inert.
    if (clip.open && in.right_clicked && !clip.saveload &&
        !clip.news && !book_confirm.active &&
        clip.order_pending >= 0) {
        book_rmb_latch = true;
        book_rmb_moved = false;
        book_rmb_x = in.mouse_x;
        book_rmb_y = in.mouse_y;
    }
    if (book_rmb_latch) {
        if (std::abs(in.mouse_x - book_rmb_x) +
                std::abs(in.mouse_y - book_rmb_y) >
            6.0f)
            book_rmb_moved = true;
        if (!in.rmb_down && !in.right_clicked) {
            const bool fire = !book_rmb_moved && clip.open &&
                              !clip.saveload && !clip.news &&
                              !book_confirm.active &&
                              clip.order_pending >= 0;
            book_rmb_latch = false;
            if (fire) {
                if (ui::book_backout_step(
                        true, clip.target_staged) == 2) {
                    clip.target_staged = false;
                    clip.target_victim = SIZE_MAX;
                    clip.map_dirty = true;
                    clip.order_status =
                        "Pick a target on the map.";
                } else {
                    ui::book::drop_job_card(clip);
                    clip.target_victim = SIZE_MAX;
                    clip.map_dirty = true;
                    clip.order_status = "Order cancelled.";
                }
                ui_cues.play(ui::UiCue::Click);
            }
        }
    }
}

void BookScreen::spine_hover_step(const FrameContext& frame,
                                  const platform::InputFrame& in, double dt,
                                  BizHover& spine_hover) const {
    const BookState& clip = bx_.st;
    const present::Framebuffer& fb = frame.fb;
    // U13 (U8-TIP): the book's clock for the tooltip (0x42B600 reads GetTickCount).
    if (dt > 0.0) bx_.st.clock_ms += static_cast<std::uint32_t>(dt * 1000.0 + 0.5);
    int shov = 0;
    if (clip.open && !clip.news && !clip.saveload &&
        clip.left_mode == BookLeft::Gang) {
        const PageSpace sps = page_space(fb.w, fb.h);
        for (int i = 0;
             i < static_cast<int>(clip.roster.size()); ++i) {
            if (in.mouse_x >= sps.X(16) &&
                in.mouse_x < sps.X(16 + 33) &&
                in.mouse_y >= sps.Y(47 + 52 * i) &&
                in.mouse_y < sps.Y(47 + 52 * i + 52)) {
                shov = 1 + i;
                break;
            }
        }
    }
    if (shov == spine_hover.id) {
        if (shov != 0) spine_hover.t += dt;
    } else {
        spine_hover.id = shov;
        spine_hover.t = 0.0;
    }
}

void BookScreen::begin_draw(FrameContext& /*frame*/,
                            const platform::InputFrame& in) {
    BookState& clip = bx_.st;
    clip.lmb = in.lmb_down;   // pressed-face state (verb strip)
    set_pointer(in.mouse_x, in.mouse_y);
}

}  // namespace goc::game::ui::book
