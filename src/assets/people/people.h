// Graphics/PeopleSprites*.dat — the layered person sprite bank
// (loaders sub_71EE30 / sub_71F0B0 on map+0x838).
// People are paper-dolls: an appearance-type row maps 25 body-part layers to
// slots; an anim frame lists {offset word, layer} parts; the final sprite is
// descriptors[layerBase[layer][slot] + word]. Descriptors share the furniture
// bank's 24-byte shape (bottom-centre anchor of the wsel x ybase box).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"

namespace goc::assets {

struct PeoplePart {
    std::vector<std::uint16_t> words;  // descriptor offset per part slice
    std::vector<std::uint8_t> layers;  // body-part layer id (0..24) per slice
};

struct PeopleFacing {
    std::vector<PeoplePart> frames;
    std::vector<std::uint8_t> rates;   // per-frame anim rate byte
};

using PeopleAnim = std::vector<PeopleFacing>;  // per-facing

// One random-appearance pool (map+0x930 record): A = the 408-group
// ids a generated person draws from, B = the uniformed re-pick (police).
struct PeoplePool {
    std::vector<std::uint16_t> a;
    std::vector<std::uint16_t> b;
};

struct PeopleSprite {
    std::int16_t w = 0;
    std::int16_t h = 0;
    std::int16_t xoff = 0;
    std::int16_t yoff = 0;
    std::int16_t wsel = 0;    // composite box width (128 on people sprites)
    std::int16_t ybase = 0;   // composite box height above the anchor (96)
    Tile tile;                // decoded RGBA (palette index 0 transparent)
};

class PeopleBank {
public:
    static constexpr int kLayers = 25;

    static std::optional<PeopleBank> parse(const std::vector<std::uint8_t>& bytes,
                                           const Palette& pal);
    static std::optional<PeopleBank> load(const std::string& path, const Palette& pal);

    std::size_t type_count() const { return type_rows_.size(); }
    std::size_t anim_count() const { return anims_.size(); }
    std::size_t sprite_count() const { return sprites_.size(); }

    // typeRows[row][layer] = signed slot (-1 = appearance has no such part).
    std::int8_t slot(std::size_t row, std::size_t layer) const {
        return type_rows_[row][layer];
    }
    const PeopleAnim& anim(std::size_t id) const { return anims_[id]; }
    const PeopleSprite& sprite(std::size_t i) const { return sprites_[i]; }

    // layerBase[layer][slot] = first descriptor index of that (layer, slot) run;
    // returns -1 when out of range.
    std::int32_t layer_base(std::size_t layer, std::size_t slot) const {
        if (layer >= layer_base_.size() || slot >= layer_base_[layer].size()) return -1;
        return static_cast<std::int32_t>(layer_base_[layer][slot]);
    }

    bool valid_row(int row) const {
        return row >= 0 && static_cast<std::size_t>(row) < type_rows_.size();
    }
    const std::vector<PeoplePool>& pools() const { return pools_; }

    bool valid_anim(int id) const {
        return id >= 0 && static_cast<std::size_t>(id) < anims_.size();
    }

private:
    std::vector<std::vector<std::int8_t>> type_rows_;   // [1632][25]
    std::vector<PeopleAnim> anims_;                     // [101]
    std::vector<PeoplePool> pools_;                     // [6]
    std::vector<PeopleSprite> sprites_;                 // [descCount]
    std::vector<std::vector<std::uint32_t>> layer_base_;  // [25][slots]
};

}  // namespace goc::assets
