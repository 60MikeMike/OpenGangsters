#include "game/ui/book/map_page.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "game/session.h"
#include "game/sim_commands.h"
#include "game/target_gate.h"
#include "game/ui/area_band.h"
#include "game/ui/book_map.h"
#include "game/cell_info.h"
#include "game/ui/book_tables.h"
#include "game/ui/hud_style.h"
#include "game/world_queries.h"
#include "game/ui/world_strip.h"
#include "present/views/city_plan_view.h"
#include "present/views/rooftop_view.h"

namespace goc::game::ui::book {

using goc::assets::Rgba;

namespace {
// A strip item's widget: the strip's base x, its t1 row, the 640-design size.
WidgetRect strip_item(const PageSpace& ps, const ui::B& base, int i) {
    const int bx = ps.hi ? base.x8 : base.x6;
    const int by = ps.hi ? base.y8 : base.y6;
    const int dy = ps.hi ? ui::kMapStripY8[i] : ui::kMapStripY[i];
    return {ps.ox + static_cast<int>(static_cast<float>(bx) * ps.s),
            ps.oy + static_cast<int>(static_cast<float>(by + dy) * ps.s),
            ps.W(40), ps.W(28)};
}

// U8: the armed kind's pick set over the fine grid (row-major fw*fh), the one
// mask the blue overlay and the area pick share (game::pick_cell_ok; the
// 0x755FF0 eligibility plane). Person verbs keep stage_cell_ok here (Intimidate's
// area toggles through it as before); Employ Police takes every cell.
// RECRUIT-LIT (U11.1): Recruit's plane is the card class's (0x5B10E0 swaps it).
// U12 item 4 (.1; 0x5AB500 @0x5AC3ED-0x5AC52E): Buy Premises
// stages a cell of the planning phase's +0xFC mask - a type 1..10 master the
// human does not hold, of vt+0x40 category 0 / 1 / 2 / 7 / 9 (a Lot among
// them), within 0x5B05E0's reach of the human's blocks (game/setup_cover.h).
// CHOICE (named): the settle contract (core::buy_target_class) stays a
// conjunct, so the card never books a buy the settle refuses (retail's mask
// also holds rival-held premises the settle then fails). Every other
// building verb keeps stage_cell_ok.
// S37 (.3): Collect Protection's page (4) passes +0xBC to
// 0x5AB150 (0x5B1D70 case 4), the 0x5AB8A5-0x5ABAFB arm: Adjust's predicate
// (protected by the human, not held, order flag 8 clear), not stage_cell_ok.
// S40 (.2): Run's page 3 takes +0x19C (held masters of types 2..10
// less an Office premises) and Guard's page 8 +0x1AC (held masters of types
// 1..10), 0x5B1D70 cases 3 / 8 (@0x5B21F0 / @0x5B25F7).
bool building_stage_ok(const BookState& st, const core::CityGrid& g, int c, int r,
                       int human, core::OrderKind k) {
    if (k == core::OrderKind::BuyPremises)
        return st.strip_cover.sites.buy.test(c, r) &&
               core::buy_target_class(g, c, r) != core::BuyTarget::No;
    if (k == core::OrderKind::CollectProtection) return st.strip_cover.sites.collect.test(c, r);
    // S40: Run Business (page 3, +0x19C) and Guard Business (page 8, +0x1AC)
    // hand their planes to 0x5AB150 the same way (0x5B1D70 cases 3 / 8).
    if (k == core::OrderKind::RunBusiness) return st.strip_cover.sites.run.test(c, r);
    if (k == core::OrderKind::GuardLocation) return st.strip_cover.sites.guard.test(c, r);
    // (NIBBLES-40.2): Smash Up / Torch / Bomb (pages 18 / 20 / 21) hand
    // the +0xEC plane to 0x5AB150 (0x5B1D70 cases 0x12 / 0x14 / 0x15).
    if (const game::SiteMask* tp =
            game::target_page_plane(st.strip_cover.sites, static_cast<int>(k)))
        return tp->test(c, r);
    return game::stage_cell_ok(g, c, r, human, k);
}

// U8-INFER (.3): a Ground area page's own plane - Adjust
// Protection, Patrol, Ambush, Go To and Explore read the planning snapshot's
// page bitmap (0x5AB500 -> 0x5B1D70 -> 0x5AB150; game/setup_cover.h); the
// other kinds keep game::pick_cell_ok. The caller refreshes the snapshot
// (StripCoverCache::refresh) first.
bool ground_pick_ok(const BookState& st, const core::CityGrid& g, int c, int r, int human,
                    core::OrderKind k) {
    if (const game::SiteMask* plane =
            game::ground_page_plane(st.strip_cover.sites, static_cast<int>(k)))
        return plane->test(c, r);
    return game::pick_cell_ok(g, c, r, human, k, st.recruit_class);
}

std::vector<std::uint8_t> pick_mask(BookState& st, const core::World& w,
                                    const core::CityGrid& g, int human, int kind) {
    st.strip_cover.refresh(w);
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    const auto k = static_cast<core::OrderKind>(kind);
    const bool person = game::stage_target_class(k) == game::StageTargetClass::Person &&
                        k != core::OrderKind::EmployPolice;   // U8: 0x760560, any block
    // (NIBBLES-40): Assault / Intimidate / Kill (pages 19 / 14 / 22) light their
    // 0x5AB500 planes (+0x1BC / +0x1CC / +0x31C), and Smash Up / Torch / Bomb +0xEC. The
    // person pick itself keeps stage_person_ok (REDUCTION: 0x5AB150's person rows, the
    // people standing on lit cells, are not ported).
    const game::SiteMask* tp = game::target_page_plane(st.strip_cover.sites, kind);
    std::vector<std::uint8_t> m(static_cast<std::size_t>(fw) * fh, 0);
    for (int r = 0; r < fh; ++r)
        for (int c = 0; c < fw; ++c)
            m[static_cast<std::size_t>(r) * fw + c] =
                (tp       ? tp->test(c, r)
                 : person ? game::stage_cell_ok(g, c, r, human, k)
                 : k == core::OrderKind::BuyPremises
                     ? building_stage_ok(st, g, c, r, human, k)
                     : ground_pick_ok(st, g, c, r, human, k))
                    ? 1
                    : 0;
    return m;
}
}  // namespace

ui::BookMapProj book_map_proj(const BookState& st, const PageSpace& ps,
                              const core::CityGrid* grid) {
    ui::BookMapProj pj;
    const ui::BMapRect& r =
        st.left_mode == BookLeft::Map ? ui::kBMapSpread : ui::kBMapRight;
    pj.dw = ps.hi ? r.w8 : r.w6;
    pj.dh = ps.hi ? r.h8 : r.h6;
    pj.s = ps.s;
    pj.zoom = ui::book_map_zoom(st.map_zoom);
    const int wx = static_cast<int>(st.map_cx);
    const int wy = static_cast<int>(st.map_cy);
    if (st.map_zoom >= ui::kBookMapRoofLevel) {
        present::RooftopView::centre_camera(wx, wy, pj.dw, pj.dh, pj.cam_x,
                                            pj.cam_y);
        if (grid)
            present::RooftopView::clamp_camera(
                static_cast<int>(grid->fine_width()),
                static_cast<int>(grid->fine_height()), pj.dw, pj.dh, 0,
                pj.cam_x, pj.cam_y);
    } else {
        present::CityPlanView::centre_camera(wx, wy, pj.dw, pj.dh, pj.cam_x,
                                             pj.cam_y);
        if (grid)
            present::CityPlanView::clamp_camera(
                static_cast<int>(grid->width()),
                static_cast<int>(grid->height()), pj.dw, pj.dh, 0, pj.cam_x,
                pj.cam_y);
    }
    return pj;
}

void MapPage::layout(const PageSpace& ps, WidgetList& wl, float px,
                     float py) const {
    BookState& clip = bx_.st;
    // Zoom strip ids 779-781 (0x5E52D0; tooltip rows 216-218): 779 = City
    // Plan, 780 = Rooftop View, 781 = centre on the player's HQ (latch +5270).
    for (int lvl = 0; lvl < 2; ++lvl)
        wl.add(kMapZoomId0 + lvl, strip_item(ps, ui::kBMapZoomStrip, lvl),
               [this, lvl] {
                   BookState& c = bx_.st;
                   const int want = ui::kBookMapPlanLevel + lvl;
                   if (c.map_zoom != want) {
                       c.map_zoom = want;
                       c.map_dirty = true;
                   }
                   bx_.cues.play(UiCue::Click);
               });
    wl.add(kMapZoomId0 + 2, strip_item(ps, ui::kBMapZoomStrip, 2), [this] {
        BookState& c = bx_.st;
        for (const core::GangDef& g : bx_.app.world.gangs())
            if (g.human && g.hq_col >= 0) {
                c.map_cx = ui::book_cell_world(g.hq_col);
                c.map_cy = ui::book_cell_world(g.hq_row);
                c.map_dirty = true;
                break;
            }
        bx_.cues.play(UiCue::Click);
    });
    // Filter strip ids 782-791: the retail masks toggled on the view's layer
    // word (0x4EBF00 / 0x754960, WorldStripWindow::layer_mask; 791 clears).
    for (int i = 0; i < 9; ++i)
        wl.add(kMapFilterId0 + i, strip_item(ps, ui::kBMapFilterStrip, i),
               [this, i] {
                   BookState& c = bx_.st;
                   const unsigned mask = static_cast<unsigned>(
                       WorldStripWindow::layer_mask(108 + i));
                   c.map_layers = WorldStripWindow::toggle_layers(c.map_layers, mask);
                   // (8): slot 783 is mask 8, Lieutenant's Area
                   // (0x5E5C40 case 4: {17, 8, the card's lieutenant}).
                   const bool was = c.lt_area_on;
                   c.lt_area_on = (c.map_layers & 8u) != 0;
                   // The layer's off message clears +432 with it.
                   if (was && !c.lt_area_on) c.area_band_dead = true;
                   c.map_dirty = true;
                   bx_.cues.play(UiCue::Click);
               });
    wl.add(kMapClearId, strip_item(ps, ui::kBMapFilterStrip, 9), [this] {
        BookState& c = bx_.st;
        c.map_layers = WorldStripWindow::toggle_layers(c.map_layers, 0);
        if (c.lt_area_on) c.area_band_dead = true;   // As above
        c.lt_area_on = false;
        c.map_dirty = true;
        bx_.cues.play(UiCue::Click);
    });
    // The map client (right page or the left-2 SPREAD) â€” minus the
    // verb-strip plate band while the orders book is open (the fr28-family
    // plate at (324,43) 55x413 covers the map's left edge; its non-slot
    // paper is dead -> deny and no click, its live slots ride the gang
    // page's verb strip ahead of this list).
    if (!(clip.map_scale > 0) ||
        (clip.book_open && clip.left_mode == BookLeft::Gang &&
         page_hit(ps, px, py, ui::kVerbBandHit.x, ui::kVerbBandHit.y,
                  ui::kVerbBandHit.w, ui::kVerbBandHit.h)))
        return;
    // An armed order: the click GRADES / STAGES (the original holds the
    // pick in the 0x4C record until confirm 736). with
    // nothing armed and the layer off, the press moves nothing. Retail's map
    // children call no scroll from a client press: the Rooftop child
    // 0x754E30 runs 0x754420 (the name chip 0x754570 for 4 s, a re-click the
    // business panel 0x752BD0) and 0x7564E0 (pick modes 1 / 5 / 2 only); the
    // City Plan child 0x4EC770 L145-160 shows the block label 0x4EC3D0. The
    // world camera's jump 0x753FD0 needs this[74], which only the full-screen
    // view's widget 104 sets (0x753DD0). The recode recentred the map and
    // flew the street camera there. the labels and the
    // panel, plain_press.
    const bool armed = clip.order_pending >= 0 && !clip.roster.empty();
    // The Lieutenant's Area layer takes the press when nothing is
    // armed, and when the layer is on over an armed AREA card.
    // Retail's client press does nothing for the area pick modes (0x7564E0 /
    // City Plan 0x4ED9B0 act for modes 1 / 5 / 2), and the release toggles
    // the lieutenant's blocks alone (band_step), so that press is the
    // layer's one-tile band, not the card's.
    const bool layer_press =
        lt_area_lieutenant() != SIZE_MAX &&
        (!armed || ui::area_pick_mode(clip.order_pending) != 0);
    // An area card whose band is not enabled (+432 = 0:
    // the layer was switched off over it, or the layer is on with no
    // lieutenant, band_step) takes no press either: 0x7564E0 does nothing for
    // the area modes 3 / 4 / 7 and 0x755DA0 anchors no band.
    const bool dead_area = armed && !layer_press &&
                           ui::area_pick_mode(clip.order_pending) != 0 &&
                           !card_band_live();
    // The layer on over a single-location card (pick modes
    // 1 / 5 / 2): the press both stages the card's target (0x7564E0) and,
    // the band being enabled by the layer (+432, 0x756FE0), anchors the
    // layer's one-tile band, which the release 0x755FF0 applies to the
    // lieutenant's blocks. The tile is noted first, through the projection
    // the stage may change (a City Plan pick zooms).
    const bool layer_too = armed && !layer_press &&
                           ui::area_pick_mode(clip.order_pending) == 0 &&
                           lt_area_lieutenant() != SIZE_MAX;
    Widget& w = wl.add(kMapClientId, book_map_wrect(clip, ps),
                       [this, ps, px, py, armed, layer_press, dead_area, layer_too] {
                           if (layer_press)
                               lt_area_click(ps, px, py);
                           else if (dead_area)
                               return;
                           else if (armed) {
                               if (layer_too) lt_area_click(ps, px, py, false);
                               armed_click(ps, px, py);
                           } else {
                               plain_press(ps, px, py);
                           }
                       });
    // The armed-order deny cursor (the retail +11828/+11724 page-cursor
    // gate), wave-22 cursor/click AGREEMENT (the stuck-deny
    // report): hover reports LIVE wherever the armed CLICK would act â€”
    // stage, zoom-grade, miss-navigation, Rooftop snap (the ui/book_map
    // grading model the click path runs) â€” and deny ONLY where the click
    // really refuses (void picks at City Plan/Rooftop, intel denies,
    // Rooftop true misses). ui::book_hover_live is the pinned truth table;
    // armed_live runs the click path's own gates.
    if (armed && !layer_press && session_.view) w.live = armed_live(ps, px, py);
}

void MapPage::rebuild(const PageSpace& ps, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const AppAssets& as = bx_.app.assets;
    const WidgetRect wr = book_map_wrect(clip, ps);
    const int mw = wr.w, mh = wr.h;
    clip.map.w = mw;
    clip.map.h = mh;
    // Alpha-0 background: the page plate shows through if the art is missing.
    clip.map.px.assign(static_cast<std::size_t>(mw) * mh, Rgba{0, 0, 0, 0});
    if (clip.map_cx == 0.0f && clip.map_cy == 0.0f) {
        // One-time scroll init (0x414BA0 L131-138): the map child's scroll
        // target starts at the player HQ, 96*hq + 48.
        for (const core::GangDef& g : world.gangs())
            if (g.human && g.hq_col >= 0) {
                clip.map_cx = ui::book_cell_world(g.hq_col);
                clip.map_cy = ui::book_cell_world(g.hq_row);
                break;
            }
    }
    const core::CityGrid* grid = world.grid();
    const ui::BookMapProj pj = book_map_proj(clip, ps, grid);
    // The clamped view's centre back into the scroll target (+0.5 design px:
    // stable through the views' integer centre division).
    clip.map_cx = (static_cast<float>(pj.cam_x + pj.dw / 2) + 0.5f) / pj.zoom;
    clip.map_cy = (static_cast<float>(pj.cam_y + pj.dh / 2) + 0.5f) / pj.zoom;
    clip.map_scale = pj.scale();
    const int human_g = human_gang_idx(world);
    // A new child at each entry of a level (0x414BA0 builds the
    // City Plan / Rooftop child; base ctor 0x736DA0: this[54] = this[58] = 0).
    if (clip.map_blink_level != clip.map_zoom) {
        clip.map_blink_level = clip.map_zoom;
        clip.map_blink = 0;
        clip.map_blink_due = 0;
    }
    // The retail view at its own design pixels, nearest-upscaled by the page
    // scale (1:1 at 640x480 and 1024x768).
    if (grid) {
        present::Framebuffer d;
        d.w = pj.dw;
        d.h = pj.dh;
        d.px.assign(static_cast<std::size_t>(d.w) * d.h, Rgba{0, 0, 0, 0});
        if (clip.map_zoom >= ui::kBookMapRoofLevel) {
            present::RooftopArt art;
            art.roofs = as.roof_tiles ? &*as.roof_tiles : nullptr;
            art.borders = as.med_borders ? &*as.med_borders : nullptr;
            art.templates = as.templates ? &*as.templates : nullptr;
            art.dots = as.dots_bank ? &*as.dots_bank : nullptr;
            art.hq = as.hq_bank ? &*as.hq_bank : nullptr;
            art.medmap = as.medmap_bank ? &*as.medmap_bank : nullptr;
            art.pal = as.pal ? &*as.pal : nullptr;
            present::RooftopFrame f;
            f.cam_x = pj.cam_x;
            f.cam_y = pj.cam_y;
            f.layers = clip.map_layers;
            f.local_gang = human_g;
            f.econ = as.econ ? &*as.econ : nullptr;
            if (!clip.roster.empty() && (clip.map_layers & 8u))
                f.lt_blocks = world.lieutenant_area(
                    static_cast<std::uint32_t>(clip.roster[static_cast<std::size_t>(
                        std::clamp(clip.roster_sel, 0,
                                   static_cast<int>(clip.roster.size()) - 1))]) +
                    1);
            // (WATCH-STRIP-B (3).2): the child's update
            // 0x754E30 runs 0x7368C0 first (the 177 / 182 cycle, 400 ms), then,
            // in pick mode 6 (+448: the Set Up card with a staged row, 0x542540;
            // 0x414BA0 replays the mode to a new child), 0x756790's hover rect
            // while the pointer is over the client (this[3]).
            if (clip.map_blink_due == 0 || clip.clock_ms > clip.map_blink_due) {
                clip.map_blink_due = clip.clock_ms + 400;
                clip.map_blink = clip.map_blink == 0 ? 1 : 0;
            }
            if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness) &&
                clip.setup.kind >= 0 && mx >= static_cast<float>(wr.x) &&
                my >= static_cast<float>(wr.y) && mx < static_cast<float>(wr.x + mw) &&
                my < static_cast<float>(wr.y + mh)) {
                const int dx = static_cast<int>((mx - static_cast<float>(wr.x)) / pj.s);
                const int dy = static_cast<int>((my - static_cast<float>(wr.y)) / pj.s);
                const SetupHover hv =
                    setup_hover(world, clip.setup, human_g, pj.cam_x + dx, pj.cam_y + dy);
                f.flash = hv.on;
                f.fl_x0 = hv.x0;
                f.fl_y0 = hv.y0;
                f.fl_x1 = hv.x1;
                f.fl_y1 = hv.y1;
                f.flash_inner = hv.inner;
            }
            f.flash_colour = clip.map_blink == 0 ? present::RooftopFrame::kMarkerColour0
                                                 : present::RooftopFrame::kMarkerColour1;
            present::RooftopView(*grid, art).render(d, 0, 0, d.w, d.h, f,
                                                    &world.entities().all());
        } else {
            present::CityPlanArt art;
            art.tiles = as.plan_tiles ? &*as.plan_tiles : nullptr;
            art.eco = as.eco_tiles ? &*as.eco_tiles : nullptr;
            art.borders = as.low_borders ? &*as.low_borders : nullptr;
            art.hq = as.hq_bank ? &*as.hq_bank : nullptr;
            art.pal = as.pal ? &*as.pal : nullptr;
            present::CityPlanFrame f;
            f.cam_x = pj.cam_x;
            f.cam_y = pj.cam_y;
            f.layers = clip.map_layers;
            f.local_gang = human_g;
            f.econ = as.econ ? &*as.econ : nullptr;
            f.entities = &world.entities().all();
            if (!clip.roster.empty() && (clip.map_layers & 8u))
                f.lt_blocks = world.lieutenant_area(
                    static_cast<std::uint32_t>(clip.roster[static_cast<std::size_t>(
                        std::clamp(clip.roster_sel, 0,
                                   static_cast<int>(clip.roster.size()) - 1))]) +
                    1);
            present::CityPlanView(*grid, art).render(d, 0, 0, d.w, d.h, f);
        }
        for (int y = 0; y < mh; ++y) {
            const int sy = std::min(static_cast<int>(static_cast<float>(y) / pj.s),
                                    d.h - 1);
            for (int x = 0; x < mw; ++x) {
                const int sx = std::min(
                    static_cast<int>(static_cast<float>(x) / pj.s), d.w - 1);
                clip.map.px[static_cast<std::size_t>(y) * mw + x] =
                    d.px[static_cast<std::size_t>(sy) * d.w + sx];
            }
        }
    }
    // ARMED-ORDER target overlay ("areas that are or possess
    // valid targets for the order... are highlighted in blue"; the
    // selected target turns RED). Baked into the cache — the
    // arm/stage/zoom writers set map_dirty. Per-pixel inverse map to
    // fine cells over precomputed eligibility grids.
    const bool cb_lit = clip.cb.open && !clip.cb.highlight.empty();
    if ((clip.order_pending >= 0 || cb_lit) && grid) {
        const int fw = static_cast<int>(grid->fine_width());
        const int fh = static_cast<int>(grid->fine_height());
        const int human = human_gang_idx(world);
        const auto tgc = clip.order_pending >= 0
                             ? game::stage_target_class(static_cast<core::OrderKind>(clip.order_pending))
                             : game::StageTargetClass::Ground;
        std::vector<std::uint8_t> ok;
        if (clip.order_pending >= 0 && tgc != game::StageTargetClass::Person) {
            // (wave-15): per-FINE-CELL eligibility, not block
            // centres — retail's candidate machine paints each
            // candidate's own footprint into the pick map (0x5AB150 ->
            // 0x528C00), so off-centre eligible targets (the Scene1
            // soup kitchens) tint too. Kind-aware: Buy Premises lights
            // exactly the settlement contract. U8: the set is
            // the click's own (pick_mask), so the Ground verbs light too -
            // Recruit the card class's sites (U11.1 0x5AB500), and
            // (U8-INFER.3) Adjust Protection / Patrol / Ambush /
            // Go To / Explore their 0x5AB500 page planes.
            if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness)) {
                // U9.1: the staged type's sites (0x542540's size-class mask;
                // pick_setup_site_ok). No type picked lights nothing.
                ok.assign(static_cast<std::size_t>(fw) * fh, 0);
                if (clip.setup.kind >= 0)
                    for (int r = 0; r < fh; ++r)
                        for (int c = 0; c < fw; ++c)
                            ok[static_cast<std::size_t>(r) * fw + c] =
                                setup_site_ok(world, clip.setup, c, r, human) ? 1 : 0;
            } else {
                ok = pick_mask(clip, world, *grid, human, clip.order_pending);
            }
        } else if (tgc == game::StageTargetClass::Person) {
            ok.assign(static_cast<std::size_t>(fw) * fh, 0);
            const auto& all = world.entities().all();
            for (const core::Entity& t : all) {
                if (!game::stage_person_ok(t, human)) continue;
                for (int dr = -6; dr <= 6; ++dr)
                    for (int dc = -6 + std::abs(dr);
                         dc <= 6 - std::abs(dr); ++dc) {
                        const int c2 = t.fine_col + dc,
                                  r2 = t.fine_row + dr;
                        if (c2 < 0 || r2 < 0 || c2 >= fw || r2 >= fh)
                            continue;
                        ok[static_cast<std::size_t>(r2) * fw + c2] = 1;
                    }
            }
        }
        // The Clipboard's highlight plane (+11644, map message {5,2}),
        // narrowed by the armed order's mask (0x50F050 L65-66). Same wash: the
        // retail plane's colour was not traced.
        if (cb_lit && clip.cb.highlight.size() == static_cast<std::size_t>(fw) * fh) {
            if (ok.empty()) {
                ok = clip.cb.highlight;
            } else {
                for (std::size_t i = 0; i < ok.size(); ++i) ok[i] &= clip.cb.highlight[i];
            }
        }
        if (!ok.empty()) {
            // Reduction of record: a wash with a firmer rim, not retail's
            // COLORFILL + EcoOverlay pass (0x4EE5B0 L715-743). Interior
            // pixels 4:4, BOUNDARY pixels (a 4-neighbour maps to an
            // ineligible cell) 2:6. the "highlighted in blue".
            const Rgba blue{70, 110, 220, 255};
            const auto cell_ok_px = [&](int qx, int qy) -> bool {
                const int fc3 = pj.cell_x(static_cast<float>(qx));
                const int fr3 = pj.cell_y(static_cast<float>(qy));
                if (fc3 < 0 || fr3 < 0 || fc3 >= fw || fr3 >= fh)
                    return false;
                return ok[static_cast<std::size_t>(fr3) * fw + fc3] !=
                       0;
            };
            for (int py = 0; py < mh; ++py)
                for (int px = 0; px < mw; ++px) {
                    const int fc2 = pj.cell_x(static_cast<float>(px));
                    const int fr2 = pj.cell_y(static_cast<float>(py));
                    if (fc2 < 0 || fr2 < 0 || fc2 >= fw || fr2 >= fh)
                        continue;
                    if (ok[static_cast<std::size_t>(fr2) * fw + fc2] ==
                        0)
                        continue;
                    Rgba& o = clip.map.px[
                        static_cast<std::size_t>(py) * mw + px];
                    if (o.a == 0) continue;
                    const bool rim = !cell_ok_px(px - 1, py) ||
                                     !cell_ok_px(px + 1, py) ||
                                     !cell_ok_px(px, py - 1) ||
                                     !cell_ok_px(px, py + 1);
                    const int wb = rim ? 6 : 4;
                    o.r = static_cast<std::uint8_t>(
                        (o.r * (8 - wb) + blue.r * wb) / 8);
                    o.g = static_cast<std::uint8_t>(
                        (o.g * (8 - wb) + blue.g * wb) / 8);
                    o.b = static_cast<std::uint8_t>(
                        (o.b * (8 - wb) + blue.b * wb) / 8);
                }
        }
        // The staged pick reads back RED (block tint at the target).
        // readability: firmer 3:5 fill + a near-solid 1:7
        // border ring (boundary pixels — any 4-neighbour PIXEL maps
        // outside the staged block), so the red block reads at
        // a glance instead of dissolving into the roof art.
        if (clip.target_staged) {
            const Rgba red{205, 60, 40, 255};
            const int tb_c = clip.target_fc / 5,
                      tb_r = clip.target_fr / 5;
            // (8): the area pick reads back cell by cell.
            const int sel_w = world.grid() ? static_cast<int>(world.grid()->fine_width()) : 0;
            const auto picked = [&](int fc2, int fr2) {
                if (clip.area_sel.empty())
                    return fc2 / 5 == tb_c && fr2 / 5 == tb_r;
                const std::size_t i = static_cast<std::size_t>(fr2) * sel_w +
                                      static_cast<std::size_t>(fc2);
                return fc2 < sel_w && i < clip.area_sel.size() && clip.area_sel[i] != 0;
            };
            const auto in_block_px = [&](int qx, int qy) -> bool {
                const int fc3 = pj.cell_x(static_cast<float>(qx));
                const int fr3 = pj.cell_y(static_cast<float>(qy));
                return fc3 >= 0 && fr3 >= 0 && picked(fc3, fr3);
            };
            for (int py = 0; py < mh; ++py)
                for (int px = 0; px < mw; ++px) {
                    const int fc2 = pj.cell_x(static_cast<float>(px));
                    const int fr2 = pj.cell_y(static_cast<float>(py));
                    if (fc2 < 0 || fr2 < 0 || !picked(fc2, fr2))
                        continue;
                    Rgba& o = clip.map.px[
                        static_cast<std::size_t>(py) * mw + px];
                    if (o.a == 0) continue;
                    const bool rim = !in_block_px(px - 1, py) ||
                                     !in_block_px(px + 1, py) ||
                                     !in_block_px(px, py - 1) ||
                                     !in_block_px(px, py + 1);
                    const int wred = rim ? 7 : 5;
                    o.r = static_cast<std::uint8_t>(
                        (o.r * (8 - wred) + red.r * wred) / 8);
                    o.g = static_cast<std::uint8_t>(
                        (o.g * (8 - wred) + red.g * wred) / 8);
                    o.b = static_cast<std::uint8_t>(
                        (o.b * (8 - wred) + red.b * wred) / 8);
                }
        }
    }
    clip.map_w = mw;
    clip.map_h = mh;
    clip.map_dirty = false;
}

