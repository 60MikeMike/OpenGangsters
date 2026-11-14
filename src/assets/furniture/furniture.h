// Graphics/VehicleAndStreetFurnitureSprites.dat — street-furniture / vehicle
// sprite bank (trees, streetlamps, hydrants, benches, bins, vehicles, trams).
// Byte-exact mirror of the in-exe readers:
//   sub_57FB30/sub_57FC70 (container) -> sub_5A9040 (type records)
//   -> sub_4C2B60/sub_4C2A00/sub_4BECF0 (detail/facing/part tree)
//   -> sub_57FDC0 (sprite descriptors + 8bpp pixels).
// The game picks Sprites.dat when physical RAM >= 24MB (always, today) and
// Sprites2.dat otherwise; both share the same 41-record type table.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/tyl/tyl.h"

namespace goc::assets {

// Part = ordered list of sprite-descriptor indices (sub_4BECF0).
using FurniturePart = std::vector<std::uint16_t>;

// Facing entry (sub_4C2A00): nParts x { part, flag }.
struct FurnitureFacing {
    std::vector<FurniturePart> parts;
    std::vector<std::uint8_t> flags;
};

// Detail item (sub_4C2B60): per-facing entries.
using FurnitureDetail = std::vector<FurnitureFacing>;

// Aux item (sub_5A8620/sub_5A8770): animation overlays for vehicle/traffic
// kinds — per sub-entry {s0, s1} bytes and k phase parts. The renderer draws
// rec.aux[i].subs[facing].parts[phase] over the vehicle body (headlights,
// traffic-light lamps).
struct FurnitureAuxSub {
    std::uint8_t s0 = 0, s1 = 0;
    std::vector<FurniturePart> parts;   // phases
};
struct FurnitureAux {
    std::uint8_t a = 0;
    std::vector<FurnitureAuxSub> subs;
};

// Type record (sub_5A9040).
struct FurnitureType {
    std::vector<FurnitureDetail> details;
    std::uint8_t aux_count = 0;
    std::vector<FurnitureAux> aux;
};

// Sprite descriptor (sub_57FDC0): metrics + decoded RGBA pixels.
// Anchor semantics (blitter sub_5CBB00/sub_5CC720): for an anchor point (X,Y),
// the slice's top-left = (X + xoff - ((wsel ? wsel : w) >> 1), Y + yoff - ybase),
// i.e. the anchor is the bottom-centre of the wsel x ybase composite box.
struct FurnitureSprite {
    std::int16_t w = 0;
    std::int16_t h = 0;
    std::int16_t xoff = 0;
    std::int16_t yoff = 0;
    std::int16_t wsel = 0;   // composite box width (0 -> use w)
    std::int16_t ybase = 0;  // composite box height above the anchor line
    Tile tile;               // decoded RGBA (palette index 0 transparent)
};

class FurnitureBank {
public:
    static std::optional<FurnitureBank> parse(const std::vector<std::uint8_t>& bytes,
                                              const Palette& pal);
    static std::optional<FurnitureBank> load(const std::string& path, const Palette& pal);

    std::size_t type_count() const { return types_.size(); }
    std::size_t sprite_count() const { return sprites_.size(); }
    const FurnitureType& type(std::size_t i) const { return types_[i]; }
    const FurnitureSprite& sprite(std::size_t i) const { return sprites_[i]; }
    bool valid_type(int idx) const {
        return idx >= 0 && static_cast<std::size_t>(idx) < types_.size();
    }
    bool valid_sprite(int idx) const {
        return idx >= 0 && static_cast<std::size_t>(idx) < sprites_.size();
    }

private:
    std::vector<FurnitureType> types_;
    std::vector<FurnitureSprite> sprites_;
};

}  // namespace goc::assets
