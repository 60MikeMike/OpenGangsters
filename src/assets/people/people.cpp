#include "assets/people/people.h"

#include <cstring>
#include <fstream>
#include <iterator>

// Byte-exact mirror of (== loaders sub_71EE30/sub_71F0B0):
//   u16 typeCount; typeCount x u8[25] rows
//   u16 poolCount; poolCount x {u32 nA; u16 A[]; u32 nB; u16 B[]}   (skipped)
//   u8 animCount;  animCount x { u8 nFacings x { u8 nFrames x
//                    { u8 m; u16 word[m]; u8 layer[m]; u8 rate } } }
//   u32 descCount; descCount x { 6 x i16; u32; u8 px[w*h] }
//   25 x { u8 cnt; u32 base[cnt] }

namespace goc::assets {
namespace {

struct Cur {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;

    bool has(std::size_t k) const { return c + k <= n; }
    std::uint8_t u8() { if (!has(1)) { ok = false; return 0; } return p[c++]; }
    std::uint16_t u16() {
        if (!has(2)) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v;
    }
    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }
    std::uint32_t u32() {
        if (!has(4)) { ok = false; return 0; }
        std::uint32_t v; std::memcpy(&v, p + c, 4); c += 4; return v;
    }
    const std::uint8_t* raw(std::size_t len) {
        if (!has(len)) { ok = false; return nullptr; }
        const std::uint8_t* r = p + c; c += len; return r;
    }
};

PeoplePart read_part(Cur& r) {  // sub_48A880
    PeoplePart part;
    const std::uint8_t m = r.u8();
    part.words.reserve(m);
    part.layers.reserve(m);
    for (std::uint8_t i = 0; i < m; ++i) part.words.push_back(r.u16());
    for (std::uint8_t i = 0; i < m; ++i) part.layers.push_back(r.u8());
    return part;
}

PeopleFacing read_facing(Cur& r) {  // sub_58D150
    PeopleFacing f;
    const std::uint8_t n = r.u8();
    f.frames.reserve(n);
    f.rates.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) {
        f.frames.push_back(read_part(r));
        f.rates.push_back(r.u8());
    }
    return f;
}

}  // namespace

std::optional<PeopleBank> PeopleBank::parse(const std::vector<std::uint8_t>& bytes,
                                            const Palette& pal) {
    Cur r{bytes.data(), bytes.size()};
    PeopleBank bank;

    const std::uint16_t type_count = r.u16();
    if (!r.ok || type_count > 20000) return std::nullopt;
    bank.type_rows_.reserve(type_count);
    for (std::uint16_t t = 0; t < type_count; ++t) {
        const std::uint8_t* row = r.raw(kLayers);
        if (!r.ok) return std::nullopt;
        std::vector<std::int8_t> v(kLayers);
        std::memcpy(v.data(), row, kLayers);
        bank.type_rows_.push_back(std::move(v));
    }

    // The random-appearance pools (map+0x930;
    // 0x71EE30 / 0x71F0B0): u16 n, then n x {u32 nA; u16 A[]; u32 nB; u16 B[]}.
    const std::uint16_t pool_count = r.u16();
    for (std::uint16_t i = 0; r.ok && i < pool_count; ++i) {
        PeoplePool pool;
        const std::uint32_t nA = r.u32();
        if (nA > 100000) return std::nullopt;
        for (std::uint32_t k = 0; r.ok && k < nA; ++k) pool.a.push_back(r.u16());
        const std::uint32_t nB = r.u32();
        if (nB > 100000) return std::nullopt;
        for (std::uint32_t k = 0; r.ok && k < nB; ++k) pool.b.push_back(r.u16());
        bank.pools_.push_back(std::move(pool));
    }

    const std::uint8_t anim_count = r.u8();
    bank.anims_.reserve(anim_count);
    for (std::uint8_t a = 0; r.ok && a < anim_count; ++a) {
        PeopleAnim anim;
        const std::uint8_t n_facings = r.u8();
        anim.reserve(n_facings);
        for (std::uint8_t f = 0; f < n_facings; ++f) anim.push_back(read_facing(r));
        bank.anims_.push_back(std::move(anim));
    }
    if (!r.ok) return std::nullopt;

    const std::uint32_t desc_count = r.u32();
    if (!r.ok || desc_count > 1000000) return std::nullopt;
    bank.sprites_.reserve(desc_count);
    for (std::uint32_t i = 0; i < desc_count; ++i) {
        PeopleSprite s;
        s.w = r.i16();
        s.h = r.i16();
        s.xoff = r.i16();
        s.yoff = r.i16();
        s.wsel = r.i16();
        s.ybase = r.i16();
        (void)r.u32();
        // sweep: raw() below bounds the allocation to the file size;
        // the dims cap stops the 4x Rgba amplification of a crafted file
        // (stock maxima are 44x44 px; 4096 matches the .spr guard).
        if (!r.ok || s.w < 0 || s.h < 0 || s.w > 4096 || s.h > 4096)
            return std::nullopt;
        const std::size_t npx = static_cast<std::size_t>(s.w) * s.h;
        const std::uint8_t* px = r.raw(npx);
        if (!r.ok) return std::nullopt;
        s.tile.w = s.w;
        s.tile.h = s.h;
        s.tile.pixels.resize(npx);
        for (std::size_t k = 0; k < npx; ++k) {
            const std::uint8_t idx = px[k];
            Rgba c = pal[idx];
            c.a = (idx == 0) ? 0 : 255;
            s.tile.pixels[k] = c;
        }
        bank.sprites_.push_back(std::move(s));
    }

    bank.layer_base_.resize(kLayers);
    for (int layer = 0; r.ok && layer < kLayers; ++layer) {
        const std::uint8_t cnt = r.u8();
        bank.layer_base_[static_cast<std::size_t>(layer)].reserve(cnt);
        for (std::uint8_t s = 0; s < cnt; ++s)
            bank.layer_base_[static_cast<std::size_t>(layer)].push_back(r.u32());
    }
    if (!r.ok) return std::nullopt;
    return bank;
}

std::optional<PeopleBank> PeopleBank::load(const std::string& path, const Palette& pal) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                    std::istreambuf_iterator<char>()};
    if (bytes.empty()) return std::nullopt;
    return parse(bytes, pal);
}

}  // namespace goc::assets
