// The generated-person appearance
// pick Person_RollAppearance 0x666CC0, over plain-data copies of the two
// catalogs it reads — the in-game portrait catalog dword_7C0018 (loaded from
// Graphics\Interface\640\Heads.dat: chargen[7] = the 14 CATEGORY rows,
// chargen[9] = the HEAD records) and the PeopleSprites pools at map+0x930.
// Core holds no asset types: the app copies the tables in.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "core/entity/entity.h"
#include "core/rng/rng.h"

namespace goc::core {

struct PersonLookTables {
    struct Category {                       // one ethnic group (16-byte row)
        std::vector<std::uint32_t> male, female;
    };
    struct Head {                           // HEAD record (24 bytes in memory)
        std::array<std::uint32_t, 6> feat_count{1, 1, 1, 1, 1, 1};   // +0x10
        std::int16_t pool = 0;                                      // +0x14
    };
    struct Pool {                           // PeopleSprites map+0x930 record
        std::vector<std::uint16_t> a, b;
    };
    std::vector<Category> categories;
    std::vector<Head> heads;
    std::vector<Pool> pools;
    bool ready() const { return !categories.empty() && !heads.empty() && !pools.empty(); }
};

// 0x666CC0 on a person: face = list[rand(0x136) % n] & 0x3F (list = the
// ethnic group's female heads when the gender bit is set, else the male
// ones), then the hair / eyes / nose / mouth bits from the face's feature
// counts (rand 0x137..0x13A), written to Entity::face_bits (+0x24); then
// sprite_row (+0x0C) := 4 * pool.A[rand(0) % nA] with pool = the face's
// PeopleSprites pool — tags 17/18 re-pick from pool.B. Returns false (and
// leaves the person untouched) when a table the pick indexes is missing.
// The draw source is any callable returning a u32 (the citygen LCG, or IRng).
// 0x666CC0 (066/00666CC0.txt L25-70).
template <class Next>
bool pick_appearance_fn(Entity& e, const PersonLookTables& t, Next&& next) {
    const std::size_t ethnic = e.ethnic & 0x0Fu;         // +0x28 bits 1-4
    if (ethnic >= t.categories.size()) return false;
    const bool female = e.gender == 2;                    // +0x28 bit 0
    const auto& list = female ? t.categories[ethnic].female : t.categories[ethnic].male;
    if (list.empty()) return false;
    std::uint32_t bits = e.face_bits;
    const std::uint32_t r0 = next();              // rand(0x136)
    const std::uint32_t idx = (r0 % static_cast<std::uint32_t>(list.size())) & 0x3Fu;
    const std::uint32_t face = list[idx] & 0x3Fu;
    if (face >= t.heads.size()) return false;
    const PersonLookTables::Head& h = t.heads[face];
    for (const std::uint32_t c : {h.feat_count[2], h.feat_count[3], h.feat_count[4],
                                  h.feat_count[5]})
        if (c == 0) return false;                         // retail would divide by 0
    if (h.pool < 0 || static_cast<std::size_t>(h.pool) >= t.pools.size()) return false;
    const PersonLookTables::Pool& pool = t.pools[static_cast<std::size_t>(h.pool)];
    if (pool.a.empty()) return false;
    bits = (bits & ~0x3Fu) | face;
    bits = (bits & ~0xC0u) | (((next() % h.feat_count[4]) << 6) & 0xC0u);     // 0x137 hair
    bits = (bits & ~0x700u) | (((next() % h.feat_count[3]) << 8) & 0x700u);   // 0x138 eyes
    bits = (bits & ~0x800u) | (((next() % h.feat_count[2]) << 11) & 0x800u);  // 0x139 nose
    bits = (bits & ~0x7000u) | (((next() % h.feat_count[5]) << 12) & 0x7000u);// 0x13A mouth
    e.face_bits = bits;
    std::uint16_t group = pool.a[next() % pool.a.size()];   // rand(0)
    if ((e.raw_tag == 17 || e.raw_tag == 18) && !pool.b.empty())    // police: B
        group = pool.b[next() % pool.b.size()];
    e.sprite_row = static_cast<std::uint16_t>(4u * group);
    return true;
}

inline bool pick_appearance(Entity& e, const PersonLookTables& t, IRng& rng) {
    return pick_appearance_fn(e, t, [&rng]() { return rng.next_u32(); });
}

// Mobile_init2 0x5A2CD0's +0x24 roll (05A/005A2CD0.txt
// L146-183), run by every runtime-minted person (all person init2 chains
// reach 0x5D1FB0 -> 0x4A4380 -> 0x5A2CD0): head =
// list[(rand(0x1BE male / 0x1BF female) % n) & 0x3F] & 0x3F over the
// ethnic group's list, then hair rand(0x1C0) % feat[4] << 6, eyes
// rand(0x1C1) % feat[3] << 8, nose rand(0x1C2) % feat[2] << 11, mouth
// rand(0x1C3) % feat[5] << 12; bit 15 and bits 16-19 cleared, the rest of
// the word kept. Five shared-stream draws. The gender / ethnic the roll
// reads are the person's as minted (the recode does not model the
// 0x1BC / 0x1BD rolls ahead of it). Returns false (no draws) when the
// tables are missing or a count is 0.
inline bool roll_mobile_face(Entity& e, const PersonLookTables& t, IRng& rng) {
    const std::size_t ethnic = e.ethnic & 0x0Fu;
    if (ethnic >= t.categories.size()) return false;
    const bool female = e.gender == 2;
    const auto& list = female ? t.categories[ethnic].female : t.categories[ethnic].male;
    if (list.empty()) return false;
    const std::uint32_t idx =
        (rng.next_u32() % static_cast<std::uint32_t>(list.size())) & 0x3Fu;
    if (idx >= list.size()) return false;
    const std::uint32_t face = list[idx] & 0x3Fu;
    if (face >= t.heads.size()) return false;
    const PersonLookTables::Head& h = t.heads[face];
    for (const std::uint32_t c : {h.feat_count[2], h.feat_count[3], h.feat_count[4],
                                  h.feat_count[5]})
        if (c == 0) return false;
    std::uint32_t bits = (e.face_bits & ~0x3Fu) | face;
    bits = (bits & ~0xC0u) | (((rng.next_u32() % h.feat_count[4]) << 6) & 0xC0u);
    bits = (bits & ~0x700u) | (((rng.next_u32() % h.feat_count[3]) << 8) & 0x700u);
    bits = (bits & ~0x800u) | (((rng.next_u32() % h.feat_count[2]) << 11) & 0x800u);
    bits = (bits & ~0x7000u) | (((rng.next_u32() % h.feat_count[5]) << 12) & 0x7000u);
    bits &= ~0x8000u;
    bits &= 0xFFF0FFFFu;
    e.face_bits = bits;
    return true;
}

}  // namespace goc::core
