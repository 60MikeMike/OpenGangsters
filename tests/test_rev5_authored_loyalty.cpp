// (second part): the authored loyalty byte. Retail's AO2 reader 0x44A350 reads
// one byte into +0x9C between the demanded wage (+0x9A) and +0x9D; the weekly person
// reset 0x460300 adds 4 to it or takes 4..64 off it, and a member under 0x10 leaves
// the gang. The recode walked past the byte, so every scenario person started on the
// Entity default, 128. Expected values: the walkers with
// the AO2 walk reading stream byte 14 of the block (Scene1, file order).
// Every check reads Entity::loyalty through apply_person_bytes or a loaded world, so
// the file builds against the code before the fix and fails there.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/scenario_load.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace rev5_loyalty_test {

using goc::data::Bytes;

inline void u16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
inline void u32(Bytes& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
}
inline void zeros(Bytes& b, std::size_t n) { b.insert(b.end(), n, 0); }

// The 48-byte M base (reader 0x44CC60), scenario dialect, then the CO and ACTOR
// tails with no current order.
inline void actor_block(Bytes& b, std::uint16_t col, std::uint16_t row, std::uint32_t id) {
    const std::size_t at = b.size();
    zeros(b, 48);
    b[at + 7] = static_cast<std::uint8_t>(col & 0xFF);
    b[at + 8] = static_cast<std::uint8_t>(col >> 8);
    b[at + 9] = static_cast<std::uint8_t>(row & 0xFF);
    b[at + 10] = static_cast<std::uint8_t>(row >> 8);
    for (int i = 0; i < 4; ++i) b[at + 28 + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((id >> (8 * i)) & 0xFF);
    zeros(b, 2);                        // +88 / +89
    u32(b, 0);                          // no order
    zeros(b, 6 + 12);                   // +92 .. the +0x64 pack
}

// AO2 block (reader 0x44A350), then an empty order list.
inline void ao2_block(Bytes& b, std::uint32_t gang, std::uint8_t loyalty) {
    zeros(b, 4);                        // +0xA0 pack, +0x70, +0x7C
    u16(b, 150);                        // +0x7E wage paid
    u32(b, gang);                       // +0x84 flags, bits 0-4 = gang
    b.push_back(40);                    // +0x80 Intelligence
    b.push_back(0);                     // +0x98
    u16(b, 160);                        // +0x9A wage demanded
    b.push_back(loyalty);               // +0x9C
    b.push_back(77);                    // +0x9D
    b.push_back(0);                     // +0xA8
    u32(b, 0);                          // order list
}

// HOODREC tail (0x449F00 / the team reader 0x449040): ten skills, two +0xB8 bytes,
// the weapon, +0xC6 / +0xC8.
inline void hood_tail(Bytes& b) { zeros(b, 10 + 2 + 1 + 4); }

inline std::optional<std::vector<goc::data::Section>> scene1_sections() {
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// Scene1, sections 6-9, file order. -1 = the gang ships no such specialist.
struct Roster {
    int boss, accountant, lawyer;
    std::vector<int> lieutenants, owners, hoods, crew;
};
inline const Roster& roster(std::size_t g) {
    static const Roster k[4] = {
        {241, 96, 138, {165, 198, 186}, {228},
         {171, 72, 232, 173, 200, 116, 249, 139, 180, 232, 238, 135, 135, 232, 230, 214,
          176, 235},
         {98}},
        {64, 77, 223, {116, 132, 110}, {67},
         {214, 90, 138, 181, 231, 111, 209, 255, 81, 80, 235, 108}, {76}},
        {101, 188, 151, {98, 239, 232}, {238},
         {210, 129, 98, 222, 191, 156, 87, 170, 237, 170, 174, 201, 254, 226, 107, 209},
         {193}},
        {90, -1, -1, {171, 116, 200, 143, 247}, {220}, {},
         {121, 72, 208, 113, 160, 244, 208, 104, 225, 188, 115, 121, 123, 136, 170, 211,
          247, 129, 137, 190}},
    };
    return k[g];
}
// Scene1, section 15, the gang units of the city's mobile list by gang, file order.
inline const std::vector<int>& mobile_units(std::size_t g) {
    static const std::vector<int> k[4] = {
        {71, 228, 77, 170, 75, 203, 138, 160, 158, 183},
        {146, 112, 229, 221, 249, 193, 168, 219},
        {166, 127, 173, 211, 184, 209, 241, 142, 239, 86, 244},
        {74, 79, 225, 224, 127, 177, 125, 234, 238, 68, 186, 239, 108, 103, 182},
    };
    return k[g];
}

inline int loyalty_of(const goc::data::MobileRecord& m) {
    goc::core::Entity e;
    goc::data::apply_person_bytes(e, m);
    return static_cast<int>(e.loyalty);
}

}  // namespace rev5_loyalty_test

// A hood, a team, an accountant and a lawyer on the mobile list, each with its own
// +0x9C byte, and a constable (ACTOR, no AO2 block): the byte reaches the person of
// every AO2 walk, and a record without the block leaves the loader's value alone.
GOC_TEST(rev5_loyalty_ao2_byte_reaches_the_person) {
    using namespace rev5_loyalty_test;
    Bytes p;
    u32(p, 5);
    p.push_back(29);                    // HOODREC
    actor_block(p, 20, 30, 0x1111);
    ao2_block(p, 2, 201);
    hood_tail(p);
    p.push_back(28);                    // Team: roster, HOODREC, team tail
    p.push_back(0);
    u32(p, 0);
    u32(p, 0);
    actor_block(p, 21, 31, 0x2222);
    ao2_block(p, 1, 17);
    hood_tail(p);
    zeros(p, 12);
    u32(p, 0);                          // no crew hoods
    u32(p, 0);                          // order list
    p.push_back(0);
    p.push_back(26);                    // accountant (0x444C30)
    actor_block(p, 22, 32, 0x3333);
    ao2_block(p, 0, 250);
    zeros(p, 64 + 1 + 4 + 1);
    u32(p, 0);                          // order list
    u32(p, 0);                          // no car
    p.push_back(27);                    // lawyer (0x44A790)
    actor_block(p, 23, 33, 0x4444);
    ao2_block(p, 3, 3);
    zeros(p, 8);
    u32(p, 0);
    u32(p, 0);
    u32(p, 0);                          // order list
    u32(p, 0);                          // no car
    p.push_back(17);                    // constable: ACTOR, stat quartet, orders
    actor_block(p, 24, 34, 0x5555);
    zeros(p, 4);
    u32(p, 0);
    p.push_back(0);
    u32(p, 0);                          // NameSet list

    const goc::data::Section15 s = goc::data::parse_section15(p);
    EXPECT(s.ok);
    EXPECT_EQ(s.records.size(), 5u);
    if (s.records.size() != 5) return;
    static const int kWant[5] = {201, 17, 250, 3, 77};
    for (std::size_t i = 0; i < 5; ++i) {
        goc::core::Entity e;
        e.loyalty = 77;                 // what a loader had before the bytes
        goc::data::apply_person_bytes(e, s.records[i]);
        EXPECT_EQ(static_cast<int>(e.loyalty), kWant[i]);
    }
}

// Scene1's four gang records (sections 6-9), person by person in file order: the
// command's own person, the two specialists, both lieutenant lists, the owner, both
// hood lists and the hoods nested in the lieutenants' lists. 97 people, none on 128.
GOC_TEST(rev5_loyalty_scene1_rosters_by_person) {
    using namespace rev5_loyalty_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::GangSections gs = goc::data::parse_gang_sections(*secs);
    EXPECT(gs.ok);
    static const int kPeople[4] = {26, 20, 24, 27};
    for (std::size_t g = 0; g < 4; ++g) {
        const goc::data::GangDetail& d = gs.gangs[g];
        const Roster& x = roster(g);
        int people = 0, off = 0;
        const auto one = [&](const goc::data::MobileRecord& m, int want) {
            const int got = loyalty_of(m);
            EXPECT_EQ(got, want);
            ++people;
            off += got != 128 ? 1 : 0;
        };
        const auto list = [&](const std::vector<goc::data::MobileRecord>& l,
                              const std::vector<int>& want) {
            EXPECT_EQ(l.size(), want.size());
            for (std::size_t i = 0; i < l.size() && i < want.size(); ++i) one(l[i], want[i]);
        };
        one(d.boss, x.boss);
        EXPECT_EQ(d.has_accountant, x.accountant >= 0);
        EXPECT_EQ(d.has_lawyer, x.lawyer >= 0);
        if (d.has_accountant && x.accountant >= 0) one(d.accountant, x.accountant);
        if (d.has_lawyer && x.lawyer >= 0) one(d.lawyer, x.lawyer);
        list(d.lieutenants, x.lieutenants);
        list(d.owners, x.owners);
        list(d.hoods, x.hoods);
        EXPECT_EQ(d.crew_hoods.size(), x.crew.size());
        for (std::size_t i = 0; i < d.crew_hoods.size() && i < x.crew.size(); ++i)
            one(d.crew_hoods[i].record, x.crew[i]);
        std::printf("  g%zu: %d people, %d off 128\n", g, people, off);
        EXPECT_EQ(people, kPeople[g]);
        EXPECT_EQ(off, kPeople[g]);
    }
}

// The loaded world: every gang person of Scene1 stands on its authored byte, the
// rosters' people (by entity id) and the 44 units of the city's mobile list (by gang,
// file order). 26 / 20 / 24 / 27 and 10 / 8 / 11 / 15 people, all off 128. The police
// walk no AO2 block and stay on the default.
GOC_TEST(rev5_loyalty_scene1_world_persons_are_off_128) {
    using namespace rev5_loyalty_test;
    using goc::core::Entity;
    using goc::core::EntityKind;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::GangSections gs = goc::data::parse_gang_sections(*secs);
    EXPECT(gs.ok);
    goc::core::World w;
    EXPECT(w.load(*secs));

    std::map<std::pair<int, std::uint32_t>, const Entity*> by_id;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person)
            by_id[{static_cast<int>(e.source_section), e.id}] = &e;

    for (std::size_t g = 0; g < 4; ++g) {
        const goc::data::GangDetail& d = gs.gangs[g];
        const Roster& x = roster(g);
        int found = 0;
        const auto one = [&](const goc::data::MobileRecord& m, int want) {
            const auto it = by_id.find({static_cast<int>(6 + g), m.id});
            EXPECT(it != by_id.end());
            if (it == by_id.end()) return;
            ++found;
            EXPECT_EQ(static_cast<int>(it->second->loyalty), want);
        };
        const auto list = [&](const std::vector<goc::data::MobileRecord>& l,
                              const std::vector<int>& want) {
            for (std::size_t i = 0; i < l.size() && i < want.size(); ++i) one(l[i], want[i]);
        };
        one(d.boss, x.boss);
        if (d.has_accountant && x.accountant >= 0) one(d.accountant, x.accountant);
        if (d.has_lawyer && x.lawyer >= 0) one(d.lawyer, x.lawyer);
        list(d.lieutenants, x.lieutenants);
        list(d.owners, x.owners);
        list(d.hoods, x.hoods);
        for (std::size_t i = 0; i < d.crew_hoods.size() && i < x.crew.size(); ++i)
            one(d.crew_hoods[i].record, x.crew[i]);
        std::printf("  g%zu: %d roster people found by id\n", g, found);
    }

    int listed[4] = {0, 0, 0, 0}, listed_off[4] = {0, 0, 0, 0};
    int loose[4] = {0, 0, 0, 0}, loose_off[4] = {0, 0, 0, 0};
    std::vector<int> units[4];
    int police = 0, police_off = 0;
    for (const Entity& e : w.entities().all()) {
        if (e.kind != EntityKind::Person) continue;
        if (e.raw_tag == 17 || e.raw_tag == 18) {
            ++police;
            police_off += e.loyalty != 128 ? 1 : 0;
            continue;
        }
        if (e.gang < 0 || e.gang > 3 || e.raw_tag < 26 || e.raw_tag > 31) continue;
        const std::size_t g = static_cast<std::size_t>(e.gang);
        if (e.source_section == 15) {
            ++loose[g];
            loose_off[g] += e.loyalty != 128 ? 1 : 0;
            units[g].push_back(static_cast<int>(e.loyalty));
        } else if (static_cast<std::size_t>(e.source_section) == 6 + g) {
            ++listed[g];
            listed_off[g] += e.loyalty != 128 ? 1 : 0;
        }
    }
    static const int kListed[4] = {26, 20, 24, 27};
    static const int kLoose[4] = {10, 8, 11, 15};
    for (std::size_t g = 0; g < 4; ++g) {
        std::printf("  g%zu: roster %d (%d off 128), mobile list %d (%d off 128)\n", g,
                    listed[g], listed_off[g], loose[g], loose_off[g]);
        EXPECT_EQ(listed[g], kListed[g]);
        EXPECT_EQ(listed_off[g], kListed[g]);
        EXPECT_EQ(loose[g], kLoose[g]);
        EXPECT_EQ(loose_off[g], kLoose[g]);
        const std::vector<int>& want = mobile_units(g);
        EXPECT_EQ(units[g].size(), want.size());
        for (std::size_t i = 0; i < units[g].size() && i < want.size(); ++i)
            EXPECT_EQ(units[g][i], want[i]);
    }
    std::printf("  police %d, off 128: %d\n", police, police_off);
    EXPECT(police >= 378);              // the mobile list's 377 constables and sergeant
    EXPECT_EQ(police_off, 0);
}
