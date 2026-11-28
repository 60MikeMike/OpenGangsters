// (2026-11-12): row the save / load, generator, order
// and movement findings of the read-only sweep:
// C1-C4, C10's load side, E1-11, D2-D4, D6-D12 and A6's order half. Each test
// failed on the unfixed code in the way its finding says. (The session-load
// findings F3 and F4 are in test_lane_r5_session.cpp.)
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/move/driving.h"
#include "core/orders/order_system.h"
#include "core/sim/meetings.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::OrderQueue;
using goc::data::Bytes;
namespace {

// The real frame-pump path (advance at 1X): the run shape of the savestate suite.
void run_ticks(goc::core::World& w, int n) {
    const double ts = w.scheduler().tick_seconds();
    for (int i = 0; i < n; ++i) w.advance(ts);
}

// The writer's own per-section hashes, with the one field a load re-stamps
// (the lifetime tick counter in "hdr_meta", the contract) masked.
std::vector<std::pair<std::string, std::uint64_t>> state_rows(goc::core::World& w) {
    auto rows = goc::core::debug_save_section_hashes(w);
    for (auto& r : rows)
        if (r.first == "hdr_meta") r.second = 0;
    return rows;
}

std::size_t row_diffs(const std::vector<std::pair<std::string, std::uint64_t>>& a,
                      const std::vector<std::pair<std::string, std::uint64_t>>& b) {
    std::size_t diff = a.size() == b.size() ? 0 : 1;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (a[i] != b[i]) {
            ++diff;
            std::printf("  STATE-HASH DIFF: %s\n", a[i].first.c_str());
        }
    return diff;
}

// The generator's inputs off the install (test_citygen.cpp's fixture).
struct GenFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

GenFixture& gen_fixture() {
    static GenFixture f = [] {
        GenFixture x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = true;
        return x;
    }();
    return f;
}

// One generated city installed into `w` with an explicit garage vector.
bool install_city(goc::core::World& w, const goc::core::CityGenParams& p,
                  const std::array<int, 4>* garage) {
    GenFixture& f = gen_fixture();
    if (!f.ok) return false;
    auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                      f.names ? &*f.names : nullptr, f.ver_pool, f.hor_pool,
                                      nullptr);
    if (!r) return false;
    if (f.names) w.set_names(&*f.names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory, garage);
}

}  // namespace

// ---- C1: the header's garage vector is the SEED vector ----------------------
// finalize_load seeds each gang's garage (DrivingSystem::seed_gang_garages) and
// the v24 header records the per-gang counts so a regenerated city grows the
// same store. The writer counted the seeded cars by Entity::gang, which the
// elimination sweep (World, 0x6D1410's enable-byte arm) sets to -1 on every
// entity of the gang, cars included: the header then said 0, the rebuild
// seeded the floor of 2, and every save after the elimination was refused
// ("save from an older city generator").
GOC_TEST(rev2_c1_garage_identity_survives_a_gang_elimination) {
    if (!gen_fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 4242;
    const std::array<int, 4> garage{9, 4, 5, 3};
    goc::core::World w;
    EXPECT(install_city(w, p, &garage));
    if (!w.grid()) return;
    w.set_ticks_per_week(400);
    w.scheduler().set_speed_level(0);
    w.debug_skip_opening_plan();
    run_ticks(w, 120);
    std::size_t victim = SIZE_MAX;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) { victim = g; break; }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    // The broke trigger of the weekly sweep (savestate_v15's recipe).
    w.debug_set_gang_cash(victim, -50000);
    run_ticks(w, 400);
    EXPECT(!w.gangs()[victim].active);
    // The garage cars (the seeder's id pattern; the ambient cars share the
    // tag and the source).
    int orphaned = 0, seeded = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13 &&
            e.source_section == goc::core::DrivingSystem::kSeedSource &&
            e.id >= 0xFDA00000u && e.id < 0xFDA00100u) {
            ++seeded;
            if (e.gang < 0) ++orphaned;
        }
    EXPECT_EQ(seeded, garage[0] + garage[1] + garage[2] + garage[3]);
    EXPECT_EQ(orphaned, garage[victim]);   // the sweep took the cars' gang

    const std::string tmp = goctest::temp_fixture("goc_r5_c1_garage");
    EXPECT(goc::core::save_world_state(w, "New City #4242", tmp));
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT(gi.present);
    for (std::size_t g = 0; g < 4; ++g) EXPECT_EQ(static_cast<int>(gi.garages[g]), garage[g]);

    // The regeneration chain: rebuild with the file's identity, then the snapshot.
    std::array<int, 4> regen{};
    for (std::size_t g = 0; g < 4; ++g) regen[g] = static_cast<int>(gi.garages[g]);
    goc::core::World w2;
    goc::core::CityGenParams p2 = p;
    p2.player_name = gi.leader_name;
    EXPECT(install_city(w2, p2, &regen));
    if (!w2.grid()) return;
    w2.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w2, "New City #4242", tmp));
    EXPECT(!w2.gangs()[victim].active);
    EXPECT_EQ(w2.week(), w.week());
    EXPECT_EQ(row_diffs(state_rows(w2), state_rows(w)), 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> scene_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    auto secs = scene_sections(scene);
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

EntityStore& store_of(goc::core::World& w) {
    return const_cast<EntityStore&>(w.entities());
}

int human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// A gang person on the nearest walkable cell to (c, r), bound to the movement
// and order systems (the squad tests' idiom).
std::size_t spawn(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = store_of(w);
    Entity e;
    e.id = 0xEE500000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    e.sub_x = 48;
    e.sub_y = 48;
    bool ok = false;
    for (int rad = 0; rad <= 8 && !ok; ++rad)
        for (int dy = -rad; dy <= rad && !ok; ++dy)
            for (int dx = -rad; dx <= rad && !ok; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    ok = true;
                }
            }
    if (!ok) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

int count_starting(const goc::core::World& w) {
    int n = 0;
    for (const auto& t : w.telegram_feed().composed())
        if (t.type == static_cast<std::uint8_t>(goc::core::TelegramKind::OrderStarting)) ++n;
    return n;
}

}  // namespace

// ---- C2: the loaded order book re-anchors the generation watches ------------
// OrderQueue::generation() is not saved: the loader rebuilds each queue, so a
// slot with an order in flight comes back at generation >= 1 while bind() had
// anchored gen_shadow_ and Slot::squad_gen on the empty slots (0). On the
// first tick after any load the order-report watch then filed "I'm about to
// start the %s order." for every in-flight human order, and hold_for_squad
// read a new current order: it dropped the saved squad_released latch and
// cloned the order onto the members again (their queues cleared, phase 0).
GOC_TEST(rev2_c2_load_reanchors_the_order_watch_and_the_squad_latch) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t lead = spawn(*w, hg, 28, gd.hq_col, gd.hq_row);
    const std::size_t mem = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(lead != SIZE_MAX && mem != SIZE_MAX);
    if (lead == SIZE_MAX || mem == SIZE_MAX) return;
    const auto& all = w->entities().all();
    // A walk of 12..20 cells (short of the far-travel car).
    int dc = -1, dr = -1;
    for (int rad = 12; rad <= 20 && dc < 0; ++rad)
        for (int dy = -rad; dy <= rad && dc < 0; ++dy)
            for (int dx = -rad; dx <= rad && dc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int c = all[lead].fine_col + dx, r = all[lead].fine_row + dy;
                if (c < 0 || r < 0) continue;
                const Cell* cell = w->grid()->at(static_cast<std::uint32_t>(c),
                                                 static_cast<std::uint32_t>(r));
                if (cell && cell->type == 0 && w->movement().walkable(c, r)) { dc = c; dr = r; }
            }
    EXPECT(dc >= 0);
    if (dc < 0) return;
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = 2;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().assign(lead, o);
    w->orders().form_squad(lead, {static_cast<std::uint32_t>(mem) + 1}, store_of(*w));
    int t = 0;
    while (!all[lead].squad_released && t < 4000) {
        w->debug_run_ticks(1);
        ++t;
    }
    EXPECT(all[lead].squad_released);
    if (!all[lead].squad_released) return;
    w->debug_run_ticks(4);   // the leader is under way
    EXPECT(all[lead].squad_released);
    const OrderQueue* lq = w->orders().queue(lead);
    EXPECT(lq && lq->has_current() && lq->current()->kind == OrderKind::GoTo);
    if (!lq || !lq->has_current()) return;
    std::printf("  squad released after %d ticks; leader at (%u,%u) for (%d,%d)\n", t,
                all[lead].fine_col, all[lead].fine_row, dc, dr);
    const std::string tmp = goctest::temp_fixture("goc_r5_c2_watch");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    const_cast<goc::core::TelegramFeed&>(w->telegram_feed()).composed().clear();

    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& all2 = w2->entities().all();
    EXPECT(all2[lead].squad_released);
    const_cast<goc::core::TelegramFeed&>(w2->telegram_feed()).composed().clear();

    // The same tick on both timelines.
    w->debug_run_ticks(1);
    w2->debug_run_ticks(1);
    EXPECT(all[lead].squad_released);
    EXPECT(all2[lead].squad_released);                 // the saved latch stands
    EXPECT_EQ(count_starting(*w), 0);
    EXPECT_EQ(count_starting(*w2), 0);                 // no phantom report
    const OrderQueue* mq = w->orders().queue(mem);
    const OrderQueue* mq2 = w2->orders().queue(mem);
    EXPECT(mq && mq2 && mq->has_current() == mq2->has_current());
    if (mq && mq2 && mq->has_current() && mq2->has_current())
        EXPECT(mq->current()->kind == mq2->current()->kind);   // no second clone
    // ... and the timelines stay one: 40 more ticks, every writer section equal.
    w->debug_run_ticks(40);
    w2->debug_run_ticks(40);
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);
    std::error_code ec;
    fs::remove(tmp, ec);
}

namespace {

std::vector<char> slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool spit(const std::string& path, const std::vector<char>& b) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

// The ladder tests' restamp: the image as an older version (the helper
// excises what that version's header never had and reseals the checksum).
bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    return spit(path, b);
}

}  // namespace

namespace {

const goc::data::HitDamageTables* combat_tables() {
    static auto t = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    return t ? &*t : nullptr;
}

// A hood of the human gang fires on a street civilian and misses: the tick
// that released the shot has just ended, with the civilian's flee queued for
// the next one. false = no such shot could be staged.
bool stage_shot_at_civilian(goc::core::World& w, std::size_t& civ, std::size_t& gun) {
    w.set_combat_tables(combat_tables());
    w.debug_run_ticks(600);   // the civilians are out on their errands
    const int hg = human_gang(w);
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16 || !e.on_map()) continue;
        if (e.flee_from1 != 0) continue;
        const Cell* c = w.grid()->at(e.fine_col, e.fine_row);
        if (!c || c->type != 0 || !w.movement().walkable(e.fine_col, e.fine_row)) continue;
        const std::size_t g = spawn(w, hg, 29, e.fine_col + 2, e.fine_row);
        if (g == SIZE_MAX) continue;
        w.orders().engage(g, static_cast<std::uint32_t>(i) + 1, all[i].id);
        bool shot = false;
        for (int t = 0; t < 40 && !shot && all[i].alive; ++t) {
            w.debug_run_ticks(1);
            shot = !w.orders().take_released_shots().empty();
        }
        if (shot && all[i].alive && all[i].flee_from1 == 0) {
            civ = i;
            gun = g;
            return true;
        }
    }
    return false;
}

}  // namespace

