#include "data/scenario/section15.h"

#include <cstring>

// Byte-exact port of (which mirrors the engine's
// sub_450F80/sub_657D90 tag dispatch and the per-class deserializers).
// Every helper advances the cursor exactly as the original stream readers do;
// any bounds violation or unknown tag flips ok=false and aborts (the engine
// hard-fails the whole load in the same situations).

namespace goc::data {
namespace {

// dword_7C4750 = 720000 / (60 * (12000/24)) — fixed for scenario loads.
constexpr int kTimeSlots = 24;

struct Cur {
    const std::uint8_t* p;
    std::size_t n;
    std::size_t c = 0;
    bool ok = true;
    bool save = false;   // save dialect (deltas)

    bool has(std::size_t k) const { return c + k <= n; }
    std::uint8_t u8() { if (!has(1)) { ok = false; return 0; } return p[c++]; }
    std::uint16_t u16() {
        if (!has(2)) { ok = false; return 0; }
        std::uint16_t v; std::memcpy(&v, p + c, 2); c += 2; return v;
    }
    std::int16_t s16() { return static_cast<std::int16_t>(u16()); }
    std::uint32_t u32() {
        if (!has(4)) { ok = false; return 0; }
        std::uint32_t v; std::memcpy(&v, p + c, 4); c += 4; return v;
    }
    std::int32_t s32() { return static_cast<std::int32_t>(u32()); }
    void skip(std::size_t k) { if (!has(k)) ok = false; else c += k; }
    // Fixed-width char field; the stored text stops at the first NUL.
    std::string strz(std::size_t len) {
        if (!has(len)) { ok = false; return {}; }
        std::size_t z = c;
        while (z < c + len && p[z] != 0) ++z;
        std::string s(reinterpret_cast<const char*>(p + c), z - c);
        c += len;
        return s;
    }
};

struct Place13 {
    std::uint8_t type_byte = 0;
    std::uint16_t col = 0xFFFF;
    std::uint16_t row = 0xFFFF;
    std::int8_t sub_x = 0;
    std::int8_t sub_y = 0;
    std::uint8_t facing = 0;      // b0 -> +0x0E
    std::uint8_t frame = 0;       // b2 -> +0x0F
    std::uint8_t detail = 0;      // b3 -> +0x11
    std::uint16_t w0 = 0;         // -> +0x0C (appearance-type row / template word)
    // The M base's per-gang attitude pair (stream +14 / +18 ->
    // +0x18 hostility[4] / +0x1C fear[4]), carried for
    // EVERY M-family record (persons + tag-15 markers). PCORE records have
    // no M base and keep the neutral 128s.
    std::uint8_t hostility[4] = {128, 128, 128, 128};
    std::uint8_t fear[4] = {128, 128, 128, 128};
    // The third per-gang channel (stream +22 -> +0x20, the 0x5A4380
    // getter the intimidate crime gate reads); the M ctor 0x5A1580 zeroes it.
    std::uint8_t crime[4] = {0, 0, 0, 0};
    // The person-stream identity / economy bytes.
    // M base (0x44CC60): +0x3C first-name / +0x3D surname index (stream
    // 26/27), +0x3E/+0x3F home cell (stream 32/33), +0x28 bits 1-4 ethnic
    // group (stream 45). AO2 (0x44A350): +0x80 Intelligence (AO2 byte 10),
    // +0x7E wage paid (4..5), +0x9A wage demanded (12..13). HOODREC tail
    // (0x449F00): +0xC4 carried weapon (tail byte 12).
    std::uint8_t first_name = 0, second_name = 0, ethnic = 0;
    std::uint8_t nick_name = 0;   // T1: +0x70 the nickname index (AO2 byte 1)
    // The +0x24 face bits (stream 34..39) and the +0x28 bit-0
    // gender (stream 44), 0x44CC60 L55-L83.
    std::uint32_t face_bits = 0;
    std::uint8_t gender_bit = 0;
    std::uint8_t home_col = 0, home_row = 0;
    std::uint8_t intelligence = 0;
    std::uint8_t age = 0;     // +0x9D
    std::uint8_t loyalty = 128;   // +0x9C (AO2 byte 14; 128 without the block)
    std::uint32_t flags84 = 0;    // +0x84 as the stream has it (bits)
    std::uint16_t wage = 0, wage_demand = 0;
    std::uint8_t weapon = 0;
    bool has_ao2 = false;         // the AO2 block was walked (person classes)
    // The ten HOODREC skill bytes +0xAC..+0xB5.
    std::array<std::uint8_t, 10> skills{};
    bool has_skills = false;
    bool order_ended = false;     // HOODREC tail byte 11 -> +0xB8 bit 1
    // The tag-31 armory +0x184..+0x198.
    std::array<std::int32_t, 6> lt_armory{};
    std::string team_name;        // UI-TEAMNAME: the tag-31 +352 blob
    // / L1-18: the PCORE packed flag bytes (0x610430): +96 bit 0
    // -> flags96 bit 7 (suppressed), +84 bit 5 -> flags84 bit 2 (mounted).
    bool suppressed = false;
    bool mounted = false;
};

Place13 rd_place13(Cur& r) {
    Place13 p;
    p.facing = r.u8();            // b0
    r.skip(1);                    // b1 (flipped facing)
    p.frame = r.u8();             // b2
    p.w0 = r.u16();
    p.detail = r.u8();            // b3
    p.type_byte = r.u8();
    p.col = r.u16();
    p.row = r.u16();
    p.sub_x = static_cast<std::int8_t>(r.u8());
    p.sub_y = static_cast<std::int8_t>(r.u8());
    return p;
}

void rd_pos6(Cur& r) { r.skip(6); }

// Person core (spec §2.3). Returns id via out-param; anim_id (person +89) is
// the high byte of the first +88 word (inputs).
Place13 rd_pcore(Cur& r, std::uint32_t& id, std::uint8_t* anim_id = nullptr) {
    Place13 p = rd_place13(r);
    r.skip(9);                    // +72..80
    p.mounted = ((r.u8() >> 5) & 1) != 0;      // +84 pack: bit 5 -> bit 2
    const std::uint16_t w88 = r.u16();
    if (anim_id) *anim_id = static_cast<std::uint8_t>(w88 >> 8);
    r.skip(4);                    // +90, +92
    r.skip(1);                    // +94
    p.suppressed = (r.u8() & 1) != 0;          // +96 pack: bit 0 -> bit 7
    r.skip(28);                   // +100..+124
    id = r.u32();                 // +128 global id
    r.skip(48);                   // 12 x 4-byte job slots
    r.skip(4);                    // +296
    const std::uint8_t nn = r.u8();
    r.skip(2u * nn);
    r.skip(1);                    // +36
    rd_pos6(r);                   // +300
    if (r.u8()) {                 // optional errand record
        const std::uint8_t t = r.u8();
        if (t == 2) { rd_pos6(r); r.skip(2); }
    }
    r.skip(1 + 1);                // +320, +324
    std::uint32_t m = r.u32();
    if (m > 1000000) { r.ok = false; return p; }
    while (r.ok && m--) {
        rd_pos6(r);
        const std::uint8_t k = r.u8();
        r.skip(1 + 1 + 4);
        if (k <= 2) r.skip(2);
    }
    r.skip(1);                    // +344
    return p;
}

void rd_blob12(Cur& r) {
    r.skip(8);
    const std::uint32_t len = r.u32();
    r.skip(len);
}

// BLOB12 whose 8-byte header is {u32 w; u32 h} — the gang block-resolution
// bit-grids (and any {w,h,ceil(w*h/8)} mask). Captured instead of skipped.
void rd_grid12(Cur& r, GangBitGrid* g) {
    const std::uint32_t w = r.u32();
    const std::uint32_t h = r.u32();
    const std::uint32_t len = r.u32();
    if (!r.has(len)) { r.ok = false; return; }
    if (g) {
        g->w = w;
        g->h = h;
        g->bits.assign(r.p + r.c, r.p + r.c + len);
    }
    r.skip(len);
}

int gang_of_flags64(std::uint32_t flags64) {
    return static_cast<int>((flags64 >> 13) & 7) - 1;   // 0 none / 1..4 gang+1
}

// The person bytes a walk left on its Place13 (the M base, the
// AO2 block, the HOODREC tail, the tag-31 armory), onto the record. One copy
// for the records of the nested walks (mob_from) and for the top-level
// section-15 records (parse_section15), which used to keep the placement and
// the attitude channels and drop the rest.
void person_bytes_onto(MobileRecord& e, const Place13& p) {
    e.first_name = p.first_name;            // Person bytes
    e.second_name = p.second_name;
    e.nick_name = p.nick_name;              // T1: +0x70
    e.ethnic = p.ethnic;
    e.face_bits = p.face_bits;
    e.gender_bit = p.gender_bit;
    e.home_col = p.home_col;
    e.home_row = p.home_row;
    e.intelligence = p.intelligence;
    e.wage = p.wage;
    e.wage_demand = p.wage_demand;
    e.age = p.age;
    e.loyalty = p.loyalty;                  // AO2 +0x9C
    e.flags84 = p.flags84;                  // AO2 +0x84
    e.weapon = p.weapon;
    e.has_ao2 = p.has_ao2;
    e.lt_armory = p.lt_armory;              // (tag 31)
    e.team_name = p.team_name;              // UI-TEAMNAME (tag 31 +352)
    if (p.has_skills) {                     // The five unnamed
        e.skills_aux = {p.skills[0], p.skills[1], p.skills[2], p.skills[5],
                        p.skills[8]};
        e.has_skills = true;
        e.order_ended = p.order_ended;
    }
}

MobileRecord mob_from(std::uint8_t tag, const Place13& p, std::uint32_t id,
                      int gang) {
    MobileRecord e;
    e.tag = tag;
    e.kind = p.type_byte;   // section-5 class byte (unit subtype / kind)
    e.id = id;
    e.fine_col = p.col;
    e.fine_row = p.row;
    e.sub_x = p.sub_x;
    e.sub_y = p.sub_y;
    e.sprite_row = p.w0;
    e.facing = p.facing;
    e.frame = p.frame;
    e.detail = p.detail;
    for (int g = 0; g < 4; ++g) {           // The attitude pair
        e.hostility[g] = p.hostility[g];
        e.fear[g] = p.fear[g];
        e.crime[g] = p.crime[g];
    }
    person_bytes_onto(e, p);
    e.gang = (gang >= 0 && gang <= 3) ? gang : -1;
    return e;
}

// OTGT walk. `area` (optional) receives blob-A bitmap dims + bytes — the
// caller passes it only for the record's FIRST order (the patrol beat).
struct OrderArea {
    std::uint32_t w = 0, h = 0;
    std::vector<std::uint8_t> bits;
};

void rd_otgt(Cur& r, OrderArea* area = nullptr) {
    r.skip(2);                    // 2 bit-pack bytes -> +8
    r.skip(2 + 2 + 2 + 2);        // idA, idB, word_79D59C, +4
    r.skip(2);                    // +12 +13
    r.skip(r.save ? 4 : 2);       // +28 — DELTA D2 (save = u32)
    r.skip(4);                    // +32 +69 +68 +14
    // Blob A (+36): 8-byte header (u32 w, u32 h) + u32 len + len bytes.
    const std::uint32_t aw = r.u32();
    const std::uint32_t ah = r.u32();
    const std::uint32_t l1 = r.u32();
    const std::size_t astart = r.c;
    r.skip(l1);
    if (area && r.ok && l1 > 0 && l1 <= 4096 &&
        static_cast<std::uint64_t>(aw) * ah <= l1 * 8ull) {
        area->w = aw;
        area->h = ah;
        area->bits.assign(r.p + astart, r.p + astart + l1);
    }
    r.skip(8);                    // blob B header (+48)
    { const std::uint32_t l2 = r.u32(); r.skip(l2); }
    rd_pos6(r); rd_pos6(r);
}

void rd_goalstack(Cur& r, int depth = 0);

// A type-6 goal holds a goal stack of its own. The nesting is
// bounded like rd_orgtree and rd_prop_chain (64 levels; a damaged or hostile
// stream of "01 00 06 ...." otherwise recursed until the stack ran out).
void rd_goal(Cur& r, int depth) {
    const std::uint8_t t = r.u8();
    switch (t) {
        case 1: case 0xC: case 0xF: r.skip(2); break;
        case 2: r.skip(10); break;
        case 3: r.skip(8); break;
        case 4: case 0xE: case 7: case 9: r.skip(2); break;
        case 5: r.skip(3); break;
        case 6: r.skip(8); rd_goalstack(r, depth + 1); break;
        case 8: r.skip(8); break;
        case 0xA: r.skip(10); break;
        case 0xB: r.skip(4); break;
        case 0xD: r.skip(8); break;
        default: break;
    }
    r.skip(1);                    // +4 always last
}

void rd_goalstack(Cur& r, int depth) {
    if (depth > 64) { r.ok = false; return; }
    std::uint16_t nn = r.u16();
    while (r.ok && nn--) rd_goal(r, depth);
}

void rd_order(Cur& r, OrderArea* area = nullptr) {
    rd_otgt(r, area);
    rd_goalstack(r);
}

// The first order's area bitmap is the record's patrol beat (police).
void rd_orderlist(Cur& r, OrderArea* area = nullptr) {
    std::uint32_t nn = r.u32();
    if (nn > 1000000) { r.ok = false; return; }
    bool first = true;
    while (r.ok && nn--) {
        rd_order(r, first ? area : nullptr);
        first = false;
    }
}

// Mobile base M, 48 bytes (spec §2.11). Optional occupier extras
// Stream +14..+21 = hostility/fear[4] arrays,
// stream byte 40 = racket-owner bits (0 none / 1..4 gang+1).
Place13 rd_m48(Cur& r, std::uint32_t& id, std::uint8_t* hostility = nullptr,
               std::uint8_t* fear = nullptr, std::uint8_t* racket = nullptr) {
    Place13 p = rd_place13(r);
    r.skip(1);                    // +68 (stream +13)
    for (int i = 0; i < 4; ++i) {         // stream +14..17
        const std::uint8_t v = r.u8();
        p.hostility[i] = v;
        if (hostility) hostility[i] = v;
    }
    for (int i = 0; i < 4; ++i) {         // stream +18..21
        const std::uint8_t v = r.u8();
        p.fear[i] = v;
        if (fear) fear[i] = v;
    }
    for (int i = 0; i < 4; ++i)           // +0x20 channel, stream +22..25
        p.crime[i] = r.u8();
    p.first_name = r.u8();        // +0x3C (stream 26)
    p.second_name = r.u8();       // +0x3D (stream 27)
    id = r.u32();                 // +64 (stream +28..31)
    p.home_col = r.u8();          // +0x3E home cell x (stream 32)
    p.home_row = r.u8();          // +0x3F home cell y (stream 33)
    {
        // 0x44CC60 L55-L69 - the +0x24 face word, one byte per
        // part: head (& 0x3F), hair << 6 (& 0xC0), eyes << 8 (& 0x700),
        // nose << 11 (& 0x800), mouth << 12 (& 0x7000), bit 15.
        std::uint32_t f = r.u8() & 0x3Fu;
        f |= (static_cast<std::uint32_t>(r.u8()) << 6) & 0xC0u;
        f |= (static_cast<std::uint32_t>(r.u8()) << 8) & 0x700u;
        f |= (static_cast<std::uint32_t>(r.u8()) << 11) & 0x800u;
        f |= (static_cast<std::uint32_t>(r.u8()) << 12) & 0x7000u;
        f |= (static_cast<std::uint32_t>(r.u8()) << 15) & 0x8000u;
        p.face_bits = f;
    }
    {
        const std::uint8_t v = r.u8();    // stream byte 40 = racket owner bits
        if (racket) *racket = v;
    }
    r.skip(3);                    // rest of the +0x24 pack
    p.gender_bit = r.u8() & 1u;   // +0x28 bit 0 = gender (stream 44)
    p.ethnic = static_cast<std::uint8_t>(r.u8() & 0x0F);   // bits 1-4 (stream
                                  // 45; 0x44CC60 L87 `(2*b) & 0x1E`)
    if (r.save) r.skip(1);        // +0x28 pack — DELTA D1 (save = 3 bytes)
    r.skip(1 + 1);                // +76; +0x24 state bits
    return p;
}

Place13 rd_co(Cur& r, std::uint32_t& id, std::uint8_t* anim_id = nullptr) {
    Place13 p = rd_m48(r, id);
    r.skip(1);                    // +88 (anim set)
    const std::uint8_t a89 = r.u8();
    if (anim_id) *anim_id = a89;  // +89 = anim row id
    if (r.u32()) rd_order(r);
    return p;
}

Place13 rd_actor(Cur& r, std::uint32_t& id, std::uint8_t* anim_id = nullptr,
                 std::uint32_t* flags64 = nullptr) {
    Place13 p = rd_co(r, id, anim_id);
    r.skip(4 + 1 + 1);            // +92; +108; +96
    // The 12-byte +0x64 bit-pack; the owner-gang field is bits 13..15
    // (0 = none, 1..4 = gang+1). Reconstructed only when
    // the caller wants it (L1 walkers, depots, spies, the mayor).
    static const std::uint32_t kMask[12] = {1,       2,       0x7C,    0x700,
                                            0x800,   0x1000,  0xE000,  0x10000,
                                            0x20000, 0x40000, 0x80000, 0x300000};
    static const int kShift[12] = {0, 1, 2, 8, 11, 12, 13, 16, 17, 18, 19, 20};
    std::uint32_t f = 0;
    for (int i = 0; i < 12; ++i)
        f |= (static_cast<std::uint32_t>(r.u8()) << kShift[i]) & kMask[i];
    if (flags64) *flags64 = f;
    return p;
}

Place13 rd_ao2(Cur& r, std::uint32_t& id, std::uint32_t& flags84,
               std::uint8_t* anim_id = nullptr) {
    Place13 p = rd_actor(r, id, anim_id);
    r.skip(1);                    // +160
    p.nick_name = r.u8();         // +112 (+0x70) the nickname index (T1; 0x461AF0)
    r.skip(2);                    // +124
    p.wage = r.u16();             // +0x7E wage paid (AO2 4..5)
    flags84 = r.u32();
    p.flags84 = flags84;          // The whole dword (0x44A350)
    p.intelligence = r.u8();      // +0x80 Intelligence (AO2 byte 10)
    r.skip(1);                    // +0x98
    p.wage_demand = r.u16();      // +0x9A wage demanded (AO2 12..13)
    p.loyalty = r.u8();           // +0x9C loyalty (0x44A350 L44)
    p.age = r.u8();               // +0x9D
    r.skip(1);                    // +0xA8
    p.has_ao2 = true;
    rd_orderlist(r);
    return p;
}

Place13 rd_hood(Cur& r, std::uint32_t& id, std::uint32_t& flags84,
                std::uint8_t* anim_id = nullptr, std::uint8_t* stealth = nullptr,
                std::uint8_t* intimidation = nullptr,
                std::uint8_t* firearms = nullptr,
                std::uint8_t* business = nullptr,
                std::uint8_t* organisation = nullptr) {
    Place13 p = rd_ao2(r, id, flags84, anim_id);
    // Skill array +0xAC..+0xB5 (10 bytes): 0 Arson, 1 Fists, 2 Driving,
    // 3 Business, 4 Stealth, 5 Explosives, 6 Intimidation, 7 Firearms,
    // 8 Knives, 9 Organisation.
    for (int i = 0; i < 10; ++i) {
        const std::uint8_t v = r.u8();
        if (i == 3 && business) *business = v;           // +0xAF
        if (i == 4 && stealth) *stealth = v;
        if (i == 6 && intimidation) *intimidation = v;
        if (i == 7 && firearms) *firearms = v;
        if (i == 9 && organisation) *organisation = v;   // +0xB5
        p.skills[static_cast<std::size_t>(i)] = v;        // All ten
    }
    p.has_skills = true;
    r.skip(1);                    // +0xB8 bit 0
    // +0xB8 bit 1 := this byte's bit 0 (0x449F00: `(2 * v11) & 2`): the switch
    // of the fighting set (0x5D7110 case 0xD), set by an order ending.
    p.order_ended = (r.u8() & 1u) != 0;
    p.weapon = r.u8();            // +0xC4 carried weapon (tail 12)
    r.skip(2 + 2);                // +0xC6 / +0xC8
    return p;
}

void rd_pcore_nested(Cur& r, std::size_t& embedded) {
    std::uint32_t dummy;
    (void)rd_pcore(r, dummy);
    ++embedded;
}

void rd_roster(Cur& r, std::size_t& embedded) {
    r.skip(1);                    // flag
    std::uint32_t nA = r.u32();
    if (nA > 100000) { r.ok = false; return; }
    while (r.ok && nA--) { r.skip(1); rd_pcore_nested(r, embedded); }
    std::uint32_t nB = r.u32();
    if (nB > 100000) { r.ok = false; return; }
    while (r.ok && nB--) rd_pcore_nested(r, embedded);
}

// Tagged {12 plain / 13 typed} vehicle PCORE. `out` captures the record
// (kind = typeIdx for tag 13) for callers that keep the vehicle pool.
void rd_tagged_vehicle(Cur& r, std::size_t& embedded, MobileRecord* out = nullptr) {
    const std::uint8_t t = r.u8();
    std::uint8_t type_idx = 0;
    if (t == 13) type_idx = r.u8();
    else if (t != 12) { r.ok = false; return; }
    std::uint32_t id = 0;
    std::uint8_t anim = 0;
    const Place13 p = rd_pcore(r, id, &anim);
    ++embedded;
    if (out && r.ok) {
        *out = mob_from(t, p, id, -1);
        out->kind = (t == 13) ? type_idx : t;
        out->anim_id = anim;
    }
}

Place13 rd_tag17(Cur& r, std::uint32_t& id, std::uint8_t* anim_id = nullptr,
                 OrderArea* area = nullptr, std::uint8_t* stats = nullptr) {
    Place13 p = rd_actor(r, id, anim_id);
    for (int i = 0; i < 4; ++i) {   // +0x70..+0x73 stat quartet (spec §4.2)
        const std::uint8_t v = r.u8();
        if (stats) stats[i] = v;
    }
    rd_orderlist(r, area);
    r.skip(1);
    return p;
}

Place13 rd_tag19(Cur& r, std::uint32_t& id, std::uint8_t* anim_id = nullptr,
                 std::uint8_t* stats = nullptr) {
    Place13 p = rd_actor(r, id, anim_id);
    for (int i = 0; i < 4; ++i) {   // +0x70..+0x73 stat quartet
        const std::uint8_t v = r.u8();
        if (stats) stats[i] = v;
    }
    r.skip(3);                      // +144 nibble packs
    rd_orderlist(r);
    return p;
}

// Owner/Team shared base walk (tags 28 and 31 base; spec §3.3).
// A hood nested in a crew head's lists (the 0x6D3B20 wage bill walks these
// like the gang's own lists). `crew` collects the record when given.
void rd_crew_hood(Cur& r, std::size_t& embedded,
                  std::vector<MobileRecord>* crew) {
    std::uint32_t id = 0, f84 = 0;
    std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
    std::uint8_t bu = 128, og = 128;
    const Place13 p = rd_hood(r, id, f84, &anim, &st, &in, &fi, &bu, &og);
    ++embedded;
    if (crew && r.ok) {
        MobileRecord e = mob_from(29, p, id, static_cast<int>(f84 & 0x1F));
        e.anim_id = anim;
        e.stealth = st;
        e.intimidation = in;
        e.firearms = fi;
        e.business = bu;
        e.organisation = og;
        crew->push_back(std::move(e));
    }
}

Place13 rd_team(Cur& r, std::uint32_t& id, std::uint32_t& flags84, std::size_t& embedded,
                std::uint8_t* anim_id = nullptr, std::uint8_t* stealth = nullptr,
                std::uint8_t* intimidation = nullptr,
                std::uint8_t* firearms = nullptr,
                std::uint8_t* business = nullptr,
                std::uint8_t* organisation = nullptr,
                std::vector<MobileRecord>* crew = nullptr) {
    rd_roster(r, embedded);
    Place13 p = rd_hood(r, id, flags84, anim_id, stealth, intimidation, firearms,
                        business, organisation);
    r.skip(12);                   // +308/+312/+316
    std::uint32_t nn = r.u32();
    if (nn > 100000) { r.ok = false; return p; }
    while (r.ok && nn--) rd_crew_hood(r, embedded, crew);
    rd_orderlist(r);
    r.skip(1);                    // +336 bitpack
    return p;
}

// Tag 31 = ScheduledOrg (sub_44AFB0): Team base + schedule tail (resolved from
// the pristine exe: off_77E848+0x20 -> 0x40950C -> 0x44AFB0).
Place13 rd_scheduled_org(Cur& r, std::uint32_t& id, std::uint32_t& flags84,
                         std::size_t& embedded, std::uint8_t* anim_id = nullptr,
                         std::uint8_t* stealth = nullptr,
                         std::uint8_t* intimidation = nullptr,
                         std::uint8_t* firearms = nullptr,
                         std::uint8_t* business = nullptr,
                         std::uint8_t* organisation = nullptr,
                         std::vector<MobileRecord>* crew = nullptr) {
    Place13 p = rd_team(r, id, flags84, embedded, anim_id, stealth, intimidation,
                        firearms, business, organisation, crew);
    const std::uint32_t n_slots = r.u32();    // +576
    r.skip(4);                                // +580
    if (n_slots > 100000) { r.ok = false; return p; }
    for (std::uint32_t s = 0; r.ok && s < n_slots; ++s) {
        for (int t = 0; t < kTimeSlots; ++t) {
            if (r.u32()) r.skip(4);           // hourly entity ref
        }
        if (r.u32()) r.skip(4);               // rec+8
        r.skip(1 + 2 + 2 + 1 + 1);            // +12,+14,+16,+18,+19
    }
    r.skip(1 + 1 + 4);                        // +376, +377, +372
    // +388..+412 = the lieutenant armory dwords
    // +0x184..+0x198 (0x44AFB0 L283-295) + the +0x19C dword (skipped).
    for (int k = 0; k < 6; ++k) p.lt_armory[static_cast<std::size_t>(k)] = static_cast<std::int32_t>(r.u32());
    r.skip(4);
    r.skip(4);                                // +636
    r.skip(4 + 4);                            // +360, +364
    { const std::uint32_t ln = r.u32(); r.skip(ln); }   // +368-sized blob
    {   // +352: the team name (UI-TEAMNAME, U8), a NUL-terminated string blob
        const std::uint32_t ln = r.u32();
        std::string nm;
        for (std::uint32_t k = 0; k < ln && r.ok; ++k) {
            const char ch = static_cast<char>(r.u8());
            if (ch == '\0') {
                r.skip(ln - k - 1);
                break;
            }
            nm += ch;
        }
        p.team_name = nm;
    }
    for (int lst = 0; lst < 2; ++lst) {       // two 0x74 schedule-order lists
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return p; }
        while (r.ok && nn--) { rd_otgt(r); r.skip(6 * 4); }
    }
    for (int lst = 0; lst < 2; ++lst) {       // two hood lists
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return p; }
        while (r.ok && nn--) rd_crew_hood(r, embedded, crew);
    }
    {                                          // Owner list (tag-28 walks)
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return p; }
        while (r.ok && nn--) {
            std::uint32_t d1, d2;
            (void)rd_team(r, d1, d2, embedded);
            ++embedded;
        }
    }
    {                                          // tagged 12/13 list
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return p; }
        while (r.ok && nn--) rd_tagged_vehicle(r, embedded);
    }
    r.skip(4 + 4 + 4);                         // +380, +384, dword_79BE28
    return p;
}

