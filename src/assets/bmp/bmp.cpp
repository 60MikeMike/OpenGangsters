#include "assets/bmp/bmp.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::assets {

std::optional<Bmp8> load_bmp8(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> d{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
    if (d.size() < 54 || d[0] != 'B' || d[1] != 'M') return std::nullopt;

    auto u32 = [&](std::size_t off) {
        std::uint32_t v;
        std::memcpy(&v, d.data() + off, 4);
        return v;
    };
    auto s32 = [&](std::size_t off) { return static_cast<std::int32_t>(u32(off)); };
    auto u16 = [&](std::size_t off) {
        std::uint16_t v;
        std::memcpy(&v, d.data() + off, 2);
        return v;
    };

    const std::uint32_t pixel_off = u32(10);
    const std::uint32_t hdr_size = u32(14);
    const std::int32_t w = s32(18);
    const std::int32_t h_raw = s32(22);
    const std::uint16_t bpp = u16(28);
    const std::uint32_t compression = u32(30);
    if (w <= 0 || h_raw == 0 || bpp != 8 || compression != 0) return std::nullopt;
    const bool bottom_up = h_raw > 0;
    // sweep: negate through int64 (INT32_MIN h_raw would overflow) and
    // cap the dims like the .spr guard — the row-stride check below already
    // bounds the allocation to ~4x file size, the cap refuses the
    // amplification outright (stock menu art tops out at 1024x768).
    const std::int64_t h64 =
        bottom_up ? h_raw : -static_cast<std::int64_t>(h_raw);
    if (h64 <= 0 || h64 > 4096 || w > 4096) return std::nullopt;
    const std::int32_t h = static_cast<std::int32_t>(h64);

    // Palette: BGRA quads right after the info header.
    const std::size_t pal_off = 14 + hdr_size;
    std::uint32_t pal_count = u32(46);
    if (pal_count == 0 || pal_count > 256) pal_count = 256;
    if (pal_off + 4ull * pal_count > d.size()) return std::nullopt;

    Bmp8 out;
    for (std::uint32_t i = 0; i < pal_count; ++i) {
        const std::uint8_t* q = d.data() + pal_off + 4ull * i;
        out.palette[i] = Rgba{q[2], q[1], q[0], 255};
    }

    const std::size_t stride = (static_cast<std::size_t>(w) + 3) & ~std::size_t{3};
    if (pixel_off + stride * static_cast<std::size_t>(h) > d.size()) return std::nullopt;

    out.image.w = w;
    out.image.h = h;
    out.image.pixels.resize(static_cast<std::size_t>(w) * h);
    for (std::int32_t y = 0; y < h; ++y) {
        const std::size_t src_row = bottom_up ? static_cast<std::size_t>(h - 1 - y) : y;
        const std::uint8_t* row = d.data() + pixel_off + stride * src_row;
        for (std::int32_t x = 0; x < w; ++x)
            out.image.pixels[static_cast<std::size_t>(y) * w + x] = out.palette[row[x]];
    }
    return out;
}

}  // namespace goc::assets
