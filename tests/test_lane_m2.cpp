// (wave 41, 2026-11-22): AMBIENT-DRIVERS - retail's traffic spawn 0x53B0A0 makes each
// ambient car with no person (.3 / V3.4 / M2); the recode's synthetic tag-12 driver
// per ambient car is gone (GOCS v96), and a pre-v96 save drops them on load.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "core/move/driving.h"
#include "core/move/traffic.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool m2_install_present() {
    return fs::exists(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat");
}

std::optional<std::vector<goc::data::Section>> m2_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// The pre-v96 synthetic driver: a tag-12 person of the 0xFD load cohort.
bool m2_synthetic_driver(const Entity& e) {
    return e.kind == EntityKind::Person && e.raw_tag == 12 && e.source_section == 0xFD;
}

// A neutral tag-13 car of the ambient traffic (not the police fleet), on a drivable cell.
bool m2_ambient_car(const World& w, const Entity& e) {
    return e.kind == EntityKind::Vehicle && e.raw_tag == 13 && e.gang < 0 &&
           e.source_section != goc::core::TrafficSystem::kPoliceSource &&
           goc::core::TrafficSystem::drivable(w.grid()->at(e.fine_col, e.fine_row));
}

std::vector<char> m2_slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool m2_restamp(const std::string& p, std::uint32_t version) {
    std::vector<char> b = m2_slurp(p);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

}  // namespace

// 0x53B0A0 (.3): per car `new 0x164` + 0x605EB0 (van) or `new 0x168` + 0x5FA0D0
// (car), appended to the city's vehicle list; the constructors allocate nothing, and no stock
// scene has a tag 11 / 12 / 8 / 9 person. The car moves itself (vt+4 0x615E80 -> 0x7125C0).
// Before: one hidden tag-12 driver (source 0xFD) per ambient car. After: none, and the traffic
// still runs with no car of a gang moving driverless.
GOC_TEST(m2_ambient_traffic_carries_no_person) {
    if (!m2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = m2_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    const auto& all = w.entities().all();
    std::size_t drivers = 0, cars = 0, driven = 0;
    for (const Entity& e : all) {
        if (m2_synthetic_driver(e)) ++drivers;
        if (!m2_ambient_car(w, e)) continue;
        ++cars;
        if (e.driver_index1 != 0) ++driven;
    }
    std::printf("  store=%zu ambient cars=%zu driven=%zu synthetic drivers=%zu\n", all.size(),
                cars, driven, drivers);
    EXPECT(cars > 20u);
    EXPECT_EQ(drivers, 0u);
    EXPECT_EQ(driven, 0u);

    std::vector<std::uint32_t> start(all.size(), 0);
    for (std::size_t i = 0; i < all.size(); ++i)
        start[i] = (static_cast<std::uint32_t>(all[i].fine_col) << 16) | all[i].fine_row;
    w.debug_run_ticks(500);
    std::size_t moved = 0, aboard_unbound = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13 && e.gang < 0 &&
            e.source_section != goc::core::TrafficSystem::kPoliceSource) {
            EXPECT_EQ(e.driver_index1, 0u);
            if (((static_cast<std::uint32_t>(e.fine_col) << 16) | e.fine_row) != start[i])
                ++moved;
        }
        // Every hidden person is a journey's rider (a gang man or the police), bound.
        if (e.kind == EntityKind::Person && e.aboard && e.gang < 0 &&
            !(e.raw_tag >= 17 && e.raw_tag <= 20))
            ++aboard_unbound;
    }
    std::printf("  after 500 ticks: neutral cars moved=%zu driverless moves=%lld "
                "unbound riders=%zu\n",
                moved, w.driving().driverless_moves, aboard_unbound);
    EXPECT(moved > 20u);
    EXPECT_EQ(w.driving().driverless_moves, 0ll);
    EXPECT_EQ(aboard_unbound, 0u);
}

