#include "game/ui/msg_reader.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "core/sim/world.h"
#include "game/app.h"
#include "game/pixel_font.h"
#include "game/sim_commands.h"
#include "game/ui/chrome.h"
#include "game/ui/hud_style.h"
#include "game/ui/scaled_blit.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using assets::Rgba;

int msg_category(std::uint8_t type) {
    if (type <= 2) return 0;
    if (type <= 7) return 1;
    if (type == 8) return 2;
    return 3;
}

// ---- the inbox ---------------------------------------------------------------

// 0x69C370: a list rebuilt without the current record falls back to its first.
void MsgReader::remove_at(std::size_t i) {
    const int ii = static_cast<int>(i);
    const bool was_cur = inbox.cur == ii;
    inbox.msgs.erase(inbox.msgs.begin() + static_cast<std::ptrdiff_t>(i));
    if (inbox.cur > ii) --inbox.cur;
    if (was_cur) {
        inbox.cur = -1;
        for (int k = 0; k < static_cast<int>(inbox.msgs.size()); ++k)
            if (shown(k)) { inbox.cur = k; break; }
    }
}

void MsgReader::enqueue(std::uint8_t type, std::string title,
                        std::string body, int cc, int cr, bool quiet,
                        std::uint32_t feed_id) {
    const int ncat = msg_category(type);
    int in_cat = 0;
    for (const Msg& o : inbox.msgs)
        if (msg_category(o.type) == ncat) ++in_cat;
    if (in_cat >= 10) {
        for (std::size_t i = 0; i < inbox.msgs.size(); ++i)
            if (msg_category(inbox.msgs[i].type) == ncat) {
                if (inbox.msgs[i].feed_id != 0)
                    app_.cmd.erase_telegram(inbox.msgs[i].feed_id);
                remove_at(i);
                break;
            }
    }
    Msg m;
    m.id = inbox.next_id++;
    m.type = type;
    m.title = std::move(title);
    m.body = std::move(body);
    m.cell_c = cc;
    m.cell_r = cr;
    m.week = app_.world.week();
    m.feed_id = feed_id;
    inbox.msgs.push_back(std::move(m));
    const int cat = msg_category(type);
    inbox.unread[cat] = true;
    // +172[cat] = now + 5000 BEFORE the mute test (0x481C20):
    // a muted category still blinks. The recode inbox is the human one.
    inbox.deadline_ms[static_cast<std::size_t>(cat)] = inbox.clock_ms + 5000.0;
    if (!inbox.mute_all && !inbox.filter[cat]) {
        if (!quiet) cues_.play(UiCue::Message);
        // Message-arrival auto-slam (0x74E470 via 0x481C20 L69-108): the
        // clock brakes to speed 1 so the player can react. Not in autoplay
        // soaks — they need the fast-forward held.
        if (!app_.cfg.autoplay) app_.cmd.set_speed({0});
    }
}

// The retail F5-F8 street keys (0x709380 L536-583):
// plain = Inbox_OpenReaderOnCategory 0x482770(0..3); with Ctrl
// held = 0x482960 (the category's newest message position) ->
// centre the street view on it (vtable+116 mode 1).
// (moved verbatim from the frame driver.)
void MsgReader::street_keys(const ActionFrame& act,
                            const platform::InputFrame& in,
                            present::Camera& cam) {
    for (const ActionEvent& e : act.events()) {
        if (!(e.ctx & kCtxStreet)) continue;
        const int cat =
            static_cast<int>(e.action) -
            static_cast<int>(Action::ReaderCat0);
        if (cat < 0 || cat > 3) continue;
        if (in.ctrl) {
            int cc = -1, cr = -1;
            if (latest_anchor(cat, cc, cr)) {
                // The cell's diamond centre.
                float vx = 0.0f, vy = 0.0f;
                present::IsoView::cell_centre_view(cc, cr, vx, vy);
                cam.set_focus(vx, vy);
            }
        } else {
            open_on_category(cat);
        }
    }
}

void MsgReader::tick(double dt) {
    inbox.clock_ms += dt * 1000.0;
    if (inbox.clock_ms > inbox.blink_next_ms) {
        inbox.blink_on = !inbox.blink_on;
        inbox.blink_next_ms = inbox.clock_ms + 1000.0;
    }
}

