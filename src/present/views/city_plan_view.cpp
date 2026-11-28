// 102: the City Plan's draw (0x4EE5B0) — see city_plan_view.h for the
// retail model and anchors.
//
// Recode notes (reductions, each documented against the retail line):
//  * Tint chain (L446-713, first match wins): only 0x10 Land Value is drawn
//    — ramp[block+0x68 >> 5] (the 0x756FF9 ramp, v110[n-1]), skipped for
//    the zones 34..37 and 41 (the tramway / tram-crossing blocks). Bit 8
//    (the lieutenant legend's follow target, tint 0xFF), 0x20 / 0x100 (the
//    Controlled / Business legend picks over the block's 3x3 inner lots,
//    tint 8), 0x80 (block+0x73 security), 0x200 (block+0x72 hostility,
//    gated by 0x407F3B), 0x400 (block+0x74 when +0x76 != 0
//    disputed) and the view-request grids 1/2/4/0x1000 (job-card pickers,
//) have no recode source yet: their blocks draw untinted
//    (the Rooftop's reduction, present/views/rooftop_view.cpp).
//  * The 0x40 event icons (each cell's vt+0x28 flags -> Headquarters fr
//    7/6/5/4 at the block origin + 6) are not drawn: no per-cell event flag
//    word in the recode (as the Rooftop).
//  * The 0x800 planes map[610..613] are rebuilt per frame from the block
//    claims with 0x5C3C80's rule (gang g holds a block when its claim byte
//    block+0x6A+g is set AND 0x556020 holds for that block: one of its
//    inner 3x3 cells owned or protected by g is known to the local gang).
//  * Retail hard-codes the off-map ring at the stock -1/40/-1/32; the
//    recode uses the city's W/H (the Rooftop's convention).
//  * The picker modes (+472 in {1,2,5}, 0x4ED9B0) and the selection rect
//    (+376 while +400, colour 255) are not ported (plain mode 0).
#include "present/views/city_plan_view.h"

#include "core/sim/business_rows.h"

#include <algorithm>
#include <cstddef>

#include "present/views/poi_icons.h"
#include "present/views/rooftop_view.h"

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

// A 32x32 tile at (x,y): opaque (BltFast 16) or keyed on index 0 (17).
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

// EcoOverlay pages 71..79 are all zero: the loader leaves them null
// (0x5C24FB-0x5C2528), so the tinted arm falls back to maptiles.
bool tile_empty(const goc::assets::Tile& t) {
    for (const Rgba& p : t.pixels)
        if (p.a != 0) return false;
    return true;
}

// 0x6A0820: a sprite frame at (x + frame +4, y + frame +6).
void sprite(Framebuffer& fb, const Clip& c, const goc::assets::SpriteBank& b,
            int frame, int x, int y) {
    if (frame < 0 || static_cast<std::size_t>(frame) >= b.size()) return;
    const goc::assets::Sprite& s = b[static_cast<std::size_t>(frame)];
    x += s.hotspot_x;
    y += s.hotspot_y;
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

void outline(Framebuffer& fb, const Clip& c, int x0, int y0, int x1, int y1,
             int t, Rgba col) {
    fill(fb, c, x0, y0, x1 - x0, t, col);
    fill(fb, c, x0, y1 - t, x1 - x0, t, col);
    fill(fb, c, x0, y0, t, y1 - y0, col);
    fill(fb, c, x1 - t, y0, t, y1 - y0, col);
}

}  // namespace

void CityPlanView::clamp_camera(int bw, int bh, int client_w, int client_h,
                                int strip_h, int& cam_x, int& cam_y) {
    const int mx = margin_blocks(client_w);
    const int my = margin_blocks(client_h);
    const int xmax = kBlock * (mx + bw) - client_w;
    if (cam_x > xmax) cam_x = xmax;
    if (cam_x < -kBlock * mx) cam_x = -kBlock * mx;
    const int ymax = kBlock * (my + bh) + strip_h - client_h;
    if (cam_y > ymax) cam_y = ymax;
    if (cam_y < -kBlock * my) cam_y = -kBlock * my;
}