// ---- C4: the person-update alternator and the queued flees ride the save ---
// (a) OrderSystem::choreo_heavy_ flips every tick and gates the burning /
// falling / flee updates. The v60 tail wrote it, but the loader applied it
// only when a fight was in progress: otherwise the loaded world kept whatever
// parity the object had (false in a fresh process, the old session's after an
// in-session load), so half of all saves resumed with those updates on the
// other tick.
GOC_TEST(rev2_c4_load_restores_the_person_update_alternator) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = store_of(*w).all_mutable();
    std::size_t a = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive) {
            a = i;
            break;
        }
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    // A man on the burning goal (GOCS v44): his timer steps on the heavy tick.
    all[a].alive = false;
    all[a].burning = true;
    all[a].burn_timer = 41;
    all[a].burn_dx = 0;
    all[a].burn_dy = 0;
    w->debug_run_ticks(3);   // an odd count: the alternator is set
    EXPECT(w->orders().bouts().empty());
    const std::string tmp = goctest::temp_fixture("goc_r5_c4_heavy");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);
    const auto& all2 = w2->entities().all();
    for (int k = 0; k < 5; ++k) {
        w->debug_run_ticks(1);
        w2->debug_run_ticks(1);
        EXPECT_EQ(static_cast<int>(all2[a].burn_timer), static_cast<int>(all[a].burn_timer));
        EXPECT_EQ(all2[a].burning, all[a].burning);
    }
    // An in-session load: the same World rebuilt keeps no parity of the session
    // it replaces. The burning man's timer steps on the ticks it steps on in
    // a world built fresh.
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    auto w3 = world_of("Scene1");
    auto fresh = world_of("Scene1");
    EXPECT(w3.has_value() && fresh.has_value());
    if (!w3 || !fresh) return;
    w3->debug_run_ticks(1);        // the old session stops on the other parity
    EXPECT(w3->load(*secs));
    for (goc::core::World* x : {&*w3, &*fresh}) {
        Entity& e = store_of(*x).all_mutable()[a];
        e.alive = false;
        e.burning = true;
        e.burn_timer = 41;
        e.burn_dx = 0;
        e.burn_dy = 0;
    }
    for (int k = 0; k < 4; ++k) {
        w3->debug_run_ticks(1);
        fresh->debug_run_ticks(1);
        EXPECT_EQ(static_cast<int>(w3->entities().all()[a].burn_timer),
                  static_cast<int>(fresh->entities().all()[a].burn_timer));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// (b) A shot at a civilian queues his flee for the next tick's choreography
// pass (release_shot -> flee_requests_). The queue was not saved: a save taken
// on that tick boundary lost the flee, and the civilian stood where the
// unsaved timeline has him running.
GOC_TEST(rev2_c4_a_flee_queued_on_the_save_tick_survives_the_load) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    if (!combat_tables()) { std::printf("  (skipped: no hit tables)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    std::size_t civ = SIZE_MAX, gun = SIZE_MAX;
    const bool staged = stage_shot_at_civilian(*w, civ, gun);
    EXPECT(staged);
    if (!staged) return;
    const auto& all = w->entities().all();
    const std::string tmp = goctest::temp_fixture("goc_r5_c4_flee");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    w2->set_combat_tables(combat_tables());
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);
    w->debug_run_ticks(1);
    w2->debug_run_ticks(1);
    const auto& all2 = w2->entities().all();
    EXPECT_EQ(all[civ].flee_from1, static_cast<std::uint32_t>(gun) + 1);
    EXPECT_EQ(all2[civ].flee_from1, all[civ].flee_from1);
    // The ladder: as v61 the file carries no queue and the flee is lost, as it
    // was; as v59 it carries no alternator either and the load starts it clear.
    for (const std::uint32_t ver : {61u, 59u}) {
        EXPECT(restamp(tmp, ver));
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        w3->set_combat_tables(combat_tables());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        w3->debug_run_ticks(1);
        EXPECT_EQ(w3->entities().all()[civ].flee_from1, 0u);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A scene rebuild drops the queue: a request of the old session names entity
// indices of a store that is gone.
GOC_TEST(rev2_c4_a_scene_rebuild_drops_the_queued_flees) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    if (!combat_tables()) { std::printf("  (skipped: no hit tables)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    goc::core::World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    std::size_t civ = SIZE_MAX, gun = SIZE_MAX;
    const bool staged = stage_shot_at_civilian(w, civ, gun);
    EXPECT(staged);
    if (!staged) return;
    // The session ends here; the same World starts the scene again. In the new
    // session a man holds the old gunman's index and the civilian of the old
    // victim's index stands on the street beside him. Nobody has fired.
    EXPECT(w.load(*secs));
    w.set_combat_tables(combat_tables());
    const int hg = human_gang(w);
    const auto& gd = w.gangs()[static_cast<std::size_t>(hg)];
    std::size_t man = SIZE_MAX;
    while (w.entities().all().size() <= gun) {
        man = spawn(w, hg, 29, gd.hq_col, gd.hq_row);
        EXPECT(man != SIZE_MAX);
        if (man == SIZE_MAX) return;
    }
    EXPECT_EQ(man, gun);
    auto& all = store_of(w).all_mutable();
    all[civ].fine_col = all[gun].fine_col;
    all[civ].fine_row = all[gun].fine_row;
    const Cell* c = w.grid()->at(all[civ].fine_col, all[civ].fine_row);
    EXPECT(c && c->type == 0);
    w.debug_run_ticks(1);
    EXPECT_EQ(w.entities().all()[civ].flee_from1, 0u);
}

namespace {

std::uint32_t version_of(const std::vector<char>& b) {
    std::uint32_t v = 0;
    if (b.size() >= 8) std::memcpy(&v, b.data() + 4, 4);
    return v;
}

// Byte surgery leaves the body checksum stale: restamping the image at its own
// version recomputes it (downgrade_gocs_image's v14+ arm).
bool reseal(std::vector<char>& b) { return goctest::downgrade_gocs_image(b, version_of(b)); }

// The file offset of a writer section's END (the ruler measures from the image
// end: the header carries the scene name).
std::size_t section_end_in_file(goc::core::World& w, const std::string& name,
                                std::size_t file_size) {
    std::size_t img = 0;
    for (const auto& [n, end] : goc::core::debug_save_section_ends(w, &img))
        if (n == name) return file_size - (img - end);
    return 0;
}

void put_u32(std::vector<char>& b, std::size_t at, std::uint32_t v) {
    std::memcpy(b.data() + at, &v, 4);
}

}  // namespace

// ---- C10, load side: indices and sizes a save hands in are checked first ---
// (1) Meeting::host_index1 and the en-route / arrived lists were read with no
// bounds test (meetings.cpp indexes the entity list with them; R3's cbb76e32
// guards the check-in, the loader is the gate).
GOC_TEST(rev2_c10_load_refuses_a_meeting_with_a_person_past_the_store) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int which = 0; which < 3; ++which) {
        auto w = world_of("Scene1");
        EXPECT(w.has_value());
        if (!w) return;
        int g = -1;
        for (std::size_t k = 0; k < w->gangs().size(); ++k)
            if (!w->gangs()[k].human && w->gangs()[k].active) { g = static_cast<int>(k); break; }
        const std::size_t hood = spawn(*w, g, 29, 100, 80);
        EXPECT(hood != SIZE_MAX);
        if (hood == SIZE_MAX) return;
        goc::core::DefaultRng rng(13);
        const std::uint32_t mid =
            w->meetings().create(g, /*host=*/0, {static_cast<std::uint32_t>(hood) + 1}, {},
                                 store_of(*w), w->orders(), w->movement(), rng);
        EXPECT(mid != 0);
        if (mid == 0) return;
        const std::string tmp = goctest::temp_fixture("goc_r5_c10_meeting");
        // Control: the meeting as created round-trips.
        EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
        {
            auto wc = world_of("Scene1");
            EXPECT(wc.has_value());
            if (wc) EXPECT(goc::core::load_world_state(*wc, "Scene1", tmp));
        }
        const auto bogus = static_cast<std::uint32_t>(w->entities().all().size()) + 1000u;
        auto& m = const_cast<goc::core::Meeting&>(w->meetings().meetings().back());
        if (which == 0) m.host_index1 = bogus;
        if (which == 1) m.en_route.push_back(bogus);
        if (which == 2) m.arrived.push_back(0);   // index1 0 names nobody
        EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(!goc::core::load_world_state(*w2, "Scene1", tmp));
        std::error_code ec;
        fs::remove(tmp, ec);
    }
}

// (2) The lieutenant areas: an entry is one byte per city block (World::
// toggle_lieutenant_area sizes it so) under a live person's index. The loader
// took any size up to a million bytes and any index.
GOC_TEST(rev2_c10_load_refuses_a_lieutenant_area_off_the_grid) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const std::string tmp = goctest::temp_fixture("goc_r5_c10_ltarea");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    const std::vector<char> clean = slurp(tmp);
    const std::size_t e55 = section_end_in_file(*w, "v55", clean.size());
    EXPECT(e55 >= 4 && e55 <= clean.size());
    if (e55 < 4 || e55 > clean.size()) return;
    std::uint32_t nl = 1;
    std::memcpy(&nl, clean.data() + e55 - 4, 4);
    EXPECT_EQ(nl, 0u);   // a fresh scene has no areas: the count closes v55
    const auto blocks =
        static_cast<std::uint32_t>(w->grid()->width() * w->grid()->height());
    const auto ents = static_cast<std::uint32_t>(w->entities().all().size());
    struct Case { std::uint32_t i1, blocks; bool ok; };
    const Case cases[] = {
        {1, blocks, true},            // the shape the writer emits
        {1, 999999u, false},          // not the grid's block count
        {1, blocks - 1, false},
        {0, blocks, false},           // nobody
        {ents + 1, blocks, false},    // past the store
    };
    for (const Case& c : cases) {
        std::vector<char> b = clean;
        put_u32(b, e55 - 4, 1);
        std::vector<char> entry(12);
        std::memcpy(entry.data(), &c.i1, 4);
        std::memcpy(entry.data() + 4, &c.blocks, 4);
        const std::uint32_t set = 0;
        std::memcpy(entry.data() + 8, &set, 4);
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(e55), entry.begin(), entry.end());
        EXPECT(reseal(b));
        EXPECT(spit(tmp, b));
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT_EQ(goc::core::load_world_state(*w2, "Scene1", tmp), c.ok);
        if (c.ok) EXPECT(w2->lieutenant_area(c.i1) != nullptr);
    }
    // More entries than persons could own.
    {
        std::vector<char> b = clean;
        put_u32(b, e55 - 4, ents + 1);
        EXPECT(reseal(b));
        EXPECT(spit(tmp, b));
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (w2) EXPECT(!goc::core::load_world_state(*w2, "Scene1", tmp));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// (3) An order area's bitmap was allocated from the file's (w, h) before its
// byte count was compared: 0xFFFF x 0xFFFF asked for 512 MiB to refuse a file.
GOC_TEST(rev2_c10_load_sizes_no_order_area_before_checking_it) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t p = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(p != SIZE_MAX);
    if (p == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::Patrol;
    o.dest_col = static_cast<std::uint16_t>(gd.hq_col);
    o.dest_row = static_cast<std::uint16_t>(gd.hq_row);
    w->orders().assign(p, o);
    const OrderQueue* q = w->orders().queue(p);
    EXPECT(q && q->has_current() && !q->current()->area.empty());
    if (!q || !q->has_current() || q->current()->area.empty()) return;
    const std::uint16_t aw = q->current()->area.w, ah = q->current()->area.h;
    const auto nb = static_cast<std::uint32_t>(q->current()->area.bits.size());
    const std::string tmp = goctest::temp_fixture("goc_r5_c10_area");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    std::vector<char> b = slurp(tmp);
    // His record in the v40 (b) tail: {u32 entity, u32 queue position 0, u16 w,
    // u16 h, u32 bytes}.
    std::vector<char> key(16);
    const auto ei = static_cast<std::uint32_t>(p);
    const std::uint32_t pos0 = 0;
    std::memcpy(key.data(), &ei, 4);
    std::memcpy(key.data() + 4, &pos0, 4);
    std::memcpy(key.data() + 8, &aw, 2);
    std::memcpy(key.data() + 10, &ah, 2);
    std::memcpy(key.data() + 12, &nb, 4);
    const std::size_t e39 = section_end_in_file(*w, "v39", b.size());
    const std::size_t e40 = section_end_in_file(*w, "v40", b.size());
    EXPECT(e39 > 0 && e39 < e40 && e40 <= b.size());
    if (!(e39 > 0 && e39 < e40 && e40 <= b.size())) return;
    const auto first = b.begin() + static_cast<std::ptrdiff_t>(e39);
    const auto last = b.begin() + static_cast<std::ptrdiff_t>(e40);
    const auto hit = std::search(first, last, key.begin(), key.end());
    EXPECT(hit != last);
    if (hit == last) return;
    EXPECT(std::search(hit + 1, last, key.begin(), key.end()) == last);   // the only one
    const auto at = static_cast<std::size_t>(hit - b.begin());
    const std::uint16_t big = 0xFFFF;
    std::memcpy(b.data() + at + 8, &big, 2);
    std::memcpy(b.data() + at + 10, &big, 2);
    EXPECT(reseal(b));
    EXPECT(spit(tmp, b));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
#if defined(_WIN32)
    const auto peak = [] {
        PROCESS_MEMORY_COUNTERS pmc{};
        GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc);
        return static_cast<std::uint64_t>(pmc.PeakPagefileUsage);
    };
    const std::uint64_t before = peak();
    EXPECT(!goc::core::load_world_state(*w2, "Scene1", tmp));
    const std::uint64_t grew = peak() - before;
    std::printf("  peak commit grew %llu KiB over the refused load\n",
                static_cast<unsigned long long>(grew >> 10));
    EXPECT(grew < (128ull << 20));   // the 0xFFFF x 0xFFFF bitmap is 512 MiB
#else
    EXPECT(!goc::core::load_world_state(*w2, "Scene1", tmp));
#endif
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- E1-11: the generated victory block carries the AI level ----------------
// VictoryInfo::opponents_ai is the GangAI difficulty (the menu blob's byte
// +21 = city+0x25BD, the byte 0x6CAB20 bands the personality roll on); the
// generator filled it from CityGenParams::opponents, the number of rival
// gangs (city+0x25BC's neighbour is the economy selector; the rival count is
// another field). World::load_generated copies the block, so every consumer
// that ran before the session wrote the byte again (and every world built
// without a session) played "Random" (3) for a three-rival city.
GOC_TEST(rev2_e1_11_generated_victory_block_carries_the_ai_level) {
    GenFixture& f = gen_fixture();
    if (!f.ok) { std::printf("  (skipped: no install)\n"); return; }
    struct Case { int ai, rivals; };
    for (const Case c : {Case{0, 3}, Case{2, 3}, Case{3, 1}, Case{1, 2}}) {
        goc::core::CityGenParams p;
        p.seed = 5;
        p.ai_difficulty = c.ai;
        p.opponents = c.rivals;
        auto r = goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr,
                                          f.names ? &*f.names : nullptr, f.ver_pool,
                                          f.hor_pool, nullptr);
        EXPECT(r.has_value());
        if (!r) return;
        EXPECT_EQ(r->victory.opponents_ai, c.ai);
        EXPECT_EQ(r->gangs.size(), static_cast<std::size_t>(c.rivals) + 1);
        if (c.ai != 2) continue;
        goc::core::World w;
        EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                std::move(r->entities), r->victory));
        EXPECT_EQ(w.opponents_ai(), 2);
    }
}

