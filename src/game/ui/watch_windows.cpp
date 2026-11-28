#include "game/ui/watch_windows.h"

#include <algorithm>
#include <string>
#include <utility>

#include "core/entity/entity.h"
#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "game/pixel_font.h"
#include "game/ui/book/hire_page.h"
#include "game/ui/chrome.h"
#include "game/ui/scaled_blit.h"
#include "game/ui/watch_window.h"
#include "game/world_queries.h"
#include "platform/sdl/sdl_platform.h"
#include "present/camera/camera.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui {

using assets::Rgba;

// The follow view's camera focus. Retail's follow step 0x4A9380
// L113-L135 scrolls to his map point (96 * cell + sub) as the centring
// 0x737F20 does, but 48 px further: scrollY = (wy - wx) / 2 - h / 2 - 96
// (flipped + h / 2 + 192), so through 0x7380D0 his map point sits 48 view px
// BELOW the client centre in both modes and his body fills the middle. The
// recode's flipped camera turns about the focus, so the focus is the point
// 48 px above him plain and 48 px below him flipped. (The old focus was his
// plot line, 38 px below the map point: he stood 86 px too high.) Recorded
// reductions: retail also clears bit 0 of the scroll x (& ~1), not modelled;
// the client centre is the recode's (the view area under the strip).
void WatchWindows::follow_focus(const core::Entity& e, bool flipped,
                                float& wx, float& wy) {
    present::IsoView::cell_to_view(e.fine_col, e.fine_row, e.sub_x, e.sub_y,
                                   wx, wy);
    wy += flipped ? 48.0f : -48.0f;
}

// The window's own flip (0x4A9380 L80-L111, run by the watch
// window's draw 0x4A8D10 every frame in street mode, before the compose
// takes this[79]). The four neighbours of his cell are asked for a built
// cell (vt+0x20 != 0; 0x664D50 returns no cell off the map), in this order,
// each hit writing the flag: col - 1 -> 1, col + 1 -> 0, row + 1 -> 1,
// row - 1 -> 0 (the last hit wins). With no hit at all, the same four at
// distance 2; with none there either, the flag keeps its value. The cell
// asked is follow_target's.
bool WatchWindows::follow_flip(const core::CityGrid& grid, int col, int row,
                               bool flipped) {
    const auto built = [&](int c, int r) {
        if (c < 0 || r < 0) return false;
        const core::Cell* cell =
            grid.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
        return cell != nullptr && cell->type != 0;
    };
    for (int dist = 1; dist <= 2; ++dist) {
        bool hit = false;
        if (built(col - dist, row)) { flipped = true; hit = true; }
        if (built(col + dist, row)) { flipped = false; hit = true; }
        if (built(col, row + dist)) { flipped = true; hit = true; }
        if (built(col, row - dist)) { flipped = false; hit = true; }
        if (hit) break;
    }
    return flipped;
}

// The object whose position the follow step asks.
// 0x4A9DA0 (run by the window's update 0x4A97F0 and by SetTarget 0x4A91C0)
// derives this[86] from the watched object this[82] by its tag byte +10:
// 28 -> himself, 29 -> his +0xBC (+188), 31 -> himself when his +0xC0
// (+192) is himself, else his +0xBC; any other tag -> none. 0x4A9380
// L69-L81 then takes the position of this[86]'s +0x154 (the gangster
// class's car slot, 0x4C5810) in place of the watched man's when this[86]
// is in the normal state ((+0x24 & 0x38000000) == 0), has an order holder
// (+0x54) and its current goal is (10, phase 2) - riding hidden in the car
// (0x460AE0 case 2). Both the flip test and the scroll (L121-L143) use it.
// The recode's +0xBC is squad_leader1 and +0xC0 crew_head_of, as
// OrderSystem::bout_head_of reads them; goal (10, 2) is `aboard` with a
// bound car.
std::size_t WatchWindows::follow_target(const std::vector<core::Entity>& all,
                                        std::size_t man) {
    if (man >= all.size()) return man;
    const core::Entity& e = all[man];
    const auto me1 = static_cast<std::uint32_t>(man) + 1;
    std::uint32_t who1 = 0;
    switch (e.raw_tag) {
        case 28: who1 = me1; break;
        case 29: who1 = e.squad_leader1; break;
        case 31:
            who1 = core::crew_head_of(all, me1) == me1 ? me1 : e.squad_leader1;
            break;
        default: break;
    }
    if (who1 == 0 || who1 > all.size()) return man;
    const core::Entity& v = all[who1 - 1];
    if (v.kind != core::EntityKind::Person || !v.alive || !v.aboard)
        return man;
    if (v.vehicle_index1 == 0 || v.vehicle_index1 > all.size()) return man;
    return v.vehicle_index1 - 1;
}

// The mini map's camera. 0x4A9380's +332 arm (L41-57) reads the
// same position as the street arm (his, or the car of this[86] while that
// man rides in it: follow_target) and writes this[68] / this[69] as rooftop
// map px: 20 * cell + sub / 5 - view / 2, with the view size from vt+0x6C
// (the client less the strip). It runs every frame: the map stays centred on
// him and has no scroll or clamp of its own. The flip this[79] is not
// touched in this mode.
void WatchWindows::mini_map_camera(const core::Entity& at, int vw, int vh,
                                   int& cam_x, int& cam_y) {
    cam_x = 20 * static_cast<int>(at.fine_col) + at.sub_x / 5 - vw / 2;
    cam_y = 20 * static_cast<int>(at.fine_row) + at.sub_y / 5 - vh / 2;
}