int MsgReader::strip_face(int slot) const {
    if (slot == 4) return inbox.mute_all ? 61 : 53;
    if (slot < 0 || slot > 3) return -1;
    const auto i = static_cast<std::size_t>(slot);
    int fr = -1;
    if (inbox.filter[i]) fr = 57 + slot;                 // muted: red cross
    if (inbox.deadline_ms[i] > inbox.clock_ms && inbox.blink_on)
        fr = 49 + slot;                                  // the blink
    return fr;
}

bool MsgReader::shown(int i) const {
    return msg_category(inbox.msgs[static_cast<std::size_t>(i)].type) ==
           inbox.shown_cat;
}

int MsgReader::shown_count() const {
    int n = 0;
    for (int i = 0; i < static_cast<int>(inbox.msgs.size()); ++i)
        if (shown(i)) ++n;
    return n;
}

int MsgReader::shown_pos() const {
    const int n = static_cast<int>(inbox.msgs.size());
    if (inbox.cur < 0 || inbox.cur >= n || !shown(inbox.cur)) return 0;
    int k = 0;
    for (int i = 0; i <= inbox.cur; ++i)
        if (shown(i)) ++k;
    return k;
}

void MsgReader::nav(int dir) {
    const int n = static_cast<int>(inbox.msgs.size());
    if (n == 0) return;
    if (dir == -2 || dir == 2) {
        const int from = dir < 0 ? 0 : n - 1;
        const int step = dir < 0 ? 1 : -1;
        for (int i = from; i >= 0 && i < n; i += step)
            if (shown(i)) { inbox.cur = i; return; }
    } else {
        for (int i = inbox.cur + dir; i >= 0 && i < n; i += dir)
            if (shown(i)) { inbox.cur = i; return; }
    }
}

void MsgReader::open_on_category(int cat) {
    inbox.open = true;
    inbox.shown_cat = cat;
    inbox.cur = -1;
    for (int i = static_cast<int>(inbox.msgs.size()) - 1; i >= 0; --i)
        if (msg_category(inbox.msgs[static_cast<std::size_t>(i)].type) == cat) {
            inbox.cur = i;
            inbox.unread[cat & 3] = false;   // category viewed
            return;
        }
}

int MsgReader::bar_state(int id) const {
    if (inbox.latch == id) return 1;
    const int k = shown_pos(), n = shown_count();
    switch (id - kRdNavId0) {
        case 0: case 1: return k <= 1 ? 2 : 0;
        case 2: case 3: return k == 0 || k >= n ? 2 : 0;
        case 4:
            return k != 0 && inbox.msgs[static_cast<std::size_t>(inbox.cur)]
                                     .cell_c >= 0
                       ? 0 : 2;
        case 5: return k != 0 ? 0 : 2;
        default: return 2;
    }
}

bool MsgReader::latest_anchor(int cat, int& cell_c, int& cell_r) const {
    for (auto it = inbox.msgs.rbegin(); it != inbox.msgs.rend(); ++it)
        if (msg_category(it->type) == cat && it->cell_c >= 0) {
            cell_c = it->cell_c;
            cell_r = it->cell_r;
            return true;
        }
    return false;
}

void MsgReader::follow_drag(bool lmb_down, float mouse_x, float mouse_y) {
    inbox.lmb = lmb_down;
    inbox.mx = mouse_x;
    inbox.my = mouse_y;
    if (!lmb_down && inbox.latch != 0) {
        // 0x69B4B0: the release fires the latched button only over itself.
        const int id = inbox.latch;
        inbox.latch = 0;
        const Widget* w = widgets_.at(mouse_x, mouse_y, static_cast<int>(inbox.x),
                                      static_cast<int>(inbox.y));
        if (inbox.open && w != nullptr && w->id == id && bar_state(id) != 2 &&
            w->on_click)
            w->on_click();
    }
    if (!inbox.dragging) return;
    if (!lmb_down) {
        inbox.dragging = false;
    } else {
        inbox.x = static_cast<float>(
            static_cast<int>(mouse_x - inbox.drag_dx) & ~3);
        inbox.y = mouse_y - inbox.drag_dy;
    }
}

// ---- the reader window ---------------------------------------------------------