// ---- save-only walks (tags 26/27 helpers exist in the dispatch; these are
// the section-15-embedded org singletons) ----

void rd_spec26(Cur& r, std::size_t& embedded,
               MobileRecord* out = nullptr) {    // accountant (0x110)
    std::uint32_t id, f84;
    std::uint8_t anim = 0;
    const Place13 p = rd_ao2(r, id, f84, &anim);
    ++embedded;
    if (out) {
        *out = mob_from(26, p, id, static_cast<int>(f84 & 0x1F));
        out->kind = 26;
        out->anim_id = anim;
    }
    r.skip(64 + 1 + 4 + 1);
    rd_orderlist(r);
    if (r.u32()) rd_tagged_vehicle(r, embedded);
}

void rd_spec27(Cur& r, std::size_t& embedded,
               MobileRecord* out = nullptr) {    // lawyer (0x128)
    std::uint32_t id, f84;
    std::uint8_t anim = 0;
    const Place13 p = rd_ao2(r, id, f84, &anim);
    ++embedded;
    if (out) {
        *out = mob_from(27, p, id, static_cast<int>(f84 & 0x1F));
        out->kind = 27;
        out->anim_id = anim;
    }
    r.skip(8);
    std::uint32_t n1 = r.u32();
    if (n1 > 100000) { r.ok = false; return; }
    while (r.ok && n1--) { r.skip(4); rd_otgt(r); }
    std::uint32_t n2 = r.u32();
    if (n2 > 100000) { r.ok = false; return; }
    r.skip(8ull * n2);
    rd_orderlist(r);
    if (r.u32()) rd_tagged_vehicle(r, embedded);
}

