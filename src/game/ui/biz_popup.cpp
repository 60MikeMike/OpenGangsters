#include "game/ui/biz_popup.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/ui/book_tables.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"

namespace goc::game::ui {

using assets::Rgba;

BizPopupWindow::BizPopupWindow(const AppContext& app, const WorldQueries& wq,
                               UiCues& cues, PortraitFn portrait,
                               const std::vector<std::size_t>& roster,
                               const int& roster_sel)
    : app_(app), wq_(wq), cues_(cues), portrait_(std::move(portrait)),
      roster_(roster), roster_sel_(roster_sel) {
    row_h_ = app_.assets.ui_font ? app_.assets.ui_font->line_height(1) : 16;
}

namespace {

const SprFont* font_ptr(const AppAssets& a) {
    return a.ui_font ? &*a.ui_font : nullptr;
}

// Widget 100 is retail's Commence / Cease Trading. The populate 0x6B10A0 sets its
// state byte +288: 2 (disabled) under works (vt+0xC8 != 0), else `(flags & 0x100) != 0`
// (vt+0x88: 1 = trading, the latched face).
int trading_slot_state(const core::Cell* cell) {
    if (!cell) return 2;
    if (cell->works_state != 0) return 2;
    return (cell->order_flags & 0x100) != 0 ? 1 : 0;
}

}  // namespace

BizLayout BizPopupWindow::layout_for(const Selection& s,
                                     const core::Cell* cell) const {
    BizLayout L;
    // / v0.13.49 correction: the FULL action strip (style 7 + mode 1)
    // belongs to OWNERSHIP (+0x150, the strip gate @006B14D7) — not
    // knownness. Not ours -> retail mode 6 + slot style 0: a plain view
    // with no strip/triplet.
    L.strip = s.info.is_business && cell != nullptr && wq_.biz_ours(cell);
    // Photo for the building family (populate's full path sets the photo
    // flag; the 8/10/12 one-liners and the recode's road/lot cards never
    // had one).
    L.photo = s.info.is_business || s.info.type == 2 || s.info.type == 4 ||
              s.info.type == 6 || s.info.type == 7;
    L.content_y = L.strip ? kBizStripH : 0;
    L.header_x = L.photo ? 70 : 4;
    L.body_y = L.content_y + (L.photo ? 68 : 22);
    L.body_rows = static_cast<int>(
        wq_.biz_body_lines(s.info, cell, font_ptr(app_.assets), kBizW - 8)
            .size());
    int bottom = L.body_y + L.body_rows * row_h_;
    if (state.mode == 4 && L.strip) {
        L.cluster_y = bottom + 4;
        bottom = L.cluster_y + kBizClusterH;
    }
    // The confirm pages (modes 2/3/5) berth their question +
    // Yes/No pair in the same cluster band the wage page uses.
    if ((state.mode == 2 || state.mode == 3 || state.mode == 5) && L.strip) {
        L.cluster_y = bottom + 4;
        bottom = L.cluster_y + kBizConfirmH;
    }
    L.ch = std::max(kBizH, bottom + (row_h_ + 4) + 2);
    return L;
}

void BizPopupWindow::draw(FrameContext& fc) {
    const Selection& s = fc.sel;
    if (!s.active) return;
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    const AppAssets& A = app_.assets;
    const auto& ui_font = A.ui_font;
    const auto& winicons_bank = A.winicons_bank;
    const auto& bizwin_bank = A.bizwin_bank;
    const int kBizRowH = row_h_;
    const int kBizStatusH = row_h_ + 4;
    // Resolve the master cell for every selection (the knownness gates cover
    // the type-2/4 building family too, not just businesses).
    const core::Cell* cell = wq_.biz_cell(s.fc, s.fr);
    const BizLayout L = layout_for(s, cell);
    // Intel gate for this popup (title/owner/star surfaces).
    const bool gate_family =
        s.info.is_business || s.info.type == 2 || s.info.type == 4;
    const bool intel = !gate_family || wq_.biz_known(cell);
    const int ch = L.ch;
    if (state.x < 0) { state.x = 12.0f; state.y = 58.0f; }   // seed (4,47)
    state.x = std::clamp(
        state.x, 0.0f,
        std::max(0.0f, static_cast<float>(out.w - (kBizW + 8) * S)));
    state.y = std::clamp(
        state.y, 34.0f,
        std::max(34.0f, static_cast<float>(out.h - (ch + 25) * S)));
    const int x = static_cast<int>(state.x), y = static_cast<int>(state.y);
    // Title picks (0x6B3C90): entity name; type 12 -> "An alley"; municipal
    // buildings keep their civic label. Business/building types print
    // aUnknown until scouted (the vt+0x90 gate).
    const std::string title =
        !intel                      ? "Unknown"
        : !s.info.kind_name.empty() ? s.info.kind_name
        : s.info.is_business        ? "Business"
        : s.info.type == 8          ? "Municipal Building"
        : (s.info.type == 12 || s.info.type == 13) ? "An alley"
                                                   : "City ground";
    draw_chrome_window(out, A, S, x, y, kBizW, ch, title);
    const int cx0 = x + 4 * S, cy0 = y + 21 * S;
    const int human = human_gang_idx(app_.world);
    const bool racket_ours = cell && human >= 0 && cell->racket_gang == human;
    const BizActionGates ga =
        L.strip ? wq_.biz_action_gates(s.fc, s.fr) : BizActionGates{};
    const Rgba ink{10, 10, 10, 255};
    if (L.strip) {
        // ---- icon strip style 7 (§2 step 9 / §8.7): WindowIcons fr 6
        // (four 24px slots: Commence / Cease Trading 'd', collect 'e', shut 'f',
        // sell 'g') + fr 8 filler tiles to the client width. Per-slot state
        // overlays (§8.3): 1 latched -> fr 64-67, 2 disabled -> fr 68-71
        // plates. Shut/sell went LIVE under the shared disposal
        // gate; their confirm mode latches the face.
        const int slot_states[4] = {
            trading_slot_state(cell),     // 100 Commence / Cease Trading (0x6B10A0)
            racket_ours ? 0 : 2,          // 101 collect the racket
            !ga.shut_ok        ? 2
            : state.mode == 2  ? 1
                               : 0,       // 102 shut down
            !ga.sell_ok        ? 2
            : state.mode == 3  ? 1
                               : 0};      // 103 sell
        const bool wi_ok = winicons_bank && winicons_bank->size() > 71;
        if (wi_ok) {
            const goc::assets::Sprite& strip = (*winicons_bank)[6];
            if (strip.w > 0)
                draw_sprite_scaled(out, strip, cx0, cy0, strip.w * S,
                                   strip.h * S);
            const goc::assets::Sprite& fill = (*winicons_bank)[8];
            if (fill.w > 0)
                for (int fx = 96; fx < kBizW; fx += 32)
                    draw_sprite_scaled(out, fill, cx0 + fx * S, cy0,
                                       fill.w * S, fill.h * S);
            for (int i = 0; i < 4; ++i) {
                if (slot_states[i] == 0) continue;
                const std::size_t fr = static_cast<std::size_t>(
                    (slot_states[i] == 1 ? 64 : 68) + i);
                const goc::assets::Sprite& ov = (*winicons_bank)[fr];
                if (ov.w > 0)
                    draw_sprite_scaled(out, ov, cx0 + 24 * i * S, cy0,
                                       ov.w * S, ov.h * S);
            }
        } else {
            // Asset-less fallback: plain labelled chips, same slots.
            static const char* kFall[4] = {"P", "C", "SH", "$"};
            for (int i = 0; i < 4; ++i) {
                const int bx2 = cx0 + 24 * i * S;
                fill_rect(out, bx2, cy0, 24 * S, kBizStripH * S,
                          slot_states[i] == 2 ? Rgba{176, 170, 156, 255}
                                              : Rgba{206, 196, 174, 255});
                outline_rect(out, bx2, cy0, 24 * S, kBizStripH * S, 1,
                             Rgba{60, 50, 30, 255});
                if (ui_font)
                    ui_font->draw_centred(
                        out, bx2 + 12 * S,
                        cy0 + (kBizStripH * S - ui_font->line_height(1)) / 2,
                        kFall[i], ink, 1);
            }
        }
    }
    const int cyc = cy0 + L.content_y * S;   // content origin (below strip)
    // UX8-07 (adjudicated): the retail plate is TWO-ARM (0x6B09B0 steps
    // 3-4). Step 3: when the panel holds an occupier PORTRAIT (+0x114,
    // created by 0x6B4BC0 from the in-game Heads.dat manager 7C0018 when
    // "selectable" +0x170 — the KNOWN-branch of build_text) it draws the
    // occupier's 64x64 composed head at the client origin. Step 4: else
    // every building-family target (+0x1C0, set by populate BEFORE the
    // knownness branch) draws the ONE placeholder photo fr 9 —
    // BuildingWindow.spr carries no other photo and no per-venue-kind bank
    // exists anywhere in the retail assets, so the constant "butchers"
    // plate under Unknown titles IS the retail model (not an intel leak,
    // and no blank plate either). The known occupied venue shows its
    // runner's face (the same composed head the book shows for that
    // person). Identity rider (ledger2 row 7 consumer): the FACE is
    // person identity — the portrait additionally needs the runner
    // IDENTITY-KNOWN to the human (person +0x84 bits), not just
    // the cell bit; a known building run by an unscouted rival keeps the
    // fr9 placeholder (the retail 0x6B4BC0 "selectable" branch).
    const core::Entity* occupier = nullptr;
    if (L.photo && intel && cell && cell->runner_entity != 0) {
        const auto& all_e = app_.world.entities().all();
        const std::size_t ri =
            static_cast<std::size_t>(cell->runner_entity - 1);
        if (ri < all_e.size()) {
            const core::Entity& re = all_e[ri];
            // 0x6B4BC0 @0x6B4C2E / @0x6B4C33 tests the class byte 1Ah-1Fh: accountants
            // and lawyers (26 / 27) and the command (30) show their face too
            // (CLASS30-READERS group B).
            if (re.kind == core::EntityKind::Person && re.alive && re.raw_tag >= 26 &&
                re.raw_tag <= 31 && re.identity_known_to(human))
                occupier = &re;
        }
    }
    const assets::Sprite* occ_head =
        occupier ? portrait_(occupier->id + 1) : nullptr;
    if (L.photo && occ_head) {
        draw_sprite_scaled(out, *occ_head, cx0, cyc, 64 * S, 64 * S);
    } else if (L.photo && bizwin_bank && bizwin_bank->size() > 9) {
        const goc::assets::Sprite& ph = (*bizwin_bank)[9];
        if (ph.w > 0)
            draw_sprite_scaled(out, ph, cx0, cyc, ph.w * S, ph.h * S);
    }
    // The original draws the occupier's star rating beside the photo
    // when the target is "selectable" (portrait + +0x170 set, window spec
    // §8.3 step 3): full stars = BuildingWindow fr10 at (client+70+16i,
    // +35), half star fr11 appended. The value +0x1A8 is in half-star units
    // from the populate table [1,2,2,3,3,4,4,5,6,7,8,8,8,9,10,10]
    // [avg(fire,drive)>>2] for the person sub-kinds 28/29/31 (0x6B10A0).
    // Skill bytes are authored 0..63 (the 0x627A20 runner
    // formula divides the two-skill sum by 126), so >>2 is the retail
    // banding; the recode's citygen/hire rolls run hotter and clamp at the
    // top band. Driving is not modelled — stealth (its skill-list
    // neighbour) stands in. Occupier = the cell's runner person.
    if (L.photo && intel && cell && cell->runner_entity != 0 && bizwin_bank &&
        bizwin_bank->size() > 11) {
        const auto& all_e = app_.world.entities().all();
        const std::size_t ri =
            static_cast<std::size_t>(cell->runner_entity - 1);
        if (ri < all_e.size()) {
            const core::Entity& re = all_e[ri];
            // Star rating = the occupier's skills — identity intel, gated
            // with the portrait (the same step-3 branch).
            // CLASS30-READERS: 0x6B10A0 @0x6B15F0-@0x6B15FE rates classes 28-29 or 31;
            // the gang's command (class 30, the recode's raw_tag-31 boss) gets none.
            const bool command = re.gang >= 0 && re.gang < 4 &&
                                 app_.world.designated_boss_index1(
                                     static_cast<std::size_t>(re.gang)) == ri + 1;
            if (re.kind == core::EntityKind::Person && re.alive && !command &&
                (re.raw_tag == 28 || re.raw_tag == 29 || re.raw_tag == 31) &&
                re.identity_known_to(human)) {
                static const int kHalfStars[16] = {1, 2, 2, 3, 3, 4, 4, 5,
                                                   6, 7, 8, 8, 8, 9, 10, 10};
                const int band = std::clamp(
                    ((re.firearms + re.stealth) / 2) >> 2, 0, 15);
                const int hs = kHalfStars[band];
                const goc::assets::Sprite& fst = (*bizwin_bank)[10];
                const goc::assets::Sprite& hst = (*bizwin_bank)[11];
                int stx = cx0 + 70 * S;
                const int sty = cyc + 35 * S;
                for (int i = 0; i < hs / 2; ++i) {
                    if (fst.w > 0)
                        draw_sprite_scaled(out, fst, stx, sty, fst.w * S,
                                           fst.h * S);
                    stx += 16 * S;
                }
                if (hs % 2 == 1 && hst.w > 0)
                    draw_sprite_scaled(out, hst, stx, sty, hst.w * S,
                                       hst.h * S);
            }
        }
    }
    if (L.strip) {
        // ---- 26x25 triplet (408 sack / 409 raid / 410 rate) at the §8.3
        // rects; frame groups 0-2 / 3-5 / 6-8 = normal/pressed/disabled
        // (§8.8).
        const bool raid_live =
            human >= 0 &&
            ((cell->runner_gang >= 0 && cell->runner_gang != human) ||
             (cell->racket_gang >= 0 && cell->racket_gang != human));
        const bool wage_live = ga.manager != SIZE_MAX;
        const int frames[3] = {!ga.sack_ok       ? 2
                               : state.mode == 5 ? 1
                                                 : 0,      // 408 sack
                               raid_live ? 3 : 5,          // raid
                               !wage_live        ? 8
                               : state.mode == 4 ? 7
                                                 : 6};     // wage page
        for (int i = 0; i < 3; ++i) {
            if (bizwin_bank &&
                static_cast<std::size_t>(frames[i]) < bizwin_bank->size()) {
                const goc::assets::Sprite& bf =
                    (*bizwin_bank)[static_cast<std::size_t>(frames[i])];
                if (bf.w > 0)
                    draw_sprite_scaled(out, bf, cx0 + kBizBtnX[i] * S,
                                       cyc + kBizBtnY * S, bf.w * S,
                                       bf.h * S);
            }
        }
    }
    if (ui_font) {
        // Header (owner line) right of the photo, wrapped, max 2 rows —
        // clear of the button row at content y 49. The owner name is
        // intel — the chip/name gate applies.
        if (!s.info.owner_text.empty() && intel) {
            const int hw = kBizW - L.header_x - 6;
            std::vector<std::string> hl = wrap_text(
                font_ptr(A), "Owner: " + s.info.owner_text, hw);
            if (hl.size() > 2) hl.resize(2);
            int hy = cyc + 2 * S;
            for (const std::string& l : hl) {
                ui_font->draw(out, cx0 + L.header_x * S, hy, l, ink, S);
                hy += kBizRowH * S;
            }
        }
        // Body rows: one string per row slot, clamped above the foot.
        const int max_y = cy0 + (ch - kBizStatusH - kBizRowH) * S;
        int ty = cy0 + L.body_y * S;
        for (const BizLine& l :
             wq_.biz_body_lines(s.info, cell, font_ptr(A), kBizW - 8)) {
            if (ty > max_y) break;
            ui_font->draw(out, cx0 + 4 * S, ty, l.text, l.col, S);
            ty += kBizRowH * S;
        }
        // Status feedback: its own reserved slot at the panel foot.
        if (!state.status.empty())
            ui_font->draw(out, cx0 + 4 * S, cy0 + (ch - kBizStatusH) * S,
                          state.status, Rgba{158, 23, 29, 255}, S);
    }
    // ---- manager-wage page (mode 4, §8.5 widgets 199/200; -1:
    // retail draws the mgmt slider template + two spinner arrows over
    // BizPanel+0x1C8, clamp $1..999, committed to the occupier's wage).
    // No heading (the retail page is a bare slider cluster; its
    // opener's tooltip 421 reads "Hood Pay").
    if (state.mode == 4 && L.cluster_y > 0 && ui_font) {
        const int ry = cy0 + L.cluster_y * S;
        fill_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S, kBizClusterH * S,
                  Rgba{222, 212, 190, 255});
        outline_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S,
                     kBizClusterH * S, 1, Rgba{60, 50, 30, 255});
        // Spinner pair (199 down / 200 up) + the staged wage.
        const auto spin = [&](int bx2, const char* t) {
            fill_rect(out, bx2, ry + 18 * S, 18 * S, 18 * S,
                      Rgba{206, 196, 174, 255});
            outline_rect(out, bx2, ry + 18 * S, 18 * S, 18 * S, 1,
                         Rgba{60, 50, 30, 255});
            ui_font->draw_centred(out, bx2 + 9 * S, ry + 18 * S + 4 * S, t,
                                  ink, S);
        };
        spin(cx0 + 8 * S, "-");
        spin(cx0 + 74 * S, "+");
        char lv[48];
        std::snprintf(lv, sizeof(lv), "$%d", state.wage);
        ui_font->draw_centred(out, cx0 + 50 * S, ry + 22 * S, lv, ink, S);
        ui_font->draw(out, cx0 + 100 * S, ry + 22 * S, "a week", ink, S);
    }
    // ---- confirm pages (modes 2/3/5 — the retail in-panel confirm with
    // Yes 411 / No 412; question strings from the body builder 0x6B1840:
    // "Do you really want to shut down this business?" / "...sell for
    // $N?" / '...sack "Nick" Surname?').
    if ((state.mode == 2 || state.mode == 3 || state.mode == 5) &&
        L.cluster_y > 0 && ui_font) {
        const int ry = cy0 + L.cluster_y * S;
        fill_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S, kBizConfirmH * S,
                  Rgba{222, 212, 190, 255});
        outline_rect(out, cx0 + 2 * S, ry, (kBizW - 8) * S,
                     kBizConfirmH * S, 1, Rgba{60, 50, 30, 255});
        std::vector<std::string> ql =
            wrap_text(font_ptr(A), state.confirm_text, kBizW - 20);
        if (ql.size() > 2) ql.resize(2);
        int qy = ry + 3 * S;
        for (const std::string& q : ql) {
            ui_font->draw(out, cx0 + 8 * S, qy, q, ink, S);
            qy += kBizRowH * S;
        }
        const auto plate = [&](int bx2, const char* t) {
            fill_rect(out, bx2, ry + 38 * S, 48 * S, 18 * S,
                      Rgba{206, 196, 174, 255});
            outline_rect(out, bx2, ry + 38 * S, 48 * S, 18 * S, 1,
                         Rgba{60, 50, 30, 255});
            ui_font->draw_centred(out, bx2 + 24 * S, ry + 38 * S + 4 * S, t,
                                  ink, S);
        };
        plate(cx0 + 36 * S, "YES");    // widget 411
        plate(cx0 + 132 * S, "NO");    // widget 412
    }
}

