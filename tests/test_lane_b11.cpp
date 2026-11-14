// (batch 2, 2026-11-04): the police / justice / entity-sweep /
// riding rows — (the tag-15 keepers' witness machinery
// §6), plus the GOCS v47 ladder.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/witness.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::GangDef;
using goc::core::MarkerWitness;
using goc::core::WitnessPost;
using goc::core::WitnessSystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<GangDef>& gangs_of(goc::core::World& w) {
    return const_cast<std::vector<GangDef>&>(w.gangs());
}

EntityStore& store_of(goc::core::World& w) {
    return const_cast<EntityStore&>(w.entities());
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::ifstream in(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(in),
                        std::istreambuf_iterator<char>()};
    in.close();
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

Entity gangster(std::uint32_t id, int gang, std::uint16_t c, std::uint16_t r) {
    Entity e;
    e.id = id;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.gang = gang;
    e.stealth = 0;
    e.fine_col = c;
    e.fine_row = r;
    return e;
}

}  // namespace

// ---- 0x5A3F10 prune -------------------------------------------------
// A dead / >3-cells slot drops: vt+0x94 with its 2-bit code (gang +0x520 -1,
// +0x524 -1 on turf), the tail memcpy'd down (the old last dword STAYS), the
// +0x51 field shifted, --count — and the index still advances, so the
// shifted-in slot is skipped until the next prune.
GOC_TEST(sweep15_prune_compacts_and_skips_the_shifted_slot) {
    EntityStore es;
    es.add(gangster(1, 1, 10, 10));   // idx1 1: dead
    es.add(gangster(2, 1, 30, 10));   // idx1 2: far (20 cells)
    es.add(gangster(3, 2, 11, 11));   // idx1 3: valid
    es.all_mutable()[0].alive = false;
    std::vector<GangDef> gangs(4);
    gangs[0].witness_count = 3;
    MarkerWitness m;
    m.slot = {1, 2, 3, 0};
    m.count = 3;
    m.gang_bits = 0 | (0 << 2) | (3 << 4);   // codes 0, 0, 3
    WitnessSystem::prune(m, 10, 10, es, gangs);
    // i=0 drops idx1 1 (code 0): slots -> {2,3,0,0}, bits >>2 -> {0,3}, the
    // index advances to 1 (idx1 3, valid) — idx1 2 now at slot 0 is SKIPPED.
    EXPECT_EQ(static_cast<int>(m.count), 2);
    EXPECT_EQ(m.slot[0], 2u);
    EXPECT_EQ(m.slot[1], 3u);
    EXPECT_EQ(m.slot[2], 0u);
    EXPECT_EQ(static_cast<int>(m.gang_bits), 3 << 2);
    EXPECT_EQ(gangs[0].witness_count, 2);
    // The next prune catches the far one.
    WitnessSystem::prune(m, 10, 10, es, gangs);
    EXPECT_EQ(static_cast<int>(m.count), 1);
    EXPECT_EQ(m.slot[0], 3u);
    EXPECT_EQ(static_cast<int>(m.gang_bits), 3);
    EXPECT_EQ(gangs[0].witness_count, 1);
}