// 0x7368C0 L55-62, the base window's colour cycle: past the
// deadline this[58], it is re-armed 400 ms from now and this[54] steps
// through this[55..] (177, 182) until the -1 stop (this[57]) wraps it to 0.
void WatchWindows::tick(double dt) {
    clock_ += dt;
    for (WatchWin& w : wins) {
        w.blink_left -= dt;
        if (w.blink_left < 0.0) {
            w.blink_left = 0.4;
            w.blink = w.blink == 0 ? 1 : 0;
        }
    }
}

// The Change View client, 0x4A9F60 (4,601 bytes
// U14). It is the Rooftop view's draw 0x756FE0 cut down, over the same map
// tables (map+500 roofs, +503 templates, +522 the rail LUT, +532 the colour
// binding, +183 the rail block) and the same passes, so it renders through
// present::RooftopView with:
//  * no filter layers (no tint chain, event icons, territory planes or
//    legend) and no flash / footprint tail;
//  * no medborders ring: every off-map cell is the black COLORFILL
//    (L237-246);
//  * the watched man's marker (L606-613): 8x8, 2 px, the cycle colour.
// The client origin is this[46] / this[47] after the strip (0x4A8D10
// L34-35), clipped to the client below the strip (this[42..45], top +
// this[93]). The map is drawn in design px and scaled by S.
// Recorded reductions:
//  * retail's cell loop splits the camera with plain div() (this[89] /
//    this[90], its margin cells, are 0 in this class): for a camera in
//    (-20, 0) the first column / row blits its tile with a negative source
//    offset, which statics cannot settle. The recode floors (the Rooftop's
//    rule); every other camera draws the same cells;
//  * as the Rooftop: the 0x5D8160 position step on each drawn person, the
//    tram nudge, and the map[1466] gate on the mobile passes.
void WatchWindows::draw_mini_map(present::Framebuffer& fbr, int S, WatchWin& w,
                                 const core::Entity& at,
                                 const core::Entity& watched, int cx0,
                                 int my0, int clip_b) {
    if (!world_.grid()) return;
    const int vw = w.cw, vh = w.ch - kStripH;
    if (vw <= 0 || vh <= 0) return;
    present::RooftopArt art;
    art.roofs = assets_.roof_tiles ? &*assets_.roof_tiles : nullptr;
    art.templates = assets_.templates ? &*assets_.templates : nullptr;
    art.dots = assets_.dots_bank ? &*assets_.dots_bank : nullptr;
    art.hq = assets_.hq_bank ? &*assets_.hq_bank : nullptr;
    art.medmap = assets_.medmap_bank ? &*assets_.medmap_bank : nullptr;
    art.pal = assets_.pal ? &*assets_.pal : nullptr;
    present::RooftopFrame f;
    mini_map_camera(at, vw, vh, f.cam_x, f.cam_y);
    f.local_gang = human_gang_idx(world_);
    f.borders = false;
    f.marker = &watched;
    f.marker_colour = w.blink == 0 ? present::RooftopFrame::kMarkerColour0
                                   : present::RooftopFrame::kMarkerColour1;
    w.wfb.w = vw;
    w.wfb.h = vh;
    w.wfb.px.assign(static_cast<std::size_t>(vw) * vh, Rgba{0, 0, 0, 255});
    const present::RooftopView view(*world_.grid(), art);
    view.render(w.wfb, 0, 0, vw, vh, f, &world_.entities().all());
    for (int yy = 0; yy < vh * S; ++yy) {
        const int dy = my0 + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        const Rgba* src = w.wfb.px.data() + static_cast<std::size_t>(yy / S) * vw;
        Rgba* row = fbr.px.data() + static_cast<std::size_t>(dy) * fbr.w;
        for (int xx = 0; xx < vw * S; ++xx) {
            const int dx = cx0 + xx;
            if (dx < 0 || dx >= fbr.w) continue;
            row[dx] = src[xx / S];
        }
    }
}

WatchWindows::StripStates WatchWindows::strip_states(const core::World& world,
                                                     std::size_t watched) {
    // 0x4A9DA0 (run by the update 0x4A97F0 through 0x402E41).
    StripStates st;
    const auto& all = world.entities().all();
    if (watched >= all.size()) return st;
    const core::Entity& e = all[watched];
    const auto me1 = static_cast<std::uint32_t>(watched) + 1;
    std::uint32_t who1 = 0;
    switch (e.raw_tag) {
        case 28: who1 = me1; break;
        case 29: who1 = e.squad_leader1; break;
        case 31:
            who1 = core::crew_head_of(all, me1) == me1 ? me1 : e.squad_leader1;
            break;
        default: break;
    }
    if (who1 == 0 || who1 > all.size()) return st;
    st.man = who1 - 1;
    const core::Entity& m = all[st.man];
    const int hg = human_gang_idx(world);
    if (hg < 0 || m.gang != hg || m.arrested || m.custody) return st;
    const core::OrderQueue* q = world.orders().queue(st.man);
    const core::Order* cur = q ? q->current() : nullptr;
    if (!cur) return st;
    if (cur->kind != core::OrderKind::ReturnToBase) st.s102 = 0;
    st.s103 = cur->kind == core::OrderKind::Stand ? 1 : 0;
    if (m.aboard && m.vehicle_index1 != 0) st.s104 = 0;
    return st;
}