void CityPlanView::centre_camera(int world_x, int world_y, int map_w,
                                 int map_h, int& cam_x, int& cam_y) {
    cam_x = kBlock * world_x / 480 - map_w / 2;
    cam_y = kBlock * world_y / 480 - map_h / 2;
}

int CityPlanView::footprint_w(int client_w, bool street) {
    if (street) {
        const long long v = static_cast<long long>(kBlock) *
                            ((client_w << 12) / 192);
        return static_cast<int>(v / 5) >> 12;
    }
    return (kBlock * ((client_w << 12) / 100)) >> 12;
}

int CityPlanView::footprint_h(int client_h, bool street) {
    if (street) {
        const long long v = static_cast<long long>(kBlock) *
                            ((client_h << 12) / 96);
        return static_cast<int>(v / 5) >> 12;
    }
    return (kBlock * ((client_h << 12) / 100)) >> 12;
}

int CityPlanView::border_frame(int col, int row, int bw, int bh) {
    // The same ring order as the Rooftop's medborders (L377-447).
    return RooftopView::border_frame(col, row, bw, bh);
}

const char* CityPlanView::zone_label(std::uint32_t zone) {
    // 0x4EC3D0's switch on block+0x64 (the strings @0x79C68C..).
    switch (zone) {
        case 0: case 1: case 2: case 3: case 0x27: return "Residential";
        case 4: return "Radio Station";
        case 5: case 0x44: case 0x45: case 0x46: return "Church";
        case 6: return "Power Station";
        case 7: return "Newspaper";
        case 8: return "Water Works";
        case 9: return "Docks";
        case 0xA: return "Warehouse";
        case 0xB: case 0xC: case 0xD: case 0xE: return "Industrial";
        case 0xF: case 0x10: case 0x11: case 0x12: return "Commercial";
        case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18:
            return "River";
        case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E:
        case 0x1F: case 0x20: case 0x21: case 0x3E: case 0x3F: case 0x40:
        case 0x41: case 0x42: case 0x43:
            return "Park";
        case 0x22: case 0x23: case 0x24: case 0x25: return "Tramway";
        case 0x26: return "Railroad Station";
        case 0x28: return "Railroad bridge";
        case 0x29: return "Tram crossing";
        case 0x2A: return "City Hall";
        case 0x2B: return "Hospital";
        case 0x2C: return "Police Department";
        case 0x2D: return "Labor Exchange";
        case 0x2E: return "Fire Department";
        case 0x2F: return "Mail Office";
        case 0x30: return "Museum";
        case 0x31: return "Department Store";
        case 0x32: return "Bank";
        case 0x33: return "Courthouse";
        case 0x34: return "Public Baths";
        case 0x35: return "Union Building";
        case 0x36: return "FBI Headquarters";
        case 0x37: return "Hotel";
        case 0x38: return "Orphanage";
        case 0x39: return "School";
        default: return "";
    }
}