// W19-5: the retail 0x6B0CF0 buttons hit-test their frame masks (the
// 0x6A1420 sprite_mask_hit_test discipline the clock buttons already use),
// not their bounding rects; the group base frame (0/3/6) carries the same
// silhouette as its pressed/disabled variants. Falls back to the old rect
// when the bank is absent (asset-less boots).
bool BizPopupWindow::btn_mask_hit(int i, float mx, float my, int cx0,
                                  int cyc, int S) const {
    const auto& bizwin_bank = app_.assets.bizwin_bank;
    const float ox = static_cast<float>(cx0 + kBizBtnX[i] * S);
    const float oy = static_cast<float>(cyc + kBizBtnY * S);
    if (!bizwin_bank || bizwin_bank->size() < 9 ||
        (*bizwin_bank)[static_cast<std::size_t>(i) * 3].w <= 0)
        return point_in_rect(mx, my, ox, oy, 26 * S, 25 * S);
    const goc::assets::Sprite& bf =
        (*bizwin_bank)[static_cast<std::size_t>(i) * 3];
    const int gx = static_cast<int>(std::floor((mx - ox) / S));
    const int gy = static_cast<int>(std::floor((my - oy) / S));
    if (gx < 0 || gx >= bf.w || gy < 0 || gy >= bf.h) return false;
    return bf.pixels[static_cast<std::size_t>(gy) * bf.w + gx].a != 0;
}

