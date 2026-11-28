// The persons embedded in the mayor org and the F.B.I.
// department, the prisoner record's drawn lists (0x4A6C60), Retry Order's target and gate
// (0x4AF490, 0x4AF560), and their GOCS v59 tail.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::World;

namespace {
using Bytes = std::vector<std::uint8_t>;
bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}
std::size_t human_of(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}
std::optional<goc::data::NamesDat> names() {
    return goc::data::NamesDat::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat").string());
}
std::size_t first_rival(const World& w, std::size_t human, int tag) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != static_cast<int>(human) && all[i].raw_tag == tag)
            return i;
    return SIZE_MAX;
}
}  // namespace

// Scene1 authors both persons: their bytes go through the one name getter (0x58DEC0), and
// each stands on his post from section 2's bank (0x4BD310 L209, 0x4F3EA0 L61).
GOC_TEST(b25_scene1_authors_the_mayor_and_the_fbi_head) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto nm = names();
    EXPECT(nm.has_value());
    if (!nm) return;
    w->set_names(&*nm);
    std::string first, sur;
    EXPECT(w->official_name(World::kOfficialMayor, first, sur));
    EXPECT(!first.empty() && !sur.empty());
    std::printf("  mayor: %s %s (group %u, %u, %u, female %u) post %d,%d\n", first.c_str(), sur.c_str(),
                w->official_person(0).ethnic, w->official_person(0).first, w->official_person(0).second,
                w->official_person(0).female, w->official_post(0).col, w->official_post(0).row);
    EXPECT(w->official_name(World::kOfficialFbiHead, first, sur));
    EXPECT(!first.empty() && !sur.empty());
    std::printf("  fbi head: %s %s (group %u, %u, %u, female %u) post %d,%d\n", first.c_str(), sur.c_str(),
                w->official_person(1).ethnic, w->official_person(1).first, w->official_person(1).second,
                w->official_person(1).female, w->official_post(1).col, w->official_post(1).row);
    // The F.B.I.'s post in Scene1 is (126,62).
    EXPECT_EQ(w->official_post(World::kOfficialFbiHead).col, 126);
    EXPECT_EQ(w->official_post(World::kOfficialFbiHead).row, 62);
}

// 0x75F940 L220-229: the price is paid and the person's +0x24 bit is set; class 0x22 has no
// favour arm, so the F.B.I. head gets the mark and nothing else.
GOC_TEST(b25_bribing_an_embedded_person_marks_him) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    w->debug_set_gang_cash(human, 1000000);
    const auto cash0 = w->gangs()[human].cash;
    const int q = w->bribe_official_quote(human, World::BribeTarget::FbiHead);
    EXPECT_EQ(q, 300 + 300 * 128 / 255);   // PEOPLE, 0x5DD7C0
    const auto zeal0 = w->justice().fbi().zeal;
    EXPECT(w->bribe_official(human, World::BribeTarget::FbiHead));
    EXPECT_EQ(static_cast<long long>(w->gangs()[human].cash), static_cast<long long>(cash0 - q));
    EXPECT((w->official_person(World::kOfficialFbiHead).bribed & (1u << human)) != 0);
    EXPECT_EQ(static_cast<int>(w->justice().fbi().zeal), static_cast<int>(zeal0));
    EXPECT_EQ(static_cast<int>(w->official_person(World::kOfficialMayor).bribed), 0);
    EXPECT(w->bribe_official(human, World::BribeTarget::Mayor));
    EXPECT((w->official_person(World::kOfficialMayor).bribed & (1u << human)) != 0);
}