void rd_crimrec(Cur& r) {         // 0x48 criminal record (sub_723100)
    rd_pos6(r);
    r.skip(1 + 4 + 3 + 4 + 1 + 4 + 1 + 1);
}

void rd_queue_rec(Cur& r) {       // dispatch-queue entry {u8; u32; u32; Pos6}
    r.skip(1 + 8);
    rd_pos6(r);
}

void rd_rec5c(Cur& r) {           // gang tail 0x5C record — DELTA D5
    r.skip(4 + 4 + 1 + 4 + 1);
    std::uint32_t m = r.u32();
    if (m > 100000) { r.ok = false; return; }
    while (r.ok && m--) rd_pos6(r);
}

void rd_orgtree(Cur& r, int depth = 0, std::size_t* nodes = nullptr) {
    if (depth > 64) { r.ok = false; return; }
    r.skip(12 + 3 + 8);
    const std::uint8_t nk = r.u8();
    if (nodes) ++*nodes;
    for (std::uint8_t i = 0; r.ok && i < nk; ++i) rd_orgtree(r, depth + 1, nodes);
}

// Nested law-enforcement walks. `out` (optional) collects the flattened
// records so parse_section10 can expose the shipped force as data.
void rd_tag17_nested(Cur& r, std::size_t& embedded,
                     std::vector<MobileRecord>* out = nullptr,
                     std::uint8_t tag = 17, bool with_area = false) {
    OrderArea area;
    std::uint32_t id = 0;
    std::uint8_t anim = 0;
    std::uint8_t stats[4] = {0, 0, 0, 0};
    const Place13 p = rd_tag17(r, id, &anim, with_area ? &area : nullptr, stats);
    ++embedded;
    if (out && r.ok) {
        MobileRecord e = mob_from(tag, p, id, -1);
        e.anim_id = anim;
        e.police_stats = {stats[0], stats[1], stats[2], stats[3]};
        e.area_w = area.w;
        e.area_h = area.h;
        e.area_bits = std::move(area.bits);
        out->push_back(std::move(e));
    }
}