// Widget under the cursor, mirroring the click path's rects: strip slots
// -> 100..103, triplet -> 408/409/410 (0 = none). The captions are the
// retail Tooltips.dat ids (3).
int BizPopupWindow::widget_at(const Selection& s, float mx, float my,
                              int S) const {
    if (!s.active || state.x < 0 || state.dragging) return 0;
    const core::Cell* cell =
        s.info.is_business ? wq_.biz_cell(s.fc, s.fr) : nullptr;
    const BizLayout L = layout_for(s, cell);
    if (!L.strip) return 0;
    const int cx0 = static_cast<int>(state.x) + 4 * S;
    const int cy0 = static_cast<int>(state.y) + 21 * S;
    const int cyc = cy0 + L.content_y * S;
    if (my >= cy0 && my < cy0 + kBizStripH * S && mx >= cx0 &&
        mx < cx0 + 96 * S) {
        // 0x6B0CF0 L23-34: strip slots gate on state != 2 before the
        // tooltip push — disabled plates stay caption-less. (The strip is
        // the style-7 24px slot run over a solid bar — positional
        // addressing IS the retail hit model for it.)
        const int slot = static_cast<int>(mx - cx0) / (24 * S);
        const int human = human_gang_idx(app_.world);
        const bool ours = cell && human >= 0 && cell->racket_gang == human;
        // Shutdown / Sell through the gates the draw, the cursor
        // and the click use (they were hard-wired disabled here, so their
        // captions 78 / 79 never armed).
        const BizActionGates ga = wq_.biz_action_gates(s.fc, s.fr);
        const int states[4] = {ours ? 1 : 0, ours ? 0 : 2, ga.shut_ok ? 0 : 2,
                               ga.sell_ok ? 0 : 2};
        return states[slot] == 2 ? 0 : 100 + slot;
    }
    // W19-5: triplet tooltips ride the PIXEL mask (L35-77: the tooltip
    // anchors before the state-2 -> code-11 downgrade).
    for (int i = 0; i < 3; ++i)
        if (btn_mask_hit(i, mx, my, cx0, cyc, S)) return 408 + i;
    return 0;
}

