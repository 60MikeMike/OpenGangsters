// The Rooftop view's draw (0x756FE0) — see rooftop_view.h
// for the retail model and anchors.
//
// Recode notes (reductions, each documented against the retail line):
//  * Tint chain (L456-679, first match wins, in retail's order 8, 4, 2,
//    0x1000, 1+mode 7, 0x20, 0x100, 0x10, 0x80, 0x200, 0x400, 1): drawn are
//    0x10 Land Value and 0x80 Security, 0x200 Hostility
//    and 0x400 Crime Hot Spots. Bits 8 (the lieutenant legend's follow
//    target v200, L456-459), 0x20 / 0x100 (the Controlled / Business
//    legend picks v198/v199 over the business-kind bases map[614..630],
//    L486-602) and the view-request grids 1/2/4/0x1000 (job-card pickers,
//) have no recode source yet: their cells fall through the
//    chain. The layer-1 known-block co-gate (`(layers & 1) == 0 ||
//    0x411D30`) is never armed by the recode.
//  * Security (L616-634): a type 1..10 cell known to the local gang shades
//    ramp[vt+0xE4 >> 1]; vt+0xE4 = 0x524720 on the master (0x6FDB50
//    forwards a part): owner = the racket gang (vt+0xB0, cell+0x30), else
//    the vt+0xA8 person's gang (kinds 28-31: the recode's runner_gang),
//    else 15; it counts the cell's occupant chain - police/FBI kinds
//    0x11-0x14 when the owner is 15, gang kinds 0x1C-0x1F of the owner's
//    gang - capped at 15. The chain = the persons standing on the master
//    cell (riders and the jailed are off it; corpses stay on it).
//  * Hostility (L638-658): the same gate plus a vt+0xA8 record; shade
//    ramp[0x5A4400(record, local) >> 5] = ((h - f + 256) >> 1) >> 5 of the
//    runner person (runner_entity) or the tag-15 occupier (occ_hostility /
//    occ_fear); a gang-run cell with neither has no record (reduction: the
//    recode keeps no HQ boss record on the cell).
//  * Crime Hot Spots (L663-670): a content cell (GetType != 0) in a block
//    whose event counter +0x76 != 0 shades ramp[block +0x74 >> 5]
//    (CityGrid::block_events).
//  * The 0x40 event icons (L807-826): every map cell's event byte (cell
//    vt+0x28 = Cell::event_flags) draws one Headquarters.spr frame (the
//    window+0xA8 bank) at the cell's top-left: value 2 (a death) fr 7, else
//    1 (bomb) fr 6, else 4 (fire) fr 5, else 0x40 fr 4.
//  * Trams draw without the +0x4A track-byte ±1/2 px nudge (the mover
//    anchors each shuttle on its own rail; poi_icons.h).
//  * The 0x800 planes map[610..613] are rebuilt per frame from the block
//    claims with 0x5C3C80's rule: block (bc,br) is gang g's when its claim
//    byte block+0x6A+g is set AND 0x556020 holds — one of the block's
//    inner 3x3 cells owned (runner) or protected (racket) by g is known to
//    the local gang. The diagonal corner bits 0x10-0x80 are never read by
//    the draw and are not built.
//  * The mobile / train passes are not gated on map[1466] (the sim freeze:
//    the book covers the view whenever it is set).
#include "present/views/rooftop_view.h"

#include "core/sim/business_rows.h"

#include <algorithm>
#include <cstddef>
#include <limits>

#include "present/views/poi_icons.h"

