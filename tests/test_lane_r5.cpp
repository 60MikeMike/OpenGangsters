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

// ---- C3: a named hood on offer keeps his Hoods.xtx index over a load -------
// HireCandidate::hood_index rode no save tail: a loaded named candidate came
// back as -1, so hiring him no longer set his used flag (World::hire) and the
// next refresh could offer, and the player hire, the same named hood again.
GOC_TEST(rev2_c3_named_hood_on_offer_keeps_his_index_over_a_load) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    const auto data = fs::path(GOC_GAME_ROOT) / "Data";
    auto hoods = goc::data::HoodsTable::load((data / "Hoods.xtx").string());
    auto cg = goc::data::CharGenTable::load((data / "Character Generation.xtx").string());
    EXPECT(hoods.has_value() && cg.has_value());
    if (!hoods || !cg) return;
    goc::core::World w;
    w.set_hoods_table(&*hoods);
    w.set_chargen_table(&*cg);
    EXPECT(w.load(*secs));
    int named = -1;
    for (std::size_t i = 0; i < w.hire_pool().size(); ++i)
        if (w.hire_pool()[i].hood_index >= 0) { named = static_cast<int>(i); break; }
    EXPECT(named >= 0);
    if (named < 0) return;
    const int hood = w.hire_pool()[static_cast<std::size_t>(named)].hood_index;
    EXPECT(!w.hoods_used()[static_cast<std::size_t>(hood)]);
    const std::string tmp = goctest::temp_fixture("goc_r5_c3_hood");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));

    goc::core::World w2;
    w2.set_hoods_table(&*hoods);
    w2.set_chargen_table(&*cg);
    EXPECT(w2.load(*secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(w2.hire_pool().size(), w.hire_pool().size());
    if (w2.hire_pool().size() != w.hire_pool().size()) return;
    for (std::size_t i = 0; i < w.hire_pool().size(); ++i)
        EXPECT_EQ(w2.hire_pool()[i].hood_index, w.hire_pool()[i].hood_index);
    // Hiring the loaded candidate consumes the named hood, as it does unsaved.
    {
        auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w2.gangs());
        for (auto& g : gangs)
            if (g.human) g.cash = 100000;
    }
    EXPECT(w2.hire(static_cast<std::size_t>(named)));
    EXPECT(w2.hoods_used()[static_cast<std::size_t>(hood)] != 0);
    // With him consumed, no refresh offers him a second time.
    for (int k = 0; k < 60; ++k) {
        w2.debug_refresh_hire_pool();
        for (const auto& c : w2.hire_pool()) EXPECT(c.hood_index != hood);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// GOCS v62 (a): the rung sits after v61, a count and one byte a candidate;
// a v61 file has none and every candidate loads as a generated man.
GOC_TEST(savestate_v62_hire_hood_index_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = scene_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    const auto data = fs::path(GOC_GAME_ROOT) / "Data";
    auto hoods = goc::data::HoodsTable::load((data / "Hoods.xtx").string());
    EXPECT(hoods.has_value());
    if (!hoods) return;
    goc::core::World w;
    w.set_hoods_table(&*hoods);
    EXPECT(w.load(*secs));
    int named = -1;
    for (std::size_t i = 0; i < w.hire_pool().size(); ++i)
        if (w.hire_pool()[i].hood_index >= 0) { named = static_cast<int>(i); break; }
    EXPECT(named >= 0);
    if (named < 0) return;
    const std::string tmp = goctest::temp_fixture("goc_r5_v62_ladder");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    {
        std::vector<char> b = slurp(tmp);
        std::uint32_t stamp = 0;
        EXPECT(b.size() > 8);
        if (b.size() > 8) std::memcpy(&stamp, b.data() + 4, 4);
        EXPECT(stamp >= 62u);
        std::size_t img = 0, e61 = 0, e62 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(w, &img)) {
            if (name == "v61") e61 = end;
            if (name == "v62") e62 = end;
        }
        EXPECT(e61 > 0 && e61 + 4 + w.hire_pool().size() <= e62 && e62 <= img);
    }
    EXPECT(restamp(tmp, 61));
    goc::core::World w2;
    w2.set_hoods_table(&*hoods);
    EXPECT(w2.load(*secs));
    EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
    EXPECT_EQ(w2.hire_pool().size(), w.hire_pool().size());
    for (const auto& c : w2.hire_pool()) EXPECT_EQ(c.hood_index, -1);
    std::error_code ec;
    fs::remove(tmp, ec);
}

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