void BizPopupWindow::arm_hover(int widget, double dt) {
    if (widget == hover.id) {
        if (widget != 0) hover.t += dt;
    } else {
        hover.id = widget;
        hover.t = 0.0;
    }
}

// 400 ms hover arm, then the caption plate rides until the cursor leaves
// the widget (tooltip_request 0x42B4C0 behaviour).
void BizPopupWindow::draw_caption(FrameContext& fc) const {
    const AppAssets& A = app_.assets;
    if (hover.id == 0 || hover.t < 0.4 || A.tooltips.empty()) return;
    // W19-5 caption reconciliation vs the AUTHORED table: the old
    // widget-23 law (0x6B10A0) indexes into message-filter
    // captions ("Repair Business"/"All") — the shipped popup strip family
    // sits at rows 76-79 (Commence-Trading/Repair/Shutdown/Sell, widget-24).
    // Each recode button carries the authored caption for the ACTION it
    // performs: Commence / Cease Trading 76 (widget 100 is retail's
    // toggle) / Collect Protection 386 / Shutdown 78 / Sell Business 79; the triplet
    // = Sack Hood 419 / Raid 184 / Hood Pay 421 (test-pinned vs the file in
    // tests/test_helpdat.cpp).
    static const std::size_t kStripTips[4] = {76, 386, 78, 79};
    static const std::size_t kTripletTips[3] = {419, 184, 421};
    const std::size_t tip =
        hover.id >= 408
            ? kTripletTips[static_cast<std::size_t>(hover.id - 408)]
            : kStripTips[static_cast<std::size_t>(hover.id - 100)];
    if (tip >= A.tooltips.size() || A.tooltips[tip].empty()) return;
    const std::string& cap = A.tooltips[tip];
    present::Framebuffer& out = fc.fb;
    const Selection& s = fc.sel;
    const int S = fc.wnd_scale;
    const core::Cell* cell =
        s.info.is_business ? wq_.biz_cell(s.fc, s.fr) : nullptr;
    const BizLayout L = layout_for(s, cell);
    const int cx0 = static_cast<int>(state.x) + 4 * S;
    const int cy0 = static_cast<int>(state.y) + 21 * S;
    const int cyc = cy0 + L.content_y * S;
    // Anchor: strip plates sit under the strip band; triplet plates at the
    // original's (+x, +84) anchor below the button row.
    int ax, ay;
    if (hover.id >= 408) {
        ax = cx0 + kBizBtnX[hover.id - 408] * S;
        ay = cyc + 84 * S;
    } else {
        ax = cx0 + 24 * (hover.id - 100) * S;
        ay = cy0 + (kBizStripH + 1) * S;
    }
    const SprFont* cf =
        A.tip_font ? &*A.tip_font : (A.ui_font ? &*A.ui_font : nullptr);
    // hud_text draws the caption at the tooltip font's native size — the
    // plate hugs it (the chip's w=textW+6 h=lineH+6 discipline).
    const int tw =
        cf ? cf->text_width(cap, 1) : static_cast<int>(cap.size()) * 6;
    const int th = cf ? cf->line_height(1) : 10;
    const int w = tw + 12, h = th + 8;
    ax = std::clamp(ax, 0, std::max(0, out.w - w));
    ay = std::clamp(ay, 0, std::max(0, out.h - h));
    // The plan-view chip's plate style (palette 253/213/134, spec §3.3).
    const auto& pal = A.pal;
    const Rgba bg = (*pal)[253], rule = (*pal)[213], tink = (*pal)[134];
    fill_rect_alpha(out, ax, ay, w, h, bg, 245);
    outline_rect(out, ax, ay, w, h, 1, rule);
    hud_text(out, cf, ax + 6, ay + 4, 2, tink, cap);
}