// SetTarget 0x4A91C0 L51-78. A target whose tag byte is 0x1B..0x1F
// and whose +0x84 & 0x1F is the local gang (game+1285) gets the band built
// (0x40538A -> 0x4AB250); any other gets this[93] = 0. Read per frame here
// (retail settles it at the retarget; a man changes gang only by dying or
// being sacked, which closes or keeps the window - recorded reduction).
// Not ported (core, note): for a rival 27..31 in single player whose
// gang is AI (city+1532+g), the same arm sets his +0x84 bit 0x800000.
bool WatchWindows::has_band(const core::World& world, std::size_t watched) {
    const auto& all = world.entities().all();
    if (watched >= all.size()) return false;
    const core::Entity& e = all[watched];
    const int hg = human_gang_idx(world);
    return e.kind == core::EntityKind::Person && e.raw_tag > 0x1A &&
           e.raw_tag <= 0x1F && hg >= 0 && e.gang == hg;
}

// 0x4AB480 (run first by SetTarget) sizes the panel: rows for a
// local-gang 26 / 27 (Intelligence alone) or 28..31 (eleven); +420 = 0
// otherwise, so the right press opens nothing. 0x4AB670 writes the rows:
// the label, then 0x4ABAF0's stars of the byte (+128 >> 4 for
// Intelligence, +172 + i >> 2 for the rest, through the 16-entry table
// 1,2,2,3,3,4,4,5,6,7,8,8,8,9,10,10 of half stars): a full star is glyph
// 142, a trailing half 141. The row order and bytes are the hire page's
// keys 0..10 (0x602560; Organization +181, Business +175, Firearms +179,
// Fists +173, Knives +180, Arson +172, Explosives +177, Intimidation
// +178, Driving +174, Stealth +176).
std::vector<std::pair<std::string, std::string>> WatchWindows::skills_lines(
    const core::World& world, std::size_t watched) {
    std::vector<std::pair<std::string, std::string>> out;
    const auto& all = world.entities().all();
    if (watched >= all.size()) return out;
    const core::Entity& e = all[watched];
    const int hg = human_gang_idx(world);
    if (e.kind != core::EntityKind::Person || hg < 0 || e.gang != hg) return out;
    int n = 0;
    if (e.raw_tag == 26 || e.raw_tag == 27) n = 1;
    else if (e.raw_tag >= 0x1C && e.raw_tag <= 0x1F) n = 11;
    // 0x4AB670's labels (retail spells "Organization").
    static constexpr const char* kLabels[11] = {
        "Intelligence", "Organization", "Business",     "Firearms",
        "Fists",        "Knives",       "Arson",        "Explosives",
        "Intimidation", "Driving",      "Stealth"};
    for (int k = 0; k < n; ++k) {
        const int h = book::hp_half_stars(k, book::hp_skill(e, k));
        std::string s(static_cast<std::size_t>(h / 2), '\x8E');
        if (h % 2 != 0) s += '\x8D';
        out.emplace_back(kLabels[k], std::move(s));
    }
    return out;
}

// (WATCH-STRIP-B): 0x4A97F0 L37-62 - the class byte +10 in 0x1C..0x1F,
// +0x84 bit 0x40 set and bit 0x80 clear, +0x84 & 0x1F the local gang (game+1285)
// -> +428 := 0x8D, else ' '. The recode: raw_tag, wanted, arrested, the human gang.
std::string watch_title_mark(const core::World& w, const core::Entity& e) {
    const int local = human_gang_idx(w);
    const bool mark = e.raw_tag >= 0x1C && e.raw_tag <= 0x1F && e.wanted && !e.arrested &&
                      local >= 0 && e.gang == local;
    return std::string(1, mark ? '\x8D' : ' ');
}

// The band (0x4AB250), drawn at the view origin below the strip.
void WatchWindows::draw_band(present::Framebuffer& fbr, int S,
                             const WatchWin& w, std::size_t watched, int cx0,
                             int y0, int band_h) const {
    const SprFont* f = assets_.tip_font ? &*assets_.tip_font : nullptr;
    if (f == nullptr || !assets_.pal || band_h <= 0) return;
    // 0x68E120's line; a leading tab is dropped (L27-28). U17 (WATCH-STRIP-B):
    // retail's line (WorldQueries::order_band_text), not the recode's status
    // text with its queued count.
    std::string text = wq_.order_band_text(watched);
    if (!text.empty() && text[0] == '\t') text.erase(0, 1);
    present::Framebuffer band;
    band.w = w.cw * S;
    band.h = band_h * S;
    band.px.assign(static_cast<std::size_t>(band.w) * band.h, (*assets_.pal)[251]);
    const int tw = f->text_width(text);
    const int tx = tw < w.cw ? (w.cw - tw) >> 1 : 0;
    f->draw(band, tx * S, 0, text, (*assets_.pal)[136], S);
    // this[92] x this[93] at (this[46], this[47]), in the client rect.
    const int clip_b = static_cast<int>(w.y) + (21 + w.ch) * S;
    for (int yy = 0; yy < band.h; ++yy) {
        const int dy = y0 + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        for (int xx = 0; xx < band.w; ++xx) {
            const int dx = cx0 + xx;
            if (dx < 0 || dx >= fbr.w) continue;
            fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                band.px[static_cast<std::size_t>(yy) * band.w + xx];
        }
    }
}

