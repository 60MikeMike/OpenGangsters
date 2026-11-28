// (wave 40, 2026-11-22): SEED-KNOWN-RIDER - a scenario's people load their identity
// bits (person +0x84 bits 8..11) as authored; GEN-IDLE-KILLED / GEN-IDLE-RAIDS pins.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

std::optional<std::vector<goc::data::Section>> z3_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// Every AO2 record of the scenario (the four gang sections and section 15): id -> +0x84.
std::map<std::uint32_t, std::uint32_t> z3_authored_flags84(
    const std::vector<goc::data::Section>& secs) {
    std::map<std::uint32_t, std::uint32_t> f84;
    const auto take = [&](const goc::data::MobileRecord& m) {
        if (m.has_ao2) f84[m.id] = m.flags84;
    };
    const auto gs = goc::data::parse_gang_sections(secs);
    for (const auto& d : gs.gangs) {
        take(d.boss);
        if (d.has_accountant) take(d.accountant);
        if (d.has_lawyer) take(d.lawyer);
        for (const auto& m : d.lieutenants) take(m);
        for (const auto& m : d.owners) take(m);
        for (const auto& m : d.hoods) take(m);
        for (const auto& m : d.reserve) take(m);
        for (const auto& c : d.crew_hoods) take(c.record);
    }
    for (const auto& s : secs)
        if (s.id == 15)
            for (const auto& m : goc::data::parse_section15(s.data).records) take(m);
    return f84;
}

}  // namespace

// SEED-KNOWN-RIDER (.3): 0x44A350 reads a person's +0x84 whole and a scenario load
// runs no occupier install (0x524500 binds by id), so no reveal's identity rider (0x4615A0 via
// 0x4077C0) runs: every loaded person's identity bits are its record's bits 8..11 (the own
// gang's bit implied, not stored). The census of the ten scenes: people with a rival's bit
// authored (Scene1 88 of its 141 gang people; 87 of them 0xF).
GOC_TEST(z3_scene_people_load_their_authored_identity_bits) {
    static const int kCross[10] = {88, 86, 58, 78, 64, 71, 71, 78, 60, 84};
    for (int sc = 1; sc <= 10; ++sc) {
        const std::string scene = "Scene" + std::to_string(sc);
        const auto secs = z3_sections(scene);
        if (!secs) {
            std::printf("  (skipped: no install)\n");
            return;
        }
        const auto f84 = z3_authored_flags84(*secs);
        World w;
        EXPECT(w.load(*secs));
        int with_record = 0, cross = 0, match = 0;
        for (const Entity& e : w.entities().all()) {
            if (e.kind != EntityKind::Person) continue;
            const auto it = f84.find(e.id);
            if (it == f84.end()) continue;
            ++with_record;
            unsigned want = (it->second >> 8) & 0xFu;
            if (e.gang >= 0 && e.gang <= 3) want &= ~(1u << static_cast<unsigned>(e.gang));
            if (want != 0) ++cross;
            if (static_cast<unsigned>(e.identity_known_mask) == want) ++match;
        }
        EXPECT(with_record > 0);
        EXPECT_EQ(cross, kCross[sc - 1]);
        EXPECT_EQ(match, with_record);
    }
}