void rd_tag19_nested(Cur& r, std::size_t& embedded,
                     std::vector<MobileRecord>* out = nullptr,
                     std::uint8_t tag = 19) {
    std::uint32_t id = 0;
    std::uint8_t anim = 0;
    std::uint8_t stats[4] = {0, 0, 0, 0};
    const Place13 p = rd_tag19(r, id, &anim, stats);
    ++embedded;
    if (out && r.ok) {
        MobileRecord e = mob_from(tag, p, id, -1);
        e.anim_id = anim;
        e.police_stats = {stats[0], stats[1], stats[2], stats[3]};
        out->push_back(std::move(e));
    }
}

void rd_tag18_nested(Cur& r, std::size_t& embedded,
                     Section10Force* cap = nullptr) {
    // Squad lead (a tag-17 walk carrying the beat-area order), then the
    // squad's constables, then the optional patrol car.
    rd_tag17_nested(r, embedded, cap ? &cap->sergeants : nullptr, 18, true);
    std::uint32_t m = r.u32();
    if (m > 100000) { r.ok = false; return; }
    while (r.ok && m--)
        rd_tag17_nested(r, embedded, cap ? &cap->squad_constables : nullptr);
    if (r.u32()) {
        rd_tagged_vehicle(r, embedded);
        if (cap) ++cap->squad_vehicles;
    }
}

void rd_tag20_nested(Cur& r, std::size_t& embedded,
                     Section10Force* cap = nullptr) {
    rd_tag19_nested(r, embedded, cap ? &cap->fbi_agents : nullptr, 20);
    std::uint32_t m = r.u32();
    if (m > 100000) { r.ok = false; return; }
    while (r.ok && m--)
        rd_tag19_nested(r, embedded, cap ? &cap->fbi_staff : nullptr);
    if (r.u32()) {
        rd_tagged_vehicle(r, embedded);
        if (cap) ++cap->squad_vehicles;
    }
}