// The skills panel +408 (0x4A8D10 L57-58: the bitmap this[104] at
// (this[46] + 2, this[47] + 2), after the view). 0x4AB480 / 0x4AB670: width
// = the widest label + a space (this[103]) + five full stars + 6, height =
// rows x the tooltip font's height + 6; filled with palette 3, a 2-px frame
// of palette 168 (0x7386D0), each row at (3, 3 + i x height) and its stars
// at (this[103] + 3, same), ink palette 0.
void WatchWindows::draw_skills(present::Framebuffer& fbr, int S,
                               const WatchWin& w, int cx0, int y0,
                               int clip_b) const {
    const SprFont* f = assets_.tip_font ? &*assets_.tip_font : nullptr;
    if (!w.skills || w.skills_rows.empty() || f == nullptr || !assets_.pal) return;
    const auto& pal = *assets_.pal;
    const int fh = f->line_height();
    int lw = 0;
    for (const auto& r : w.skills_rows) lw = std::max(lw, f->text_width(r.first));
    const int col = f->text_width(" ") + lw;
    const int pw = col + f->text_width(std::string(5, '\x8E')) + 6;
    const int ph = static_cast<int>(w.skills_rows.size()) * fh + 6;
    present::Framebuffer p;
    p.w = pw * S;
    p.h = ph * S;
    p.px.assign(static_cast<std::size_t>(p.w) * p.h, pal[3]);
    outline_rect(p, 0, 0, p.w, p.h, 2 * S, pal[168]);
    for (std::size_t i = 0; i < w.skills_rows.size(); ++i) {
        const int ry = (3 + static_cast<int>(i) * fh) * S;
        f->draw(p, 3 * S, ry, w.skills_rows[i].first, pal[0], S);
        f->draw(p, (col + 3) * S, ry, w.skills_rows[i].second, pal[0], S);
    }
    const int ox = cx0 + 2 * S, oy = y0 + 2 * S;
    const int clip_r = cx0 + w.cw * S;
    for (int yy = 0; yy < p.h; ++yy) {
        const int dy = oy + yy;
        if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
        for (int xx = 0; xx < p.w; ++xx) {
            const int dx = ox + xx;
            if (dx < 0 || dx >= fbr.w || dx >= clip_r) continue;
            fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                p.px[static_cast<std::size_t>(yy) * p.w + xx];
        }
    }
}

bool WatchWindows::right_press(const FrameContext& fc, float mx, float my) {
    // 0x4A97F0 L91-195 on the right button (dword_7B3B74, the
    // DirectInput button 1 of 0x765760): on its press edge over the client
    // (hit 9; the strip answers 100..104), +408 shuts (freeing the bitmap)
    // or, with +420 set, opens and 0x4AB670 renders the rows. The window is
    // the front one under the press (the walk click() uses). The
    // press raises it (0x7357E0 -> this[2] -> 0x62E830), as a left press does.
    for (std::size_t ri = wins.size(); ri > 0; --ri) {
        const WatchWin& hw = wins[ri - 1];
        const int code = watch_hit_code(mx, my, hw.x, hw.y, hw.cw, hw.ch, fc.wnd_scale);
        if (code == 0) continue;
        if (ri != wins.size()) {
            WatchWin moved = std::move(wins[ri - 1]);
            wins.erase(wins.begin() + static_cast<std::ptrdiff_t>(ri - 1));
            wins.push_back(std::move(moved));
        }
        WatchWin& w = wins.back();
        const int S = fc.wnd_scale;
        const float sy = my - (w.y + 21.0f * S);
        if (code == 9 && sy >= static_cast<float>(kStripH * S)) {
            if (w.skills) {
                w.skills = false;
                w.skills_rows.clear();
            } else if (w.ent_index1 != 0) {
                w.skills_rows = skills_lines(world_, w.ent_index1 - 1);
                w.skills = !w.skills_rows.empty();
            }
        }
        return true;
    }
    return false;
}

bool WatchWindows::over(const FrameContext& fc, float mx, float my) const {
    for (const WatchWin& w : wins)
        if (watch_hit_code(mx, my, w.x, w.y, w.cw, w.ch, fc.wnd_scale) != 0) return true;
    return false;
}

bool WatchWindows::route_right(const FrameContext& fc, platform::InputFrame& in) {
    bool took = false;
    if (in.right_clicked && right_press(fc, in.mouse_x, in.mouse_y)) {
        took = true;
        in.right_clicked = false;
        right_held_ = true;
    }
    // The hold stays the window's while the pointer is over a watch window;
    // a release, or the pointer off them, hands the button back.
    if (!in.rmb_down || !over(fc, in.mouse_x, in.mouse_y)) right_held_ = false;
    if (right_held_) {
        in.rmb_down = false;
        in.pan_x = 0.0f;   // the platform's right-drag pan (sdl_platform)
        in.pan_y = 0.0f;
    }
    return took;
}

bool WatchWindows::find_slot(const std::vector<Rect>& outers, int scr_w,
                             int scr_h, Rect& out) {
    // 0x752820 L63-110: slide the candidate past every overlapping window
    // (inclusive edges), dropping 10 px back at x 4 past the screen width.
    Rect c{kFirstL, kFirstT, kFirstR, kFirstB};
    int top = kFirstT, bot = kFirstB;
    bool placed = false;
    for (int guard = 0; guard < 1000 && !placed; ++guard) {
        std::size_t k = 0;
        for (; k < outers.size(); ++k) {
            const Rect& o = outers[k];
            if (o.l <= c.r && o.r >= c.l && o.t <= c.b && o.b >= c.t) break;
        }
        if (k == outers.size()) {
            placed = true;
            break;
        }
        c.l = outers[k].r + 1;
        c.r = outers[k].r + 121;
        if (scr_w < c.r) {
            top += 10;
            bot += 10;
            c = Rect{kFirstL, top, kFirstR, bot};
        }
    }
    if (scr_h < c.b) placed = false;
    out = c;
    return placed;
}