void MapPage::draw(const BookPaint& p, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    const AppAssets& a = bx_.app.assets;
    const auto& mg_map = a.mg_map;
    const auto& mg_ll = a.mg_ll;
    present::Framebuffer& out = p.out;
    const PageSpace& ps = p.ps;
    const WidgetRect wr = book_map_wrect(clip, ps);
    // The Rooftop carries the mobile pass, so it refreshes every frame like the
    // retail window; the City Plan has no mobiles (0x4EE5B0).
    if (clip.map_dirty || clip.map_w != wr.w ||
        clip.map_zoom >= ui::kBookMapRoofLevel)
        rebuild(ps, mx, my);
    const int mx0 = wr.x, my0 = wr.y;
    for (int y = 0; y < clip.map.h; ++y) {
        const int oy = my0 + y;
        if (oy < 0 || oy >= out.h) continue;
        for (int x = 0; x < clip.map.w; ++x) {
            const int ox = mx0 + x;
            if (ox < 0 || ox >= out.w) continue;
            const Rgba c =
                clip.map.px[static_cast<std::size_t>(y) * clip.map.w + x];
            if (c.a == 0) continue;   // page plate shows through
            out.px[static_cast<std::size_t>(oy) * out.w + ox] = c;
        }
    }
    // (8): the live drag's 1-px outline in pal 255 (0x756FE0 tail): the
    // picked cell span.
    if (clip.area_band && a.pal) {
        const ui::BookMapProj pj = book_map_proj(clip, ps, bx_.app.world.grid());
        const int c0 = std::min(clip.band_c0, clip.band_c1);
        const int c1 = std::max(clip.band_c0, clip.band_c1) + 1;
        const int r0 = std::min(clip.band_r0, clip.band_r1);
        const int r1 = std::max(clip.band_r0, clip.band_r1) + 1;
        const int x0 = mx0 + static_cast<int>(pj.px_x(96.0f * static_cast<float>(c0)));
        const int x1 = mx0 + static_cast<int>(pj.px_x(96.0f * static_cast<float>(c1)));
        const int y0 = my0 + static_cast<int>(pj.px_y(96.0f * static_cast<float>(r0)));
        const int y1 = my0 + static_cast<int>(pj.px_y(96.0f * static_cast<float>(r1)));
        const Rgba ink = (*a.pal)[static_cast<std::uint8_t>(ui::kBandInk)];
        const auto plot = [&](int x, int y) {
            if (x >= mx0 && y >= my0 && x < mx0 + clip.map.w &&
                y < my0 + clip.map.h && x >= 0 && y >= 0 && x < out.w && y < out.h)
                out.px[static_cast<std::size_t>(y) * out.w + x] = ink;
        };
        for (int x = x0; x <= x1; ++x) {
            plot(x, y0);
            plot(x, y1);
        }
        for (int y = y0; y <= y1; ++y) {
            plot(x0, y);
            plot(x1, y);
        }
    }
    // The press label of this level's child (0x4EC3D0 / 0x754570
    // plate: fill 253, rule 213, text 134 at (3, 3)), scrolling with the map.
    // Recorded reduction: the plate is clipped to the map client; the text is
    // drawn only while the whole label is inside it.
    if (clip.map_label.active && clip.map_label.level == clip.map_zoom && a.pal) {
        const BookState::MapLabel& lb = clip.map_label;
        const ui::BookMapProj pj = book_map_proj(clip, ps, bx_.app.world.grid());
        const int lx = mx0 + static_cast<int>(pj.px_x(lb.wx));
        const int ly = my0 + static_cast<int>(pj.px_y(lb.wy));
        const auto& pal = *a.pal;
        const int x0 = std::max({lx, mx0, 0}), y0 = std::max({ly, my0, 0});
        const int x1 = std::min({lx + lb.w, mx0 + clip.map.w, out.w});
        const int y1 = std::min({ly + lb.h, my0 + clip.map.h, out.h});
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const bool edge = x == lx || y == ly || x == lx + lb.w - 1 || y == ly + lb.h - 1;
                out.px[static_cast<std::size_t>(y) * out.w + x] = pal[edge ? 213 : 253];
            }
        if (lx >= mx0 && ly >= my0 && lx + lb.w <= mx0 + clip.map.w &&
            ly + lb.h <= my0 + clip.map.h) {
            const SprFont* f = a.tip_font ? &*a.tip_font : a.ui_font ? &*a.ui_font : nullptr;
            hud_text(out, f, lx + 3, ly + 3, 1, pal[134], lb.text);
        }
    }
    // The control strips (0x472AD0 / 0x472B90): edge plate, zoom strip with the
    // live view lit (hover previews the others), filter strip with each set
    // layer lit. Every piece at its record berth + the frame's own offset.
    if (mg_map) {
        p.put_hotB(mg_ll, 62, ui::kBMapEdge);
        p.put_hotB(mg_map, 0, ui::kBMapZoomStrip);
        const auto item_xy = [&](const ui::B& base, int i, int& wx, int& wy) {
            const int ix = ps.hi ? ui::kMapStripX8[i] : ui::kMapStripX6[i];
            const int iy = ps.hi ? ui::kMapStripY8[i] : ui::kMapStripY[i];
            wx = ps.ox + static_cast<int>(
                             static_cast<float>((ps.hi ? base.x8 : base.x6) + ix) * ps.s);
            wy = ps.oy + static_cast<int>(
                             static_cast<float>((ps.hi ? base.y8 : base.y6) + iy) * ps.s);
        };
        for (int i = 0; i < 3; ++i) {
            const WidgetRect ir = strip_item(ps, ui::kBMapZoomStrip, i);
            const bool active = i < 2 && clip.map_zoom == ui::kBookMapPlanLevel + i;
            if (active || point_in_rect(mx, my, ir.x, ir.y, ir.w, ir.h)) {
                int wx = 0, wy = 0;
                item_xy(ui::kBMapZoomStrip, i, wx, wy);
                p.put_at(mg_map, 1 + static_cast<std::size_t>(i), wx, wy, true);
            }
        }
        p.put_hotB(mg_map, 7, ui::kBMapFilterStrip);
        for (int i = 0; i < 9; ++i) {
            const unsigned mask =
                static_cast<unsigned>(WorldStripWindow::layer_mask(108 + i));
            if (mask != 0 && (clip.map_layers & mask)) {
                int wx = 0, wy = 0;
                item_xy(ui::kBMapFilterStrip, i, wx, wy);
                p.put_at(mg_map, 8 + static_cast<std::size_t>(i), wx, wy, true);
            }
        }
    }
}