void BizPopupWindow::issue(int kind, const Selection& s, const char* verb) {
    const std::size_t u = wq_.popup_unit(roster_, roster_sel_);
    const core::Cell* cc = wq_.biz_cell(s.fc, s.fr);
    if (u == SIZE_MAX || !cc) {
        state.status.clear();   // Retail refuses without text
        cues_.play(UiCue::Invalid);
        return;
    }
    core::Order o;
    o.kind = static_cast<core::OrderKind>(kind);
    o.dest_col = cc->fine_col;
    o.dest_row = cc->fine_row;
    // The one planning-vs-live routing (.1b): during the planning halt
    // the panel's order books into the week plan like the order book and
    // the armed click (the begin-week muster releases it).
    app_.cmd.issue_order({static_cast<std::uint32_t>(human_gang_slot(app_.world)),
                          static_cast<std::uint32_t>(u), o});
    state.status = std::string(verb) + " ordered.";
    cues_.play(UiCue::Click);
}

void BizPopupWindow::commit_wage(const Selection& s) {
    const std::size_t mi = wq_.biz_manager(s.fc, s.fr);
    if (mi == SIZE_MAX) return;
    const CmdResult r = app_.cmd.set_manager_wage(
        {static_cast<std::uint32_t>(mi), state.wage});
    state.status = "Wage set: " +
                   format_money(static_cast<long long>(r.amount)) + "/wk";
}

