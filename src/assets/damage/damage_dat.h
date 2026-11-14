// Graphics/Damage.dat — fire/damage decal bank (loader 0x727450, appended to
// the locations.dat content object,
// VERIFIED cursor-exact 42,095 B on the stock file):
//   Section A (content+0x2C/+0x30): 2 damage-state records of 20-byte subs
//     (reader 0x7282D0) — per-appearance decal anchor tables: arrB/arrC are
//     SIGNED x/y offsets from the cell anchor (the obj+0x18/+0x1C values the
//     subtype-4 decal draw adds), arrA/tail semantics open.
//   Section B (content+0x34/+0x38): inline sprite framesets (reader
//     0x728580) — the 16-frame fire/scorch overlay animation (frames 0..9
//     flame growth, 10..15 burn-down/scorch). Same 16-byte SPR header as
//     Faces\*.spr with the pixels INLINE (8bpp, palette index 0 clear);
//     f4/f6 = the hotspot the renderer subtracts.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"

namespace goc::assets {

struct DamageSub {
    std::vector<std::uint32_t> arr_a;
    std::vector<std::int16_t> arr_b;   // decal x offsets (signed)
    std::vector<std::int16_t> arr_c;   // decal y offsets (signed)
    std::uint8_t tail = 0;
};

struct DamageStateRec {
    std::vector<DamageSub> subs;
    std::uint16_t trailing = 0;
};

struct DamageFrame {
    std::int16_t w = 0;
    std::int16_t h = 0;
    std::int16_t hot_x = 0;   // header f4
    std::int16_t hot_y = 0;   // header f6
    std::int16_t f8 = 0;
    std::int16_t fa = 0;
    std::uint32_t field10 = 0;
    Tile tile;                // decoded RGBA (palette index 0 transparent)
};

class DamageBank {
public:
    static std::optional<DamageBank> parse(const std::vector<std::uint8_t>& bytes,
                                           const Palette& pal);
    static std::optional<DamageBank> load(const std::string& path, const Palette& pal);

    const std::vector<DamageStateRec>& states() const { return states_; }
    const std::vector<std::vector<DamageFrame>>& framesets() const {
        return framesets_;
    }
    // The stock file carries ONE frameset of 16 flame/scorch frames.
    const std::vector<DamageFrame>* frames() const {
        return framesets_.empty() ? nullptr : &framesets_[0];
    }

private:
    std::vector<DamageStateRec> states_;
    std::vector<std::vector<DamageFrame>> framesets_;
};

}  // namespace goc::assets