// Tag 30 / gang-command body (sub_6CCD60 save / sub_4474A0 scenario;
// DELTAS D3a/D3b/D4/D5). Also the sections 6-9 body. `d` (optional)
// captures every authored field at its TRUE stream position — this is the
// exact walk that replaced the old grid-anchor cash/name heuristic
// (18_scenario_files §6 item 4).
void rd_gangcommand(Cur& r, std::size_t& embedded, GangDetail* d = nullptr) {
    if (d) {                      // 3 x 14-char names
        d->boss_first = r.strz(14);
        d->boss_last = r.strz(14);
        d->boss_nick = r.strz(14);
    } else {
        r.skip(42);
    }
    {                             // HQ tile records (2 x Pos6)
        const std::int16_t hc = r.s16();
        const std::int16_t hr = r.s16();
        r.skip(2);
        // NEW-HQ: the second record's words 0 / 1, the hideaway +0x2D6 / +0x2D8.
        const std::int16_t sc = r.s16();
        const std::int16_t sr = r.s16();
        r.skip(2);
        if (d) {
            d->hq_col = hc;
            d->hq_row = hr;
            d->hideaway_col = sc;
            d->hideaway_row = sr;
        }
    }
    r.skip(244);                  // stat block
    for (int i = 0; i < 6; ++i) { // 6 budget dwords @+298
        const std::int32_t v = r.s32();
        if (d) d->budgets[static_cast<std::size_t>(i)] = v;
    }
    if (r.save) r.skip(1);        // +1308 — DELTA D3a
    r.skip(8);                    // +1420/+1424
    {                             // +1227..+1229 runtime latches (retail-save
        const std::uint8_t runs = r.u8();      // import lane; 0 in stock)
        const std::uint8_t mayor = r.u8();
        const std::uint8_t conv = r.u8();
        if (d) {
            d->runs_for_office = runs;
            d->is_mayor = mayor;
            d->convicted = conv;
        }
    }
    for (int i = 0; i < 5; ++i) { // +1232..+1248: the HoF baseline dwords
        const std::int32_t v = r.s32();   // (kills/blocks/members/wealth/
        if (d) d->hof_base[static_cast<std::size_t>(i)] = v;   // crime bases
    }
    if (r.save) r.skip(4);        // +2096 — DELTA D3b
    {                             // +1260 the newspaper milestone latches
        const std::uint32_t nl = r.u32();   // (0x59BE10/0x59C1B0/
        if (d) d->news_latch = nl;          //  0x59C6B0/0x59CB10 bits)
    }
    {                             // +1256 weeksGoneStraight
        const std::uint32_t sw = r.u32();
        if (d) d->straight_weeks = sw;
    }
    r.skip(16);                   // +1428
    {
        const bool acct = r.u32() != 0;           // accountant (0x110)
        if (d) d->has_accountant = acct;
        if (acct) rd_spec26(r, embedded, d ? &d->accountant : nullptr);
        const bool lawyer = r.u32() != 0;         // lawyer (0x128)
        if (d) d->has_lawyer = lawyer;
        if (lawyer) rd_spec27(r, embedded, d ? &d->lawyer : nullptr);
    }
    r.skip(4);                    // field_1168 (the 7F7F7F7F sentinel dword)
    for (int i = 0; i < 4; ++i) { // gang+1211 per-rival stance/at-war words
        const std::uint32_t v = r.u32();
        if (d) d->war[static_cast<std::size_t>(i)] = v;
    }
    for (int i = 0; i < 7; ++i) { // gang+1204 personality bytes (+0x4B4)
        const std::uint8_t v = r.u8();
        if (d) d->profile[static_cast<std::size_t>(i)] = v;
    }
    {                             // gang+0x514/+0x518/+0x528
        const std::int32_t money = r.s32();
        const std::int32_t reserve = r.s32();
        const std::int32_t members = r.s32();
        if (d) {
            d->cash = money;
            d->reserve_cash = reserve;
            d->member_count = members;
        }
    }
    for (int i = 0; i < 16; ++i) {    // gang+0x52C (+1324) per-gang heat
        const std::uint8_t v = r.u8();
        if (d) d->heat[static_cast<std::size_t>(i)] = v;
    }
    r.skip(4);                    // +2078
    for (int i = 0; i < 9; ++i) {     // +1264..+1284 weekly ledger rows
        const std::int32_t v = r.s32();
        if (d) d->ledger[static_cast<std::size_t>(i)] = v;
    }
    r.skip(4 + 16);               // +2092; +1312/+1316/+2084/+2088
    rd_grid12(r, d ? &d->grid_a : nullptr);   // 3 block-resolution bit-grids
    rd_grid12(r, d ? &d->grid_b : nullptr);
    rd_grid12(r, d ? &d->grid_c : nullptr);
    {
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        if (d) d->id_pairs = nn;
        r.skip(8ull * nn);        // id-pair CList
    }
    {                             // @+700: the char[20] display name
        if (d) d->display_name = r.strz(20);
        else r.skip(20);
    }
    rd_roster(r, embedded);
    {
        std::uint32_t id, f84;    // boss person (AO2)
        std::uint8_t anim = 0;
        const Place13 p = rd_ao2(r, id, f84, &anim);
        ++embedded;
        if (d) {
            d->boss = mob_from(30, p, id, static_cast<int>(f84 & 0x1F));
            d->boss.kind = 30;
            d->boss.anim_id = anim;
        }
    }
    {                             // +248 the gang-index byte (0x61FCA0
        const std::uint8_t gi = r.u8();   // "protected by g" compares it)
        if (d) d->gang_index = gi;
    }
    for (int lst = 0; lst < 2 && r.ok; ++lst) {   // lieutenant lists
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) {
            std::uint32_t id, f84;
            std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
            std::uint8_t bu = 128, og = 128;
            std::vector<MobileRecord> crew;
            const Place13 p =
                rd_scheduled_org(r, id, f84, embedded, &anim, &st, &in, &fi,
                                 &bu, &og, d ? &crew : nullptr);
            ++embedded;
            if (d && r.ok) {
                MobileRecord e = mob_from(31, p, id, static_cast<int>(f84 & 0x1F));
                e.anim_id = anim;
                e.stealth = st;
                e.intimidation = in;
                e.firearms = fi;
                e.business = bu;
                e.organisation = og;
                d->lieutenants.push_back(std::move(e));
                for (MobileRecord& h : crew)
                    d->crew_hoods.push_back({d->lieutenants.size() - 1, std::move(h)});
            }
        }
        // U17 (ROSTER-B): the first list ends here (+0xFC; the second is +0x11C).
        if (d && lst == 0) d->lieutenants_first = d->lieutenants.size();
    }
    {
        std::uint32_t nn = r.u32();               // owner list (Team walks)
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) {
            std::uint32_t id, f84;
            std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
            std::uint8_t bu = 128, og = 128;
            const Place13 p = rd_team(r, id, f84, embedded, &anim, &st, &in,
                                      &fi, &bu, &og);
            ++embedded;
            if (d && r.ok) {
                MobileRecord e = mob_from(28, p, id, static_cast<int>(f84 & 0x1F));
                e.anim_id = anim;
                e.stealth = st;
                e.intimidation = in;
                e.firearms = fi;
                e.business = bu;
                e.organisation = og;
                d->owners.push_back(std::move(e));
            }
        }
    }
    for (int lst = 0; lst < 2 && r.ok; ++lst) {   // hood lists
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) {
            std::uint32_t id, f84;
            std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
            std::uint8_t bu = 128, og = 128;
            const Place13 p =
                rd_hood(r, id, f84, &anim, &st, &in, &fi, &bu, &og);
            ++embedded;
            if (d && r.ok) {
                MobileRecord e = mob_from(29, p, id, static_cast<int>(f84 & 0x1F));
                e.anim_id = anim;
                e.stealth = st;
                e.intimidation = in;
                e.firearms = fi;
                e.business = bu;
                e.organisation = og;
                d->hoods.push_back(std::move(e));
            }
        }
    }
    {
        std::uint32_t nn = r.u32();               // mixed reserve — DELTA D4
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) {
            const std::uint8_t t = r.u8();
            std::uint32_t id, f84;
            MobileRecord rec;
            bool got = false;
            if (t == 26) {
                rd_spec26(r, embedded, d ? &rec : nullptr);
                got = d != nullptr;
            } else if (t == 27) {
                rd_spec27(r, embedded, d ? &rec : nullptr);
                got = d != nullptr;
            } else if (t == 29) {
                std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
                std::uint8_t bu = 128, og = 128;
                const Place13 p =
                    rd_hood(r, id, f84, &anim, &st, &in, &fi, &bu, &og);
                ++embedded;
                if (d) {
                    rec = mob_from(29, p, id, static_cast<int>(f84 & 0x1F));
                    rec.anim_id = anim;
                    rec.stealth = st;
                    rec.intimidation = in;
                    rec.firearms = fi;
                    rec.business = bu;
                    rec.organisation = og;
                    got = true;
                }
            } else if (t == 28 && r.save) {
                const Place13 p = rd_team(r, id, f84, embedded);
                ++embedded;
                if (d) { rec = mob_from(28, p, id, static_cast<int>(f84 & 0x1F)); got = true; }
            } else if (t == 31 && r.save) {
                const Place13 p = rd_scheduled_org(r, id, f84, embedded);
                ++embedded;
                if (d) { rec = mob_from(31, p, id, static_cast<int>(f84 & 0x1F)); got = true; }
            } else {
                r.ok = false;
                return;
            }
            if (got && r.ok) d->reserve.push_back(std::move(rec));
        }
    }
    {
        std::uint32_t nn = r.u32();               // vehicles
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) {
            MobileRecord v;
            rd_tagged_vehicle(r, embedded, d ? &v : nullptr);
            if (d && r.ok) d->vehicles.push_back(std::move(v));
        }
    }
    {
        std::uint32_t nn = r.u32();               // id list
        if (nn > 100000) { r.ok = false; return; }
        if (d) d->id_refs = nn;
        r.skip(4ull * nn);
    }
    {
        std::uint32_t nn = r.u32();               // 0x5C records — DELTA D5
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) rd_rec5c(r);
    }
    if (r.u32()) rd_orgtree(r, 0, d ? &d->org_tree_nodes : nullptr);
    r.skip(61 + 4);               // @+848; +844
}

// GANG-STATS block (sections 6-9 tail): u32 x 26 counters, then a mixed
// person list {u8 kind 8..13; person walk; u8; u32; u8}.
void rd_gang_stats(Cur& r, std::size_t& embedded, GangDetail* d = nullptr) {
    for (int i = 0; i < 26; ++i) {
        const std::int32_t v = r.s32();
        if (d) d->stats[static_cast<std::size_t>(i)] = v;
    }
    std::uint32_t n = r.u32();
    if (n > 100000) { r.ok = false; return; }
    if (d) d->stats_people = n;
    while (r.ok && n--) {
        const std::uint8_t k = r.u8();
        std::uint32_t id;
        if (k == 8) {
            (void)rd_pcore(r, id);
            r.skip(1);
        } else if (k == 9) {
            (void)rd_pcore(r, id);
            r.skip(12 + 4 + 3 + 8 + 1);
            for (int j = 0; j < 4; ++j) rd_pcore_nested(r, embedded);
        } else if (k >= 10 && k <= 12) {
            (void)rd_pcore(r, id);
        } else if (k == 13) {
            r.skip(1);
            (void)rd_pcore(r, id);
        } else {
            r.ok = false;
            return;
        }
        r.skip(1 + 4 + 1);
    }
}

// Tag 33 — police department (sub_56E770 save / sub_44D4F0 scenario; D7).
// `cap` (optional) collects the shipped-force records (parse_section10).
void rd_police33(Cur& r, std::size_t& embedded, Section10Force* cap = nullptr) {
    rd_roster(r, embedded);
    {
        std::uint32_t id;
        std::uint8_t anim = 0;
        const Place13 p = rd_actor(r, id, &anim);
        ++embedded;
        if (cap) {
            cap->police_head = mob_from(33, p, id, -1);
            cap->police_head.anim_id = anim;
        }
    }
    rd_pos6(r);
    r.skip(16);                   // name
    {
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) rd_crimrec(r);
    }
    const int n_squad = r.save ? 5 : 4;   // DELTA D7
    for (int lst = 0; lst < n_squad && r.ok; ++lst) {
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) rd_tag18_nested(r, embedded, cap);
    }
    {
        std::uint32_t nn = r.u32();   // constables
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--)
            rd_tag17_nested(r, embedded, cap ? &cap->constables : nullptr);
    }
    {
        std::uint32_t nn = r.u32();   // vehicles
        if (nn > 100000) { r.ok = false; return; }
        if (cap) cap->police_vehicles = nn;
        while (r.ok && nn--) rd_tagged_vehicle(r, embedded);
    }
    for (int q = 0; q < kTimeSlots && r.ok; ++q) {   // dispatch queues
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        if (cap) cap->queue_depths[static_cast<std::size_t>(q)] = nn;
        while (r.ok && nn--) rd_queue_rec(r);
    }
}

// Tag 34 — FBI department (sub_4F4DD0 save / sub_4467F0 scenario).
void rd_fbi34(Cur& r, std::size_t& embedded, Section10Force* cap = nullptr) {
    rd_roster(r, embedded);
    {
        std::uint32_t id;
        std::uint8_t anim = 0;
        const Place13 p = rd_actor(r, id, &anim);
        ++embedded;
        if (cap) {
            cap->fbi_head = mob_from(34, p, id, -1);
            cap->fbi_head.anim_id = anim;
        }
    }
    rd_pos6(r);
    r.skip(12 + 16 + 32 + 4);
    {
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) rd_crimrec(r);
    }
    {
        std::uint32_t nn = r.u32();   // agent squads (tag-20)
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--) rd_tag20_nested(r, embedded, cap);
    }
    {
        std::uint32_t nn = r.u32();   // loose staff (tag-19)
        if (nn > 100000) { r.ok = false; return; }
        while (r.ok && nn--)
            rd_tag19_nested(r, embedded, cap ? &cap->fbi_staff : nullptr);
    }
    {
        std::uint32_t nn = r.u32();
        if (nn > 100000) { r.ok = false; return; }
        if (cap) cap->fbi_vehicles = nn;
        while (r.ok && nn--) rd_tagged_vehicle(r, embedded);
    }
}

}  // namespace