bool CityPlanView::holds(int g, int bc, int br, int local) const {
    // claim byte block+0x6A+g && 0x556020(block, local, g).
    const int bw = static_cast<int>(grid_.width());
    const int bh = static_cast<int>(grid_.height());
    if (g < 0 || g > 3 || bc < 0 || br < 0 || bc >= bw || br >= bh)
        return false;
    const auto* cl = grid_.block_claims(static_cast<std::uint32_t>(bc),
                                        static_cast<std::uint32_t>(br));
    if (cl == nullptr || (*cl)[static_cast<std::size_t>(g)] == 0) return false;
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

int CityPlanView::corner_bits(int g, int bc, int br, int local) const {
    // 0x5C3C80: inside the held-block arm, a corner bit is set when both
    // orthogonal neighbours are held and the diagonal is not (its claim
    // byte clear and 0x556020 false — both tested).
    if (!holds(g, bc, br, local)) return 0;
    const auto claim = [&](int x, int y) {
        const int bw = static_cast<int>(grid_.width());
        const int bh = static_cast<int>(grid_.height());
        if (x < 0 || y < 0 || x >= bw || y >= bh) return false;
        const auto* cl = grid_.block_claims(static_cast<std::uint32_t>(x),
                                            static_cast<std::uint32_t>(y));
        return cl != nullptr && (*cl)[static_cast<std::size_t>(g)] != 0;
    };
    const auto open_diag = [&](int x, int y) {
        // !claim && !0x556020 (holds() already folds the claim gate in).
        return !claim(x, y) && !holds(g, x, y, local);
    };
    int bits = 0;
    if (holds(g, bc, br - 1, local) && holds(g, bc - 1, br, local) &&
        open_diag(bc - 1, br - 1))
        bits |= 0x10;
    if (holds(g, bc, br + 1, local) && holds(g, bc - 1, br, local) &&
        open_diag(bc - 1, br + 1))
        bits |= 0x20;
    if (holds(g, bc, br - 1, local) && holds(g, bc + 1, br, local) &&
        open_diag(bc + 1, br - 1))
        bits |= 0x40;
    if (holds(g, bc, br + 1, local) && holds(g, bc + 1, br, local) &&
        open_diag(bc + 1, br + 1))
        bits |= 0x80;
    return bits;
}

int CityPlanView::hq_marker_frame(int bc, int br, int local) const {
    const goc::core::Cell* c = grid_.at(static_cast<std::uint32_t>(5 * bc + 2),
                                        static_cast<std::uint32_t>(5 * br + 2));
    if (c == nullptr || c->type != 2) return -1;
    const goc::core::Cell* m = c;
    if (c->master_col != 0xFFFF && c->master_row != 0xFFFF) {
        const goc::core::Cell* mm = grid_.at(c->master_col, c->master_row);
        if (mm) m = mm;
    }
    // vt+0x90 (visible to the local gang) and an owning gang boss.
    if (!m->known_to(local)) return -1;
    const int owner = (m->premises && m->premises->owner_gang >= 0)
                          ? m->premises->owner_gang
                          : m->runner_gang;
    if (owner < 0 || owner > 3) return -1;
    const bool office = m->premises && m->premises->ill_type == 10;
    return office ? poi::hq_circle(owner, true) : poi::gang_star(owner, true);
}

void CityPlanView::render(Framebuffer& fb, int x0, int y0, int w, int h,
                          const CityPlanFrame& f) const {
    if (w <= 0 || h <= 0 || !art_.tiles || !art_.pal) return;
    const Clip clip{std::max(0, x0), std::max(0, y0), std::min(fb.w, x0 + w),
                    std::min(fb.h, y0 + h)};
    if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) return;
    const auto& pal = *art_.pal;
    const int bw = static_cast<int>(grid_.width());
    const int bh = static_cast<int>(grid_.height());
    const int col0 = floor_div(f.cam_x, kBlock);
    const int row0 = floor_div(f.cam_y, kBlock);
    const int remx = f.cam_x - kBlock * col0;
    const int remy = f.cam_y - kBlock * row0;
    const int ncols = (w + kBlock - 1) / kBlock + 1;
    const int nrows = (h + kBlock - 1) / kBlock + 1;
    goc::core::BusinessRows biz_rows;
    if (f.econ && (f.layers & (RooftopView::kLayerControlled | RooftopView::kLayerTypes)))
        biz_rows = goc::core::BusinessRows::of(*f.econ);

    for (int i = 0; i < nrows; ++i) {
        const int row = row0 + i;
        const int sy = y0 + kBlock * i - remy;
        for (int j = 0; j < ncols; ++j) {
            const int col = col0 + j;
            const int sx = x0 + kBlock * j - remx;
            if (col < 0 || row < 0 || col >= bw || row >= bh) {
                const int bf = border_frame(col, row, bw, bh);
                if (bf >= 0 && art_.borders &&
                    static_cast<std::size_t>(bf) < art_.borders->size())
                    tile(fb, clip, (*art_.borders)[static_cast<std::size_t>(bf)],
                         sx, sy, false);
                else
                    fill(fb, clip, sx, sy, kBlock, kBlock, pal[0]);
                continue;
            }
            const std::size_t blk =
                static_cast<std::size_t>(row) * static_cast<std::size_t>(bw) +
                static_cast<std::size_t>(col);
            const std::uint32_t z = grid_.block_zone(blk);
            // The tint chain (0x4EE5B0 L446-713), first match wins. Retail reads
            // the block's own bytes +104 / +114 / +115 and its inner 3x3 lots
            // (+24, L498-602). Reduction: +114 / +115 have no recode store, so
            // hostility and security read the known lots' strongest value.
            int tint = -1;
            const int lg = f.local_gang;
            if ((f.layers & RooftopView::kLayerLieutenant) && f.lt_blocks &&
                blk < f.lt_blocks->size() && (*f.lt_blocks)[blk])
                tint = 0xFF;
            const auto lots = [&](auto&& fn) {
                for (int dr = 1; dr <= 3; ++dr)
                    for (int dc = 1; dc <= 3; ++dc) {
                        const goc::core::Cell* lc =
                            grid_.at(static_cast<std::uint32_t>(5 * col + dc),
                                     static_cast<std::uint32_t>(5 * row + dr));
                        if (!lc || lc->type < 1 || lc->type > 10) continue;
                        const goc::core::Cell* m = lc;
                        if (lc->master_col != 0xFFFF && lc->master_row != 0xFFFF)
                            if (const goc::core::Cell* mm = grid_.at(lc->master_col, lc->master_row))
                                m = mm;
                        fn(*m);
                    }
            };
            if (tint < 0 && f.econ &&
                (f.layers & (RooftopView::kLayerControlled | RooftopView::kLayerTypes))) {
                lots([&](const goc::core::Cell& m) {
                    const int kind = biz_rows.row_of(grid_, m);
                    if (kind == -1) return;
                    if (f.layers & RooftopView::kLayerControlled) {
                        const bool owned = m.runner_gang == lg;
                        const bool prot = m.racket_gang == lg;
                        if (((f.control_mode <= 1 && owned) ||
                             ((f.control_mode == 0 || f.control_mode == 2) && prot && !owned)) &&
                            (f.kind_pick == kind || f.kind_pick == -1))
                            tint = 8;
                    }
                    if ((f.layers & RooftopView::kLayerTypes) && f.kind_pick == kind) tint = 8;
                });
            }
            if (tint < 0 && (f.layers & kLayerLandValue)) {
                const bool tram = (z >= 34 && z <= 37) || z == 41;
                const goc::core::Cell* c =
                    grid_.at(static_cast<std::uint32_t>(5 * col),
                             static_cast<std::uint32_t>(5 * row));
                if (!tram && c)
                    tint = RooftopView::kRamp[c->land_value >> 5];
            }
            if (tint < 0 && (f.layers & RooftopView::kLayerSecurity)) {
                int best = -1;
                lots([&](const goc::core::Cell& m) {
                    if (m.known_to(lg)) best = std::max(best, RooftopView::security(m, f.entities));
                });
                if (best >= 0) tint = RooftopView::kRamp[best >> 1];
            }
            if (tint < 0 && (f.layers & RooftopView::kLayerHostility)) {
                int best = -1;
                lots([&](const goc::core::Cell& m) {
                    if (m.known_to(lg)) best = std::max(best, RooftopView::hostility(m, lg, f.entities));
                });
                if (best >= 0) tint = RooftopView::kRamp[best >> 5];
            }
            if (tint < 0 && (f.layers & RooftopView::kLayerHotSpots)) {
                const auto be = grid_.block_events(static_cast<std::uint32_t>(col),
                                                   static_cast<std::uint32_t>(row));
                if (be.count != 0) tint = RooftopView::kRamp[be.heat >> 5];
            }
            // The ground (L715-743).
            const goc::assets::Tile* eco =
                (art_.eco && z < art_.eco->size()) ? &(*art_.eco)[z] : nullptr;
            if (eco && tile_empty(*eco)) eco = nullptr;
            if (tint < 0 || eco == nullptr) {
                if (z < art_.tiles->size())
                    tile(fb, clip, (*art_.tiles)[z], sx, sy, false);
                else
                    fill(fb, clip, sx, sy, kBlock, kBlock, pal[0]);
            } else {
                fill(fb, clip, sx, sy, kBlock, kBlock,
                     pal[static_cast<std::uint8_t>(tint)]);
                tile(fb, clip, *eco, sx, sy, true);
            }
            // The HQ marker (L744-779), at the block's top-left.
            if (art_.hq) {
                const int fr = hq_marker_frame(col, row, f.local_gang);
                if (fr >= 0) sprite(fb, clip, *art_.hq, fr, sx, sy);
            }
            // Layer 0x800: the territory planes (L781-930).
            if (f.layers & kLayerTerritory) {
                int bits[4];
                for (int g = 0; g < 4; ++g) {
                    bits[g] = 0;
                    if (!holds(g, col, row, f.local_gang)) continue;
                    int e = 15;
                    if (holds(g, col - 1, row, f.local_gang)) e &= ~4;
                    if (holds(g, col + 1, row, f.local_gang)) e &= ~8;
                    if (holds(g, col, row - 1, f.local_gang)) e &= ~1;
                    if (holds(g, col, row + 1, f.local_gang)) e &= ~2;
                    bits[g] = e | corner_bits(g, col, row, f.local_gang);
                }
                const auto edge = [&](int bit, int ex, int ey, int ew, int eh) {
                    for (int k = 0; k < 4; ++k) {
                        const int g = (f.plane_phase + k) & 3;
                        if (bits[g] & bit) {
                            fill(fb, clip, ex, ey, ew, eh,
                                 pal[RooftopView::kGangLut[poi::gang_colour_row(g)]]);
                            return;
                        }
                    }
                };
                const int e2 = kBlock - 2;
                edge(1, sx, sy, kBlock, 2);
                edge(2, sx, sy + e2, kBlock, 2);
                edge(4, sx, sy, 2, kBlock);
                edge(8, sx + e2, sy, 2, kBlock);
                edge(0x10, sx, sy, 2, 2);
                edge(0x20, sx, sy + e2, 2, 2);
                edge(0x40, sx + e2, sy, 2, 2);
                edge(0x80, sx + e2, sy + e2, 2, 2);
            }
        }
    }

    // ---- the tail (L1085-1172) -------------------------------------------
    if (f.flash)
        outline(fb, clip, x0 + f.fl_x0 - f.cam_x, y0 + f.fl_y0 - f.cam_y,
                x0 + f.fl_x1 - f.cam_x, y0 + f.fl_y1 - f.cam_y, 2,
                pal[f.flash_colour]);
    if ((f.layers & 0x690u) && art_.hq && art_.hq->size() > 8) {
        const goc::assets::Sprite& lg = (*art_.hq)[8];
        sprite(fb, clip, *art_.hq, 8, x0 + w - lg.w - 16, y0);
    }
    if (f.fp_x0 != -1)
        outline(fb, clip, x0 + f.fp_x0, y0 + f.fp_y0, x0 + f.fp_x1,
                y0 + f.fp_y1, 1, pal[kFootprintColour]);
}

}  // namespace goc::present
