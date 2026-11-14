// .tyl tile-bank decoder. Headerless banks of fixed-size 8bpp tiles (validated
// against the real files by):
//   maptiles.tyl / EcoOverlay.tyl : 80 x (32x32)      (81920 B)
//   mediumroofs.tyl               : 178 x (20x20)     (71200 B)
//   locations.tyl                 : 3103 x {1024B 32x32 px, u16 id, u16 field2}
// Decodes to RGBA using a Palette (index 0 transparent).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"

namespace goc::assets {

struct Tile {
    int w = 0;
    int h = 0;
    std::vector<Rgba> pixels;  // row-major, w*h
    std::uint16_t id = 0;      // locations.tyl only
    std::uint16_t field2 = 0;  // locations.tyl only
};

class TileBank {
public:
    // Decode a headerless fixed-dim bank (maptiles/EcoOverlay/mediumroofs/borders).
    static std::optional<TileBank> load_fixed(const std::string& path, int tw, int th,
                                               const Palette& pal);
    static TileBank decode_fixed(const std::vector<std::uint8_t>& data, int tw, int th,
                                 const Palette& pal);

    // Decode locations.tyl: 1028-byte records (32x32 px + u16 id + u16 field2).
    static std::optional<TileBank> load_locations(const std::string& path, const Palette& pal);

    std::size_t size() const { return tiles_.size(); }
    const Tile& operator[](std::size_t i) const { return tiles_[i]; }
    const std::vector<Tile>& tiles() const { return tiles_; }

private:
    std::vector<Tile> tiles_;
};

}  // namespace goc::assets