namespace goc::present {

using goc::assets::Rgba;

namespace {

int floor_div(int a, int b) {
    int q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

struct Clip {
    int x0, y0, x1, y1;   // [x0,x1) x [y0,y1)
};

void fill(Framebuffer& fb, const Clip& c, int x, int y, int w, int h,
          Rgba col) {
    const int ax = std::max(x, c.x0), ay = std::max(y, c.y0);
    const int bx = std::min(x + w, c.x1), by = std::min(y + h, c.y1);
    col.a = 255;
    for (int py = ay; py < by; ++py) {
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        for (int px = ax; px < bx; ++px) row[px] = col;
    }
}

// A 20x20 tile at (x,y): opaque (BltFast mode 16) or keyed on index 0
// (mode 17, SRCCOLORKEY; the decoded index-0 texel has alpha 0).
void tile(Framebuffer& fb, const Clip& c, const goc::assets::Tile& t, int x,
          int y, bool keyed) {
    for (int ty = 0; ty < t.h; ++ty) {
        const int py = y + ty;
        if (py < c.y0 || py >= c.y1) continue;
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        const Rgba* src = t.pixels.data() + static_cast<std::size_t>(ty) * t.w;
        for (int tx = 0; tx < t.w; ++tx) {
            const int px = x + tx;
            if (px < c.x0 || px >= c.x1) continue;
            Rgba s = src[tx];
            if (keyed) {
                if (s.a == 0) continue;
            } else {
                s.a = 255;
            }
            row[px] = s;
        }
    }
}

// 0x40658C: a sprite frame at its top-left (callers apply the centring).
void sprite(Framebuffer& fb, const Clip& c, const goc::assets::SpriteBank& b,
            int frame, int x, int y) {
    if (frame < 0 || static_cast<std::size_t>(frame) >= b.size()) return;
    const goc::assets::Sprite& s = b[static_cast<std::size_t>(frame)];
    for (int sy = 0; sy < s.h; ++sy) {
        const int py = y + sy;
        if (py < c.y0 || py >= c.y1) continue;
        Rgba* row = fb.px.data() + static_cast<std::size_t>(py) * fb.w;
        const Rgba* src = s.pixels.data() + static_cast<std::size_t>(sy) * s.w;
        for (int sx = 0; sx < s.w; ++sx) {
            const int px = x + sx;
            if (px < c.x0 || px >= c.x1) continue;
            if (src[sx].a != 0) row[px] = src[sx];
        }
    }
}

// The mobile passes' centring: dest = pos - (hot + (dim+1)/2).
void sprite_centred(Framebuffer& fb, const Clip& c,
                    const goc::assets::SpriteBank& b, int frame, int x,
                    int y) {
    if (frame < 0 || static_cast<std::size_t>(frame) >= b.size()) return;
    const goc::assets::Sprite& s = b[static_cast<std::size_t>(frame)];
    sprite(fb, c, b, frame, x - (s.hotspot_x + ((s.w + 1) >> 1)),
           y - (s.hotspot_y + ((s.h + 1) >> 1)));
}

void outline(Framebuffer& fb, const Clip& c, int x0, int y0, int x1, int y1,
             int t, Rgba col) {
    fill(fb, c, x0, y0, x1 - x0, t, col);
    fill(fb, c, x0, y1 - t, x1 - x0, t, col);
    fill(fb, c, x0, y0, t, y1 - y0, col);
    fill(fb, c, x1 - t, y0, t, y1 - y0, col);
}

}  // namespace

int RooftopView::margin_cells(int client_px) {
    int m = ((client_px / kCell) >> 1) + 1;
    if (m % 5) m = m - m % 5 + 5;
    return m;
}

void RooftopView::clamp_camera(int fine_w, int fine_h, int client_w,
                               int client_h, int strip_h, int& cam_x,
                               int& cam_y) {
    const int mx = margin_cells(client_w);
    const int my = margin_cells(client_h);
    const int xmax = kCell * (mx + fine_w) - client_w;
    if (cam_x > xmax) cam_x = xmax;
    if (cam_x < -kCell * mx) cam_x = -kCell * mx;
    const int ymax = kCell * (my + fine_h) + strip_h - client_h;
    if (cam_y > ymax) cam_y = ymax;
    if (cam_y < -kCell * my) cam_y = -kCell * my;
}

void RooftopView::centre_camera(int world_x, int world_y, int map_w,
                                int map_h, int& cam_x, int& cam_y) {
    cam_x = kCell * world_x / 96 - map_w / 2;
    cam_y = kCell * world_y / 96 - map_h / 2;
}

int RooftopView::footprint_w(int client_w) {
    return (kCell * ((client_w << 12) / 192)) >> 12;
}

int RooftopView::footprint_h(int client_h) {
    return (kCell * ((client_h << 12) / 96)) >> 12;
}

int RooftopView::border_frame(int col, int row, int fine_w, int fine_h) {
    const bool row_in = row >= 0 && row < fine_h;
    const bool col_in = col >= 0 && col < fine_w;
    if (col == -1) {
        if (row == -1) return 4;
        if (row == fine_h) return 6;
        return row_in ? 0 : -1;
    }
    if (col == fine_w) {
        if (row == -1) return 5;
        if (row == fine_h) return 7;
        return row_in ? 1 : -1;
    }
    if (col_in) {
        if (row == -1) return 2;
        if (row == fine_h) return 3;
    }
    return -1;
}

bool RooftopView::claim_visible(int g, int bc, int br, int local) const {
    // 0x556020(block, local, g): an inner 3x3 cell owned (vt+88) or
    // protected (vt+96) by g and known to the local gang (vt+144).
    for (int sy = 1; sy <= 3; ++sy)
        for (int sx = 1; sx <= 3; ++sx) {
            const goc::core::Cell* c =
                grid_.at(static_cast<std::uint32_t>(5 * bc + sx),
                         static_cast<std::uint32_t>(5 * br + sy));
            if (c == nullptr) continue;
            if ((c->runner_gang == g || c->racket_gang == g) &&
                c->known_to(local))
                return true;
        }
    return false;
}

int RooftopView::edge_bits(int g, int bc, int br) const {
    const int bw = static_cast<int>(grid_.width());
    const int bh = static_cast<int>(grid_.height());
    const auto owns = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= bw || y >= bh) return false;
        const auto* cl = grid_.block_claims(static_cast<std::uint32_t>(x),
                                            static_cast<std::uint32_t>(y));
        return cl != nullptr && (*cl)[static_cast<std::size_t>(g)] != 0;
    };
    if (g < 0 || g > 3 || !owns(bc, br)) return 0;
    int bits = 15;
    if (owns(bc - 1, br)) bits &= ~4;
    if (owns(bc + 1, br)) bits &= ~8;
    if (owns(bc, br - 1)) bits &= ~1;
    if (owns(bc, br + 1)) bits &= ~2;
    return bits;
}