bool MapPage::armed_live(const PageSpace& cps, float mx, float my) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const auto tgc = game::stage_target_class(
        static_cast<core::OrderKind>(clip.order_pending));
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const int hfc = pj.cell_x(mx - static_cast<float>(wr.x));
    const int hfr = pj.cell_y(my - static_cast<float>(wr.y));
    const bool on_dia = world.grid() && hfc >= 0 && hfr >= 0 &&
                        hfc < static_cast<int>(world.grid()->fine_width()) &&
                        hfr < static_cast<int>(world.grid()->fine_height());
    const int human = human_gang_idx(world);
    bool cell_ok = false, intel = false, near_p = false,
         snap_ok = false;
    if (on_dia && world.grid()) {
        const auto pk = static_cast<core::OrderKind>(
            clip.order_pending);
        const core::CityGrid& sg = *world.grid();
        if (tgc == game::StageTargetClass::KnownBuilding) {
            cell_ok = building_stage_ok(clip, sg, hfc, hfr,
                                          human, pk);
            // Rooftop edge forgiveness: the click's r=2
            // snap keeps the cursor honest along
            // business edges (book_snap_radius = 0
            // below Rooftop — misses navigate there).
            const int rad =
                ui::book_snap_radius(clip.map_zoom);
            for (int dr2 = -rad;
                 dr2 <= rad && !cell_ok && !snap_ok;
                 ++dr2)
                for (int dc2 = -rad;
                     dc2 <= rad && !snap_ok; ++dc2) {
                    const int md = std::abs(dc2) +
                                   std::abs(dr2);
                    if (md == 0 || md > rad) continue;
                    const int c2 = hfc + dc2;
                    const int r2 = hfr + dr2;
                    if (c2 < 0 || r2 < 0 ||
                        c2 >= static_cast<int>(
                                  sg.fine_width()) ||
                        r2 >= static_cast<int>(
                                  sg.fine_height()))
                        continue;
                    snap_ok = building_stage_ok(clip,
                        sg, c2, r2, human, pk);
                }
            if (!cell_ok)
                intel = game::stage_deny_is_intel(
                    sg, hfc, hfr, human);
        } else if (tgc == game::StageTargetClass::Person) {
            const auto& all = world.entities().all();
            for (std::size_t i = 0;
                 i < all.size() && !near_p; ++i) {
                const core::Entity& t = all[i];
                if (!game::stage_person_ok(t, human))
                    continue;
                const int d =
                    std::abs(
                        static_cast<int>(t.fine_col) -
                        hfc) +
                    std::abs(
                        static_cast<int>(t.fine_row) -
                        hfr);
                near_p = d <= 6;
            }
            if (!near_p)
                intel = game::stage_deny_is_intel(
                    sg, hfc, hfr, human);
        }
    }
    // U8: a Ground area page's press acts only where its release would
    // toggle a cell (0x755FF0): the cell itself (mode 3) or any cell of its
    // block (modes 4 / 7) in the pick set; elsewhere the pointer denies.
    // U9.1: Set Up takes the staged type's sites only.
    if (clip.order_pending == static_cast<int>(core::OrderKind::SetUpBusiness))
        return on_dia && setup_site_ok(world, clip.setup, hfc, hfr, human);
    const int amode = ui::area_pick_mode(clip.order_pending);
    if (tgc == game::StageTargetClass::Ground && amode != 0) {
        if (!on_dia || !world.grid()) return false;
        const auto pk = static_cast<core::OrderKind>(clip.order_pending);
        clip.strip_cover.refresh(world);   // U8-INFER: the page planes
        if (amode == 3)
            return ground_pick_ok(clip, *world.grid(), hfc, hfr, human, pk);
        for (int r = hfr - hfr % 5; r < hfr - hfr % 5 + 5; ++r)
            for (int c = hfc - hfc % 5; c < hfc - hfc % 5 + 5; ++c)
                if (ground_pick_ok(clip, *world.grid(), c, r, human, pk))
                    return true;
        return false;
    }
    return ui::book_hover_live(tgc, clip.map_zoom,
                               on_dia, cell_ok, intel,
                               near_p, snap_ok);
}