// Word wrap for the reader body (client px at the chrome scale). QA7-02:
// '\n' is a HARD break — the telegram body template is "From: %s\nLocation:
// %s\nMessage: %s" and the old space-only walk fused the field seams
// ("SommersLocation:", "AVE'Message:").
std::vector<std::string> MsgReader::wrap_to_width(const std::string& text_in,
                                                  int wpx, float ts,
                                                  std::vector<int>* inks) const {
    // ((b), word-wrap 0x6A3380 / glyph runs 0x6A29A0):
    // `0x02 c` sets the ink to pal c with zero advance; each emitted line
    // is drawn in ONE ink, the one current when the line is flushed (at a
    // newline, a wrap or the end). 0x01 / 0x09 (the 16-px tab stops) are
    // read as a space here (reduction: the reader bodies carry none).
    std::string text;
    std::vector<std::pair<std::size_t, int>> changes;   // plain pos -> ink
    for (std::size_t p = 0; p < text_in.size(); ++p) {
        const auto ch = static_cast<unsigned char>(text_in[p]);
        if (ch == 0x02 && p + 1 < text_in.size()) {
            changes.emplace_back(text.size(),
                                 static_cast<unsigned char>(text_in[p + 1]));
            ++p;
            continue;
        }
        text += (ch == 0x01 || ch == 0x09) ? ' ' : text_in[p];
    }
    const auto ink_at = [&](std::size_t pos) {
        int ink = -1;
        for (const auto& c : changes)
            if (c.first <= pos) ink = c.second;
        return ink;
    };
    const auto& ui_font = app_.assets.ui_font;
    std::vector<std::string> lines;
    if (inks) inks->clear();
    const auto flush = [&](const std::string& ln, std::size_t pos) {
        lines.push_back(ln);
        if (inks) inks->push_back(ink_at(pos));
    };
    if (!ui_font) { flush(text, text.size()); return lines; }
    std::string cur;
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t j = text.find_first_of(" \n", i);
        const std::size_t k = j == std::string::npos ? text.size() : j;
        const std::string word = text.substr(i, k - i);
        if (!word.empty()) {
            if (!cur.empty() &&
                ui_font->text_width(cur + " " + word, ts) > wpx) {
                flush(cur, i);
                cur = word;
            } else {
                cur = cur.empty() ? word : cur + " " + word;
            }
        }
        if (k < text.size() && text[k] == '\n') {
            flush(cur, k);   // hard break (keep blank lines)
            cur.clear();
        }
        i = k + 1;
    }
    if (!cur.empty()) flush(cur, text.size());
    return lines;
}

// The reader's ONE control list for the frame, in paint order: the
// strip (category mutes 100-103, generation mutes 104-109), the bar 408-413.
// Every action reads the inbox live; 412 moves this frame's street camera.
void MsgReader::layout(const FrameContext& fc) {
    const int S = fc.wnd_scale;
    const int bh = inbox.body_h;
    present::Camera* cam = &fc.cam;
    widgets_.clear();
    for (int c = 0; c < 4; ++c)
        widgets_.add(kRdFilterId0 + c,
                     reader_control_rect(kRdFilterId0 + c, S, bh), [this, c] {
                         inbox.filter[c] = !inbox.filter[c];
                         cues_.play(UiCue::Click);
                     });
    // The generation mutes write the sim-side build gates
    // (inbox+146..151).
    for (int c = 0; c < 6; ++c)
        widgets_.add(kRdGenMuteId0 + c,
                     reader_control_rect(kRdGenMuteId0 + c, S, bh), [this, c] {
                         app_.cmd.toggle_gen_mute(
                             {static_cast<std::uint32_t>(c)});
                         cues_.play(UiCue::Click);
                     });
    // The bar: a press latches (click), the release fires (follow_drag).
    for (int i = 0; i < 6; ++i)
        widgets_.add(
            kRdNavId0 + i, reader_control_rect(kRdNavId0 + i, S, bh),
            [this, i, cam] {
                const int n = static_cast<int>(inbox.msgs.size());
                switch (i) {
                    case 0: nav(-2); break;
                    case 1: nav(-1); break;
                    case 2: nav(1); break;
                    case 3: nav(2); break;
                    case 4: {   // view event: centre the camera
                        if (inbox.cur >= 0 && inbox.cur < n) {
                            const Msg& m =
                                inbox.msgs[static_cast<std::size_t>(inbox.cur)];
                            if (m.cell_c >= 0) {
                                // The diamond centre.
                                float vx = 0.0f, vy = 0.0f;
                                present::IsoView::cell_centre_view(
                                    m.cell_c, m.cell_r, vx, vy);
                                cam->set_focus(vx, vy);
                            }
                        }
                        break;
                    }
                    case 5: {   // clear message (0x69CB20): next, else prev
                        if (inbox.cur >= 0 && inbox.cur < n) {
                            // The feed's live list loses it too (a
                            // later duplicate is no longer suppressed by it).
                            const int at = inbox.cur;
                            const std::uint32_t fid =
                                inbox.msgs[static_cast<std::size_t>(at)].feed_id;
                            if (fid != 0) app_.cmd.erase_telegram(fid);
                            int to = -1;
                            for (int k = at + 1; k < n && to < 0; ++k)
                                if (shown(k)) to = k - 1;
                            for (int k = at - 1; k >= 0 && to < 0; --k)
                                if (shown(k)) to = k;
                            inbox.msgs.erase(inbox.msgs.begin() + at);
                            inbox.cur = to;
                        }
                        break;
                    }
                    default: break;
                }
            });
}