Section15 parse_section15(const Bytes& payload, bool save_dialect) {
    Section15 out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;
    std::uint32_t n = r.u32();
    // The count is checked against what the payload can hold
    // before anything is reserved. The shortest top-level record is a tag
    // byte and a PLACE13 (14 bytes, tags 1-3); a larger count fails the walk
    // below in any case, and used to reserve up to 2,000,000 records first.
    if (!r.ok || n > 2000000 || n > (payload.size() - r.c) / 14) return out;
    out.records.reserve(n);

    for (std::uint32_t i = 0; r.ok && i < n; ++i) {
        const std::uint8_t tag = r.u8();
        MobileRecord e;
        e.tag = tag;
        e.kind = tag;
        Place13 p;
        std::uint32_t f84 = 0;
        switch (tag) {
            case 1: case 2: case 3:
                p = rd_place13(r); break;
            case 7:
                p = rd_place13(r); r.skip(1); break;
            case 8:
                p = rd_pcore(r, e.id); e.line = r.u8(); break;
            case 9:
                p = rd_pcore(r, e.id);
                r.skip(12 + 4 + 3 + 8 + 1);
                for (int k = 0; k < 4; ++k) rd_pcore_nested(r, out.embedded);
                break;
            case 11: case 12:
                p = rd_pcore(r, e.id, &e.anim_id); break;
            case 13:
                e.kind = r.u8();               // typeIdx -> +356
                p = rd_pcore(r, e.id, &e.anim_id);
                break;
            case 15:                            // Marker15: plain M base (scenario path)
                p = rd_m48(r, e.id, e.hostility, e.fear, &e.racket_owner);
                break;
            case 16: case 25:
                p = rd_actor(r, e.id, &e.anim_id); break;
            case 17: {
                OrderArea area;
                p = rd_tag17(r, e.id, &e.anim_id, &area, e.police_stats.data());
                e.area_w = area.w; e.area_h = area.h;
                e.area_bits = std::move(area.bits);
                break;
            }
            case 18: {
                OrderArea area;
                p = rd_tag17(r, e.id, &e.anim_id, &area, e.police_stats.data());
                e.area_w = area.w; e.area_h = area.h;
                e.area_bits = std::move(area.bits);
                std::uint32_t m = r.u32();
                if (m > 100000) { r.ok = false; break; }
                while (r.ok && m--) {
                    std::uint32_t d;
                    (void)rd_tag17(r, d);
                    ++out.embedded;
                }
                if (r.u32()) rd_tagged_vehicle(r, out.embedded);
                break;
            }
            case 19:
                p = rd_tag19(r, e.id, &e.anim_id, e.police_stats.data());
                break;
            case 20: {
                p = rd_tag19(r, e.id, &e.anim_id, e.police_stats.data());
                std::uint32_t m = r.u32();
                if (m > 100000) { r.ok = false; break; }
                while (r.ok && m--) {
                    std::uint32_t d;
                    (void)rd_tag19(r, d);
                    ++out.embedded;
                }
                if (r.u32()) rd_tagged_vehicle(r, out.embedded);
                break;
            }
            case 21:
                p = rd_actor(r, e.id); r.skip(16 + 1); break;
            case 22:
                p = rd_actor(r, e.id); r.skip(1 + 16); break;
            case 24:
                p = rd_actor(r, e.id); rd_pos6(r); rd_blob12(r); r.skip(4); break;
            case 26: {
                p = rd_ao2(r, e.id, f84, &e.anim_id); e.gang = static_cast<int>(f84 & 0x1F);
                r.skip(64 + 1 + 4 + 1);
                rd_orderlist(r);
                if (r.u32()) rd_tagged_vehicle(r, out.embedded);
                break;
            }
            case 27: {
                p = rd_ao2(r, e.id, f84, &e.anim_id); e.gang = static_cast<int>(f84 & 0x1F);
                r.skip(8);
                std::uint32_t n1 = r.u32();
                if (n1 > 100000) { r.ok = false; break; }
                while (r.ok && n1--) { r.skip(4); rd_otgt(r); }
                std::uint32_t n2 = r.u32();
                if (n2 > 100000) { r.ok = false; break; }
                r.skip(8ull * n2);
                rd_orderlist(r);
                if (r.u32()) rd_tagged_vehicle(r, out.embedded);
                break;
            }
            case 28:
                p = rd_team(r, e.id, f84, out.embedded, &e.anim_id,
                            &e.stealth, &e.intimidation, &e.firearms,
                            &e.business, &e.organisation);
                e.gang = static_cast<int>(f84 & 0x1F);
                break;
            case 29:
                p = rd_hood(r, e.id, f84, &e.anim_id, &e.stealth, &e.intimidation,
                            &e.firearms, &e.business, &e.organisation);
                e.gang = static_cast<int>(f84 & 0x1F);
                break;
            case 30:                            // gang command (save dialect)
                rd_gangcommand(r, out.embedded);
                break;
            case 31:
                p = rd_scheduled_org(r, e.id, f84, out.embedded, &e.anim_id,
                                     &e.stealth, &e.intimidation, &e.firearms,
                                     &e.business, &e.organisation);
                e.gang = static_cast<int>(f84 & 0x1F);
                break;
            case 32:
                rd_roster(r, out.embedded);
                p = rd_actor(r, e.id);
                r.skip(4);
                break;
            case 35: {
                p = rd_actor(r, e.id);
                rd_blob12(r); rd_pos6(r);
                std::uint32_t m = r.u32();
                if (m > 100000) { r.ok = false; break; }
                while (r.ok && m--) {
                    std::uint32_t d;
                    (void)rd_actor(r, d);
                    ++out.embedded;
                }
                r.skip(4);
                break;
            }
            case 33:                            // police department (save dialect)
                rd_police33(r, out.embedded);
                break;
            case 34:                            // FBI department (save dialect)
                rd_fbi34(r, out.embedded);
                break;
            case 36:
                p = rd_actor(r, e.id);
                r.skip(4 + 4 + 1);
                for (int k = 0; k < 4; ++k) rd_pos6(r);
                if (r.save) r.skip(1);   // +154 — DELTA D14 (save only)
                break;
            default:                            // 0,4,5,6,10,14,23,>36
                r.ok = false;
                break;
        }
        if (!r.ok) break;
        for (int g = 0; g < 4; ++g) {       // The attitude pair
            e.hostility[g] = p.hostility[g];
            e.fear[g] = p.fear[g];
            e.crime[g] = p.crime[g];
        }
        e.suppressed = p.suppressed;        // / L1-18 (PCORE only)
        e.mounted = p.mounted;
        // (sweep E2-5): the person bytes of the record's own walk. The
        // readers are the nested records' (M base 0x44CC60, AO2 0x44A350,
        // HOODREC 0x449F00, the tag-31 armory 0x44AFB0), so a constable, a
        // sergeant and a gang unit on the city's mobile list carry their name
        // indices, face, home, wage, skills and the +0xB8 order-ended bit as
        // authored. A record whose walk has none of them copies the defaults.
        person_bytes_onto(e, p);
        e.fine_col = p.col;
        e.fine_row = p.row;
        e.sub_x = p.sub_x;
        e.sub_y = p.sub_y;
        e.sprite_row = p.w0;
        e.facing = p.facing;
        e.frame = p.frame;
        e.detail = p.detail;
        out.records.push_back(e);
    }

    if (r.ok) {                                 // trailing NameSet list
        std::uint32_t n2 = r.u32();
        if (n2 > 100000) r.ok = false;
        out.name_sets = n2;
        while (r.ok && n2--) {
            for (int k = 0; k < 6; ++k) {
                const std::uint8_t len = r.u8();
                r.skip(len);
            }
            r.skip(4);
        }
    }

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) {
        out.records.clear();
        out.embedded = 0;
        out.name_sets = 0;
    }
    return out;
}

namespace {

// L3 street-prop record chain: PLACE13 + 8 bytes + optional next link.
void rd_prop_chain(Cur& r, int depth = 0) {
    if (depth > 64) { r.ok = false; return; }
    (void)rd_place13(r);
    r.skip(8);
    if (r.u32()) rd_prop_chain(r, depth + 1);
}

}  // namespace