bool WatchWindows::open(std::uint32_t ent_index1, int scr_w, int scr_h,
                        int S) {
    // One window per person: a second request is refused (no raise).
    for (const WatchWin& w : wins)
        if (w.ent_index1 == ent_index1) return false;
    const int s = std::max(1, S);
    Rect slot{};
    bool ok = false;
    if (static_cast<int>(wins.size()) < kMaxWindows) {
        std::vector<Rect> outers;
        for (const WatchWin& w : wins) {
            const int l = static_cast<int>(w.x) / s;
            const int t = static_cast<int>(w.y) / s;
            outers.push_back({l, t, l + w.cw + 8, t + w.ch + 25});
        }
        ok = find_slot(outers, scr_w, scr_h, slot);
    }
    if (ok) {
        WatchWin w;
        w.ent_index1 = ent_index1;
        w.x = static_cast<float>(slot.l * s);
        w.y = static_cast<float>(slot.t * s);
        w.cw = slot.r - slot.l;
        w.ch = slot.b - slot.t;
        wins.push_back(std::move(w));
        if (scatter_mark) scatter_mark(ent_index1 - 1, true);   // WATCH-SCATTER: SetTarget
        return true;
    }
    // L34-50: the oldest window takes the new person and moves to the end.
    if (!wins.empty()) {
        WatchWin w = std::move(wins.front());
        wins.erase(wins.begin());
        w.ent_index1 = ent_index1;
        w.dragging = false;
        w.resize_code = 0;
        // SetTarget's 0x4AB480 shuts the skills panel.
        w.skills = false;
        w.skills_rows.clear();
        wins.push_back(std::move(w));
        // WATCH-SCATTER: SetTarget on the new man; the old one keeps his bit (no 0x4A8C90).
        if (scatter_mark) scatter_mark(ent_index1 - 1, true);
    }
    return false;
}

void WatchWindows::close(std::size_t idx) {
    if (idx >= wins.size()) return;
    // WATCH-SCATTER: the window's 0x4A8C90 clears the man's +0x84 0x800000.
    if (scatter_mark && wins[idx].ent_index1 != 0) scatter_mark(wins[idx].ent_index1 - 1, false);
    wins.erase(wins.begin() + static_cast<std::ptrdiff_t>(idx));
}

bool WatchWindows::open_tag_list(int S) {
    if (tags.open) return true;   // raise (0x62ED80): it is drawn on top
    const int hg = human_gang_idx(world_);
    bool members = false;
    for (const core::Entity& e : world_.entities().all())
        if (e.alive && hg >= 0 && e.gang == hg && e.raw_tag >= 0x1A &&
            e.raw_tag <= 0x1F)
            members = true;
    if (!members) return false;   // gang+0x108 == 0
    const int s = std::max(1, S);
    tags.open = true;
    tags.mode = 1;
    tags.x = static_cast<float>(400 * s);
    tags.y = static_cast<float>(70 * s);
    populate_tags();
    return true;
}

void WatchWindows::populate_tags() {
    tags.rows.clear();
    tags.row_ent.clear();
    const int hg = human_gang_idx(world_);
    const auto& all = world_.entities().all();
    std::vector<std::size_t> walk;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].raw_tag == 0x1E) walk.push_back(i);
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].raw_tag >= 0x1A && all[i].raw_tag <= 0x1F &&
            all[i].raw_tag != 0x1E)
            walk.push_back(i);
    for (const std::size_t i : walk) {
        const core::Entity& e = all[i];
        if (!e.alive || hg < 0 || e.gang != hg) continue;
        const core::OrderQueue* q = world_.orders().queue(i);
        if (q == nullptr || !q->has_current()) continue;   // -> +0x150
        std::string nick, sur;
        const std::string nm = wq_.person_ident(e, nick, sur)
                                   ? leader_initial_name(nick, sur)
                                   : wq_.person_name(e);
        const std::string ord = wq_.order_status_text(i);
        const auto id1 = static_cast<std::uint32_t>(i + 1);
        if (tags.mode == 1) {
            tags.rows.push_back(nm + " " + ord);
            tags.row_ent.push_back(id1);
        } else {
            tags.rows.push_back(nm);
            tags.row_ent.push_back(id1);
            tags.rows.push_back(ord);
            tags.row_ent.push_back(id1);
        }
    }
    if (tags.rows.empty()) {
        tags.rows.push_back("No current orders.");
        tags.row_ent.push_back(0);
    }
    // 0x68DD00: width = the list + 3, height = the list + one TagButtons
    // frame + 4 (never narrower than the two tabs).
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    int lw = 0;
    for (const std::string& r : tags.rows)
        lw = std::max(lw, f ? f->text_width(r) : static_cast<int>(r.size()) * 6);
    const int lh = f ? f->line_height() : 9;
    int tw = 0, th = 0;
    if (assets_.tag_buttons && assets_.tag_buttons->size() >= 4) {
        tw = (*assets_.tag_buttons)[0].w + (*assets_.tag_buttons)[3].w;
        th = (*assets_.tag_buttons)[0].h;
    }
    tags.cw = std::max(lw + 3, tw);
    tags.ch = static_cast<int>(tags.rows.size()) * lh + th + 4;
}

