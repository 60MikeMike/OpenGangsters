#include "assets/spr/spr.h"

#include <cstdio>
#include <cstring>
#include <fstream>

namespace goc::assets {

namespace {
// Corrupt-bank bounds. The install's real maxima (260 banks probed):
// largest frame 739x557 px, largest whole-bank decode 945,536 px — the caps
// leave >5x per-axis and >65x aggregate headroom while refusing the
// disk-rot/bad-download class (a 65535x65535 directory claim used to
// value-initialize a ~17 GB pixel vector before any offset check).
constexpr std::uint32_t kMaxFrameDim = 4096;          // per-axis w/h cap
constexpr std::uint64_t kMaxBankPixels = 64000000;    // whole-bank px cap
}  // namespace

std::optional<SpriteBank> SpriteBank::decode(const std::vector<std::uint8_t>& data,
                                             const Palette& pal) {
    if (data.size() < 4) return std::nullopt;
    std::uint32_t count = 0;
    std::memcpy(&count, data.data(), 4);
    if (count == 0 || count > 100000) return std::nullopt;  // sanity
    const std::size_t dir = 4;
    if (dir + count * 16ull > data.size()) return std::nullopt;

    SpriteBank bank;
    bank.frames_.reserve(count);
    std::uint64_t total_px = 0;   // aggregate across frames (overlap bomb)
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t* e = data.data() + dir + static_cast<std::size_t>(i) * 16;
        std::uint16_t w, h;
        std::int16_t hx, hy;   // dir hotspots are SIGNED (cursors use negatives)
        std::uint32_t off;
        std::memcpy(&w, e + 0, 2);
        std::memcpy(&h, e + 2, 2);
        std::memcpy(&hx, e + 4, 2);
        std::memcpy(&hy, e + 6, 2);
        std::memcpy(&off, e + 12, 4);

        // Refuse-with-log BEFORE the pixel allocation, matching the
        // count/dir guards above (a corrupt bank falls back like the garbage
        // bank; every real frame is in-range and far under the caps).
        const std::size_t n = static_cast<std::size_t>(w) * h;
        if (w > kMaxFrameDim || h > kMaxFrameDim) {
            std::fprintf(stderr,
                         "[spr] corrupt bank: frame %u claims %ux%u px "
                         "(cap %u) - refused\n",
                         i, w, h, kMaxFrameDim);
            return std::nullopt;
        }
        total_px += n;
        if (total_px > kMaxBankPixels) {
            std::fprintf(stderr,
                         "[spr] corrupt bank: %u frames claim %llu px total "
                         "(cap %llu) - refused\n",
                         count, static_cast<unsigned long long>(total_px),
                         static_cast<unsigned long long>(kMaxBankPixels));
            return std::nullopt;
        }
        if (n > 0 && static_cast<std::uint64_t>(off) + n > data.size()) {
            // Every frame of every shipped bank points in-range; an
            // out-of-range pixel run is corruption, not authoring.
            std::fprintf(stderr,
                         "[spr] corrupt bank: frame %u pixel run %u+%zu "
                         "outside %zu-byte file - refused\n",
                         i, off, n, data.size());
            return std::nullopt;
        }

        Sprite s;
        s.w = w;
        s.h = h;
        s.hotspot_x = hx;
        s.hotspot_y = hy;
        s.pixels.resize(n);
        if (n > 0) {
            const std::uint8_t* px = data.data() + off;
            for (std::size_t k = 0; k < n; ++k) s.pixels[k] = pal[px[k]];
        }
        bank.frames_.push_back(std::move(s));
    }
    return bank;
}

std::optional<SpriteBank> SpriteBank::load(const std::string& path, const Palette& pal) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(f)),
                                   std::istreambuf_iterator<char>());
    return decode(data, pal);
}

}  // namespace goc::assets
