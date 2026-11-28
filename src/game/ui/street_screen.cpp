// The StreetScreen (see street_screen.h). Moved verbatim from
// run()'s PLAYING branch; byte-exact (golden).
#include "game/ui/street_screen.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "game/app_assets.h"
#include "game/armed_orders.h"
#include "game/cell_info.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/biz_popup.h"
#include "game/ui/street_overlays.h"
#include "game/ui/ui_cues.h"
#include "game/pixel_font.h"
#include "game/ui/chrome.h"
#include "game/ui/city_plan_window.h"
#include "game/ui/hud_style.h"
#include "game/ui/person_chip.h"
#include "game/ui/rooftop_window.h"
#include "game/ui/world_strip.h"
#include "game/world_queries.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"

namespace goc::game::ui {

using assets::Rgba;

void StreetScreen::feed_markers(const std::vector<std::size_t>& roster,
                                int roster_sel) const {
    // §5.5 selection hook (render the staged one-liner): the
    // clipboard's selected roster unit carries the pulse ring in the
    // world view; a dead/empty roster clears the selection.
    std::vector<std::uint32_t> ring_ids;
    // / UI-STREETSEL: the men marked on the street (+0x84 bit
    // 0x1000) carry it instead. A list whose marks an issue cleared shows
    // none; the roster unit rings only while the street list is empty (the
    // recode's book fallback for the armed verbs).
    for (const std::size_t m : street_marked())
        ring_ids.push_back(world_.entities().all()[m].id);
    if (ring_ids.empty() && street_selection() == SIZE_MAX && !roster.empty()) {
        const auto& all = world_.entities().all();
        const std::size_t si =
            roster[static_cast<std::size_t>(std::clamp(
                roster_sel, 0, static_cast<int>(roster.size()) - 1))];
        if (si < all.size() && all[si].alive && all[si].id != 0)
            ring_ids.push_back(all[si].id);
    }
    view->set_selection(ring_ids);
    // The D[11] hand marks a local
    // unit whose current order is GuardPosition (0x1E) or Stand
    // (4) on its stand goal. Recorded reduction: the recode's
    // Stand has no goal stack, so a current Stand order counts.
    std::vector<std::uint32_t> guard_ids;
    const int lg = human_gang_idx(world_);
    const auto& gall = world_.entities().all();
    for (std::size_t gi = 0; gi < gall.size() && lg >= 0; ++gi) {
        const auto& ge = gall[gi];
        if (ge.kind != core::EntityKind::Person || !ge.alive ||
            ge.gang != lg || ge.id == 0)
            continue;
        const core::OrderQueue* q = world_.orders().queue(gi);
        const core::Order* co = q ? q->current() : nullptr;
        if (co && (co->kind == core::OrderKind::GuardPosition ||
                   co->kind == core::OrderKind::Stand))
            guard_ids.push_back(ge.id);
    }
    view->set_guard_markers(guard_ids);
}

void StreetScreen::clamp_camera(FrameContext& fc) const {
    // Retail clamps every street scroll write on one rule only: the map
    // point under the client centre (0x737FD0) stays on the map rectangle
    // this[75..78] (0x7079B0 drag pan, 0x7078E0, 0x7090C0 centre-on; the
    // bounds from the ctor 0x706E30). Dropped the first stage of
    // R3 (Camera::clamp_focus, the whole viewport kept inside the
    // map's projected extent box): no retail writer clamps the viewport, and
    // 0x7090C0, which its comment cited, clamps the map point. So the screen
    // centre may reach the map's corner, half the screen over the void (the
    // compose leaves it unpainted; 0x5C5B00 fills palette 0, black).
    // The focus is written back only when it clamped (retail re-centres
    // only then); the scroll x of a re-centre keeps & ~3 against the
    // client width (the screen less the 4 + 4 px side frame), in world px.
    present::Camera& cam = fc.cam;
    if (world_.grid()) {
        float cfx = cam.x(), cfy = cam.y();
        const float z = cam.zoom() > 0.0f ? cam.zoom() : 1.0f;
        const int client_w = static_cast<int>(
            static_cast<float>(fc.fb.w - 8 * fc.wnd_scale) / z);
        if (present::IsoView::clamp_focus_to_grid(
                cfx, cfy, static_cast<int>(world_.grid()->fine_width()),
                static_cast<int>(world_.grid()->fine_height()), client_w))
            cam.set_focus(cfx, cfy);
    }
}

void StreetScreen::draw(FrameContext& fc) {
    present::Framebuffer& fb = fc.fb;
    const present::Camera& cam = fc.cam;
    const int kWndScale = fc.wnd_scale;
    // The post-compose hook 0x401866 =
    // 0x5C5B00 zero-fills every street tile the compose left
    // unpainted (coverage 512) — palette index 0, game.pal (0,0,0).
    // The recode clears the whole frame to it before compose (the
    // same observable result); the Rooftop / City Plan keep the shell colour.
    fb.clear((rooftop_.active() || city_plan_.active()) ? kBg
                                                         : Rgba{0, 0, 0, 255});
    if (city_plan_.active() && world_.grid()) {
        // The City Plan replaces the street render (0x4EE5B0).
        city_plan_.draw(fb, kWndScale, *world_.grid(), human_gang_idx(world_));
    } else if (rooftop_.active() && world_.grid()) {
        // The Rooftop replaces the street render (0x756FE0).
        rooftop_.legends.sync(rooftop_.layers, world_, wq_, human_gang_idx(world_),
                              fb.h, kWndScale);
        rooftop_.lt_blocks =
            world_.lieutenant_area(rooftop_.legends.lieutenant());
        rooftop_.draw(fb, kWndScale, *world_.grid(),
                      &world_.entities().all(), human_gang_idx(world_));
        rooftop_.legends.draw(fb, kWndScale);
    } else {
        // R-01/R-03/R-04 (fixR app one-liner): feed the view timebase so
        // junction signals phase-step and the goods train + trams move.
        view->set_anim_time(world_.sim_ticks());
        view->render(fb, cam);
        view->render_entities(fb, cam, world_.entities());
        // The flip badge, right after the compose (0x7074E0
        // L58-62): the client starts at (4, title + strip) and the draw hands
        // the badge the OUTER window width (0x738490), the whole frame here.
        if (cam.flipped())
            draw_flip_badge(fb, assets_, kWndScale, 4 * kWndScale,
                            WorldStripWindow::kBandH * kWndScale, fb.w);
        draw_person_chips(fc);
        // The Order Box after the label list, before the drag box
        // (0x7074E0 L107-127), with its hover caption.
        box_scale_ = kWndScale;
        box_.size_from(assets_, kWndScale);
        box_.draw(fb, assets_, kWndScale, box_mode_);
        if (box_hover_ != 0 && box_hover_t_ >= 0.4)
            box_.draw_caption(fb, assets_, kWndScale, box_hover_);
        draw_box(fc);
    }
}

// ---- the person labels --------------------------------

namespace {

// A person's map point (0x7380D0: x = wx + wy, y = (wy - wx) / 2 - 48 against
// the scroll) in the view's world frame: IsoView::cell_to_view, the one
// helper. It is the compose's plot point for him (0x5C8F80 as
// IsoView::draw_person plots it) lifted kPlotToMapPoint px, but for the
// half-pixel: the plot floors (subY - subX) >> 1, 0x7380D0 truncates.
void person_map_world(const core::Entity& e, float& wx, float& wy) {
    present::IsoView::cell_to_view(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                   wx, wy);
}

// Did the compose draw him (so that 0x5CC720 gave him a hit-rect)? The
// view's own rule (IsoView::render, the tag-6 mobile stream): on the map,
// and not indoors - walkers on a multi-level cell are inside the building;
// the tag-21/22 officials draw on flat cells only.
bool person_drawn(const core::World& w, const core::Entity& e) {
    if (e.kind != core::EntityKind::Person || !e.on_map() || !w.grid())
        return false;
    const core::Cell* c = w.grid()->at(e.fine_col, e.fine_row);
    if (!c) return false;
    if (e.raw_tag == 21 || e.raw_tag == 22) return c->type == 0;
    return c->levels.size() <= 1;
}

// The body box that stands for the sprite's hit-rect, view px about the
// map point (recorded reduction: the view keeps no hit-rect list).
constexpr float kBodyHalfW = 10.0f;
constexpr float kBodyUp = 44.0f;
constexpr float kBodyDown = 4.0f;

// 0x70E340 L37-L50: line 1 = person vt+0x70, line 2 = vt+0x74 - the forename
// and the surname (0x5A3A10 / 0x5A3A40 on every mobile vtable; the gang byte
// they are passed is unused), for anyone. Line 2 carries "%s %c" with the
// activity glyph only for tags 28 / 29 / 31 of the local gang.
void label_lines(const WorldQueries& wq, std::size_t ent,
                 const core::Entity& e, int local_gang, bool command, std::string& l1,
                 std::string& l2) {
    std::string nick;
    // The authored-cast guard (world_queries.cpp): a gang's designated boss
    // shows the authored name, split at its last space.
    const std::string boss = wq.designated_boss_name(ent);
    if (!boss.empty()) {
        const std::size_t sp = boss.rfind(' ');
        l1 = sp == std::string::npos ? std::string() : boss.substr(0, sp);
        l2 = sp == std::string::npos ? boss : boss.substr(sp + 1);
    } else if (!wq.person_triple(e, l1, nick, l2)) {
        l1.clear();          // no name pools (asset-less rigs)
        l2 = "Unknown";
    }
    // CLASS30-READERS: 0x70E340 compares 1Ch / 1Fh / 1Dh (@0x70E39F-@0x70E3A7): the
    // gang's command (class 30, the designated boss here: `command`) has no glyph.
    if ((e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31) && !command &&
        local_gang >= 0 && e.gang == local_gang) {
        const unsigned char gl =
            activity_glyph(e.alive, e.vehicle_index1 != 0,
                           wq.order_status_text(ent) != "No current orders.");
        if (gl != kGlyphNone) {
            l2 += ' ';
            l2 += static_cast<char>(gl);
        }
    }
}

}  // namespace

void StreetScreen::map_point(const FrameContext& fc, const core::Entity& e,
                             float& sx, float& sy) const {
    float wx = 0.0f, wy = 0.0f;
    person_map_world(e, wx, wy);
    // A flipped view mirrors the point about the focus (Camera).
    fc.cam.world_to_screen(wx, wy, static_cast<float>(fc.fb.w),
                           static_cast<float>(fc.fb.h), sx, sy);
}

void StreetScreen::show_label(std::size_t ent) {
    const auto& all = world_.entities().all();
    if (ent >= all.size() || all[ent].kind != core::EntityKind::Person)
        return;
    PersonLabel l;
    l.ent = ent;
    l.id = all[ent].id;
    label_lines(wq_, ent, all[ent], human_gang_idx(world_),
                all[ent].gang >= 0 && all[ent].gang < 4 &&
                    world_.designated_boss_index1(static_cast<std::size_t>(all[ent].gang)) ==
                        ent + 1,
                l.line1, l.line2);
    labels_.push_back(std::move(l));
    labels_left_ = kLabelSeconds;   // this[93] = GetTickCount() + 4000
}

void StreetScreen::clear_labels() { labels_.clear(); }

void StreetScreen::tick_labels(double dt) {
    // 0x709380 L119-L145: `this[93] < GetTickCount()` drops every record.
    if (labels_.empty()) return;
    labels_left_ -= dt;
    if (labels_left_ < 0.0) clear_labels();
}

bool StreetScreen::person_box(const FrameContext& fc, std::size_t ent, int& x0,
                              int& y0, int& x1, int& y1) const {
    const auto& all = world_.entities().all();
    if (ent >= all.size() || !person_drawn(world_, all[ent])) return false;
    float sx = 0.0f, sy = 0.0f;
    map_point(fc, all[ent], sx, sy);
    const float z = fc.cam.zoom();
    x0 = static_cast<int>(std::floor(sx - kBodyHalfW * z));
    x1 = static_cast<int>(std::ceil(sx + kBodyHalfW * z));
    y0 = static_cast<int>(std::floor(sy - kBodyUp * z));
    y1 = static_cast<int>(std::ceil(sy + kBodyDown * z));
    return true;
}

std::size_t StreetScreen::person_at(const FrameContext& fc, float x, float y,
                                    std::size_t skip) const {
    // 0x5C6010 returns the first hit-rect holding the point, and the compose
    // appends them front to back: the front-most person = the one lowest
    // on the screen.
    const auto& all = world_.entities().all();
    std::size_t best = SIZE_MAX;
    int best_y = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (i == skip) continue;
        if (!person_box(fc, i, x0, y0, x1, y1)) continue;
        if (x < static_cast<float>(x0) || x >= static_cast<float>(x1) ||
            y < static_cast<float>(y0) || y >= static_cast<float>(y1))
            continue;
        if (best == SIZE_MAX || y1 >= best_y) {
            best = i;
            best_y = y1;
        }
    }
    return best;
}

