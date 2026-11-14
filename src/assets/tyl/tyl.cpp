#include "assets/tyl/tyl.h"

#include <cstring>
#include <fstream>

namespace goc::assets {
namespace {
std::optional<std::vector<std::uint8_t>> read_all(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)),
                                     std::istreambuf_iterator<char>());
}

Tile decode_one(const std::uint8_t* px, int tw, int th, const Palette& pal) {
    Tile t;
    t.w = tw;
    t.h = th;
    t.pixels.resize(static_cast<std::size_t>(tw) * th);
    for (std::size_t i = 0; i < t.pixels.size(); ++i) {
        t.pixels[i] = pal[px[i]];
    }
    return t;
}
}  // namespace

TileBank TileBank::decode_fixed(const std::vector<std::uint8_t>& data, int tw, int th,
                                const Palette& pal) {
    TileBank bank;
    const std::size_t tile_bytes = static_cast<std::size_t>(tw) * th;
    if (tile_bytes == 0) return bank;
    const std::size_t n = data.size() / tile_bytes;
    bank.tiles_.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        bank.tiles_.push_back(decode_one(data.data() + i * tile_bytes, tw, th, pal));
    }
    return bank;
}

std::optional<TileBank> TileBank::load_fixed(const std::string& path, int tw, int th,
                                             const Palette& pal) {
    auto data = read_all(path);
    if (!data) return std::nullopt;
    return decode_fixed(*data, tw, th, pal);
}

std::optional<TileBank> TileBank::load_locations(const std::string& path, const Palette& pal) {
    auto data = read_all(path);
    if (!data) return std::nullopt;
    constexpr std::size_t kRec = 1028;   // 1024 px + u16 id + u16 field2
    TileBank bank;
    const std::size_t n = data->size() / kRec;
    bank.tiles_.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t* base = data->data() + i * kRec;
        Tile t = decode_one(base, 32, 32, pal);
        std::memcpy(&t.id, base + 1024, 2);
        std::memcpy(&t.field2, base + 1026, 2);
        bank.tiles_.push_back(std::move(t));
    }
    return bank;
}

}  // namespace goc::assets
