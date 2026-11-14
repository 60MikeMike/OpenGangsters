#include "assets/damage/damage_dat.h"

#include <cstring>
#include <fstream>
#include <iterator>

namespace goc::assets {
namespace {

struct Cur {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;

    std::uint8_t u8() {
        if (c + 1 > n) { ok = false; return 0; }
        return p[c++];
    }
    std::uint16_t u16() {
        if (c + 2 > n) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v;
    }
    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
    std::uint32_t u32() {
        if (c + 4 > n) { ok = false; return 0; }
        std::uint32_t v; std::memcpy(&v, p + c, 4); c += 4; return v;
    }
    const std::uint8_t* raw(std::size_t len) {
        if (c + len > n) { ok = false; return nullptr; }
        const std::uint8_t* r = p + c; c += len; return r;
    }
};

// Reader 0x7282D0: u8 n; u32 arrA[n]; u16 arrB[n]; u16 arrC[n]; u8 tail.
DamageSub read_sub(Cur& r) {
    DamageSub s;
    const std::uint8_t n = r.u8();
    s.arr_a.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) s.arr_a.push_back(r.u32());
    s.arr_b.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) s.arr_b.push_back(r.i16());
    s.arr_c.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) s.arr_c.push_back(r.i16());
    s.tail = r.u8();
    return s;
}

}  // namespace

std::optional<DamageBank> DamageBank::parse(const std::vector<std::uint8_t>& bytes,
                                            const Palette& pal) {
    Cur r{bytes.data(), bytes.size()};
    DamageBank bank;

    // Section A — damage-state records (reader 0x728400).
    const std::uint32_t rec_count = r.u32();
    if (!r.ok || rec_count > 4096) return std::nullopt;
    bank.states_.reserve(rec_count);
    for (std::uint32_t i = 0; i < rec_count; ++i) {
        DamageStateRec rec;
        const std::uint16_t sub_count = r.u16();
        if (!r.ok || sub_count > 4096) return std::nullopt;
        rec.subs.reserve(sub_count);
        for (std::uint16_t s = 0; s < sub_count; ++s) rec.subs.push_back(read_sub(r));
        rec.trailing = r.u16();
        if (!r.ok) return std::nullopt;
        bank.states_.push_back(std::move(rec));
    }

    // Section B — inline sprite framesets (reader 0x728580).
    const std::uint8_t set_count = r.u8();
    bank.framesets_.reserve(set_count);
    for (std::uint8_t fs = 0; fs < set_count; ++fs) {
        const std::uint8_t frame_count = r.u8();
        std::vector<DamageFrame> frames;
        frames.reserve(frame_count);
        for (std::uint8_t k = 0; k < frame_count; ++k) {
            DamageFrame f;
            f.w = r.i16();
            f.h = r.i16();
            f.hot_x = r.i16();
            f.hot_y = r.i16();
            f.f8 = r.i16();
            f.fa = r.i16();
            f.field10 = r.u32();
            // sweep: the raw() cursor check below already bounds the
            // allocation to the file size, but a dims cap keeps a crafted
            // file from 4x-amplifying into Rgba storage (stock maxima are
            // 50x62 px; 4096 matches the .spr guard).
            if (!r.ok || f.w < 0 || f.h < 0 || f.w > 4096 || f.h > 4096)
                return std::nullopt;
            const std::size_t npx = static_cast<std::size_t>(f.w) * f.h;
            const std::uint8_t* px = r.raw(npx);
            if (!r.ok) return std::nullopt;
            f.tile.w = f.w;
            f.tile.h = f.h;
            f.tile.pixels.resize(npx);
            for (std::size_t p = 0; p < npx; ++p) {
                const std::uint8_t idx = px[p];
                Rgba c = pal[idx];
                c.a = (idx == 0) ? 0 : 255;   // palette-0 = dest-key clear
                f.tile.pixels[p] = c;
            }
            frames.push_back(std::move(f));
        }
        bank.framesets_.push_back(std::move(frames));
    }

    // The stock file parses cursor-exact (42,095 B); tolerate trailers in
    // modded files but never a short read.
    if (!r.ok) return std::nullopt;
    return bank;
}

std::optional<DamageBank> DamageBank::load(const std::string& path, const Palette& pal) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                    std::istreambuf_iterator<char>()};
    if (bytes.empty()) return std::nullopt;
    return parse(bytes, pal);
}

}  // namespace goc::assets
