// (R54 R-11): the PHOTO / mugshot desaturation remap
// byte_7A4D78, re-read from the shipped exe (the old _tmpobj dump is gone).
// Retail: a u32[256] in .data (VA 0x7A4D78, file offset 0x3A2D78,
// statically initialised; the corpus holds no writer), low byte
// significant. Its only reader is the palette-remap blit 0x5D0C30
// (`pixel = byte_7A4D78[pixel * 4]`), called from PersonSprite_ComposePhoto
// 0x53E090 and PersonSprite_Recompose 0x53E6A0: every palette index lands
// on a 22-shade warm-grey ramp {0, 1, 3, 34, 65, 67, 70, 84, 102, 109, 145,
// 153, 157, 174, 201, 225, 231, 238, 248, 250, 254, 255}.
//
// Applied (v-next): HeadsCatalog::compose's photo style composes
// in the INDEX domain over the in-game Faces banks and remaps the whole
// surface through this table (assets/heads/heads.cpp).
// tests/test_photo_lut.cpp pins this table against the install's exe.
#pragma once

#include <array>
#include <cstdint>

#include "assets/heads/photo_remap.h"

namespace goc::game::ui {

// The table lives with the composer that applies it
// (assets/heads/photo_remap.h); this name is kept for its readers.
inline constexpr const std::array<std::uint8_t, 256>& kPhotoRemap =
    goc::assets::kPhotoRemap;

// The remap of one palette index (0x5D0C30's per-pixel step).
inline constexpr std::uint8_t photo_remap(std::uint8_t index) {
    return kPhotoRemap[index];
}

}  // namespace goc::game::ui