void WatchWindows::draw_tags(FrameContext& fc) {
    if (!tags.open) return;
    present::Framebuffer& fbr = fc.fb;
    const int S = fc.wnd_scale;
    populate_tags();   // 0x68EB00 re-populates on any order change
    draw_chrome_window(fbr, assets_, S, static_cast<int>(tags.x),
                       static_cast<int>(tags.y), tags.cw, tags.ch,
                       "Tagged Characters");
    const int cx0 = static_cast<int>(tags.x) + 4 * S;
    const int cy0 = static_cast<int>(tags.y) + 21 * S;
    // 0x68DF50: the client fill is palette 240.
    if (assets_.pal)
        fill_rect(fbr, cx0, cy0, tags.cw * S, tags.ch * S, (*assets_.pal)[240]);
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int lh = f ? f->line_height() : 9;
    for (std::size_t r = 0; r < tags.rows.size(); ++r) {
        const int ry = cy0 + static_cast<int>(r) * lh * S;
        if (f)
            f->draw(fbr, cx0 + 2 * S, ry, tags.rows[r], Rgba{20, 14, 8, 255},
                    static_cast<float>(S));
    }
    // The two tabs on the client foot (0x68E010: left half / right half,
    // y = clientH - frameH - 2).
    if (assets_.tag_buttons && assets_.tag_buttons->size() >= 4) {
        const int lf = tags.mode == 0 ? 1 : 0;
        const int rf = 3 - (tags.mode == 0 ? 1 : 0);
        const assets::Sprite& a =
            (*assets_.tag_buttons)[static_cast<std::size_t>(lf)];
        const assets::Sprite& b =
            (*assets_.tag_buttons)[static_cast<std::size_t>(rf)];
        const int ty = cy0 + (tags.ch - a.h - 2) * S;
        draw_sprite_scaled(fbr, a, cx0, ty, a.w * S, a.h * S);
        draw_sprite_scaled(fbr, b, cx0 + (tags.cw / 2) * S, ty, b.w * S,
                           b.h * S);
    }
}

bool WatchWindows::click_tags(FrameContext& fc, float mx, float my) {
    if (!tags.open) return false;
    const int S = fc.wnd_scale;
    const float ox = tags.x, oy = tags.y;
    const float ow = static_cast<float>((tags.cw + 8) * S);
    const float oh = static_cast<float>((tags.ch + 25) * S);
    if (mx < ox || my < oy || mx >= ox + ow || my >= oy + oh) return false;
    if (chrome_hit(S, static_cast<int>(ox), static_cast<int>(oy), mx, my) ==
        400) {   // 0x68EB00: 400 closes it
        tags.open = false;
        return true;
    }
    const float lx = (mx - ox) / static_cast<float>(S) - 4.0f;
    const float ly = (my - oy) / static_cast<float>(S) - 21.0f;
    if (ly < 0.0f) return true;
    int th = 0;
    if (assets_.tag_buttons && assets_.tag_buttons->size() > 0)
        th = (*assets_.tag_buttons)[0].h;
    if (ly >= static_cast<float>(tags.ch - th - 2)) {
        // 408 -> mode 1 (the left tab), 409 -> mode 0 (the right tab).
        tags.mode = lx < static_cast<float>(tags.cw / 2) ? 1 : 0;
        populate_tags();
        return true;
    }
    const SprFont* f = assets_.ui_font ? &*assets_.ui_font : nullptr;
    const int lh = f ? f->line_height() : 9;
    const std::size_t r =
        static_cast<std::size_t>(ly) / static_cast<std::size_t>(lh);
    if (r < tags.row_ent.size() && tags.row_ent[r] != 0)
        open(tags.row_ent[r], fc.fb.w / S, fc.fb.h / S, S);
    return true;
}

bool WatchWindows::click(FrameContext& fc, float mx, float my) {
    if (click_tags(fc, mx, my)) return true;
    for (std::size_t ri = wins.size(); ri > 0; --ri) {
        const std::size_t i = ri - 1;
        const WatchWin& hw = wins[i];
        const int code = watch_hit_code(mx, my, hw.x, hw.y, hw.cw, hw.ch,
                                        fc.wnd_scale);
        if (code == 0) continue;
        // Raise (0x62E830): move to the front of the z-list.
        WatchWin w = std::move(wins[i]);
        wins.erase(wins.begin() + static_cast<std::ptrdiff_t>(i));
        wins.push_back(std::move(w));
        WatchWin& fw = wins.back();
        // The style-4 strip rows (client y 0..23): 100 'd' locates the
        // person; 101..104 are documented no-ops (see the header).
        const int S = fc.wnd_scale;
        const float sx = mx - (fw.x + 4.0f * S);
        const float sy = my - (fw.y + 21.0f * S);
        if (code == 9 && sy >= 0.0f && sy < static_cast<float>(kStripH * S)) {
            const int id = 100 + static_cast<int>(sx) / (24 * S);
            if (id == 100 && locate) locate(fw.ent_index1);
            // 101 'e' Change View: +332 = (+332 == 0) (0x4A97F0
            // L131-133), on the press, in either mode.
            if (id == 101) fw.mini_map = !fw.mini_map;
            // 102..104 (0x4A97F0 'f' / 'g' / 'h'); a state-2 slot
            // answers 11 in 0x4A90F0 (consumed, no action).
            if (id >= 102 && id <= 104 && fw.ent_index1 != 0) {
                const StripStates ss = strip_states(world_, fw.ent_index1 - 1);
                const std::uint8_t b =
                    id == 102 ? ss.s102 : id == 103 ? ss.s103 : ss.s104;
                if (b != 2 && ss.man != SIZE_MAX && strip_cmd)
                    strip_cmd(id, ss.man);
            }
            return true;
        }
        // A double click on the client (hit 9 with the latch
        // dword_7B3B78) centres the main view on the watched man, the call
        // 100 makes (0x4A97F0 L162-170).
        if (code == 9 && dbl_ && locate) locate(fw.ent_index1);
        if (code == 400) {
            close(wins.size() - 1);
        } else if (code == 402) {
            fw.dragging = true;
            fw.drag_dx = mx - fw.x;
            fw.drag_dy = my - fw.y;
        } else if (code >= 1 && code <= 8) {
            fw.resize_code = code;
        }
        return true;   // 9/11 = inside dead zone: consumed, no action
    }
    return false;
}

