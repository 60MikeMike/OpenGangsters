// Section-15 mobile-entity parser tests: cursor-exact walk on every stock scene
// with the record counts the Python oracle reports,
// plus placement invariants and World integration (entities present + classified).
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

std::optional<Bytes> read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return std::nullopt;
    return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::data::Section15> parse_scene(int n, std::uint32_t* fw = nullptr,
                                                std::uint32_t* fh = nullptr) {
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" /
                         ("Scene" + std::to_string(n) + ".dat"));
    if (!raw) return std::nullopt;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    const goc::data::Section* s15 = nullptr;
    const goc::data::Section* s2 = nullptr;
    for (const auto& s : secs) {
        if (s.id == 15) s15 = &s;
        if (s.id == 2) s2 = &s;
    }
    if (!s15) return std::nullopt;
    if (fw && fh && s2 && s2->data.size() >= 16) {
        std::uint32_t w, h;
        std::memcpy(&w, s2->data.data() + 8, 4);
        std::memcpy(&h, s2->data.data() + 12, 4);
        *fw = w * 5;
        *fh = h * 5;
    }
    return goc::data::parse_section15(s15->data);
}

}  // namespace

// Oracle ground truth (2026-07-08; Scene10 added
// 2026-11-02 from the stock install — it used to hold a mutable Scene1 copy):
// top-level record counts per stock scene, all ten EXACT.
GOC_TEST(s15_all_scenes_parse_exact_with_oracle_counts) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const std::map<int, std::size_t> expected = {
        {1, 13917}, {2, 2878}, {3, 1772}, {4, 4123}, {5, 3530},
        {6, 3754}, {7, 10932}, {8, 7450}, {9, 5611}, {10, 3538},
    };
    for (const auto& [n, count] : expected) {
        auto p = parse_scene(n);
        EXPECT(p.has_value());
        if (!p) continue;
        EXPECT(p->ok);
        EXPECT_EQ(p->records.size(), count);
    }
}

GOC_TEST(s15_scene1_tag_histogram_matches_oracle) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto p = parse_scene(1);
    EXPECT(p.has_value() && p->ok);
    if (!p || !p->ok) return;
    std::map<int, int> hist;
    for (const auto& m : p->records) hist[m.tag]++;
    EXPECT_EQ(hist[13], 1);      // one typed vehicle
    EXPECT_EQ(hist[15], 13465);  // extortion markers
    EXPECT_EQ(hist[17], 377);    // police constables
    EXPECT_EQ(hist[18], 1);      // police sergeant (+ squad embedded)
    EXPECT_EQ(hist[24], 29);     // building entities
    EXPECT_EQ(hist[28], 36);     // business owners
    EXPECT_EQ(hist[31], 8);      // lieutenants (ScheduledOrg walk)
}

GOC_TEST(s15_patrol_area_bitmaps_captured) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto p = parse_scene(1);
    EXPECT(p.has_value() && p->ok);
    if (!p || !p->ok) return;
    // The police sergeant (tag 18) ships a 40x32 beat bitmap in its first
    // order's blob A (the only pre-authored orders).
    int with_area = 0, blocks_total = 0;
    for (const auto& m : p->records) {
        if (m.tag != 17 && m.tag != 18) continue;
        if (m.area_bits.empty()) continue;
        ++with_area;
        EXPECT_EQ(m.area_w, 40u);
        EXPECT_EQ(m.area_h, 32u);
        int set = 0;
        for (int bc = 0; bc < 40; ++bc)
            for (int br = 0; br < 32; ++br)
                if (m.block_in_area(bc, br)) ++set;
        blocks_total += set;
        EXPECT(set > 0 && set <= 40 * 32);
    }
    std::printf("  police with beat bitmaps: %d, blocks marked: %d\n",
                with_area, blocks_total);
    EXPECT(with_area >= 1);   // at least the sergeant carries a beat
}

GOC_TEST(s15_placements_in_bounds_and_gangs_sane) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int n : {1, 3, 7}) {
        std::uint32_t fw = 0, fh = 0;
        auto p = parse_scene(n, &fw, &fh);
        EXPECT(p.has_value() && p->ok && fw && fh);
        if (!p || !p->ok || !fw) continue;
        std::size_t placed = 0, out_of_bounds = 0, bad_gang = 0;
        for (const auto& m : p->records) {
            if (m.fine_col == 0xFFFF || m.fine_row == 0xFFFF) continue;  // unplaced
            ++placed;
            if (m.fine_col >= fw || m.fine_row >= fh) ++out_of_bounds;
            if (m.gang != -1 && (m.gang < 0 || m.gang > 15)) ++bad_gang;
        }
        EXPECT(placed > 0);
        EXPECT_EQ(out_of_bounds, 0u);
        EXPECT_EQ(bad_gang, 0u);
    }
}

