#include "assets/furniture/furniture.h"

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

FurniturePart read_part(Cur& r) {  // sub_4BECF0
    const std::uint8_t m = r.u8();
    FurniturePart part;
    part.reserve(m);
    for (std::uint8_t i = 0; i < m; ++i) part.push_back(r.u16());
    return part;
}

FurnitureFacing read_facing(Cur& r) {  // sub_4C2A00
    const std::uint8_t n = r.u8();
    FurnitureFacing f;
    f.parts.reserve(n);
    f.flags.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) {
        f.parts.push_back(read_part(r));
        f.flags.push_back(r.u8());
    }
    return f;
}

FurnitureDetail read_detail(Cur& r) {  // sub_4C2B60
    const std::uint8_t n = r.u8();
    FurnitureDetail d;
    d.reserve(n);
    for (std::uint8_t i = 0; i < n; ++i) d.push_back(read_facing(r));
    return d;
}

FurnitureAux read_aux(Cur& r) {  // sub_5A8620 + sub_5A8770
    FurnitureAux a;
    a.a = r.u8();
    const std::uint8_t n_sub = r.u8();
    a.subs.reserve(n_sub);
    for (std::uint8_t s = 0; s < n_sub; ++s) {
        FurnitureAuxSub sub;
        sub.s0 = r.u8();
        sub.s1 = r.u8();
        const std::uint8_t k = r.u8();
        sub.parts.reserve(k);
        for (std::uint8_t i = 0; i < k; ++i) sub.parts.push_back(read_part(r));
        a.subs.push_back(std::move(sub));
    }
    return a;
}

}  // namespace

std::optional<FurnitureBank> FurnitureBank::parse(const std::vector<std::uint8_t>& bytes,
                                                  const Palette& pal) {
    Cur r{bytes.data(), bytes.size()};
    FurnitureBank bank;
    const std::uint32_t desc_count = r.u32();
    const std::uint8_t type_count = r.u8();
    if (!r.ok || desc_count > 100000) return std::nullopt;

    bank.types_.reserve(type_count);
    for (std::uint8_t t = 0; t < type_count; ++t) {  // sub_5A9040
        FurnitureType rec;
        const std::uint8_t nd = r.u8();
        rec.details.reserve(nd);
        for (std::uint8_t i = 0; i < nd; ++i) rec.details.push_back(read_detail(r));
        rec.aux_count = r.u8();
        rec.aux.reserve(rec.aux_count);
        for (std::uint8_t i = 0; i < rec.aux_count; ++i)
            rec.aux.push_back(read_aux(r));
        if (!r.ok) return std::nullopt;
        bank.types_.push_back(std::move(rec));
    }

    bank.sprites_.reserve(desc_count);
    for (std::uint32_t i = 0; i < desc_count; ++i) {  // sub_57FDC0
        FurnitureSprite s;
        s.w = r.i16();
        s.h = r.i16();
        s.xoff = r.i16();
        s.yoff = r.i16();
        s.wsel = r.i16();
        s.ybase = r.i16();
        (void)r.u32();  // +16 flags (unused by the blit path)
        // sweep: raw() below bounds the allocation to the file size;
        // the dims cap stops the 4x Rgba amplification of a crafted file
        // (stock maxima are 192x135 px; 4096 matches the .spr guard).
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
            c.a = (idx == 0) ? 0 : 255;  // palette-0 = dest-key transparent
            s.tile.pixels[k] = c;
        }
        bank.sprites_.push_back(std::move(s));
    }
    // The retail banks parse to the exact last byte; tolerate trailing bytes in
    // modded files but never a short read.
    if (!r.ok) return std::nullopt;
    return bank;
}

std::optional<FurnitureBank> FurnitureBank::load(const std::string& path, const Palette& pal) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(f),
                                    std::istreambuf_iterator<char>()};
    if (bytes.empty()) return std::nullopt;
    return parse(bytes, pal);
}

}  // namespace goc::assets
