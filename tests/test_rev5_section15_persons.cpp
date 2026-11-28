// (sweep 2026-11-11, E2-5): the top-level section-15 records carry the person
// bytes of their stream, as the nested walks' records always did. The
// byte cases build their own records; the Scene1 cases skip without the install.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/scenario_load.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace rev5_test {

using goc::data::Bytes;

inline void u16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
inline void u32(Bytes& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
}
inline void zeros(Bytes& b, std::size_t n) { b.insert(b.end(), n, 0); }

// The 48-byte M base (reader 0x44CC60), scenario dialect, at cell (col, row).
inline void m_base(Bytes& b, std::uint16_t col, std::uint16_t row, std::uint32_t id) {
    const std::size_t at = b.size();
    zeros(b, 48);
    b[at + 7] = static_cast<std::uint8_t>(col & 0xFF);
    b[at + 8] = static_cast<std::uint8_t>(col >> 8);
    b[at + 9] = static_cast<std::uint8_t>(row & 0xFF);
    b[at + 10] = static_cast<std::uint8_t>(row >> 8);
    b[at + 26] = 7;                     // +0x3C first-name index
    b[at + 27] = 9;                     // +0x3D surname index
    for (int i = 0; i < 4; ++i) b[at + 28 + static_cast<std::size_t>(i)] =
        static_cast<std::uint8_t>((id >> (8 * i)) & 0xFF);
    b[at + 32] = 12;                    // +0x3E home cell x
    b[at + 33] = 34;                    // +0x3F home cell y
    b[at + 34] = 5;                     // head
    b[at + 35] = 2;                     // hair
    b[at + 36] = 3;                     // eyes
    b[at + 37] = 1;                     // nose
    b[at + 38] = 4;                     // mouth
    b[at + 44] = 1;                     // +0x28 bit 0: female
    b[at + 45] = 3;                     // +0x28 bits 1-4: ethnic group
}
constexpr std::uint32_t kFace = 5u | (2u << 6) | (3u << 8) | (1u << 11) | (4u << 12);

// CO + ACTOR tails with no current order.
inline void actor_tail(Bytes& b) {
    zeros(b, 2);                        // +88 / +89
    u32(b, 0);                          // no order
    zeros(b, 6 + 12);                   // +92 .. the +0x64 pack
}

// AO2 block (reader 0x44A350) for gang `gang`, then an empty order list.
inline void ao2_block(Bytes& b, std::uint32_t gang) {
    zeros(b, 4);                        // +0xA0 pack, +0x70, +0x7C
    u16(b, 150);                        // +0x7E wage paid
    u32(b, gang);                       // +0x84 flags, bits 0-4 = gang
    b.push_back(40);                    // +0x80 Intelligence
    b.push_back(0);                     // +0x98
    u16(b, 160);                        // +0x9A wage demanded
    b.push_back(0);                     // +0x9C loyalty
    b.push_back(77);                    // +0x9D
    b.push_back(0);                     // +0xA8
    u32(b, 0);                          // order list
}

// HOODREC tail (reader 0x449F00): skills 11..20, weapon 9.
inline void hood_tail(Bytes& b) {
    for (int i = 0; i < 10; ++i) b.push_back(static_cast<std::uint8_t>(11 + i));
    b.push_back(0);                     // +0xB8 bit 0
    b.push_back(1);                     // +0xB8 bit 1
    b.push_back(9);                     // +0xC4 carried weapon (pistol)
    zeros(b, 4);                        // +0xC6 / +0xC8
}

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

}  // namespace rev5_test