bool StreetScreen::person_click(const FrameContext& fc, float x, float y, bool ctrl) {
    // 0x708470 L230-L415. The sprite under the press (0x5C6010), the list
    // emptied (L254-L278), one label for him whoever he is (L390-L415).
    // Not ported: the vehicle-to-occupant step and the
    // double-click branch.
    if (rooftop_.active() || city_plan_.active()) return false;
    const std::size_t who = person_at(fc, x, y);
    if (who == SIZE_MAX) return false;
    // (L353-388): one of your men (tag 0x1A..0x1F, 0x712D30; alive;
    // the local gang). UI-STREETSEL: without Ctrl (byte_8FCC2D / byte_8FCCAD
    // = DIK 0x1D / 0x9D, left and right Ctrl; U10.1's "Shift / Ctrl" was
    // wrong) the selection is emptied first (L357-L380: each mark cleared,
    // the list freed); then 0x70C0D0(him, 0) toggles him (tags 28 / 29 / 31,
    // not arrested, not dead) and the Order Box opens at the press
    // (0x70DA90(1)), before his label.
    const core::Entity& pe = world_.entities().all()[who];
    const int hg = human_gang_idx(world_);
    if (pe.alive && hg >= 0 && pe.gang == hg && pe.raw_tag >= 0x1A &&
        pe.raw_tag <= 0x1F) {
        if (!ctrl) select_empty();
        select_toggle(who);
        box_scale_ = fc.wnd_scale;
        box_.size_from(assets_, fc.wnd_scale);
        box_.open_at(static_cast<int>(x), static_cast<int>(y), street_client(fc),
                     hooks_.clock_rect ? hooks_.clock_rect()
                                       : OrderBox::ClockRect{},
                     fc.fb.w);
    }
    clear_labels();
    show_label(who);
    return true;
}

bool StreetScreen::team_key(int n, present::Camera& cam) {
    // 0x709380 L164-L358. Entry n of the local gang's lieutenant list
    // (gang+0xFC; here the human gang's live tag-28 persons in store order).
    if (n < 0 || n >= 8) return false;
    const int hg = human_gang_idx(world_);
    const auto& all = world_.entities().all();
    std::size_t lead = SIZE_MAX;
    int seen = 0;
    for (std::size_t i = 0; i < all.size() && hg >= 0; ++i) {
        const core::Entity& e = all[i];
        if (e.kind != core::EntityKind::Person || !e.alive || e.gang != hg ||
            e.raw_tag != 28)
            continue;
        if (seen++ == n) {
            lead = i;
            break;
        }
    }
    if (lead == SIZE_MAX) return false;
    // His team (lieutenant +0x1C0, count +0x1CC): the live persons crewed
    // under him.
    std::vector<std::size_t> team;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == core::EntityKind::Person && all[i].alive &&
            all[i].crew_leader_index1 == static_cast<std::uint32_t>(lead) + 1)
            team.push_back(i);
    // L202-L212: the lieutenant himself counts only while he is not dead
    // and has a current order (person +0x54).
    const core::OrderQueue* q = world_.orders().queue(lead);
    const bool lead_in = q && q->current() != nullptr;
    const int count = static_cast<int>(team.size()) + (lead_in ? 1 : 0);
    if (count == 0) return false;
    int& cyc = team_cycle_[n];
    if (cyc >= count) cyc = 0;   // L219
    const std::size_t who =
        lead_in ? (cyc == 0 ? lead : team[static_cast<std::size_t>(cyc - 1)])
                : team[static_cast<std::size_t>(cyc)];
    // L262-L266: vt+0x74 centres the view on his map point - drawn or not.
    float wx = 0.0f, wy = 0.0f;
    person_map_world(all[who], wx, wy);
    cam.set_focus(wx, wy);
    // L267-L320: his label is APPENDED, the deadline re-armed, the index
    // stepped.
    show_label(who);
    ++cyc;
    return true;
}