// ---- C6, the remainder: the news digest's election snapshot rides the save --
// The paper's election stories are a diff of the world against the digest's
// snapshot of the last rollover (the gang mayor, the race, the campaigners).
// R3's 6c56f67a made a load rebase that snapshot on the world as it stands,
// which is right for everything older than the last rollover and wrong for
// what changed since: a gang mayor seated, or a gang entered, between the
// rollover and the save was taken into the snapshot at the load and never
// printed. GOCS v62 tail (d) carries the snapshot and the loader restores it
// after its rebase. The app rebases once more when it resets its session UI
// after a load; the restored words stand against that.
GOC_TEST(rev2_c6_load_keeps_the_news_snapshot_of_the_last_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(40);
    // Mid-week: a gang takes City Hall and another enters a race.
    int g1 = -1, g2 = -1;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
        if (!w->gangs()[g].active) continue;
        if (g1 < 0) g1 = static_cast<int>(g);
        else if (g2 < 0) g2 = static_cast<int>(g);
    }
    EXPECT(g1 >= 0 && g2 >= 0);
    if (g1 < 0 || g2 < 0) return;
    EXPECT_EQ(w->politics().mayor_gang, -1);
    w->politics().mayor_gang = g1;
    w->politics().campaigning[static_cast<std::size_t>(g2)] = true;
    const std::string tmp = goctest::temp_fixture("goc_r5_c6_news");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);
    w2->rebase_news_digest();   // the app's session-UI reset, after every load
    // The same rollover on the world that never saved and on the loaded one.
    w->debug_close_front_page();
    w2->debug_close_front_page();
    const goc::core::NewsDigest& a = w->news_digest();
    const goc::core::NewsDigest& b = w2->news_digest();
    EXPECT(a.mayor_new);
    EXPECT_EQ(static_cast<int>(a.camp_in), 1 << g2);
    EXPECT_EQ(b.mayor_new, a.mayor_new);
    EXPECT_EQ(static_cast<int>(b.camp_in), static_cast<int>(a.camp_in));
    EXPECT_EQ(static_cast<int>(b.camp_out), static_cast<int>(a.camp_out));
    EXPECT_EQ(b.race_begun, a.race_begun);
    EXPECT_EQ(b.election_result, a.election_result);
    EXPECT_EQ(b.mayor_person, a.mayor_person);
    EXPECT(w2->news_front_page().headline == w->news_front_page().headline);
    EXPECT(!w->news_front_page().headline.empty());
    std::printf("  next paper: \"%s\"\n", w->news_front_page().headline.c_str());
    // The week after: nothing is news twice.
    w->debug_close_front_page();
    w2->debug_close_front_page();
    EXPECT(!w->news_digest().mayor_new && !w2->news_digest().mayor_new);
    EXPECT_EQ(static_cast<int>(w2->news_digest().camp_in), 0);

    // A scene built afterwards on the same World starts from its own state.
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (secs) {
        EXPECT(w2->load(*secs));
        w2->debug_close_front_page();
        EXPECT(!w2->news_digest().mayor_new);
        EXPECT_EQ(static_cast<int>(w2->news_digest().camp_in), 0);
    }

    // The ladder: as v61 the file has no snapshot and the load's rebase takes
    // the world as it stands (R3's rule): the seated mayor is not news.
    EXPECT(restamp(tmp, 61));
    auto w3 = world_of("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
    w3->debug_close_front_page();
    EXPECT(!w3->news_digest().mayor_new);
    EXPECT_EQ(static_cast<int>(w3->news_digest().camp_in), 0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- Block +0x6E: the churn's last business count rides the save -----------
// ('s question.) The weekly block walk ends each block with the land
// value rescale (0x5511A0's tail; lot_churn.cpp): where the block's byte
// +0x6E is set and differs from its live business count, LV = LV * count /
// +0x6E, and +0x6E takes the count. The byte comes from the scene file's
// block header and is live in SP Scene10 (994 of its 1280 blocks), MP
// Scene3/4/10 and Tutorial3; a generated city's is 0 and never written. The
// save did not carry it: a load rebuilt the scene, the byte went back to the
// file's, and the first rollover after the load rescaled every such block's
// land value a second time. GOCS v62 tail (e).
GOC_TEST(rev2_block_business_count_rides_the_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene10");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const goc::core::CityGrid& g = *w->grid();
    const std::size_t nblk = static_cast<std::size_t>(g.width()) * g.height();
    std::vector<std::uint8_t> file_bytes(nblk);
    for (std::size_t b = 0; b < nblk; ++b) file_bytes[b] = g.block_last_biz(b);
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    run_ticks(*w, 520);   // past the first rollover: the churn has written the byte
    EXPECT_EQ(w->week(), 1u);
    std::size_t moved = 0;
    for (std::size_t b = 0; b < nblk; ++b)
        if (g.block_last_biz(b) != file_bytes[b]) ++moved;
    std::printf("  Scene10, week 1: +0x6E moved on %zu of %zu blocks\n", moved, nblk);
    EXPECT(moved > 100);

    const std::string tmp = goctest::temp_fixture("goc_r5_block6e");
    EXPECT(goc::core::save_world_state(*w, "Scene10", tmp));
    auto w2 = world_of("Scene10");
    EXPECT(w2.has_value());
    if (!w2 || !w2->grid()) return;
    w2->set_ticks_per_week(400);
    w2->scheduler().set_speed_level(0);
    EXPECT(goc::core::load_world_state(*w2, "Scene10", tmp));
    const goc::core::CityGrid& g2 = *w2->grid();
    std::size_t differ = 0;
    for (std::size_t b = 0; b < nblk; ++b)
        if (g2.block_last_biz(b) != g.block_last_biz(b)) ++differ;
    EXPECT_EQ(differ, 0u);
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);

    // The next rollover: the same land values as the game that never saved.
    run_ticks(*w, 400);
    run_ticks(*w2, 400);
    EXPECT_EQ(w->week(), 2u);
    EXPECT_EQ(w2->week(), 2u);
    const auto& ca = g.cells();
    const auto& cb = g2.cells();
    std::size_t lv_differ = 0;
    for (std::size_t i = 0; i < ca.size() && i < cb.size(); ++i)
        if (ca[i].land_value != cb[i].land_value) ++lv_differ;
    std::printf("  week 2: %zu cells' land value differs from the unsaved game's\n", lv_differ);
    EXPECT_EQ(lv_differ, 0u);

    // The ladder: as v61 the file has no bytes and the load keeps the scene's,
    // as it did.
    EXPECT(restamp(tmp, 61));
    auto w3 = world_of("Scene10");
    EXPECT(w3.has_value());
    if (!w3 || !w3->grid()) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene10", tmp));
    std::size_t kept = 0;
    for (std::size_t b = 0; b < nblk; ++b)
        if (w3->grid()->block_last_biz(b) == file_bytes[b]) ++kept;
    EXPECT_EQ(kept, nblk);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// A generated city's byte is 0 on every block and the churn never writes it:
// the tail carries zeros and a load changes nothing.
GOC_TEST(rev2_block_business_count_of_a_generated_city_stays_clear) {
    if (!gen_fixture().ok) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p;
    p.seed = 4243;
    goc::core::World w;
    EXPECT(install_city(w, p, nullptr));
    if (!w.grid()) return;
    w.set_ticks_per_week(400);
    w.scheduler().set_speed_level(0);
    w.debug_skip_opening_plan();
    run_ticks(w, 520);
    EXPECT_EQ(w.week(), 1u);
    const std::size_t nblk = static_cast<std::size_t>(w.grid()->width()) * w.grid()->height();
    std::size_t set = 0;
    for (std::size_t b = 0; b < nblk; ++b)
        if (w.grid()->block_last_biz(b) != 0) ++set;
    EXPECT_EQ(set, 0u);
}

namespace {

int rival_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return static_cast<int>(g);
    return -1;
}

int count_telegrams(const goc::core::World& w, goc::core::TelegramKind kind) {
    int n = 0;
    for (const auto& t : w.telegram_feed().composed())
        if (t.type == static_cast<std::uint8_t>(kind)) ++n;
    return n;
}

// The man's order of `kind`, current or waiting under a reactive goal.
const Order* order_of_kind(const goc::core::World& w, std::size_t i, OrderKind kind) {
    const OrderQueue* q = const_cast<goc::core::World&>(w).orders().queue(i);
    if (!q) return nullptr;
    if (q->has_current() && q->current()->kind == kind) return q->current();
    for (const Order& p : q->pending())
        if (p.kind == kind) return &p;
    return nullptr;
}

}  // namespace

// ---- D2: an Assault that pushes a Shoot over itself -------------------------
// Retail's Assault 0x4D6060, phase 1, result 2 of the victim's vt+0xA8 (he
// shoots): an armed attacker with no Shoot goal yet pushes one on top of his
// goal stack (vt+0x14C) and the ORDER goes back to phase 0 (flags &=
// 0xFFFF83FF); nothing ends (04D/004D6060.txt L502-521). The recode's Shoot
// is a host order pushed over the current one (OrderQueue::preempt), so after
// the push the executor's `Order& o` named the Shoot: the phase reset landed
// on it, the 8-round bail completed it, and the queue's generation step read
// as the Assault ending ("I've completed the Assault person order", the
// +0xB8 bit, the result log) while the Assault itself sat at phase 1.
GOC_TEST(rev2_d2_assault_that_draws_fire_keeps_its_phase_and_ends_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    wire_app_combat_tables(*w);   // goal 13 needs the hit and Cart tables
    const int hg = human_gang(*w);
    const int rg = rival_gang(*w);
    EXPECT(rg >= 0);
    if (rg < 0) return;
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    // The victim first: his slot is visited before the attacker's, so the
    // Shoot pushed on him at the contact runs from the next tick.
    const std::size_t vic = spawn(*w, rg, 29, gd.hq_col, gd.hq_row);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    const std::size_t att = spawn(*w, hg, 29, all[vic].fine_col, all[vic].fine_row);
    EXPECT(att != SIZE_MAX);
    if (att == SIZE_MAX) return;
    all[vic].weapon = 9;
    all[vic].intelligence = 8;   // 0x4E0620: an armed man under 0x10 shoots
    all[att].weapon = 9;         // vt+0x148: the attacker has a gun to answer with
    all[att].order_ended = false;
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w->orders().assign(att, o);
    const OrderQueue* q = w->orders().queue(att);
    EXPECT(q != nullptr);
    if (!q) return;
    int t = 0;
    while (t < 200 && q->has_current() && q->current()->kind == OrderKind::AssaultPerson) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  contact after %d ticks\n", t);
    // The contact tick: he shoots, the attacker answers, the Assault waits.
    EXPECT(q->has_current() && q->current()->kind == OrderKind::Shoot);
    EXPECT(all[att].alive);
    const Order* asl = order_of_kind(*w, att, OrderKind::AssaultPerson);
    EXPECT(asl != nullptr);
    if (!asl) return;
    EXPECT_EQ(static_cast<int>(asl->phase()), 0);   // the ORDER's phase, not the Shoot's
    EXPECT(!all[att].order_ended);                  // 0x4C5D70 did not run
    EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderCompleted), 0);
    EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderFailed), 0);
    for (const auto& r : w->orders().result_log())
        EXPECT(!(r.reporter_index1 == att + 1 && r.kind == OrderKind::AssaultPerson));
    // The order does end: the 8-round bail is the Assault's own (or one of the
    // two falls first).
    t = 0;
    while (t < 6000 && all[att].alive && order_of_kind(*w, att, OrderKind::AssaultPerson)) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  Assault gone after %d more ticks (attacker alive %d, victim alive %d)\n", t,
                all[att].alive ? 1 : 0, all[vic].alive ? 1 : 0);
    EXPECT(!all[att].alive || order_of_kind(*w, att, OrderKind::AssaultPerson) == nullptr);
}

