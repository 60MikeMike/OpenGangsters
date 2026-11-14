// SprFont twin-path tests (R12, QA round-2 menus P1-1 "UL4 REIMAGINED").
//
// Covers the three halves of the fix:
//   1. structural glyph-index integrity of BOTH shipped font banks (frame
//      index == raw byte; a shifted table breaks the per-class baseline
//      fingerprints immediately),
//   2. the twin substitution gate: the 800-set twin must never render BELOW
//      its native size (that regime merged "1." into 'L'); sub-ratio
//      fractional scales draw the base bank,
//   3. the 'V'/'v' letterform repair: the shipped 800 bank's parallel-stem
//      glyphs must taper after repair and stay distinguishable from 'U'/'u'.
// Plus full-charset contact dumps through both paths for visual review.
// Skips cleanly when the game install is absent (same policy as
// test_assets.cpp).
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/spr/spr.h"
#include "game/spr_font.h"
#include "test_framework.h"
#include "util/png.h"

namespace fs = std::filesystem;
using goc::assets::Rgba;
using goc::game::SprFont;

namespace {

fs::path gfx() { return fs::path(GOC_GAME_ROOT) / "Graphics"; }

std::optional<goc::assets::SpriteBank> load_bank(const fs::path& rel) {
    std::error_code ec;
    const fs::path pal_p = gfx() / "game.pal";
    const fs::path spr_p = gfx() / rel;
    if (!fs::exists(pal_p, ec) || !fs::exists(spr_p, ec)) return std::nullopt;
    auto pal = goc::assets::Palette::load_jasc(pal_p.string());
    if (!pal) return std::nullopt;
    return goc::assets::SpriteBank::load(spr_p.string(), *pal);
}

std::optional<SprFont> load_font(const fs::path& rel) {
    auto b = load_bank(rel);
    if (!b) return std::nullopt;
    return SprFont::from_bank(std::move(*b));
}

goc::present::Framebuffer make_fb(int w, int h) {
    goc::present::Framebuffer fb;
    fb.w = w;
    fb.h = h;
    fb.px.assign(static_cast<std::size_t>(w) * h, Rgba{10, 12, 18, 255});
    return fb;
}

int diff_pixels(const goc::present::Framebuffer& a,
                const goc::present::Framebuffer& b) {
    int n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g ||
            a.px[i].b != b.px[i].b)
            ++n;
    return n;
}

// Ink span (first..last lit column) of a framebuffer row; -1 if empty.
int row_span(const goc::present::Framebuffer& fb, int y) {
    int first = -1, last = -1;
    for (int x = 0; x < fb.w; ++x) {
        const Rgba& p = fb.px[static_cast<std::size_t>(y) * fb.w + x];
        if (p.r > 60 || p.g > 60 || p.b > 60) {
            if (first < 0) first = x;
            last = x;
        }
    }
    return first < 0 ? -1 : last - first + 1;
}

void dump_png(const goc::present::Framebuffer& fb, const char* name) {
    std::vector<std::uint8_t> rgba;
    rgba.reserve(fb.px.size() * 4);
    for (const auto& p : fb.px) {
        rgba.push_back(p.r);
        rgba.push_back(p.g);
        rgba.push_back(p.b);
        rgba.push_back(255);
    }
    const fs::path out = fs::path("scripts") / "asset_probe" / "audit";
    std::error_code ec;
    fs::create_directories(out, ec);
    const std::string path = (out / name).string();
    EXPECT(goc::util::write_png_rgba(path, fb.w, fb.h, rgba));
    std::printf("  wrote %s\n", path.c_str());
}

const char* kCharset1 = "ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789";
const char* kCharset2 = "abcdefghijklmnopqrstuvwxyz .,:;!?'\"()-/";
const char* kVtag = "V1.4 REIMAGINED";

}  // namespace