void MsgReader::draw(FrameContext& fc) {
    if (!inbox.open) return;
    present::Framebuffer& out = fc.fb;
    const int S = fc.wnd_scale;
    const auto& ui_font = app_.assets.ui_font;
    const auto& pal = app_.assets.pal;
    // The shown record: a list that lost it falls back to its first (0x69C370).
    const int total = static_cast<int>(inbox.msgs.size());
    if (inbox.cur >= total || (inbox.cur >= 0 && !shown(inbox.cur)))
        inbox.cur = -1;
    if (inbox.cur < 0) nav(-2);
    Msg* m = inbox.cur >= 0 ? &inbox.msgs[static_cast<std::size_t>(inbox.cur)]
                            : nullptr;
    // 0x69C5A0: the body follows the wrapped text: grown to fit, and a body
    // above the first layout's height shrinks to it (no lower clamp). The
    // measure 0x6A36C0 counts the line after the template's closing '\n'
    // (0x481000: "%s: %s\n%s: %s\n%s: %s\n"; the recode's bodies omit it).
    std::vector<int> inks;
    std::vector<std::string> body_lines;
    const int lh = ui_font ? ui_font->line_height(S) : 0;
    if (m != nullptr) {
        m->read = true;
        inbox.unread[msg_category(m->type)] = false;   // category viewed
        if (ui_font) {
            body_lines = wrap_to_width(m->body, kRdW * S,
                                       static_cast<float>(S), &inks);
            const int want = (static_cast<int>(body_lines.size()) + 1) * lh / S;
            if (want > inbox.body_h ||
                (want < inbox.body_h && kRdBodyH0 < inbox.body_h))
                inbox.body_h = want;
        }
    }
    const int bh = inbox.body_h;
    const int ch = reader_client_h(bh);
    if (inbox.x < 0) {   // the first placement, (screenW-300, 70)
        inbox.x = static_cast<float>(out.w - kRdBaseX * S);
        inbox.y = static_cast<float>(kRdBaseY);
    }
    inbox.x = std::clamp(
        inbox.x, 0.0f,
        std::max(0.0f, static_cast<float>(out.w - (kRdW + 8) * S)));
    inbox.y = std::clamp(
        inbox.y, 0.0f, std::max(0.0f, static_cast<float>(out.h - outer_h(S))));
    const int x = static_cast<int>(inbox.x), y = static_cast<int>(inbox.y);
    // The chrome; the title is the record's (its category's, 0x47FE00),
    // centred, ink pal 3 (0x69C5A0 -> 0x7389C0(title, 3, 0)), blank without one.
    draw_chrome_window(out, app_.assets, S, x, y, kRdW, ch, "");
    const assets::Rgba ink3 = pal ? (*pal)[3] : assets::Rgba{235, 225, 200, 255};
    if (m != nullptr)
        draw_chrome_title_centred(out, app_.assets, S, x, y, kRdW,
                                  kMsgCatTitles[msg_category(m->type)], ink3);
    const int cx0 = x + 4 * S;
    const int sy0 = y + 21 * S;                 // the strip
    const int by0 = sy0 + kRdStripH * S;        // the body
    const int y0 = by0 + bh * S;                // the bar
    const auto put = [&](const assets::Sprite& sp, int px, int py) {
        if (sp.w > 0)
            draw_sprite_scaled(out, sp, px + sp.hotspot_x * S,
                               py + sp.hotspot_y * S, sp.w * S, sp.h * S);
    };
    // The strip (0x736FA0: WindowIcons fr 81 = style 82 - 1). 0x69B070: fr
    // 49+c lights an unmuted category (via 0x737990 style 82), fr 82+c marks
    // a muted gang / police / FBI slot. Held on a category, 0x736FA0's case
    // 82 draws its lit face.
    if (const auto& wi = app_.assets.winicons_bank; wi && wi->size() > 87) {
        // The art runs past slot 9; 0x736FA0's rect clips it at the client.
        draw_sprite_clipped(out, (*wi)[81], cx0, sy0, S, cx0 + kRdW * S);
        for (int c = 0; c < 4; ++c)
            if (!inbox.filter[c])
                put((*wi)[static_cast<std::size_t>(49 + c)],
                    cx0 + 24 * c * S, sy0);
        const auto& gm = app_.world.telegram_feed().gen_mute();
        for (int c = 0; c < 6; ++c)
            if (gm[static_cast<std::size_t>(c)])
                put((*wi)[static_cast<std::size_t>(82 + c)],
                    cx0 + 24 * (4 + c) * S, sy0);
        if (inbox.lmb && widgets_.size() > 0) {
            const Widget* w = widgets_.at(inbox.mx, inbox.my, x, y);
            if (w != nullptr && w->id >= kRdFilterId0 && w->id < kRdGenMuteId0)
                put((*wi)[static_cast<std::size_t>(49 + w->id - kRdFilterId0)],
                    cx0 + 24 * (w->id - kRdFilterId0) * S, sy0);
        }
    }
    // The body: pal 251 (0x69AB90), the text from its top-left, ink pal 0
    // (0x69C5A0: margins 0 / w, cursor (0,0), 0x6A3380(text, 0, 0)).
    fill_rect(out, cx0, by0, kRdW * S, bh * S, pal ? (*pal)[251] : kCream);
    if (ui_font) {
        const assets::Rgba ink0 = pal ? (*pal)[0] : assets::Rgba{10, 10, 10, 255};
        int ty = by0;
        for (std::size_t li = 0; li < body_lines.size(); ++li) {
            // A line flushed under a 0x02 escape draws in that
            // palette ink (the seen person's gang colour / pal 1).
            const int pi = li < inks.size() ? inks[li] : -1;
            const assets::Rgba lnk =
                pi >= 0 && pal ? (*pal)[static_cast<std::uint8_t>(pi)] : ink0;
            ui_font->draw(out, cx0, ty, body_lines[li], lnk,
                          static_cast<float>(S));
            ty += lh;
        }
    }
    // The bar (.2, 0x69B070): the pal-102 filler with the counter
    // between the plates, fr1 nav plate, fr0 eye + bin plate, then each
    // button's pressed / disabled overlay.
    const int fill_w = kRdW - 48 - 96;
    if (pal) fill_rect(out, cx0 + 96 * S, y0, fill_w * S, kRdBarH * S, (*pal)[102]);
    if (ui_font) {
        // 0x69C450: "%d / %d", centred on the filler, ink pal 3.
        char num[32];
        std::snprintf(num, sizeof(num), "%d / %d", shown_pos(), shown_count());
        ui_font->draw(out,
                      cx0 + 96 * S + (fill_w * S - ui_font->text_width(num, S)) / 2,
                      y0 + (kRdBarH * S - lh) / 2, num, ink3,
                      static_cast<float>(S));
    }
    if (const auto& mb = app_.assets.msg_buttons; mb && mb->size() > 13) {
        put((*mb)[1], cx0, y0);
        put((*mb)[0], cx0 + (kRdW - 48) * S, y0);
        struct Over { int pressed, disabled, rx; };
        static constexpr Over kOver[6] = {
            {4, 10, 0}, {5, 11, 24}, {6, 12, 48}, {7, 13, 72},
            {2, 8, kRdW - 48}, {3, 9, kRdW - 24}};
        for (int i = 0; i < 6; ++i) {
            const int st = bar_state(kRdNavId0 + i);
            const Over& o = kOver[i];
            if (st != 0)
                put((*mb)[static_cast<std::size_t>(st == 2 ? o.disabled
                                                           : o.pressed)],
                    cx0 + o.rx * S, y0);
        }
    }
    // A re-laid body moves the bar: this frame's list follows it.
    layout(fc);
}