namespace {

int cheb(int c0, int r0, int c1, int r1) {
    return std::max(std::abs(c0 - c1), std::abs(r0 - r1));
}

// A civilian standing or walking on the street `lo`..`hi` cells from (c, r).
std::size_t street_civilian(goc::core::World& w, int c, int r, int lo, int hi) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 16 || !e.on_map()) continue;
        const int d = cheb(e.fine_col, e.fine_row, c, r);
        if (d < lo || d > hi) continue;
        const Cell* cell = w.grid()->at(e.fine_col, e.fine_row);
        if (!cell || cell->type != 0 || !w.movement().walkable(e.fine_col, e.fine_row)) continue;
        if (!w.movement().reachable(c, r, e.fine_col, e.fine_row)) continue;
        return i;
    }
    return SIZE_MAX;
}

// A gang person made as spawn() makes one, but without MovementSystem::bind:
// that makes every agent anew, and the civilians lose their walks and the
// director's control with them (which D12 is about).
std::size_t spawn_among(goc::core::World& w, int gang, std::uint8_t tag, int c, int r) {
    EntityStore& ents = store_of(w);
    Entity e;
    e.id = 0xEE600000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    e.sub_x = 48;
    e.sub_y = 48;
    bool ok = false;
    for (int rad = 0; rad <= 8 && !ok; ++rad)
        for (int dy = -rad; dy <= rad && !ok; ++dy)
            for (int dx = -rad; dx <= rad && !ok; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    ok = true;
                }
            }
    if (!ok) return SIZE_MAX;
    ents.add(e);
    w.movement().ensure_agent(ents.size() - 1);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

// A captor of the human gang on the home leg of a Kidnap, his civilian in tow.
// The civilian is one out on the street 8 to 30 cells from the gang's HQ; the
// captor steps out beside him (a chase of a walking man across the city is
// not what these tests are about). The hideout is the street cell at the
// HQ's door, or with `home_is_hq` the HQ cell itself. `directed`: the
// civilian was the director's man (controlled) when he was picked.
struct Grab {
    std::size_t captor = SIZE_MAX, civ = SIZE_MAX;
    bool ok = false, directed = false;
};

Grab stage_grab(goc::core::World& w, bool home_is_hq = false) {
    Grab g;
    const int hg = human_gang(w);
    const auto& gd = w.gangs()[static_cast<std::size_t>(hg)];
    w.debug_run_ticks(400);   // the civilians start indoors: let some out
    int hc = -1, hr = -1;     // the street cell at the HQ's door
    for (int rad = 0; rad <= 8 && hc < 0; ++rad)
        for (int dy = -rad; dy <= rad && hc < 0; ++dy)
            for (int dx = -rad; dx <= rad && hc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w.movement().walkable(gd.hq_col + dx, gd.hq_row + dy)) {
                    hc = gd.hq_col + dx;
                    hr = gd.hq_row + dy;
                }
            }
    if (hc < 0) return g;
    const auto& all = w.entities().all();
    for (int k = 0; k < 40 && g.civ == SIZE_MAX; ++k) {
        w.debug_run_ticks(k == 0 ? 1 : 25);   // (the walk cache, for the reachability read)
        g.civ = street_civilian(w, hc, hr, 8, 30);
    }
    if (g.civ == SIZE_MAX) return g;
    g.directed = w.movement().walk_probe(g.civ).controlled;
    g.captor = spawn_among(w, hg, 29, all[g.civ].fine_col, all[g.civ].fine_row);
    if (g.captor == SIZE_MAX) return g;
    Order o;
    o.kind = OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(g.civ) + 1;
    o.target_id = all[g.civ].id;
    o.dest_col = static_cast<std::uint16_t>(home_is_hq ? gd.hq_col : hc);
    o.dest_row = static_cast<std::uint16_t>(home_is_hq ? gd.hq_row : hr);
    w.orders().assign(g.captor, o);
    const auto me1 = static_cast<std::uint32_t>(g.captor) + 1;
    int t = 0;
    while (t < 2000 && !(all[g.civ].arrested && all[g.civ].escort_officer == me1)) {
        w.debug_run_ticks(1);
        ++t;
    }
    std::printf("  grab after %d ticks at (%u,%u), %d cells from home\n", t, all[g.civ].fine_col,
                all[g.civ].fine_row,
                cheb(all[g.civ].fine_col, all[g.civ].fine_row, gd.hq_col, gd.hq_row));
    g.ok = all[g.civ].arrested && all[g.civ].escort_officer == me1 &&
           order_of_kind(w, g.captor, OrderKind::Kidnap) != nullptr;
    return g;
}

const goc::core::Abduction* abduction_of(goc::core::World& w, std::size_t captive) {
    for (const auto& ab : w.orders().abductions())
        if (ab.captive_index1 == captive + 1) return &ab;
    return nullptr;
}

}  // namespace