// ---- 0x5A3C90 record + vt+0x98 + the 4-slot wrap ---------------
GOC_TEST(sweep15_record_writes_owner_code_seen_byte_and_counters) {
    EntityStore es;
    for (std::uint32_t k = 0; k < 5; ++k)
        es.add(gangster(100 + k * 7919, 1, 20, 20));
    std::vector<GangDef> gangs(4);
    Cell home;
    home.type = 3;
    home.occupied = 1;
    home.racket_gang = 2;   // owner: gang 2 (src gang 1 differs)
    home.fine_col = 20;
    home.fine_row = 20;
    es.all_mutable()[0].territory_gang = 2;   // on the owner's turf
    WitnessSystem ws;
    std::vector<WitnessPost> posts;
    MarkerWitness m;
    int recorded = 0;
    for (std::uint32_t k = 0; k < 5; ++k) {
        const std::uint8_t before = m.count;
        ws.on_gangster_seen(m, 77, home, k + 1, es, gangs, 9, 2, posts);
        if (m.count != before) ++recorded;
    }
    // Stealth 0: every roll but a zero byte passes. Each record writes the
    // OWNER's code (2), 166 into the src's +0x5C+2 and gang 2's +0x520.
    EXPECT(recorded >= 4);
    EXPECT_EQ(gangs[2].witness_count, recorded);
    EXPECT_EQ(gangs[2].witness_on_turf,
              es.all()[0].seen_cooldown[2] == WitnessSystem::kSeenByte ? 1 : 0);
    for (const Entity& e : es.all())
        if (e.seen_cooldown[2]) EXPECT_EQ(static_cast<int>(e.seen_cooldown[2]), 166);
    // The fifth record wraps the 2-bit count (slot[3] then count 0).
    if (recorded == 5) {
        EXPECT_EQ(static_cast<int>(m.count), 1);
        EXPECT_EQ(m.slot[0], 5u);
    }
    // Arm 1 + arm 2: on the home cell every record posts twice into the
    // owner's (here: the human) inbox.
    EXPECT_EQ(static_cast<int>(posts.size()), 2 * recorded);
    // Own-gang men are never recorded (owner == src gang).
    MarkerWitness m2;
    home.racket_gang = 1;
    ws.on_gangster_seen(m2, 77, home, 1, es, gangs, 9, 2, posts);
    EXPECT_EQ(static_cast<int>(m2.count), 0);
}

// ---- the one-slot mailbox (0x5A40C0 / 0x5A3C70) is lossy --------
GOC_TEST(sweep15_mailbox_last_writer_wins_on_the_64_tick_boundary) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    std::size_t site_i = SIZE_MAX;
    for (std::size_t i = 0; i < grid.cells().size(); ++i) {
        const Cell& c = grid.cells()[i];
        if (c.type == 3 && c.occupied && c.master_col == 0xFFFF &&
            c.master_row == 0xFFFF) {
            site_i = i;
            break;
        }
    }
    EXPECT(site_i != SIZE_MAX);
    if (site_i == SIZE_MAX) return;
    Cell& site = grid.cells_mutable()[site_i];
    const int owner = 0;
    site.racket_gang = static_cast<std::int8_t>(owner);
    auto& es = store_of(*w);
    const std::size_t a = es.size();
    es.add(gangster(0xBB000001u, 1, site.fine_col, site.fine_row));
    es.add(gangster(0xBB000002u, 1, site.fine_col, site.fine_row));
    WitnessSystem& ws = w->witnesses();
    // Latch every gangster where he stands: no entry broadcast interferes.
    ws.prev_cell().assign(es.size(), 0xFFFFFFFFu);
    for (std::size_t i = 0; i < es.size(); ++i)
        ws.prev_cell()[i] = (static_cast<std::uint32_t>(es.all()[i].fine_row) << 16) |
                            es.all()[i].fine_col;
    MarkerWitness& m = ws.keeper(site_i);
    WitnessSystem::set_pending(m, static_cast<std::uint32_t>(a + 1), 9);
    WitnessSystem::set_pending(m, static_cast<std::uint32_t>(a + 2), 9);
    EXPECT_EQ(m.pending1, static_cast<std::uint32_t>(a + 2));
    // Drive the keeper's Update to its next 64th tick directly.
    std::vector<WitnessPost> posts;
    auto& gangs = gangs_of(*w);
    for (int t = 0; t < 64 && ws.keeper(site_i).pending1; ++t)
        ws.tick(es, grid, gangs, -1, posts);
    const MarkerWitness& k = ws.keeper(site_i);
    EXPECT_EQ(k.pending1, 0u);
    EXPECT(!k.is_witness_of(static_cast<std::uint32_t>(a + 1)));
    // The second writer was delivered (unless its byte roll was 0).
    std::printf("  keeper count %d, slot0 %u\n", static_cast<int>(k.count), k.slot[0]);
}

