// 8bpp palettized BMP loader (CBMP 0x4C2190
// rejects non-256-colour images). Returns the image AND its embedded palette —
// menu .spr banks are re-palettized against the active page BMP's palette.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"

namespace goc::assets {

struct Bmp8 {
    Tile image;                        // decoded RGBA (opaque)
    std::array<Rgba, 256> palette{};   // the BMP's embedded 256-entry palette
};

std::optional<Bmp8> load_bmp8(const std::string& path);

}  // namespace goc::assets