// 0x4A6C60: age >> 3 persons and age >> 4 buildings, none the captor knows, no repeats; the
// draw leaves the main stream alone, and 0x4A7A10 reveals the lists and nothing else.
GOC_TEST(b25_prisoner_told_lists_follow_his_age) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    const std::size_t rival = first_rival(*w, human, 28);
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    auto& all = w->entities_mutable().all_mutable();
    std::size_t mine = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mine == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag == 28)
            mine = i;
    EXPECT(mine != SIZE_MAX);
    if (mine == SIZE_MAX) return;
    const int vg = all[rival].gang;
    const auto bbit = static_cast<std::uint8_t>(1u << human);
    for (auto& e : all)
        if (e.gang == vg) e.identity_known_mask = static_cast<std::uint8_t>(e.identity_known_mask & ~bbit);

    goc::core::Abduction young;
    young.captor_index1 = static_cast<std::uint32_t>(mine) + 1;
    young.captive_index1 = static_cast<std::uint32_t>(rival) + 1;
    all[rival].age_base = 7;
    w->orders().draw_prisoner_told(young, w->entities_mutable());
    EXPECT_EQ(young.told_persons.size(), std::size_t{0});
    EXPECT_EQ(young.told_cells.size(), std::size_t{0});

    goc::core::Abduction ab = young;
    all[rival].age_base = 24;   // three names
    w->orders().draw_prisoner_told(ab, w->entities_mutable());
    EXPECT_EQ(ab.told_persons.size(), std::size_t{3});
    for (std::size_t i = 0; i < ab.told_persons.size(); ++i) {
        const auto& t = all[ab.told_persons[i] - 1];
        EXPECT_EQ(t.gang, vg);
        EXPECT(!(t.identity_known_mask & bbit));
        for (std::size_t j = i + 1; j < ab.told_persons.size(); ++j)
            EXPECT(ab.told_persons[i] != ab.told_persons[j]);
    }
    EXPECT(ab.told_cells.size() <= std::size_t{1});

    // A hood's record is never drawn (0x4D45B0 @0x4D578C registers tags 26 / 27, 28 / 31).
    const std::size_t civ = first_rival(*w, human, 29);
    if (civ != SIZE_MAX) {
        goc::core::Abduction hood;
        hood.captor_index1 = young.captor_index1;
        hood.captive_index1 = static_cast<std::uint32_t>(civ) + 1;
        all[civ].age_base = 80;
        w->orders().draw_prisoner_told(hood, w->entities_mutable());
        EXPECT_EQ(hood.told_persons.size(), std::size_t{0});
    }

    // The reveal: the three named, nobody else of his gang.
    ab.held = true;
    all[mine].intimidation = 255;
    all[rival].loyalty = 0;
    w->orders().abductions_mutable().push_back(ab);
    w->debug_run_weekly_knowledge();
    int known = 0;
    for (const auto& e : w->entities().all())
        if (e.gang == vg && (e.identity_known_mask & bbit)) ++known;
    EXPECT_EQ(known, 3);
}

// R10 (main's approval): +0x9D is the live byte; the week no longer adds to it (0x460300
// L97-L99 steps it at the reset; the old derivation is Entity::legacy_age, pinned in
// r10_legacy_age_derivation).
GOC_TEST(b25_age_counts_weeks_served) {
    goc::core::Entity e;
    e.age_base = 10;
    EXPECT_EQ(e.age_weeks(0), 10);
    EXPECT_EQ(e.age_weeks(5), 10);
    e.age_base = 0;
    e.joined_week = 4;   // hired in week index 3
    EXPECT_EQ(e.age_weeks(3), 0);
    EXPECT_EQ(e.age_weeks(9), 0);
    e.age_base = 250;
    e.joined_week = 0;
    EXPECT_EQ(e.age_weeks(100), 250);
}