// ---- 0x5A40E0 weekly clear (no notices) -------------------------
GOC_TEST(sweep15_weekly_reset_clears_without_notices) {
    WitnessSystem ws;
    MarkerWitness& m = ws.keeper(5);
    m.slot = {9, 8, 0, 0};
    m.count = 2;
    m.gang_bits = 0x5;
    m.pending1 = 9;
    ws.weekly_reset();
    EXPECT_EQ(static_cast<int>(ws.keeper(5).count), 0);
    EXPECT_EQ(static_cast<int>(ws.keeper(5).gang_bits), 0);
    EXPECT_EQ(ws.keeper(5).pending1, 0u);
    EXPECT_EQ(ws.keeper(5).slot[0], 9u);   // the dwords stay (count = 0)
}

// ---- 0x462820 territory byte + the +0x524 move ------------------
GOC_TEST(sweep15_territory_update_moves_the_on_turf_count) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& grid = const_cast<goc::core::CityGrid&>(*w->grid());
    auto* cl = grid.block_claims_mutable(2, 2);
    auto* cl2 = grid.block_claims_mutable(3, 2);
    EXPECT(cl != nullptr && cl2 != nullptr);
    if (!cl || !cl2) return;
    *cl = {0, 5, 0, 0};
    *cl2 = {0, 0, 0, 9};
    std::vector<GangDef> gangs(4);
    Entity e = gangster(1, 0, 12, 12);   // block (2,2): gang 1's turf
    e.seen_cooldown = {0, 166, 0, 166};
    WitnessSystem::territory_update(e, grid, gangs);
    EXPECT_EQ(static_cast<int>(e.territory_gang), 1);
    EXPECT_EQ(gangs[1].witness_on_turf, 1);
    e.fine_col = 17;                     // block (3,2): gang 3's turf
    WitnessSystem::territory_update(e, grid, gangs);
    EXPECT_EQ(static_cast<int>(e.territory_gang), 3);
    EXPECT_EQ(gangs[1].witness_on_turf, 0);
    EXPECT_EQ(gangs[3].witness_on_turf, 1);
    *cl2 = {0, 0, 0, 0};                 // nobody's turf: the byte stays
    WitnessSystem::territory_update(e, grid, gangs);
    EXPECT_EQ(static_cast<int>(e.territory_gang), 3);
}

// ---- vt+0x64 valueScore ------------------------------------------
GOC_TEST(sweep15_value_score_prices_witnesses_police_and_keepers) {
    goc::core::JusticeSystem js;
    Entity p = gangster(1, -1, 0, 0);
    p.raw_tag = 16;
    p.attitude_hostility = {200, 128, 128, 128};
    p.attitude_fear = {100, 128, 128, 128};   // res(0) = (200-100+256)>>1 = 178
    // Not a witness: PEOPLE 300 + 300 * 178 / 255.
    EXPECT_EQ(goc::core::value_score_person(p, 5, 0, &js, nullptr), 300 + 300 * 178 / 255);
    // A witness of a docket crime: PEOPLE_CASE 1000 + 1000 * (case + res) / 510.
    goc::core::CrimeEvent c;
    c.suspicion = 60;
    c.witnesses = {5};
    js.crimes_mutable().push_back(c);
    EXPECT_EQ(goc::core::value_score_person(p, 5, 0, &js, nullptr),
              1000 + 1000 * (60 + 178) / 510);
    // An invalid gang takes the plain arm (0x405FE7 fails).
    EXPECT_EQ(goc::core::value_score_person(p, 5, 7, &js, nullptr), 300 + 300 * 128 / 255);
    // Police (0x51B290): POLICE 500 + 500 * res / 255 even as a witness.
    p.raw_tag = 17;
    EXPECT_EQ(goc::core::value_score_person(p, 5, 0, &js, nullptr), 500 + 500 * 178 / 255);
    // The keeper (0x5A45B0 no-case arm): OWNER 200 + 300 * res / 255.
    Cell k;
    k.occ_hostility[1] = 255;
    k.occ_fear[1] = 0;
    EXPECT_EQ(goc::core::value_score_keeper(k, 1, nullptr), 200 + 300 * 255 / 255);
    EXPECT_EQ(goc::core::value_score_keeper(k, 9, nullptr), 200 + 300 * 128 / 255);
}