// Section-5 full walk (sub-lists 1-8 + mayor tail; 18_scenario_files §5).
// Same walkers as section 15 — the sub-list records ARE the section-15 record
// classes stored on the city's own lists instead of the master mobile list.
Section5 parse_section5(const Bytes& payload, bool save_dialect) {
    Section5 out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;

    // L1: tagged {16 walker / 24 civic building} actors (2000 per stock file),
    // kept in FILE ORDER (the entity store is positional for the save format).
    std::uint32_t n = r.u32();
    // As in parse_section15. The shortest L1 record is a tag
    // byte and an order-less ACTOR walk (1 + 48 + 6 + 6 + 12 = 73 bytes).
    if (!r.ok || n > 2000000 || n > (payload.size() - r.c) / 73) return out;
    out.l1.reserve(n);
    for (std::uint32_t i = 0; r.ok && i < n; ++i) {
        const std::uint8_t tag = r.u8();
        std::uint32_t id = 0, f64 = 0;
        std::uint8_t anim = 0;
        if (tag == 16) {
            const Place13 p = rd_actor(r, id, &anim, &f64);
            MobileRecord e = mob_from(16, p, id, gang_of_flags64(f64));
            e.anim_id = anim;
            out.l1.push_back(std::move(e));
        } else if (tag == 24) {
            const Place13 p = rd_actor(r, id, &anim, &f64);
            // +0x70/+0x72 cell words + +0x74/+0x75 (the class-24 load 0x468BE0
            // -> 0x6062F0: 2, 2, 1, 1 bytes). S36: 0x4692D0 centres the weekly
            // opinion spread on the +0x70/+0x72 cell.
            const auto ax = static_cast<std::int16_t>(r.u16());
            const auto ay = static_cast<std::int16_t>(r.u16());
            r.skip(2);
            rd_blob12(r);       // roster blob -> +0x78
            r.skip(4);          // +0x88
            MobileRecord e = mob_from(24, p, id, gang_of_flags64(f64));
            e.anchor_col = ax;
            e.anchor_row = ay;
            out.l1.push_back(std::move(e));
        } else {
            r.ok = false;       // engine hard-fails; so do we
        }
    }

    // L2: tag-36 HQ-patrol spies (3 per stock file).
    std::uint32_t n2 = r.u32();
    if (n2 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n2; ++i) {
        std::uint32_t id = 0, f64 = 0;
        const Place13 p = rd_actor(r, id, nullptr, &f64);
        SpyRecord s;   // The 0x630D80 tail
        const std::uint32_t w0 = r.u32();
        s.wp_index = static_cast<std::uint16_t>(w0 & 0xFFFF);
        s.b99 = static_cast<std::uint8_t>((w0 >> 16) & 0xFF);
        if (s.b99 == 0) s.b99 = 1;
        s.slot = r.u32();
        s.b98 = r.u8();
        for (SpyWaypoint& w : s.wp) {   // 0x6062F0 x4
            w.col = r.u16();
            w.row = r.u16();
            w.sub_x = r.u8();
            w.sub_y = r.u8();
        }
        if (r.save) s.b9a = r.u8();  // DELTA D14
        s.base = mob_from(36, p, id, gang_of_flags64(f64));
        out.spies.push_back(s);
    }

    // L3: street props (chained records; visual only — counted, not kept).
    std::uint32_t n3 = r.u32();
    if (n3 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n3; ++i) {
        (void)rd_place13(r);
        r.skip(8);
        if (r.u32()) rd_prop_chain(r);
        r.skip(8);
        if (r.u32()) rd_prop_chain(r);
        if (r.u32()) rd_prop_chain(r);
        ++out.props;
    }

    // L4: the four class-35 NEWSPAPER organisations ((1);
    // ctor 0x6EF0A0, reader 0x6EF380 — the city+0x44 list; NOT gang supply
    // depots): ACTOR + BLOB12 (+0xBC quadrant BitGrid) + Pos6 (+0xCC..+0xD1
    // = the office's fine cell, 0x6EF3CA) + n x tag-25 sub-entities + u32.
    std::uint32_t n4 = r.u32();
    if (n4 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n4; ++i) {
        std::uint32_t id = 0, f64 = 0;
        const Place13 p = rd_actor(r, id, nullptr, &f64);
        GangBitGrid area;                                           // +0xBC
        rd_grid12(r, &area);
        const std::int16_t ox = static_cast<std::int16_t>(r.u16());   // +0xCC
        const std::int16_t oy = static_cast<std::int16_t>(r.u16());   // +0xCE
        r.skip(2);                                                  // sub x/y
        std::uint32_t m = r.u32();
        if (m > 100000) { r.ok = false; break; }
        std::vector<MobileRecord> walkers;
        while (r.ok && m--) {
            std::uint32_t d = 0;
            std::uint8_t anim = 0;
            const Place13 wp = rd_actor(r, d, &anim);
            MobileRecord w = mob_from(25, wp, d, -1);
            w.anim_id = anim;
            walkers.push_back(std::move(w));
        }
        r.skip(4);
        MobileRecord org = mob_from(35, p, id, gang_of_flags64(f64));
        org.office_col = ox;
        org.office_row = oy;
        org.area_w = area.w;
        org.area_h = area.h;
        org.area_bits = std::move(area.bits);
        out.newspaper_orgs.push_back(std::move(org));
        out.reporters.push_back(std::move(walkers));
    }

    // L5: tag-29 dormant hoods (HOODREC; usually parked off-map).
    std::uint32_t n5 = r.u32();
    if (n5 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n5; ++i) {
        std::uint32_t id = 0, f84 = 0;
        std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
        std::uint8_t bu = 128, og = 128;
        const Place13 p =
            rd_hood(r, id, f84, &anim, &st, &in, &fi, &bu, &og);
        MobileRecord e = mob_from(29, p, id, static_cast<int>(f84 & 0x1F));
        e.anim_id = anim;
        e.stealth = st;
        e.intimidation = in;
        e.firearms = fi;
        e.business = bu;
        e.organisation = og;
        out.dormant_hoods.push_back(std::move(e));
    }

    // L6: mixed specialist reserve (tags 26 accountant / 27 lawyer / 29 hood);
    // the save dialect carries a second list (DELTA D8) -> city+0x1A4.
    const int mixed_lists = save_dialect ? 2 : 1;
    for (int lst = 0; lst < mixed_lists && r.ok; ++lst) {
        std::uint32_t n6 = r.u32();
        if (n6 > 100000) { r.ok = false; break; }
        for (std::uint32_t i = 0; r.ok && i < n6; ++i) {
            const std::uint8_t tag = r.u8();
            std::size_t embedded = 0;
            // S24: 0x450F80 @0x453AEC..0x453BE2 builds each man
            // (0x4BED80 / 0x75C450 / 0x6F1AC0) at his file cell; the 26 / 27s kept no cell.
            if (tag == 26) {
                MobileRecord m;
                rd_spec26(r, embedded, &m);
                m.city_reserve = true;   // S26: 0x434960 @0x453BC8
                if (lst == 0) out.reserve.push_back(std::move(m));
            } else if (tag == 27) {
                MobileRecord m;
                rd_spec27(r, embedded, &m);
                m.city_reserve = true;   // S26: 0x434960 @0x453BC8
                if (lst == 0) out.reserve.push_back(std::move(m));
            } else if (tag == 29) {
                std::uint32_t id = 0, f84 = 0;
                std::uint8_t anim = 0, st = 128, in = 128, fi = 128;
                std::uint8_t bu = 128, og = 128;
                const Place13 p =
                    rd_hood(r, id, f84, &anim, &st, &in, &fi, &bu, &og);
                if (lst == 0) {
                    MobileRecord e =
                        mob_from(29, p, id, static_cast<int>(f84 & 0x1F));
                    e.anim_id = anim;
                    e.stealth = st;
                    e.intimidation = in;
                    e.firearms = fi;
                    e.business = bu;
                    e.organisation = og;
                    e.city_reserve = true;   // S26: 0x434960 @0x453BC8
                    out.reserve.push_back(std::move(e));
                }
            } else {
                r.ok = false;
            }
        }
    }

    // L7: crime events (PLACE13 + 14 bytes; 0 in every shipped file).
    std::uint32_t n7 = r.u32();
    if (n7 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n7; ++i) {
        (void)rd_place13(r);
        r.skip(2 + 2 + 1 + 1 + 4 + 4);
        ++out.crime_events;
    }

    // L8: tag-15 occupier/racket markers — THE ownership payload (one marker
    // per business; attitude channels + racket-owner bits).
    std::uint32_t n8 = r.u32();
    // One marker is the 48-byte M base (49 in the save dialect).
    if (n8 > 2000000 || !r.ok || n8 > (payload.size() - r.c) / 48) r.ok = false;
    out.occupiers.reserve(r.ok ? n8 : 0);
    for (std::uint32_t i = 0; r.ok && i < n8; ++i) {
        MobileRecord e;
        e.tag = 15;
        e.kind = 15;
        const Place13 p = rd_m48(r, e.id, e.hostility, e.fear, &e.racket_owner);
        e.fine_col = p.col;
        e.fine_row = p.row;
        e.sub_x = p.sub_x;
        e.sub_y = p.sub_y;
        e.sprite_row = p.w0;
        e.facing = p.facing;
        e.frame = p.frame;
        e.detail = p.detail;
        out.occupiers.push_back(std::move(e));
    }

    // Tail: optional tag-32 mayor organisation (flag = 1 in every scene).
    if (r.ok && r.u32()) {
        std::size_t embedded = 0;
        rd_roster(r, embedded);
        std::uint32_t id = 0, f64 = 0;
        const Place13 p = rd_actor(r, id, nullptr, &f64);
        // The trailing u32 is the org's election cadence counter: the
        // tag-32 deserializer 0x44C4B0 (org vtable off_77EF30 slot 3)
        // stream-reads 4 bytes into org+0xB8 = the official record's +0x70,
        // the 0x4C32F0 22-week counter (ctor 0x4C2E20 seeds 4).
        out.mayor_counter = r.u32();
        out.mayor = mob_from(32, p, id, gang_of_flags64(f64));
    }

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) out = Section5{};
    return out;
}