void BizPopupWindow::attach_owner(CellInfo& info, int fc, int fr) const {
    const std::size_t hg = human_gang_slot(app_.world);
    const core::World::OwnerInfo oi =
        app_.world.owner_at(fc, fr, static_cast<int>(hg));
    using Kind = core::World::OwnerInfo::Kind;
    switch (oi.kind) {
        case Kind::Gang:
            info.owner_text = oi.name + " (gang)";
            break;
        case Kind::City:
            info.owner_text = oi.name;
            break;
        case Kind::Civilian: {
            // Extortion-resistance mood ((hostility-fear+256)>>1).
            const char* mood = oi.resistance >= 160  ? " (defiant)"
                               : oi.resistance <= 96 ? " (cowed)"
                                                     : "";
            info.owner_text = oi.name + mood;
            break;
        }
        default:
            break;
    }
}

void BizPopupWindow::follow_drag(const platform::InputFrame& in) {
    if (!state.dragging) return;
    if (!in.lmb_down) {
        state.dragging = false;
    } else {
        state.x = static_cast<float>(
            static_cast<int>(in.mouse_x - state.drag_dx) & ~3);
        state.y = in.mouse_y - state.drag_dy;
    }
}

void BizPopupWindow::spin_repeat(const platform::InputFrame& in, double dt,
                                 const FrameContext& fc, bool book_open) {
    if (state.spin_dir == 0) return;
    const Selection& sel = fc.sel;
    bool held_on_arrow = false;
    if (in.lmb_down && !book_open && state.mode == 4 && sel.active &&
        state.x >= 0) {
        const int S = fc.wnd_scale;
        const core::Cell* cell =
            sel.info.is_business ? wq_.biz_cell(sel.fc, sel.fr) : nullptr;
        const BizLayout L = layout_for(sel, cell);
        if (L.cluster_y > 0) {
            const int cx0 = static_cast<int>(state.x) + 4 * S;
            const int ry = static_cast<int>(state.y) + 21 * S + L.cluster_y * S;
            const int bx2 = cx0 + (state.spin_dir < 0 ? 8 : 74) * S;
            held_on_arrow = in.mouse_x >= bx2 && in.mouse_x < bx2 + 18 * S &&
                            in.mouse_y >= ry + 18 * S &&
                            in.mouse_y < ry + 36 * S;
        }
    }
    if (!held_on_arrow) {
        state.spin_dir = 0;
        state.spin_hold = 0.0;
    } else {
        state.spin_hold += dt;
        if (state.spin_hold >= 0.3)
            state.wage = std::clamp(state.wage + state.spin_dir, 1, 999);
    }
}

// The popup hit-test (0x6B0CF0) reports DISABLED slots dead and
// the base mapper (0x735F80) turns dead/0 - and the strip's between-slot
// dead zone 11 - into deny 9; enabled widgets keep the arrow 8; the movable
// title shows the move arrows (402 -> 11). Slot/button liveness mirrors the
// click path and the draw-side state plates exactly.
int BizPopupWindow::hit(const FrameContext& fc, float mx3, float my3) const {
    const Selection& sel = fc.sel;
    if (!sel.active || state.x < 0) return -1;
    const int S = fc.wnd_scale;
    const core::Cell* cell =
        sel.info.is_business ? wq_.biz_cell(sel.fc, sel.fr) : nullptr;
    const BizLayout L = layout_for(sel, cell);
    const float ow = static_cast<float>((kBizW + 8) * S);
    const float oh = static_cast<float>((L.ch + 25) * S);
    if (!point_in_rect(mx3, my3, state.x, state.y, ow, oh)) return -1;
    const int h0 = chrome_hit(S, static_cast<int>(state.x),
                              static_cast<int>(state.y), mx3, my3);
    int want = h0 == 402 ? 11 : h0 == 400 ? 8 : 10;
    if (want == 10 && L.strip) {
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const int cyc = cy0 + L.content_y * S;
        const int human = human_gang_idx(app_.world);
        const bool ours = cell && human >= 0 && cell->racket_gang == human;
        if (my3 >= cy0 && my3 < cy0 + kBizStripH * S) {
            // Icon strip: 4 slots ('d'..'g' = 100-103), filler tiles beyond
            // = dead zone. Shut/sell follow the shared disposal
            // gate like their clicks.
            if (mx3 >= cx0 && mx3 < cx0 + 96 * S) {
                const int slot = static_cast<int>(mx3 - cx0) / (24 * S);
                const BizActionGates ga3 = wq_.biz_action_gates(sel.fc, sel.fr);
                const int states[4] = {trading_slot_state(cell), ours ? 0 : 2,
                                       ga3.shut_ok ? 0 : 2,
                                       ga3.sell_ok ? 0 : 2};
                want = states[slot] == 2 ? 9 : 8;
            } else {
                want = 9;
            }
        } else if (my3 >= cyc + kBizBtnY * S &&
                   my3 < cyc + (kBizBtnY + 25) * S) {
            // 26x25 triplet (408 sack / 409 raid / 410 rate): sack (wave-16
            // LIVE), raid and the wage page gate like their clicks. W19-5:
            // the cursor rides the PIXEL mask like the click (0x6A1420
            // discipline).
            const int hg = human_gang_idx(app_.world);
            const bool raid_live =
                hg >= 0 && cell &&
                ((cell->runner_gang >= 0 && cell->runner_gang != hg) ||
                 (cell->racket_gang >= 0 && cell->racket_gang != hg));
            const bool live3[3] = {
                wq_.biz_action_gates(sel.fc, sel.fr).sack_ok, raid_live,
                wq_.biz_manager(sel.fc, sel.fr) != SIZE_MAX};
            for (int i = 0; i < 3; ++i)
                if (btn_mask_hit(i, mx3, my3, cx0, cyc, S))
                    want = live3[i] ? 8 : 9;
        } else if (state.mode == 4 && L.cluster_y > 0) {
            // Manager-wage spinner pair (199/200).
            const int ry = cy0 + L.cluster_y * S;
            if (my3 >= ry + 18 * S && my3 < ry + 36 * S &&
                ((mx3 >= cx0 + 8 * S && mx3 < cx0 + 26 * S) ||
                 (mx3 >= cx0 + 74 * S && mx3 < cx0 + 92 * S)))
                want = 8;
        }
    }
    return want;
}