int RooftopView::security(const goc::core::Cell& m,
                          const std::vector<goc::core::Entity>* entities) {
    int owner = 15;
    if (m.racket_gang >= 0 && m.racket_gang <= 3)
        owner = m.racket_gang;
    else if (m.runner_gang >= 0 && m.runner_gang <= 3)
        owner = m.runner_gang;
    int n = 0;
    if (entities)
        for (const goc::core::Entity& e : *entities) {
            if (e.kind != goc::core::EntityKind::Person || e.aboard || e.custody)
                continue;
            if (e.fine_col != m.fine_col || e.fine_row != m.fine_row) continue;
            const int t = e.raw_tag;
            if (t >= 0x11 && t <= 0x14) {
                if (owner == 15) ++n;
            } else if (t >= 0x1C && t <= 0x1F) {
                if (e.gang == owner) ++n;
            }
        }
    return n > 15 ? 15 : n;
}

int RooftopView::hostility(const goc::core::Cell& m, int g,
                           const std::vector<goc::core::Entity>* entities) {
    if (g < 0 || g > 3) return -1;
    const auto gi = static_cast<std::size_t>(g);
    int h = -1, fe = 0;
    if (m.runner_entity > 0 && entities &&
        m.runner_entity <= entities->size()) {
        const goc::core::Entity& r = (*entities)[m.runner_entity - 1];
        h = r.attitude_hostility[gi];
        fe = r.attitude_fear[gi];
    } else if (m.occupied) {
        h = m.occ_hostility[gi];
        fe = m.occ_fear[gi];
    }
    if (h < 0) return -1;
    return static_cast<std::uint8_t>((h - fe + 256) >> 1);
}

int RooftopView::rail_col() const {
    // Rail column 5*map[183]+2: the el-line's block centre column (the
    // IsoView rail fence rule: the first byte-6 cell's block).
    int col = std::numeric_limits<int>::max();
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    for (int r = 0; r < fh; ++r)
        for (int c2 = 0; c2 < fw && c2 < col; ++c2) {
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(c2),
                                                static_cast<std::uint32_t>(r));
            if (c && c->ground_overlay != 0xFF) col = c2;
        }
    if (col == std::numeric_limits<int>::max()) return -1;
    return 5 * (col / 5) + 2;
}