GOC_TEST(s15_world_gets_mobile_entities) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
    EXPECT(raw.has_value());
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    EXPECT(w.load(secs));
    // Scene1 section 15 contributes: 377 constables + 1 sergeant + 36 owners
    // + 8 lieutenants + 1 car + 29 building-site props (markers/descriptors
    // skipped; EntityKind::Building stays reserved for the section-5 anchors).
    std::size_t police = 0, vehicles = 0, sites24 = 0, buildings5 = 0;
    for (const auto& e : w.entities().all()) {
        if (e.raw_tag == 17 || e.raw_tag == 18) ++police;
        // Scenario-sourced vehicles only: World::load also tops up ambient
        // road traffic (TrafficSystem::spawn_ambient, source_section 0xFD).
        if (e.kind == goc::core::EntityKind::Vehicle && e.source_section == 15)
            ++vehicles;
        if (e.raw_tag == 24 && e.kind == goc::core::EntityKind::Prop) ++sites24;
        if (e.kind == goc::core::EntityKind::Building) ++buildings5;
    }
    EXPECT_EQ(police, 378u);
    EXPECT_EQ(vehicles, 1u);
    EXPECT_EQ(sites24, 29u);
    EXPECT_EQ(buildings5, 4u);  // section-5 anchors untouched by the s15 merge
}

// / L1-18 (F17/F22/H17/K21): the stock census of the
// section-15 runtime cohort (tags 16/21/22, routed to live Persons) and of
// the PCORE flags96 bit 7 suppressed/inside bit (0x610430's +96 bit 0) on
// the small-family records of sections 14 and 15.
GOC_TEST(scenario_s15_cohort_and_pcore_bits) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t cohort = 0, suppressed = 0, mounted = 0, pcore = 0,
                s14_suppressed = 0;
    for (int n = 1; n <= 10; ++n) {
        auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" /
                             ("Scene" + std::to_string(n) + ".dat"));
        EXPECT(raw.has_value());
        if (!raw) continue;
        Bytes decomp = goc::data::decompress(*raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        for (const auto& s : secs) {
            if (s.id == 15) {
                const auto p = goc::data::parse_section15(s.data);
                EXPECT(p.ok);
                for (const auto& m : p.records) {
                    if (m.tag == 16 || m.tag == 21 || m.tag == 22) ++cohort;
                    if (m.tag >= 8 && m.tag <= 13) ++pcore;
                    if (m.suppressed) ++suppressed;
                    if (m.mounted) ++mounted;
                    if (m.tag < 8 || m.tag > 13) EXPECT(!m.suppressed);
                }
            } else if (s.id == 14) {
                const auto t = goc::data::parse_section14(s.data);
                EXPECT(t.ok);
                for (const auto* v : {&t.civilians, &t.vehicles, &t.el_trains})
                    for (const auto& m : *v) {
                        ++pcore;
                        if (m.suppressed) { ++suppressed; ++s14_suppressed; }
                        if (m.mounted) ++mounted;
                    }
            }
        }
    }
    std::printf("  stock: s15 cohort 16/21/22 = %zu; PCORE records %zu, "
                "suppressed %zu, mounted %zu\n",
                cohort, pcore, suppressed, mounted);
    EXPECT(pcore > 0);
    EXPECT_EQ(cohort, 0u);
    // The bit is LIVE stock data: 101 section-14 ambient civilians (tag 12)
    // and 119 baked cars (tag 13) across Scene1-10 start suppressed; no
    // section-15 record and no train carries it.
    EXPECT_EQ(suppressed, 220u);
    EXPECT_EQ(s14_suppressed, 220u);
    EXPECT_EQ(mounted, 12u);
}

// PeopleSprites.dat bank stats and the
// closure invariant that every scenario person's sprite state resolves.
GOC_TEST(people_bank_parses_with_spec_stats) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    EXPECT(pal.has_value());
    if (!pal) return;
    auto bank = goc::assets::PeopleBank::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal);
    EXPECT(bank.has_value());
    if (!bank) return;
    EXPECT_EQ(bank->type_count(), 1632u);
    EXPECT_EQ(bank->anim_count(), 101u);
    EXPECT_EQ(bank->sprite_count(), 21880u);
    // Anim 0 = walk (8 facings x 12 frames); anim 16 = stand (8 x 1).
    EXPECT_EQ(bank->anim(0).size(), 8u);
    EXPECT_EQ(bank->anim(0)[0].frames.size(), 12u);
    EXPECT_EQ(bank->anim(16).size(), 8u);
    EXPECT_EQ(bank->anim(16)[0].frames.size(), 1u);
}

GOC_TEST(people_scene1_sprite_state_resolves) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    auto bank = pal ? goc::assets::PeopleBank::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal)
                    : std::nullopt;
    if (!bank) { std::printf("  (skipped: no people bank)\n"); return; }
    auto raw = read_file(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
    EXPECT(raw.has_value());
    if (!raw) return;
    Bytes decomp = goc::data::decompress(*raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    EXPECT(w.load(secs));
    std::size_t persons = 0, bad = 0, police_row = 0;
    for (const auto& e : w.entities().all()) {
        if (e.kind != goc::core::EntityKind::Person) continue;
        ++persons;
        if (!bank->valid_row(e.sprite_row) || !bank->valid_anim(e.anim_id)) ++bad;
        // Oracle: constables carry appearance rows 1620 (constable)/1624 (senior).
        if (e.raw_tag == 17 && (e.sprite_row == 1620 || e.sprite_row == 1624))
            ++police_row;
    }
    EXPECT(persons > 2000);       // 1,996 civ16 + 377 constables + owners + ...
    EXPECT_EQ(bad, 0u);           // spec §5.2: 0 bad references
    EXPECT(police_row > 300);     // the muster + station constables
}