void StreetScreen::box_track(const FrameContext& fc,
                             const platform::InputFrame& in, bool armed) {
    // 0x709380 L610-L634. Held and moved (0x62F820), no order mode armed
    // (this[120] == -1): the box runs from the press point to the pointer.
    if (in.lmb_down && box_armed_ && !armed && !rooftop_.active() &&
        !city_plan_.active()) {
        // "Moved" is retail's pointer step: the mouse thread adds 2 px per
        // DirectInput count (0x765550 `+ 2 * dx`), so its smallest drag is
        // 2 px. A 1-px drift of a finer pointer during a press is not one -
        // it would empty the list the press just filled.
        if (std::fabs(in.mouse_x - box_x0_) >= 2.0f ||
            std::fabs(in.mouse_y - box_y0_) >= 2.0f)
            box_live_ = true;
        box_x1_ = in.mouse_x;
        box_y1_ = in.mouse_y;
        return;
    }
    const bool released = box_live_ && !in.lmb_down;
    box_armed_ = box_armed_ && in.lmb_down;
    box_live_ = false;
    if (!released) return;
    // 0x70DC10. L84-L156: without Ctrl the label list is emptied, then the
    // selection (each mark cleared, the list freed) and 0x70DA90(0) closes
    // the Order Box (UI-STREETSEL).
    if (!in.ctrl) {
        clear_labels();
        select_empty();
        box_.close();
    }
    const float bx0 = std::min(box_x0_, box_x1_);
    const float bx1 = std::max(box_x0_, box_x1_);
    const float by0 = std::min(box_y0_, box_y1_);
    const float by1 = std::max(box_y0_, box_y1_);
    // 0x5C6080: the hit-rects wholly inside the box; L200: at most 30.
    const auto& all = world_.entities().all();
    const int hg = human_gang_idx(world_);
    std::vector<std::size_t> toggled;   // the drag's own list (v52..v53)
    int hits = 0;
    for (std::size_t i = 0; i < all.size() && hits < kLabelBoxCap; ++i) {
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        if (!person_box(fc, i, x0, y0, x1, y1)) continue;
        if (static_cast<float>(x0) < bx0 || static_cast<float>(x1) >= bx1 ||
            static_cast<float>(y0) <= by0 || static_cast<float>(y1) >= by1)
            continue;
        show_label(i);
        ++hits;
        // UI-STREETSEL (L283-L297): a man of tag 0x1A..0x1F (0x712D30), not
        // 26 / 27, of the local gang: toggled once per drag (0x70C0D0(p, 0);
        // it takes only 28 / 29 / 31, live, not arrested), and the Order Box
        // opens at the mouse (0x70DA90(1)) - the drag's end point.
        const core::Entity& e = all[i];
        if (hg < 0 || e.gang != hg || e.raw_tag < 0x1A || e.raw_tag > 0x1F ||
            e.raw_tag == 26 || e.raw_tag == 27)
            continue;
        if (std::find(toggled.begin(), toggled.end(), i) == toggled.end()) {
            select_toggle(i);
            toggled.push_back(i);
        }
        box_scale_ = fc.wnd_scale;
        box_.size_from(assets_, fc.wnd_scale);
        box_.open_at(static_cast<int>(in.mouse_x), static_cast<int>(in.mouse_y),
                     street_client(fc),
                     hooks_.clock_rect ? hooks_.clock_rect() : OrderBox::ClockRect{},
                     fc.fb.w);
    }
}

void StreetScreen::draw_box(FrameContext& fc) const {
    // 0x7074E0 L134-L160: the box, 1 px, palette 255 (0x5D0430).
    if (!box_live_ || !assets_.pal) return;
    const int x0 = static_cast<int>(std::min(box_x0_, box_x1_));
    const int x1 = static_cast<int>(std::max(box_x0_, box_x1_));
    const int y0 = static_cast<int>(std::min(box_y0_, box_y1_));
    const int y1 = static_cast<int>(std::max(box_y0_, box_y1_));
    outline_rect(fc.fb, x0, y0, x1 - x0 + 1, y1 - y0 + 1, 1,
                 (*assets_.pal)[255]);
}

void StreetScreen::label_input(const FrameContext& fc, const ActionFrame& act,
                               const platform::InputFrame& in, bool armed,
                               double dt) {
    // 0x709380 in its own order: the deadline first (L119), then the keys.
    tick_labels(dt);
    for (const ActionEvent& e : act.events()) {
        // L449-L535: Esc empties the list (with the armed mode and the
        // selection, which the Esc ladder owns here).
        if (e.action == Action::Cancel) clear_labels();
        if (!(e.ctx & kCtxStreet)) continue;
        const int n = static_cast<int>(e.action) -
                      static_cast<int>(Action::TeamKey1);
        if (n >= 0 && n < 8 && !rooftop_.active() && !city_plan_.active())
            team_key(n, fc.cam);
    }
    box_track(fc, in, armed);
}

void StreetScreen::draw_person_chips(FrameContext& fc) {
    // 0x70E160 (from the street draw 0x7074E0 L77): the label LIST, nothing
    // else - it returns at once on an empty one. Per record: the person's
    // map point (0x7380D0), left = x - (w >> 1), top = y - h - 40; then the
    // records sorted by top, painted, and their rects kept for the press
    // test. The chip is HUD-scaled like the tooltip chip family; the 40 px
    // lift is a view distance and rides the street zoom.
    if (labels_.empty()) return;
    present::Framebuffer& fb = fc.fb;
    const int kWndScale = fc.wnd_scale;
    const auto& ui_font = assets_.ui_font;
    const auto& pal = assets_.pal;
    const auto& all = world_.entities().all();
    // A record whose person is gone (the slot reused or emptied) drops out.
    std::erase_if(labels_, [&](const PersonLabel& l) {
        return l.ent >= all.size() || all[l.ent].id != l.id ||
               all[l.ent].kind != core::EntityKind::Person;
    });
    const float cs = static_cast<float>(kWndScale);
    const int lh = ui_font ? ui_font->line_height(cs) : 8 * kWndScale;
    const auto width = [&](const std::string& t) {
        return ui_font ? ui_font->text_width(t, cs)
                       : static_cast<int>(t.size()) * 6 * kWndScale;
    };
    for (PersonLabel& l : labels_) {
        float sx = 0.0f, sy = 0.0f;
        map_point(fc, all[l.ent], sx, sy);
        const int w1 = width(l.line1), w2 = width(l.line2);
        l.w = chip_w(w1, w2);
        l.h = 2 * lh + 6 * kWndScale;
        l.x = static_cast<int>(sx) - (l.w >> 1);
        l.y = static_cast<int>(sy) - l.h -
              static_cast<int>(static_cast<float>(kLabelLift) * fc.cam.zoom());
    }
    // 0x70E160 L53-L72: ascending top (the lower label paints over).
    std::stable_sort(labels_.begin(), labels_.end(),
                     [](const PersonLabel& a, const PersonLabel& b) {
                         return a.y < b.y;
                     });
    // Street tier only (retail's street zoom is fixed).
    if (!(ui_font && pal) || fc.cam.zoom() < 0.75f) return;
    const Rgba cbg = (*pal)[253], crule = (*pal)[213], cink = (*pal)[134];
    for (const PersonLabel& l : labels_) {
        if (l.x > fb.w || l.y > fb.h || l.x + l.w < 0 || l.y + l.h < 0)
            continue;
        const int w1 = width(l.line1), w2 = width(l.line2);
        fill_rect_alpha(fb, l.x, l.y, l.w, l.h, cbg, 235);
        outline_rect(fb, l.x, l.y, l.w, l.h, 1, crule);
        // The wider line centres (0x70E340's split).
        const int x1 = w1 <= w2 ? l.x + (l.w - w1 - 6) / 2 + 3 : l.x + 3;
        const int x2 = w1 <= w2 ? l.x + 3 : l.x + (l.w - w2 - 6) / 2 + 3;
        ui_font->draw(fb, x1, l.y + 3, l.line1, cink, cs);
        ui_font->draw(fb, x2, l.y + 3 + lh, l.line2, cink, cs);
    }
}