// ---- D3: the captive of a Kidnap that is interrupted, or taken off him ------
// (a) The abduction upkeep freed an un-held captive whenever the captor's
// CURRENT order was not a Kidnap. A reactive Shoot is a host order pushed
// over the current one, so a captor who came under fire on the way home lost
// his captive on the next tick; the Kidnap then resumed, dragged a free man
// home and completed with nobody in custody. In retail the Shoot is a goal on
// top of the same order's stack (0x6F7360): the order is still the Kidnap and
// the victim is still his (victim +0xA4 = the captor).
GOC_TEST(rev2_d3_kidnap_keeps_its_captive_under_a_reactive_shoot) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Grab g = stage_grab(*w);
    EXPECT(g.ok);
    if (!g.ok) return;
    const auto& all = w->entities().all();
    const auto me1 = static_cast<std::uint32_t>(g.captor) + 1;
    // Somebody opens up on him: the reactive Shoot goes on top (no hit tables
    // in this world, so the Shoot itself ends on its first tick).
    std::size_t other = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && other == SIZE_MAX; ++i)
        if (i != g.civ && i != g.captor && all[i].kind == EntityKind::Person && all[i].on_map())
            other = i;
    EXPECT(other != SIZE_MAX);
    if (other == SIZE_MAX) return;
    w->orders().engage(g.captor, static_cast<std::uint32_t>(other) + 1, all[other].id);
    const OrderQueue* q = w->orders().queue(g.captor);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::Shoot);
    w->debug_run_ticks(2);
    EXPECT(all[g.civ].arrested);
    EXPECT_EQ(all[g.civ].escort_officer, me1);
    EXPECT(abduction_of(*w, g.civ) != nullptr);
    // ... and the order still ends with him registered at the hideout.
    int t = 0;
    while (t < 20000 && order_of_kind(*w, g.captor, OrderKind::Kidnap)) {
        w->debug_run_ticks(1);
        ++t;
    }
    const goc::core::Abduction* ab = abduction_of(*w, g.civ);
    EXPECT(ab != nullptr && ab->held);
    EXPECT(all[g.civ].arrested);
}

// (b) Retail's custody step (0x4D45B0 phase 6, 04D/004D45B0.txt L942-963)
// registers the prisoner only if he is alive, on the hideout cell, carries
// the held bits (+0x84 & 0x80, & 0x80000) and is controlled by THIS captor
// (+0xA4); anything else sets the order's done bit and registers nobody
// (LABEL_246: no Msg_OrderFailed). The recode's home leg never looked: it
// dragged whoever the target was and registered him.
GOC_TEST(rev2_d3_kidnap_ends_with_no_prisoner_when_the_captive_is_not_his) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Grab g = stage_grab(*w);
    EXPECT(g.ok);
    if (!g.ok) return;
    auto& all = store_of(*w).all_mutable();
    // A policeman's cuffs go on the captive (Person_Arrest writes the same
    // pair): he is another man's now.
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].raw_tag == 17 && all[i].alive) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    all[g.civ].escort_officer = static_cast<std::uint32_t>(cop) + 1;
    const int c0 = all[g.civ].fine_col, r0 = all[g.civ].fine_row;
    w->debug_run_ticks(3);
    EXPECT(order_of_kind(*w, g.captor, OrderKind::Kidnap) == nullptr);   // the order is over
    const goc::core::Abduction* ab = abduction_of(*w, g.civ);
    EXPECT(ab == nullptr || !ab->held);                                  // nobody registered
    EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderFailed), 0);
    // He was not dragged a step by the man who lost him.
    EXPECT_EQ(static_cast<int>(all[g.civ].fine_col), c0);
    EXPECT_EQ(static_cast<int>(all[g.civ].fine_row), r0);
    w->debug_run_ticks(200);
    ab = abduction_of(*w, g.civ);
    EXPECT(ab == nullptr || !ab->held);
}

namespace {

// A walkable street cell `lo`..`hi` cells from (c, r), reachable from it.
bool street_cell_near(goc::core::World& w, int c, int r, int lo, int hi, int& oc, int& orow) {
    for (int rad = lo; rad <= hi; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int x = c + dx, y = r + dy;
                if (x < 0 || y < 0) continue;
                const Cell* cell = w.grid()->at(static_cast<std::uint32_t>(x),
                                                static_cast<std::uint32_t>(y));
                if (!cell || cell->type != 0 || !w.movement().walkable(x, y)) continue;
                if (!w.movement().reachable(c, r, x, y)) continue;
                oc = x;
                orow = y;
                return true;
            }
    return false;
}

Order goto_order(int c, int r, int crew) {
    Order o;
    o.kind = OrderKind::GoTo;
    o.crew = static_cast<std::uint8_t>(crew);
    o.dest_col = static_cast<std::uint16_t>(c);
    o.dest_row = static_cast<std::uint16_t>(r);
    return o;
}

}  // namespace

// ---- D4: a cleared queue leaves no squad link behind ------------------------
// The squad links (the leader's Entity::squad, a member's squad_leader1) were
// dissolved only from the member's own tick, which a man with no order never
// gets. The weekly recall (World: orders_.clear on every drafted man) and a
// Stop on the whole crew therefore left the links standing: the planner's
// muster passed the men over as busy, form_squad refused them, and the
// leader's next crew order cloned itself over whatever his old members had
// been given since. clear() now takes the man out of his squad, and a
// leader's clear frees his men and drops their copies of his order.
GOC_TEST(rev2_d4_clearing_a_queue_takes_the_man_out_of_his_squad) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t lead = spawn(*w, hg, 28, gd.hq_col, gd.hq_row);
    const std::size_t m1 = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    const std::size_t m2 = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(lead != SIZE_MAX && m1 != SIZE_MAX && m2 != SIZE_MAX);
    if (lead == SIZE_MAX || m1 == SIZE_MAX || m2 == SIZE_MAX) return;
    w->debug_run_ticks(1);   // the systems' anchors and the walk cache
    const auto& all = w->entities().all();
    const auto l1 = static_cast<std::uint32_t>(lead) + 1;
    const auto m1_1 = static_cast<std::uint32_t>(m1) + 1;
    const auto m2_1 = static_cast<std::uint32_t>(m2) + 1;
    int ac = 0, ar = 0, bc = 0, br = 0;
    EXPECT(street_cell_near(*w, all[lead].fine_col, all[lead].fine_row, 10, 16, ac, ar));
    EXPECT(street_cell_near(*w, all[lead].fine_col, all[lead].fine_row, 17, 24, bc, br));
    auto& orders = w->orders();
    orders.assign(lead, goto_order(ac, ar, 3));
    orders.form_squad(lead, {m1_1, m2_1}, store_of(*w));
    EXPECT_EQ(all[lead].squad.size(), 2u);
    EXPECT_EQ(all[m1].squad_leader1, l1);
    EXPECT_EQ(all[m2].squad_leader1, l1);

    // The weekly recall's shape: every queue cleared between two ticks.
    orders.clear(m1);
    orders.clear(m2);
    orders.clear(lead);
    EXPECT(all[lead].squad.empty());
    EXPECT_EQ(all[m1].squad_leader1, 0u);
    EXPECT_EQ(all[m2].squad_leader1, 0u);
    w->debug_run_ticks(4);
    EXPECT(all[lead].squad.empty());

    // What the stale links cost: m1 gets work of his own, the leader a new
    // crew order with m2.
    orders.assign(m1, goto_order(bc, br, 1));
    orders.assign(lead, goto_order(ac, ar, 2));
    orders.form_squad(lead, {m2_1}, store_of(*w));
    EXPECT_EQ(all[lead].squad.size(), 1u);
    EXPECT_EQ(all[m2].squad_leader1, l1);
    w->debug_run_ticks(3);
    const OrderQueue* q1 = orders.queue(m1);
    EXPECT(q1 && q1->has_current());
    if (q1 && q1->has_current()) {
        EXPECT_EQ(static_cast<int>(q1->current()->dest_col), bc);   // still his own order
        EXPECT_EQ(static_cast<int>(q1->current()->dest_row), br);
        EXPECT((q1->current()->flags & goc::core::kOrderAutoIssued) == 0);
    }
    EXPECT_EQ(all[m1].squad_leader1, 0u);

    // A Stop on the leader: his man is free at once and his copy of the order
    // goes with it (the member's own tick did this only while he had one).
    const OrderQueue* q2 = orders.queue(m2);
    EXPECT(q2 && q2->has_current() &&
           (q2->current()->flags & goc::core::kOrderAutoIssued) != 0);
    orders.clear(lead);
    EXPECT(all[lead].squad.empty());
    EXPECT_EQ(all[m2].squad_leader1, 0u);
    EXPECT(q2 && !q2->has_current());

    // A Stop on one member takes him out and leaves the rest.
    orders.assign(lead, goto_order(ac, ar, 3));
    orders.form_squad(lead, {m1_1, m2_1}, store_of(*w));
    // (m1 still walks his own order: form_squad takes him as it took him before.)
    const std::size_t n0 = all[lead].squad.size();
    EXPECT(n0 >= 1u);
    orders.clear(m2);
    EXPECT_EQ(all[m2].squad_leader1, 0u);
    EXPECT_EQ(all[lead].squad.size(), n0 - 1);
    EXPECT(std::find(all[lead].squad.begin(), all[lead].squad.end(), m2_1) ==
           all[lead].squad.end());
}

namespace {

// A walkable cell no walk from (c, r) reaches: it is in another component
// than (c, r) and than every cell of the walker's pocket hop (the radius 1..2
// ring round him, MovementSystem::pick_directed_step). A walled yard, for a
// man on the street.
bool unreachable_cell(goc::core::World& w, int c, int r, int& oc, int& orow) {
    const auto& mv = w.movement();
    const int fw = static_cast<int>(w.grid()->fine_width());
    const int fh = static_cast<int>(w.grid()->fine_height());
    for (int y = 2; y < fh - 2; ++y)
        for (int x = 2; x < fw - 2; ++x) {
            if (!mv.walkable(x, y)) continue;
            bool reach = false;
            for (int dy = -2; dy <= 2 && !reach; ++dy)
                for (int dx = -2; dx <= 2 && !reach; ++dx)
                    if (mv.walkable(c + dx, r + dy) && mv.reachable(c + dx, r + dy, x, y))
                        reach = true;
            if (reach) continue;
            oc = x;
            orow = y;
            return true;
        }
    return false;
}

}  // namespace

// ---- D6: a Guard, and a squad member, whose walk gives up -------------------
// Retail's Guard 0x4CBD00, phase 1 (04C/004CBD00.txt L84-150): the route goal
// has ended; if the arrival test (0x609F40 through thunk 0x4046A6) passes he
// takes his post (phase 2), else he barks (samples 4 / 5), Msg_OrderFailed
// goes out (0x40818E, order flags & 0xA0) and the order's done bit is set.
// The same fail arm as the chase. execute_guard ordered the
// leg again on every tick instead: the Guard never ended and its walker spent
// a plan a tick.
GOC_TEST(rev2_d6_guard_whose_walk_gives_up_fails) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t g = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    w->debug_run_ticks(1);   // the walk cache
    const auto& all = w->entities().all();
    int ic = 0, ir = 0;
    const bool found = unreachable_cell(*w, all[g].fine_col, all[g].fine_row, ic, ir);
    EXPECT(found);
    if (!found) return;
    std::printf("  post (%d,%d): walkable, out of reach of (%u,%u)\n", ic, ir, all[g].fine_col,
                all[g].fine_row);
    Order o;
    o.kind = OrderKind::GuardPosition;
    o.dest_col = static_cast<std::uint16_t>(ic);
    o.dest_row = static_cast<std::uint16_t>(ir);
    w->orders().assign(g, o);
    const OrderQueue* q = w->orders().queue(g);
    int t = 0;
    while (t < 1500 && q && q->has_current()) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  Guard over after %d ticks\n", t);
    EXPECT(q && !q->has_current());
    EXPECT(count_telegrams(*w, goc::core::TelegramKind::OrderFailed) >= 1);
    EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderCompleted), 0);
}

