#include "present/views/iso_view.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>

// UX8-02: SSE2 for the Framebuffer::blit alpha-over kernel. x64 always has
// SSE2 (both MSVC and the GCC/Clang baseline); other targets keep the
// scalar loop. Output is byte-identical either way (see the kernel note).
#if defined(_M_X64) || defined(__x86_64__) || defined(__SSE2__)
#include <emmintrin.h>
#define GOC_ISO_SSE2 1
#else
#define GOC_ISO_SSE2 0
#endif

#include "core/fire/fire_system.h"   // core::Projectile
#include "core/move/vehicle_aux.h"   // 9d
#include "data/xtx/actions_table.h"

namespace goc::present {
using goc::assets::Rgba;
using goc::assets::Tile;
using goc::core::Cell;

namespace {
// RA3-01 draw-path profiler (QA TOOLING, env-gated). GOC_RENDER_PROF=1
// prints one [rprof] line per ~5 s wall clock with per-frame averages of
// every render() pass plus stream volumes, so a war-peak draw sag can be
// attributed to a term instead of guessed at. Off (default) the only cost
// is a handful of branch checks per frame — no draws, no allocation, so
// rendered output is byte-identical either way.
struct RenderProf {
    bool enabled = false;
    double gather = 0.0, sweep = 0.0, sort = 0.0, slabs = 0.0;
    double content = 0.0, track = 0.0, mob = 0.0, terr = 0.0;
    long long n_mobiles = 0;     // gathered on-map mobiles (map-wide)
    long long n_cells_win = 0;   // cells surviving the window cull
    long long n_ground = 0;      // pass-A ground templates drawn inline
    long long n_content = 0, n_track = 0, n_slabs = 0, n_mobs = 0;
    long long n_fire = 0;        // fire-decal content entries
    long long n_person = 0, n_vehicle = 0;   // pass-D mobile draws
    int frames = 0;
    std::chrono::steady_clock::time_point window_start{};
    bool started = false;