// ---- input (part 2: moved verbatim from run()) ------------------------

std::size_t StreetScreen::selected_unit(const std::vector<std::size_t>& roster,
                                        int roster_sel) const {
    // The recode's "current selection" = the roster-selected unit
    // (the pulse-ring unit; the book command bar issues to the same
    // slot). The retail issue verbs walk the selection DROPPING dead
    // (0x38000000) / arrested (0x80) members first — the recode
    // equivalent resolves to SIZE_MAX and the armed click issues
    // nothing (silently, the retail empty-selection walk).
    // The man selected on the street first (UI-STREETSEL: the
    // list's first live man; the issue verbs walk the whole list).
    const std::size_t first = street_selection();
    if (first != SIZE_MAX) return first;
    if (roster.empty()) return SIZE_MAX;
    const std::size_t ei = roster[static_cast<std::size_t>(
        std::clamp(roster_sel, 0, static_cast<int>(roster.size()) - 1))];
    const auto& all = world_.entities().all();
    if (ei >= all.size()) return SIZE_MAX;
    const core::Entity& e = all[ei];
    if (!e.alive || e.arrested || e.custody) return SIZE_MAX;
    return ei;
}

void StreetScreen::arm_keys(const ActionFrame& act, PickMode& pick,
                            std::size_t actor, SimCommands& cmd,
                            UiCues& cues) {
    // A right-click disarms like Esc (the pan starting on the same
    // press proceeds normally; cancel-then-pan is the retail feel).
    // The disarm is 0x70DA90(0), which closes the Order Box too.
    if (act.fired(Action::Disarm, kCtxStreet) && pick_armed(pick)) {
        disarm(pick);
        std::printf("[armed] disarmed (right-click)\n");
    }
    // F1-F4 arm modes 0-3, End = mode 4 (STOP: issued immediately,
    // then auto-disarm — §2.2's per-frame issue + reset, so no
    // persistent mode-4 state exists here). Arming is unconditional
    // like the retail +0x1E0 write. Keys gate on the book like every
    // street-view key; the retail F5-F8 reader keys sit with the
    // reader.
    for (const ActionEvent& e : act.events()) {
        if (!(e.ctx & kCtxStreet)) continue;
        int m = -1;
        if (e.action == Action::ArmMode0) m = 0;
        if (e.action == Action::ArmMode1) m = 1;
        if (e.action == Action::ArmMode2) m = 2;
        if (e.action == Action::ArmMode3) m = 3;
        if (m >= 0) {
            pick = PickArmed{m};
            // The armed state shows as the retail target cursor
            // (Sprites.spr fr 21-24).
            std::printf("[armed] mode %d (%s) armed\n", m,
                        kArmedOrderModes[m].name);
        } else if (e.action == Action::StopSelection) {
            stop_selection(pick, actor, cmd, cues);
        }
    }
}

void StreetScreen::stop_selection(PickMode& pick, std::size_t actor,
                                  SimCommands& cmd, UiCues& cues) {
    // End / 417 set mode 4; the update's L640-643 then runs 0x4092B9 and
    // 0x70DA90(0) - the mode replaced and the box closed. Issued at once
    // here (retail: the next update).
    disarm(pick);
    // ArmedOrder_StopSelection 0x70D680: the dead / arrested men leave the
    // list, the stop goes to the rest (UI-STREETSEL), then every mark is
    // cleared and the list kept.
    const std::vector<std::size_t> men = issue_targets(actor);
    if (!men.empty()) {
        // Drop every order NOW (SimCommands::stop_unit).
        const int hgi = human_gang_idx(world_);
        const std::size_t hg =
            hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
        for (const std::size_t m : men) {
            cmd.stop_unit({static_cast<std::uint32_t>(hg),
                           static_cast<std::uint32_t>(m)});
            std::printf("[armed] stop -> entity %zu\n", m);
        }
        cues.play(UiCue::Click);
    } else {
        std::printf("[armed] stop: no live selection\n");
    }
    select_unmark();
}

// ---- UI-STREETSEL: the selection list (.1) -------------

bool StreetScreen::marked(std::uint32_t id) const {
    return std::find(sel_marks_.begin(), sel_marks_.end(), id) != sel_marks_.end();
}

void StreetScreen::select_toggle(std::size_t ent) {
    // 0x70C0D0(p, 0): tag 28 (unless +0x150 & 1, a field the recode does not
    // carry), 29 or 31, not arrested (+0x84 & 0x80), not dead (+0x24 &
    // 0x38000000). A marked man (+0x84 & 0x1F000) leaves the list (its first
    // entry naming him) and is unmarked; otherwise he is appended and marked.
    if (!live_member(ent)) return;
    const std::uint32_t id = world_.entities().all()[ent].id;
    if (marked(id)) {
        for (auto it = sel_list_.begin(); it != sel_list_.end(); ++it)
            if (it->ent == ent && it->id == id) {
                sel_list_.erase(it);
                break;
            }
        std::erase(sel_marks_, id);
        return;
    }
    sel_list_.push_back({ent, id});
    sel_marks_.push_back(id);
}

void StreetScreen::select_empty() {
    sel_list_.clear();
    sel_marks_.clear();
}

void StreetScreen::select_unmark() { sel_marks_.clear(); }

std::size_t StreetScreen::street_selection() const {
    const auto& all = world_.entities().all();
    for (const SelEntry& s : sel_list_)
        if (s.ent < all.size() && all[s.ent].id == s.id && live_member(s.ent)) return s.ent;
    return SIZE_MAX;
}

std::vector<std::size_t> StreetScreen::street_selection_list() const {
    const auto& all = world_.entities().all();
    std::vector<std::size_t> out;
    for (const SelEntry& s : sel_list_)
        if (s.ent < all.size() && all[s.ent].id == s.id && live_member(s.ent) &&
            std::find(out.begin(), out.end(), s.ent) == out.end())
            out.push_back(s.ent);
    return out;
}

std::vector<std::size_t> StreetScreen::street_marked() const {
    std::vector<std::size_t> out;
    for (const std::size_t e : street_selection_list())
        if (marked(world_.entities().all()[e].id)) out.push_back(e);
    return out;
}

std::vector<std::size_t> StreetScreen::issue_targets(std::size_t actor) {
    // The issue walks (0x70C780 L95-L110 and its siblings): a member who is
    // dead (+0x24 & 0x38000000) or arrested (+0x84 & 0x80) is unmarked and
    // removed from the list (0x40600A). A slot reused since (another id)
    // drops out the same way.
    const auto& all = world_.entities().all();
    std::erase_if(sel_list_, [&](const SelEntry& s) {
        const bool gone = s.ent >= all.size() || all[s.ent].id != s.id || !live_member(s.ent);
        if (gone) std::erase(sel_marks_, s.id);
        return gone;
    });
    if (!sel_list_.empty()) return street_selection_list();
    // REDUCTION (kept): an empty street list falls back to the
    // book's roster unit; retail's walk over an empty list issues nothing.
    if (actor == SIZE_MAX) return {};
    return {actor};
}