// A reachable post is taken and held, as before.
GOC_TEST(rev2_d6_guard_on_a_reachable_post_holds_it) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t g = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    w->debug_run_ticks(1);
    const auto& all = w->entities().all();
    int pc = 0, pr = 0;
    EXPECT(street_cell_near(*w, all[g].fine_col, all[g].fine_row, 6, 10, pc, pr));
    Order o;
    o.kind = OrderKind::GuardPosition;
    o.dest_col = static_cast<std::uint16_t>(pc);
    o.dest_row = static_cast<std::uint16_t>(pr);
    w->orders().assign(g, o);
    w->debug_run_ticks(3000);
    const OrderQueue* q = w->orders().queue(g);
    EXPECT(q && q->has_current() && q->current()->kind == OrderKind::GuardPosition);
    EXPECT(cheb(all[g].fine_col, all[g].fine_row, pc, pr) <= 1);
    EXPECT_EQ(count_telegrams(*w, goc::core::TelegramKind::OrderFailed), 0);
}

// The squad's side: a member's walk to the leader that gives up was ordered
// again for ever, and the leader waited for a gathering that could not
// happen. CHOICE (not read from retail: what pushes a member's parking Stop is
// open): the member leaves the squad, as the chase and the Guard
// end, and the leader goes on with whoever came.
GOC_TEST(rev2_d6_squad_member_who_cannot_reach_the_leader_is_dropped) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t lead = spawn(*w, hg, 28, gd.hq_col, gd.hq_row);
    const std::size_t nearby = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    const std::size_t stranded = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(lead != SIZE_MAX && nearby != SIZE_MAX && stranded != SIZE_MAX);
    if (lead == SIZE_MAX || nearby == SIZE_MAX || stranded == SIZE_MAX) return;
    w->debug_run_ticks(1);
    auto& all = store_of(*w).all_mutable();
    int ic = 0, ir = 0, dc = 0, dr = 0;
    const bool found =
        unreachable_cell(*w, all[stranded].fine_col, all[stranded].fine_row, ic, ir);
    EXPECT(found);
    if (!found) return;
    EXPECT(street_cell_near(*w, all[lead].fine_col, all[lead].fine_row, 8, 12, dc, dr));
    // The leader and one man are in the yard; the other is out on the street,
    // where no walk reaches them. (The leader's own walk hops out of it.)
    for (const std::size_t i : {lead, nearby}) {
        all[i].fine_col = static_cast<std::uint16_t>(ic);
        all[i].fine_row = static_cast<std::uint16_t>(ir);
    }
    const int lc0 = all[lead].fine_col, lr0 = all[lead].fine_row;
    w->orders().assign(lead, goto_order(dc, dr, 3));
    w->orders().form_squad(lead,
                           {static_cast<std::uint32_t>(nearby) + 1,
                            static_cast<std::uint32_t>(stranded) + 1},
                           store_of(*w));
    EXPECT_EQ(all[lead].squad.size(), 2u);
    int t = 0;
    while (t < 3000 && !all[lead].squad_released) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  squad released after %d ticks with %zu member(s)\n", t,
                all[lead].squad.size());
    EXPECT(all[lead].squad_released);
    EXPECT_EQ(all[stranded].squad_leader1, 0u);
    EXPECT_EQ(all[lead].squad.size(), 1u);
    EXPECT_EQ(all[nearby].squad_leader1, static_cast<std::uint32_t>(lead) + 1);
    const OrderQueue* fq = w->orders().queue(stranded);
    EXPECT(fq && !fq->has_current());   // his copy of the order went with the link
    w->debug_run_ticks(600);
    std::printf("  leader at (%u,%u), from (%d,%d)\n", all[lead].fine_col, all[lead].fine_row, lc0,
                lr0);
    EXPECT(all[lead].fine_col != lc0 || all[lead].fine_row != lr0);   // under way
}

// ---- D9: the home legs of an arrest and a kidnap ---------------------------
// Retail's police escort (0x583DC0 phase 3, 058/00583DC0.txt): the suspect goes
// into custody only when the officer stands on the station cell (his force's
// +344 / +346) and the suspect has come up; from anywhere else phase 2 routes
// to the station again. The recode walked the officer to his anchor, a cell
// inside the station that no walk reaches, and took goto_done for arrival: the
// leg gave up on its first plan and the suspect was "banked at the station" on
// the cell where he was cuffed. The leg now goes to the walkable cell at the
// station's door (the recode's reduction of the station cell: its walkers do
// not enter built cells) and the bank waits for the arrival.
GOC_TEST(rev2_d9_arrest_banks_the_suspect_at_the_station) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1);   // the walk cache
    auto& all = store_of(*w).all_mutable();
    // An officer posted inside his station, with pavement at its door.
    std::size_t cop = SIZE_MAX;
    int door_c = 0, door_r = 0;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 17 || !e.on_map()) continue;
        if (w->movement().walkable(e.fine_col, e.fine_row)) continue;
        if (!w->orders().queue(i)) continue;
        for (int rad = 1; rad <= 2 && cop == SIZE_MAX; ++rad)
            for (int dy = -rad; dy <= rad && cop == SIZE_MAX; ++dy)
                for (int dx = -rad; dx <= rad && cop == SIZE_MAX; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                    if (!w->movement().walkable(e.fine_col + dx, e.fine_row + dy)) continue;
                    cop = i;
                    door_c = e.fine_col + dx;
                    door_r = e.fine_row + dy;
                }
    }
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    const int sc = all[cop].fine_col, sr = all[cop].fine_row;   // the station (his anchor)
    int pc = 0, pr = 0;
    EXPECT(street_cell_near(*w, door_c, door_r, 12, 18, pc, pr));
    const std::size_t perp = spawn(*w, rival_gang(*w), 29, pc, pr);
    EXPECT(perp != SIZE_MAX);
    if (perp == SIZE_MAX) return;
    auto& ents = store_of(*w).all_mutable();
    w->orders().clear(cop);
    Order o;
    o.kind = OrderKind::ArrestEscort;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_index1 = static_cast<std::uint32_t>(perp) + 1;
    o.target_id = ents[perp].id;
    w->orders().assign(cop, o);
    int t = 0;
    while (t < 12000 && !ents[perp].arrested) {
        w->debug_run_ticks(1);
        ++t;
    }
    EXPECT(ents[perp].arrested);
    if (!ents[perp].arrested) return;
    const int cuff_d = cheb(ents[cop].fine_col, ents[cop].fine_row, sc, sr);
    std::printf("  cuffed after %d ticks, %d cells from the station\n", t, cuff_d);
    EXPECT(cuff_d >= 8);
    t = 0;
    while (t < 30000 && !ents[perp].custody) {
        w->debug_run_ticks(1);
        ++t;
    }
    const int bank_d = cheb(ents[cop].fine_col, ents[cop].fine_row, sc, sr);
    std::printf("  in custody after %d more ticks, the officer %d cells from the station\n", t,
                bank_d);
    EXPECT(ents[perp].custody);
    EXPECT(bank_d <= 2);
}

// Retail's Kidnap registers the prisoner (0x4D45B0 phase 6) only with the
// captor and the victim both on the gang's hideout cell (gang +720 / +722);
// a walk that ends anywhere else sets the done bit and registers nobody
// (LABEL_246). The recode's home leg had the arrest's fault: a hideout inside
// a building gave the leg up at once and custody registered at the grab.
GOC_TEST(rev2_d9_kidnap_registers_custody_at_the_hideout) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    EXPECT(!w->movement().walkable(gd.hq_col, gd.hq_row));   // the hideout is indoors
    const Grab g = stage_grab(*w, /*home_is_hq=*/true);
    EXPECT(g.ok);
    if (!g.ok) return;
    const auto& all = w->entities().all();
    const int grab_d = cheb(all[g.captor].fine_col, all[g.captor].fine_row, gd.hq_col, gd.hq_row);
    EXPECT(grab_d >= 6);
    w->debug_run_ticks(4);
    const goc::core::Abduction* ab = abduction_of(*w, g.civ);
    EXPECT(ab != nullptr && !ab->held);   // not at the grab
    int t = 0;
    while (t < 30000 && order_of_kind(*w, g.captor, OrderKind::Kidnap)) {
        w->debug_run_ticks(1);
        ++t;
    }
    ab = abduction_of(*w, g.civ);
    const int home_d = cheb(all[g.captor].fine_col, all[g.captor].fine_row, gd.hq_col, gd.hq_row);
    std::printf("  grab %d cells out; order over after %d ticks, captor %d cells from the hideout\n",
                grab_d, t, home_d);
    EXPECT(ab != nullptr && ab->held);
    EXPECT(home_d <= 2);
}

// ---- D10: Adjust Protection works over the order's area ---------------------
// Retail's self-command 0x4C9820 (04C/004C9820.txt) walks every city block and
// acts on the ones set in the order's blob A (0x401CC1): the block's per-gang
// level byte (+121 + gang) takes the level, and its racketed keeper businesses
// take the demand. The recode ignored the area and stamped the 3 x 3 blocks
// round dest / 5, with no test for an unset destination. The job card issues
// the order as retail does, with the destination unset and the picked blocks
// in the area: 0xFFFF / 5 is block 13107, nothing was stamped and the order
// reported completed.
GOC_TEST(rev2_d10_adjust_protection_stamps_the_orders_area) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto g = static_cast<std::size_t>(hg);
    const auto& gd = w->gangs()[g];
    const std::size_t lt = spawn(*w, hg, 28, gd.hq_col, gd.hq_row);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    const int bw = static_cast<int>(grid->width()), bh = static_cast<int>(grid->height());
    // A racketed keeper business in a block's interior, away from the edges.
    Cell* biz = nullptr;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 && c.type != 9) continue;
        const int bx = c.fine_col / 5, by = c.fine_row / 5;
        if (bx < 3 || by < 3 || bx > bw - 4 || by > bh - 4) continue;
        const int sc = c.fine_col % 5, sr = c.fine_row % 5;
        if (sc < 1 || sc > 3 || sr < 1 || sr > 3) continue;
        if (!c.occupied || c.runner_gang >= 0 || c.premises) continue;
        biz = &c;
        break;
    }
    EXPECT(biz != nullptr);
    if (!biz) return;
    biz->racket_gang = static_cast<std::int8_t>(hg);
    biz->racket_level = 1;
    biz->biz_prot_demand = 0;
    const int bx = biz->fine_col / 5, by = biz->fine_row / 5;
    const auto level_at = [&](int x, int y) {
        const auto* t = grid->block_prot_levels(static_cast<std::uint32_t>(x),
                                                static_cast<std::uint32_t>(y));
        return t ? static_cast<int>((*t)[g]) : -1;
    };
    const auto set_level = [&](int x, int y, int v) {
        if (auto* t = grid->block_prot_levels_mutable(static_cast<std::uint32_t>(x),
                                                      static_cast<std::uint32_t>(y)))
            (*t)[g] = static_cast<std::uint8_t>(v);
    };
    for (int y = by - 2; y <= by + 2; ++y)
        for (int x = bx - 2; x <= bx + 2; ++x) set_level(x, y, 1);

    // The job card's order: no destination, two picked blocks.
    Order adj;
    adj.kind = OrderKind::AdjustProtection;
    adj.money = 4;
    adj.area.resize(static_cast<std::uint16_t>(bw), static_cast<std::uint16_t>(bh));
    adj.area.set(bx, by);
    adj.area.set(bx + 2, by - 1);
    w->orders().assign(lt, adj);
    w->debug_run_ticks(2);
    EXPECT_EQ(level_at(bx, by), 4);
    EXPECT_EQ(level_at(bx + 2, by - 1), 4);
    EXPECT_EQ(level_at(bx + 1, by), 1);      // between the two: not picked
    EXPECT_EQ(level_at(bx - 1, by - 1), 1);
    EXPECT_EQ(static_cast<int>(biz->racket_level), 4);
    int protection = 20;
    if (biz->biz_kind < w->econ_state()->records.size())
        protection = w->econ_state()->records[biz->biz_kind].protection;
    EXPECT_EQ(static_cast<int>(biz->biz_prot_demand), protection * 4 / 2);
    const OrderQueue* q = w->orders().queue(lt);
    EXPECT(q && !q->has_current());

    // An order that names one cell and no area is that cell's block (the
    // 0x5B8DC0 one-point record), not the 3 x 3 blocks round it.
    Order one;
    one.kind = OrderKind::AdjustProtection;
    one.money = 3;
    one.dest_col = biz->fine_col;
    one.dest_row = biz->fine_row;
    w->orders().assign(lt, one);
    w->debug_run_ticks(2);
    EXPECT_EQ(level_at(bx, by), 3);
    EXPECT_EQ(level_at(bx + 1, by), 1);
    EXPECT_EQ(level_at(bx - 1, by - 1), 1);
    EXPECT_EQ(level_at(bx + 2, by - 1), 4);   // the other picked block keeps its 4
}

