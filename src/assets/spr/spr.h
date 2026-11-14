// .spr sprite-bank decoder. Format (RE-confirmed, +
// assets swarm): u32 frameCount, then frameCount x 16-byte directory entries
//   { u16 width, height, hotspotX, hotspotY, field8, fieldA; u32 dataOffset }
// followed by 8bpp indexed pixel blocks at dataOffset (stride = width), decoded
// against game.pal with palette index 0 transparent.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"

namespace goc::assets {

struct Sprite {
    int w = 0;
    int h = 0;
    int hotspot_x = 0;
    int hotspot_y = 0;
    std::vector<Rgba> pixels;  // row-major w*h
};

class SpriteBank {
public:
    static std::optional<SpriteBank> load(const std::string& path, const Palette& pal);
    static std::optional<SpriteBank> decode(const std::vector<std::uint8_t>& data,
                                            const Palette& pal);

    std::size_t size() const { return frames_.size(); }
    const Sprite& operator[](std::size_t i) const { return frames_[i]; }
    const std::vector<Sprite>& frames() const { return frames_; }

private:
    std::vector<Sprite> frames_;
};

}  // namespace goc::assets
