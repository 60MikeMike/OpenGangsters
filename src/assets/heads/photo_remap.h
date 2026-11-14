// The PHOTO / mugshot desaturation remap byte_7A4D78 (u32[256] in
// .data, VA 0x7A4D78, file offset 0x3A2D78, low byte significant
// §4b). Its only reader is the palette-remap blit 0x5D0C30 (`pixel =
// byte_7A4D78[pixel * 4]` over a whole surface), called by
// PersonSprite_ComposePhoto 0x53E090 (L278, after every layer pass) and
// PersonSprite_Recompose 0x53E6A0. Every index lands on a 22-shade
// warm-grey ramp of game.pal. Moved here from game/ui/photo_lut.h so the
// portrait composer (assets/heads) applies it; tests/test_newspaper.cpp
// pins it against the install's exe.
#pragma once

#include <array>
#include <cstdint>

namespace goc::assets {

inline constexpr std::array<std::uint8_t, 256> kPhotoRemap = {
      0,   1,   1,   3, 248, 238, 254, 250, 174, 102, 102, 102,  34,  34,  34,  34,
     65,  65,  34,  34,  34,  65,  67,  34,  65,  65,  65,  65,  65,  65,  65,  65,
     34,  34,  34,  34,  34,  34,  34,  34,  34,  34,  34,  67,  65,  65,  65,  67,
     34,  34,  34,  34,  34,  34,  34,  65,  34,  34,  65,  65,  65,  65,  34,  67,
     65,  65,  34,  67,  70,  67,  67,  70,  70,  70,  67,  70,  70,  70,  70,  70,
     65,  67,  67,  67,  70,  70,  70,  84,  70,  70,  67, 102,  67,  84,  67,  84,
     84, 102,  84,  84,  84, 102, 102, 102,  84, 102, 102, 102, 102, 109, 109, 174,
    102,  70,  70,  84,  84,  84, 102, 109,  84, 109, 102, 109, 153, 174, 153, 174,
     67,  67,  67,  70, 102, 102, 102, 109, 102, 102, 109, 153, 145, 145, 145, 145,
    109, 109, 145, 145, 145, 145, 153, 153, 153, 153, 153, 153, 153, 157, 153, 157,
     84, 102, 109, 153, 157, 157, 153, 157, 157, 157, 157, 157, 174, 174, 174, 174,
    109, 153, 153, 145, 157, 174, 174, 225, 157, 174, 174, 174, 153, 174, 201, 225,
    174, 174, 201, 201, 174, 225, 201, 231, 174, 201, 201, 225, 225, 225, 225, 231,
    225, 231, 225, 238, 238, 238, 250, 254, 225, 225, 231, 231, 238, 248, 248, 254,
    174, 225, 174, 225, 231, 201, 225, 231, 231, 238, 238, 248, 238, 238, 238, 250,
    238, 238, 238, 248, 248, 250, 250, 254, 248, 248, 248, 254, 254, 254, 254, 255,
};

}  // namespace goc::assets