void WatchWindows::track(const platform::InputFrame& in,
                         const FrameContext& fc) {
    // The double-click latch, polled every frame as 0x765550 does:
    // a held button stays held until it is up and the lock dword_902C78 has
    // passed, which arms dword_902C7C = now + GetDoubleClickTime; a press
    // before that deadline sets dword_7B3B78 for this frame and locks for 4x
    // the time. The recode takes Windows' default 500 ms (CHOICE: the
    // system setting is not read from the game layer).
    dbl_ = false;
    const bool down = in.lmb_down || in.clicked;
    if (held_) {
        if (!down && dbl_lock_ < clock_) {
            held_ = false;
            dbl_until_ = clock_ + kDoubleClickS;
        }
    } else if (down) {
        held_ = true;
        if (dbl_until_ > clock_) {
            dbl_ = true;
            dbl_lock_ = clock_ + 4.0 * kDoubleClickS;
        }
    }
    if (wins.empty()) return;
    WatchWin& w = wins.back();   // only the front window drags
    const present::Framebuffer& fbr = fc.fb;
    const int S = fc.wnd_scale;
    if (w.dragging) {
        if (!in.lmb_down) {
            w.dragging = false;
        } else {
            w.x = static_cast<float>(
                static_cast<int>(in.mouse_x - w.drag_dx) & ~3);
            w.y = std::clamp(in.mouse_y - w.drag_dy, 0.0f,
                             static_cast<float>(fbr.h - 25 * S));
        }
    }
    if (w.resize_code != 0) {
        if (!in.lmb_down) {
            w.resize_code = 0;
        } else {
            const int ox = static_cast<int>(w.x);
            const int oy = static_cast<int>(w.y);
            const int ow = watch_outer_w(w.cw, S);
            const int oh = watch_outer_h(w.ch, S);
            const int minc = 96;   // [WSS] min client 96x96
            const bool lft = w.resize_code == 1 || w.resize_code == 2 ||
                             w.resize_code == 5;
            const bool rgt = w.resize_code == 3 || w.resize_code == 4 ||
                             w.resize_code == 6;
            const bool top = w.resize_code == 1 || w.resize_code == 3 ||
                             w.resize_code == 7;
            const bool bot = w.resize_code == 2 || w.resize_code == 4 ||
                             w.resize_code == 8;
            if (rgt)
                w.cw = std::max(
                    minc, (static_cast<int>(in.mouse_x) - ox - 8 * S) / S);
            if (bot)
                w.ch = std::max(
                    minc, (static_cast<int>(in.mouse_y) - oy - 25 * S) / S);
            if (lft) {
                const int right = ox + ow;
                const int ncw = std::max(
                    minc, (right - static_cast<int>(in.mouse_x) - 8 * S) / S);
                w.x = static_cast<float>((right - (ncw * S + 8 * S)) & ~3);
                w.cw = ncw;
            }
            if (top) {
                const int bottom = oy + oh;
                const int nch = std::max(
                    minc,
                    (bottom - static_cast<int>(in.mouse_y) - 25 * S) / S);
                w.y = static_cast<float>(bottom - (nch * S + 25 * S));
                w.ch = nch;
            }
            w.cw = std::min(w.cw, (fbr.w - 8 * S) / S);
            w.ch = std::min(w.ch, (fbr.h - 25 * S) / S);
        }
    }
}