// The lieutenant the Lieutenant's Area layer allocates to (the
// plan's +480, 0x5E5C40 case 4: the card's lieutenant), SIZE_MAX = the layer
// is off or the card is not a lieutenant's.
std::size_t MapPage::lt_area_lieutenant() const {
    const BookState& clip = bx_.st;
    if (!clip.lt_area_on || clip.roster.empty()) return SIZE_MAX;
    const std::size_t ent = clip.roster[std::min(
        static_cast<std::size_t>(std::max(0, clip.roster_sel)),
        clip.roster.size() - 1)];
    const auto& all = bx_.app.world.entities().all();
    return ent < all.size() && all[ent].alive && all[ent].raw_tag == 28 ? ent : SIZE_MAX;
}

bool MapPage::card_band_live() const {
    const BookState& clip = bx_.st;
    return ui::area_pick_mode(clip.order_pending) != 0 && !clip.area_band_dead &&
           !(clip.lt_area_on && lt_area_lieutenant() == SIZE_MAX);
}

bool MapPage::band_step(const PageSpace& ps, float press_x, float press_y,
                        float mx, float my, bool latched, bool released,
                        bool lmb_down) {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (clip.order_pending != clip.area_sel_kind || !clip.target_staged) {
        clip.area_sel.clear();
        clip.area_sel_kind = clip.order_pending;
    }
    const auto cancel = [&] {
        const bool was = clip.area_band;
        clip.area_band = false;
        clip.area_click_pending = false;
        return was;
    };
    // What enables the band (the plan's +432). Retail sets it for
    // the area pick modes 3 / 4 / 7 (0x759DA0) AND, on every draw, while the
    // Lieutenant's Area layer is on with a lieutenant on the card (0x756FE0
    // L317-331: `+512 & 8` and +480 resolved), whatever the pick mode - so
    // the layer's drag needs no armed area order. A press that does not move
    // is the same band, one tile wide (lt_area_click notes it, the release
    // below applies it), and it does not recentre the map: retail's client
    // press 0x7564E0 (City Plan 0x4ED9B0) acts for the pick modes 1 / 5 / 2
    // and scrolls nothing (read, and pinned by
    // rev3_r6_lt_area_press_toggles_and_does_not_recentre).
    // Two retail quirks of +432 the recode had not ported.
    // Switching the layer off over an area card clears +432 with the layer
    // (the off message {0x800000, 8}), and nothing but the next arm sets it
    // again, so the card's band stays dead (BookState::area_band_dead). And
    // with the layer on but no lieutenant resolved (+480 null) the draw
    // 0x756FE0 clears +432 every frame: no band at all, the card's included
    // (had given a non-lieutenant card its own band back).
    const std::size_t lieut = lt_area_lieutenant();
    if ((!card_band_live() && lieut == SIZE_MAX) || !up() || !session_.view ||
        !world.grid() || !(clip.map_scale > 0))
        return cancel();
    const WidgetRect wr = book_map_wrect(clip, ps);
    const ui::BookMapProj pj = book_map_proj(clip, ps, world.grid());
    const auto cell_at = [&](float x, float y, int& c, int& r) {
        if (!point_in_rect(x, y, wr.x, wr.y, wr.w, wr.h)) return false;
        c = pj.cell_x(x - static_cast<float>(wr.x));
        r = pj.cell_y(y - static_cast<float>(wr.y));
        return c >= 0 && r >= 0 &&
               c < static_cast<int>(world.grid()->fine_width()) &&
               r < static_cast<int>(world.grid()->fine_height());
    };
    if (latched) {
        int c0 = 0, r0 = 0, c1 = 0, r1 = 0;
        if (!clip.area_band) {
            if (!cell_at(press_x, press_y, c0, r0)) return false;
            if (!cell_at(mx, my, c1, r1)) return false;
            if (c0 == c1 && r0 == r1) return false;   // still a click
            clip.area_band = true;
            clip.area_click_pending = false;
            clip.band_c0 = c0;
            clip.band_r0 = r0;
        }
        if (cell_at(mx, my, c1, r1)) {
            clip.band_c1 = c1;
            clip.band_r1 = r1;
        }
        return false;
    }
    // 0x755FF0 applies at the release, a 1-tile click included: the press
    // edge only noted the pick (armed_click / lt_area_click). The layer's
    // arm comes first and, as for a drag below, alone.
    if (clip.area_click_pending && !lmb_down) {
        clip.area_click_pending = false;
        if (lieut != SIZE_MAX)   // The layer's one-block pick
            (void)bx_.app.cmd.toggle_lieutenant_area(
                {static_cast<std::uint32_t>(lieut) + 1, clip.band_c0 / 5,
                 clip.band_r0 / 5, clip.band_c0 / 5, clip.band_r0 / 5});
        else
            area_toggle(clip.band_c0, clip.band_r0, clip.band_c0, clip.band_r0);
        clip.map_dirty = true;
        return false;
    }
    if (!released || !clip.area_band) return false;
    clip.area_band = false;
    const int c0 = std::min(clip.band_c0, clip.band_c1);
    const int c1 = std::max(clip.band_c0, clip.band_c1);
    const int r0 = std::min(clip.band_r0, clip.band_r1);
    const int r1 = std::max(clip.band_r0, clip.band_r1);
    // 0x755FF0 (City Plan 0x4ED4F0): the `+512 & 8` arm toggles the card
    // lieutenant's blocks. G8: with an area card armed as
    // well, retail enters the card's arm after it, and that arm does
    // nothing. The layer's arm walks the band with the row variable both
    // arms read (0x75623E-0x75624C leaves var_10 at the last row + 1; the
    // City Plan's `++v3` likewise), so the card's loops see an empty band
    // and only its notice (op 14) is posted. This is the original's
    // behaviour and it is kept: while the layer is on, a drag or a press
    // never reaches the card's own area. (The two are up together only when
    // the layer is switched on over the card: arm_job_card.)
    if (lieut != SIZE_MAX) {
        const CmdResult res = bx_.app.cmd.toggle_lieutenant_area(
            {static_cast<std::uint32_t>(lieut) + 1, c0 / 5, r0 / 5, c1 / 5, r1 / 5});
        (void)res;
    } else {
        area_toggle(c0, r0, c1, r1);
    }
    clip.map_dirty = true;
    bx_.cues.play(UiCue::Click);
    return true;
}

