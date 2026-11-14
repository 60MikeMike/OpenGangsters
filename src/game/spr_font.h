// Original .spr font rendering (§fonts, CText
// 0x6A2770): a 256-frame sprite bank indexed by the RAW byte; glyph drawn at
// penY + hotY; advance = width + 1; space = 4px when the glyph is empty;
// line height = max(h + hotY). The 0x02 colour escape recolours non-zero
// pixels — exposed here as an optional tint.
#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "assets/spr/spr.h"
#include "present/views/iso_view.h"

namespace goc::game {

class SprFont {
public:
    // Takes ownership of a decoded 256-frame bank; returns nullopt if not a font.
    static std::optional<SprFont> from_bank(goc::assets::SpriteBank bank);

    // Optional HI-RES twin bank (the original's own resolution ladder:
    // Interface\640\Font.spr at 640, the LARGER Interface\800\Font.spr at
    // 800/1024). Fractional draws at or above the
    // twin's native ratio substitute the twin at a compensated scale so the
    // rendered size stays that of the base font while the glyph master is
    // the crisper large bank. Below the ratio the twin would render UNDER
    // its native size, where its 1px features (glyph gaps, stroke tapers)
    // drop below the sampling floor and letters misread (QA R12 "UL4") —
    // those scales keep the base bank. Installing the twin also applies
    // apply_letterform_repairs() to it.
    void set_hires_twin(SprFont twin);

    // R12 (QA round-2 menus P1-1): the shipped Interface\800 bank authors
    // 'V'/'v' with near-parallel stems converging only in the last two rows;
    // 1:1 (the only regime the original drew that bank in) they scrape by,
    // but any resample averages the taper away and they read as 'U'/'u'
    // ("UL4 REIMAGINED", "Enable Usync"). This repairs the two letterforms
    // in-memory as draw-time overrides (same box/metrics, proper full-height
    // taper), matched by exact ink signature so modified fonts are left
    // untouched. Public so the raw 800 bank (outcome banner) gets the same
    // repair the twin does.
    void apply_letterform_repairs();

    // (1): the CText inter-glyph spacing this[9] (+0x24): a glyph
    // advances width + spacing (0x6A2F60 / 0x6A29A0). The default fonts
    // keep 1; mgmt_load_newspaper_fonts 0x5FEDF0 sets 0 on the three SP
    // newspaper fonts (sub_40297D(0) after each load). The recode's space
    // advance follows as 4 + spacing (5 for the default fonts as before).
    void set_spacing(int s) { spacing_ = s; }
    int spacing() const { return spacing_; }

    int line_height(int scale = 1) const { return line_height_ * scale; }
    int text_width(const std::string& text, int scale = 1) const;

    // Fractional-scale variants: area-coverage sampled (anti-aliased) —
    // the nearest-neighbour path made fractional menu scales look lumpy
    // (uneven stroke doubling). Whole scales keep the exact integer path.
    int line_height(float scale) const {
        return static_cast<int>(line_height_ * scale + 0.5f);
    }
    int text_width(const std::string& text, float scale) const;

    // Draws with top-left pen at (x, y). tint.a != 0 => recolour non-clear
    // pixels to tint (the 0x02 escape behavior); tint.a == 0 => native colours.
    // Returns the advanced pen x.
    int draw(goc::present::Framebuffer& fb, int x, int y, const std::string& text,
             goc::assets::Rgba tint = {0, 0, 0, 0}, int scale = 1) const;
    int draw(goc::present::Framebuffer& fb, int x, int y, const std::string& text,
             goc::assets::Rgba tint, float scale) const;

    void draw_centred(goc::present::Framebuffer& fb, int cx, int y,
                      const std::string& text, goc::assets::Rgba tint = {0, 0, 0, 0},
                      int scale = 1) const;
    void draw_centred(goc::present::Framebuffer& fb, int cx, int y,
                      const std::string& text, goc::assets::Rgba tint,
                      float scale) const;

private:
    // Coverage-blend one glyph at a fractional scale (box filter over the
    // source cell; alpha-blended tint or area-averaged native colour).
    void blend_glyph(goc::present::Framebuffer& fb, const goc::assets::Sprite& g,
                     float dx, float dy, float scale,
                     goc::assets::Rgba tint) const;

    // Glyph for a raw byte: letterform-repair override if present, else the
    // bank frame (frame index == raw byte, CText 0x6A2F60 — no remap).
    const goc::assets::Sprite& glyph(unsigned char c) const;

    goc::assets::SpriteBank bank_;
    int line_height_ = 0;
    int spacing_ = 1;                  // CText this[9]
    std::unique_ptr<SprFont> hires_;   // optional larger twin (see above)
    float hires_ratio_ = 1.0f;         // twin line-height / base line-height
    // Repaired letterforms (apply_letterform_repairs), keyed by char byte.
    std::vector<std::pair<unsigned char, goc::assets::Sprite>> overrides_;
};

// ((c)): the Font.spr byte string of a UTF-8 text /
// a file path. Both Font.spr banks are 256 frames laid out as
// Windows-1252 and retail text is 8-bit ANSI (its A-API file names arrive
// with unmappable characters as the default char '?'), so: U+0020-007E and
// U+00A0-00FF as-is, the 27 cp1252 specials to their 0x80-0x9F bytes,
// everything else (controls, other scripts, malformed UTF-8) -> '?'. For
// LABELS only — the real path stays the key that opens the file.
std::string utf8_to_font_bytes(std::string_view utf8);
std::string to_font_bytes(const std::filesystem::path& p);

}  // namespace goc::game