// ---- D11: an Export's load does not vanish with the order -------------------
// Once the cases are loaded (execute_export phase 1) they exist only as three
// counts in the executor's scratch (Slot::served_mask): the source stock is
// already debited and the depot not yet credited. clear() zeroed the scratch,
// so a Stop, or the weekly recall of an AI exporter caught on the road, made
// the contraband vanish. The cases go back to the depot's fresh pool, as the
// executor's own failure arm returns them ('s refund branch).
GOC_TEST(rev2_d11_stopping_an_export_refunds_the_loaded_cases) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    auto& gd = const_cast<std::vector<goc::core::GangDef>&>(w->gangs())[static_cast<std::size_t>(hg)];
    w->debug_run_ticks(1);   // the systems' anchors and the walk cache
    const int home_c = gd.depot.col != 0xFFFF ? gd.depot.col : gd.hq_col;
    const int home_r = gd.depot.col != 0xFFFF ? gd.depot.row : gd.hq_row;
    // A gang-run business 6..14 cells from the depot, with pavement beside it.
    auto* grid = const_cast<goc::core::CityGrid*>(w->grid());
    Cell* src = nullptr;
    int door_c = 0, door_r = 0;
    for (auto& c : grid->cells_mutable()) {
        if (!c.is_business() || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.premises || c.runner_gang >= 0) continue;
        const int d = cheb(c.fine_col, c.fine_row, home_c, home_r);
        if (d < 6 || d > 14) continue;
        bool door = false;
        for (int dy = -1; dy <= 1 && !door; ++dy)
            for (int dx = -1; dx <= 1 && !door; ++dx)
                if (w->movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                    door = true;
                    door_c = c.fine_col + dx;
                    door_r = c.fine_row + dy;
                }
        if (!door) continue;
        src = &c;
        break;
    }
    EXPECT(src != nullptr);
    if (!src) return;
    src->runner_gang = static_cast<std::int8_t>(hg);
    src->biz_stock_liquor = 350;   // three whole cases
    src->biz_stock_stolen = 120;   // one
    src->biz_stock_cfeit = 40;     // none
    const std::size_t hood = spawn(*w, hg, 29, door_c, door_r);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::ExportGoods;
    o.dest_col = src->fine_col;
    o.dest_row = src->fine_row;
    w->orders().assign(hood, o);
    int t = 0;
    while (t < 3000 && src->biz_stock_liquor == 350 &&
           order_of_kind(*w, hood, OrderKind::ExportGoods)) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  loaded after %d ticks: source stock %u / %u / %u\n", t, src->biz_stock_liquor,
                src->biz_stock_stolen, src->biz_stock_cfeit);
    EXPECT_EQ(static_cast<int>(src->biz_stock_liquor), 50);
    EXPECT_EQ(static_cast<int>(src->biz_stock_stolen), 20);
    EXPECT(order_of_kind(*w, hood, OrderKind::ExportGoods) != nullptr);   // on the road
    const auto fresh0 = gd.depot.fresh;
    const auto sale0 = gd.depot.for_sale;
    w->orders().clear(hood);   // the Stop
    EXPECT_EQ(gd.depot.fresh[0], fresh0[0] + 300);
    EXPECT_EQ(gd.depot.fresh[1], fresh0[1] + 100);
    EXPECT_EQ(gd.depot.fresh[2], fresh0[2]);
    EXPECT(gd.depot.for_sale == sale0);
    w->orders().clear(hood);   // nothing is refunded twice
    EXPECT_EQ(gd.depot.fresh[0], fresh0[0] + 300);
    EXPECT_EQ(gd.depot.fresh[1], fresh0[1] + 100);
}

// ---- D12: a released man goes back to the state he had ----------------------
// A seize (the arrest's cuffs, the kidnap's grab, the intimidation hold) puts
// the victim under his holder's control, and every release path set him
// uncontrolled. A civilian is the director's man (controlled, walking only
// the errands it gives him): released uncontrolled he joined the ambient
// wander for good, a random step and its dice on every idle expiry. The hold
// now remembers what he was and the release gives it back.
GOC_TEST(rev2_d12_a_released_civilian_is_the_directors_again) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const Grab g = stage_grab(*w);
    EXPECT(g.ok);
    if (!g.ok) return;
    EXPECT(g.directed);                                   // the director's man, before
    EXPECT(w->movement().walk_probe(g.civ).controlled);   // held
    // The save carries the hold's memory: the same release on a loaded world.
    const std::string tmp = goctest::temp_fixture("goc_r5_d12_hold");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(row_diffs(state_rows(*w2), state_rows(*w)), 0u);
    for (goc::core::World* x : {&*w, &*w2}) {
        x->debug_run_ticks(1);
        x->orders().clear(g.captor);   // the Stop: the upkeep frees the captive
        x->debug_run_ticks(2);
        const auto& ents = x->entities().all();
        EXPECT(!ents[g.civ].arrested);
        EXPECT_EQ(ents[g.civ].escort_officer, 0u);
        EXPECT(x->movement().walk_probe(g.civ).controlled);   // the director's man again
    }
    // A gang man was nobody's: cuffed and let go he is uncontrolled, as before.
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    const std::size_t hood = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    EXPECT(!w->movement().walk_probe(hood).controlled);
    w->movement().hold(hood);
    EXPECT(w->movement().walk_probe(hood).controlled);
    w->movement().hold(hood);   // a second holder (the cuffs over the grab)
    w->movement().set_controlled(hood, false);
    EXPECT(!w->movement().walk_probe(hood).controlled);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- A6 (the order half): an Audit never pays a negative amount -------------
// The Audit order settles the accrued tax with min(due, cash). With the
// treasury in debt that minimum is the (negative) cash: the "payment" emptied
// the debt into tax_due, raised the treasury to 0 and booked a negative tax
// paid. The payment is floored at 0. (World::politics_audit's twin is lane
// R4's.)
GOC_TEST(rev2_a6_audit_with_the_treasury_in_debt_pays_nothing) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto g = static_cast<std::size_t>(hg);
    const auto& gd = w->gangs()[g];
    const std::size_t man = spawn(*w, hg, 29, gd.hq_col, gd.hq_row);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& pol = w->politics();
    Order o;
    o.kind = OrderKind::Audit;
    // In debt: nothing moves, the tax stays due and the order says so.
    w->debug_set_gang_cash(g, -500);
    pol.tax_due[g] = 300;
    const auto paid0 = pol.tax_paid[g];
    w->orders().assign(man, o);
    w->debug_run_ticks(2);
    EXPECT_EQ(w->gangs()[g].cash, std::int64_t{-500});
    EXPECT_EQ(static_cast<long long>(pol.tax_due[g]), 300LL);
    EXPECT_EQ(static_cast<long long>(pol.tax_paid[g]), static_cast<long long>(paid0));
    // Short of the bill: what there is.
    w->debug_set_gang_cash(g, 120);
    w->orders().assign(man, o);
    w->debug_run_ticks(2);
    EXPECT_EQ(w->gangs()[g].cash, std::int64_t{0});
    EXPECT_EQ(static_cast<long long>(pol.tax_due[g]), 180LL);
    // Flush: the bill.
    w->debug_set_gang_cash(g, 1000);
    w->orders().assign(man, o);
    w->debug_run_ticks(2);
    EXPECT_EQ(w->gangs()[g].cash, std::int64_t{820});
    EXPECT_EQ(static_cast<long long>(pol.tax_due[g]), 0LL);
    EXPECT_EQ(static_cast<long long>(pol.tax_paid[g]), static_cast<long long>(paid0) + 300LL);
}

namespace {

// A built cell no walk comes within one cell of, with pavement two cells out:
// a block-centre cell with all eight neighbours built.
bool two_cells_in(goc::core::World& w, int& oc, int& orow) {
    const auto& mv = w.movement();
    for (const Cell& c : w.grid()->cells()) {
        if (mv.walkable(c.fine_col, c.fine_row)) continue;
        bool r1 = false, r2 = false;
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx) {
                const int m = std::max(std::abs(dx), std::abs(dy));
                if (m == 0 || !mv.walkable(c.fine_col + dx, c.fine_row + dy)) continue;
                (m == 1 ? r1 : r2) = true;
            }
        if (r1 || !r2) continue;
        oc = c.fine_col;
        orow = c.fine_row;
        return true;
    }
    return false;
}

// A walkable cell `lo`..`hi` cells from (c, r), which need not be walkable.
bool pavement_near(goc::core::World& w, int c, int r, int lo, int hi, int& oc, int& orow) {
    for (int rad = lo; rad <= hi; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (!w.movement().walkable(c + dx, r + dy)) continue;
                oc = c + dx;
                orow = r + dy;
                return true;
            }
    return false;
}

}  // namespace