void MapPage::area_toggle(int c0, int r0, int c1, int r1) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    const core::CityGrid& g = *world.grid();
    const int fw = static_cast<int>(g.fine_width());
    const int fh = static_cast<int>(g.fine_height());
    const int kind = clip.order_pending;
    const int human = static_cast<int>(human_gang_slot(world));
    // U8: the same set the overlay lights (pick_mask). It was stage_cell_ok
    // for every kind (9b290131), so Patrol / Ambush / Recruit took only known
    // buildings and Explore, whose targets are the UNKNOWN ones, none at all.
    const std::vector<std::uint8_t> eligible = pick_mask(clip, world, g, human, kind);
    clip.area_sel.resize(eligible.size(), 0);
    clip.area_sel_kind = kind;
    ui::band_apply(ui::area_pick_mode(kind), eligible, clip.area_sel, fw, fh, c0,
                   r0, c1, r1);
    // The first selected cell anchors the order record (0x5B8DC0's dest).
    int fc = -1, fr = -1;
    for (int r = 0; r < fh && fc < 0; ++r)
        for (int c = 0; c < fw; ++c)
            if (clip.area_sel[static_cast<std::size_t>(r) * fw + c]) {
                fc = c;
                fr = r;
                break;
            }
    clip.target_victim = SIZE_MAX;
    if (fc < 0) {
        clip.area_sel.clear();
        clip.target_staged = false;
        clip.order_status = "Pick a target on the map.";
        return;
    }
    clip.target_fc = fc;
    clip.target_fr = fr;
    clip.target_staged = true;
    clamp_staged_crew(clip);     // 0x5B5340
    clip.order_status.clear();   // Retail prints no status here
}