void RooftopView::render(Framebuffer& fb, int x0, int y0, int w, int h,
                         const RooftopFrame& f,
                         const std::vector<goc::core::Entity>* entities) const {
    if (w <= 0 || h <= 0 || !art_.roofs || !art_.templates || !art_.pal)
        return;
    const Clip clip{std::max(0, x0), std::max(0, y0), std::min(fb.w, x0 + w),
                    std::min(fb.h, y0 + h)};
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) return;
    const auto& pal = *art_.pal;
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const int col0 = floor_div(f.cam_x, kCell);
    const int row0 = floor_div(f.cam_y, kCell);
    const int remx = f.cam_x - kCell * col0;
    const int remy = f.cam_y - kCell * row0;
    const int ncols = (w + kCell - 1) / kCell + 1;
    // The shared kind index, once per frame (0x756FE0 L77-99).
    goc::core::BusinessRows biz_rows;
    if (f.econ && (f.layers & (kLayerControlled | kLayerTypes)) != 0)
        biz_rows = goc::core::BusinessRows::of(*f.econ);
    const int nrows = (h + kCell - 1) / kCell + 1;
    const std::size_t nroofs = art_.roofs->size();

    // ---- 1. the cell loop (rows outer) --------------------------------
    for (int i = 0; i < nrows; ++i) {
        const int row = row0 + i;
        const int sy = y0 + kCell * i - remy;
        for (int j = 0; j < ncols; ++j) {
            const int col = col0 + j;
            const int sx = x0 + kCell * j - remx;
            if (col < 0 || row < 0 || col >= fw || row >= fh) {
                const int bf = f.borders ? border_frame(col, row, fw, fh) : -1;
                if (bf >= 0 && art_.borders &&
                    static_cast<std::size_t>(bf) < art_.borders->size())
                    tile(fb, clip, (*art_.borders)[static_cast<std::size_t>(bf)],
                         sx, sy, false);
                else
                    fill(fb, clip, sx, sy, kCell, kCell, pal[0]);
                continue;
            }
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(col),
                                                static_cast<std::uint32_t>(row));
            if (c == nullptr || c->levels.empty()) {
                fill(fb, clip, sx, sy, kCell, kCell, pal[0]);
                continue;
            }
            const goc::core::Cell* m = c;
            if (c->master_col != 0xFFFF && c->master_row != 0xFFFF) {
                const goc::core::Cell* mm = grid_.at(c->master_col, c->master_row);
                if (mm) m = mm;
            }
            const int lg = f.local_gang;
            // The tint chain (implemented arms only; see the file notes).
            int tint = -1;
            const bool lot = c->type >= 1 && c->type <= 10;
            // L456-459 (mask 8) ahead of L498-602 (0x20, 0x100).
            bool picked = false;
            if ((f.layers & kLayerLieutenant) && c->type != 0 && f.lt_blocks) {
                const std::size_t bi =
                    static_cast<std::size_t>(c->fine_row / 5u) * grid_.width() +
                    c->fine_col / 5u;
                if (bi < f.lt_blocks->size() && (*f.lt_blocks)[bi]) {
                    tint = 0xFF;
                    picked = true;
                }
            }
            if (!picked && lot && f.econ &&
                (f.layers & (kLayerControlled | kLayerTypes)) != 0) {
                const int kind = biz_rows.row_of(grid_, *m);
                if (f.layers & kLayerControlled) {
                    // vt+0x5C "owned" (a member of the local gang runs it, or
                    // its command), vt+0x64 "protected" (the racket).
                    const bool owned = m->runner_gang == lg;
                    const bool prot = m->racket_gang == lg;
                    const bool ok = (f.control_mode <= 1 && owned) ||
                                    ((f.control_mode == 0 || f.control_mode == 2) &&
                                     prot && !owned);
                    if (ok && kind != -1 &&
                        (f.kind_pick == kind || f.kind_pick == -1)) {
                        tint = 8;
                        picked = true;
                    }
                }
                if (!picked && (f.layers & kLayerTypes) && f.kind_pick == kind &&
                    kind != -1) {
                    tint = 8;
                    picked = true;
                }
            }
            if (picked) {
            } else if ((f.layers & kLayerLandValue) && c->type != 0) {
                tint = kRamp[c->land_value >> 5];
            } else if ((f.layers & kLayerSecurity) && lot && m->known_to(lg)) {
                tint = kRamp[security(*m, entities) >> 1];
            } else if ((f.layers & kLayerHostility) && lot && m->known_to(lg) &&
                       hostility(*m, lg, entities) >= 0) {
                tint = kRamp[hostility(*m, lg, entities) >> 5];
            } else if ((f.layers & kLayerHotSpots) && c->type != 0) {
                const auto be = grid_.block_events(c->fine_col / 5u,
                                                   c->fine_row / 5u);
                if (be.count != 0) tint = kRamp[be.heat >> 5];
            }
            // The base tile: the top level's template roof byte.
            const int tpl = c->levels.back();
            int roof = art_.templates->valid(tpl)
                           ? (*art_.templates)[static_cast<std::size_t>(tpl)].roof
                           : -1;
            const std::size_t ia = static_cast<std::size_t>(2 * roof);
            if (roof >= 0 && ia + 1 < nroofs) {
                if (tint < 0) {
                    tile(fb, clip, (*art_.roofs)[ia], sx, sy, false);
                } else {
                    fill(fb, clip, sx, sy, kCell, kCell,
                         pal[static_cast<std::uint8_t>(tint)]);
                    tile(fb, clip, (*art_.roofs)[ia + 1], sx, sy, true);
                }
            }
            if (!art_.hq) continue;
            // The block-centre icon (L714-806), sub (2,2) only.
            int icon = -1;
            if (c->fine_col % 5 != 2 || c->fine_row % 5 != 2) {
                // not a block centre: no icon
            } else if (c->type == 8) {
                icon = poi::civic_icon(c->civic_kind);
            } else if (c->type == 2) {
                const int owner = (m->premises && m->premises->owner_gang >= 0)
                                      ? m->premises->owner_gang
                                      : m->runner_gang;
                if (owner >= 0 && m->known_to(lg)) {
                    if (m->premises && m->premises->ill_type == 10)
                        icon = poi::hq_circle(owner);
                    else if (owner == lg)
                        icon = 38;
                    else
                        icon = poi::gang_star(owner);
                }
            } else if (c->type == 3 || c->type == 9) {
                if (lg >= 0 && m->runner_gang == lg) icon = 38;
            }
            if (icon >= 0) sprite(fb, clip, *art_.hq, icon, sx, sy);
            // The 0x40 event icons (L807-826), every cell.
            if (f.layers & kLayerEvents) {
                const int ev = c->event_flags;
                const int efr = (ev & 2) ? 7 : (ev & 1) ? 6 : (ev & 4) ? 5
                                : (ev & 0x40) ? 4 : -1;
                if (efr >= 0) sprite(fb, clip, *art_.hq, efr, sx, sy);
            }
        }
    }

    // ---- 2. the mobile pass (L837-1082) --------------------------------
    if (entities && (art_.dots || art_.medmap)) {
        const int vc1 = col0 + w / kCell + 2;
        const int vr1 = row0 + h / kCell + 2;
        // Retail walks the visible cells row-major and each cell's chain:
        // bucket the entities in that order (store order within a cell).
        std::vector<const goc::core::Entity*> vis;
        // A rider is not on a cell chain (boarding, 0x460AE0
        // case 1 -> 0x712810, takes him off the cell's vt+0x34 list), so the
        // pass never meets him: no dot. The jailed are off it by the recode's
        // chain rule (security() above).
        for (const goc::core::Entity& e : *entities)
            if (e.fine_col >= col0 && e.fine_row >= row0 && e.fine_col < vc1 &&
                e.fine_row < vr1 &&
                !(e.kind == goc::core::EntityKind::Person && (e.aboard || e.custody)))
                vis.push_back(&e);
        std::stable_sort(vis.begin(), vis.end(),
                         [](const goc::core::Entity* a, const goc::core::Entity* b) {
                             return a->fine_row != b->fine_row
                                        ? a->fine_row < b->fine_row
                                        : a->fine_col < b->fine_col;
                         });
        // One chain entry's draw (returns early where retail jumps to
        // LABEL_135 without a draw).
        const auto draw_one = [&](const goc::core::Entity& e,
                                  const goc::core::Cell& cell) {
            const int col = e.fine_col, row = e.fine_row;
            const bool street = cell.type == 0;
            const int px = x0 + kCell * col - f.cam_x + kCell * e.sub_x / 96;
            const int py = y0 + kCell * row - f.cam_y + kCell * e.sub_y / 96;
            const int t = e.raw_tag;
            if (t == 8 || t == 0xC || t == 0xD) {
                if (!art_.medmap) return;
                sprite_centred(fb, clip, *art_.medmap,
                               poi::medmap_vehicle_frame(t, e.sprite_row,
                                                         e.facing),
                               px, py);
                return;
            }
            if (!art_.dots || !street) return;
            const bool alive = e.alive;
            const int crowd = poi::dots_crowd(e.id);
            int fr = -1;
            switch (t) {
                case 0x10: case 0x19: case 0x23: case 0x24:
                    if (alive) fr = crowd;
                    break;
                case 0x11: case 0x12: case 0x21:
                    if (alive) fr = poi::kDotsRingPolice;
                    break;
                case 0x13: case 0x14: case 0x22:
                    if (alive) fr = poi::kDotsRingFbi;
                    break;
                case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1F: {
                    if (!alive) break;
                    const int g = e.gang;
                    const bool known = f.local_gang >= 0 &&
                                       e.identity_known_to(f.local_gang);
                    if (g < 0 || g > 3) {
                        fr = known ? poi::kDotsRingUnknown : crowd;
                    } else if (g != f.local_gang && !known) {
                        fr = crowd;
                    } else {
                        fr = poi::dots_ring_gang(g);
                    }
                    break;
                }
                case 0x1E: {   // no alive gate on this arm (L1022-1047)
                    const int g = e.gang;
                    const bool known = f.local_gang >= 0 &&
                                       e.identity_known_to(f.local_gang);
                    if (g == f.local_gang || known)
                        fr = (g >= 0 && g <= 3) ? poi::dots_ring_gang(g)
                                                : poi::kDotsRingUnknown;
                    else
                        fr = crowd;
                    break;
                }
                default:
                    break;
            }
            if (fr >= 0) sprite_centred(fb, clip, *art_.dots, fr, px, py);
        };
        for (const goc::core::Entity* ep : vis) {
            const goc::core::Entity& e = *ep;
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(e.fine_col),
                                                static_cast<std::uint32_t>(e.fine_row));
            if (c == nullptr) continue;
            draw_one(e, *c);
            // 0x4A9F60 LABEL_135 (L606-613), after every chain
            // entry whether it drew or not: the watched man's 2-px 8x8 rect.
            // Only while he is on a cell chain: boarding (0x460AE0 case 1 ->
            // 0x712810, cell vt+0x34) takes a rider off it; the jailed are
            // off it by the recode's chain rule (security() above).
            if (ep == f.marker && !e.aboard && !e.custody) {
                const int mx = x0 + kCell * e.fine_col - f.cam_x + e.sub_x / 5 - 4;
                const int my = y0 + kCell * e.fine_row - f.cam_y + e.sub_y / 5 - 4;
                outline(fb, clip, mx, my, mx + 8, my + 8, 2, pal[f.marker_colour]);
            }
        }
    }

    // ---- 3./4. the elevated-rail deck + its train cars ------------------
    const int rc = rail_col();
    if (rc >= 0 && rc >= col0 && rc < col0 + ncols) {
        const int sx = x0 + kCell * rc - f.cam_x;
        for (int i = 0; i < nrows; ++i) {
            const int row = row0 + i;
            if (row < 0 || row >= fh) continue;
            const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(rc),
                                                static_cast<std::uint32_t>(row));
            if (c == nullptr || c->ground_overlay == 0xFF) continue;
            const int tpl = IsoView::overlay_template(c->ground_overlay);
            if (!art_.templates->valid(tpl)) continue;
            const std::size_t ia = static_cast<std::size_t>(
                2 * (*art_.templates)[static_cast<std::size_t>(tpl)].roof);
            if (ia < nroofs)
                tile(fb, clip, (*art_.roofs)[ia], sx, y0 + kCell * row - f.cam_y,
                     true);
        }
        if (entities && art_.medmap)
            for (const goc::core::Entity& e : *entities) {
                if (e.fine_col != rc || (e.raw_tag != 9 && e.raw_tag != 10))
                    continue;
                const int fr = e.raw_tag == 10 ? 118 : (e.facing == 0 ? 114 : 116);
                sprite_centred(fb, clip, *art_.medmap, fr,
                               sx + kCell * e.sub_x / 96,
                               y0 + kCell * e.fine_row - f.cam_y +
                                   kCell * e.sub_y / 96);
            }
    }

    // ---- 5. the 0x800 territory edge planes (L1208-1586) ---------------
    if (f.layers & kLayerTerritory) {
        const int bw = static_cast<int>(grid_.width());
        const int bh = static_cast<int>(grid_.height());
        const int b0x = floor_div(f.cam_x, kBlock);
        const int b0y = floor_div(f.cam_y, kBlock);
        const int nbx = (w + kBlock - 1) / kBlock + 1;
        const int nby = (h + kBlock - 1) / kBlock + 1;
        for (int i = 0; i < nby; ++i) {
            const int br = b0y + i;
            if (br < 0 || br >= bh) continue;
            for (int j = 0; j < nbx; ++j) {
                const int bc = b0x + j;
                if (bc < 0 || bc >= bw) continue;
                int bits[4];
                for (int g = 0; g < 4; ++g)
                    bits[g] = claim_visible(g, bc, br, f.local_gang)
                                  ? edge_bits(g, bc, br)
                                  : 0;
                const int bx = x0 + kBlock * bc - f.cam_x;
                const int by = y0 + kBlock * br - f.cam_y;
                // Each edge takes the first gang (rotation from +484)
                // whose plane carries it.
                const auto edge = [&](int bit, int ex, int ey, int ew, int eh) {
                    for (int k = 0; k < 4; ++k) {
                        const int g = (f.plane_phase + k) & 3;
                        if (bits[g] & bit) {
                            fill(fb, clip, ex, ey, ew, eh,
                                 pal[kGangLut[poi::gang_colour_row(g)]]);
                            return;
                        }
                    }
                };
                edge(1, bx, by, kBlock, 2);
                edge(2, bx, by + kBlock - 2, kBlock, 2);
                edge(4, bx, by, 2, kBlock);
                edge(8, bx + kBlock - 2, by, 2, kBlock);
            }
        }
    }

    // ---- 6. the tail (L1590-1707) ---------------------------------------
    if (f.flash) {
        outline(fb, clip, x0 + f.fl_x0 - f.cam_x, y0 + f.fl_y0 - f.cam_y,
                x0 + f.fl_x1 - f.cam_x, y0 + f.fl_y1 - f.cam_y, 2,
                pal[f.flash_colour]);
        if (f.flash_inner)   // L1613-1640
            outline(fb, clip, x0 + f.fl_x0 + 20 - f.cam_x, y0 + f.fl_y0 + 20 - f.cam_y,
                    x0 + f.fl_x1 - 20 - f.cam_x, y0 + f.fl_y1 - 20 - f.cam_y, 2,
                    pal[f.flash_colour]);
    }
    if ((f.layers & 0x690u) && art_.hq && art_.hq->size() > 8) {
        const goc::assets::Sprite& lg = (*art_.hq)[8];
        sprite(fb, clip, *art_.hq, 8, x0 + w - lg.w - 16, y0);
    }
    if (f.fp_x0 != -1)
        outline(fb, clip, x0 + f.fp_x0, y0 + f.fp_y0, x0 + f.fp_x1,
                y0 + f.fp_y1, 1, pal[kFootprintColour]);
}

}  // namespace goc::present