bool StreetScreen::live_member(std::size_t ent) const {
    const auto& all = world_.entities().all();
    if (ent >= all.size()) return false;
    const core::Entity& e = all[ent];
    const int hg = human_gang_idx(world_);
    // CLASS30-READERS: 0x70C0D0 compares 1Ch / 1Dh / 1Fh (@0x70C0DE-@0x70C0EA). The
    // gang's command object is class 30 (the recode's raw_tag-31 boss), so the
    // player never selects or orders his boss on the street.
    if (hg >= 0 && hg < 4 &&
        world_.designated_boss_index1(static_cast<std::size_t>(hg)) == ent + 1)
        return false;
    return e.kind == core::EntityKind::Person && e.alive && !e.arrested &&
           !e.custody && hg >= 0 && e.gang == hg &&
           (e.raw_tag == 28 || e.raw_tag == 29 || e.raw_tag == 31);
}

void StreetScreen::disarm(PickMode& pick) {
    pick = PickIdle{};
    box_.close();
}

void StreetScreen::esc_block() {
    box_.close();
    select_empty();
}

OrderBox::Rect StreetScreen::street_client(const FrameContext& fc) {
    const int S = fc.wnd_scale;
    return OrderBox::Rect{4 * S, WorldStripWindow::kBandH * S, fc.fb.w - 4 * S,
                          fc.fb.h - 4 * S};
}

bool StreetScreen::box_press(FrameContext& fc, const platform::InputFrame& in,
                             PickMode& pick, std::size_t actor,
                             SimCommands& cmd, UiCues& cues) {
    if (rooftop_.active() || city_plan_.active() || !box_.open()) return false;
    const int id = box_.hit(in.click_x, in.click_y, fc.wnd_scale);
    if (id == 0) return false;
    box_hover_t_ = -1.0;   // a press dismisses the caption (0x739130)
    // 0x709380 L757-778, each case after the 0x40745A click.
    if (id == OrderBox::kCancelId) {
        cues.play(UiCue::Click);
        disarm(pick);
        select_empty();   // L776-L778: each mark cleared, the list freed
        std::printf("[orderbox] cancel\n");
    } else if (OrderBox::press_mode(id) == 4) {
        stop_selection(pick, actor, cmd, cues);
    } else {
        cues.play(UiCue::Click);
        const int m = OrderBox::press_mode(id);
        pick = PickArmed{m};
        std::printf("[orderbox] mode %d (%s) armed\n", m,
                    kArmedOrderModes[m].name);
    }
    return true;
}

void StreetScreen::box_frame(const platform::InputFrame& in,
                             const PickMode& pick, double dt) {
    // L594-607: with the left button up and the box open, the armed mode's
    // button is the lit one (no state is ever 2 here).
    if (!box_.open()) {
        box_mode_ = -1;
    } else if (!in.lmb_down) {
        box_mode_ = armed_mode_of(pick);
    }
    // The caption: the hovered id's 400 ms arm (the strip's tooltip rule).
    const int h = (rooftop_.active() || city_plan_.active())
                      ? 0
                      : box_.hit(in.mouse_x, in.mouse_y, box_scale_);
    if (h != box_hover_) {
        box_hover_ = h;
        box_hover_t_ = 0.0;
    } else if (h != 0 && box_hover_t_ >= 0.0) {
        box_hover_t_ += dt;
    }
}

void StreetScreen::camera_input(FrameContext& fc,
                                const platform::InputFrame& in, float& zoom,
                                bool mouse_reversal) {
    present::Camera& cam = fc.cam;
    const present::Framebuffer& fb = fc.fb;
    const float wheel_oldz = zoom;
    zoom *= in.zoom_mul;
    if (zoom < 0.25f) zoom = 0.25f;
    if (zoom > 4.0f) zoom = 4.0f;
    cam.set_zoom(zoom);
    // QoL: the wheel zoom anchors at the CURSOR — the
    // world point under the pointer stays put (the modern
    // wheel contract; the wheel itself is already a recode
    // addition, so no retail semantic moves). The flip view
    // negates both screen axes (QA5-01 / world_to_screen), so
    // the anchor term carries the same negation. Keyboard
    // zoom (if any) and the clamped bounds are unchanged;
    // clamp_camera keeps the focus legal.
    if (zoom != wheel_oldz && in.mouse_x >= 0.0f && in.mouse_y >= 0.0f &&
        in.mouse_x < static_cast<float>(fb.w) &&
        in.mouse_y < static_cast<float>(fb.h)) {
        const float fd2 = cam.flipped() ? -1.0f : 1.0f;
        const float k = 1.0f / wheel_oldz - 1.0f / zoom;
        cam.set_focus(
            cam.x() + fd2 * (in.mouse_x - static_cast<float>(fb.w) * 0.5f) * k,
            cam.y() + fd2 * (in.mouse_y - static_cast<float>(fb.h) * 0.5f -
                             cam.centre_dy()) *
                          k);
    }
    // SP_MOUSE "Mouse Reversal" (I6): invert the drag-pan axes.
    const float rev = mouse_reversal ? -1.0f : 1.0f;
    // QA5-01: the flipped view negates both screen axes
    // relative to world axes (Camera::world_to_screen mirrors
    // the offset), so the raw screen-space pan deltas from
    // drag/arrow input need the same negation - otherwise the
    // grabbed point runs AWAY from the drag. This was the one
    // flip interaction path without the transform (pick and
    // wheel zoom are compensated).
    const float fdir = cam.flipped() ? -1.0f : 1.0f;
    cam.set_focus(cam.x() + rev * fdir * in.pan_x / zoom,
                  cam.y() + rev * fdir * in.pan_y / zoom);
}