void MapPage::armed_click(const PageSpace& cps, float click_x,
                          float click_y) const {
    [[maybe_unused]] BookState& clip = bx_.st;
    [[maybe_unused]] const core::World& world = bx_.app.world;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    int fc = pj.cell_x(click_x - static_cast<float>(wr.x));
    int fr = pj.cell_y(click_y - static_cast<float>(wr.y));
    const int fine_w = world.grid() ? static_cast<int>(world.grid()->fine_width()) : 0;
    const int fine_h = world.grid() ? static_cast<int>(world.grid()->fine_height()) : 0;
    const bool on_map = fc >= 0 && fr >= 0 && fc < fine_w && fr < fine_h;
    const auto tgc =
        game::stage_target_class(static_cast<core::OrderKind>(
            clip.order_pending));
    // Armed-click zoom grading (ui/book_map.h): the retail two-stage GROUND
    // pick (the City-Plan click zooms to Rooftop; the Rooftop click
    // stages the pavement point).
    // U8: not for the area pages (pick modes 3 / 4 / 7: Recruit, Explore,
    // Patrol, Ambush, ...) - the City Plan child applies their band itself
    // (0x4ED4F0, the 0x755FF0 shape) and the Recruit walkthrough clicks
    // the highlighted blocks straight from the City Plan.
    const int zstep =
        on_map && ui::area_pick_mode(clip.order_pending) == 0
            ? ui::book_pick_zoom_step(tgc, clip.map_zoom)
            : -1;
    if (zstep >= 0) {
        clip.map_zoom = zstep;
        clip.map_cx = ui::book_cell_world(fc);
        clip.map_cy = ui::book_cell_world(fr);
        clip.map_dirty = true;
        clip.order_status =
            zstep == 2
                ? "Rooftop view - place the order."
                : "City Plan - pick the target.";
        bx_.cues.play(UiCue::Click);
        return;
    }
    // The TARGET-STAGE gate (game/target_gate.h —
    // ledger2 row 11 + the features obs-1 join): retail
    // gates at the target stage through known-lists, so
    // business-entity verbs stage only KNOWN (or
    // player-run) building masters, person verbs only a
    // resolved visible+identity-known person (unknown
    // rivals look like civilians — the 0x70C6F1 deny),
    // and ground verbs keep the open map. Refusals ride
    // the established off-map deny surface (status line
    // + snd_invalid — retail's 0x408C01 beep class).
    const int human = human_gang_idx(world);
    bool staged = false;
    std::size_t victim = SIZE_MAX;
    if (on_map) {
        if (tgc == game::StageTargetClass::Person) {
            // Nearest VALID person around the pick —
            // civilians and identity-unknown rivals
            // never enter the candidate set (obs-1).
            const auto& all = world.entities().all();
            int best = INT_MAX;
            for (std::size_t i = 0; i < all.size(); ++i) {
                const core::Entity& t = all[i];
                if (!game::stage_person_ok(t, human))
                    continue;
                const int d =
                    std::abs(static_cast<int>(t.fine_col) -
                             fc) +
                    std::abs(static_cast<int>(t.fine_row) -
                             fr);
                if (d < best) { best = d; victim = i; }
            }
            staged = victim != SIZE_MAX && best <= 6;
            if (!staged) victim = SIZE_MAX;
        } else if (tgc ==
                   game::StageTargetClass::KnownBuilding) {
            // Kind-aware — Buy Premises stages
            // only what its settlement can transfer
            // (the shared buy_target_class contract).
            const auto pk2 = static_cast<core::OrderKind>(
                clip.order_pending);
            staged = world.grid() &&
                     building_stage_ok(clip,
                         *world.grid(), fc, fr, human,
                         pk2);
            // Rooftop edge forgiveness: a
            // street-pixel miss along a business edge
            // snaps to the nearest valid cell within 2
            // (the person-pick <=6 precedent;
            // book_snap_radius = 0 below Rooftop,
            // where a miss navigates instead).
            if (!staged && world.grid()) {
                const core::CityGrid& sg = *world.grid();
                const int rad =
                    ui::book_snap_radius(clip.map_zoom);
                int bd = INT_MAX, bc = -1, brr = -1;
                for (int dr2 = -rad; dr2 <= rad; ++dr2)
                    for (int dc2 = -rad; dc2 <= rad;
                         ++dc2) {
                        const int md = std::abs(dc2) +
                                       std::abs(dr2);
                        if (md == 0 || md > rad ||
                            md >= bd)
                            continue;
                        const int c2 = fc + dc2;
                        const int r2 = fr + dr2;
                        if (c2 < 0 || r2 < 0 ||
                            c2 >= static_cast<int>(
                                      sg.fine_width()) ||
                            r2 >= static_cast<int>(
                                      sg.fine_height()))
                            continue;
                        if (building_stage_ok(clip,
                                sg, c2, r2, human,
                                pk2)) {
                            bd = md;
                            bc = c2;
                            brr = r2;
                        }
                    }
                if (bc >= 0) {
                    fc = bc;   // snapped pick — the
                    fr = brr;  // status + red bake
                    staged = true;   // follow it
                }
            }
        } else if (clip.order_pending ==
                   static_cast<int>(core::OrderKind::SetUpBusiness)) {
            // U9.1: a site of the staged type only (pick_setup_site_ok).
            staged = setup_site_ok(world, clip.setup, fc, fr, human);
        } else {
            staged = true;
        }
    }
    // (8): an area page's single click toggles one cell / block ("added to
    // or removed from the selection using single clicks").
    if (staged && victim == SIZE_MAX &&
        ui::area_pick_mode(clip.order_pending) != 0) {
        clip.area_click_pending = true;
        clip.band_c0 = fc;
        clip.band_r0 = fr;
        bx_.cues.play(UiCue::Click);
        return;
    }
    if (staged) {
        // The pick commits ONLY on a valid stage
        // (a later misclick must not wipe a
        // held pick — retail's job card keeps its
        // target until replace/cancel/confirm).
        clip.target_fc = fc;
        clip.target_fr = fr;
        clip.target_victim = victim;
        clip.target_staged = true;
        clamp_staged_crew(clip);   // 0x5B5340
        clip.map_dirty = true;   // red target bake
        // U1: name the staged target like the retail
        // job card (venue / street form, no cells).
        clip.order_status.clear();   // Retail prints no status here
        std::printf("[stage] kind 0x%02X target %d,%d "
                    "staged%s\n",
                    clip.order_pending, fc, fr,
                    clip.target_victim != SIZE_MAX
                        ? " (person)"
                        : "");
        bx_.cues.play(UiCue::Click);
    } else {
        // Non-destructive deny: status + beep
        // only — an already-staged pick (and its red
        // bake) survives the misclick untouched.
        // UX10-01(a): the unknown-target deny gets its
        // own TEACHING line — a mask-0 building pick is
        // "you haven't scouted this", not "nothing
        // there" (the shared misclick string taught
        // nothing; retail had no deny string at all, so
        // the split is a recode-surface refinement).
        // Beep + no-stage (the retail deny surface)
        // unchanged on every arm. Phrasing sized to the
        // status band (the long report suggestion ran
        // under the roster card strip); the deck slide
        // carries the full walk-a-man-past lesson.
        const bool intel_deny =
            on_map &&
            tgc == game::StageTargetClass::KnownBuilding &&
            world.grid() &&
            game::stage_deny_is_intel(*world.grid(), fc,
                                      fr, human);
        if (on_map &&
            ui::book_miss_navigates(clip.map_zoom,
                                    intel_deny)) {
            // A generic City-Plan miss
            // NAVIGATES — zoom to Rooftop centred on
            // the pick (the two-stage shape); a
            // plan fine cell is ~6 px, so the miss is
            // aim noise, not a target claim. Rooftop
            // misses and the intel deny (teaching
            // line) keep the beep below.
            clip.map_zoom = 2;
            clip.map_cx = ui::book_cell_world(fc);
            clip.map_cy = ui::book_cell_world(fr);
            clip.map_dirty = true;
            clip.order_status =
                "Rooftop view - pick the target.";
            std::printf("[stage] kind 0x%02X miss %d,%d"
                        " -> rooftop\n",
                        clip.order_pending, fc, fr);
            bx_.cues.play(UiCue::Click);
        } else {
        clip.order_status =
            intel_deny ? "Unknown place - scout it first."
                       : "";   // Retail only plays NotValid
        std::printf("[stage] kind 0x%02X pick %d,%d "
                    "DENIED (%s)\n",
                    clip.order_pending, fc, fr,
                    !on_map ? "off-map"
                    : tgc == game::StageTargetClass::Person
                        ? "no known person"
                    : intel_deny ? "unknown target"
                                 : "no business there");
        bx_.cues.play(UiCue::Invalid);
        }
    }
}