    RenderProf() {
        // getenv_s avoids MSVC's C4996 on getenv (sound_events.cpp pattern);
        // only presence matters — GOC_RENDER_PROF=<anything> enables.
#if defined(_MSC_VER)
        std::size_t len = 0;
        getenv_s(&len, nullptr, 0, "GOC_RENDER_PROF");
        enabled = len != 0;
#else
        enabled = std::getenv("GOC_RENDER_PROF") != nullptr;
#endif
    }
    static RenderProf& inst() {
        static RenderProf p;
        return p;
    }
    void frame_done() {
        const auto now = std::chrono::steady_clock::now();
        if (!started) {
            started = true;
            window_start = now;
        }
        ++frames;
        const double win =
            std::chrono::duration<double>(now - window_start).count();
        if (win < 5.0 || frames <= 0) return;
        const double f = static_cast<double>(frames);
        std::printf(
            "[rprof] %d f | gather %.2f ms (mob %.0f) | sweep %.2f "
            "(win %.0f gnd %.0f) | sort %.2f | slabs %.2f (n %.0f) | "
            "content %.2f (n %.0f fire %.1f) | track %.2f (n %.0f) | "
            "mobs %.2f (n %.0f = p %.0f + v %.0f) | terr %.2f | "
            "total %.2f ms/f\n",
            frames, gather * 1000.0 / f, n_mobiles / f, sweep * 1000.0 / f,
            n_cells_win / f, n_ground / f, sort * 1000.0 / f,
            slabs * 1000.0 / f, n_slabs / f, content * 1000.0 / f,
            n_content / f, n_fire / f, track * 1000.0 / f, n_track / f,
            mob * 1000.0 / f, n_mobs / f, n_person / f, n_vehicle / f,
            terr * 1000.0 / f,
            (gather + sweep + sort + slabs + content + track + mob + terr) *
                1000.0 / f);
        gather = sweep = sort = slabs = content = track = mob = terr = 0.0;
        n_mobiles = n_cells_win = n_ground = 0;
        n_content = n_track = n_slabs = n_mobs = n_fire = 0;
        n_person = n_vehicle = 0;
        frames = 0;
        window_start = now;
    }
};
}  // namespace

namespace {
constexpr int kTileW = 32;   // atlas tile size
constexpr int kHalfH = 16;
// Cell anchor stride in iso pixel space: 3 tile columns per cell diagonal step.
constexpr int kCellX = 96;   // 32 * 3
constexpr int kCellY = 48;   // vertical distance between (fc+fr) diagonals

}  // namespace

// Anchor (top-left of the cell's 2-cell-wide patch) in iso pixel space:
// x = 32 * 3*(fc+fr), y = 32 * ceil(3*(fr-fc)/2)  (sub_5C31B0 inverse-verified).
void IsoView::cell_to_iso(int fc, int fr, int& sx, int& sy) {
    const int s = fc + fr;
    const int d = fr - fc;
    sx = 32 * 3 * s;
    const int num = 3 * d;
    sy = 32 * ((num >= 0) ? (num + 1) / 2 : num / 2);  // ceil for odd positive, floor negative
}

// The map point -> view-world point of retail 0x7380D0 (see the
// header). (wy - wx) / 2 is C++'s truncating division, the
// same as retail's cdq / sub / sar.
void IsoView::map_to_view(int wx, int wy, float& vx, float& vy) {
    vx = static_cast<float>(wx + wy);
    vy = static_cast<float>((wy - wx) / 2 - kMapViewDrop);
}

void IsoView::cell_to_view(int fc, int fr, int sub_x, int sub_y, float& vx,
                           float& vy) {
    map_to_view(96 * fc + sub_x, 96 * fr + sub_y, vx, vy);
}

void IsoView::cell_centre_view(int fc, int fr, float& vx, float& vy) {
    cell_to_view(fc, fr, 48, 48, vx, vy);
}

// 0x7381B0 unflipped: wx + wy = x + scrollX, (wy - wx) / 2 = y + scrollY + 48
// (here + 49 against the drawn frame), so wx = X / 2 - T, wy = X / 2 + T.
void IsoView::view_to_map(float vx, float vy, float& wx, float& wy) {
    const float t = vy + static_cast<float>(kMapViewDrop);
    wx = vx * 0.5f - t;
    wy = vx * 0.5f + t;
}

// (item 4): retail's street scroll clamp, in integers. 0x7079B0 /
// 0x7078E0 take the map point under the client centre (0x737FD0: X / 2 - T,
// X / 2 + T with X = wx + wy, T = (wy - wx) / 2, both / 2 truncating),
// clamp it to the view's rectangle this[75..78] = {0, 0, 480 * blocksW,
// 480 * blocksH} (ctor 0x706E30; = 96 * fine; the high bound inclusive:
// cmp / jle at 0x707A9D, 0x70793E, 0x7090EE) and re-centre through 0x737F20
// (map_to_view) only when it clamped, then keep scrollX & ~3 (0x707ADF /
// 0x707989). The old clamp inverted the cell-anchor lattice (cell_to_iso,
// 49 px off retail's frame) onto [0, fine - 1] and wrote every focus back
// through floats (-944 came back -944.00024).
bool IsoView::clamp_focus_to_grid(float& vx, float& vy, int fine_w,
                                  int fine_h, int client_w) {
    if (fine_w <= 0 || fine_h <= 0) return false;
    const int X = static_cast<int>(std::floor(vx));
    const int T = static_cast<int>(std::floor(vy)) + kMapViewDrop;
    int wx = X / 2 - T, wy = X / 2 + T;
    bool clamped = false;
    if (wx < 0) { wx = 0; clamped = true; }
    if (wy < 0) { wy = 0; clamped = true; }
    if (wx > 96 * fine_w) { wx = 96 * fine_w; clamped = true; }
    if (wy > 96 * fine_h) { wy = 96 * fine_h; clamped = true; }
    if (!clamped) return false;
    map_to_view(wx, wy, vx, vy);
    if (client_w > 0) {   // scrollX = x - cw / 2, & ~3, back to the centre
        const int half = client_w / 2;
        vx = static_cast<float>(((static_cast<int>(vx) - half) & ~3) + half);
    }
    return true;
}

void Framebuffer::clear(Rgba c) {
#if GOC_ISO_SSE2
    // UX8-02: streaming (non-temporal) fill. std::fill over the 4-byte
    // struct is a regular vector store loop, and at 1920x1200 the 9.2 MB
    // frame misses cache — every store line pays a read-for-ownership
    // first (profiled ~2.8 ms/f of the draw term). NT stores skip the RFO
    // (~2x). The world render overwrites most of the frame right after,
    // alpha-reading dst only at sprite edges, so evicted lines cost
    // nothing measurable. Same bytes written — output identical.
    std::uint32_t v;
    static_assert(sizeof(Rgba) == 4, "Rgba packs into one dword");
    std::memcpy(&v, &c, 4);
    const __m128i vc = _mm_set1_epi32(static_cast<int>(v));
    Rgba* p = px.data();
    std::size_t n = px.size();
    // Scalar head until 16-byte alignment (vector data is 16B-aligned in
    // practice, but the contract doesn't promise it).
    while (n > 0 && (reinterpret_cast<std::uintptr_t>(p) & 15u) != 0) {
        *p++ = c;
        --n;
    }
    for (; n >= 4; n -= 4, p += 4)
        _mm_stream_si128(reinterpret_cast<__m128i*>(p), vc);
    _mm_sfence();   // NT stores are weakly ordered; render reads follow
    while (n > 0) {
        *p++ = c;
        --n;
    }
#else
    std::fill(px.begin(), px.end(), c);
#endif
}

void Framebuffer::blit(const Tile& t, int dx, int dy) {
    if (wash) {   // The tinted-cell path (see Framebuffer::wash)
        const int wy0 = std::max(0, -dy), wy1 = std::min(t.h, h - dy);
        const int wx0 = std::max(0, -dx), wx1 = std::min(t.w, w - dx);
        for (int y = wy0; y < wy1; ++y) {
            const Rgba* srow = t.pixels.data() + static_cast<std::size_t>(y) * t.w;
            Rgba* drow = px.data() + static_cast<std::size_t>(dy + y) * w;
            for (int x = wx0; x < wx1; ++x)
                if (srow[x].a != 0) drow[dx + x] = washed(srow[x]);
        }
        return;
    }
    // Clip once per tile instead of per pixel (RA3-01): the war-peak draw
    // profile is dominated by these inner loops, and the +672px bottom cull
    // margin legitimately feeds many tiles that are partly/fully off-screen.
    // Same writes in the same order — output is byte-identical.
    const int y0 = std::max(0, -dy), y1 = std::min(t.h, h - dy);
    const int x0 = std::max(0, -dx), x1 = std::min(t.w, w - dx);
    for (int y = y0; y < y1; ++y) {
        const Rgba* srow = t.pixels.data() + static_cast<std::size_t>(y) * t.w;
        Rgba* drow = px.data() + static_cast<std::size_t>(dy + y) * w;
        int x = x0;
#if GOC_ISO_SSE2
        // UX8-02: SSE2 alpha-over kernel, 4 pixels per step. The scalar
        // predicate is exactly `a == 0 ? keep dst : copy src`, and
        // (s & 0xFF000000) == 0 iff s.a == 0 (alpha is the high byte of
        // the little-endian dword), so every path below produces the same
        // RESULT bytes — the frame is byte-identical (pinned by
        // test_fb_blit_simd). The movemask split is the load-bearing part:
        // tile art is run-transparent (diamond corners, sprite margins),
        // and a first-cut kernel that unconditionally read-modify-wrote
        // every 4-pixel group REGRESSED the pass ~2x at 1920x1200 (the
        // scalar loop never touches dst on skipped pixels; dst is a
        // 9.2 MB frame that misses cache). All-transparent groups skip
        // without touching dst, all-opaque groups store straight through,
        // and only mixed edge groups pay the read-blend-write.
        // Profiled at 1920x1200 war peaks this loop dominates the draw
        // term (content ~5.5 + ground sweep ~3.3 ms/f of draw ~11.7).
        const __m128i azero = _mm_setzero_si128();
        const __m128i amask = _mm_set1_epi32(static_cast<int>(0xFF000000u));
        for (; x + 4 <= x1; x += 4) {
            const __m128i s = _mm_loadu_si128(
                reinterpret_cast<const __m128i*>(srow + x));
            const __m128i keep =
                _mm_cmpeq_epi32(_mm_and_si128(s, amask), azero);
            const int tmask = _mm_movemask_epi8(keep);
            if (tmask == 0xFFFF) continue;   // all 4 transparent: no write
            __m128i* dp = reinterpret_cast<__m128i*>(drow + dx + x);
            if (tmask == 0) {                // all 4 opaque: plain copy
                _mm_storeu_si128(dp, s);
                continue;
            }
            const __m128i d = _mm_loadu_si128(dp);
            _mm_storeu_si128(dp, _mm_or_si128(_mm_and_si128(keep, d),
                                              _mm_andnot_si128(keep, s)));
        }
#endif
        for (; x < x1; ++x) {
            const Rgba& s = srow[x];
            if (s.a == 0) continue;  // palette-0 transparent
            drow[dx + x] = s;
        }
    }
}

void Framebuffer::blit_scaled(const Tile& t, float sx, float sy, float z) {
    if (t.w <= 0 || t.h <= 0) return;
    if (z == 1.0f) {   // fast path: the common interactive zoom
        blit(t, static_cast<int>(std::floor(sx)), static_cast<int>(std::floor(sy)));
        return;
    }
    // Destination span from the tile's WORLD box so neighbours share edges.
    // RA2-03 (round-1 R-14): at map-overview minification (z <= ~0.13) the
    // half-open box drops the art's sub-pixel interlock — dest columns/rows
    // whose centre sample would land on a tile's transparent corner texels
    // get no opaque write from EITHER interlock partner (the partner's
    // quantized box ends one pixel short), and the background reads as
    // full-height hairlines with a 96-dest-px period (the 32-px art pitch
    // beating the 3.84-px spans). Overview zooms therefore extend each box
    // one dest pixel and clamp the sample to the nearest opaque-capable
    // texel; the transparent-sample skip keeps tiles from overpainting
    // their neighbours' art.
    //
    // RA3-02: the same edge-texel skip bites at INTERACTIVE fractional
    // zooms. The last dest pixel of the half-open box centre-samples source
    // column floor((floor(sx + w*z) - 0.5 - sx) / z), which ranges over
    // [w - 1.5/z, w - 0.5/z) as the sub-pixel phase of sx varies: for
    // z >= 1.5 the low end is >= w-1, so the edge texel is ALWAYS sampled
    // and no seam can form (z 2/4 stay bit-identical, ov = 0); below 1.5
    // the phase can skip column w-1 entirely, and where the diamond art's
    // boundary coverage lives in exactly that column the background shows
    // as a full-height 1-px seam (the z~0.75 wheel-stop repro). The
    // overview extension therefore engages for every fractional zoom
    // below 1.5 — the +1 dest pixel re-samples the clamped edge texel, the
    // a==0 skip keeps transparent teeth from overpainting the neighbour,
    // and the interlock partner (drawn later in its own box) still wins
    // its own opaque pixels. z == 1 never reaches here (integer fast path).
    const int ov = (z < 1.5f) ? 1 : 0;
    const int x0 = static_cast<int>(std::floor(sx));
    const int y0 = static_cast<int>(std::floor(sy));
    const int x1 = static_cast<int>(std::floor(sx + t.w * z)) + ov;
    const int y1 = static_cast<int>(std::floor(sy + t.h * z)) + ov;
    if (x1 <= 0 || y1 <= 0 || x0 >= w || y0 >= h) return;
    const float inv = 1.0f / z;
    for (int ty = std::max(y0, 0); ty < std::min(y1, h); ++ty) {
        // Sample at the dest pixel centre for stable nearest-neighbour picks.
        int syi = static_cast<int>((static_cast<float>(ty) + 0.5f - sy) * inv);
        syi = std::clamp(syi, 0, t.h - 1);
        const Rgba* srow = t.pixels.data() + static_cast<std::size_t>(syi) * t.w;
        Rgba* drow = px.data() + static_cast<std::size_t>(ty) * w;
        for (int tx = std::max(x0, 0); tx < std::min(x1, w); ++tx) {
            int sxi = static_cast<int>((static_cast<float>(tx) + 0.5f - sx) * inv);
            sxi = std::clamp(sxi, 0, t.w - 1);
            const Rgba& s = srow[sxi];
            if (s.a == 0) continue;
            drow[tx] = wash ? washed(s) : s;
        }
    }
}

IsoView::IsoView(const goc::core::CityGrid& grid, const goc::assets::TileBank& atlas,
                 const goc::assets::LocationsDat& templates)
    : grid_(grid), atlas_(atlas), templates_(templates) {
    order_.reserve(grid_.cells().size());
    for (const Cell& c : grid_.cells()) order_.push_back(&c);
    // Depth = the original's entry[2] key 96*(fc-fr): screen y grows with fr-fc,
    // so back-to-front alpha order is ASCENDING (fr-fc). Same-depth cells abut
    // horizontally (192px patches at 192px spacing) — s ascending as a stable tiebreak.
    std::sort(order_.begin(), order_.end(), [](const Cell* a, const Cell* b) {
        const int da = a->fine_row - a->fine_col;
        const int db = b->fine_row - b->fine_col;
        if (da != db) return da < db;
        return (a->fine_col + a->fine_row) < (b->fine_col + b->fine_row);
    });
    // Diagonal slice index over the sorted order (see header note).
    for (std::size_t i = 0; i < order_.size();) {
        const int d = order_[i]->fine_row - order_[i]->fine_col;
        std::size_t j = i + 1;
        while (j < order_.size() &&
               order_[j]->fine_row - order_[j]->fine_col == d)
            ++j;
        diag_.push_back({d, static_cast<std::uint32_t>(i),
                         static_cast<std::uint32_t>(j)});
        i = j;
    }
    // Rail-band fence column (entry +0x2C = 5*map[183] + 2, map+0x2DC = the
    // elevated-track block column): the painter's comparator paints everything
    // WEST of this fine column in front of everything at/east of it
    // (09_iso_composition §2 RD rule). Derived from the tag-7 overlay cells;
    // maps without an el-track never split (fence beyond the last column).
    rail_col_ = std::numeric_limits<int>::max();
    for (const Cell& c : grid_.cells()) {
        if (c.ground_overlay != 0xFF && c.fine_col < rail_col_)
            rail_col_ = c.fine_col;
    }
    if (rail_col_ != std::numeric_limits<int>::max())
        rail_col_ = 5 * (rail_col_ / 5) + 2;
}

void IsoView::iso_extent(int& min_x, int& min_y, int& max_x, int& max_y) const {
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    int sx0, sy0, sx1, sy1, sx2, sy2, sx3, sy3;
    IsoView::cell_to_iso(0, 0, sx0, sy0);
    IsoView::cell_to_iso(fw - 1, 0, sx1, sy1);
    IsoView::cell_to_iso(0, fh - 1, sx2, sy2);
    IsoView::cell_to_iso(fw - 1, fh - 1, sx3, sy3);
    min_x = std::min(std::min(sx0, sx1), std::min(sx2, sx3));
    max_x = std::max(std::max(sx0, sx1), std::max(sx2, sx3)) + 7 * kTileW;
    min_y = std::min(std::min(sy0, sy1), std::min(sy2, sy3)) - 20 * kTileW;  // tall stacks
    max_y = std::max(std::max(sy0, sy1), std::max(sy2, sy3)) + 8 * kTileW;
}

// The internal render-frame camera. Normal views render as-is; a flipped
// camera renders the MIRRORED frame from the mirrored focus (the world
// point P and its drawn mirror twin reflect through K, so rcam = K - cam
// keeps the focused spot centred and every world-anchored overlay — which
// projects through the flip-aware Camera::world_to_screen — stays glued to
// the mirrored art):
//   K = P + P' for a map point P (wx, wy) and its mirror twin P' (96 FW -
//   wx, 96 FH - wy: cell -c, sub 96-sub, as every flipped draw plots
//   it), both through map_to_view:
//   Kx = 96*(FW+FH);
//   Ky = 48*(FH-FW) - 98 (the two -49 drops; the old +32 paired
//        the convention points 48d+16, and so put the
//        focused map point 130 px above the client centre in flip mode,
//        where retail's flipped centring 0x737F20 / transform 0x7380D0 keep
//        it on the centre). Standing art hangs UP-screen from its reflected
//        foot in both modes (sprites never rotate); retail's authored flip
//        biases re-seat each subtype a few px.
Camera IsoView::render_cam(const Camera& cam) const {
    if (!cam.flipped()) return cam;
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    Camera rcam = cam;
    rcam.set_flipped(false);
    rcam.set_focus(96.0f * static_cast<float>(fw + fh) - cam.x(),
                   48.0f * static_cast<float>(fh - fw) -
                       2.0f * static_cast<float>(kMapViewDrop) - cam.y());
    return rcam;
}

// Painter's-sort port (sub_720080 comparator, 09_iso_composition §2). The
// original sorts one flat entry list front-to-back and paints first-wins;
// alpha-over draws the REVERSE order:
//   flat ground (5)  ->  prop slabs (4, ground slices/shadows)
//   ->  { content 0..3 | mobiles 6 | track 7/8 } depth/fence interleave.
// (the in-flight projectiles are SUBTYPE-5 objects on their cell's
// static chain — 0x7219F0 @0x721A38 — so they are tag-0 content entries on
// flat cells (populate branch B), depth-sorted with the props; the old note
// here put them on the tag-9 row, which belongs to the subtype-6 class of
// 0x623CF0, vtable 0x780988.)
//
// Ordering keys. The original's within-class key is depth = worldX - worldY
// ascending toward the viewer (alpha draws the reverse), plus two fences:
// the rail band (everything west of 5*map[183]+2 paints in front of
// everything at/east of it — tags 0..6) and the per-column COL fence between
// content and the track overlay (track in front iff track.col <= content.col,
// with NO depth term at all). That comparator is not a total order — the
// original leaned on its unstable qsort to resolve the cycles. The recode
// exploits geometry instead: art is <= 7 tile-columns wide, so two entries
// can only overlap on screen when their diagonals s = fc+fr differ by <= 2,
// and within that horizon the pass-D merge below is exactly the matrix on
// every DETERMINED pair:
//  * content vs content: column order == depth order for all overlapping
//    pairs (a disagreement needs |ds| >= 2, reached only at exact depth ties
//    the original left to qsort), and drawing east columns first IS the rail
//    band fence, at every fence column at once;
//  * content vs deck: the rank puts a deck piece over its own column's
//    content, and the column sweep puts it over everything east and under
//    everything west — precisely "track in front iff track.col <= content.col";
//  * deck vs deck: column order == depth for overlapping pieces;
//  * el-train cars (tag 8, sort row +1): over their own column's deck and
//    content; the matrix's "cars over ALL deck pieces" is kept per-column
//    only — a car overhanging the NEXT-west piece can clip until a dedicated
//    car pass matters.
//
// MOBILES (tag 6, persons/vehicles). The comparator's constant rows make
// every mobile paint AFTER all standing content/slabs/track under first-wins
// — a class rule the original could afford because its art discipline keeps
// legally-placed mobiles out of the overlap window of art that is BEHIND
// them (everything except the tag-4/tag-7 ground rows hangs strictly above
// its anchor line, and road lanes keep 48+ world px from prop anchors). The
// class rule is NOT robust for an alpha renderer fed sub-cell positions:
// any mobile that strays into that window (kerb-parked cars, mid-turn
// traffic) gets ground shadows and whole prop pieces painted over its
// body — the reported "car cuts off under a shadow / behind a tree" bug.
// So the port keeps the matrix where it is determined AND VISIBLE, and
// resolves mobile-vs-CONTENT by the only key that pixel-overlapping
// pairs can disagree on, the shared depth key (entry+0x08 ascending, the
// same key rows 0..3/6..8 use internally per §2 RD/D):
//  * tag-4 ground slices (tree pits, lamp shadows, the shared 29x16 ellipse)
//    are FLAT ground decals — they paint before every mobile (a car drives
//    OVER a shadow, never under it);
//  * standing props / building cells order against mobiles by depth: in
//    front only when their anchor diagonal is deeper (south of) the
//    mobile's, behind otherwise — ties keep the matrix's "content in
//    front" (mobile painted first);
//  * mobile vs mobile keeps cmp_tag6_pair exactly (0x720C10): rail band,
//    depth, person-family in front of vehicle-family, then id ascending
//    frontmost;
//  * mobile vs TRACK keeps the matrix's constant rows (6 vs 7/8 = +1 both
//    ways read: tags 7/8 paint first under first-wins) — the deck and the
//    el-train cars composite IN FRONT of every mobile of their band, so
//    the whole track stream paints after the band's content+mobile merge.
//    This is also the geometric truth for a column-aligned track: a
//    mobile at col >= fence is north of (behind) every deck piece whose
//    pixels it can reach, and a mobile crossing the arch (col == fence)
//    belongs under the girder art. RA2-01 history: the previous merge
//    instead gated every mobile behind the GLOBAL track head by depth
//    (mob.dw <= 96*track_head.d); in the east band the track head never
//    advances while content remains (the COL fence can't fire when all
//    content cols >= the fence col), so one far-north deck piece entering
//    the cull window deferred every mobile past ALL east-band content —
//    an ambient car then painted over a tenement it stood BEHIND ("ghost
//    car on the roof", zoom-dependent because the window's northmost
//    visible deck piece changes with zoom).
// The rail-band fence stays the outermost key for all three streams, so the
// 321a1ab band/column behaviour is unchanged wherever no mobile is involved.
void IsoView::render(Framebuffer& fb, const Camera& cam) const {
    RenderProf& prof = RenderProf::inst();
    using ProfClock = std::chrono::steady_clock;
    ProfClock::time_point pt{};
    if (prof.enabled) pt = ProfClock::now();
    const auto prof_lap = [&](double& bucket) {
        if (!prof.enabled) return;
        const auto now = ProfClock::now();
        bucket += std::chrono::duration<double>(now - pt).count();
        pt = now;
    };

    // R7 flipped map: the composition runs in the MIRRORED frame — indices
    // (fc, -fr), sub-cells 96-sub, the render camera at the
    // mirrored focus — which is exactly the original's "negate every world
    // key" model (entry ctors 0x71FBC0/0x71FDF0/0x71FEE0/0x71FFB0 negate
    // worldX/worldY/depth/railCol/fineCol/fineRow; the walker 0x5C31B0
    // steps cells (x-1,y-1); the dispatch re-phases 192-phase). The app
    // camera keeps its normal-frame focus so the same city spot stays
    // centred across a toggle (retail 0x738070 camera transform).
    const bool flip = cam.flipped();
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const Camera rcam = render_cam(cam);
    // The frame's cut-away wedge, from the APP camera (its map
    // point and flag; retail tests every cell on its own coordinates).
    const CutWedge wedge = cutaway_ ? cut_wedge(cam, fb.w, fb.h) : CutWedge{};
    const auto mcol = [&](int fc) { return flip ? fw - 1 - fc : fc; };
    const auto mrow = [&](int fr) { return flip ? fh - 1 - fr : fr; };

    const float z = rcam.zoom() == 0.0f ? 1.0f : rcam.zoom();
    const float half_w = fb.w * 0.5f / z;
    const float half_h = fb.h * 0.5f / z;
    const float wx0 = rcam.x() - half_w - 224.0f, wx1 = rcam.x() + half_w + 32.0f;
    // Vertical margins: template art hangs ABOVE its ground anchor (bottom row
    // sits on the anchor, stacks rise 32*(rows-1+lift) px). A tall stack keeps
    // painting into the window while its anchor is up to ~672px (20 rows of
    // lift + template height) BELOW the bottom edge, so the bottom margin must
    // cover the full stack height — +96 culled every building anchored just
    // under the viewport (the "missing buildings along the bottom edge" bug).
    // Above the top edge only the anchor row itself can reach down into view.
    const float wy0 = rcam.y() - half_h - rcam.centre_dy() / z - 96.0f;
    const float wy1 = rcam.y() + half_h - rcam.centre_dy() / z + 672.0f;

    // Cell-anchor window test — the EXACT predicate of the cell sweep below
    // (ax = 32*a3 with a3 = 3*(fc+fr), ay = 32*a4; float compares in the
    // same order), reused to early-out off-window mobiles in the gather
    // (RA3-01). A mobile is only ever drawn through its own cell's bucket,
    // and that bucket is only consulted for cells that pass this same test,
    // so pre-culling here changes NO draw: the fed set per in-window cell is
    // identical (the RA2-01 edge-feed rules are untouched — this culls by
    // the mobile's OWN cell, never by a track/global key). Takes NORMAL
    // indices; mirrors internally in flip mode (the window lives in the
    // mirrored frame).
    const auto cell_in_window = [&](int fc, int fr) {
        const int c = flip ? fw - 1 - fc : fc;
        const int r = flip ? fh - 1 - fr : fr;
        const float ax = static_cast<float>(32 * (3 * (c + r)));
        const int num = 3 * (r - c);
        const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
        const float ay = static_cast<float>(32 * a4);
        return !(ax > wx1 || ax < wx0 || ay > wy1 || ay < wy0);
    };

    // Person/vehicle sprites: mobiles on flat cells depth-interleave with
    // content and track in the pass-D merge; a mobile on a built cell is
    // indoors and is no part of the frame, cut-away or not (U3: retail
    // populate 0x5C2C30 branch A, see the mobile loop of sweep_cell).
    // Train-family entities (raw tags 8/9/10) render at
    // their REAL positions — the W19-1 sim-side RailSystem moves them (the
    // view-era synthetic line followers are retired).
    std::unordered_map<std::uint32_t, std::vector<const goc::core::Entity*>> mobiles;
    if (entities_ && (people_ || furniture_)) {
        for (const goc::core::Entity& e : entities_->all()) {
            if (e.kind != goc::core::EntityKind::Person &&
                e.kind != goc::core::EntityKind::Vehicle &&
                e.kind != goc::core::EntityKind::Prop)
                continue;
            if (!e.on_map()) continue;   // corpses fade; custody is off-map
            if (!cell_in_window(e.fine_col, e.fine_row)) continue;
            const std::uint32_t key =
                (static_cast<std::uint32_t>(e.fine_row) << 16) | e.fine_col;
            mobiles[key].push_back(&e);
        }
    }
    if (prof.enabled)
        for (const auto& [k, v] : mobiles)
            prof.n_mobiles += static_cast<long long>(v.size());
    // The live projectiles, bucketed by their cell (the retail cell
    // chain registration, re-made per frame from the positions the fire
    // tick keeps — 0x721DD0 re-attaches on every cell change). An object
    // off the map has no cell in retail either (cellAt fails: never drawn).
    std::unordered_map<std::uint32_t, std::vector<const goc::core::Projectile*>>
        projs;
    if (projectiles_ && furniture_ && !projectiles_->empty()) {
        for (const goc::core::Projectile& p : *projectiles_) {
            if (p.col >= static_cast<std::uint16_t>(fw) ||
                p.row >= static_cast<std::uint16_t>(fh))
                continue;
            if (!cell_in_window(p.col, p.row)) continue;
            projs[(static_cast<std::uint32_t>(p.row) << 16) | p.col].push_back(
                &p);
        }
    }
    prof_lap(prof.gather);

    // Alpha band rank: east of the fence paints first (front-first reversed).
    // Flip mode mirrors the fence line with the frame (the original negates
    // BOTH col and railCol, so `col < rail` keeps partitioning — in mirrored
    // index space that is `mcol < -rail`).
    const int fence = (rail_col_ == std::numeric_limits<int>::max() || !flip)
                          ? rail_col_
                          : fw - 1 - rail_col_;
    const auto band = [&](int render_col) { return render_col < fence ? 1 : 0; };

    struct ContentEnt {   // tag 2 cell (kind 0), tag 0 prop standing part
                          // (kind 1), fire/scorch decal (kind 3, tag 1 in
                          // the original) or tag 0 projectile (kind 4)
        const Cell* cell;
        const goc::core::CellProp* prop;   // kind 1 only
        const goc::core::Projectile* proj = nullptr;   // kind 4 only
        int a3, a4;
        int band, dw, s, kind, idx;
        int col;
        int cut;                            // cells: cut-away level count
    };
    struct TrackEnt {     // tag 7 overlay deck / tag 8 el-train car
        const Cell* cell;
        const goc::core::Entity* ent;       // tag 8 only
        int a3, a4, tidx;
        int band, deck8, d, col;
    };
    struct SlabEnt {      // tag 4 prop ground slice / static-marker ellipse
        const goc::core::CellProp* prop;   // null = marker-shadow entry
        int a3, a4;
        int band, dw, idx;
        const goc::core::Entity* ent = nullptr;  // marker owner (W20 T5)
    };
    struct MobEnt {       // tag 6 person/vehicle
        const goc::core::Entity* ent;
        int band, dw;
        bool person_family;
        std::uint32_t id;
    };
    std::vector<ContentEnt> content;
    std::vector<TrackEnt> track;
    std::vector<SlabEnt> slabs;
    std::vector<MobEnt> mobs;
    // One up-front block per stream instead of a realloc-copy chain each
    // frame (RA3-01); typical 1280x720 z1 volumes are ~180/0/70/50.
    content.reserve(512);
    track.reserve(64);
    slabs.reserve(256);
    mobs.reserve(256);

    int prop_seq = 0;
    // Per-cell sweep body. In flip mode the RENDER coordinates (rfc/rfr and
    // everything derived: a3/a4, band, depth, columns) come from the
    // mirrored indices while cell DATA (levels, props, mobiles buckets,
    // feather keys) stays on the cell's own coordinates — exactly the
    // original split (entries carry negated keys; obj fields stay).
    const auto sweep_cell = [&](const Cell* c) {
        if (c->levels.empty()) return;
        const int rfc = mcol(c->fine_col);
        const int rfr = mrow(c->fine_row);
        // a3/a4 in 32px tile units (sub_5C31B0 coordinates).
        const int a3 = 3 * (rfc + rfr);
        const int num = 3 * (rfr - rfc);
        const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
        {   // world-window cull (cell patch spans ~224px wide, stacks go upward)
            const float ax = static_cast<float>(32 * a3);
            const float ay = static_cast<float>(32 * a4);
            if (ax > wx1 || ax < wx0 || ay > wy1 || ay < wy0) return;
        }
        if (prof.enabled) ++prof.n_cells_win;
        const int fc = c->fine_col, fr = c->fine_row;
        // Tag rule (RenderEntry_initFromCell 0x71FDF0): cellType==0 is
        // tag-5 ground ONLY while the style byte +0x29 (`Cell::shape`)
        // stays below 0x38; type-0 cells with shape >= 0x38 — the grass/
        // forecourt/park pieces (0x38..0x3F) and the river-water family
        // (0x44..) are tag-2 CONTENT that fences
        // and depth-sorts with everything else, so mobiles no longer paint
        // over raised bank/slab art that should occlude them (T2;
        // 1.6k-4.3k such cells per stock scene, all 1-level —
        //). shape==0xFF means "not parsed"
        // (synthetic/generated grids) and keeps the ground class. Types
        // 1..13 are always content; multi-level type-0 stays content too
        // (pass A draws a single level).
        const bool slab_style = c->shape >= 0x38 && c->shape != 0xFF;
        const bool ground =
            c->type == 0 && !slab_style && c->levels.size() <= 1;

        const std::vector<const goc::core::Entity*>* cell_mobiles = nullptr;
        if (!mobiles.empty()) {
            auto it = mobiles.find((static_cast<std::uint32_t>(fr) << 16) | fc);
            if (it != mobiles.end()) cell_mobiles = &it->second;
        }

        if (ground) {
            // Pass A inline: flat cells are tag 5 — behind everything, and the
            // sweep order (fr-fc, fc+fr) is already their alpha depth order.
            // Their diamonds tile exactly, so the fence never shows on them.
            const int tidx = c->levels[0];
            if (templates_.valid(tidx)) {
                const int lift = c->level_lifts.empty() ? 0 : c->level_lifts[0];
                if (!(c->tile_skip_mask & 1u)) {
                    draw_template(fb, rcam, static_cast<std::size_t>(tidx), a3,
                                  a4, lift, flip ? 1 : 0);
                    if (prof.enabled) ++prof.n_ground;
                }
            }
        } else {
            ContentEnt e;
            e.cell = c;
            e.prop = nullptr;
            e.a3 = a3;
            e.a4 = a4;
            e.band = band(rfc);
            e.dw = 96 * (rfr - rfc);   // subX = subY = 48 cancels
            e.s = rfc + rfr;
            e.kind = 0;
            e.idx = 0;
            e.col = rfc;
            // Cut-away: number of levels to draw (top one replaced by the
            // roofless-interior def template); -1 = draw everything.
            e.cut = cutaway_ ? cut_levels(*c, wedge) : -1;
            // U3-2: who is on the cell changes nothing about how it is
            // drawn (see draw_content).
            content.push_back(e);
        }

        // Tag-7 overlay (cell byte +6 through the map+0x828 word LUT,
        // sub_5C35D0 case 7): the elevated-railway deck pieces. NOT gated by
        // the cut-away cap — the deck exists regardless of how many building
        // levels the wedge keeps.
        if (c->ground_overlay != 0xFF) {
            const int ov = overlay_template(c->ground_overlay);
            if (ov >= 0 && templates_.valid(ov))
                track.push_back({c, nullptr, a3, a4, ov, band(rfc), 0,
                                 rfr - rfc, rfc});
        }

        // Fire/scorch decal (R-06): the original spawns subtype-4 decal
        // objects on burning cells (tag 1 = content family); the recode
        // derives one from the cell fire state (fire_flags = cell+0x08).
        if (damage_ && c->fire_flags != 0 && damage_->frames() &&
            !damage_->frames()->empty()) {
            ContentEnt e;
            e.cell = c;
            e.prop = nullptr;
            e.a3 = a3;
            e.a4 = a4;
            e.band = band(rfc);
            e.dw = 96 * (rfr - rfc);
            e.s = rfc + rfr;
            e.kind = 3;
            e.idx = ++prop_seq;
            e.col = rfc;
            e.cut = -1;
            content.push_back(e);
            if (prof.enabled) ++prof.n_fire;
        }

        // Street furniture: tag-4 ground slice + tag-0 standing part per prop
        // Depth-keyed at sub-cell resolution.
        // Flip: depth from the mirrored point (96*rf + (96-sub)) — the
        // original's negated worldX/worldY keys expressed in mirrored space.
        if (furniture_ && !c->props.empty()) {
            for (const goc::core::CellProp& p : c->props) {
                if (!furniture_->valid_type(p.type_idx)) continue;
                const int psx = flip ? 96 - p.sub_x : p.sub_x;
                const int psy = flip ? 96 - p.sub_y : p.sub_y;
                const int dw = (96 * rfr + psy) - (96 * rfc + psx);
                ++prop_seq;
                const goc::assets::FurnitureType& rec = furniture_->type(p.type_idx);
                if (sprite_detail_ && rec.details.size() >= 2 && p.kind != 5)
                    slabs.push_back({&p, a3, a4, band(rfc), dw, prop_seq});
                ContentEnt e;
                e.cell = c;
                e.prop = &p;
                e.a3 = a3;
                e.a4 = a4;
                e.band = band(rfc);
                e.dw = dw;
                e.s = rfc + rfr;
                e.kind = 1;
                e.idx = prop_seq;
                e.col = rfc;
                e.cut = -1;
                content.push_back(e);
            }
        }

        // projectiles: populate 0x5C2C30 branch B only (GetType == 0,
        // the W20 static-marker reading of vt+0x20 — any level count); the
        // single tag-0 entry depth-keys at sub-cell resolution like a prop.
        if (!projs.empty() && c->type == 0) {
            const auto it = projs.find((static_cast<std::uint32_t>(fr) << 16) |
                                       static_cast<std::uint32_t>(fc));
            if (it != projs.end()) {
                for (const goc::core::Projectile* p : it->second) {
                    const int psx = flip ? 96 - p->sub_x : p->sub_x;
                    const int psy = flip ? 96 - p->sub_y : p->sub_y;
                    ContentEnt e;
                    e.cell = c;
                    e.prop = nullptr;
                    e.proj = p;
                    e.a3 = a3;
                    e.a4 = a4;
                    e.band = band(rfc);
                    e.dw = (96 * rfr + psy) - (96 * rfc + psx);
                    e.s = rfc + rfr;
                    e.kind = 4;
                    e.idx = ++prop_seq;
                    e.col = rfc;
                    e.cut = -1;
                    content.push_back(e);
                }
            }
        }

        // Outdoor mobiles (the flat cells, see U3 below): tag 6 stream.
        // El-train cars (subtypes 9/0xA) are tag 8 track entries with the
        // +1 row bump instead (initFromContent's fineRow bias fences them
        // with the deck pieces) — NOT gated on the cell: the deck train
        // stays visible crossing built cells (the rail-column station
        // block; populate branch A emits subtypes 9 / 10).
        if (cell_mobiles) {
            for (const goc::core::Entity* m : *cell_mobiles) {
                if (m->raw_tag == 9 || m->raw_tag == 10) {
                    track.push_back({c, m, a3, a4, -1, band(rfc), 1,
                                     (rfr + 1) - rfc, rfc});
                    continue;
                }
                // U3 (user report 2026-11-12, "people pathing into
                // buildings"): retail populate 0x5C2C30 tests the cell's
                // type first (vt+0x20 @0x5C2C55, `jg loc_5C3007`). A BUILT
                // cell (type > 0, branch A) walks its object chain for
                // subtypes 9 / 10 / 6 and the exterior decals (4) only and
                // returns when the chain ends (@0x5C3175 `jmp loc_5C2FE8`,
                // the epilogue). A person or a car registered there
                // (0x7125C0 -> cell vt+0x30 = 0x61EEA0, the +0x20 chain;
                // his cell is all that says he is indoors) makes no render
                // entry, cut-away or not: 0x5C7430 draws from that chain
                // only the interior decals (L745-752). A FLAT cell (type
                // 0, branch B) emits every object anchored on it, whatever
                // its level count. The recode drew everyone on a cut cell
                // after the cell's levels, over the ground floor the
                // cut-away keeps (the report), and any walker on a
                // one-level built cell.
                if (c->type != 0) continue;   // branch A
                // W20 (T6): the STATIC marker family — s15
                // site/command posts, building sites, jail slots, depots
                // (EntityKind::Prop) plus the tag-21/22 officials pool: on
                // a FLAT cell (branch B) the pair-emit draws the map+0x844
                // selection ellipse (tag 4, kinds 0x10..0x24) under the
                // person-family sprite (tag 0).
                const bool static_family =
                    m->kind == goc::core::EntityKind::Prop ||
                    (m->kind == goc::core::EntityKind::Person &&
                     (m->raw_tag == 21 || m->raw_tag == 22));
                const int msx = flip ? 96 - m->sub_x : m->sub_x;
                const int msy = flip ? 96 - m->sub_y : m->sub_y;
                const int dw = (96 * rfr + msy) - (96 * rfc + msx);
                if (static_family && m->kind == goc::core::EntityKind::Prop)
                    slabs.push_back({nullptr, a3, a4, band(rfc), dw,
                                     prop_seq++, m});   // tag-4 ellipse
                // cmp_tag6_pair family split is the runtime subtype byte
                // (persons 0xF..0x24, vehicles/trains < 0xF) — EntityKind
                // carries exactly that split (section tags don't: ambient
                // civilians are tags 11/12).
                mobs.push_back({m, band(rfc), dw,
                                m->kind != goc::core::EntityKind::Vehicle, m->id});
            }
        }
    };

    // Sweep only the diagonal slices that can intersect the window (RA3-01):
    // ay(d) = 32*ceil(3d/2) ∈ [48d-16, 48d+16] and ax(s) = 96s exactly, so
    // conservative integer bounds (±1 slack) narrow the walk from every cell
    // on the map to the candidate band; the ORIGINAL per-cell float window
    // test above still decides, so the visited set and its order are
    // byte-identical to the full walk. The window bounds live in RENDER
    // (mirrored) coordinates; order_/diag_ are sorted by NORMAL (d, s), and
    // since dM = (FH-FW)-d and sM = (FW)-s are order-reversing, the
    // flipped sweep is the exact REVERSE traversal over the reflected
    // bounds — ascending mirrored depth either way (the original's mirrored
    // walk 0x5C31B0 stepping (x-1,y-1)).
    const int d_lo = static_cast<int>(std::floor((wy0 - 16.0f) / 48.0f)) - 1;
    const int d_hi = static_cast<int>(std::ceil((wy1 + 16.0f) / 48.0f)) + 1;
    const int s_lo = static_cast<int>(std::floor(wx0 / 96.0f)) - 1;
    const int s_hi = static_cast<int>(std::ceil(wx1 / 96.0f)) + 1;
    if (!flip) {
        const auto ds_first = std::lower_bound(
            diag_.begin(), diag_.end(), d_lo,
            [](const DiagSlice& sl, int v) { return sl.d < v; });
        for (auto ds = ds_first; ds != diag_.end() && ds->d <= d_hi; ++ds) {
            const Cell* const* sl_last = order_.data() + ds->end;
            const Cell* const* sl_it = std::lower_bound(
                order_.data() + ds->begin, sl_last, s_lo,
                [](const Cell* c, int v) {
                    return c->fine_col + c->fine_row < v;
                });
            for (; sl_it != sl_last; ++sl_it) {
                if ((*sl_it)->fine_col + (*sl_it)->fine_row > s_hi) break;
                sweep_cell(*sl_it);
            }
        }
    } else {
        // Reflect the mirrored-frame bounds into normal keys and traverse
        // descending (== ascending mirrored order).
        const int nd_lo = (fh - fw) - d_hi, nd_hi = (fh - fw) - d_lo;
        const int ns_lo = (fw + fh - 2) - s_hi, ns_hi = (fw + fh - 2) - s_lo;
        auto ds_end = std::upper_bound(
            diag_.begin(), diag_.end(), nd_hi,
            [](int v, const DiagSlice& sl) { return v < sl.d; });
        while (ds_end != diag_.begin()) {
            --ds_end;
            if (ds_end->d < nd_lo) break;
            const Cell* const* sl_first = order_.data() + ds_end->begin;
            const Cell* const* sl_it = std::upper_bound(
                sl_first, order_.data() + ds_end->end, ns_hi,
                [](int v, const Cell* c) {
                    return v < c->fine_col + c->fine_row;
                });
            while (sl_it != sl_first) {
                --sl_it;
                if ((*sl_it)->fine_col + (*sl_it)->fine_row < ns_lo) break;
                sweep_cell(*sl_it);
            }
        }
    }

    if (prof.enabled) {
        prof.n_content += static_cast<long long>(content.size());
        prof.n_track += static_cast<long long>(track.size());
        prof.n_slabs += static_cast<long long>(slabs.size());
        prof.n_mobs += static_cast<long long>(mobs.size());
    }
    prof_lap(prof.sweep);

    // Pass B — tag-4 prop ground slices (cmp_tag4_pair: all recode props are
    // furniture-family, so band + depth + emit order decides). Ground
    // slices/shadows paint over the flat ground and UNDER every mobile — a
    // car drives over a tree pit or a lamp's cast shadow, never beneath it.
    std::sort(slabs.begin(), slabs.end(), [](const SlabEnt& a, const SlabEnt& b) {
        if (a.band != b.band) return a.band < b.band;
        if (a.dw != b.dw) return a.dw < b.dw;
        return a.idx < b.idx;
    });
    prof_lap(prof.sort);
    for (const SlabEnt& s : slabs) {
        if (s.ent)
            draw_marker_shadow(fb, rcam, *s.ent, flip);
        else
            draw_prop_slab(fb, rcam, *s.prop, s.a3, s.a4, flip);
    }
    prof_lap(prof.slabs);

    // Pass C — mobiles ordered for the pass-D merge: band fence first (rail
    // band splits mobiles exactly like content, cmp_tag6_pair RD), then
    // depth; ties per cmp_tag6_pair reversed (vehicle family first = persons
    // paint over vehicles; persons by id descending so the smallest id lands
    // frontmost).
    std::sort(mobs.begin(), mobs.end(), [](const MobEnt& a, const MobEnt& b) {
        if (a.band != b.band) return a.band < b.band;
        if (a.dw != b.dw) return a.dw < b.dw;
        if (a.person_family != b.person_family) return !a.person_family;
        return a.id > b.id;
    });

    // Pass D — the fenced content/track/mobile interleave, east band then west.
    std::sort(content.begin(), content.end(),
              [](const ContentEnt& a, const ContentEnt& b) {
                  if (a.band != b.band) return a.band < b.band;
                  if (a.dw != b.dw) return a.dw < b.dw;
                  if (a.s != b.s) return a.s < b.s;
                  if (a.kind != b.kind) return a.kind < b.kind;  // cell, then props
                  return a.idx < b.idx;
              });
    std::sort(track.begin(), track.end(), [](const TrackEnt& a, const TrackEnt& b) {
        if (a.band != b.band) return a.band < b.band;
        if (a.deck8 != b.deck8) return a.deck8 < b.deck8;  // cars over every deck piece
        if (a.d != b.d) return a.d < b.d;
        return a.col < b.col;
    });
    prof_lap(prof.sort);

    const auto draw_content = [&](const ContentEnt& e) {
        if (e.prop) {
            draw_prop_standing(fb, rcam, *e.prop, e.a3, e.a4, flip);
            return;
        }
        if (e.proj) {
            draw_projectile(fb, rcam, *e.proj, e.a3, e.a4, flip);
            return;
        }
        if (e.kind == 3) {
            draw_fire_decal(fb, rcam, *e.cell, e.a3, e.a4, flip);
            return;
        }
        const Cell& c = *e.cell;
        // A Land Value layer cell draws its art through the wash.
        goc::assets::Rgba wash_c{};
        struct WashGuard {
            Framebuffer& f;
            ~WashGuard() { f.wash = nullptr; }
        } wash_guard{fb};
        if (const int ti = layer_tint(c); ti >= 0) {
            wash_c = (*pal_)[static_cast<std::uint8_t>(ti)];
            fb.wash = &wash_c;
        }
        const std::size_t draw_count =
            (e.cut < 0) ? c.levels.size()
                        : std::min(c.levels.size(), static_cast<std::size_t>(e.cut));
        // U3-2: the ground floor's grid is the cell's own business. Retail
        // 0x5C7430 L452-459 takes the record's two extra grids (dwords
        // [6..8] and [9..11], the recode's views[2] / views[3]) and the
        // post-pass floor (map+0x812, special 540, L745-) for layer 0 of a
        // type 1..10 cell when cell+0x38 bit 14 is set (0x529110) and its
        // works state +0x38 & 7 (vt+0xC8 = 0x5268B0) is 1 or 2. Bit 14 is
        // set by the fire's block notify (0x528170 @0x5281A4, 1.3)
        // and cleared when works end (0x529120(0): 0x52D330, 0x55F270,
        // 0x6272B0, 0x6ED000). Nothing a person does writes either: the
        // vt+204 calls of 0x5DE990 / 0x5DF4C0 / 0x5E03A0 that W20 read as
        // "a man in the doorway pushes state 1, a settled man state 2" are
        // calls on the PERSON. The recode keyed views[2] / views[3], the
        // floor and the ground-cut room (views[2] of the cell's own
        // template, where retail draws the stub) on who stood on the cell,
        // so a man indoors changed his building. REDUCTION: bit 14 has no
        // recode field (Cell::works_state alone is also a repair in hand),
        // so no cell takes the extra grids; a burnt cell keeps its normal
        // ground floor.
        for (std::size_t level = 0; level < draw_count; ++level) {
            int tidx = c.levels[level];
            // The pre-baked mirrored grid (52-byte record dwords [3..5])
            // when flipped — 0x5C7430's variant pick.
            const int view = flip ? 1 : 0;
            if (e.cut >= 0 && level + 1 == draw_count) {
                // Top visible level: swap in the interior cap (def_tile_lo
                // for upper floors, def_tile_hi when cut to the ground).
                const std::uint16_t def =
                    (level > 0) ? c.def_tile_lo : c.def_tile_hi;
                if (def != 0xFFFF && templates_.valid(def)) tidx = def;
            }
            if (templates_.valid(tidx)) {
                const int lift =
                    level < c.level_lifts.size() ? c.level_lifts[level] : 0;
                draw_template(fb, rcam, static_cast<std::size_t>(tidx), e.a3,
                              e.a4, lift, view);
            }
            // W19-6: a MASKED level (under-works byte +0x12)
            // carries the closing-plane BACK-FILL grid
            // capId = L==0 -> 537 (word map+0x80C, the ground cap), mid
            // levels -> 538 (+0x80E), L == count-2 -> 539 (+0x810), the top
            // level uncapped; drawn UNFLIPPED at lift 0. Retail guard: no
            // caps when the cell is cut to a single level (keep==1 &&
            // inside). The pre-W19 recode treated a set bit as "hide this
            // level and above" — that documented divergence retires with
            // the caps wired (the shipped special ids 537-539 are
            // locations.dat header words, hardcoded like the 549/550 rail
            // LUT).
            // Retail walks the levels TOP-DOWN under
            // first-wins coverage and, for a masked level, draws the cap
            // BEFORE the level's record (0x5C7430 L448 breaks to the cap pick
            // L651-740, drawn L659-722; `goto LABEL_133` L723 then draws the
            // record), so the cap occludes its own record. This loop paints
            // alpha-over BOTTOM-UP, so the same priority (cap_L > rec_L >
            // cap_L-1 ...) is record first, THEN the cap.
            if ((c.tile_skip_mask & (1u << level)) && e.cut != 1) {
                int cap = -1;
                if (level == 0) cap = 537;
                else if (level + 2 < c.levels.size()) cap = 538;
                else if (level + 2 == c.levels.size()) cap = 539;
                if (cap > 0 &&
                    templates_.valid(static_cast<std::size_t>(cap)))
                    draw_template(fb, rcam, static_cast<std::size_t>(cap),
                                  e.a3, e.a4, 0, 0);
            }
        }
        // U3: nobody on the cell is drawn with it. Retail's cut-away shows
        // the room and not who is in it (0x5C7430 L745-752 draws the
        // cell's interior decals and nothing else off its chain).
    };
    const auto draw_track = [&](const TrackEnt& t) {
        if (t.ent)
            draw_vehicle(fb, rcam, *t.ent, flip);
        else
            draw_template(fb, rcam, static_cast<std::size_t>(t.tidx), t.a3,
                          t.a4, 0, flip ? 1 : 0);
    };
    const auto draw_mob = [&](const MobEnt& m) {
        if (m.ent->kind == goc::core::EntityKind::Vehicle) {
            draw_vehicle(fb, rcam, *m.ent, flip);
            if (prof.enabled) ++prof.n_vehicle;
        } else {
            draw_person(fb, rcam, *m.ent, flip);
            if (prof.enabled) ++prof.n_person;
        }
    };
    std::size_t ci = 0, ti = 0, mi = 0;
    for (int b = 0; b <= 1; ++b) {
        while (true) {
            const bool has_c = ci < content.size() && content[ci].band == b;
            const bool has_t = ti < track.size() && track[ti].band == b;
            const bool has_m = mi < mobs.size() && mobs[mi].band == b;
            if (!has_c && !has_t && !has_m) break;
            // Mobiles interleave with CONTENT on the shared depth key; the
            // tie keeps the matrix's constant rows (content in front of the
            // mobile at equal depth). Track NEVER gates a mobile — the
            // matrix's rows 6 vs 7/8 put track in front of every mobile of
            // its band, and with mobiles keyed on content alone they always
            // land before the pieces that can overlap them (a mobile east
            // of a deck column is north of every piece it can reach; one on
            // the fence column belongs under the girders). See the RA2-01
            // note above for the depth-gated merge this replaces.
            if (has_m && (!has_c || mobs[mi].dw <= content[ci].dw)) {
                draw_mob(mobs[mi++]);
                prof_lap(prof.mob);
                continue;
            }
            // COL fence (matrix rows/cols 0..3 x 7/8): the track entry paints
            // in front iff its column <= the content column — so draw it first
            // (behind) only while its column is strictly greater. A failed
            // track branch implies a content head, so the else is total.
            if (has_t && (!has_c || track[ti].col > content[ci].col)) {
                draw_track(track[ti++]);
                prof_lap(prof.track);
            } else {
                draw_content(content[ci++]);
                prof_lap(prof.content);
            }
        }
    }

    // Territory overlay (R-08): block-border tints over the composed frame.
    // (the Land Value layer tints in draw_content, under this pass
    // — retail's cell tints belong to 0x756FE0's base roof pass, the
    // 0x800 pass comes later.)
    if (territory_) draw_territory(fb, cam);
    // No building icons and no vehicle blips on the street render (user
    // reports 2026-11-12): retail draws Headquarters.spr and MEDMAP_VEHICLES
    // only in its Rooftop view (0x756FE0) and the squad-watch window
    // (0x4A9F60), never over the street view, whose zoom is fixed. The
    // recode's Rooftop and City Plan windows and the book's city map keep them.
    prof_lap(prof.terr);
    if (prof.enabled) prof.frame_done();
}

namespace {
// Anchor math from sub_5C35D0 case 4 (== sub_5C8F80 tag 0):
//   normal: x = 32*a3 + subX + subY            (+22 for trees)
//           y = 32*(a4 - 2) + ((subY - subX) >> 1) + bias - 16*(a3 & 1)
//           bias: kind 1 -> 32; kind 2..3 -> (typeIdx == 31 ? 45 : 25);
//           else 53.
//   flip (0x5C8F80 @0x5C902A/0x5C9071 and the 0x5C35D0 case-4 twin):
//           x = 32*e5 + (192 - subX) - subY    (+22 for trees)
//           y = 32*(e6 + 2) + ((subX - subY) >> 1) + biasF - 16*stagger
//           biasF: kind 1 -> -96; kind 2..3 -> (31 ? -87 : -103); else -72.
//   With mirrored subs (96-sub) both modes share one body: the flip y is
//   32*(a4 - 2) + ((subYm - subXm) >> 1) + (biasF + 128) - 16*(a3 & 1)
//   (a3/a4 arrive mirrored; +128 = the (e6+2)-(e6-2) re-seat).
void prop_anchor(const goc::core::CellProp& p, int a3, int a4, bool flip,
                 int& ax, int& ay) {
    const int sx = flip ? 96 - p.sub_x : p.sub_x;
    const int sy = flip ? 96 - p.sub_y : p.sub_y;
    ax = 32 * a3 + sx + sy;
    int bias;
    if (p.kind == 1) {
        bias = 32;              // flip: -96 + 128 = 32 (identical)
        ax += 22;
    } else if (p.kind == 2 || p.kind == 3) {
        bias = (p.type_idx == 31) ? (flip ? 41 : 45) : 25;   // -87/-103 + 128
    } else {
        bias = flip ? 56 : 53;  // -72 + 128
    }
    ay = 32 * (a4 - 2) + ((sy - sx) >> 1) + bias - 16 * (a3 & 1);
}
}  // namespace

// Tag-4 ground slice: tree pits, lamp shadows (details[1].facings[f].parts[0]
// .words[0], only when nDetail >= 2 and kind != 5 — the caller gates that so
// the slab can be sorted into its own class). Flip picks the authored
// flip-facing byte (0x5C35D0 case 4: `flip ? obj+16 : obj+14`).
void IsoView::draw_prop_slab(Framebuffer& fb, const Camera& cam,
                             const goc::core::CellProp& p, int a3, int a4,
                             bool flip) const {
    const goc::assets::FurnitureType& rec = furniture_->type(p.type_idx);
    if (rec.details.size() < 2) return;
    int ax, ay;
    prop_anchor(p, a3, a4, flip, ax, ay);
    const std::uint8_t facing = flip ? p.facing_flip : p.facing;
    const goc::assets::FurnitureDetail& d1 = rec.details[1];
    if (facing < d1.size() && !d1[facing].parts.empty() &&
        !d1[facing].parts[0].empty()) {
        draw_prop_sprite(fb, cam, d1[facing].parts[0][0], ax, ay);
    }
}

// Tag-0 standing part (details[detail].facings[f].parts[part], last on top).
// Low sprite detail forces details[0] (spec §4/§5 notes).
void IsoView::draw_prop_standing(Framebuffer& fb, const Camera& cam,
                                 const goc::core::CellProp& p, int a3, int a4,
                                 bool flip) const {
    const goc::assets::FurnitureType& rec = furniture_->type(p.type_idx);
    int ax, ay;
    prop_anchor(p, a3, a4, flip, ax, ay);
    const std::uint8_t facing = flip ? p.facing_flip : p.facing;
    const std::uint8_t detail_sel = sprite_detail_ ? p.detail : 0;
    if (detail_sel < rec.details.size()) {
        const goc::assets::FurnitureDetail& dd = rec.details[detail_sel];
        if (facing < dd.size() && p.part < dd[facing].parts.size()) {
            for (std::uint16_t idx : dd[facing].parts[p.part])
                draw_prop_sprite(fb, cam, idx, ax, ay);
        }
    }
}

// 0x5C8F80 for a subtype-5 object (the projectile): the shared
// anchor x = 32*e5 + subX + subY, y0 = 32*(e6-2) + ((subY-subX) >> 1) (the
// flipped variants through the mirrored subs, as prop_anchor), then case 5
// adds +5 (flipped -105, +128 re-seat = 23) and SUBTRACTS the arc byte
// +0x1E before the (col+row) stagger; the body is the generic default draw
// (the `subtype - 8` switch @0x5C9B67, default arm 0x5C9DF5):
// details[+0x11].facings[flip ? +0x10 : +0x0E]
// .parts[+0x0F], every descriptor (first-wins last-index-first == alpha
// first-to-last). The model row is the landed byte itself — the sprite-
// detail option does not reach this arm.
void IsoView::draw_projectile(Framebuffer& fb, const Camera& cam,
                              const goc::core::Projectile& p, int a3, int a4,
                              bool flip) const {
    if (!furniture_->valid_type(p.sprite)) return;
    const goc::assets::FurnitureType& rec = furniture_->type(p.sprite);
    if (p.landed >= rec.details.size()) return;
    const goc::assets::FurnitureDetail& dd = rec.details[p.landed];
    const std::uint8_t facing = flip ? p.facing_flip : p.facing;
    if (facing >= dd.size() || p.frame >= dd[facing].parts.size()) return;
    const int sx = flip ? 96 - p.sub_x : p.sub_x;
    const int sy = flip ? 96 - p.sub_y : p.sub_y;
    const int ax = 32 * a3 + sx + sy;
    const int ay = 32 * (a4 - 2) + ((sy - sx) >> 1) + (flip ? 23 : 5) -
                   static_cast<int>(p.altitude) - 16 * (a3 & 1);
    for (std::uint16_t idx : dd[facing].parts[p.frame])
        draw_prop_sprite(fb, cam, idx, ax, ay);
}

// Fire/scorch decal (R-06). The original's subtype-4 decal objects blit
// `map+0x7F0[typeIdx] + 24*frame(obj+0xF)` at authored per-object offsets
// (obj+0x18/+0x1C — the Damage.dat section-A tables) with the frame byte
// CLAMP-advanced by 0x51DAB0 (fire grows, then holds). Which section-A row
// belongs to which appearance template is unrecovered, so the recode draws
// one frameset-0 flame at the burning cell's diamond centre; the frame walks
// a band per damage state (works_state 1 smoulder / 2 fire / 3 blazing —
// fire IS a works phase) and flickers on the view timebase.
void IsoView::draw_fire_decal(Framebuffer& fb, const Camera& cam,
                              const goc::core::Cell& cell, int a3, int a4,
                              bool flip) const {
    const std::vector<goc::assets::DamageFrame>& frames = *damage_->frames();
    int lo = 4, hi = 9;                        // default: open flame
    switch (cell.works_state & 7) {
        case 1: lo = 0; hi = 3; break;         // smoulder: small licks
        case 2: lo = 4; hi = 9; break;         // on fire
        case 3: lo = 8; hi = 13; break;        // blazing
        default: break;
    }
    hi = std::min<int>(hi, static_cast<int>(frames.size()) - 1);
    if (hi < lo) return;
    const std::uint64_t seed =
        static_cast<std::uint64_t>(cell.fine_col) * 7u + cell.fine_row * 13u;
    const std::size_t fi = static_cast<std::size_t>(
        lo + (anim_tick_ / 6 + seed) % static_cast<std::uint64_t>(hi - lo + 1));
    const goc::assets::DamageFrame& f = frames[fi];
    if (f.tile.w <= 0 || f.tile.h <= 0) return;
    // Flame base on the cell's ground diamond centre (prop-anchor convention:
    // x = 32*a3 + subX + subY at sub 48/48), lifted up the facade by the
    // stack height so the fire licks the building body rather than hiding
    // behind the southern neighbour's wall (the original anchors decals at
    // authored facade offsets — Damage.dat section A — whose per-template
    // keying is unrecovered).
    const int levels = static_cast<int>(cell.levels.size());
    const int lift = 16 + 24 * std::max(0, levels - 1);
    const int ax = 32 * a3 + 96;
    const int ay = 32 * (a4 - 2) + (flip ? 56 : 53) - 16 * (a3 & 1) - lift;
    float fx, fy;
    cam.world_to_screen(static_cast<float>(ax - f.tile.w / 2),
                        static_cast<float>(ay - f.tile.h),
                        static_cast<float>(fb.w), static_cast<float>(fb.h),
                        fx, fy);
    fb.blit_scaled(f.tile, fx, fy, cam.zoom());
}

namespace {
// Alpha-blend a small square into the framebuffer (territory tint pass).
void blend_dot(Framebuffer& fb, int cx, int cy, int r, goc::assets::Rgba c,
               unsigned alpha) {
    for (int y = -r; y <= r; ++y) {
        const int py = cy + y;
        if (py < 0 || py >= fb.h) continue;
        for (int x = -r; x <= r; ++x) {
            const int px = cx + x;
            if (px < 0 || px >= fb.w) continue;
            goc::assets::Rgba& d = fb.px[static_cast<std::size_t>(py) * fb.w + px];
            d.r = static_cast<std::uint8_t>((d.r * (255 - alpha) + c.r * alpha) / 255);
            d.g = static_cast<std::uint8_t>((d.g * (255 - alpha) + c.g * alpha) / 255);
            d.b = static_cast<std::uint8_t>((d.b * (255 - alpha) + c.b * alpha) / 255);
        }
    }
}
}  // namespace

// Territory overlay (R-08/T23), two zoom tiers on the one T toggle:
//
// STREET tier (zoom > kTerritoryTintZoom): the per-gang block claim planes
// (block+0x6A..+0x6D) tint each claimed block's border
// wherever the neighbour's dominant gang differs — a block-outline diamond
// in world space (block corners via the same u/v -> iso transform the
// cut-away wedge uses). Recode stand-in for the missing medium view
// (retail's zoomed street view has no territory layer at all).
//
// MEDIUM/ROOFTOP tier (zoom <= kTerritoryTintZoom): the retail tint-layer
// model of RooftopView_Render 0x756FE0, IDA-adjudicated 2026-07-15:
//   * per-cell BitGrid test (0x411D30) selects covered cells; the territory
//     layer is view+512 bit 2, grid at view+0x1F4, tint palette index 0xB7
//     (@0x7576CC `v147[1] = -73`);
//   * a covered cell draws as Blt(DDBLT_COLORFILL, dwFillColor=tint) — a
//     SOLID colour fill of the 20x20 cell — then the mediumroofs.tyl "tint
//     variant" page over it with SRCCOLORKEY (@0x757BF0/0x757C2C: FX block
//     v211[0]=100=sizeof(DDBLTFX), v211[20]=dwFillColor; flags 0x1000400 =
//     COLORFILL|WAIT, then BltFast mode 17 from bank map[501] vs the
//     untinted path's mode 16 from map[500]);
//   * the variant bank is authored with punched key-holes + muted repaint
//     (asset probe: 10,170/35,600 px
//     punched to the key + 4,376 recoloured across the 89 pairs) — the
//     fill shows through as the classic stippled territory wash.
// Truecolor equivalent: wash = mix(composed art, tint, 90/255) with the art
// additionally dimmed 218/255 (the measured ~29% punch duty + the muted
// variant art). Retail shows ONE gang's mask at a time in the single 0xB7
// orange; the recode keeps its committed all-gangs extension — each block
// washes in its dominant claimant's gang colour (deviation documented in
// iso_view.h; per-block granularity = the claim planes' resolution).
void IsoView::draw_territory(Framebuffer& fb, const Camera& cam) const {
    const int bw = static_cast<int>(grid_.width());
    const int bh = static_cast<int>(grid_.height());
    const auto dominant = [&](int bc, int br) -> int {
        if (bc < 0 || br < 0 || bc >= bw || br >= bh) return -1;
        const auto* cl = grid_.block_claims(static_cast<std::uint32_t>(bc),
                                            static_cast<std::uint32_t>(br));
        if (!cl) return -1;
        int best = -1, best_v = 0;
        // The claim plane's own width, not a fixed four.
        for (int g = 0; g < static_cast<int>(cl->size()); ++g)
            if ((*cl)[static_cast<std::size_t>(g)] > best_v) {
                best_v = (*cl)[static_cast<std::size_t>(g)];
                best = g;
            }
        return best;
    };
    // Colours follow the marker/minimap gang palette (present-layer consts).
    static const goc::assets::Rgba kGang[4] = {{230, 60, 60, 255},
                                               {60, 120, 230, 255},
                                               {70, 200, 90, 255},
                                               {230, 200, 60, 255}};
    const float z = cam.zoom() == 0.0f ? 1.0f : cam.zoom();

    if (z <= kTerritoryTintZoom) {
        // Medium-tier AREA TINT: one screen pass; every pixel unprojects to
        // a normal-frame world point (flip-aware inverse — the mirrored
        // render and this pass agree through Camera::world_to_screen), then
        // u/v -> block -> claimant. fill+punched-art => constant-ratio wash.
        constexpr unsigned kTintNum = 90;    // tint share (punch duty ~29%
        constexpr unsigned kArtDim = 218;    // + muted variant art ~ x0.85)
        const bool flip = cam.flipped();
        for (int py = 0; py < fb.h; ++py) {
            const float dys = (static_cast<float>(py) + 0.5f - fb.h * 0.5f -
                               cam.centre_dy()) /
                              z;
            const float iy = flip ? cam.y() - dys : cam.y() + dys;
            goc::assets::Rgba* row =
                fb.px.data() + static_cast<std::size_t>(py) * fb.w;
            int last_bc = std::numeric_limits<int>::min(), last_br = 0;
            int last_g = -1;
            for (int px = 0; px < fb.w; ++px) {
                const float dxs =
                    (static_cast<float>(px) + 0.5f - fb.w * 0.5f) / z;
                const float ix = flip ? cam.x() - dxs : cam.x() + dxs;
                // The map point under the pixel (through the one
                // helper, 0x7381B0 - the old u = ix / 2 - iy left out the
                // drawn frame's 49 px, washing 49 px below the blocks).
                float u = 0.0f, v = 0.0f;
                view_to_map(ix, iy, u, v);
                if (u < 0.0f || v < 0.0f) continue;
                const int bc = static_cast<int>(u) / 480;
                const int br = static_cast<int>(v) / 480;
                if (bc != last_bc || br != last_br) {
                    last_bc = bc;
                    last_br = br;
                    last_g = dominant(bc, br);
                }
                if (last_g < 0) continue;
                const goc::assets::Rgba t = kGang[last_g & 3];
                goc::assets::Rgba& d = row[px];
                d.r = static_cast<std::uint8_t>(
                    (d.r * kArtDim * (255 - kTintNum) / 255 + t.r * kTintNum) /
                    255);
                d.g = static_cast<std::uint8_t>(
                    (d.g * kArtDim * (255 - kTintNum) / 255 + t.g * kTintNum) /
                    255);
                d.b = static_cast<std::uint8_t>(
                    (d.b * kArtDim * (255 - kTintNum) / 255 + t.b * kTintNum) /
                    255);
            }
        }
        return;
    }

    const auto edge = [&](float u0, float v0, float u1, float v1,
                          goc::assets::Rgba c) {
        // Map px -> the view (map_to_view, 0x7380D0 - the old
        // (u + v, (v - u) / 2) left out the 49 px and drew every border 49 px
        // below the block's diamond), then the screen. The corners are
        // multiples of 480, so the integer helper is exact.
        float vx0, vy0, vx1, vy1, sx0, sy0, sx1, sy1;
        map_to_view(static_cast<int>(u0), static_cast<int>(v0), vx0, vy0);
        map_to_view(static_cast<int>(u1), static_cast<int>(v1), vx1, vy1);
        cam.world_to_screen(vx0, vy0, static_cast<float>(fb.w),
                            static_cast<float>(fb.h), sx0, sy0);
        cam.world_to_screen(vx1, vy1, static_cast<float>(fb.w),
                            static_cast<float>(fb.h), sx1, sy1);
        if ((sx0 < 0 && sx1 < 0) || (sx0 >= fb.w && sx1 >= fb.w) ||
            (sy0 < 0 && sy1 < 0) || (sy0 >= fb.h && sy1 >= fb.h))
            return;
        const float dx = sx1 - sx0, dy = sy1 - sy0;
        const float len = std::sqrt(dx * dx + dy * dy);
        const int steps = std::max(1, static_cast<int>(len));
        const int rad = std::max(1, static_cast<int>(2.0f * z));
        for (int i = 0; i <= steps; ++i) {
            const float t = static_cast<float>(i) / steps;
            blend_dot(fb, static_cast<int>(sx0 + dx * t),
                      static_cast<int>(sy0 + dy * t), rad, c, 110);
        }
    };
    for (int br = 0; br < bh; ++br) {
        for (int bc = 0; bc < bw; ++bc) {
            const int g = dominant(bc, br);
            if (g < 0) continue;
            const goc::assets::Rgba c = kGang[g & 3];
            const float u0 = 480.0f * bc, u1 = u0 + 480.0f;
            const float v0 = 480.0f * br, v1 = v0 + 480.0f;
            if (dominant(bc, br - 1) != g) edge(u0, v0, u1, v0, c);   // N side
            if (dominant(bc + 1, br) != g) edge(u1, v0, u1, v1, c);   // E side
            if (dominant(bc, br + 1) != g) edge(u0, v1, u1, v1, c);   // S side
            if (dominant(bc - 1, br) != g) edge(u0, v0, u0, v1, c);   // W side
        }
    }
}

// The Land Value layer (retail view+0x200 bit 0x10, strip 111).
// 0x756FE0 L607-612: a content cell (type vt+0x20 != 0) draws its roof
// through the tinted path with fill = kLandValueTint[LV >> 5] (its block's
// +0x68); road / empty cells (type 0) keep the plain art. The tinted path
// is the territory wash's fill + punched-variant blit (Framebuffer::wash).
// Recode reductions: retail has only the 20 px rooftop view, the recode
// washes each content cell's whole iso art stack (multi-tile secondaries
// read their master's type). The `(v171 & 1) == 0 ||` BitGrid test is not a
// fog gate: view+0x200 bit 0 comes with the job-card order map's {3, 1,
// eligibility bitmap} message (0x5B1D70 -> 0x759DA0, +0x1F8), which the
// Rooftop's filter buttons do not send (R-UI19-3), so it stays open
// here. -1 = draw plain.
int IsoView::layer_tint(const goc::core::Cell& cell) const {
    if (!(layers_ & kLayerLandValue) || !pal_) return -1;
    const goc::core::Cell* c = &cell;
    if (c->master_col != 0xFFFF)
        if (const goc::core::Cell* m = grid_.at(c->master_col, c->master_row))
            c = m;
    if (c->type == 0) return -1;
    return kLandValueTint[cell.land_value >> 5];
}

// --- §5.5 selection rings / status markers -------------------------------
// The marker bank is furniture TYPE RECORD 33 (mk = map+0x940ptr + 532 =
// &typeRecords[33].details; the "8-byte player stride" of is
// its DetailItem array — closes the §13.2 open question statically; tree
// dump: -> asset_probe/marker_bank_type33.png).
void IsoView::set_selection(const std::vector<std::uint32_t>& ids) {
    selection_ = ids;
    std::sort(selection_.begin(), selection_.end());
    // Deselected units drop their pulse word (phase collapses to 0 = the
    // static ring, exactly the original's cleared bits 12..16).
    for (auto it = pulse_.begin(); it != pulse_.end();) {
        if (!std::binary_search(selection_.begin(), selection_.end(), it->first))
            it = pulse_.erase(it);
        else
            ++it;
    }
}

bool IsoView::is_selected(std::uint32_t id) const {
    return std::binary_search(selection_.begin(), selection_.end(), id);
}

// Exact 0x5C8F80 pulse arithmetic on the status word (phase bits 12..16,
// direction bit 17): up 1..5, one transient draw at 6, then back down to 1
// — parts 0,1,2,3,4,5,4,3,2,1,0,... The original stores the word in the
// entity's status dword and the DRAW pass advances it; the recode keeps the
// view-local twin keyed by entity id.
std::size_t IsoView::pulse_part(std::uint32_t id) const {
    std::uint32_t& st = pulse_[id];
    if ((st & 0x1F000u) == 0) st = 0x1000u;   // fresh selection: phase 1, dir down->up flip
    const std::uint32_t phase = st & 0x1F000u;
    const std::size_t part = (phase >> 12) - 1;   // 0..5
    if ((st & 0x20000u) != 0) {                   // direction: counting up
        if (phase >= 0x6000u)
            st = ((st & ~0x1F000u) | 0x5000u) & ~0x20000u;
        else
            st += 0x1000u;
    } else {                                      // counting down
        if (phase <= 0x1000u)
            st = ((st & ~0x1F000u) | 0x2000u) | 0x20000u;
        else
            st -= 0x1000u;
    }
    return part;
}

// Draw one marker part: type 33, details[didx].facings[0].parts[pidx] —
// all descriptor slices, alpha 0..m-1 (= the original's m-1..0 first-wins).
void IsoView::draw_marker(Framebuffer& fb, const Camera& cam, std::size_t didx,
                          std::size_t pidx, int ax, int ay) const {
    constexpr int kMarkerType = 33;
    if (!furniture_ || !furniture_->valid_type(kMarkerType)) return;
    const goc::assets::FurnitureType& rec = furniture_->type(kMarkerType);
    if (didx >= rec.details.size()) return;
    const goc::assets::FurnitureDetail& det = rec.details[didx];
    if (det.empty() || pidx >= det[0].parts.size()) return;
    for (std::uint16_t idx : det[0].parts[pidx])
        draw_prop_sprite(fb, cam, idx, ax, ay);
}

// Sprite blit placement (sub_5CBB00): the anchor is the bottom-centre of the
// wsel x ybase composite box; slice top-left = (X + xoff - (sel>>1), Y + yoff - ybase).
void IsoView::draw_prop_sprite(Framebuffer& fb, const Camera& cam, std::size_t sprite_idx,
                               int anchor_x, int anchor_y) const {
    if (!furniture_->valid_sprite(static_cast<int>(sprite_idx))) return;
    const goc::assets::FurnitureSprite& s = furniture_->sprite(sprite_idx);
    if (s.tile.w <= 0 || s.tile.h <= 0) return;
    const int sel = (s.wsel != 0) ? s.wsel : s.w;
    const int ix = anchor_x + s.xoff - (sel >> 1);
    const int iy = anchor_y + s.yoff - s.ybase;
    float fx, fy;
    cam.world_to_screen(static_cast<float>(ix), static_cast<float>(iy),
                        static_cast<float>(fb.w), static_cast<float>(fb.h), fx, fy);
    fb.blit_scaled(s.tile, fx, fy, cam.zoom());
}

// (item 1): the cut-away wedge, integer for integer as retail builds
// it. 0x5C5400 step 2 (L66-L100): halfW = viewW / 2, fNear = viewH *
// map[0x2538] / 100 (viewH / 2 when rebuildPick is 0), fFar = viewH *
// map[0x253C] / 100 + viewH; unflipped nY = scrollY + fNear + 48,
// c = (scrollX + halfW) / 2; flipped nY = scrollY - fNear - 144,
// c = (scrollX - halfW) / 2; the far point likewise; wedge = {c - fY,
// c + nY, c - nY, c + fY}. 0x5C2B20 adds the eighths (u_near + 3 u_far) >> 2,
// (u_far + u_34) >> 1 (sar). The apexes are thus the map points under the
// client points (viewW / 2, fNear) / (viewW / 2, fFar) (0x7381B0). The
// street hands the compose its OUTER window size (0x7074E0 -> 0x738490), so
// at 1024 x 768 fNear = 345 is counted from the client top (screen row 45,
// under the title bar and the strip). The old band counted 0.45 * fb.h from
// cam.y - fb.h / 2, a point 25 px above the client top's, so its chevron sat
// about 25 px above retail's (not 49: retail's + 48 is the same map-to-view
// step as the - 49 of the drawn frame, less the compose's scrollY - 1).
// The scroll is the one 0x737F20 centres the camera's map point with:
// X = wx + wy = cam.x, Y = (wy - wx) / 2 = cam.y + 49;
// unflipped scrollX = X - cw / 2, scrollY = Y - ch / 2 - 48; flipped
// scrollX = X + cw / 2, scrollY = ch / 2 + Y + 144 (cw, ch = vt+0x6C, the
// client less the strip). Recorded reductions: the recode's focus is a
// float, taken at its floor; the band does not scale with the recode's zoom
// (review4 R-02: a fixed map-space chevron at every zoom) and an unset
// window keeps the 600 px floor of the smallest 45 / 10 mode (CHOICE, R-02).
IsoView::CutWedge IsoView::cut_wedge(const Camera& cam, int fb_w, int fb_h) {
    constexpr int kNearPct = 45, kFarPct = 10;   // map+0x2538 / +0x253C, >= 800 px
    Camera::ComposeWindow win = cam.compose_window();
    if (win.view_w <= 0 || win.view_h <= 0) {
        // Unset: this frame as the full-screen street window at chrome scale
        // 1 (outer = the frame, client = 8 x 49 less: the 4 + 4 px side
        // frame, the 21 px title + 24 px strip + 4 px foot).
        win.view_w = fb_w;
        win.view_h = std::max(600, fb_h);
        win.client_w = win.view_w - 8;
        win.client_h = win.view_h - 49;
        win.band = true;
    }
    CutWedge w;
    w.flip = cam.flipped();
    w.band = win.band;
    const int X = static_cast<int>(std::floor(cam.x()));
    const int Y = static_cast<int>(std::floor(cam.y())) + kMapViewDrop;
    const int half_w = win.view_w / 2;
    const int f_near = win.band ? win.view_h * kNearPct / 100 : win.view_h / 2;
    const int f_far = win.view_h * kFarPct / 100 + win.view_h;
    int c = 0, ny = 0, fy = 0;
    if (!w.flip) {
        const int scroll_x = X - win.client_w / 2;
        const int scroll_y = Y - win.client_h / 2 - 48;
        ny = scroll_y + f_near + 48;
        fy = scroll_y + f_far + 48;
        c = (scroll_x + half_w) / 2;
    } else {
        const int scroll_x = X + win.client_w / 2;
        const int scroll_y = win.client_h / 2 + Y + 144;
        ny = scroll_y - f_near - 144;
        fy = scroll_y - f_far - 144;
        c = (scroll_x - half_w) / 2;
    }
    w.u_near = c - ny;
    w.v_near = c + ny;
    w.u_far = c - fy;
    w.v_far = c + fy;
    w.u_34 = (w.u_near + 3 * w.u_far) >> 2;
    w.v_34 = (w.v_near + 3 * w.v_far) >> 2;
    w.u_78 = (w.u_far + w.u_34) >> 1;
    w.v_78 = (w.v_far + w.v_34) >> 1;
    return w;
}

// 0x5C7430 L189-283, both arms, the cell's OWN coordinates in both modes
// (the flipped wedge was built negated; every comparison turns round).
int IsoView::cut_ring(const CutWedge& w, int fc, int fr) {
    const int bu = 96 * (fc - fc % 5) + 240;
    const int bv = 96 * (fr - fr % 5) + 240;
    if (!w.flip) {
        if (!w.band)   // L267-276: one V, no rings
            return (w.u_near > bu && w.v_near < bv) ? 0 : -1;
        if (!(w.u_near > bu || w.v_near < bv)) return -1;   // L242
        if (w.u_far >= bu || w.v_far <= bv) return -1;      // L244
        if (!(w.u_34 > bu || w.v_34 < bv)) return 0;        // L253
        return (w.u_78 > bu || w.v_78 < bv) ? 2 : 1;        // L256
    }
    if (!w.band)       // L224-233
        return (w.u_near < bu && w.v_near > bv) ? 0 : -1;
    if (!(w.u_near < bu || w.v_near > bv)) return -1;       // L199
    if (w.u_far <= bu || w.v_far >= bv) return -1;          // L201
    if (!(w.u_34 < bu || w.v_34 > bv)) return 0;            // L210
    return (w.u_78 < bu || w.v_78 > bv) ? 2 : 1;            // L213
}

// Cut-away keep (exact port of sub_5C7430 lines 189-397): a cell inside the
// wedge (cut_ring) keeps v16 = its ring of levels, feathered per 5x5
// sub-cell (edges keep 1 level, the diagonal interior gains +1/+2), then
// clamped to count-2, and the top drawn level swaps to the def interior
// template.
int IsoView::cut_levels(const goc::core::Cell& c, const CutWedge& wedge) const {
    if (c.levels.empty()) return -1;
    const bool flip = wedge.flip;
    // 0x5C7430 L285-290: no cut for a block+0x78 opt-out block, with the
    // master map+0x2534 off, or on a type-0 cell (vt+0x20 == 0: streets,
    // parks, empty ground) — makes the type gate explicit now that
    // single-level cells can cut.
    if (c.block_no_cut) return -1;                  // block byte +0x78 opt-out
    if (c.type == 0) return -1;
    // A SINGLE-level cell inside the band is not "draw all": the
    // count==1 arm of 0x5C7430 (after the *v162 > 1 test) swaps a CORE
    // sub-cell's level 0 to the ground stub +0x10 (def_tile_hi) — the
    // block-centre type-1 courtyards (template 307, a black light well
    // meant to sit between the walls) were drawn bare, the black squares
    // of Remove Buildings. Tram/rail cells (type 12 or byte +6 set, with a
    // non-zero keep) and the Railroad Terminal (type 8, sub-kind 10) keep
    // their own level 0.
    const auto single = [&](int ring, bool removed) {
        bool core = false;
        const int keep = cut_feather(c.fine_col % 5, c.fine_row % 5, flip,
                                     ring, core);
        const int k = (removed && core) ? 0 : keep;
        if (((c.type == 12 || c.ground_overlay != 0xFF) && k != 0) ||
            (c.type == 8 && c.civic_kind == 10))
            return -1;                              // drawn unchanged
        return core ? 1 : -1;                       // 1 = level 0 swapped
    };
    // Remove Buildings (map+0x984 == 0) skips the band test - the
    // cell is inside at ring 0 (0x5C7430 L189 / the else arm L279-283).
    if (buildings_removed_) {
        if (c.levels.size() == 1) return single(0, true);
        return cut_keep(c.fine_col % 5, c.fine_row % 5, flip, 0, true,
                        c.levels.size());
    }
    // The band test (retail's integer wedge, cut_wedge / cut_ring).
    const int ring = cut_ring(wedge, c.fine_col, c.fine_row);
    if (ring < 0) return -1;                        // outside the wedge
    if (c.levels.size() == 1) return single(ring, false);
    return cut_keep(c.fine_col % 5, c.fine_row % 5, flip, ring, false,
                    c.levels.size());
}

int IsoView::cut_keep(int sx, int sy, bool flip, int ring,
                      bool buildings_removed, std::size_t levels) {
    bool core = false;
    int v114 = cut_feather(sx, sy, flip, ring, core);
    // `if (!map+0x984 && core) keep = 0` (0x5C7430 L396-397).
    if (buildings_removed && core) v114 = 0;

    // Clamp so at least the ground remains and the swap index stays in range.
    const int max_keep = static_cast<int>(levels) - 2;
    if (v114 > max_keep) v114 = max_keep;
    if (v114 < 0) v114 = 0;
    return v114 + 1;                                // draw levels 0..v114 inclusive
}

int IsoView::cut_feather(int sx, int sy, bool flip, int ring, bool& core) {
    // 5x5 sub-position feathering on the cell's OWN col%5/row%5 (the
    // original keys the tables on the unmirrored coords): unflipped table
    // sub_5C7430 lines 342-392; flipped twin @0x5C77DA..0x5C7866 (mirror
    // across the block anti-diagonal). Border sub-cells always keep 1; the
    // diagonal interior gains +1/+2.
    int keep = ring;
    core = false;
    if (!flip) {
        if (sx == 1) {
            if (sy == 1) core = true;
            else if (sy == 2) { keep += 1; core = true; }
            else if (sy == 3) { keep += 2; core = true; }
        } else if (sx == 2) {
            if (sy == 1 || sy == 2) core = true;
            else if (sy == 3) { keep += 1; core = true; }
        } else if (sx == 3) {
            if (sy >= 1 && sy <= 3) core = true;
        }
    } else {
        if (sx == 1) {
            if (sy >= 1 && sy <= 3) core = true;
        } else if (sx == 2) {
            if (sy == 1) { keep += 1; core = true; }
            else if (sy == 2 || sy == 3) core = true;
        } else if (sx == 3) {
            if (sy == 1) { keep += 2; core = true; }
            else if (sy == 2) { keep += 1; core = true; }
            else if (sy == 3) core = true;
        }
    }
    return core ? keep : 1;
}

int IsoView::overlay_template(std::uint8_t byte6) {
    // map+0x828 railway LUT = locations.dat word table 3 (content-rel
    // +0x6C/+0x70), stored order [549, 550]; confirmed by a live read of the
    // running original (map+0x824 count=2, LUT=[549,550]) and by the byte6
    // spatial pattern: b6=0 sits on the type-9 pillar cells -> trestle half,
    // b6=1 on span cells and across street crossings -> plain deck half.
    // The previous {0:550, 1:549} swap
    // misplaced the trestles and broke the deck mid-street.
    switch (byte6) {
        case 0: return 549;  // railway viaduct half with trestle (LUT[0])
        case 1: return 550;  // railway viaduct plain span half (LUT[1])
        default: return -1;  // stock scenes only carry byte6 0/1
    }
}

void IsoView::draw_template(Framebuffer& fb, const Camera& cam, std::size_t tidx,
                            int a3, int a4, int lift, int view) const {
    if (view < 0 || view > 3) view = 0;
    const goc::assets::TemplateGrid& g0 = templates_[tidx].views[view];
    // Views 1..3 are authoring-optional; fall back to the normal view.
    const goc::assets::TemplateGrid& g =
        (g0.cols > 0) ? g0 : templates_[tidx].views[0];
    for (std::int32_t gc = 0; gc < g.cols; ++gc) {
        const int G = a3 + gc;
        const int even = (gc & 1) == 0 ? 1 : 0;   // v49
        const int v51 = (a3 & 1) ? 0 : even - 1;  // row bias on even diagonals
        const auto& col = g.grid[static_cast<std::size_t>(gc)];
        for (std::size_t gr = 0; gr < col.size(); ++gr) {
            const std::int32_t atlas = col[gr];
            if (atlas <= 0 || static_cast<std::size_t>(atlas) >= atlas_.size()) continue;
            const int row = a4 - (g.rows - even) - lift - v51 + static_cast<int>(gr);
            const int ix = kTileW * G;
            const int iy = kTileW * row - kHalfH * (G & 1);
            float fx, fy;
            cam.world_to_screen(static_cast<float>(ix), static_cast<float>(iy),
                                static_cast<float>(fb.w), static_cast<float>(fb.h),
                                fx, fy);
            fb.blit_scaled(atlas_[static_cast<std::size_t>(atlas)], fx, fy,
                           cam.zoom());
        }
    }
}

namespace {
// Distinct per-gang marker colours (index -1 = neutral grey).
Rgba gang_colour(int gang) {
    static const Rgba kC[] = {
        {230, 60, 60, 255}, {60, 120, 230, 255}, {70, 200, 90, 255},
        {230, 200, 60, 255}, {200, 90, 220, 255}, {90, 220, 220, 255}};
    if (gang < 0) return Rgba{200, 200, 200, 255};
    return kC[static_cast<std::size_t>(gang) % (sizeof(kC) / sizeof(kC[0]))];
}

void fill_marker(Framebuffer& fb, int cx, int cy, int r, Rgba c) {
    for (int y = -r; y <= r; ++y)
        for (int x = -r; x <= r; ++x) {
            const int px = cx + x, py = cy + y;
            if (px < 0 || px >= fb.w || py < 0 || py >= fb.h) continue;
            fb.px[static_cast<std::size_t>(py) * fb.w + px] = c;
        }
}
}  // namespace

// The retail standing-anchor kerb drop. Actor
// kinds 0x10..0x24 draw 3 px LOWER unless the position passes
// walk_IsQuadrantWalkable (0x5C8F80 @0x5C9342: `if (!T:0x4080DF(pos)) y += 3`;
// the thunk target is 0x606450 = `cell.GetType()==0 &&
// plane[shape][subX/48][subY/48]` — settling the (kerb) vs
// peoplesprites §4.1 (timer bob) dispute for the KERB reading). The test is
// world-position based (the raw pos header), so the flip view shares it.
int IsoView::kerb_drop(const goc::core::Entity& e) const {
    if (!quad_rows_) return 0;   // unwired (tests without movement): no drop
    const goc::core::Cell* c =
        grid_.at(static_cast<std::uint32_t>(e.fine_col),
                 static_cast<std::uint32_t>(e.fine_row));
    if (c && c->type == 0 && c->shape < 94) {
        const int q = 2 * (e.sub_x / 48) + (e.sub_y / 48);
        if ((quad_rows_[c->shape] >> q) & 1) return 0;   // raised pavement
    }
    return 3;
}

// Person anchor + layered paper-doll draw (sub_5C8F80 person branch,
//): anchor x = 32*a3 + subX + subY,
// y = 32*(a4-2) + ((subY-subX)>>1) + 53 - 16*(a3&1); sprite chain
// anim -> facing (clamp) -> frame (clamp) -> parts {word, layer} ->
// slot = typeRow[row][layer] -> desc = layerBase[layer][slot] + word.
// W20: the tag-4 selection/marker ellipse — the single shared
// shadow.spr descriptor (map+0x844, 29x16) drawn under STATIC kinds 0x10..0x24
// at the person anchor ("kind >= 16: tag-4 draws the
// selection-marker descriptor at map+0x844 instead"; anchor bias +0x35/-0x48 =
// the person default). wsel/ybase ride the fixed 128/96 people-box constants
// the bank ships. The once-disputed +3 is SETTLED
// as the kerb drop and both anchor sites carry it via kerb_drop().
void IsoView::draw_marker_shadow(Framebuffer& fb, const Camera& cam,
                                 const goc::core::Entity& e, bool flip) const {
    if (!shadow_ || shadow_->size() == 0) return;
    const goc::assets::Sprite& s = (*shadow_)[0];
    if (s.w <= 0 || s.h <= 0) return;
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const int fc = flip ? fw - 1 - e.fine_col : e.fine_col;
    const int fr = flip ? fh - 1 - e.fine_row : e.fine_row;
    const int esx = flip ? 96 - e.sub_x : e.sub_x;
    const int esy = flip ? 96 - e.sub_y : e.sub_y;
    const int a3 = 3 * (fc + fr);
    const int num = 3 * (fr - fc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    const int ax = 32 * a3 + esx + esy;
    const int ay = 32 * (a4 - 2) + ((esy - esx) >> 1) + (flip ? 56 : 53) -
                   16 * (a3 & 1) + kerb_drop(e);
    goc::assets::Tile t;
    t.w = s.w;
    t.h = s.h;
    t.pixels = s.pixels;
    float fx, fy;
    cam.world_to_screen(static_cast<float>(ax + s.hotspot_x - 64),
                        static_cast<float>(ay + s.hotspot_y - 96),
                        static_cast<float>(fb.w), static_cast<float>(fb.h), fx,
                        fy);
    fb.blit_scaled(t, fx, fy, cam.zoom());
}

bool IsoView::draw_person(Framebuffer& fb, const Camera& cam,
                          const goc::core::Entity& e, bool flip) const {
    if (!people_ || !people_->valid_row(e.sprite_row) || !people_->valid_anim(e.anim_id))
        return false;
    const goc::assets::PeopleAnim& anim = people_->anim(e.anim_id);
    if (anim.empty()) return false;
    // Flipped view: the opposite-facing row (retail obj+0x10, maintained as
    // (dir+8)&15 / (dir+4)&7 per the anim set's facing count — 0x5D7BE0).
    std::size_t facing = (e.facing < anim.size()) ? e.facing : 0;
    if (flip) facing = flip_facing(facing, anim.size());
    if (facing >= anim.size()) facing = 0;
    const goc::assets::PeopleFacing& fac = anim[facing];
    if (fac.frames.empty()) return false;
    const std::size_t frame = (e.frame < fac.frames.size()) ? e.frame : 0;
    const goc::assets::PeoplePart& part = fac.frames[frame];

    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const int fc = flip ? fw - 1 - e.fine_col : e.fine_col;
    const int fr = flip ? fh - 1 - e.fine_row : e.fine_row;
    const int esx = flip ? 96 - e.sub_x : e.sub_x;
    const int esy = flip ? 96 - e.sub_y : e.sub_y;
    const int a3 = 3 * (fc + fr);
    const int num = 3 * (fr - fc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    const int ax = 32 * a3 + esx + esy;
    // + the retail kerb drop (3 px lower off the raised pavement
    // quadrant — 0x5C8F80 @0x5C9342, test 0x606450).
    const int ay = 32 * (a4 - 2) + ((esy - esx) >> 1) + (flip ? 56 : 53) -
                   16 * (a3 & 1) + kerb_drop(e);

    // NOTE: no blob shadow HERE — the original's tag-4 shadow ellipse
    // (map+0x844) is only emitted for static building-family objects (the
    // W20 draw_marker_shadow pass-B entries); street-view persons draw with
    // no shadow (09_iso_composition §3/§12.6).

    // §5.5 overlay markers. The original draws them AFTER the sprites in its
    // first-wins pass (the doll wins overlaps), so alpha-over draws them
    // FIRST, in reverse pass order: incident or (else) the D[11] guard /
    // stand hand, ring, then the doll. Gang persons (kinds
    // 0x1A..0x1F = gang >= 0, never law tags): LOCAL gang units always ring
    // — static D[p] normally, the 6-phase pulse D[p+6] while selected;
    // rival units ring (static, their colour) while their visible-to-me
    // byte obj+92+localGang = Entity::seen_cooldown[local] is non-zero.
    // The escorted-arrest flag (status +0x84 bit 7 =
    // Entity::arrested) adds the D[10] incident marker (local units only,
    // as in the original). FBI persons (kinds 0x13/0x14 = section tags
    // 19/20) carry the unconditional D[4] marker.
    if (furniture_) {
        const bool law = e.raw_tag >= 17 && e.raw_tag <= 20;
        if (!law && e.gang >= 0 && e.gang <= 3) {
            const std::size_t p = static_cast<std::size_t>(e.gang);
            if (e.gang == local_gang_) {
                // The incident marker takes precedence over
                // the D[11] guard / stand hand (an else-if, @L1404-L1432).
                if (e.arrested)
                    draw_marker(fb, cam, 10, 0, ax, ay);
                else if (std::binary_search(guard_ids_.begin(),
                                            guard_ids_.end(), e.id))
                    draw_marker(fb, cam, 11, 0, ax, ay);
                if (is_selected(e.id))
                    draw_marker(fb, cam, p + 6, pulse_part(e.id), ax, ay);
                else
                    draw_marker(fb, cam, p, 0, ax, ay);
            } else if (seen_by_local(e)) {
                // 0x5C8F80 L1528 - a rival unit rings while its
                // visible-to-me byte +0x5C+local (Entity::seen_cooldown,
                // 166 when one of my men slots him, -1 per person tick;
                // the street look) is non-zero.
                draw_marker(fb, cam, p, 0, ax, ay);
            }
        }
        if (e.raw_tag == 19 || e.raw_tag == 20)
            draw_marker(fb, cam, 4, 0, ax, ay);
    }

    bool drew = false;
    int top_y = ay;   // highest drawn pixel (for the gang-id diamond)
    for (std::size_t i = 0; i < part.words.size(); ++i) {   // 0..m-1: last on top
        const std::uint8_t layer = part.layers[i];
        if (layer >= goc::assets::PeopleBank::kLayers) continue;
        const std::int8_t slot = people_->slot(e.sprite_row, layer);
        if (slot < 0) continue;
        const std::int32_t base = people_->layer_base(layer, static_cast<std::size_t>(slot));
        if (base < 0) continue;
        const std::size_t desc_idx = static_cast<std::size_t>(base) + part.words[i];
        if (desc_idx >= people_->sprite_count()) continue;
        const goc::assets::PeopleSprite& s = people_->sprite(desc_idx);
        if (s.tile.w <= 0 || s.tile.h <= 0) continue;
        const int sel = (s.wsel != 0) ? s.wsel : s.w;
        float fx, fy;
        cam.world_to_screen(static_cast<float>(ax + s.xoff - (sel >> 1)),
                            static_cast<float>(ay + s.yoff - s.ybase),
                            static_cast<float>(fb.w), static_cast<float>(fb.h), fx, fy);
        fb.blit_scaled(s.tile, fx, fy, cam.zoom());
        top_y = std::min(top_y, ay + s.yoff - s.ybase);
        drew = true;
    }
    // Gang-id diamond (6id.spr, person overlay drawer): 5 colours x 6 frames;
    // hovers just over the head, centred on the anchor column.
    if (drew && gang_flags_ && e.gang >= 0 && e.gang < 5) {
        const std::size_t fl = static_cast<std::size_t>(e.gang) * 6;
        if (fl < gang_flags_->size()) {
            const goc::assets::Sprite& d = (*gang_flags_)[fl];
            if (d.w > 0 && d.h > 0) {
                goc::assets::Tile t;
                t.w = d.w;
                t.h = d.h;
                t.pixels = d.pixels;
                float fx, fy;
                cam.world_to_screen(static_cast<float>(ax - d.w / 2),
                                    static_cast<float>(top_y - d.h - 2),
                                    static_cast<float>(fb.w),
                                    static_cast<float>(fb.h), fx, fy);
                fb.blit_scaled(t, fx, fy, cam.zoom());
            }
        }
    }
    return drew;
}

// Vehicle draw (sub_5C8F80 small-family kinds 8..13): the entity's word +0xC is
// a furniture type-record index; part selection matches the prop standing-part
// path. Anchor biases from sub_5C8F80 §5.1: kind 8 -> +0x34, 9 -> +0x32,
// 10 -> +0x38, 12/13 -> +0x2F; el-train cars (9/10) then get the -0x7B DECK
// LIFT that raises them onto the viaduct. The head (kind 9) adds
// its +0x54 bit 0 bob (Entity::bob, 0x52B8C0); the cars (0xA) take their own
// vt+0x38 from 0x52B940 while the train moves - that body is unread, so the
// cars carry no bob.
bool IsoView::draw_vehicle(Framebuffer& fb, const Camera& cam,
                           const goc::core::Entity& e, bool flip) const {
    if (!furniture_ || !furniture_->valid_type(e.sprite_row)) return false;
    const goc::assets::FurnitureType& rec = furniture_->type(e.sprite_row);
    if (e.detail >= rec.details.size()) return false;
    const goc::assets::FurnitureDetail& dd = rec.details[e.detail];
    if (dd.empty()) return false;
    // Flipped view: opposite facing for direction-row art (retail obj+0x10;
    // 8/16-row records only — the 2-row tram axes are direction-agnostic).
    std::size_t facing = (e.facing < dd.size()) ? e.facing : 0;
    if (flip) facing = flip_facing(facing, dd.size());
    if (facing >= dd.size()) facing = 0;
    if (e.frame >= dd[facing].parts.size()) return false;
    const std::vector<std::uint16_t>& part = dd[facing].parts[e.frame];
    if (part.empty()) return false;

    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const int fc = flip ? fw - 1 - e.fine_col : e.fine_col;
    const int fr = flip ? fh - 1 - e.fine_row : e.fine_row;
    const int esx = flip ? 96 - e.sub_x : e.sub_x;
    const int esy = flip ? 96 - e.sub_y : e.sub_y;
    const int a3 = 3 * (fc + fr);
    const int num = 3 * (fr - fc);
    const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
    // Flip biases = retail's negative variants + the (e6+2)-(e6-2) re-seat
    // (0x5C8F80 cases 8/9/0xA/0xC/0xD: -74 / -75 / -72 / -79 vs
    // +52 / +50 / +56 / +47; the el-train -123 deck lift is mode-shared).
    const int bias = (e.raw_tag == 8)    ? (flip ? 54 : 0x34)
                     : (e.raw_tag == 9)  ? (flip ? 53 : 0x32) - 0x7B + (e.bob & 1)
                     : (e.raw_tag == 10) ? (flip ? 56 : 0x38) - 0x7B
                                         : (flip ? 49 : 0x2F);
    const int ax = 32 * a3 + esx + esy;
    const int ay = 32 * (a4 - 2) + ((esy - esx) >> 1) + bias - 16 * (a3 & 1);

    // §5.5 vehicle ring (cars only — the original's cases 0xC/0xD walk the
    // passenger list for a gangster/boss occupant; the recode's occupant is
    // the bound driver). Corner brackets D[p+12] static / D[p+16] 6-phase
    // pulse; drawn before the chassis (= the original's after, first-wins).
    if (entities_ && e.raw_tag != 8 && e.raw_tag != 9 && e.raw_tag != 10 &&
        e.driver_index1 > 0 &&
        static_cast<std::size_t>(e.driver_index1) <= entities_->size()) {
        const goc::core::Entity& drv = entities_->all()[e.driver_index1 - 1];
        if (drv.gang >= 0 && drv.gang <= 3) {
            const std::size_t p = static_cast<std::size_t>(drv.gang);
            const bool sel = is_selected(e.id) || is_selected(drv.id);
            if (drv.gang == local_gang_) {
                if (sel)
                    draw_marker(fb, cam, p + 16, pulse_part(e.id), ax, ay);
                else
                    draw_marker(fb, cam, p + 12, 0, ax, ay);
            } else if (seen_by_local(drv)) {
                // 0x5C8F80 L1209 - a rival car rings while its
                // occupant's visible-to-me byte +0x5C+local is non-zero.
                draw_marker(fb, cam, p + 12, 0, ax, ay);
            }
        }
    }

    for (std::uint16_t idx : part) draw_prop_sprite(fb, cam, idx, ax, ay);
    // Aux overlays (spec §4: sub_5C8F80 vehicle kinds 8/9/10/13/14 draw
    // rec.aux[i].subs[facing].parts[phase] on top). 9d: a road
    // vehicle's phase is its part state (0x6153F0; drawn only while > 0,
    // pass 2 - retail inits every part to -1, so a closed part is
    // hidden). The rail kinds keep the anim-frame wrap (their phase writers
    // are unread).
    for (std::size_t ai = 0; ai < rec.aux.size(); ++ai) {
        const goc::assets::FurnitureAux& aux = rec.aux[ai];
        if (facing >= aux.subs.size()) continue;
        const goc::assets::FurnitureAuxSub& sub = aux.subs[facing];
        if (sub.parts.empty()) continue;
        std::size_t phase = e.frame % sub.parts.size();
        if (goc::core::aux_vehicle(e)) {
            const int ph = goc::core::aux_phase(e, ai);
            if (ph <= 0 || static_cast<std::size_t>(ph) >= sub.parts.size()) continue;
            phase = static_cast<std::size_t>(ph);
        }
        for (std::uint16_t idx : sub.parts[phase])
            draw_prop_sprite(fb, cam, idx, ax, ay);
    }
    return true;
}

void IsoView::render_entities(Framebuffer& fb, const Camera& cam,
                              const goc::core::EntityStore& entities) const {
    for (const goc::core::Entity& e : entities.all()) {
        // Site/marker objects (site posts, jail slots, depots): drawn by the
        // W20 static-marker pass inside render() when the banks are wired
        // (flat cells only — branch B pair-emit); this fallback
        // overlay never marks them.
        if (e.kind == goc::core::EntityKind::Prop) continue;
        // Persons/vehicles are drawn depth-interleaved inside render() when the
        // sprite banks and the entity store are wired up; skip them here.
        if (e.kind == goc::core::EntityKind::Person && people_ && entities_)
            continue;
        if (e.kind == goc::core::EntityKind::Vehicle && furniture_ && entities_)
            continue;
        // Centre of the cell's ground diamond (map_to_view; the old
        // anchor + (48, 16) sat off the diamond's SW edge).
        float vx, vy;
        IsoView::cell_centre_view(e.fine_col, e.fine_row, vx, vy);
        float fx, fy;
        cam.world_to_screen(vx, vy, static_cast<float>(fb.w),
                            static_cast<float>(fb.h), fx, fy);
        // Marker styling for kinds without sprites yet: buildings = big
        // gang-coloured square; vehicles/trains = white; police = blue.
        int r = 2;
        Rgba c = gang_colour(e.gang);
        if (e.kind == goc::core::EntityKind::Building) {
            r = 4;
        } else if (e.kind == goc::core::EntityKind::Vehicle) {
            r = 3;
            c = Rgba{240, 240, 240, 255};
        } else if (e.raw_tag >= 17 && e.raw_tag <= 20) {
            c = Rgba{40, 70, 200, 255};   // law enforcement
        } else if (e.gang < 0) {
            c = Rgba{150, 150, 150, 255}; // ambient civilian
        }
        fill_marker(fb, static_cast<int>(fx), static_cast<int>(fy), r, c);
    }
}

// Facade-aware click pick (moved from app.cpp so the refinement runs in the
// RENDER frame; the app's original lambda probed normal-frame candidates
// against a normal-frame iso point, which breaks under the flipped view).
// Behaviour in normal mode is the exact port of the app lambda: base pick =
// screen_to_cell; then probe up to 8 diagonals in front (higher render-frame
// d), two columns (si 0/-1), built cells only (painted span >= 7 rows), and
// alpha-test the candidate's drawn tiles at the click point; the front-most
// opaque hit wins.
bool IsoView::pick_cell(float screen_x, float screen_y, const Framebuffer& fb,
                        const Camera& cam, int& fine_col, int& fine_row) const {
    if (!screen_to_cell(screen_x, screen_y, fb, cam, fine_col, fine_row))
        return false;
    const bool flip = cam.flipped();
    const int fw = static_cast<int>(grid_.fine_width());
    const int fh = static_cast<int>(grid_.fine_height());
    const Camera rcam = render_cam(cam);
    // Click point in RENDER-frame iso pixels (the frame the tiles drew in).
    const float z = rcam.zoom() == 0.0f ? 1.0f : rcam.zoom();
    const int ix = static_cast<int>(
        std::floor((screen_x - fb.w * 0.5f) / z + rcam.x()));
    const int iy = static_cast<int>(
        std::floor((screen_y - fb.h * 0.5f - rcam.centre_dy()) / z + rcam.y()));
    const int view_sel = flip ? 1 : 0;

    // Painted vertical span of a stack in 32px rows above the anchor;
    // flat ground templates span 5-6 rows, built stacks 7+.
    const auto stack_span = [&](const goc::core::Cell& c) -> int {
        int span = 0;
        for (std::size_t l = 0; l < c.levels.size(); ++l) {
            const int tidx = c.levels[l];
            if (!templates_.valid(tidx)) continue;
            const goc::assets::TemplateGrid& g0 =
                templates_[static_cast<std::size_t>(tidx)].views[view_sel];
            const int rows =
                g0.cols > 0
                    ? g0.rows
                    : templates_[static_cast<std::size_t>(tidx)].views[0].rows;
            const int lift = l < c.level_lifts.size() ? c.level_lifts[l] : 0;
            span = std::max(span, lift + rows);
        }
        return span;
    };
    // Does the cell's tile stack paint an opaque pixel at render-frame
    // (ix,iy)? Mirrors draw_template's placement math for the mode view.
    const auto stack_covers = [&](const goc::core::Cell& c, int rfc,
                                  int rfr) -> bool {
        const int a3 = 3 * (rfc + rfr);
        const int num = 3 * (rfr - rfc);
        const int a4 = (num >= 0) ? (num + 1) / 2 : num / 2;
        const int gc = (ix >= 0 ? ix / 32 : (ix - 31) / 32) - a3;
        if (gc < 0) return false;
        for (std::size_t l = 0; l < c.levels.size(); ++l) {
            const int tidx = c.levels[l];
            if (!templates_.valid(tidx)) continue;
            const goc::assets::TemplateGrid& gv =
                templates_[static_cast<std::size_t>(tidx)].views[view_sel];
            const goc::assets::TemplateGrid& g =
                gv.cols > 0 ? gv
                            : templates_[static_cast<std::size_t>(tidx)].views[0];
            if (g.cols <= 0 || gc >= g.cols) continue;
            const auto& col = g.grid[static_cast<std::size_t>(gc)];
            const int G = a3 + gc;
            const int even = (gc & 1) == 0 ? 1 : 0;
            const int v51 = (a3 & 1) ? 0 : even - 1;
            const int lift =
                l < c.level_lifts.size() ? static_cast<int>(c.level_lifts[l]) : 0;
            const int ty_base = iy + 16 * (G & 1);
            const int row_f = ty_base >= 0 ? ty_base / 32 : (ty_base - 31) / 32;
            const int gr = row_f - (a4 - (g.rows - even) - lift - v51);
            if (gr < 0 || gr >= static_cast<int>(col.size())) continue;
            const std::int32_t atlas_idx = col[static_cast<std::size_t>(gr)];
            if (atlas_idx <= 0 ||
                static_cast<std::size_t>(atlas_idx) >= atlas_.size())
                continue;
            const goc::assets::Tile& t = atlas_[static_cast<std::size_t>(atlas_idx)];
            const int tx = ix - 32 * G;
            const int ty = ty_base - 32 * row_f;
            if (tx < 0 || tx >= t.w || ty < 0 || ty >= t.h) continue;
            if (t.pixels[static_cast<std::size_t>(ty) * t.w + tx].a != 0)
                return true;
        }
        return false;
    };

    // Candidate walk in RENDER-frame diagonals (the draw order's "in front"
    // = higher render-frame d), converted back to grid indices per probe.
    const int rc0 = flip ? fw - 1 - fine_col : fine_col;
    const int rr0 = flip ? fh - 1 - fine_row : fine_row;
    const int s0 = rc0 + rr0, d0 = rr0 - rc0;
    for (int j = 8; j >= 1; --j) {          // front-most candidate wins
        const int d = d0 + j;
        for (int si = 0; si >= -1; --si) {  // draw order: higher s on top
            const int s = s0 + si;
            if (((s + d) & 1) != 0) continue;   // diamond lattice parity
            const int rcc = (s - d) / 2, rrr = (s + d) / 2;
            const int cc = flip ? fw - 1 - rcc : rcc;
            const int rr = flip ? fh - 1 - rrr : rrr;
            if (cc < 0 || rr < 0 || cc >= fw || rr >= fh) continue;
            const goc::core::Cell* cand =
                grid_.at(static_cast<std::uint32_t>(cc),
                         static_cast<std::uint32_t>(rr));
            if (cand == nullptr) continue;
            if (stack_span(*cand) < 7) continue;   // built cells only
            if (!stack_covers(*cand, rcc, rrr)) continue;
            fine_col = cc;
            fine_row = rr;
            return true;
        }
    }
    return true;
}

bool IsoView::screen_to_cell(float screen_x, float screen_y, const Framebuffer& fb,
                             const Camera& cam, int& fine_col, int& fine_row) const {
    float wx = 0.0f, wy = 0.0f;
    screen_to_map(screen_x, screen_y, fb, cam, wx, wy);
    // floor, NOT truncation (spec §2.3): this is the recode's building /
    // ground pick (pick_cell, the inspect press), where retail picks through
    // the compose's owner grid (0x403F08), not the map point, so the strip
    // off the top / left edge stays off-map here. The map-point
    // users that truncate as retail does take screen_to_fine.
    const int fc = static_cast<int>(std::floor(wx / 96.0f));
    const int fr = static_cast<int>(std::floor(wy / 96.0f));
    if (fc < 0 || fr < 0 || fc >= static_cast<int>(grid_.fine_width()) ||
        fr >= static_cast<int>(grid_.fine_height())) {
        return false;
    }
    fine_col = fc;
    fine_row = fr;
    return true;
}

void IsoView::screen_to_map(float screen_x, float screen_y, const Framebuffer& fb,
                            const Camera& cam, float& wx, float& wy) const {
    // Invert world_to_screen, then retail's map-to-view transform (0x7381B0,
    // view_to_map). The old inverse measured from the convention
    // point cell_to_iso + (48, 16), 48 px left of and 65 px below the
    // diamond's centre, and returned the cell one column over. Flipped view:
    // world_to_screen negates the offset (the
    // 180-degree rotation about the focus), so the inverse subtracts — the
    // result is a NORMAL-frame map point (retail's converter twin: 0x7381B0
    // screen->world subtracts the offsets and biases -144 in flip mode).
    const float z = cam.zoom() == 0.0f ? 1.0f : cam.zoom();
    const float dxs = (screen_x - fb.w * 0.5f) / z;
    const float dys = (screen_y - fb.h * 0.5f - cam.centre_dy()) / z;
    const float ix = cam.flipped() ? cam.x() - dxs : cam.x() + dxs;
    const float iy = cam.flipped() ? cam.y() - dys : cam.y() + dys;
    view_to_map(ix, iy, wx, wy);
}

void IsoView::screen_to_fine(float screen_x, float screen_y, const Framebuffer& fb,
                             const Camera& cam, int& fine_col, int& fine_row) const {
    // The cell = map px / 96 with C's truncating divide, as retail's
    // pointer-cell users do (0x708470 L82-83, 0x7074E0 L72-74, 0x709380
    // L874-875 after 0x7381B0). A pointer up to one cell off the
    // top / left map edge (map px -95..-1) is the edge cell, as in retail
    // (it was floored off the map); -96 and beyond are off it.
    float wx = 0.0f, wy = 0.0f;
    screen_to_map(screen_x, screen_y, fb, cam, wx, wy);
    fine_col = static_cast<int>(wx / 96.0f);
    fine_row = static_cast<int>(wy / 96.0f);
}

}  // namespace goc::present