bool StreetScreen::armed_click(FrameContext& ctx,
                               const platform::InputFrame& in, PickMode& pick,
                               std::size_t actor, float zoom, SimCommands& cmd,
                               UiCues& ui_cues) {
    (void)zoom;   // the pick no longer scales a radius
    if (!pick_armed(pick)) return true;   // Nothing armed
    // Armed clicks consume the world click. Retail routes
    // client clicks through the armed machines first (rotate pivot block
    // @0x70A0CB; armed orders 0x708470 -> ArmedOrder_IssueOnTarget
    // 0x70C6D0); the frame driver calls this only for an unclaimed press
    // with a pick armed (the retail hit-9 gate).
    const present::Framebuffer& fb = ctx.fb;
    const present::Camera& cam = ctx.cam;
    const core::World& world = world_;
    const auto pick_cell = [&](float px, float py,
                               const present::Framebuffer& pfb,
                               const present::Camera& pcam, int& cfc,
                               int& cfr) -> bool {
        return view->pick_cell(px, py, pfb, pcam, cfc, cfr);
    };
    const int armed_mode = armed_mode_of(pick);
    if (rotate_armed(pick)) {
        // §7 pivot pick: clicked cell -> its 5x5 block centre
        // (96*(c - c%5) + 240 map px per axis = cell c-c%5+2),
        // scroll target x quantised &~3, glide + pending flip
        // armed, input modal from the next frame.
        int fc = 0, fr = 0;
        // Retail takes the pointer's map point / 96 here with no
        // bounds test at all (0x709380 L874-877), so a press off the map
        // still glides; on the map the recode keeps its facade-aware pick.
        if (!pick_cell(in.click_x, in.click_y, fb, cam, fc, fr))
            view->screen_to_fine(in.click_x, in.click_y, fb, cam, fc, fr);
        {
            int bc = 0, br = 0;
            rotate_pivot_cell(fc, fr, bc, br);
            // The block centre's map point (96 (c - c%5) + 240 per
            // axis) through map_to_view - the old anchor + (48, 16) sat 48 px
            // left of and 65 px below it.
            float vx = 0.0f, vy = 0.0f;
            present::IsoView::cell_centre_view(bc, br, vx, vy);
            PickGlide glide;
            glide.tx = static_cast<int>(vx) & ~3;
            glide.ty = static_cast<int>(vy);
            glide.cx = static_cast<int>(cam.x()) & ~3;
            glide.cy = static_cast<int>(cam.y());
            glide.acc = 0.0;
            glide.pending_flip = true;
            // The click consumes the arm: Rotate -> Glide.
            pick = glide;
            ui_cues.play(ui::UiCue::Click);
            std::printf("[rotate] pivot cell %d,%d block %d,%d "
                        "glide %d,%d -> %d,%d\n",
                        fc, fr, bc, br, glide.cx, glide.cy,
                        glide.tx, glide.ty);
        }
    } else {
        // §2 armed order. Modes 0-2 take PERSON targets (the
        // nearest on-map person plot point within the pick
        // radius); mode 3 takes the CELL. The civilian gate
        // (0x70C6F1) rides target_gate.h armed_person_ok: true
        // neutrals deny-beep 0x408C01, and with the
        // identity model live an IDENTITY-UNKNOWN rival is a
        // civilian to the player's eyes — the gang-mark gate
        // the v0.13.59 port documented as waiting. Law (tags
        // 17-20) and the player's own staff (works-for-issuer)
        // stay valid retail object types.
        // A valid issue DISARMS and closes the Order Box -
        // 0x70C6D0 ends in 0x70DA90(0), and the mode-3 cell issue reaches
        // 0x708470 LABEL_152's 0x70DA90(0); invalid targets deny-beep
        // (0x408C01 returns first) and stay armed.
        const ArmedOrderMode& am = kArmedOrderModes[
            static_cast<std::size_t>(armed_mode)];
                            const int hgi = human_gang_idx(world);
        const std::size_t hg =
            hgi < 0 ? 0 : static_cast<std::size_t>(hgi);
        bool issued = false;
        bool denied = false;
        core::Order o;
        o.kind = am.kind;
        // UI-STREETSEL: the men the issue goes to (the street list, else the
        // roster fallback); `lead` stands for them in the person pick's skip.
        const std::vector<std::size_t> men = issue_targets(actor);
        const std::size_t lead = men.empty() ? SIZE_MAX : men.front();
        if (am.cell_target) {
            int fc = 0, fr = 0;
            // Off the facade / ground pick, retail's mode 3 takes
            // the pointer's map point / 96 (truncating) and tests only the
            // grid bounds (0x708470, the v61[120] == 3 arm), so the strip up
            // to one cell off the top / left edge targets the edge cell.
            bool on_map = pick_cell(in.click_x, in.click_y, fb, cam, fc, fr);
            if (!on_map && world.grid()) {
                view->screen_to_fine(in.click_x, in.click_y, fb, cam, fc, fr);
                on_map = fc >= 0 && fr >= 0 &&
                         fc < static_cast<int>(world.grid()->fine_width()) &&
                         fr < static_cast<int>(world.grid()->fine_height());
            }
            if (on_map) {
                o.dest_col = static_cast<std::uint16_t>(fc);
                o.dest_row = static_cast<std::uint16_t>(fr);
                issued = lead != SIZE_MAX;
            } else {
                denied = true;
            }
        } else {
            // Person pick: the drawn person under the press, never the
            // actor himself - the sprite 0x708470 takes from the compose's
            // hit list (0x5C6010) and hands to 0x70C6D0. (the old
            // pick measured from cell_to_iso + (48, 16), a point some 80 px
            // from where the man is drawn)
            const auto& all = world.entities().all();
            const std::size_t victim =
                person_at(ctx, in.click_x, in.click_y, lead);
            if (victim == SIZE_MAX) {
                denied = true;   // nothing under the cursor
                std::printf("[armed] deny: no person target at "
                            "%.0f,%.0f\n",
                            in.click_x, in.click_y);
            } else {
                const core::Entity& t = all[victim];
                if (!game::armed_person_ok(t, hgi)) {
                    // Civilian gate 0x70C6F1 + the identity
                    // gang-mark arm: unknown rivals read as
                    // civilians and deny alike.
                    denied = true;
                    std::printf("[armed] deny: %s target "
                                "(entity %zu)\n",
                                t.gang >= 0 ? "identity-unknown"
                                            : "civilian",
                                victim);
                } else if (lead != SIZE_MAX) {
                    o.dest_col = t.fine_col;
                    o.dest_row = t.fine_row;
                    o.target_id = t.id;
                    o.target_index1 =
                        static_cast<std::uint32_t>(victim) + 1;
                    issued = true;
                }
            }
        }
        if (issued) {
            // PLANNING: armed issues book into the week plan
            // exactly like the order-book paths (SimCommands'
            // one planning-vs-live routing; the row's entity
            // sub-command id).
            // UI-STREETSEL: 0x6DA370 hands the order to the whole list.
            // REDUCTION (named): retail groups the list by crew head (a
            // tag-29 man's +0xBC, else himself) and issues once per head
            // with his selected crew (0x404E35); the recode issues the same
            // order to each listed man, as its one-man path always did.
            for (const std::size_t m : men) {
                cmd.issue_armed_order(
                    {static_cast<std::uint32_t>(hg),
                     static_cast<std::uint32_t>(m), o});
                std::printf("[armed] %s -> entity %zu target %u "
                            "dest %u,%u%s\n",
                            am.name, m, o.target_index1,
                            o.dest_col, o.dest_row,
                            world.planning() ? " (planned)" : "");
            }
            ui_cues.play(ui::UiCue::Click);
            // The issue tail (0x70C780 L118-L131): every mark cleared, the
            // list kept; then 0x70DA90(0).
            select_unmark();
            disarm(pick);
        } else if (denied) {
            ui_cues.play(ui::UiCue::Invalid);   // deny beep 0x408C01
        } else {
            // No live selection: the retail verbs walk an empty
            // selection - nothing issues, no beep, stay armed.
            std::printf("[armed] no live selection - click "
                        "ignored\n");
        }
    }
    return true;
}

