#include "data/section2/section2.h"

#include <cstring>

namespace goc::data {
namespace {

// Header size from section-2 start to the vertex array (computed from the hexpat).
constexpr std::size_t kHeader = 324;

struct Cursor {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    std::vector<std::uint8_t>* types = nullptr;  // optional census sink

    void need(std::size_t k) const {
        if (c + k > n) throw Section2Unhandled("section2: read past end (desync)");
    }
    std::uint8_t u8_at(std::size_t off) const {
        if (off >= n) throw Section2Unhandled("section2: u8 past end");
        return p[off];
    }
    std::uint32_t u32_at(std::size_t off) const {
        if (off + 4 > n) throw Section2Unhandled("section2: u32 past end");
        std::uint32_t v;
        std::memcpy(&v, p + off, 4);
        return v;
    }
    std::int32_t s32_at(std::size_t off) const {
        return static_cast<std::int32_t>(u32_at(off));
    }
};

// ---- sub-cell body parsers (mirror section2_parse.py p_obj_*) --------------
std::size_t base(Cursor& s, std::size_t c) {           // 0x780890 (types 12/13)
    c += 4;                                            // +7,+4,+5,+6
    const std::uint32_t n05 = s.u32_at(c); c += 4;
    c += 13 * static_cast<std::size_t>(n05);           // 13-byte sub-objects
    c += 1;                                            // +8
    const std::uint8_t n08 = s.u8_at(c); c += 1;       // business-slot count
    c += static_cast<std::size_t>(n08) * 2;            // word array
    c += n08;                                          // byte array
    c += 6;                                            // 3x u16
    c += 1;                                            // +14
    return c;
}
std::size_t lot(Cursor& s, std::size_t c)      { return base(s, c) + 12; }   // 0x77f710
std::size_t emptylot(Cursor& s, std::size_t c) { return base(s, c) + 5;  }   // 0x782040
std::size_t road(Cursor& s, std::size_t c)     { return emptylot(s, c) + 2; }// 0x780eb8
std::size_t building(Cursor& s, std::size_t c) { return lot(s, c) + 45; }    // 0x781600
std::size_t business(Cursor& s, std::size_t c) { return lot(s, c) + 33; }    // 0x780ac0
std::size_t variant7(Cursor& s, std::size_t c) { return lot(s, c) + 12; }    // 0x77fac8
std::size_t variant8(Cursor& s, std::size_t c) { return lot(s, c) + 1;  }    // 0x781a10
std::size_t variant9(Cursor& s, std::size_t c) { return business(s, c) + 4; }// 0x77ff68
std::size_t variant10(Cursor& s, std::size_t c){ return lot(s, c); }         // 0x7801b0
std::size_t type4(Cursor& s, std::size_t c)    { return building(s, c) + 3; }// 0x781b58

std::size_t entity(Cursor& s, std::size_t c, std::uint8_t tag) {
    if (tag == 13) c += 1;   // +356 name index (sub_5FA1D0)
    c += 13;                 // 0x7815A8 header (sub_7126D0)
    c += 9;                  // +72..+80
    c += 1;                  // +84 bitfields
    c += 6;                  // +88/+90/+92
    c += 1;                  // +94
    c += 1;                  // +96 bitfields
    c += 32;                 // +100..+128
    c += 48;                 // 12x job/slot table
    c += 4;                  // +296
    const std::uint8_t nn = s.u8_at(c); c += 1;   // +24 count
    c += 2 * static_cast<std::size_t>(nn);        // +28/+32 arrays
    c += 1;                  // +36
    c += 6;                  // s02_us02
    if (s.u8_at(c)) {        // optional-record flag
        c += 1;
        const std::uint8_t t = s.u8_at(c); c += 1;
        if (t == 2) c += 8;  // s02_us02(6)+u8+u8
    } else {
        c += 1;
    }
    c += 1;                  // +320 bitfields
    c += 1;                  // +324
    const std::uint32_t m = s.u32_at(c); c += 4;  // waypoint list
    for (std::uint32_t k = 0; k < m; ++k) {
        c += 6;                                   // s02_us02
        const std::uint8_t kind = s.u8_at(c); c += 1;
        c += 1 + 1 + 4;                            // +10,+11,+12
        if (kind <= 2) c += 2;                     // k==1 u16 / k==0,2 u8+u8
    }
    c += 1;                  // +344 bitfields
    return c;
}

std::size_t entity_list(Cursor& s, std::size_t c) {   // crossroad / type-5 tail
    const std::int32_t nn = s.s32_at(c); c += 4;
    for (std::int32_t k = 0; k < nn; ++k) {
        const std::uint8_t tag = s.u8_at(c); c += 1;
        if (tag != 12 && tag != 13) {
            throw Section2Unhandled("section2: bad entity tag");
        }
        c = entity(s, c, tag);
    }
    return c;
}
std::size_t crossroad(Cursor& s, std::size_t c) {     // 0x77f8b0
    c = lot(s, c);
    c += 6;   // +100/+102/+104
    c += 4;   // +108
    return entity_list(s, c);
}
std::size_t type5(Cursor& s, std::size_t c) {         // 0x77e140
    c = business(s, c);
    return entity_list(s, c);
}

std::size_t sub_cell(Cursor& s, std::size_t c) {
    const std::uint8_t typ = s.u8_at(c);
    const std::int32_t f02 = s.s32_at(c + 1);
    const std::uint32_t f03 = s.u32_at(c + 5);
    c += 9;
    if (s.types) s.types->push_back(typ);

    std::int32_t s16 = f02 & 0xFFFF;
    if (s16 >= 0x8000) s16 -= 0x10000;
    const std::uint32_t f03lo = f03 & 0xFFFF;

    if (typ == 0 && f03lo == 0) return emptylot(s, c);
    if (typ == 0)               return road(s, c);
    if (typ == 1)               return lot(s, c);
    if (typ == 2)               return building(s, c);
    if (typ == 3 && s16 == -1)  return business(s, c);
    if (typ == 3)               return business(s, c);   // BusinessB (secondary)
    if (typ == 4)               return type4(s, c);
    if (typ == 5)               return type5(s, c);
    if (typ == 6)               return crossroad(s, c);
    if (typ == 7)               return variant7(s, c);
    if (typ == 8)               return variant8(s, c);
    if (typ == 9 && s16 == -1)  return variant9(s, c);
    if (typ == 9)               return business(s, c);   // BusinessB (secondary)
    if (typ == 10)              return variant10(s, c);
    if (typ == 12 || typ == 13) return base(s, c);
    throw Section2Unhandled("section2: unloadable sub-cell type");
}

std::size_t block(Cursor& s, std::size_t c) {
    c += 4 + 4 + 4 + 1 + 4;   // 17-byte block header
    for (int k = 0; k < 25; ++k) c = sub_cell(s, c);
    return c;
}

std::size_t vertex(Cursor& s, std::size_t c) {
    const std::uint32_t v = s.u32_at(c); c += 4;
    if (v != 0) c += 4 + 8;   // u8x4 + 4x u16
    return c;
}

std::size_t trailing_list(Cursor& s, std::size_t c) {
    const std::uint32_t cnt = s.u32_at(c); c += 4;
    for (std::uint32_t k = 0; k < cnt; ++k) {
        const std::uint8_t c1 = s.u8_at(c);
        const std::uint8_t c2 = s.u8_at(c + 1);
        const std::uint8_t c3 = s.u8_at(c + 2);
        const std::uint8_t c4 = s.u8_at(c + 3);
        c += 4;
        c += 4 * (static_cast<std::size_t>(c1) + c2 + c3 + c4);
    }
    return c;
}

}  // namespace

Section2Info parse_section2(const std::vector<std::uint8_t>& data,
                            std::uint32_t nvert, bool collect_types) {
    Cursor s{data.data(), data.size()};
    Section2Info info;
    info.section_len = data.size();
    info.width = s.u32_at(8);
    info.height = s.u32_at(12);
    if (collect_types) s.types = &info.cell_types;

    const std::uint32_t nv = nvert ? nvert : (info.width + 1) * (info.height + 1);

    std::size_t c = kHeader;
    info.verts_start = c;
    for (std::uint32_t k = 0; k < nv; ++k) c = vertex(s, c);
    info.blocks_start = c;
    const std::size_t blocks = static_cast<std::size_t>(info.width) * info.height;
    info.block_bounds.reserve(blocks + 1);
    for (std::size_t k = 0; k < blocks; ++k) {
        info.block_bounds.push_back(c);
        c = block(s, c);
    }
    info.block_bounds.push_back(c);
    info.blocks_end = c;
    c = trailing_list(s, c);
    info.end = c;
    return info;
}

}  // namespace goc::data