// Scene1's press walkers (section 5 L4): 8 per org, and a violent crime in an
// org's area sends one out, who raises his camera, shoots, and fires the sound's event frame
// at action 7 (0x702B40 L80), then walks back indoors.
GOC_TEST(b25_press_walkers_work_a_crime) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto& rp = w->reporters();
    EXPECT_EQ(rp.orgs().size(), std::size_t{4});
    EXPECT_EQ(rp.walkers().size(), std::size_t{32});
    if (rp.walkers().empty()) return;
    int areas = 0;
    for (const auto& o : rp.orgs()) {
        std::printf("  org office %d,%d area %ux%u\n", o.office_col, o.office_row, o.w, o.h);
        if (o.w > 0 && !o.area.empty()) ++areas;
    }
    EXPECT_EQ(areas, 4);
    // Live retail, Scene1 (org+204, in list order) and the areas' quadrants.
    EXPECT_EQ(static_cast<int>(rp.orgs()[0].office_col), 128);
    EXPECT_EQ(static_cast<int>(rp.orgs()[0].office_row), 36);
    EXPECT_EQ(static_cast<int>(rp.orgs()[3].office_col), 91);
    EXPECT_EQ(static_cast<int>(rp.orgs()[3].office_row), 113);
    EXPECT(rp.orgs()[0].covers(0, 0) && rp.orgs()[0].covers(19, 15) && !rp.orgs()[0].covers(20, 0));
    EXPECT(rp.orgs()[2].covers(20, 16) && rp.orgs()[2].covers(39, 31) && !rp.orgs()[2].covers(0, 16));
    const auto& first = w->entities().all()[rp.walkers()[0].entity_index];
    EXPECT_EQ(static_cast<int>(first.raw_tag), 25);
    EXPECT_EQ(static_cast<int>(first.anim_set), 6);
    EXPECT_EQ(static_cast<int>(first.fine_col), 128);
    EXPECT_EQ(static_cast<int>(first.fine_row), 36);

    // 0x6EFB60's kinds: not a raid, yes a bomb. A street cell in the first org's area.
    auto& mut = w->reporters_mutable();
    const auto& org0 = rp.orgs()[0];
    int cc = -1, cr = -1;
    for (int y = 0; y < static_cast<int>(org0.h) && cc < 0; ++y)
        for (int x = 0; x < static_cast<int>(org0.w) && cc < 0; ++x)
            if (org0.covers(x, y))
                for (int k = 0; k < 25 && cc < 0; ++k)
                    if (w->movement().walkable(x * 5 + k % 5, y * 5 + k / 5)) {
                        cc = x * 5 + k % 5;
                        cr = y * 5 + k / 5;
                    }
    EXPECT(cc >= 0);
    if (cc < 0) return;
    EXPECT(!mut.report_crime(0x15, static_cast<std::uint16_t>(cc), static_cast<std::uint16_t>(cr)));
    EXPECT(mut.report_crime(0x19, static_cast<std::uint16_t>(cc), static_cast<std::uint16_t>(cr)));

    int shots = 0;
    bool out = false, home = false;
    w->set_ticks_per_week(200000);
    for (int i = 0; i < 60000 && !home && w->week() == 0; ++i) {
        w->advance(0.03);
        for (const auto& c : w->orders().take_combat_cues())
            if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimCamera) ++shots;
        bool any = false;
        for (const auto& wk : rp.walkers()) any = any || wk.mode != 0;
        if (any) out = true;
        if (out && !any) home = true;
    }
    EXPECT(out);
    std::printf("  out %d home %d shots %d week %u\n", out, home, shots, w->week());
    EXPECT(shots >= 4 && shots <= 7);   // count 8..14, one photograph per even value

    // 0x660B70 L127-168, seen live: at the first rollover all four of Scene1's orgs go, with
    // their walkers, because none stands on a newspaper's master.
    w->set_ticks_per_week(100);
    for (int i = 0; i < 2000 && w->week() == 0; ++i) w->advance(0.05);
    EXPECT(w->week() >= 1u);
    int gone = 0;
    for (const auto& o : rp.orgs()) gone += o.gone ? 1 : 0;
    EXPECT_EQ(gone, 4);
    for (const auto& wk : rp.walkers()) EXPECT(!w->entities().all()[wk.entity_index].alive);
    EXPECT(!mut.report_crime(0x19, static_cast<std::uint16_t>(cc), static_cast<std::uint16_t>(cr)));
}

// The v59 tail: the two persons, each result's target, the authored ages.
GOC_TEST(b25_gocs_v59_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    w->debug_set_gang_cash(human, 1000000);
    EXPECT(w->bribe_official(human, World::BribeTarget::FbiHead));
    auto& all = w->entities_mutable().all_mutable();
    std::size_t mine = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && mine == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag == 28)
            mine = i;
    EXPECT(mine != SIZE_MAX);
    if (mine == SIZE_MAX) return;
    const std::size_t rival = first_rival(*w, human, 28);
    EXPECT(rival != SIZE_MAX);
    if (rival == SIZE_MAX) return;
    w->orders().log_order_result(mine, all[mine], goc::core::OrderKind::KillPerson, 5, 6,
                                 goc::core::kResultFailed, {},
                                 static_cast<std::uint32_t>(rival) + 1);
    all[rival].age_base = 77;
    const auto fbi = w->official_person(World::kOfficialFbiHead);

    const std::string tmp = goctest::temp_fixture("goc_b25_v59");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& fbi2 = w2->official_person(World::kOfficialFbiHead);
    EXPECT_EQ(static_cast<int>(fbi2.first), static_cast<int>(fbi.first));
    EXPECT_EQ(static_cast<int>(fbi2.second), static_cast<int>(fbi.second));
    EXPECT_EQ(static_cast<int>(fbi2.bribed), static_cast<int>(fbi.bribed));
    EXPECT_EQ(static_cast<int>(w2->entities().all()[rival].age_base), 77);
    bool found = false;
    for (const auto& r : w2->orders().result_log())
        if (r.target_index1 == static_cast<std::uint32_t>(rival) + 1) found = true;
    EXPECT(found);
}