// The reader window is movable: its title shows the move arrows (402 -> 11).
int MsgReader::hit(const FrameContext& fc, float x, float y) const {
    if (!inbox.open || inbox.x < 0) return -1;
    const int S = fc.wnd_scale;
    const float ow = static_cast<float>((kRdW + 8) * S);
    const float oh = static_cast<float>(outer_h(S));
    if (!point_in_rect(x, y, inbox.x, inbox.y, ow, oh)) return -1;
    const int h0 = chrome_hit(S, static_cast<int>(inbox.x),
                              static_cast<int>(inbox.y), x, y);
    int want = h0 == 402 ? 11 : h0 == 400 ? 8 : 10;
    // The hover pass over the frame's control list — the strip and
    // bar widgets show the arrow.
    if (want == 10 && widgets_.hover(x, y, static_cast<int>(inbox.x),
                                     static_cast<int>(inbox.y)))
        want = 8;
    return want;
}

bool MsgReader::click(FrameContext& fc, float x, float y) {
    if (!inbox.open || inbox.x < 0) return false;   // placed by the first draw
    const int S = fc.wnd_scale;
    const float ow = static_cast<float>((kRdW + 8) * S);
    const float oh = static_cast<float>(outer_h(S));
    if (!point_in_rect(x, y, inbox.x, inbox.y, ow, oh)) return false;
    const int hit0 = chrome_hit(S, static_cast<int>(inbox.x),
                                static_cast<int>(inbox.y), x, y);
    if (hit0 == 400) {           // close box
        inbox.open = false;
        cues_.play(UiCue::Click);
    } else if (hit0 == 402) {    // title drag
        inbox.dragging = true;
        inbox.drag_dx = x - inbox.x;
        inbox.drag_dy = y - inbox.y;
    } else {
        // The frame's control list routes the press. 0x69B4B0: the
        // strip acts on the press; a bar button latches unless disabled and
        // fires on the release (follow_drag).
        const Widget* w = widgets_.at(x, y, static_cast<int>(inbox.x),
                                      static_cast<int>(inbox.y));
        if (w != nullptr && w->id >= kRdNavId0) {
            if (bar_state(w->id) != 2) {
                inbox.latch = w->id;
                cues_.play(UiCue::Click);
            }
        } else if (w != nullptr && w->on_click) {
            w->on_click();
        }
    }
    return true;   // the window body swallows the press
}

