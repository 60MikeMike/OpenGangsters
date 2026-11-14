#include "game/spr_font.h"

#include <algorithm>
#include <climits>
#include <cmath>

namespace goc::game {

using goc::assets::Rgba;
using goc::assets::Sprite;

namespace {
inline bool is_whole(float s) {
    return s == static_cast<float>(static_cast<int>(s));
}

// Letterform repair table (R12, QA round-2 menus P1-1). The shipped
// Interface\800 Font.spr draws 'V' (7x11) and 'v' (5x6) with parallel stems
// that converge only in the bottom two rows — a 1:1-only design: the moment
// the glyph is resampled the two-row taper averages away and the letters
// read 'U'/'u' (type_vtag ladder, "UL4 REIMAGINED"). The repair
// keeps the box, metrics and ink colour, and redraws the strokes with the
// full-height taper of the 640-set letterform. Each entry carries the exact
// degenerate ink mask as a guard: a bank whose pixels differ (modded font,
// future asset fix) is left untouched.
//
// P3- extends the table with a METRIC repair: entries may re-seat the
// glyph's hotspot_y (pixels unchanged), guarded on the authored value so a
// fixed bank is never double-shifted.
constexpr int kKeepHot = INT_MIN;
struct GlyphRepair {
    unsigned char ch;
    int w, h;
    const char* degenerate;  // '#' = ink, '.' = clear; w*h chars, row-major
    const char* repaired;
    int req_hy = kKeepHot;   // guard: authored hotspot_y must equal this
    int rep_hy = kKeepHot;   // override hotspot_y (kKeepHot = unchanged)
};
constexpr GlyphRepair kLetterformRepairs[] = {
    {'V', 7, 11,
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     "##...##"
     ".##.##."
     "..###..",
     "##...##"
     "##...##"
     ".#...#."
     ".#...#."
     ".##.##."
     ".##.##."
     "..#.#.."
     "..#.#.."
     "..###.."
     "..###.."
     "...#..."},
    {'v', 5, 6,
     "##.##"
     "##.##"
     "##.##"
     "##.##"
     "##.#."
     ".##..",
     "##.##"
     "##.##"
     ".#.#."
     ".#.#."
     ".###."
     "..#.."},
    // P3- (visual audit): the 800 bank's '.' is authored ONE ROW BELOW
    // the letter baseline — letters bottom at hotY+h-1 = 15, period 2x2 at
    // hotY 15 → rows 15..16 (the 640 set seats it flush: rows 10..11 vs
    // letter bottoms 11). Invisible at the bank's native 1:1, but the
    // fractional box filter smears the sub-baseline row into a comma-like
    // tail at twin scales ("V1,4 REIMAGINED" at page scales 1.6/2.5).
    // Re-seat the hotspot to baseline-flush; ink mask unchanged.
    {'.', 2, 2,
     "##"
     "##",
     "##"
     "##",
     /*req_hy=*/15, /*rep_hy=*/14},
};
}  // namespace

std::optional<SprFont> SprFont::from_bank(goc::assets::SpriteBank bank) {
    if (bank.size() < 128) return std::nullopt;   // fonts are 256-frame banks
    SprFont f;
    f.line_height_ = 0;
    for (const Sprite& s : bank.frames())
        f.line_height_ = std::max(f.line_height_, s.h + s.hotspot_y);
    if (f.line_height_ <= 0) return std::nullopt;
    f.bank_ = std::move(bank);
    return f;
}

void SprFont::set_hires_twin(SprFont twin) {
    if (twin.line_height_ <= 0 || line_height_ <= 0) return;
    hires_ratio_ = static_cast<float>(twin.line_height_) /
                   static_cast<float>(line_height_);
    if (hires_ratio_ <= 1.0f) { hires_ratio_ = 1.0f; return; }
    hires_ = std::make_unique<SprFont>(std::move(twin));
    hires_->apply_letterform_repairs();
}

void SprFont::apply_letterform_repairs() {
    for (const GlyphRepair& r : kLetterformRepairs) {
        if (r.ch >= bank_.size()) continue;
        const Sprite& g = bank_[r.ch];
        if (g.w != r.w || g.h != r.h) continue;
        // Metric-repair guard (P3): only the authored seating.
        if (r.req_hy != kKeepHot && g.hotspot_y != r.req_hy) continue;
        // Signature guard: the current ink mask must be exactly the known
        // degenerate one, and the glyph must be single-colour ink.
        Rgba ink{0, 0, 0, 0};
        bool match = true;
        for (int i = 0; match && i < r.w * r.h; ++i) {
            const bool on = g.pixels[static_cast<std::size_t>(i)].a != 0;
            if (on != (r.degenerate[i] == '#')) match = false;
            if (on && ink.a == 0) ink = g.pixels[static_cast<std::size_t>(i)];
        }
        if (!match || ink.a == 0) continue;
        Sprite fixed = g;
        for (int i = 0; i < r.w * r.h; ++i)
            fixed.pixels[static_cast<std::size_t>(i)] =
                (r.repaired[i] == '#') ? ink : Rgba{0, 0, 0, 0};
        if (r.rep_hy != kKeepHot) fixed.hotspot_y = r.rep_hy;
        overrides_.emplace_back(r.ch, std::move(fixed));
    }
}

const Sprite& SprFont::glyph(unsigned char c) const {
    for (const auto& [ch, s] : overrides_)
        if (ch == c) return s;
    return bank_[c];
}

int SprFont::text_width(const std::string& text, int scale) const {
    int w = 0;
    for (unsigned char c : text) {
        if (c == ' ' || c >= bank_.size()) { w += 4 + spacing_; continue; }
        const Sprite& g = glyph(c);
        w += (g.w > 0 ? g.w : 4) + spacing_;   // advance = width + this[9]
    }
    return w * scale;
}

int SprFont::text_width(const std::string& text, float scale) const {
    // Twin-substituted draws measure with the twin's metrics so pen/centre
    // math matches what draw() renders (same delegation condition).
    if (hires_ && !is_whole(scale) && scale >= hires_ratio_)
        return hires_->text_width(text, scale / hires_ratio_);
    return static_cast<int>(text_width(text, 1) * scale + 0.5f);
}

int SprFont::draw(goc::present::Framebuffer& fb, int x, int y, const std::string& text,
                  Rgba tint, int scale) const {
    int pen = x;
    for (unsigned char c : text) {
        if (c == ' ' || c >= bank_.size()) { pen += (4 + spacing_) * scale; continue; }
        const Sprite& g = glyph(c);
        if (g.w <= 0 || g.h <= 0) { pen += (4 + spacing_) * scale; continue; }
        const int top = y + g.hotspot_y * scale;
        for (int gy = 0; gy < g.h; ++gy) {
            for (int gx = 0; gx < g.w; ++gx) {
                const Rgba src = g.pixels[static_cast<std::size_t>(gy) * g.w + gx];
                if (src.a == 0) continue;
                const Rgba out = (tint.a != 0) ? Rgba{tint.r, tint.g, tint.b, 255} : src;
                for (int sy = 0; sy < scale; ++sy) {
                    const int py = top + gy * scale + sy;
                    if (py < 0 || py >= fb.h) continue;
                    for (int sx = 0; sx < scale; ++sx) {
                        const int px = pen + gx * scale + sx;
                        if (px < 0 || px >= fb.w) continue;
                        fb.px[static_cast<std::size_t>(py) * fb.w + px] = out;
                    }
                }
            }
        }
        pen += (g.w + spacing_) * scale;
    }
    return pen;
}

// Coverage-blend one glyph at a fractional scale: every destination pixel
// box-filters the source cell it covers (partial edge cells weighted), then
// alpha-blends the tint (or the area-averaged native colour) over the
// framebuffer by that coverage. Kills the uneven stroke-doubling the old
// nearest-neighbour path produced at menu scales like 1.25x.
//
// Destination box (QA round-3): the box is the glyph's TRUE fractional
// span [dxf, dxf+w*s) rounded half-open, so it never extends more than half
// a pixel past the span on any side. The previous floor(origin) +
// round(w*s) box could start ~1 px early AND overshoot the right edge, and
// its edge pixels were normalized against in-glyph weight only (partial
// edge rows/cols inked FULL) - together that ate the 1-px inter-glyph gap:
// at page scales ~1.11-1.15 the version tag's period fused into the '1'
// and "V1.4" read "V14" (2,413 adjacent-glyph fusions
// across a 1.005..1.60 x 8-phase charset sweep).
// Edge pixels now weight against the full pixel footprint (out-of-glyph
// area counts as transparent), and small solid glyphs (1-2 px features:
// '.', quotes, the 'i' dot family) keep >=1 legible ink pixel at any
// scale >= 0.5 via a coverage floor on the box's centre pixel.
void SprFont::blend_glyph(goc::present::Framebuffer& fb, const Sprite& g,
                          float dxf, float dyf, float scale, Rgba tint) const {
    const int px0 = static_cast<int>(std::floor(dxf + 0.5f));
    const int py0 = static_cast<int>(std::floor(dyf + 0.5f));
    const int px1 = std::max(
        px0 + 1, static_cast<int>(std::floor(dxf + g.w * scale + 0.5f)));
    const int py1 = std::max(
        py0 + 1, static_cast<int>(std::floor(dyf + g.h * scale + 0.5f)));
    const float inv = 1.0f / scale;
    const bool small_glyph = std::min(g.w, g.h) <= 2;
    const int cpx = px0 + (px1 - 1 - px0) / 2;   // centre pixel (floor gate)
    const int cpy = py0 + (py1 - 1 - py0) / 2;
    for (int py = py0; py < py1; ++py) {
        if (py < 0 || py >= fb.h) continue;
        // Footprint of this dest pixel in source space; the in-glyph clamp
        // below only limits the CELL walk - the weights keep the full span
        // so partial edge pixels blend partially instead of inking full.
        const float fy0 = (py - dyf) * inv, fy1 = (py + 1 - dyf) * inv;
        const float sy0 = std::max(0.0f, fy0);
        const float sy1 = std::min(static_cast<float>(g.h), fy1);
        if (sy1 <= sy0) continue;
        const int ky0 = static_cast<int>(sy0);
        const int ky1 = std::min(g.h - 1, static_cast<int>(std::ceil(sy1)) - 1);
        for (int px = px0; px < px1; ++px) {
            if (px < 0 || px >= fb.w) continue;
            const float fx0 = (px - dxf) * inv, fx1 = (px + 1 - dxf) * inv;
            const float sx0 = std::max(0.0f, fx0);
            const float sx1 = std::min(static_cast<float>(g.w), fx1);
            if (sx1 <= sx0) continue;
            const int kx0 = static_cast<int>(sx0);
            const int kx1 =
                std::min(g.w - 1, static_cast<int>(std::ceil(sx1)) - 1);
            const float total = (fy1 - fy0) * (fx1 - fx0);
            float opaque = 0.0f;
            float cr = 0.0f, cg = 0.0f, cb = 0.0f;
            for (int ky = ky0; ky <= ky1; ++ky) {
                const float wy = std::min(sy1, static_cast<float>(ky + 1)) -
                                 std::max(sy0, static_cast<float>(ky));
                if (wy <= 0.0f) continue;
                for (int kx = kx0; kx <= kx1; ++kx) {
                    const float wx =
                        std::min(sx1, static_cast<float>(kx + 1)) -
                        std::max(sx0, static_cast<float>(kx));
                    if (wx <= 0.0f) continue;
                    const float w = wx * wy;
                    const Rgba s =
                        g.pixels[static_cast<std::size_t>(ky) * g.w + kx];
                    if (s.a == 0) continue;
                    opaque += w;
                    cr += w * s.r;
                    cg += w * s.g;
                    cb += w * s.b;
                }
            }
            if (opaque <= 0.0f || total <= 0.0f) continue;
            float cov = std::min(1.0f, opaque / total);
            if (small_glyph && px == cpx && py == cpy)
                cov = std::max(cov, 0.85f);   // Sub-pixel dot floor
            float sr, sg2, sb;
            if (tint.a != 0) {
                sr = tint.r; sg2 = tint.g; sb = tint.b;
            } else {
                sr = cr / opaque; sg2 = cg / opaque; sb = cb / opaque;
            }
            Rgba& d = fb.px[static_cast<std::size_t>(py) * fb.w + px];
            d.r = static_cast<std::uint8_t>(d.r + (sr - d.r) * cov + 0.5f);
            d.g = static_cast<std::uint8_t>(d.g + (sg2 - d.g) * cov + 0.5f);
            d.b = static_cast<std::uint8_t>(d.b + (sb - d.b) * cov + 0.5f);
            d.a = 255;
        }
    }
}

// Fractional scale: anti-aliased coverage blend; the pen advances in
// unscaled units and is rounded per glyph so spacing stays consistent with
// text_width at any scale. At or above the twin's native ratio a loaded
// hi-res twin substitutes (the original's own 640->800 font ladder) at a
// compensated scale >= 1.0: drawing the twin BELOW its native size put its
// 1px features (the '1'/'.' gap, stroke tapers) under the sampling floor and
// merged/rounded them (QA R12 "UL4"); sub-ratio fractional scales keep the
// base bank's correct letterforms instead.
int SprFont::draw(goc::present::Framebuffer& fb, int x, int y, const std::string& text,
                  Rgba tint, float scale) const {
    if (is_whole(scale))
        return draw(fb, x, y, text, tint, std::max(1, static_cast<int>(scale)));
    if (hires_ && scale >= hires_ratio_)
        return hires_->draw(fb, x, y, text, tint, scale / hires_ratio_);
    int pen = 0;   // unscaled
    for (unsigned char c : text) {
        if (c == ' ' || c >= bank_.size()) { pen += 4 + spacing_; continue; }
        const Sprite& g = glyph(c);
        if (g.w <= 0 || g.h <= 0) { pen += 4 + spacing_; continue; }
        blend_glyph(fb, g, x + pen * scale, y + g.hotspot_y * scale, scale,
                    tint);
        pen += g.w + spacing_;
    }
    return x + static_cast<int>(pen * scale + 0.5f);
}

void SprFont::draw_centred(goc::present::Framebuffer& fb, int cx, int y,
                           const std::string& text, Rgba tint, int scale) const {
    draw(fb, cx - text_width(text, scale) / 2, y, text, tint, scale);
}

void SprFont::draw_centred(goc::present::Framebuffer& fb, int cx, int y,
                           const std::string& text, Rgba tint, float scale) const {
    draw(fb, cx - text_width(text, scale) / 2, y, text, tint, scale);
}


// / (c): the Font.spr byte of each code point. Both
// Font.spr banks carry 256 frames laid out as Windows-1252, and retail's
// text is 8-bit ANSI (the A-API file names arrive converted, the
// unmappable characters as the default char '?'). The recode's names are
// UTF-8 / wide, so a file-derived label maps here: U+0020-007E and
// U+00A0-00FF as-is, the 27 cp1252 specials to their 0x80-0x9F bytes,
// anything else (and malformed UTF-8) to '?'.
std::string utf8_to_font_bytes(std::string_view s) {
    struct Special {
        char32_t u;
        unsigned b;
    };
    static constexpr Special kSpecial[27] = {
        {0x20AC, 0x80}, {0x201A, 0x82}, {0x0192, 0x83}, {0x201E, 0x84},
        {0x2026, 0x85}, {0x2020, 0x86}, {0x2021, 0x87}, {0x02C6, 0x88},
        {0x2030, 0x89}, {0x0160, 0x8A}, {0x2039, 0x8B}, {0x0152, 0x8C},
        {0x017D, 0x8E}, {0x2018, 0x91}, {0x2019, 0x92}, {0x201C, 0x93},
        {0x201D, 0x94}, {0x2022, 0x95}, {0x2013, 0x96}, {0x2014, 0x97},
        {0x02DC, 0x98}, {0x2122, 0x99}, {0x0161, 0x9A}, {0x203A, 0x9B},
        {0x0153, 0x9C}, {0x017E, 0x9E}, {0x0178, 0x9F}};
    std::string out;
    out.reserve(s.size());
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c0 = static_cast<unsigned char>(s[i]);
        char32_t cp = 0;
        std::size_t n = 0;
        if (c0 < 0x80) { cp = c0; n = 1; }
        else if ((c0 & 0xE0) == 0xC0) { cp = c0 & 0x1F; n = 2; }
        else if ((c0 & 0xF0) == 0xE0) { cp = c0 & 0x0F; n = 3; }
        else if ((c0 & 0xF8) == 0xF0) { cp = c0 & 0x07; n = 4; }
        bool ok = n > 0 && i + n <= s.size();
        for (std::size_t k = 1; ok && k < n; ++k) {
            const auto ck = static_cast<unsigned char>(s[i + k]);
            if ((ck & 0xC0) != 0x80) ok = false;
            else cp = (cp << 6) | (ck & 0x3F);
        }
        if (!ok) {   // malformed: one '?' per bad lead byte
            out += '?';
            ++i;
            continue;
        }
        i += n;
        if ((cp >= 0x20 && cp <= 0x7E) || (cp >= 0xA0 && cp <= 0xFF)) {
            out += static_cast<char>(static_cast<unsigned char>(cp));
            continue;
        }
        char mapped = '?';
        for (const Special& sp : kSpecial)
            if (sp.u == cp) { mapped = static_cast<char>(sp.b); break; }
        out += mapped;
    }
    return out;
}

std::string to_font_bytes(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return utf8_to_font_bytes(
        std::string_view(reinterpret_cast<const char*>(u.data()), u.size()));
}
}  // namespace goc::game