// The press on the map client while the Lieutenant's Area layer
// owns the pointer (nothing armed, or the layer switched on over an armed
// area card: layout's layer_press). Like an area page's single click it only
// notes the cell; the release toggles its block (0x755FF0 runs at the
// release, a one-tile pick included). It does not recentre the map: the band
// reads the press point through the same projection a moment later.
void MapPage::lt_area_click(const PageSpace& cps, float click_x,
                            float click_y, bool cue) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!world.grid()) return;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const int fc = pj.cell_x(click_x - static_cast<float>(wr.x));
    const int fr = pj.cell_y(click_y - static_cast<float>(wr.y));
    if (fc < 0 || fr < 0 || fc >= static_cast<int>(world.grid()->fine_width()) ||
        fr >= static_cast<int>(world.grid()->fine_height()))
        return;
    clip.area_click_pending = true;
    clip.band_c0 = fc;
    clip.band_r0 = fr;
    if (cue) bx_.cues.play(UiCue::Click);
}

// The unarmed, layer-off press on the book map. The map
// stands for the City Plan child at the City Plan level and the Rooftop child
// at the Rooftop level; neither scrolls on a client press.
//  * City Plan (0x4EC770 L156-168): the block under the press, when on the
//    map, gets the 0x4EC3D0 label for 4 s: its zone's text (block +0x64),
//    w = text + 6, h = font + 6, above the pointer ((x - w / 2, y - h - 5)),
//    pushed back inside the client (right / bottom edge, then x < 0 -> 4,
//    y < 0 -> 0); the plate fill 253, rule 213, text 134 at (3, 3).
//  * Rooftop (0x754420): a press inside the live chip opens the business
//    popup 0x752BD0 on the chip's cell; else the cell under ((x + scroll) /
//    20, (y + scroll + 2) / 20): none -> nothing; one -> the chip goes; a
//    typed cell (vt+0x20 > 0) pressed again while the double-click latch
//    dword_7B3B78 holds and it is the chip's cell dword_902C6C opens the
//    popup, else gets the 0x754570 chip (same geometry and plate) for 4 s.
//    Recorded reductions, as the street's own 0x754420 port: the latch is
//    "the chip still live on that cell", a typed cell is one make_cell_info
//    answers, the chip's text is the street chip's (kind / type text,
//    "Unknown" until the business is known).
// The popup itself is the shell's (biz_open_fc / _fr): retail's factory makes
// it on top of the z-list (0x62CC00 afterSlot -1) and the book's window never
// raises itself over it (MgmtPanel ctor 0x5FC220: this[14] = 0, so the
// click raise 0x7357E0 does nothing).
void MapPage::plain_press(const PageSpace& cps, float click_x,
                          float click_y) const {
    BookState& clip = bx_.st;
    const core::World& world = bx_.app.world;
    if (!world.grid()) return;
    const core::CityGrid& g = *world.grid();
    const int level = clip.map_zoom;
    if (level != ui::kBookMapPlanLevel && level < ui::kBookMapRoofLevel) return;
    const WidgetRect wr = book_map_wrect(clip, cps);
    const ui::BookMapProj pj = book_map_proj(clip, cps, world.grid());
    const float rx = click_x - static_cast<float>(wr.x);
    const float ry = click_y - static_cast<float>(wr.y);
    BookState::MapLabel& lb = clip.map_label;
    const AppAssets& as = bx_.app.assets;
    const SprFont* f = as.tip_font ? &*as.tip_font : as.ui_font ? &*as.ui_font : nullptr;
    const auto place = [&](std::string text, int fc, int fr) {
        const int w = (f ? f->text_width(text) : static_cast<int>(text.size()) * 6) + 6;
        const int h = (f ? f->line_height() : 8) + 6;
        int x = static_cast<int>(rx) - (w >> 1);
        int y = static_cast<int>(ry) - h - 5;
        if (x + w > wr.w) x = wr.w - w;
        if (y + h > wr.h) y = wr.h - h;
        if (x < 0) x = 4;
        if (y < 0) y = 0;
        lb.active = true;
        lb.level = level;
        lb.text = std::move(text);
        lb.wx = pj.world_x(static_cast<float>(x));
        lb.wy = pj.world_y(static_cast<float>(y));
        lb.w = w;
        lb.h = h;
        lb.fc = fc;
        lb.fr = fr;
        lb.left = 4.0;   // GetTickCount() + 4000
    };
    const int fw = static_cast<int>(g.fine_width()), fh = static_cast<int>(g.fine_height());
    if (level == ui::kBookMapPlanLevel) {
        const int fc = pj.cell_x(rx), fr = pj.cell_y(ry);
        if (fc < 0 || fr < 0 || fc >= fw || fr >= fh) return;
        const std::size_t blk = static_cast<std::size_t>(fr / 5) * g.width() +
                                static_cast<std::size_t>(fc / 5);
        place(present::CityPlanView::zone_label(g.block_zone(blk)), fc, fr);
        return;
    }
    // The Rooftop child: a press on the live chip is its button.
    if (lb.active && lb.level == level) {
        const float lx = pj.px_x(lb.wx), ly = pj.px_y(lb.wy);
        if (rx >= lx && rx <= lx + static_cast<float>(lb.w) && ry >= ly &&
            ry <= ly + static_cast<float>(lb.h)) {
            clip.biz_open_fc = lb.fc;
            clip.biz_open_fr = lb.fr;
            lb.active = false;
            return;
        }
    }
    const int fc = pj.cell_x(rx), fr = pj.cell_y(ry + 2.0f * pj.s);
    if (fc < 0 || fr < 0 || fc >= fw || fr >= fh) return;
    const bool again = lb.active && lb.level == level && lb.fc == fc && lb.fr == fr;
    lb.active = false;   // this[99] = 0
    if (!as.econ) return;
    const auto info = make_cell_info(g, *as.econ, fc, fr, world.economy());
    if (!info) return;
    if (again) {
        clip.biz_open_fc = fc;
        clip.biz_open_fr = fr;
        return;
    }
    std::string text = !info->kind_name.empty()   ? info->kind_name
                       : !info->type_text.empty() ? info->type_text
                                                  : "Unknown";
    if (const core::Cell* kc = g.at(static_cast<std::uint32_t>(fc), static_cast<std::uint32_t>(fr))) {
        kc = game::resolve_master(g, *kc);
        if (kc && (kc->is_business() || kc->type == 2 || kc->type == 4) &&
            !bx_.wq.biz_known(kc))
            text = "Unknown";
    }
    place(std::move(text), fc, fr);
}

}  // namespace goc::game::ui::book