// ---- the scout-reveal toast ----------------------------------------------------

// UX10-01(c): the reveal toast plaque (chrome-tier scale, the top-right
// berth; the telegram toast it once stacked under is gone). Muted olive accent — subtler than the telegram gold —
// and no click action.
void RevealToast::draw(FrameContext& fc) {
    const auto& ui_font = assets_.ui_font;
    if (t <= 0.0 || inbox_.open || !ui_font) return;
    present::Framebuffer& out = fc.fb;
    const float S = static_cast<float>(fc.wnd_scale);
    const std::string s = "SCOUTED: " + text;
    const int tw = ui_font->text_width(s, S);
    const int w = tw + static_cast<int>(10 * S);
    const int h = static_cast<int>(13 * S);
    const int x = std::max(4, out.w - tw - static_cast<int>(18 * S));
    // Below the street view's title bar and icon strip.
    const int y = 20 + WorldStripWindow::kBandH * fc.wnd_scale;
    fill_rect_alpha(out, x, y, w, h, Rgba{28, 32, 18, 255}, 225);
    outline_rect(out, x, y, w, h, 2, Rgba{148, 160, 96, 255});
    ui_font->draw(out, x + static_cast<int>(5 * S),
                  y + (h - ui_font->line_height(S)) / 2, s,
                  Rgba{225, 232, 190, 255}, S);
}

}  // namespace goc::game::ui
