// Book map zoom/geometry model.
//
// RETAIL TRUTH: the Organizer's map pages are flat, scrolled TILE VIEWS. The
// mode-2 child is the City Plan class 0x4EAD90 (32-px BLOCK tiles,
// present::CityPlanView) and the mode-4 child the Rooftop class 0x7534F0
// (20-px FINE tiles, present::RooftopView); Space toggles them (GOG ReadMe §IV)
// and the zoom strip's 779 / 780 pick them (tooltip rows 216 / 217: City Plan /
// Rooftop View). Captures,
// ui19_rooftop_plain.png, sweep17_*.
//
// (user report 2026-11-05, "messy artifacts on the map"): the page used to
// be an IsoView render minified to 32/480 - every building sprite reduced to
// speckle, a map mode retail never draws here. The page now renders the two
// retail views at their own design pixels, so its coordinates are RETAIL WORLD
// px: flat, 96 per fine cell, 480 per block (the 0x414BA0 L131-138 scroll
// hand-over, 96*hq + 48). The whole-city overview rung and the world-viewport
// rect, both recode extensions, are gone with the iso page.
//
//   level 1 = City Plan, 32/480 design px per world px,
//   level 2 = Rooftop,   20/96.
//
// Two-stage target pick ("The map zooms in to the Rooftop View. Some
// orders require you to make a further definition of a target"): GROUND
// anchor picks (Go to family) zoom City Plan -> Rooftop first and stage on
// the Rooftop click; building/person picks stage at any level (22
// book blocks straight from the City Plan).
#pragma once

#include <algorithm>
#include <cmath>

#include "game/target_gate.h"

namespace goc::game::ui {

inline constexpr int kBookMapPlanLevel = 1, kBookMapRoofLevel = 2;
inline constexpr float kBookMapBlockZoom = 32.0f / 480.0f;   // City Plan
inline constexpr float kBookMapPlanZoom = 20.0f / 96.0f;     // Rooftop

// Design px per world px for a book-map level.
inline float book_map_zoom(int level) {
    return level >= kBookMapRoofLevel ? kBookMapPlanZoom : kBookMapBlockZoom;
}

// The page's transform. Window px are measured from the map client's top-left.
// (cam_x, cam_y) = the view's camera in design px (this[70]/[71]); s = window
// px per design px, the book's page scale.
struct BookMapProj {
    float zoom = kBookMapBlockZoom;
    float s = 1.0f;
    int cam_x = 0, cam_y = 0;
    int dw = 0, dh = 0;   // the client in design px
    float scale() const { return zoom * s; }   // window px per world px
    float world_x(float px) const {
        return (static_cast<float>(cam_x) + px / s) / zoom;
    }
    float world_y(float py) const {
        return (static_cast<float>(cam_y) + py / s) / zoom;
    }
    float px_x(float wx) const {
        return (wx * zoom - static_cast<float>(cam_x)) * s;
    }
    float px_y(float wy) const {
        return (wy * zoom - static_cast<float>(cam_y)) * s;
    }
    // The fine cell under a client point (may be off the map: negative or
    // past the grid).
    int cell_x(float px) const {
        return static_cast<int>(std::floor(world_x(px) / 96.0f));
    }
    int cell_y(float py) const {
        return static_cast<int>(std::floor(world_y(py) / 96.0f));
    }
};
// A fine cell's centre in world px.
inline float book_cell_world(int c) { return 96.0f * static_cast<float>(c) + 48.0f; }

// Armed-click zoom grading: the level an armed on-map click ZOOMS the map
// to (recentred on the pick) instead of staging, or -1 = stage here.
//   * GROUND anchors keep the retail two-stage: City Plan ->
//     Rooftop, stage on the Rooftop click.
//   * Building/person picks stage from City Plan or Rooftop.
inline int book_pick_zoom_step(goc::game::StageTargetClass tc, int level) {
    if (tc == goc::game::StageTargetClass::Ground && level == 1) return 2;
    return -1;
}

// Cursor-anchored zoom recentre (wave-22 wheel QoL): keep the world point
// under the cursor stationary across a scale change — the modern wheel
// contract (the zoom strip's centre-held step stays for its buttons).
// off_px = the cursor's offset from the page-map centre in cache px;
// returns the new scroll centre (the caller's rebuild clamp then applies).
inline float book_zoom_recentre(float centre, float off_px, float old_scale,
                                float new_scale) {
    if (old_scale <= 0.0f || new_scale <= 0.0f) return centre;
    return centre + off_px * (1.0f / old_scale - 1.0f / new_scale);
}

// Armed-MISS grading below Rooftop (wave-22): a stage attempt that found
// no valid target at City Plan zooms IN to Rooftop centred on the pick
// (the two-stage shape) instead of deny-beeping — a City-Plan fine
// cell is ~6 px, so a miss there is aim noise, not a target claim. The
// intel deny ("scout it first") keeps its teaching line at every level,
// and Rooftop misses stay real denies (full magnification, real miss).
inline bool book_miss_navigates(int level, bool intel_deny) {
    return level < 2 && !intel_deny;
}

// Building-pick snap radius in fine cells (wave-22): Rooftop picks snap
// to the nearest valid cell within 2 (a street-pixel miss along a
// business edge stages the business — the person-pick <=6 snap
// precedent, the "areas that are or possess valid targets"); lower
// levels navigate instead (book_miss_navigates), overview never stages
// (book_pick_zoom_step).
inline int book_snap_radius(int level) { return level >= 2 ? 2 : 0; }

// Back-out ladder for Esc / right-click TAP while targeting:
//   2 = clear the staged pick (back to "pick a target on the map"),
//   1 = disarm the pending order (the verb strip stays up),
//   0 = nothing armed (the caller falls through to its own close).
inline int book_backout_step(bool order_pending, bool target_staged) {
    if (order_pending && target_staged) return 2;
    if (order_pending) return 1;
    return 0;
}

// Armed-HOVER liveness (the wave-22 cursor/click agreement — the stuck-deny
// report): the deny cursor shows ONLY where the armed click would actually
// refuse. The click machine (the app map-pick + the helpers above) ACTS —
// stages, zoom-grades, miss-navigates, or edge-snaps — everywhere else, and
// a cursor that says deny over a click that acts is a broken promise: at
// the City-Plan rung a valid master is ~6 px (overview ~2 px), so the old
// exact-stage hover test read deny over virtually the whole map while any
// building/person verb was armed. Inputs are the click path's own probes:
//   on_diamond  = screen_to_cell hit the iso diamond,
//   cell_ok     = stage_cell_ok at the hovered cell (building class),
//   intel_deny  = stage_deny_is_intel at the hovered cell,
//   person_near = a stage_person_ok person within the <=6 pick range,
//   snap_ok     = a valid building cell within book_snap_radius (Rooftop
//                 edge forgiveness).
inline bool book_hover_live(goc::game::StageTargetClass tc, int level,
                            bool on_diamond, bool cell_ok, bool intel_deny,
                            bool person_near, bool snap_ok) {
    if (tc == goc::game::StageTargetClass::Ground)
        return level < 2 || on_diamond;   // plan: zoom/grade; rooftop: stage
    if (!on_diamond) return false;   // building/person void pick denies
    if (tc == goc::game::StageTargetClass::KnownBuilding
            ? (cell_ok || snap_ok)
            : person_near)
        return true;                     // the click stages here
    return level < 2 && !intel_deny;     // a City-Plan miss navigates
}

}  // namespace goc::game::ui