// ---- GOCS v47 ladder ---------------------------------------------
GOC_TEST(savestate_v47_sweep15_witness_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    WitnessSystem& ws = w->witnesses();
    ws.set_serial(777);
    MarkerWitness& m = ws.keeper(40);
    m.slot = {3, 4, 0, 0};
    m.count = 2;
    m.gang_bits = 0x9;
    m.pending1 = 6;
    m.pending_code = 9;
    ws.prev_cell().assign(store_of(*w).size(), 0xFFFFFFFFu);
    ws.prev_cell()[2] = 0x00050007u;
    store_of(*w).all_mutable()[3].seen_cooldown = {0, 166, 0, 0};
    store_of(*w).all_mutable()[3].territory_gang = 1;
    gangs_of(*w)[1].witness_count = 4;
    gangs_of(*w)[1].witness_on_turf = 2;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v47_b11");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e42 = 0, e46 = 0, e47 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v42") e42 = end;
            if (name == "v47") e47 = end;
            if (name == "v46") e46 = end;
        }
        EXPECT(e42 > 0 && e42 < e46 && e46 < e47 && e47 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const WitnessSystem& w2s = w2->witnesses();
        EXPECT_EQ(static_cast<long long>(w2s.serial()), 777LL);
        EXPECT(w2s.keepers().size() > 40);
        if (w2s.keepers().size() > 40) {
            const MarkerWitness& k = w2s.keepers()[40];
            EXPECT_EQ(k.slot[1], 4u);
            EXPECT_EQ(static_cast<int>(k.count), 2);
            EXPECT_EQ(static_cast<int>(k.gang_bits), 0x9);
            EXPECT_EQ(k.pending1, 6u);
        }
        EXPECT_EQ(w2s.prev_cell()[2], 0x00050007u);
        EXPECT_EQ(static_cast<int>(w2->entities().all()[3].seen_cooldown[1]), 166);
        EXPECT_EQ(static_cast<int>(w2->entities().all()[3].territory_gang), 1);
        EXPECT_EQ(w2->gangs()[1].witness_count, 4);
        EXPECT_EQ(w2->gangs()[1].witness_on_turf, 2);
    }
    EXPECT(restamp(tmp, 42));   // a v42 file: the empty / transient model
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT(w3->witnesses().keepers().empty());
        EXPECT_EQ(w3->gangs()[1].witness_count, 0);
        EXPECT_EQ(static_cast<int>(w3->entities().all()[3].territory_gang), 0xFF);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- 0x660B70 -> 0x5A40E0 the attitudeCache quarter-step --------