// Chrome + the follow view + the 0x68E120 status line band.
void WatchWindows::draw(FrameContext& fc) {
    present::Framebuffer& fbr = fc.fb;
    const int S = fc.wnd_scale;
    for (std::size_t i = 0; i < wins.size();) {
        WatchWin& w = wins[i];
        const auto& all = world_.entities().all();
        if (w.ent_index1 == 0 || w.ent_index1 > all.size() ||
            !all[w.ent_index1 - 1].alive) {
            close(i);
            continue;
        }
        const core::Entity& e = all[w.ent_index1 - 1];
        w.x = std::clamp(w.x, -static_cast<float>(w.cw * S),
                         static_cast<float>(fbr.w - 40));
        w.y = std::clamp(w.y, 0.0f, static_cast<float>(fbr.h - 40));
        // 0x4A97F0: "%c%c. %s" = the marker char, the forename's initial,
        // ". ", the surname (U17: the marker, watch_title_mark).
        std::string nick, sur;
        const std::string mark = watch_title_mark(world_, e);
        std::string title = wq_.person_ident(e, nick, sur)
                                ? mark + leader_initial_name(nick, sur)
                                : mark + wq_.person_name(e);
        draw_chrome_window(fbr, assets_, S, static_cast<int>(w.x),
                           static_cast<int>(w.y), w.cw, w.ch, title);
        const int cx0 = static_cast<int>(w.x) + 4 * S;
        const int cy0 = static_cast<int>(w.y) + 21 * S;
        // The style-4 strip (WindowIcons fr 3) at the client top, clipped
        // to the client width.
        if (assets_.winicons_bank &&
            assets_.winicons_bank->size() > static_cast<std::size_t>(kStripFrame)) {
            const assets::Sprite& st =
                (*assets_.winicons_bank)[static_cast<std::size_t>(kStripFrame)];
            for (int yy = 0; yy < st.h && yy < kStripH; ++yy)
                for (int xx = 0; xx < st.w && xx < w.cw; ++xx) {
                    const Rgba c = st.pixels[static_cast<std::size_t>(yy) * st.w + xx];
                    if (c.a == 0) continue;
                    fill_rect(fbr, cx0 + xx * S, cy0 + yy * S, S, S, c);
                }
        }
        // The follow view: an IsoView pass into the client target below
        // the strip, centred on the person (the type-6 street viewport).
        const int vw = w.cw * S, vh = (w.ch - kStripH) * S;
        // The order band (0x4A8D10 L31-35): blitted at the client
        // origin below the strip, then this[47] += this[93], so the view
        // (either mode) starts under it at its own size, clipped at the
        // client bottom.
        const int band_h = has_band(world_, w.ent_index1 - 1) && assets_.tip_font
                               ? assets_.tip_font->line_height()
                               : 0;
        draw_band(fbr, S, w, w.ent_index1 - 1, cx0, cy0 + kStripH * S, band_h);
        const int my0 = cy0 + (kStripH + band_h) * S;
        const int clip_b = cy0 + w.ch * S;
        if (w.mini_map) {
            // +332 set: 0x4A8D10 L37-41 runs the follow step's map
            // arm and 0x4A9F60 in place of the street compose (no flip step,
            // no flip badge).
            draw_mini_map(fbr, S, w, all[follow_target(all, w.ent_index1 - 1)],
                          e, cx0, my0, clip_b);
        } else if (view_ && vw > 0 && vh > 0) {
            if (w.wfb.w != vw || w.wfb.h != vh) {
                w.wfb.w = vw;
                w.wfb.h = vh;
            }
            w.wfb.px.assign(static_cast<std::size_t>(vw) * vh,
                            Rgba{12, 10, 8, 255});
            // The position asked - his, or his (leader's) car
            // while that man rides in it (0x4A9DA0 / 0x4A9380 L69-L81).
            const core::Entity& at = all[follow_target(all, w.ent_index1 - 1)];
            // 0x4A9380's flip step comes before the compose.
            if (world_.grid())
                w.flipped = follow_flip(*world_.grid(), at.fine_col, at.fine_row,
                                        w.flipped);
            present::Camera wc;
            wc.set_zoom(static_cast<float>(S));
            wc.set_flipped(w.flipped);   // This window's +0x13C
            // The watch window composes with rebuildPick 0 and its
            // client (less the strip) as viewW / viewH (0x4A8D10 ->
            // 0x5C5400 via vt+0x6C): one V at the client centre, no band.
            {
                present::Camera::ComposeWindow cwin;
                cwin.view_w = cwin.client_w = w.cw;
                cwin.view_h = cwin.client_h = w.ch - kStripH;
                cwin.band = false;
                wc.set_compose_window(cwin);
            }
            float fx = 0.0f, fy = 0.0f;
            follow_focus(at, w.flipped, fx, fy);
            wc.set_focus(fx, fy);
            view_->render(w.wfb, wc);
            view_->render_entities(w.wfb, wc, world_.entities());
            for (int yy = 0; yy < vh; ++yy) {
                const int dy = my0 + yy;
                if (dy < 0 || dy >= fbr.h || dy >= clip_b) continue;
                for (int xx = 0; xx < vw; ++xx) {
                    const int dx = cx0 + xx;
                    if (dx < 0 || dx >= fbr.w) continue;
                    fbr.px[static_cast<std::size_t>(dy) * fbr.w + dx] =
                        w.wfb.px[static_cast<std::size_t>(yy) * vw + xx];
                }
            }
            // The flip badge after the compose (0x4A8D10
            // L40-47): the view's top-left below the strip, its client width.
            if (w.flipped) draw_flip_badge(fbr, assets_, S, cx0, my0, vw);
        }
        // The skills panel after the view, in either mode (0x4A8D10
        // L57-58).
        draw_skills(fbr, S, w, cx0, my0, clip_b);
        // The strip faces 0x4A8D10 L48-63 draws through 0x737990
        // (style 4): face c < 105 = fr c-70 at slot c-100, 105..109 = fr
        // c-72 at slot c-105, from the strip origin plus the frame hotspot,
        // clipped to the client. 101 while +332 == 0 (the street
        // mode); 107 / 108 / 109 = 102 / 103 / 104 dead; 103 lit.
        if (assets_.winicons_bank) {
            const auto& bank = *assets_.winicons_bank;
            const auto face = [&](int fr, int slot) {
                if (static_cast<std::size_t>(fr) >= bank.size()) return;
                const assets::Sprite& sp = bank[static_cast<std::size_t>(fr)];
                if (sp.w <= 0 || sp.h <= 0) return;
                const int px = cx0 + (24 * slot + sp.hotspot_x) * S;
                if (px >= cx0 + w.cw * S) return;
                draw_sprite_clipped(fbr, sp, px, cy0 + sp.hotspot_y * S, S,
                                    cx0 + w.cw * S);
            };
            const StripStates ss = strip_states(world_, w.ent_index1 - 1);
            if (!w.mini_map) face(31, 1);
            if (ss.s102 == 2) face(35, 2);
            if (ss.s103 == 2) face(36, 3);
            else if (ss.s103 == 1) face(33, 3);
            if (ss.s104 == 2) face(37, 4);
        }
        ++i;
    }
    draw_tags(fc);
}

}  // namespace goc::game::ui