// 1. Structural glyph-index fingerprints of both banks. Baseline classes:
// caps/digits sit exactly ON the baseline (h+hotY == 12 base / 16 twin),
// x-height lowercase likewise, descenders reach below. A shifted/rebased
// glyph table (the suspected R12 cause) cannot satisfy these per-byte.
GOC_TEST(sprfont_banks_glyph_index_structural) {
    auto b640 = load_bank(fs::path("Interface") / "640" / "Font.spr");
    auto b800 = load_bank(fs::path("Interface") / "800" / "Font.spr");
    if (!b640 || !b800) { std::printf("  [skip] no install\n"); return; }
    EXPECT_EQ(b640->size(), 256u);
    EXPECT_EQ(b800->size(), 256u);

    const auto check_bank = [](const goc::assets::SpriteBank& b, int baseline,
                               const char* tag) {
        int bad = 0;
        const auto base_of = [&](unsigned char c) {
            return (*(&b))[c].h + (*(&b))[c].hotspot_y;
        };
        for (const char* p = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"; *p; ++p)
            if (base_of(static_cast<unsigned char>(*p)) != baseline) ++bad;
        for (const char* p = "acemnorsuvwxz"; *p; ++p)
            if (base_of(static_cast<unsigned char>(*p)) != baseline) ++bad;
        for (const char* p = "bdfhklt"; *p; ++p)
            if (base_of(static_cast<unsigned char>(*p)) != baseline) ++bad;
        for (const char* p = "gpqy"; *p; ++p)
            if (base_of(static_cast<unsigned char>(*p)) <= baseline) ++bad;
        for (const char* p = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"; *p; ++p) {
            const goc::assets::Sprite& g = b[static_cast<unsigned char>(*p)];
            bool ink = false;
            for (const Rgba& px : g.pixels)
                if (px.a != 0) { ink = true; break; }
            if (!ink || g.w < 1 || g.w > 12) ++bad;
        }
        if (bad) std::printf("  %s: %d glyph-class violations\n", tag, bad);
        EXPECT_EQ(bad, 0);
    };
    check_bank(*b640, 12, "640");   // LH 15, caps 9+3
    check_bank(*b800, 16, "800");   // LH 21, caps 11+5
}

// 2. Twin gate: fractional scales below the twin ratio (21/15 = 1.4) draw
// the BASE bank (identical output to a twin-less font); at/above the ratio
// the twin substitutes. Measurement must follow the same delegation.
GOC_TEST(sprfont_twin_gate_never_downscales_twin) {
    auto base = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto twin = load_font(fs::path("Interface") / "800" / "Font.spr");
    auto plain = load_font(fs::path("Interface") / "640" / "Font.spr");
    if (!base || !twin || !plain) { std::printf("  [skip] no install\n"); return; }
    base->set_hires_twin(std::move(*twin));

    const Rgba white{255, 255, 255, 255};
    for (float s : {1.15f, 1.2f, 1.3f, 1.39f}) {
        auto fa = make_fb(220, 40);
        auto fb2 = make_fb(220, 40);
        base->draw(fa, 4, 4, kVtag, white, s);
        plain->draw(fb2, 4, 4, kVtag, white, s);
        EXPECT_EQ(diff_pixels(fa, fb2), 0);   // twin must NOT engage
        EXPECT_EQ(base->text_width(kVtag, s), plain->text_width(kVtag, s));
    }
    for (float s : {1.4f, 1.5f, 2.2f}) {
        auto fa = make_fb(280, 60);
        auto fb2 = make_fb(280, 60);
        base->draw(fa, 4, 4, kVtag, white, s);
        plain->draw(fb2, 4, 4, kVtag, white, s);
        EXPECT(diff_pixels(fa, fb2) > 0);     // twin engaged
    }
}

// 3. Letterform repair: the twin-path 'V' must taper (narrower ink near the
// bottom than at the top) and must differ from 'U' by a solid margin. The
// shipped degenerate glyph fails both (parallel stems until the last rows).
GOC_TEST(sprfont_twin_v_letterform_taper) {
    auto base = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto twin = load_font(fs::path("Interface") / "800" / "Font.spr");
    if (!base || !twin) { std::printf("  [skip] no install\n"); return; }
    base->set_hires_twin(std::move(*twin));

    const Rgba white{255, 255, 255, 255};
    // Exactly the ratio: twin renders 1:1 (native 21px line) — pure glyph.
    auto fv = make_fb(24, 26);
    base->draw(fv, 2, 2, "V", white, 1.4f);
    // Caps occupy rows hotY*1.0=5..15 (+2 offset): probe 20% and 80% height.
    const int y_top = 2 + 5 + 2, y_low = 2 + 5 + 9;
    const int span_top = row_span(fv, y_top), span_low = row_span(fv, y_low);
    std::printf("  twin 'V' span top=%d low=%d\n", span_top, span_low);
    EXPECT(span_top >= 5);
    EXPECT(span_low >= 1);
    EXPECT(span_low < span_top);   // full-height taper (degenerate glyph: ==)

    auto fu = make_fb(24, 26);
    base->draw(fu, 2, 2, "U", white, 1.4f);
    EXPECT(diff_pixels(fv, fu) >= 10);   // V clearly distinct from U

    // Lowercase 'v' likewise at default-window scale 1.5.
    auto fv2 = make_fb(24, 26);
    auto fu2 = make_fb(24, 26);
    base->draw(fv2, 2, 2, "v", white, 1.5f);
    base->draw(fu2, 2, 2, "u", white, 1.5f);
    EXPECT(diff_pixels(fv2, fu2) >= 6);
}

// 4. (QA round 3): the version tag's period must stay a SEPARATE glyph
// at every fractional page scale — the old blend destination box
// (floor(origin) + round(w*s), edge pixels normalized against in-glyph
// weight only) let neighbouring boxes touch, and "V1.4" fused into "V14" at
// window heights ~535-551 (s ~1.11-1.15). Sweep a dense scale ladder across
// the whole sub-twin band and assert "1.4" always renders as THREE
// column-separated ink groups (stem, dot, four) with the dot's ink at the
// baseline. The twin path (s >= 1.4 -> twin at s/1.4) gets the same sweep.
GOC_TEST(sprfont_nf1_dot_separation_all_scales) {
    auto base = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto twin = load_font(fs::path("Interface") / "800" / "Font.spr");
    if (!base || !twin) { std::printf("  [skip] no install\n"); return; }
    base->set_hires_twin(std::move(*twin));

    const Rgba white{255, 255, 255, 255};
    const auto column_groups = [](const goc::present::Framebuffer& f,
                                  int* dot_top_rows) {
        // Ink columns -> count of contiguous runs; also record whether the
        // MIDDLE run has ink in the cap-height rows (a dot must not).
        std::vector<std::pair<int, int>> runs;   // [first,last] columns
        int run_start = -1;
        for (int x = 0; x < f.w; ++x) {
            bool ink = false;
            for (int y = 0; y < f.h; ++y) {
                const Rgba& p = f.px[static_cast<std::size_t>(y) * f.w + x];
                if (p.r > 110 && p.g > 110 && p.b > 110) { ink = true; break; }
            }
            if (ink && run_start < 0) run_start = x;
            if (!ink && run_start >= 0) {
                runs.emplace_back(run_start, x - 1);
                run_start = -1;
            }
        }
        if (run_start >= 0) runs.emplace_back(run_start, f.w - 1);
        if (dot_top_rows) {
            *dot_top_rows = 0;
            if (runs.size() == 3) {
                for (int y = 0; y < f.h / 2; ++y)
                    for (int x = runs[1].first; x <= runs[1].second; ++x) {
                        const Rgba& p =
                            f.px[static_cast<std::size_t>(y) * f.w + x];
                        if (p.r > 110 && p.g > 110 && p.b > 110)
                            ++*dot_top_rows;
                    }
            }
        }
        return static_cast<int>(runs.size());
    };

    int bad = 0;
    // Sub-twin band: 1.005..1.395 (plus the QA repro heights); twin band:
    // 1.405..2.795 exercises the same box math through the substituted twin.
    std::vector<float> ladder;
    for (int i = 1; i < 80; ++i) ladder.push_back(1.0f + 0.005f * i);
    ladder.push_back(535.0f / 480.0f);
    ladder.push_back(541.0f / 480.0f);
    ladder.push_back(545.0f / 480.0f);
    ladder.push_back(551.0f / 480.0f);
    for (int i = 1; i < 56; ++i) ladder.push_back(1.4f + 0.025f * i);
    for (float s : ladder) {
        if (s == static_cast<float>(static_cast<int>(s))) continue;
        auto f = make_fb(static_cast<int>(20 * s) + 12,
                         static_cast<int>(16 * s) + 8);
        base->draw(f, 3, 3, "1.4", white, s);
        int dot_top = 0;
        const int groups = column_groups(f, &dot_top);
        if (groups != 3 || dot_top != 0) {
            ++bad;
            if (bad <= 5)
                std::printf("  s=%.4f: groups=%d dot_top_rows=%d\n",
                            static_cast<double>(s), groups, dot_top);
        }
    }
    std::printf("  swept %zu fractional scales\n", ladder.size());
    EXPECT_EQ(bad, 0);
}

// 5. P3- (visual audit): the 800 bank's '.' is authored one row BELOW
// the letter baseline (rows 15..16 vs letter bottoms 15); the fractional
// box filter smears that sub-baseline row into a comma-like tail at twin
// scales ("V1,4" at 1.6/2.5). The metric repair re-seats the override at
// hotY 14 — the dot's ink must never extend below the '4' baseline ink at
// any twin scale, and the 640 bank (authored flush, hotY 10) must be left
// untouched by the guard.
GOC_TEST(sprfont_period_baseline_seat) {
    auto base = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto twin = load_font(fs::path("Interface") / "800" / "Font.spr");
    if (!base || !twin) { std::printf("  [skip] no install\n"); return; }
    base->set_hires_twin(std::move(*twin));

    const Rgba white{255, 255, 255, 255};
    const auto ink_bottom = [](const goc::present::Framebuffer& f, int x0,
                               int x1) {
        int bottom = -1;
        for (int y = 0; y < f.h; ++y)
            for (int x = x0; x <= x1 && x < f.w; ++x) {
                const Rgba& p = f.px[static_cast<std::size_t>(y) * f.w + x];
                if (p.r > 110 && p.g > 110 && p.b > 110) bottom = y;
            }
        return bottom;
    };
    // The audit's two failing page scales + the twin threshold.
    for (float s : {1.4f, 1.6f, 2.5f}) {
        auto f = make_fb(static_cast<int>(20 * s) + 14,
                         static_cast<int>(18 * s) + 10);
        base->draw(f, 3, 3, "1.4", white, s);
        // Column runs: stem / dot / four (the separation pin).
        std::vector<std::pair<int, int>> runs;
        int run_start = -1;
        for (int x = 0; x < f.w; ++x) {
            bool ink = false;
            for (int y = 0; y < f.h; ++y) {
                const Rgba& p = f.px[static_cast<std::size_t>(y) * f.w + x];
                if (p.r > 110 && p.g > 110 && p.b > 110) { ink = true; break; }
            }
            if (ink && run_start < 0) run_start = x;
            if (!ink && run_start >= 0) {
                runs.emplace_back(run_start, x - 1);
                run_start = -1;
            }
        }
        if (run_start >= 0) runs.emplace_back(run_start, f.w - 1);
        EXPECT_EQ(static_cast<int>(runs.size()), 3);
        if (runs.size() != 3) continue;
        const int dot_bottom = ink_bottom(f, runs[1].first, runs[1].second);
        const int four_bottom = ink_bottom(f, runs[2].first, runs[2].second);
        std::printf("  s=%.2f dot_bottom=%d four_bottom=%d\n",
                    static_cast<double>(s), dot_bottom, four_bottom);
        EXPECT(dot_bottom >= 0 && four_bottom >= 0);
        EXPECT(dot_bottom <= four_bottom);   // no tail below the baseline
    }
    // Guard: the 640 bank's flush period (hotY 10) takes no repair.
    auto p640a = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto p640b = load_font(fs::path("Interface") / "640" / "Font.spr");
    if (p640a && p640b) {
        p640b->apply_letterform_repairs();
        auto fa = make_fb(16, 20), fb2 = make_fb(16, 20);
        p640a->draw(fa, 2, 2, ".", white, 1);
        p640b->draw(fb2, 2, 2, ".", white, 1);
        EXPECT_EQ(diff_pixels(fa, fb2), 0);
    }
    // And the repaired 800 bank seats the period ON the baseline at 1:1.
    auto p800 = load_font(fs::path("Interface") / "800" / "Font.spr");
    if (p800) {
        p800->apply_letterform_repairs();
        auto f8 = make_fb(30, 30);
        p800->draw(f8, 2, 2, "L.", white, 1);
        // 'L' bottom row = baseline (hotY 5 + h 11 - 1); '.' must not
        // extend below it.
        const int all_bottom = ink_bottom(f8, 0, f8.w - 1);
        EXPECT_EQ(all_bottom, 2 + 5 + 11 - 1);
    }
}

// 6. Full-charset contact dumps through both paths at the QA ladder scales
// (visual review artifacts; the draw calls double as no-crash coverage).
GOC_TEST(sprfont_charset_dumps_both_paths) {
    auto base = load_font(fs::path("Interface") / "640" / "Font.spr");
    auto twin = load_font(fs::path("Interface") / "800" / "Font.spr");
    auto plain = load_font(fs::path("Interface") / "640" / "Font.spr");
    if (!base || !twin || !plain) { std::printf("  [skip] no install\n"); return; }
    base->set_hires_twin(std::move(*twin));

    const Rgba white{255, 255, 255, 255};
    // 1.1146/1.1354/1.1479 = the band heights 535/545/551 over 480.
    const float scales[] = {1.0f,    1.1146f, 1.1354f, 1.1479f,
                            1.2f,    1.5f,    2.0f,    2.2f};
    auto fb = make_fb(720, 900);
    int y = 4;
    for (float s : scales) {
        char hdr[32];
        std::snprintf(hdr, sizeof hdr, "x%.2f", static_cast<double>(s));
        base->draw(fb, 4, y, hdr, Rgba{255, 220, 120, 255}, 1);
        y += base->line_height(1) + 2;
        base->draw(fb, 4, y, kVtag, white, s);
        y += base->line_height(s) + 2;
        base->draw(fb, 4, y, kCharset1, white, s);
        y += base->line_height(s) + 2;
        base->draw(fb, 4, y, kCharset2, white, s);
        y += base->line_height(s) + 6;
    }
    dump_png(fb, "sprfont_charset_twinpath.png");

    auto fb2 = make_fb(720, 900);
    y = 4;
    for (float s : scales) {
        char hdr[32];
        std::snprintf(hdr, sizeof hdr, "x%.2f", static_cast<double>(s));
        plain->draw(fb2, 4, y, hdr, Rgba{255, 220, 120, 255}, 1);
        y += plain->line_height(1) + 2;
        plain->draw(fb2, 4, y, kVtag, white, s);
        y += plain->line_height(s) + 2;
        plain->draw(fb2, 4, y, kCharset1, white, s);
        y += plain->line_height(s) + 2;
        plain->draw(fb2, 4, y, kCharset2, white, s);
        y += plain->line_height(s) + 6;
    }
    dump_png(fb2, "sprfont_charset_basepath.png");

    // Banner-font repair (menu_font path): 'V' at integer scale changes
    // after apply_letterform_repairs, 'U' does not.
    auto banner = load_font(fs::path("Interface") / "800" / "Font.spr");
    auto banner2 = load_font(fs::path("Interface") / "800" / "Font.spr");
    if (banner && banner2) {
        banner2->apply_letterform_repairs();
        auto bv1 = make_fb(20, 26), bv2 = make_fb(20, 26);
        banner->draw(bv1, 2, 2, "V", white, 1);
        banner2->draw(bv2, 2, 2, "V", white, 1);
        EXPECT(diff_pixels(bv1, bv2) > 0);
        auto bu1 = make_fb(20, 26), bu2 = make_fb(20, 26);
        banner->draw(bu1, 2, 2, "U", white, 1);
        banner2->draw(bu2, 2, 2, "U", white, 1);
        EXPECT_EQ(diff_pixels(bu1, bu2), 0);
    }
}

// ((c)): the cp1252 Font.spr byte mapper — ASCII and
// Latin-1 pass through, the 27 cp1252 specials land on 0x80-0x9F, any
// other code point / malformed UTF-8 becomes '?'.
GOC_TEST(sprfont_utf8_to_font_bytes_ui5c) {
    using goc::game::utf8_to_font_bytes;
    EXPECT(utf8_to_font_bytes("Save 1") == "Save 1");
    EXPECT(utf8_to_font_bytes("Caf\xC3\xA9") == "Caf\xE9");          // é
    EXPECT(utf8_to_font_bytes("\xE2\x82\xAC") == "\x80");            // €
    EXPECT(utf8_to_font_bytes("\xC5\x92") == "\x8C");                // Œ
    EXPECT(utf8_to_font_bytes("\xC5\xB8") == "\x9F");                // Ÿ
    EXPECT(utf8_to_font_bytes("\xE2\x80\x94") == "\x97");            // —
    EXPECT(utf8_to_font_bytes("\xD0\x9C\xD0\xB8\xD1\x80") == "???"); // Мир
    EXPECT(utf8_to_font_bytes("\xE6\xBC\xA2") == "?");               // 漢
    EXPECT(utf8_to_font_bytes("\xF0\x9F\x98\x80") == "?");           // emoji
    EXPECT(utf8_to_font_bytes("a\xFFz") == "a?z");                   // malformed
    EXPECT(utf8_to_font_bytes("\x01") == "?");                       // control
    EXPECT(goc::game::to_font_bytes(std::filesystem::path(L"\u00c9t\u00e9 \u0416")) ==
           "\xC9t\xE9 ?");
}