// ---------------------------------------------------------------------------
// Section 14 — traffic system (identical dialects; readers @0x455104/@0x65C22A).
Section14Traffic parse_section14(const Bytes& payload, bool save_dialect) {
    Section14Traffic out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;

    for (auto& b : out.type_records) b = r.u8();   // 7 x 11-byte tuning bank

    {   // Singleton street train: tag-9 walk, NO presence flag.
        MobileRecord e;
        e.tag = 9;
        e.kind = 9;
        const Place13 p = rd_pcore(r, e.id, &e.anim_id);
        e.fine_col = p.col; e.fine_row = p.row;
        e.sub_x = p.sub_x; e.sub_y = p.sub_y;
        e.sprite_row = p.w0; e.facing = p.facing;
        e.frame = p.frame; e.detail = p.detail;
        r.skip(12 + 4 + 3 + 8 + 1);
        for (int k = 0; k < 4 && r.ok; ++k) {      // the 4 PCORE carriages
            MobileRecord c;
            c.tag = 9;
            c.kind = 9;
            const Place13 cp = rd_pcore(r, c.id, &c.anim_id);
            c.fine_col = cp.col; c.fine_row = cp.row;
            c.sub_x = cp.sub_x; c.sub_y = cp.sub_y;
            c.sprite_row = cp.w0; c.facing = cp.facing;
            c.frame = cp.frame; c.detail = cp.detail;
            out.carriages.push_back(std::move(c));
        }
        out.street_train = std::move(e);
    }

    {   // El-train fleet (64 in every stock file): PCORE + u8 line index.
        std::uint32_t n = r.u32();
        if (n > 100000) r.ok = false;
        out.el_trains.reserve(r.ok ? n : 0);
        for (std::uint32_t i = 0; r.ok && i < n; ++i) {
            MobileRecord e;
            e.tag = 8;
            e.kind = 8;
            const Place13 p = rd_pcore(r, e.id, &e.anim_id);
            e.fine_col = p.col; e.fine_row = p.row;
            e.sub_x = p.sub_x; e.sub_y = p.sub_y;
            e.sprite_row = p.w0; e.facing = p.facing;
            e.frame = p.frame; e.detail = p.detail;
            e.line = r.u8();
            out.el_trains.push_back(std::move(e));
        }
    }

    {   // Ambient civilians (0x164 pool, city+0x23C): plain PCOREs.
        std::uint32_t n = r.u32();
        if (n > 100000) r.ok = false;
        out.civilians.reserve(r.ok ? n : 0);
        for (std::uint32_t i = 0; r.ok && i < n; ++i) {
            MobileRecord e;
            e.tag = 12;
            e.kind = 12;
            const Place13 p = rd_pcore(r, e.id, &e.anim_id);
            e.fine_col = p.col; e.fine_row = p.row;
            e.sub_x = p.sub_x; e.sub_y = p.sub_y;
            e.sprite_row = p.w0; e.facing = p.facing;
            e.frame = p.frame; e.detail = p.detail;
            e.suppressed = p.suppressed; e.mounted = p.mounted;
            out.civilians.push_back(std::move(e));
        }
    }

    {   // Typed cars/persons (0x168 pool, city+0x25C): {u8 typeIdx; PCORE}.
        std::uint32_t n = r.u32();
        if (n > 100000) r.ok = false;
        out.vehicles.reserve(r.ok ? n : 0);
        for (std::uint32_t i = 0; r.ok && i < n; ++i) {
            MobileRecord e;
            e.tag = 13;
            e.kind = r.u8();                       // typeRec index (0..2 cars)
            const Place13 p = rd_pcore(r, e.id, &e.anim_id);
            e.fine_col = p.col; e.fine_row = p.row;
            e.sub_x = p.sub_x; e.sub_y = p.sub_y;
            e.sprite_row = p.w0; e.facing = p.facing;
            e.frame = p.frame; e.detail = p.detail;
            e.suppressed = p.suppressed; e.mounted = p.mounted;
            out.vehicles.push_back(std::move(e));
        }
    }

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) out = Section14Traffic{};
    return out;
}

// Section 22 — door/guard-post entities (D1/D2 ripple through the ACTOR walk).
Section22Doors parse_section22(const Bytes& payload, bool save_dialect) {
    Section22Doors out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;

    std::uint32_t n1 = r.u32();
    if (n1 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n1; ++i) {   // Tag21: ACTOR; u8[16]; u8
        DoorRecord dr;
        std::uint32_t id = 0, f64 = 0;
        const Place13 p = rd_actor(r, id, nullptr, &f64);
        dr.base = mob_from(21, p, id, gang_of_flags64(f64));
        for (auto& k : dr.keys) k = r.u8();
        dr.extra = r.u8();
        out.doors21.push_back(std::move(dr));
    }

    std::uint32_t n2 = r.u32();
    if (n2 > 100000) r.ok = false;
    for (std::uint32_t i = 0; r.ok && i < n2; ++i) {   // Tag22: ACTOR; u8; u8[16]
        DoorRecord dr;
        std::uint32_t id = 0, f64 = 0;
        const Place13 p = rd_actor(r, id, nullptr, &f64);
        dr.base = mob_from(22, p, id, gang_of_flags64(f64));
        dr.extra = r.u8();
        for (auto& k : dr.keys) k = r.u8();
        out.doors22.push_back(std::move(dr));
    }

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) out = Section22Doors{};
    return out;
}

// Section 10 — departments: u32 present + FBI (tag-34 walk), then u32 present
// + police (tag-33 walk) — FBI FIRST (both flags 1 in every shipped file).
Section10Force parse_section10(const Bytes& payload, bool save_dialect) {
    Section10Force out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;
    std::size_t embedded = 0;

    out.fbi_present = r.u32() != 0;
    if (out.fbi_present) rd_fbi34(r, embedded, &out);
    out.police_present = r.ok && r.u32() != 0;
    if (r.ok && out.police_present) rd_police33(r, embedded, &out);

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) out = Section10Force{};
    return out;
}

// Sections 6-9 — the exact GangCommand walk (framing per 18_scenario_files
// §6-9: section 6 carries the 9-byte preamble; section 9 a save-only D6 tail).
GangSections parse_gang_sections(const std::vector<Section>& sections,
                                 bool save_dialect) {
    GangSections out;
    const Section* secs[4] = {};
    for (const auto& s : sections)
        if (s.id >= 6 && s.id <= 9) secs[s.id - 6] = &s;
    if (!secs[0] || !secs[1] || !secs[2] || !secs[3]) return out;
    if (secs[0]->data.size() < 9) return out;

    out.human = secs[0]->data[0];
    for (int i = 0; i < 4; ++i) {
        out.colour[static_cast<std::size_t>(i)] =
            secs[0]->data[static_cast<std::size_t>(1 + i)];
        out.ai[static_cast<std::size_t>(i)] =
            secs[0]->data[static_cast<std::size_t>(5 + i)];
    }

    bool all_ok = true;
    for (int i = 0; i < 4; ++i) {
        Cur r{secs[i]->data.data(), secs[i]->data.size()};
        r.save = save_dialect;
        if (i == 0) r.skip(9);                    // preamble (section 6 only)
        std::size_t embedded = 0;
        GangDetail& d = out.gangs[static_cast<std::size_t>(i)];
        rd_gangcommand(r, embedded, &d);
        rd_gang_stats(r, embedded, &d);
        if (i == 3 && r.save) r.skip(4);          // D6: packed FBI flags
        all_ok = all_ok && r.ok && (r.c == secs[i]->data.size());
    }
    out.ok = all_ok;
    if (!all_ok) out = GangSections{};
    return out;
}

// Section 18 — last-week report + stats history (18_scenario_files §18).
// The roster-item bodies are walked (never retained — the recode regenerates
// its own weekly report); the tail carries the graphs history.
namespace {

// One roster item ({u32 type; u32 field0; body by type} — save 0x4367F0 /
// scenario 0x442C00; body table per 18_scenario_files §18. Types 5 and
// >= 0x16 hard-fail the load in the engine too.
void rd_report_item(Cur& r) {
    const std::uint32_t t = r.u32();
    r.skip(4);
    switch (t) {
        case 0: case 7: {
            rd_otgt(r);
            r.skip(4);
            std::uint32_t n = r.u32();
            if (n > 100000) { r.ok = false; return; }
            r.skip(8ull * n);
            r.skip(2);
            break;
        }
        case 1: case 0xE: r.skip(2); break;
        case 2:
            if (r.u32()) rd_otgt(r);
            r.skip(4 + 2);
            break;
        case 3: r.skip(4 + 2); break;
        case 4: rd_otgt(r); r.skip(2); break;
        case 6:
            r.skip(2 + 5 + 4 + 6 + 2);
            if (r.u32())
                for (int k = 0; k < 3 && r.ok; ++k) r.skip(r.u8());
            break;
        case 8: r.skip(1 + 2); break;
        case 9: r.skip(4); break;
        case 0xA: case 0xB: case 0x13: case 0x14: case 0x15: break;
        case 0xC: r.skip(1 + 4); break;
        case 0xD: r.skip(2 + 1); break;
        case 0xF: case 0x10: case 0x11: case 0x12: r.skip(1); break;
        default: r.ok = false; break;
    }
}

}  // namespace

Section18Report parse_section18(const Bytes& payload, bool save_dialect) {
    Section18Report out;
    Cur r{payload.data(), payload.size()};
    r.save = save_dialect;

    if (save_dialect) {               // D11: 13 report strings up front
        for (int i = 0; i < 13 && r.ok; ++i) {
            const std::uint32_t len = r.u32();
            if (len > 100000) { r.ok = false; break; }
            out.strings.push_back(r.strz(len));
        }
    }
    const std::uint32_t roster = r.u32();
    if (roster > 100000) r.ok = false;
    out.roster_items = r.ok ? roster : 0;
    if (r.ok && roster != 0) {
        const std::uint32_t cur = r.u32();
        // D15: save reads selectedIdx when cur < count; scenario when != .
        if (save_dialect ? (cur < roster) : (cur != roster)) r.skip(4);
        for (std::uint32_t i = 0; r.ok && i < roster; ++i) rd_report_item(r);
    }
    {
        const std::uint32_t pairs = r.u32();
        if (pairs > 100000) r.ok = false;
        out.pair_count = r.ok ? pairs : 0;
        r.skip(8ull * out.pair_count);
    }
    out.mgr200 = r.u32();             // -> mgr[200]
    out.mgr201 = r.u32();             // -> mgr[201]
    for (auto& row : out.stats_rows)  // 8 x 96 B weekly stats rows
        for (auto& v : row) v = r.s32();
    if (r.ok)
        for (const auto& row : out.stats_rows)
            for (std::int32_t v : row)
                if (v != 0) { ++out.stats_rows_used; break; }

    out.ok = r.ok && (r.c == payload.size());
    if (!out.ok) out = Section18Report{};
    return out;
}

}  // namespace goc::data