void StreetScreen::world_click(FrameContext& ctx,
                               const platform::InputFrame& in, ChipState& chip,
                               BizPopupWindow& popup, bool qa_diag) {
    const present::Framebuffer& fb = ctx.fb;
    const present::Camera& cam = ctx.cam;
    const core::World& world = world_;
    const auto pick_cell = [&](float px, float py,
                               const present::Framebuffer& pfb,
                               const present::Camera& pcam, int& cfc,
                               int& cfr) -> bool {
        return view->pick_cell(px, py, pfb, pcam, cfc, cfr);
    };
    const WorldQueries& wq = wq_;
    const auto& econ = assets_.econ;
    const auto& tip_font = assets_.tip_font;
    const auto& ui_font = assets_.ui_font;
    Selection& sel = ctx.sel;
    BizPopupWindow& biz_popup = popup;
    auto& biz = popup.state;
    // 0x709380 L610-L628: this press anchors the drag box (0x765920).
    box_armed_ = !rooftop_.active() && !city_plan_.active();
    box_live_ = false;
    box_x0_ = box_x1_ = in.click_x;
    box_y0_ = box_y1_ = in.click_y;
    // 0x708470: a live chip takes the press first (L89-L103); else a drawn
    // person under it comes before the cell (the sprite owner, L230-L415) -
    // his label, and the cell is not picked.
    if (!(chip.active && ui::point_in_rect(in.click_x, in.click_y, chip.x,
                                           chip.y, chip.w, chip.h)) &&
        person_click(ctx, in.click_x, in.click_y, in.ctrl))
        return;
    // Two-click open (0x754420): chip hit or same-cell re-click
    // opens the popup; a fresh cell arms the chip.
    bool open_popup = false;
    int fc = 0, fr = 0;
    if (chip.active && ui::point_in_rect(in.click_x, in.click_y, chip.x, chip.y, chip.w, chip.h)) {
        fc = chip.fc;                 // chip acts as a button
        fr = chip.fr;
        open_popup = true;
    } else if (!pick_cell(in.click_x, in.click_y, fb, cam, fc,
                          fr)) {
        sel.active = false;
        chip.active = false;
    } else if (chip.active && fc == chip.fc && fr == chip.fr) {
        open_popup = true;            // re-click latch 0x7B3B78
    } else if (econ) {
        // Arm the chip: name pick per tooltip_build §9.4.
        auto info = make_cell_info(*world.grid(), *econ, fc, fr,
                                   world.economy());
        if (info) {
            std::string label = !info->kind_name.empty()
                                    ? info->kind_name
                                : !info->type_text.empty()
                                    ? info->type_text
                                    : "Unknown";
            // Chip name gate (plan-view chip 0x754570 +
            // map tooltip 0x708EA0): business/
            // building names print "Unknown" until scouted —
            // the same vt+0x90(playerGang) predicate as the
            // panel title.
            {
                const core::Cell* kc = world.grid()->at(
                    static_cast<std::uint32_t>(fc),
                    static_cast<std::uint32_t>(fr));
                if (kc)
                    kc = game::resolve_master(*world.grid(), *kc);
                if (kc &&
                    (kc->is_business() || kc->type == 2 ||
                     kc->type == 4) &&
                    !wq.biz_known(kc))
                    label = "Unknown";
            }
            // Size with the same tooltip font the chip draws in.
            const SprFont* cf =
                tip_font ? &*tip_font
                         : (ui_font ? &*ui_font : nullptr);
            const int tw = hud_text_width(cf, label, 2);
            const int lh = hud_line_height(cf, 2);
            chip.w = tw + 12;
            chip.h = lh + 8;
            chip.x = std::clamp(
                static_cast<int>(in.click_x) - chip.w / 2, 0,
                std::max(0, fb.w - chip.w));
            chip.y = std::clamp(
                static_cast<int>(in.click_y) - chip.h - 5, 0,
                std::max(0, fb.h - chip.h));
            chip.fc = fc;
            chip.fr = fr;
            chip.label = std::move(label);
            chip.expire = 4.0;        // the 4000 ms deadline
            chip.active = true;
        } else {
            sel.active = false;
            chip.active = false;
        }
    }
    if (open_popup && econ) {
        auto info = make_cell_info(*world.grid(), *econ, fc, fr,
                                   world.economy());
        if (info) {
            // QA diagnostic (script runs only): the resolved
            // pick + its knownness state.
            if (qa_diag) {
                const core::Cell* dbg = world.grid()->at(
                    static_cast<std::uint32_t>(fc),
                    static_cast<std::uint32_t>(fr));
                const core::Cell* dbgm =
                    dbg ? game::resolve_master(*world.grid(), *dbg)
                        : nullptr;
                std::printf(
                    "[qa] inspect %d,%d -> master %u,%u type %u "
                    "mask %u\n",
                    fc, fr, dbgm ? dbgm->fine_col : 0,
                    dbgm ? dbgm->fine_row : 0,
                    dbgm ? dbgm->type : 0,
                    dbgm ? dbgm->known_mask : 0);
            }
            biz_popup.attach_owner(*info, fc, fr);
            sel.active = true;
            sel.fc = fc;
            sel.fr = fr;
            sel.info = *info;
            sel.location = world.location_text(fc, fr);
            // Fresh target: any pending rate/confirm page is
            // discarded (the original destroys + re-creates
            // the panel).
            biz.mode = 1;
            biz.status.clear();
            biz.confirm_text.clear();
        } else {
            sel.active = false;
        }
        chip.active = false;
    }
}

void StreetScreen::view_input(FrameContext& fc, const ActionFrame& act,
                              platform::InputFrame& in, bool book_open,
                              bool playing, bool window_hit, double dt) {
    const present::Framebuffer& fb = fc.fb;
    const int kWndScale = fc.wnd_scale;
    // Space swaps the full-screen view (street 0x709380 L366-394 ->
    // the Rooftop on the camera point; Rooftop 0x754E30 L184-207 ->
    // the Street at the view centre). While the Rooftop is up it
    // owns the client: a 104-armed press opens the Street on the
    // footprint centre (0x753FD0), the drag pans it (0x753C80), and
    // the street machines below never see the frame's pointer.
    // Insert forces 102 on the street / Rooftop
    // (byte_8FCCE2: 0x709380 L402 / 0x754E30 L157); on the plan,
    // Home / PgUp arm the rooftop / street footprint (0x4EC770
    // L57-68). The plan has no Space swap.
    if (!book_open && playing) {
        if (!city_plan_.active() &&
            act.fired(Action::CityPlanKey, kCtxStreet))
            hooks_.open_city_plan();
        else if (city_plan_.active() &&
                 act.fired(Action::FootprintRooftopKey, kCtxStreet))
            city_plan_.toggle_footprint(true);
        else if (city_plan_.active() &&
                 act.fired(Action::FootprintStreetKey, kCtxStreet))
            city_plan_.toggle_footprint(false);
    }
    if (!book_open && playing && !city_plan_.active() &&
        act.fired(Action::ViewSwap, kCtxStreet)) {
        if (rooftop_.active()) {
            int wx = 0, wy = 0;
            rooftop_.centre_world(fb.w, fb.h, kWndScale, wx, wy);
            hooks_.close_rooftop(wx, wy);
        } else {
            hooks_.open_rooftop();
        }
    }
    if (city_plan_.active() && !book_open) {
        if (in.clicked && !window_hit && world_.grid()) {
            int wx = 0, wy = 0;
            const auto pr = city_plan_.click(*world_.grid(), in.click_x,
                                             in.click_y, kWndScale, wx, wy);
            if (pr == CityPlanWindow::Press::OpenStreet)
                hooks_.leave_city_plan(false, wx, wy);
            else if (pr == CityPlanWindow::Press::OpenRooftop)
                hooks_.leave_city_plan(true, wx, wy);
        }
        if (city_plan_.active() && world_.grid())
            city_plan_.tick(*world_.grid(), dt, in.mouse_x, in.mouse_y,
                            in.rmb_down, fb.w, fb.h, kWndScale);
        in.clicked = false;
        in.right_clicked = false;
        in.pan_x = 0.0f;
        in.pan_y = 0.0f;
        in.zoom_mul = 1.0f;
    }
    if (rooftop_.active() && !book_open) {
        if (in.clicked && !window_hit) {
            int wx = 0, wy = 0;
            if (rooftop_.legends.click(in.click_x, in.click_y, kWndScale)) {
                in.clicked = false;
            } else if (rooftop_.click(in.click_x, in.click_y, kWndScale, wx, wy))
                hooks_.close_rooftop(wx, wy);
        }
        if (rooftop_.active() && world_.grid())
            rooftop_.tick(*world_.grid(), dt, in.mouse_x, in.mouse_y,
                          in.rmb_down, fb.w, fb.h, kWndScale);
        in.clicked = false;
        in.right_clicked = false;
        in.pan_x = 0.0f;
        in.pan_y = 0.0f;
        in.zoom_mul = 1.0f;
    }
}

void StreetScreen::view_swap(const FrameContext& fc, const platform::InputFrame& in,
                             PickMode& pick) {
    const bool up = !rooftop_.active() && !city_plan_.active();
    if (up == street_up_) return;
    street_up_ = up;
    if (!up) {
        // 0x707460: with the selection list non-empty (+0x2E8, the list's own
        // count), this[103] / [104] / [120] go to dword_9008C8 / 9008CC /
        // 9008BC. The window then dies: its box, its armed mode (this[120];
        // a rotate arm or glide is left alone), the label list +0x1D0, the
        // drag box and the team-key cycles +0x1F4.
        if (!sel_list_.empty()) {
            saved_box_x_ = box_.x();
            saved_box_y_ = box_.y();
            saved_mode_ = armed_mode_of(pick);
        }
        box_.close();
        box_mode_ = -1;
        if (armed_mode_of(pick) >= 0) pick = PickIdle{};
        clear_labels();
        box_armed_ = box_live_ = false;
        for (int& c : team_cycle_) c = 0;
        return;
    }
    // 0x7073D0 (the new window's re-layout): only while the list is not
    // empty, 0x70DA90(1) at the mouse, then x / y / the mode from the saved
    // values (a saved x of -1 leaves the box closed again).
    if (sel_list_.empty()) return;
    box_scale_ = fc.wnd_scale;
    box_.size_from(assets_, fc.wnd_scale);
    box_.open_at(static_cast<int>(in.mouse_x), static_cast<int>(in.mouse_y),
                 street_client(fc),
                 hooks_.clock_rect ? hooks_.clock_rect() : OrderBox::ClockRect{}, fc.fb.w);
    box_.place(saved_box_x_, saved_box_y_);
    // Modes 0..3 are the F1-F4 arms; 4 (Flee) is the recode's at-once stop,
    // never left standing, and -1 is none.
    if (saved_mode_ >= 0 && saved_mode_ <= 3)
        pick = PickArmed{saved_mode_};
    else if (armed_mode_of(pick) >= 0)
        pick = PickIdle{};
}