// ---- D8: a target the pavement stops two cells short of --------------------
// chase_target walks to the target's door cell (the nearest walkable cell of
// its radius 1..2 ring) and its callers ask for a range of 1. With the door
// two cells out the leg arrived, the range test failed and the same arrived
// leg was ordered again on every tick: the order never ended (not the leg
// that gives up, which ends). Retail's executors take the route goal's
// end through one arrival test (0x609F40) and go on or fail on it. The door
// cell is now the arrival.
GOC_TEST(rev2_d8_a_man_two_cells_in_is_met_at_the_door) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1);
    int sc = 0, sr = 0;
    const bool found = two_cells_in(*w, sc, sr);
    EXPECT(found);
    if (!found) return;
    int pc = 0, pr = 0;
    EXPECT(pavement_near(*w, sc, sr, 4, 9, pc, pr));
    const int hg = human_gang(*w);
    // A rival's man stands on the cell, indoors; no hit tables in this world,
    // so the grab's one roll lands.
    const std::size_t vic = spawn(*w, rival_gang(*w), 29, pc, pr);
    const std::size_t man = spawn(*w, hg, 29, pc, pr);
    EXPECT(vic != SIZE_MAX && man != SIZE_MAX);
    if (vic == SIZE_MAX || man == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[vic].fine_col = static_cast<std::uint16_t>(sc);
    all[vic].fine_row = static_cast<std::uint16_t>(sr);
    Order o;
    o.kind = OrderKind::Kidnap;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w->orders().assign(man, o);
    int t = 0;
    while (t < 6000 && !all[vic].arrested && order_of_kind(*w, man, OrderKind::Kidnap)) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  target at (%d,%d), two cells in: grab after %d ticks\n", sc, sr, t);
    EXPECT(all[vic].arrested);
    EXPECT_EQ(all[vic].escort_officer, static_cast<std::uint32_t>(man) + 1);
}

// The plant arm of a Bomb walks in from the door: "within one cell" of a site
// two cells in was never true, so the bomber stood at the door for ever. (No
// business of Scene1 stands two cells in; the arm takes any cell, and what
// the charge finds there is not this test's.)
GOC_TEST(rev2_d8_a_bomb_is_planted_in_a_site_two_cells_in) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_run_ticks(1);
    int sc = 0, sr = 0;
    const bool found = two_cells_in(*w, sc, sr);
    EXPECT(found);
    if (!found) return;
    int pc = 0, pr = 0;
    EXPECT(pavement_near(*w, sc, sr, 4, 9, pc, pr));
    const int hg = human_gang(*w);
    const std::size_t man = spawn(*w, hg, 29, pc, pr);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = goc::core::kOrderAreaSmall;   // the walk-in-and-plant arm
    o.dest_col = static_cast<std::uint16_t>(sc);
    o.dest_row = static_cast<std::uint16_t>(sr);
    w->orders().assign(man, o);
    int t = 0;
    while (t < 6000 && order_of_kind(*w, man, OrderKind::BombBusiness)) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  site (%d,%d), two cells in: the Bomb order ran %d ticks\n", sc, sr, t);
    EXPECT(order_of_kind(*w, man, OrderKind::BombBusiness) == nullptr);
}

namespace {

// How many cells of the radius 1..2 ring round (c, r) a walker can stand on.
int ring_walkable(const goc::core::World& w, int c, int r) {
    int n = 0;
    for (int dy = -2; dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx)
            if ((dx != 0 || dy != 0) && w.movement().walkable(c + dx, r + dy)) ++n;
    return n;
}

// A pocket for a walk to (tc, tr): a walkable cell the walk cannot start from
// (another component), with a cell of its radius 1..2 ring that can. The
// nearest one, 12 cells out or more.
bool pocket_cell(goc::core::World& w, int tc, int tr, int& oc, int& orow) {
    const auto& mv = w.movement();
    const int fw = static_cast<int>(w.grid()->fine_width());
    const int fh = static_cast<int>(w.grid()->fine_height());
    int best = 1 << 30;
    for (int y = 2; y < fh - 2; ++y)
        for (int x = 2; x < fw - 2; ++x) {
            const int d = std::max(std::abs(x - tc), std::abs(y - tr));
            if (d < 12 || d >= best) continue;
            if (!mv.walkable(x, y) || mv.reachable(x, y, tc, tr)) continue;
            bool hop = false;
            for (int dy = -2; dy <= 2 && !hop; ++dy)
                for (int dx = -2; dx <= 2 && !hop; ++dx) {
                    const int m = std::max(std::abs(dx), std::abs(dy));
                    if (m != 2) continue;   // a deep hop: no fence rule applies
                    hop = mv.walkable(x + dx, y + dy) && mv.reachable(x + dx, y + dy, tc, tr);
                }
            if (!hop) continue;
            best = d;
            oc = x;
            orow = y;
        }
    return best != (1 << 30);
}

// The street's own walkers out of the way: the civilians plan a few walks a
// tick, off the same budget, and the counts below are exact without them.
// S27 (set-up, on main's ruling): so are section 5's free L5 hoods on city+0x64.
// The hood Update's tail (0x6F22D0 L4068-L4093) sends each on the person's errand
// 0x5D25A0 whenever he holds no goal (e15e9382), and their ten plans came off the
// tick's budget ahead of these walkers.
void clear_the_street(goc::core::World& w) {
    for (Entity& e : store_of(w).all_mutable())
        if (e.kind == EntityKind::Person && e.raw_tag == 16) e.alive = false;
    for (const std::uint32_t i1 : w.hood_list()) store_of(w).all_mutable()[i1 - 1].alive = false;
}

}  // namespace

// ---- D7: the pocket hop's plan budget ----------------------------------------
// When neither planner finds a route, pick_directed_step tries the radius 1..2
// ring round the walker: a hop to a ring cell and a route from there. Each
// walkable ring cell was charged one unit of the tick's plan budget (24)
// before its route was looked for, including the cells the component map
// rejects without a search. One walker with nowhere to go therefore spent the
// whole tick's plans (1 + up to 24), every tick it was asked, and everybody
// behind it in agent order waited. A ring cell that cannot reach the
// destination now costs nothing.
GOC_TEST(rev2_d7_an_unreachable_walk_does_not_spend_the_ticks_plans) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    clear_the_street(*w);
    w->debug_run_ticks(2);   // the walk cache; an even count keeps the heavy parity
    // A street cell with (nearly) the whole ring to stand on.
    int sc = -1, sr = -1;
    for (int rad = 0; rad <= 12 && sc < 0; ++rad)
        for (int dy = -rad; dy <= rad && sc < 0; ++dy)
            for (int dx = -rad; dx <= rad && sc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                const int x = gd.hq_col + dx, y = gd.hq_row + dy;
                if (w->movement().walkable(x, y) && ring_walkable(*w, x, y) >= 20) {
                    sc = x;
                    sr = y;
                }
            }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    int ic = 0, ir = 0;
    const bool found = unreachable_cell(*w, sc, sr, ic, ir);
    EXPECT(found);
    if (!found) return;
    int dc = 0, dr = 0;
    EXPECT(street_cell_near(*w, sc, sr, 6, 10, dc, dr));
    // The stuck man first (his agent precedes the others'), then thirty more.
    const std::size_t stuck = spawn(*w, hg, 29, sc, sr);
    std::vector<std::size_t> others;
    for (int k = 0; k < 30; ++k) others.push_back(spawn(*w, hg, 29, sc, sr));
    EXPECT(stuck != SIZE_MAX);
    for (const std::size_t o : others) EXPECT(o != SIZE_MAX);
    auto& mv = w->movement();
    EXPECT(mv.order_goto(stuck, ic, ir));
    for (const std::size_t o : others) EXPECT(mv.order_goto(o, dc, dr));
    w->debug_run_ticks(2);   // one heavy movement tick
    int planned = 0;
    for (const std::size_t o : others)
        if (mv.plan_source(o) != 0) ++planned;
    std::printf("  ring cells %d; %d of 30 walkers behind the stuck man planned in the tick\n",
                ring_walkable(*w, sc, sr), planned);
    EXPECT(mv.goto_done(stuck) && !mv.goto_arrived(stuck));   // he gave up, as he must
    EXPECT_EQ(planned, 23);   // 24 a tick: one was his own plan
}

// A ring scan cut short by the budget returned "try again next tick" with the
// failed-plan counter already stepped: eight such ticks and the walker was
// declared unreachable without one complete scan. A deferral is not a failed
// plan.
GOC_TEST(rev2_d7_a_deferred_ring_scan_is_not_a_failed_plan) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    const int hg = human_gang(*w);
    const auto& gd = w->gangs()[static_cast<std::size_t>(hg)];
    clear_the_street(*w);
    w->debug_run_ticks(2);
    int sc = -1, sr = -1;
    for (int rad = 0; rad <= 8 && sc < 0; ++rad)
        for (int dy = -rad; dy <= rad && sc < 0; ++dy)
            for (int dx = -rad; dx <= rad && sc < 0; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (w->movement().walkable(gd.hq_col + dx, gd.hq_row + dy)) {
                    sc = gd.hq_col + dx;
                    sr = gd.hq_row + dy;
                }
            }
    EXPECT(sc >= 0);
    if (sc < 0) return;
    int pc = 0, pr = 0;
    const bool found = pocket_cell(*w, sc, sr, pc, pr);
    EXPECT(found);
    if (!found) return;
    std::printf("  pocket (%d,%d) for a walk to (%d,%d)\n", pc, pr, sc, sr);
    int dc = 0, dr = 0;
    EXPECT(street_cell_near(*w, sc, sr, 6, 10, dc, dr));
    // Sixteen ticks' worth of walkers, 23 a tick, each planning once; then the
    // man in the pocket, last in agent order: he gets the tick's 24th unit for
    // his own plan and his ring scan finds the budget spent.
    constexpr int kWindows = 16, kBatch = 23;
    std::vector<std::size_t> hogs;
    for (int k = 0; k < kWindows * kBatch; ++k) hogs.push_back(spawn(*w, hg, 29, sc, sr));
    const std::size_t man = spawn(*w, hg, 29, sc, sr);
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    auto& all = store_of(*w).all_mutable();
    all[man].fine_col = static_cast<std::uint16_t>(pc);
    all[man].fine_row = static_cast<std::uint16_t>(pr);
    auto& mv = w->movement();
    EXPECT(mv.order_goto(man, sc, sr));
    int pressed = 0;
    for (int win = 0; win < kWindows; ++win) {
        for (int k = 0; k < kBatch; ++k)
            mv.order_goto(hogs[static_cast<std::size_t>(win * kBatch + k)], dc, dr);
        w->debug_run_ticks(2);   // one heavy movement tick
        int planned = 0;
        for (int k = 0; k < kBatch; ++k)
            if (mv.plan_source(hogs[static_cast<std::size_t>(win * kBatch + k)]) != 0) ++planned;
        if (planned == kBatch && mv.goto_active(man)) ++pressed;
        EXPECT(!(mv.goto_done(man) && !mv.goto_arrived(man)));   // never "unreachable"
    }
    std::printf("  %d of %d ticks left the pocket man one plan unit\n", pressed, kWindows);
    EXPECT(pressed >= 9);   // the eight deferrals that used to end the walk, and one more
    // Left alone he hops out and walks.
    int t = 0;
    while (t < 30000 && !mv.goto_done(man)) {
        w->debug_run_ticks(1);
        ++t;
    }
    std::printf("  pocket man arrived %d after %d ticks\n", mv.goto_arrived(man) ? 1 : 0, t);
    EXPECT(mv.goto_arrived(man));
}