bool BizPopupWindow::click(FrameContext& fc, float click_x, float click_y) {
    Selection& sel = fc.sel;
    if (!sel.active || state.x < 0) return false;
    const int S = fc.wnd_scale;
    const core::Cell* cell =
        sel.info.is_business ? wq_.biz_cell(sel.fc, sel.fr) : nullptr;
    const BizLayout L = layout_for(sel, cell);
    const float ow = static_cast<float>((kBizW + 8) * S);
    const float oh = static_cast<float>((L.ch + 25) * S);
    if (!point_in_rect(click_x, click_y, state.x, state.y, ow, oh))
        return false;
    const int hit = chrome_hit(S, static_cast<int>(state.x),
                               static_cast<int>(state.y), click_x, click_y);
    if (hit == 400) {          // close box
        // Destroy commits a pending manager wage (§8.2 / 0x6B0700's
        // widget-410 commit); a live confirm page dies unanswered (retail
        // 400 closes).
        if (state.mode == 4) commit_wage(sel);
        state.mode = 1;
        state.status.clear();
        state.confirm_text.clear();
        sel.active = false;
        cues_.play(UiCue::Click);
    } else if (hit == 402) {   // title-bar drag
        state.dragging = true;
        state.drag_dx = click_x - state.x;
        state.drag_dy = click_y - state.y;
    } else if (L.strip &&
               (state.mode == 2 || state.mode == 3 || state.mode == 5)) {
        // Confirm page: while it is up only the Yes/No pair answers
        // (retail 411/412; every other widget waits, the roster-confirm
        // convention).
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const core::Cell* cc = wq_.biz_cell(sel.fc, sel.fr);
        if (L.cluster_y > 0 && cc) {
            const int ry = cy0 + L.cluster_y * S;
            const auto plate_hit = [&](int bx2) {
                return click_x >= bx2 && click_x < bx2 + 48 * S &&
                       click_y >= ry + 38 * S && click_y < ry + 56 * S;
            };
            const int human = human_gang_idx(app_.world);
            if (plate_hit(cx0 + 36 * S)) {   // YES (411)
                // The SELECTED cell: the commands resolve its master + the
                // shared deny lines.
                const CellGangCmd at{static_cast<std::uint32_t>(sel.fc),
                                     static_cast<std::uint32_t>(sel.fr),
                                     human};
                if (state.mode == 2) {
                    const CmdResult r = app_.cmd.book_shutdown(at);
                    state.status =
                        r.ok ? std::string("Shutdown agreed - closing this "
                                           "week.")
                             : r.reason;
                } else if (state.mode == 3) {
                    const CmdResult r = app_.cmd.book_sale(at);
                    if (r.ok) {
                        char line[64];
                        std::snprintf(line, sizeof(line),
                                      "Sale agreed: $%d at the week's end.",
                                      static_cast<int>(r.amount));
                        state.status = line;
                    } else {
                        state.status = r.reason;
                    }
                } else {
                    const CmdResult r = app_.cmd.sack_manager(at);
                    if (r.ok) {
                        state.status.clear();   // Retail prints nothing
                        std::printf("[popup] sacked entity %zu\n", r.entity);
                    } else {
                        state.status = r.reason;
                    }
                }
                state.mode = 1;
                state.confirm_text.clear();
                cues_.play(UiCue::Click);
            } else if (plate_hit(cx0 + 132 * S)) {   // NO
                state.mode = 1;
                state.confirm_text.clear();
                state.status.clear();
                cues_.play(UiCue::Click);
            }
        }
    } else if (L.strip) {
        // ---- client widgets: rects mirror the layout (the hit-boxes are
        // the drawn boxes). Disabled slots are dead zones like the
        // original's hit code 11.
        const int human = human_gang_idx(app_.world);
        const bool racket_ours = cell && human >= 0 && cell->racket_gang == human;
        const int cx0 = static_cast<int>(state.x) + 4 * S;
        const int cy0 = static_cast<int>(state.y) + 21 * S;
        const int cyc = cy0 + L.content_y * S;
        // Icon strip band: slot = (x - x0) / 24 (§5.1).
        const bool in_strip = click_y >= cy0 &&
                              click_y < cy0 + kBizStripH * S &&
                              click_x >= cx0 && click_x < cx0 + 96 * S;
        const int slot =
            in_strip ? static_cast<int>(click_x - cx0) / (24 * S) : -1;
        // 26x25 triplet row (408/409/410).
        const bool in_btns = click_y >= cyc + kBizBtnY * S &&
                             click_y < cyc + (kBizBtnY + 25) * S;
        // W19-5: triplet clicks land on the PIXEL mask (0x6A1420
        // discipline) — corner clicks between the rounded button faces fall
        // through like retail.
        const auto btn = [&](int bx2) {
            const int bi = bx2 >= kBizBtnX[2]   ? 2
                           : bx2 >= kBizBtnX[1] ? 1
                                                : 0;
            return in_btns && btn_mask_hit(bi, click_x, click_y, cx0, cyc, S);
        };
        if (slot == 0) {
            // 'd' widget 100: Commence / Cease Trading (0x6B3DE0 case 'd'). State 1 (trading)
            // -> 0x407112(x, y, 0); state 0 -> 0x407112(x, y, 1); state 2 (under works) is a
            // dead slot (0x6B0CF0) and does nothing.
            const int st = trading_slot_state(cell);
            if (st != 2) {
                app_.cmd.set_trading({cell->fine_col, cell->fine_row, st == 0});
                state.mode = 1;
                state.status.clear();   // Retail prints nothing
                cues_.play(UiCue::Click);
            } else {
                state.status.clear();
                cues_.play(UiCue::Invalid);
            }
        } else if (slot == 1) {
            // 'e' widget 101: collect the racket; disabled when the racket
            // is not ours. (wave-15): the disabled click DENIES audibly
            // with an in-panel reason — retail's model is the authored
            // greyed face + the deny cursor + a dead click (0x6B0CF0 id 11),
            // which the audit proved unlearnable; the deny line is the
            // recode teaching surface the deny-split precedent (UX10-01a)
            // established.
            if (racket_ours) {
                issue(0x07, sel, "Collection");
            } else {
                state.status.clear();   // Retail refuses without text
                cues_.play(UiCue::Invalid);
            }
        } else if (slot == 2 || slot == 3) {
            // 'f'/'g' shut/sell (wave-16 LIVE): the shared disposal gate
            // opens the retail confirm page (mode 2/3, 0x6B0CF0 L480-549);
            // every denied arm beeps + explains (surface).
            const BizActionGates ga = wq_.biz_action_gates(sel.fc, sel.fr);
            const bool ok2 = slot == 2 ? ga.shut_ok : ga.sell_ok;
            if (ok2) {
                if (slot == 2) {
                    state.mode = 2;
                    state.confirm_text =
                        "Do you really want to shut down this business?";
                } else {
                    char q[64];
                    std::snprintf(q, sizeof(q),
                                  "Do you really want to sell for $%d?",
                                  app_.world.sale_value_at(cell->fine_col,
                                                           cell->fine_row));
                    state.mode = 3;
                    state.confirm_text = q;
                }
                state.status.clear();
                cues_.play(UiCue::Click);
            } else {
                state.status = slot == 2 ? ga.shut_deny : ga.sell_deny;
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[0])) {
            // 408 sack (wave-16 LIVE): our stationed manager -> the mode-5
            // confirm with the retail sack string (0x7A5290 form); denied
            // arms explain.
            const BizActionGates ga = wq_.biz_action_gates(sel.fc, sel.fr);
            if (ga.sack_ok) {
                state.mode = 5;
                state.confirm_text = "Do you really want to sack " +
                                     wq_.member_label(ga.manager, roster_) +
                                     "?";
                state.status.clear();
                cues_.play(UiCue::Click);
            } else {
                state.status = ga.sack_deny;
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[1])) {
            // 409: raid (one-shot on rival businesses); disabled clicks
            // deny with the reason.
            const bool raid_live =
                human >= 0 &&
                ((cell->runner_gang >= 0 && cell->runner_gang != human) ||
                 (cell->racket_gang >= 0 && cell->racket_gang != human));
            if (raid_live) {
                issue(0x15, sel, "Raid");
            } else {
                state.status.clear();   // Retail refuses without text
                cues_.play(UiCue::Invalid);
            }
        } else if (btn(kBizBtnX[2])) {
            // 410: manager-wage page toggle (1; live only with
            // our own manager occupying); leaving commits (§8.5).
            const std::size_t mi = wq_.biz_manager(sel.fc, sel.fr);
            if (mi == SIZE_MAX) {
                // Disabled -> the deny cue (retail has no text).
                state.status.clear();
                cues_.play(UiCue::Invalid);
            } else if (state.mode == 4) {
                commit_wage(sel);
                state.mode = 1;
                cues_.play(UiCue::Click);
            } else {
                state.mode = 4;
                const std::uint16_t w0 = app_.world.entities().all()[mi].wage;
                state.wage = std::clamp<int>(w0 > 0 ? w0 : 24, 1, 999);
                state.status.clear();
                cues_.play(UiCue::Click);
            }
        } else if (state.mode == 4 && L.cluster_y > 0) {
            // Wage spinners (199 down / 200 up), $1..999; arming spin_dir
            // feeds the 300 ms-then-every-frame hold repeat (+0x130/+0x134
            // gates).
            const int ry = cy0 + L.cluster_y * S;
            const auto sp = [&](int bx2) {
                return click_x >= bx2 && click_x < bx2 + 18 * S &&
                       click_y >= ry + 18 * S && click_y < ry + 36 * S;
            };
            if (sp(cx0 + 8 * S)) {
                state.wage = std::max(1, state.wage - 1);
                state.spin_dir = -1;
                state.spin_hold = 0.0;
                cues_.play(UiCue::Click);
            } else if (sp(cx0 + 74 * S)) {
                state.wage = std::min(999, state.wage + 1);
                state.spin_dir = 1;
                state.spin_hold = 0.0;
                cues_.play(UiCue::Click);
            }
        }
    }
    return true;   // the window body swallows the press
}

}  // namespace goc::game::ui