void StreetScreen::glide_step(PickMode& pick, double dt,
                              present::Camera& cam) {
    // Exponential ease-out toward the pivot block centre, stepped at
    // the retail per-present cadence (a 60 Hz accumulator - vsync'd
    // retail stepped once per present; dt-scaling keeps the speed on
    // high-refresh displays). Per axis step = (|remaining|>>2)+1 px,
    // x floored at 4 px and quantised &~3 (armed_orders.h, exact).
    // Rendering and the sim continue - it is just a fast scroll with
    // input eaten (the frame driver's modal gate). At arrival (0x707FAD)
    // the pending flip toggles; the recode camera's focus is a NORMAL-
    // frame world point in both modes, so the retail scroll remap
    // (0x4045A7 -> 0x738070 with the OLD flag) is inherent in
    // set_flipped - the pivot block stays centred through the
    // toggle, and the QA5-01 pan negation composes untouched (it
    // reads cam.flipped() per frame).
    PickGlide* gl = std::get_if<PickGlide>(&pick);
    if (!gl) return;
    PickGlide g = *gl;   // the flight's working copy
    bool arrived = false;
    g.acc += dt;
    int steps = static_cast<int>(g.acc * 60.0);
    g.acc -= static_cast<double>(steps) / 60.0;
    // Stall guard: after a long hitch, burst at most 8 steps so
    // the flight stays visible (never a teleport).
    if (steps > 8) steps = 8;
    while (steps-- > 0 && !arrived) {
        const int dx = g.tx - g.cx;
        const int dy = g.ty - g.cy;
        if (dx != 0) {
            const int s = glide_step_x(dx < 0 ? -dx : dx);
            g.cx += dx < 0 ? -s : s;
        }
        if (dy != 0) {
            const int s = glide_step_y(dy < 0 ? -dy : dy);
            g.cy += dy < 0 ? -s : s;
        }
        if (g.cx == g.tx && g.cy == g.ty) {
            arrived = true;
            if (g.pending_flip) {
                g.pending_flip = false;
                cam.set_flipped(!cam.flipped());
                std::printf("[rotate] arrived %d,%d - flip -> "
                            "%s\n",
                            g.tx, g.ty,
                            cam.flipped() ? "FLIPPED" : "NORMAL");
            }
        }
    }
    cam.set_focus(static_cast<float>(g.cx), static_cast<float>(g.cy));
    if (arrived)
        pick = PickIdle{};
    else
        *gl = g;
}

// The Esc ladder's PickMode verb (moved verbatim).
void StreetScreen::cancel_pick(PickMode& pick) {
    pick = PickIdle{};
    std::printf("[armed] disarmed (esc)\n");
}

// The street's session keys, moved verbatim from the frame driver.
void StreetScreen::session_keys(const ActionFrame& act,
                                const platform::InputFrame& in,
                                bool book_open, bool autoplay,
                                const std::string& session_restart_pick,
                                present::IsoView* view_ptr,
                                SimCommands& cmd) {
    const core::World& world = world_;
    // Clock speed input (0x74E2C0): `]`/`.` step up, `[`/`,` step
    // down (the recode +/- pair is gone). All clock input
    // is disabled while the management book is up.
    if (!book_open) {
        const int speed_step = act.count(Action::SpeedUp, kCtxStreet) -
                               act.count(Action::SpeedDown, kCtxStreet);
        if (speed_step)
            cmd.set_speed(
                {world.scheduler().speed_level() + speed_step});
    }
    // (2.12): the LMB+RMB chord. The main tick
    // 0x62D850 calls 0x74E470 while dword_7B3B70 (LMB held) AND
    // dword_7B3B74 (RMB held) and the speed byte city+0x16D8 >= 5
    // (multipliers 8/10 = levels 3/4); single-player 0x74E470 sets
    // the speed index ctrl+0x50 = 0 and the byte = 1 (1X). No
    // book / window gate in retail. Not in autoplay soaks (the
    // msg_reader arrival-slam precedent: they hold fast-forward).
    if (act.fired(Action::SpeedSlam) && !autoplay &&
        world.scheduler().tick_scale() >= 5)
        cmd.set_speed({0});
    // The retail P pause key (0x709380: DIK 0x19 -> 0x46AF90),
    // street-only (the binding's ctx). The recode Space
    // pause is gone — retail's street Space swaps street/rooftop
    // view (0x709380 DIK 0x39), the view builds; until then
    // the street Space is unbound (the book map keeps its Space).
    for (int n = act.count(Action::PauseToggle,
                           book_open ? kCtxBook : kCtxStreet);
         n > 0; --n)
        cmd.set_paused({!world.scheduler().paused()});
    // W19-5 restart wrappers: live only on the
    // outcome overlay — R re-runs the SESSION'S OWN city fresh
    // (retail 0x7047D0 "Restart this City": the stored start
    // snapshot; seeded new:<seed> picks replay the same generated
    // map), G rolls a new city on the current settings (0x7045F0
    // "Start a new City" — corrected the swapped
    // labels; the same verbs as the Game Options Quit panel).
    if (world.outcome() != core::Outcome::None && !book_open)
        for (const ActionEvent& e : act.events()) {
            if (!(e.ctx & kCtxStreet)) continue;
            if (e.action == Action::RestartSame &&
                !session_restart_pick.empty()) {
                std::printf("[outcome] play again -> %s\n",
                            session_restart_pick.c_str());
                hooks_.restart_same();
            } else if (e.action == Action::RestartNew) {
                std::printf("[outcome] next city -> fresh map\n");
                hooks_.restart_new();
            }
        }
    // The cheat matcher (see the state block) — the retail
    // 0x62D850 gate ran only while no chat line owned the queue;
    // the recode gates on the book the same way. Uppercase only,
    // exactly the shipped table.
    if (!book_open)
        for (char kc : in.text) {
            if (kc == kCheatHanson[cheat_pos]) {
                if (kCheatHanson[++cheat_pos] == '\0') {
                    cheat_pos = 0;
                    const int hgi = human_gang_idx(world);
                    if (hgi >= 0) {
                        cmd.cheat_cash(
                            {static_cast<std::uint32_t>(hgi), 50000});
                        std::printf("[cheat] I LOVE HANSON: "
                                    "treasury set to $50,000\n");
                    }
                }
            } else {
                cheat_pos = 0;   // 0x62D850: plain reset on miss
            }
        }
    // The recode T (territory overlay) and F (rotate arm)
    // keys are gone — no retail hotkey exists for either (§9);
    // retail reaches them through the street strip (layer bit
    // 0x800 / widget 108, the strip actions above).
    {
        // The retail B "lower buildings" key
        // (0x709380 DIK 0x30), driving the recode's cut-away wedge,
        // street-only (the binding's ctx). The recode V
        // alias is gone.
        const bool vt = act.fired(Action::ViewToggle,
                                  book_open ? kCtxBook : kCtxStreet);
        if (vt) {
            // View button: rooftop <-> cut-away ("see inside") wedge.
            view_ptr->set_cutaway(!view_ptr->cutaway());
        }
    }
}

}  // namespace goc::game::ui