// A top-level tag-29 hood, a tag-28 team and a tag-17 constable, each with every person
// byte set: the parsed record carries them all. (It used to keep the placement and the
// attitude channels and drop the rest; tags 28 and 29 also lost Business and
// Organisation.)
GOC_TEST(rev5_top_level_section15_records_keep_their_person_bytes) {
    using namespace rev5_test;
    Bytes p;
    u32(p, 3);
    p.push_back(29);                    // HOODREC
    m_base(p, 20, 30, 0x1111);
    actor_tail(p);
    ao2_block(p, 2);
    hood_tail(p);
    p.push_back(28);                    // Team: roster, HOODREC, team tail
    p.push_back(0);
    u32(p, 0);
    u32(p, 0);
    m_base(p, 21, 31, 0x2222);
    actor_tail(p);
    ao2_block(p, 1);
    hood_tail(p);
    zeros(p, 12);
    u32(p, 0);                          // no crew hoods
    u32(p, 0);                          // order list
    p.push_back(0);
    p.push_back(17);                    // constable: ACTOR, stat quartet, orders
    m_base(p, 22, 32, 0x3333);
    actor_tail(p);
    p.push_back(1);
    p.push_back(2);
    p.push_back(3);
    p.push_back(9);
    u32(p, 0);
    p.push_back(0);
    u32(p, 0);                          // NameSet list

    const goc::data::Section15 s = goc::data::parse_section15(p);
    EXPECT(s.ok);
    EXPECT_EQ(s.records.size(), 3u);
    if (s.records.size() != 3) return;
    for (const goc::data::MobileRecord& m : s.records) {
        EXPECT_EQ(static_cast<int>(m.first_name), 7);
        EXPECT_EQ(static_cast<int>(m.second_name), 9);
        EXPECT_EQ(static_cast<int>(m.home_col), 12);
        EXPECT_EQ(static_cast<int>(m.home_row), 34);
        EXPECT_EQ(m.face_bits, kFace);
        EXPECT_EQ(static_cast<int>(m.gender_bit), 1);
        EXPECT_EQ(static_cast<int>(m.ethnic), 3);
    }
    for (std::size_t i = 0; i < 2; ++i) {   // the two gang units
        const goc::data::MobileRecord& m = s.records[i];
        EXPECT_EQ(m.gang, i == 0 ? 2 : 1);
        EXPECT(m.has_ao2);
        EXPECT_EQ(static_cast<int>(m.wage), 150);
        EXPECT_EQ(static_cast<int>(m.wage_demand), 160);
        EXPECT_EQ(static_cast<int>(m.intelligence), 40);
        EXPECT_EQ(static_cast<int>(m.age), 77);
        EXPECT_EQ(static_cast<int>(m.weapon), 9);
        EXPECT(m.has_skills);
        // skills 11..20 = Arson, Fists, Driving, Business, Stealth, Explosives,
        // Intimidation, Firearms, Knives, Organisation.
        EXPECT_EQ(static_cast<int>(m.skills_aux[0]), 11);
        EXPECT_EQ(static_cast<int>(m.skills_aux[1]), 12);
        EXPECT_EQ(static_cast<int>(m.skills_aux[2]), 13);
        EXPECT_EQ(static_cast<int>(m.skills_aux[3]), 16);
        EXPECT_EQ(static_cast<int>(m.skills_aux[4]), 19);
        EXPECT_EQ(static_cast<int>(m.business), 14);
        EXPECT_EQ(static_cast<int>(m.stealth), 15);
        EXPECT_EQ(static_cast<int>(m.intimidation), 17);
        EXPECT_EQ(static_cast<int>(m.firearms), 18);
        EXPECT_EQ(static_cast<int>(m.organisation), 20);
        EXPECT(m.order_ended);              // HOODREC tail byte 11 -> +0xB8 bit 1
    }
    // The constable walks no AO2 block and no HOODREC tail.
    const goc::data::MobileRecord& cop = s.records[2];
    EXPECT(!cop.has_ao2);
    EXPECT(!cop.has_skills);
    EXPECT_EQ(static_cast<int>(cop.wage), 0);
    EXPECT_EQ(static_cast<int>(cop.weapon), 0);
    EXPECT(!cop.order_ended);
    EXPECT_EQ(static_cast<int>(cop.police_stats[3]), 9);
}