// GOCS v96: a pre-v96 store holds the synthetic driver block right after the garage cars.
// The load rebuilds it in place for the positional records and drops it: each driver is a
// tombstone (World::destroy_person: no person, not alive, off the map) and no car keeps one.
// The session's own v96 save comes back the same way; a pre-v96 image written without the
// block (a restamped fixture) loads as it is.
GOC_TEST(m2_a_pre_v96_save_drops_its_ambient_drivers) {
    if (!m2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = m2_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    const std::size_t fresh_n = w.entities().size();
    const std::size_t slot = w.legacy_driver_slot();
    const std::size_t n = w.legacy_driver_count();
    std::printf("  fresh store=%zu driver slot=%zu block=%zu\n", fresh_n, slot, n);
    EXPECT(n > 20u);
    EXPECT(w.debug_seed_legacy_drivers());
    EXPECT_EQ(w.entities().size(), fresh_n + n);
    w.debug_run_ticks(300);
    std::size_t live = 0;
    for (const Entity& e : w.entities().all())
        if (m2_synthetic_driver(e) && e.alive && e.aboard) ++live;
    EXPECT_EQ(live, n);

    const std::string tmp = goctest::temp_fixture("goc_m2_v95");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    EXPECT(m2_restamp(tmp, 95));
    World w2;
    EXPECT(w2.load(*secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    const auto& a1 = w.entities().all();
    const auto& a2 = w2.entities().all();
    EXPECT_EQ(a2.size(), a1.size());
    if (a2.size() != a1.size()) return;
    std::size_t tomb = 0, kept = 0, linked = 0, moved = 0;
    for (std::size_t i = 0; i < a2.size(); ++i) {
        const Entity& e = a2[i];
        if (m2_synthetic_driver(e) && e.alive) ++kept;
        if (i >= slot && i < slot + n) {
            if (e.kind == EntityKind::Unknown && !e.alive && !e.aboard) ++tomb;
            continue;
        }
        if (e.kind == EntityKind::Vehicle && e.driver_index1 > slot && e.driver_index1 <= slot + n)
            ++linked;
        if (e.fine_col != a1[i].fine_col || e.fine_row != a1[i].fine_row ||
            e.sub_x != a1[i].sub_x || e.sub_y != a1[i].sub_y)
            ++moved;
    }
    std::printf("  v95 load: tombstones=%zu live drivers=%zu cars linked=%zu moved=%zu\n", tomb,
                kept, linked, moved);
    EXPECT_EQ(tomb, n);
    EXPECT_EQ(kept, 0u);
    EXPECT_EQ(linked, 0u);
    EXPECT_EQ(moved, 0u);
    EXPECT_EQ(w2.destroyed_persons().size(), n);
    w2.debug_run_ticks(300);
    EXPECT_EQ(w2.driving().driverless_moves, 0ll);

    // The session's v96 save: the block over the live store, back as tombstones.
    const std::string tmp2 = goctest::temp_fixture("goc_m2_v96");
    EXPECT(goc::core::save_world_state(w2, "Scene1", tmp2));
    World w3;
    EXPECT(w3.load(*secs));
    EXPECT(goc::core::load_world_state(w3, "Scene1", tmp2));
    EXPECT_EQ(w3.entities().size(), w2.entities().size());
    std::size_t tomb3 = 0;
    if (w3.entities().size() == w2.entities().size())
        for (std::size_t k = slot; k < slot + n; ++k)
            if (w3.entities().all()[k].kind == EntityKind::Unknown) ++tomb3;
    EXPECT_EQ(tomb3, n);

    // A pre-v96 image written without the block loads as the live store.
    World w4;
    EXPECT(w4.load(*secs));
    const std::string tmp3 = goctest::temp_fixture("goc_m2_plain");
    EXPECT(goc::core::save_world_state(w4, "Scene1", tmp3));
    EXPECT(m2_restamp(tmp3, 95));
    World w5;
    EXPECT(w5.load(*secs));
    EXPECT(goc::core::load_world_state(w5, "Scene1", tmp3));
    EXPECT_EQ(w5.entities().size(), fresh_n);
    EXPECT(w5.destroyed_persons().empty());

    std::error_code ec;
    fs::remove(tmp, ec);
    fs::remove(tmp2, ec);
    fs::remove(tmp3, ec);
}
