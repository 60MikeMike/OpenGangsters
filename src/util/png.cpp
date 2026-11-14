#include "util/png.h"

#include <cstring>
#include <fstream>
#include <new>

namespace goc::util {
namespace {

const std::uint32_t* crc_table() {
    static std::uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    return table;
}

std::uint32_t crc_update(std::uint32_t c, const std::uint8_t* data, std::size_t len) {
    const std::uint32_t* t = crc_table();
    for (std::size_t i = 0; i < len; ++i) c = t[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c;
}

struct Adler {
    std::uint32_t a = 1, b = 0;
    void update(const std::uint8_t* data, std::size_t len) {
        // Process in runs small enough to defer the modulo (standard zlib trick).
        while (len > 0) {
            const std::size_t n = len < 5552 ? len : 5552;
            for (std::size_t i = 0; i < n; ++i) {
                a += data[i];
                b += a;
            }
            a %= 65521;
            b %= 65521;
            data += n;
            len -= n;
        }
    }
    std::uint32_t value() const { return (b << 16) | a; }
};

void put_u32(std::vector<std::uint8_t>& v, std::uint32_t x) {  // big-endian
    v.push_back(static_cast<std::uint8_t>(x >> 24));
    v.push_back(static_cast<std::uint8_t>(x >> 16));
    v.push_back(static_cast<std::uint8_t>(x >> 8));
    v.push_back(static_cast<std::uint8_t>(x));
}

bool write_u32(std::ofstream& f, std::uint32_t x) {
    const std::uint8_t be[4] = {static_cast<std::uint8_t>(x >> 24),
                                static_cast<std::uint8_t>(x >> 16),
                                static_cast<std::uint8_t>(x >> 8),
                                static_cast<std::uint8_t>(x)};
    f.write(reinterpret_cast<const char*>(be), 4);
    return static_cast<bool>(f);
}

bool write_chunk(std::ofstream& f, const char type[4],
                 const std::uint8_t* data, std::size_t len) {
    if (!write_u32(f, static_cast<std::uint32_t>(len))) return false;
    f.write(type, 4);
    if (len) f.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(len));
    std::uint32_t crc = crc_update(0xFFFFFFFFu, reinterpret_cast<const std::uint8_t*>(type), 4);
    crc = crc_update(crc, data, len) ^ 0xFFFFFFFFu;
    return write_u32(f, crc);
}

// Streams the zlib (stored-DEFLATE) IDAT payload, splitting it into IDAT
// chunks of at most kChunkCap bytes so images of any size stay within PNG's
// 2^31-1 per-chunk limit without ever materialising the whole stream.
class IdatStream {
public:
    // `expected` = the whole zlib stream's size. The buffer is
    // reserved for that, capped at one chunk; it used to reserve the 1 GiB
    // cap for every image, a 16 x 16 one included.
    IdatStream(std::ofstream& f, std::size_t expected) : f_(f) {
        buf_.reserve(expected < kChunkCap ? expected : kChunkCap);
    }

    bool put(const std::uint8_t* data, std::size_t len) {
        while (len > 0) {
            const std::size_t room = kChunkCap - buf_.size();
            const std::size_t n = len < room ? len : room;
            buf_.insert(buf_.end(), data, data + n);
            data += n;
            len -= n;
            if (buf_.size() == kChunkCap && !flush()) return false;
        }
        return true;
    }

    bool flush() {
        if (buf_.empty()) return true;
        const bool ok = write_chunk(f_, "IDAT", buf_.data(), buf_.size());
        buf_.clear();
        return ok;
    }

private:
    static constexpr std::size_t kChunkCap = 1u << 30;  // 1 GB per IDAT
    std::ofstream& f_;
    std::vector<std::uint8_t> buf_;
};

}  // namespace

bool write_png_rgba(const std::string& path, int w, int h,
                    const std::vector<std::uint8_t>& rgba) {
    if (rgba.size() < static_cast<std::size_t>(w > 0 ? w : 0) *
                          static_cast<std::size_t>(h > 0 ? h : 0) * 4)
        return false;
    return write_png_rgba(path, w, h, rgba.data());
}

namespace {
bool write_png_stream(const std::string& path, int w, int h,
                      const std::uint8_t* rgba);
}  // namespace

bool write_png_rgba(const std::string& path, int w, int h,
                    const std::uint8_t* rgba) {
    if (w <= 0 || h <= 0 || rgba == nullptr) return false;
    // A screenshot that cannot get its buffer fails like any
    // other write; it does not end the game.
    try {
        return write_png_stream(path, w, h, rgba);
    } catch (const std::bad_alloc&) {
        return false;
    }
}

namespace {

bool write_png_stream(const std::string& path, int w, int h,
                      const std::uint8_t* rgba) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const std::uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    f.write(reinterpret_cast<const char*>(sig), 8);

    std::vector<std::uint8_t> ihdr;
    put_u32(ihdr, static_cast<std::uint32_t>(w));
    put_u32(ihdr, static_cast<std::uint32_t>(h));
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(6);  // colour type RGBA
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    if (!write_chunk(f, "IHDR", ihdr.data(), ihdr.size())) return false;

    // Zlib stream of stored blocks, streamed row-by-row. Each scanline is a
    // filter byte (0 = None) + w*4 pixel bytes; stored blocks are cut at
    // 65535 bytes independently of row boundaries.
    const std::size_t row_bytes = static_cast<std::size_t>(w) * 4;
    const std::size_t raw_total = static_cast<std::size_t>(h) * (1 + row_bytes);
    // 2-byte zlib header + the rows + a 5-byte header per stored block + Adler.
    IdatStream idat(f, 2 + raw_total + 5 * ((raw_total + 65534) / 65535) + 4);
    const std::uint8_t zhdr[2] = {0x78, 0x01};
    if (!idat.put(zhdr, 2)) return false;

    Adler adler;
    std::size_t raw_done = 0;
    std::size_t block_left = 0;  // bytes remaining in the current stored block

    auto feed = [&](const std::uint8_t* data, std::size_t len) -> bool {
        adler.update(data, len);
        while (len > 0) {
            if (block_left == 0) {
                const std::size_t remaining = raw_total - raw_done;
                block_left = remaining < 65535 ? remaining : 65535;
                const bool final = (block_left == remaining);
                const std::uint16_t blen = static_cast<std::uint16_t>(block_left);
                const std::uint16_t nlen = static_cast<std::uint16_t>(~blen);
                const std::uint8_t hdr[5] = {
                    static_cast<std::uint8_t>(final ? 1 : 0),
                    static_cast<std::uint8_t>(blen & 0xFF),
                    static_cast<std::uint8_t>((blen >> 8) & 0xFF),
                    static_cast<std::uint8_t>(nlen & 0xFF),
                    static_cast<std::uint8_t>((nlen >> 8) & 0xFF)};
                if (!idat.put(hdr, 5)) return false;
            }
            const std::size_t n = len < block_left ? len : block_left;
            if (!idat.put(data, n)) return false;
            data += n;
            len -= n;
            block_left -= n;
            raw_done += n;
        }
        return true;
    };

    const std::uint8_t filter0 = 0;
    for (int y = 0; y < h; ++y) {
        if (!feed(&filter0, 1)) return false;
        if (!feed(rgba + static_cast<std::size_t>(y) * row_bytes, row_bytes)) return false;
    }

    std::vector<std::uint8_t> trailer;
    put_u32(trailer, adler.value());
    if (!idat.put(trailer.data(), trailer.size())) return false;
    if (!idat.flush()) return false;

    return write_chunk(f, "IEND", nullptr, 0);
}

}  // namespace

}  // namespace goc::util