// Scene1's city mobile list (section 15, top level): 377 constables and a sergeant,
// and 44 gang units (36 class-28 teams, 8 class-31 scheduled teams spawned as rank 28)
// carrying gang codes 10 / 8 / 11 / 15. Every one of the 422 now has the name indices,
// the face and the gender of its stream; the 44 also have a home cell, their
// Intelligence, skills, age, demand and the +0xB8 order-ended bit. None carries a
// weapon byte. The 29 class-24 sites walk an M base too and stay props.
GOC_TEST(rev5_scene1_mobile_list_persons_carry_their_authored_bytes) {
    const auto secs = rev5_test::scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::ScenarioContent sc = goc::data::parse_scenario_content(*secs, 40, 32);
    EXPECT(sc.mobiles_ok);
    int police = 0, police_named = 0, police_faced = 0, police_female = 0, police_home = 0;
    int units = 0, named = 0, faced = 0, female = 0, homed = 0, waged = 0, live_wage = 0;
    int armed = 0, ended = 0, armoury = 0, off_128 = 0, skilled = 0, aged = 0;
    int prop_bytes = 0;
    long baked[4] = {0, 0, 0, 0};
    int per_gang[4] = {0, 0, 0, 0};
    for (const goc::core::Entity& e : sc.mobiles) {
        if (e.kind != goc::core::EntityKind::Person) {
            if (e.face_bits != 0 || e.first_name != 0 || e.second_name != 0 || e.ethnic != 0)
                ++prop_bytes;
            continue;
        }
        const bool has_name = e.first_name != 0 || e.second_name != 0;
        if (e.raw_tag == 17 || e.raw_tag == 18) {
            ++police;
            police_named += has_name ? 1 : 0;
            police_faced += e.face_bits != 0 ? 1 : 0;
            police_female += e.gender == 2 ? 1 : 0;
            police_home += e.has_home ? 1 : 0;
        } else if (e.raw_tag == 28) {
            ++units;
            named += has_name ? 1 : 0;
            faced += e.face_bits != 0 ? 1 : 0;
            female += e.gender == 2 ? 1 : 0;
            homed += e.has_home ? 1 : 0;
            waged += e.baked_wage > 0 ? 1 : 0;
            live_wage += e.wage > 0 ? 1 : 0;
            armed += e.weapon != 0 ? 1 : 0;
            ended += e.order_ended ? 1 : 0;
            off_128 += e.intelligence != 128 ? 1 : 0;
            aged += e.age_base != 0 ? 1 : 0;
            bool any_skill = false;
            for (const std::uint8_t v : e.skills_aux) any_skill = any_skill || v != 128;
            skilled += any_skill ? 1 : 0;
            bool any_arm = false;
            for (const std::int32_t v : e.lt_armory) any_arm = any_arm || v != 0;
            armoury += any_arm ? 1 : 0;
            if (e.gang >= 0 && e.gang < 4) {
                baked[e.gang] += e.paid_wage();
                ++per_gang[e.gang];
                EXPECT_EQ(static_cast<int>(e.wage_demand), e.paid_wage());   // as authored
            }
        }
    }
    std::printf("  police %d: named %d, faced %d, female %d, home set %d\n", police,
                police_named, police_faced, police_female, police_home);
    std::printf("  gang units %d (%d/%d/%d/%d): named %d, faced %d, female %d, home %d, "
                "authored wage %d (live %d), weapon %d, order-ended %d, armoury %d, "
                "intelligence off 128 %d, skills %d, age %d\n",
                units, per_gang[0], per_gang[1], per_gang[2], per_gang[3], named, faced,
                female, homed, waged, live_wage, armed, ended, armoury, off_128, skilled,
                aged);
    std::printf("  authored wages by gang: %ld / %ld / %ld / %ld; props with person "
                "bytes %d\n", baked[0], baked[1], baked[2], baked[3], prop_bytes);
    EXPECT_EQ(police, 378);
    EXPECT_EQ(police_named, 378);
    EXPECT_EQ(police_faced, 378);
    EXPECT_EQ(police_home, 0);              // no AO2 block: the home stays unset
    EXPECT_EQ(units, 44);
    EXPECT_EQ(per_gang[0], 10);
    EXPECT_EQ(per_gang[1], 8);
    EXPECT_EQ(per_gang[2], 11);
    EXPECT_EQ(per_gang[3], 15);
    EXPECT_EQ(named, 44);
    EXPECT_EQ(faced, 44);
    EXPECT_EQ(homed, 44);
    EXPECT_EQ(waged, 44);
    EXPECT_EQ(live_wage, 0);                // off the weekly bill (0x6D3B20)
    EXPECT_EQ(armed, 0);                    // no weapon byte on any of them
    EXPECT_EQ(ended, 44);
    EXPECT_EQ(baked[0], 1333l);
    EXPECT_EQ(baked[1], 1047l);
    EXPECT_EQ(baked[2], 1502l);
    EXPECT_EQ(baked[3], 1806l);
    EXPECT_EQ(prop_bytes, 0);
}

// The bill is the gang lists' alone (retail's 0x6D3B20 at load: 3138 / 2604 / 2931 /
// 3417): the 44 units' authored wages are not in World::weekly_wages and
// not in the finance core's first bill.
GOC_TEST(rev5_scene1_wage_bill_leaves_the_mobile_list_units_out) {
    const auto secs = rev5_test::scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    static const long kBill[4] = {3138, 2604, 2931, 3417};
    for (std::size_t g = 0; g < 4; ++g) EXPECT_EQ(w.weekly_wages(g), kBill[g]);
    long listed[4] = {0, 0, 0, 0}, loose[4] = {0, 0, 0, 0};
    for (const goc::core::Entity& e : w.entities().all()) {
        if (e.kind != goc::core::EntityKind::Person || e.gang < 0 || e.gang > 3) continue;
        if (e.raw_tag < 26 || e.raw_tag > 31) continue;
        (e.source_section == 15 ? loose : listed)[e.gang] += e.wage;
    }
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(listed[g], kBill[g]);
        EXPECT_EQ(loose[g], 0l);
    }
}
