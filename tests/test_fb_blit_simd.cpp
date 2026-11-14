// UX8-02 pin: the SSE2 alpha-over kernel in Framebuffer::blit produces
// byte-identical frames to the scalar predicate it replaced.
//
// The kernel's contract (iso_view.cpp): per pixel, `src.a == 0 ? keep dst
// : copy src`, applied over the RA3-01 per-tile clip window. The vector
// path selects on (src & 0xFF000000) == 0 four pixels at a stride and
// stores the kept destination value back where the scalar loop skipped
// the write — the RESULT bytes must be identical for every pixel, at
// every clip phase (including the < 4-pixel scalar tail and negative /
// overhanging destinations).
//
// Pure-layer test: synthetic tiles, no assets, no display.
#include <cstdint>
#include <vector>

#include "assets/tyl/tyl.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace {

using goc::assets::Rgba;
using goc::assets::Tile;
using goc::present::Framebuffer;

// Deterministic LCG (MSVC-style) so the pin never flakes.
std::uint32_t lcg(std::uint32_t& s) {
    s = s * 214013u + 2531011u;
    return (s >> 16) & 0x7FFF;
}

Tile make_tile(int w, int h, std::uint32_t& seed, int alpha_period) {
    Tile t;
    t.w = w;
    t.h = h;
    t.pixels.resize(static_cast<std::size_t>(w) * h);
    for (auto& p : t.pixels) {
        p.r = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        p.g = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        p.b = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        // Mix transparent (a=0) and opaque pixels; alpha_period 1 = all
        // transparent, 0 = all opaque.
        p.a = (alpha_period > 0 &&
               static_cast<int>(lcg(seed) % alpha_period) == 0)
                  ? 0
                  : 255;
    }
    return t;
}

Framebuffer make_fb(int w, int h, std::uint32_t& seed) {
    Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.resize(static_cast<std::size_t>(w) * h);
    for (auto& p : fb.px) {
        p.r = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        p.g = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        p.b = static_cast<std::uint8_t>(lcg(seed) & 0xFF);
        p.a = 255;
    }
    return fb;
}

// The pre-UX8-02 scalar loop, kept verbatim as the reference oracle.
void blit_reference(Framebuffer& fb, const Tile& t, int dx, int dy) {
    const int y0 = dy < 0 ? -dy : 0;
    const int y1 = t.h < fb.h - dy ? t.h : fb.h - dy;
    const int x0 = dx < 0 ? -dx : 0;
    const int x1 = t.w < fb.w - dx ? t.w : fb.w - dx;
    for (int y = y0; y < y1; ++y) {
        const Rgba* srow = t.pixels.data() + static_cast<std::size_t>(y) * t.w;
        Rgba* drow = fb.px.data() + static_cast<std::size_t>(dy + y) * fb.w;
        for (int x = x0; x < x1; ++x) {
            const Rgba& s = srow[x];
            if (s.a == 0) continue;
            drow[dx + x] = s;
        }
    }
}

bool frames_equal(const Framebuffer& a, const Framebuffer& b) {
    if (a.w != b.w || a.h != b.h || a.px.size() != b.px.size()) return false;
    for (std::size_t i = 0; i < a.px.size(); ++i) {
        const Rgba& p = a.px[i];
        const Rgba& q = b.px[i];
        if (p.r != q.r || p.g != q.g || p.b != q.b || p.a != q.a)
            return false;
    }
    return true;
}

}  // namespace

GOC_TEST(fb_blit_simd_matches_scalar_reference) {
    std::uint32_t seed = 20260718u;
    // Tile widths sweep the vector/tail split (1..37 covers 0..3 tail
    // phases at several strides); alpha periods sweep all-opaque,
    // mixed-sparse, mixed-dense and all-transparent tiles.
    const int widths[] = {1, 2, 3, 4, 5, 7, 8, 15, 16, 17, 31, 32, 37};
    const int alphas[] = {0, 1, 2, 7};
    // Destinations sweep interior placements, all four clip edges, fully
    // off-screen tiles and the unaligned x phases the kernel starts at.
    const int dests[][2] = {{0, 0},   {5, 3},   {-9, -7}, {50, 40},
                            {61, 2},  {2, 55},  {-40, 10}, {10, -33},
                            {70, 70}, {-64, -64}, {1, 1},  {3, 0}};
    int mismatches = 0;
    for (int w : widths) {
        for (int alpha : alphas) {
            Tile t = make_tile(w, 33, seed, alpha);
            for (const auto& d : dests) {
                std::uint32_t fb_seed = seed;
                Framebuffer got = make_fb(64, 64, fb_seed);
                fb_seed = seed;
                Framebuffer want = make_fb(64, 64, fb_seed);
                got.blit(t, d[0], d[1]);
                blit_reference(want, t, d[0], d[1]);
                if (!frames_equal(got, want)) ++mismatches;
            }
        }
    }
    EXPECT_EQ(mismatches, 0);

    // Row-stripe tile (the worst branch-predictor case for the old loop:
    // alternating opaque/transparent runs) across every x phase.
    Tile stripes;
    stripes.w = 24;
    stripes.h = 8;
    stripes.pixels.resize(static_cast<std::size_t>(stripes.w) * stripes.h);
    for (int y = 0; y < stripes.h; ++y)
        for (int x = 0; x < stripes.w; ++x) {
            Rgba& p = stripes.pixels[static_cast<std::size_t>(y) * stripes.w + x];
            p.r = static_cast<std::uint8_t>(x * 10);
            p.g = static_cast<std::uint8_t>(y * 30);
            p.b = 200;
            p.a = ((x / 3) % 2 == 0) ? 255 : 0;
        }
    int stripe_mismatches = 0;
    for (int phase = 0; phase < 8; ++phase) {
        std::uint32_t fb_seed = 77u + static_cast<std::uint32_t>(phase);
        std::uint32_t fb_seed2 = fb_seed;
        Framebuffer got = make_fb(40, 24, fb_seed);
        Framebuffer want = make_fb(40, 24, fb_seed2);
        got.blit(stripes, phase - 4, 5);
        blit_reference(want, stripes, phase - 4, 5);
        if (!frames_equal(got, want)) ++stripe_mismatches;
    }
    EXPECT_EQ(stripe_mismatches, 0);
}