// cache += (u8 baseline - cache) / 4 (toward zero), baseline (0x5DD730) =
// u8(h - f + (no turf ? 20 : 0) - 76). Tags 28/31/25 (weeklies that do not
// chain the base) keep their +0x20; the dead are skipped.
GOC_TEST(sweep21_weekly_sweep_quarter_steps_the_attitude_cache) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& es = store_of(*w);
    const std::size_t a = es.size();
    Entity civ = gangster(0xCC000001u, -1, 1, 1);
    civ.raw_tag = 16;
    civ.attitude_hostility = {128, 200, 0, 128};
    civ.attitude_fear = {128, 100, 200, 128};
    civ.attitude_crime = {0, 255, 10, 200};
    es.add(civ);
    Entity boss = civ;
    boss.raw_tag = 31;
    es.add(boss);
    Entity dead = civ;
    dead.alive = false;
    es.add(dead);
    std::array<int, 4> want{};
    for (int g = 0; g < 4; ++g) {
        const int base = w->attitude_baseline(es.all()[a], g);
        const int c = civ.attitude_crime[static_cast<std::size_t>(g)];
        const int v = c + (base - c) / 4;
        want[static_cast<std::size_t>(g)] = v < 0 ? 0 : v > 255 ? 255 : v;
    }
    // The baseline arithmetic itself (g1: 200 - 100 - 76, +20 off turf).
    {
        const auto* cl = w->grid()->block_claims(0, 0);
        const bool turf = cl && (*cl)[1] > 0 && w->gangs().size() > 1 &&
                          w->gangs()[1].active;
        EXPECT_EQ(static_cast<int>(w->attitude_baseline(es.all()[a], 1)),
                  (200 - 100 + (turf ? 0 : 20) - 76) & 0xFF);
        EXPECT_EQ(static_cast<int>(w->attitude_baseline(es.all()[a], 4)), 0);
    }
    w->debug_run_weekly_entity_sweep();
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(static_cast<int>(es.all()[a].attitude_crime[g]), want[g]);
        EXPECT_EQ(es.all()[a + 1].attitude_crime[g], civ.attitude_crime[g]);
        EXPECT_EQ(es.all()[a + 2].attitude_crime[g], civ.attitude_crime[g]);
    }
}

// ---- crew squads ride the leader's car (goal 10) ----------------
// Board: the on-map squad members within 2 cells of the car go aboard
// (hidden, bound to the car); a far member / a non-member stays on foot.
// Alight: the riders are setPos'd around the kerb point, unbound.
GOC_TEST(sweep22_squad_members_board_and_alight_with_the_leader) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    auto& es = store_of(*w);
    std::size_t car = SIZE_MAX;
    for (std::size_t i = 0; i < es.size(); ++i)
        if (es.all()[i].kind == EntityKind::Vehicle && es.all()[i].raw_tag == 13 &&
            es.all()[i].driver_index1 == 0) {
            car = i;
            break;
        }
    EXPECT(car != SIZE_MAX);
    if (car == SIZE_MAX) return;
    const Entity cv = es.all()[car];
    const std::size_t L = es.size();
    es.add(gangster(0xDD000001u, 1, cv.fine_col, cv.fine_row));
    const auto l1 = static_cast<std::uint32_t>(L + 1);
    Entity near = gangster(0xDD000002u, 1, static_cast<std::uint16_t>(cv.fine_col + 1), cv.fine_row);
    near.squad_leader1 = l1;
    es.add(near);
    Entity far = gangster(0xDD000003u, 1, static_cast<std::uint16_t>(cv.fine_col + 9), cv.fine_row);
    far.squad_leader1 = l1;
    es.add(far);
    Entity stranger = gangster(0xDD000004u, 1, cv.fine_col, static_cast<std::uint16_t>(cv.fine_row + 1));
    es.add(stranger);
    auto& mv = w->movement();
    auto& dr = w->driving();
    const auto car1 = static_cast<std::uint32_t>(car + 1);
    EXPECT_EQ(dr.board_passengers(car1, l1, es, mv), 1);
    EXPECT(es.all()[L + 1].aboard);
    EXPECT_EQ(es.all()[L + 1].vehicle_index1, car1);
    EXPECT(!es.all()[L + 2].aboard);
    EXPECT(!es.all()[L + 3].aboard);
    dr.alight_passengers(car1, l1, cv.fine_col, cv.fine_row, es, mv);
    const Entity& m = es.all()[L + 1];
    EXPECT(!m.aboard);
    EXPECT_EQ(m.vehicle_index1, 0u);
    EXPECT(std::abs(static_cast<int>(m.fine_col) - cv.fine_col) <= 1 &&
           std::abs(static_cast<int>(m.fine_row) - cv.fine_row) <= 1);
}
