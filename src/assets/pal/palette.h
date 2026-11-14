// JASC-PAL palette loader. Graphics\game.pal is a text palette:
//   line 0 "JASC-PAL", line 1 "0100", line 2 count (256), then count "r g b" lines.
// Index 0 is treated as transparent for sprites/tiles (engine convention).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace goc::assets {

struct Rgba {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;
};

class Palette {
public:
    static std::optional<Palette> load_jasc(const std::string& path);
    static std::optional<Palette> parse_jasc(const std::vector<std::uint8_t>& bytes);
    // Build from raw entries (e.g. a BMP's embedded palette; menu .spr banks
    // are re-palettized against the active page BMP).
    static Palette from_entries(const std::array<Rgba, 256>& entries,
                                bool index0_transparent = true) {
        Palette p;
        p.entries_ = entries;
        p.entries_[0].a = index0_transparent ? 0 : p.entries_[0].a;
        for (std::size_t i = 1; i < p.entries_.size(); ++i) p.entries_[i].a = 255;
        return p;
    }

    // 256 entries; entry 0 has a=0 (transparent), the rest a=255.
    const std::array<Rgba, 256>& entries() const { return entries_; }
    Rgba operator[](std::uint8_t i) const { return entries_[i]; }
    // Runtime palette repaint (the engine rewrites DDraw entries, e.g. the
    // gang-colour suit band). Index 0 stays transparent.
    void set(std::size_t i, Rgba c) {
        if (i == 0 || i >= entries_.size()) return;
        c.a = 255;
        entries_[i] = c;
    }

private:
    std::array<Rgba, 256> entries_{};
};

}  // namespace goc::assets
