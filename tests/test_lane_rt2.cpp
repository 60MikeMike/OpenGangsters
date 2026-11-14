// (2026-11-05): the rows the retail captures of settled.
// The expected stacks below are the ones read from the running retail exe.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/combat/choreo.h"
#include "core/fire/appearance_gen.h"
#include "core/fire/fire_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::FireContext;
using goc::core::FireSystem;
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

// A scripted stream that counts its draws (always 0: record 0 of a bank).
class CountRng : public goc::core::IRng {
public:
    std::uint32_t next_u32() override {
        ++draws;
        return 0;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;
};

CityGrid* grid_of(goc::core::World& w) { return const_cast<CityGrid*>(w.grid()); }

void set_cell(Cell& c, std::uint8_t type, std::uint8_t state,
              std::vector<std::uint16_t> levels, std::vector<std::uint8_t> lifts) {
    c.type = type;
    c.master_col = 0xFFFF;
    c.master_row = 0xFFFF;
    c.works_state = state;
    c.levels = std::move(levels);
    c.level_lifts = std::move(lifts);
    c.props.clear();
}

}  // namespace

// --- the banks read live are the file's (1.2) -----------------
GOC_TEST(rnd5_ruin_banks_match_locations_dat) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Graphics" / "Map Graphics" /
                        "locations.dat",
                    std::ios::binary);
    EXPECT(static_cast<bool>(f));
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    const auto reg = goc::core::AppearanceRegistry::parse_locations(bytes);
    EXPECT(reg.has_value());
    if (!reg) return;
    EXPECT_EQ(reg->bank_a.size(), std::size_t{1});
    EXPECT_EQ(reg->bank_b.size(), std::size_t{1});
    EXPECT_EQ(reg->bank_c.size(), std::size_t{1});
    for (std::size_t i = 0; i < 16; ++i) {
        EXPECT_EQ(static_cast<int>(reg->bank_a[0][i]), static_cast<int>(489 + i));
        EXPECT_EQ(static_cast<int>(reg->bank_b[0][i]), static_cast<int>(505 + i));
        EXPECT_EQ(static_cast<int>(reg->bank_c[0][i]), static_cast<int>(521 + i));
    }
    EXPECT_EQ(static_cast<int>(reg->ruin_def_lo), 541);
    // The derive_from_grid fallback carries the same stock banks.
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto d = goc::core::AppearanceRegistry::derive_from_grid(*w->grid());
    EXPECT(d.bank_a == reg->bank_a);
    EXPECT(d.bank_b == reg->bank_b);
    EXPECT(d.bank_c == reg->bank_c);
    EXPECT_EQ(static_cast<int>(d.ruin_def_lo), 541);
}

// --- 0x528170, the two re-skins read from retail (1.3) --------
// (32,21): 5 levels, roofed, E and W built with 5 levels, S a 1-level lot.
GOC_TEST(rnd5_redress_roofed_stack_as_captured) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid* g = grid_of(*w);
    const std::uint16_t x = 32, y = 21;
    Cell& c = *g->at_mutable(x, y);
    set_cell(c, 3, 3, {111, 422, 421, 423, 425}, {0, 2, 4, 6, 7});
    c.word_0c = 111;
    c.def_tile_lo = 543;
    c.def_tile_hi = 548;
    set_cell(*g->at_mutable(x, y - 1), 0, 0, {}, {});
    set_cell(*g->at_mutable(x + 1, y), 3, 0, {1, 2, 3, 4, 5}, {0, 2, 4, 6, 7});
    set_cell(*g->at_mutable(x - 1, y), 3, 0, {1, 2, 3, 4, 5}, {0, 2, 4, 6, 7});
    set_cell(*g->at_mutable(x, y + 1), 1, 0, {307}, {0});
    FireSystem fire;
    FireContext fc;
    fc.grid = g;
    CountRng rng;
    fire.redress_cell(fc, c, rng);
    const std::vector<std::uint16_t> want{496, 511, 511, 527, 505};
    EXPECT(c.levels == want);
    EXPECT_EQ(static_cast<int>(c.def_tile_lo), 541);
    EXPECT_EQ(static_cast<int>(c.def_tile_hi), 0xFFFF);
    EXPECT_EQ(static_cast<int>(c.word_0c), 111);   // +0x0C is kept
    EXPECT_EQ(rng.draws, 4);                       // 0x1DB, 0x1DD x2, 0x1DC
    // 0x529140: the one street neighbour (N) takes the side-1 rubble.
    const auto& props = g->at(x, y - 1)->props;
    EXPECT_EQ(props.size(), std::size_t{1});
    if (props.size() == 1) {
        EXPECT_EQ(static_cast<int>(props[0].type_idx), 31);
        EXPECT_EQ(static_cast<int>(props[0].kind), 3);
        EXPECT_EQ(static_cast<int>(props[0].facing), 1);
        EXPECT_EQ(static_cast<int>(props[0].facing_flip), 3);
        EXPECT_EQ(static_cast<int>(props[0].sub_x), 48);
        EXPECT_EQ(static_cast<int>(props[0].sub_y), 95);
    }
    EXPECT_EQ(fire.rubble().size(), std::size_t{1});
    EXPECT(g->at(x + 1, y)->props.empty());
}

// (31,23): 4 levels, unroofed, N and E built: mask 12, no bank C.
GOC_TEST(rnd5_redress_unroofed_stack_as_captured) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid* g = grid_of(*w);
    const std::uint16_t x = 31, y = 23;
    Cell& c = *g->at_mutable(x, y);
    set_cell(c, 3, 3, {137, 422, 422, 434}, {0, 2, 4, 6});
    set_cell(*g->at_mutable(x, y - 1), 3, 0, {1, 2, 3, 4, 5}, {0, 2, 4, 6, 7});
    set_cell(*g->at_mutable(x + 1, y), 3, 0, {1, 2, 3, 4}, {0, 2, 4, 6});
    set_cell(*g->at_mutable(x - 1, y), 0, 0, {}, {});
    set_cell(*g->at_mutable(x, y + 1), 0, 0, {}, {});
    FireSystem fire;
    FireContext fc;
    fc.grid = g;
    CountRng rng;
    fire.redress_cell(fc, c, rng);
    const std::vector<std::uint16_t> want{501, 517, 517, 505};
    EXPECT(c.levels == want);
    EXPECT_EQ(rng.draws, 3);                       // 0x1DE, 0x1DF x2
    EXPECT_EQ(fire.rubble().size(), std::size_t{2});   // W and S
}

// The arms: states 0-2 touch nothing and draw nothing; a state-3 neighbour of
// type < 11 gives no bit; one of type >= 11 does (retail's first test passes).
GOC_TEST(rnd5_redress_state_arms_and_mask_rule) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid* g = grid_of(*w);
    const std::uint16_t x = 32, y = 21;
    Cell& c = *g->at_mutable(x, y);
    FireSystem fire;
    FireContext fc;
    fc.grid = g;
    for (std::uint8_t st = 0; st <= 2; ++st) {
        set_cell(c, 3, st, {111, 422}, {0, 2});
        CountRng rng;
        fire.redress_cell(fc, c, rng);
        EXPECT_EQ(static_cast<int>(c.levels[1]), 422);
        EXPECT_EQ(rng.draws, 0);
    }
    set_cell(c, 3, 3, {111, 422}, {0, 2});
    set_cell(*g->at_mutable(x, y - 1), 3, 3, {1, 2}, {0, 2});    // N: state 3, no bit
    set_cell(*g->at_mutable(x + 1, y), 11, 3, {1, 2}, {0, 2});   // E: type 11, bit 4
    set_cell(*g->at_mutable(x - 1, y), 0, 0, {}, {});
    set_cell(*g->at_mutable(x, y + 1), 0, 0, {}, {});
    CountRng rng;
    fire.redress_cell(fc, c, rng);
    EXPECT_EQ(static_cast<int>(c.levels[0]), 489 + 4);
    EXPECT_EQ(static_cast<int>(c.levels[1]), 505);
    EXPECT_EQ(rng.draws, 1);
}

// --- the flag frames (Damage.dat, observed at frame 15, two calls) ----
GOC_TEST(rnd5_flame_flag_frames_and_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid* g = grid_of(*w);
    const std::uint16_t x = 32, y = 21;
    Cell& c = *g->at_mutable(x, y);
    // Type 8 is the one damage twin that needs no economy context.
    set_cell(c, 8, 0, {111, 422}, {0, 2});
    c.civic_kind = 0xFF;
    FireSystem fire;
    FireContext fc;
    fc.grid = g;
    CountRng rng;
    fire.cell_violence_event(fc, x, y, 1, 0, rng);
    EXPECT_EQ(static_cast<int>(c.works_state), 3);
    EXPECT_EQ(fire.fire_visuals().size(), std::size_t{1});
    if (fire.fire_visuals().size() == 1) {
        EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].flag_frame), 15);
        EXPECT_EQ(static_cast<int>(fire.fire_visuals()[0].calls), 2);
    }
    // Frames 0..14: nothing. The speed byte does not step the flame.
    for (int i = 0; i < 15; ++i) {
        fire.tick(fc, rng, 10);
        EXPECT_EQ(static_cast<int>(c.levels[1]), 422);
    }
    fire.tick(fc, rng, 10);   // frame 15: the flag, twice in this tick
    EXPECT_EQ(static_cast<int>(c.levels[1]), 505);
    EXPECT(fire.fire_visuals().empty());

    // The molotov: state 2, track 0, the flag at frame 1, one call, no re-skin.
    set_cell(c, 8, 0, {111, 422}, {0, 2});
    fire.cell_violence_event(fc, x, y, 2, 0, rng);
    EXPECT_EQ(static_cast<int>(c.works_state), 2);
    EXPECT_EQ(fire.fire_visuals().size(), std::size_t{1});
    fire.tick(fc, rng, 1);
    EXPECT_EQ(fire.fire_visuals().size(), std::size_t{1});
    fire.tick(fc, rng, 1);
    EXPECT(fire.fire_visuals().empty());
    EXPECT_EQ(static_cast<int>(c.levels[1]), 422);

    // The torch makes no flame.
    set_cell(c, 8, 0, {111, 422}, {0, 2});
    fire.cell_violence_event(fc, x, y, 3, 0, rng);
    EXPECT(fire.fire_visuals().empty());
}

GOC_TEST(rnd5_v54_round_trips_timers_and_rubble) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& fire = const_cast<FireSystem&>(w->fire());
    const std::string tmp = goctest::temp_fixture("goc_rt2_v54");
    goc::core::FireVisualTimer t;
    t.col = 32;
    t.row = 21;
    t.frame = 7;
    t.flag_frame = 15;
    t.calls = 2;
    fire.fire_visuals_mutable().push_back(t);
    // A road cell takes the rubble record.
    std::uint16_t rc = 0, rr = 0;
    for (const Cell& c : w->grid()->cells())
        if (c.type == 0) {
            rc = c.fine_col;
            rr = c.fine_row;
            break;
        }
    fire.rubble_mutable().push_back({rc, rr, 2});
    const std::size_t before = w->grid()->at(rc, rr)->props.size();
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->fire().fire_visuals().size(), std::size_t{1});
    if (w2->fire().fire_visuals().size() == 1) {
        EXPECT_EQ(static_cast<int>(w2->fire().fire_visuals()[0].frame), 7);
        EXPECT_EQ(static_cast<int>(w2->fire().fire_visuals()[0].calls), 2);
    }
    EXPECT_EQ(w2->fire().rubble().size(), std::size_t{1});
    EXPECT_EQ(w2->grid()->at(rc, rr)->props.size(), before + 1);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the weekly stop bit --------------------
// r % 7 == 0 sets the bit on every car, anything else clears it, one draw per
// car; a stopped car keeps its cell and sub position, the others move on.
GOC_TEST(k21_weekly_reroll_stops_cars) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);   // re-anchors the moved World's systems
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    const std::size_t n = t.vehicle_count();
    EXPECT(n > 0);
    CountRng zero;   // always 0: every car rolls the stop
    t.weekly_stop_reroll(store, zero);
    EXPECT_EQ(t.stopped_count(), n);
    EXPECT_EQ(zero.draws, static_cast<int>(n));
    std::vector<goc::core::Entity> before = store.all();
    goc::core::DefaultRng rng_a;   // the tick's own draws do not matter here
    for (int i = 0; i < 50; ++i) t.tick(store, rng_a, 1);
    bool moved = false;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = store.all()[i];
        if (a.kind != goc::core::EntityKind::Vehicle) continue;
        if (a.fine_col != b.fine_col || a.fine_row != b.fine_row ||
            a.sub_x != b.sub_x || a.sub_y != b.sub_y)
            moved = true;
    }
    EXPECT(!moved);

    class OneRng : public goc::core::IRng {
    public:
        std::uint32_t next_u32() override { return 1; }
        void seed(std::uint32_t) override {}
    } one;
    t.weekly_stop_reroll(store, one);
    EXPECT_EQ(t.stopped_count(), std::size_t{0});
    for (int i = 0; i < 50; ++i) t.tick(store, rng_a, 1);
    moved = false;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const auto& a = before[i];
        const auto& b = store.all()[i];
        if (a.kind != goc::core::EntityKind::Vehicle) continue;
        if (a.fine_col != b.fine_col || a.fine_row != b.fine_row ||
            a.sub_x != b.sub_x || a.sub_y != b.sub_y)
            moved = true;
    }
    EXPECT(moved);
}

GOC_TEST(k21_stop_bit_survives_a_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);   // re-anchors the moved World's systems
    auto& t = w->traffic_mutable();
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    CountRng zero;
    t.weekly_stop_reroll(store, zero);
    const std::size_t n = t.stopped_count();
    const std::string tmp = goctest::temp_fixture("goc_rt2_k21");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->traffic().stopped_count(), n);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- 0x722610 + 0x5DB940, the Die drift (1.4) ------------------
// A scripted stream: every draw the same value.
class FixedRng : public goc::core::IRng {
public:
    explicit FixedRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override {
        ++draws;
        return v_;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t v_;
};

GOC_TEST(rnd5_die_drift_0x5DB940_direction_and_row) {
    using goc::core::Entity;
    Entity e;
    e.kind = goc::core::EntityKind::Person;
    e.alive = true;
    // A Walk goal east (no base draws): octant 5, rotation rand % 3 - 1 = 0.
    FixedRng one(1);
    EXPECT(goc::core::person_die_drift(e, nullptr, 1, 0, one));
    EXPECT_EQ(one.draws, 3);   // 0x1CE, 0x296, 0x1C9
    EXPECT(!e.alive);
    EXPECT(e.falling);
    EXPECT_EQ(static_cast<int>(e.action), 24);   // 1 % 8
    EXPECT_EQ(static_cast<int>(e.facing), 5);
    // The state guard: a second call is refused and draws nothing.
    FixedRng again(1);
    EXPECT(!goc::core::person_die_drift(e, nullptr, 1, 0, again));
    EXPECT_EQ(again.draws, 0);
    // The row plays out at the speed byte, then the body.
    std::vector<Entity> all{e};
    goc::core::tick_falling(all, 4);
    EXPECT(all[0].falling);
    EXPECT_EQ(static_cast<int>(all[0].frame), 4);
    goc::core::tick_falling(all, 6);
    EXPECT(!all[0].falling);
    EXPECT_EQ(static_cast<int>(all[0].action), 13);
    // No goal: two base draws. animSet 12: row 23, no row draw.
    Entity f;
    f.kind = goc::core::EntityKind::Person;
    f.alive = true;
    f.anim_set = 12;
    FixedRng zero(0);
    EXPECT(goc::core::person_die_drift(f, nullptr, 0, 0, zero));
    EXPECT_EQ(zero.draws, 4);   // base x2, 0x1CE, 0x296
    EXPECT_EQ(static_cast<int>(f.action), 23);
}

GOC_TEST(rnd5_street_bomb_0x722610) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid* g = grid_of(*w);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = store.all_mutable();
    std::uint16_t col = 0, row = 0;
    for (const Cell& c : g->cells())
        if (c.type == 0) {
            col = c.fine_col;
            row = c.fine_row;
            break;
        }
    std::vector<std::size_t> people;
    for (std::size_t i = 0; i < all.size() && people.size() < 3; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].raw_tag >= 0x10 &&
            all[i].alive)
            people.push_back(i);
    EXPECT_EQ(people.size(), std::size_t{3});
    if (people.size() != 3) return;
    const auto place = [&](std::size_t i, std::uint16_t c, std::int8_t sx) {
        all[i].fine_col = c;
        all[i].fine_row = row;
        all[i].sub_x = sx;
        all[i].sub_y = 48;
    };
    place(people[0], col, 48);      // on the point
    place(people[1], col, 88);      // exactly 40 away: spared
    place(people[2], static_cast<std::uint16_t>(col + 1), 48);   // next cell: spared
    goc::core::Projectile p;
    p.kind = 3;
    p.col = col;
    p.row = row;
    p.sub_x = 48;
    p.sub_y = 48;
    FireSystem fire;
    FireContext fc;
    fc.grid = g;
    fc.entities = &store;
    goc::core::DefaultRng rng(7);
    fire.street_bomb(fc, p, rng);
    EXPECT(!all[people[0]].alive);
    EXPECT(all[people[0]].falling);
    EXPECT(all[people[1]].alive);
    EXPECT(all[people[2]].alive);
}

// --- the tag-12 walkers ---------------------
GOC_TEST(k21_tag12_walker_stop_bit) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& store = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = store.all_mutable();
    auto& mv = const_cast<goc::core::MovementSystem&>(w->movement());
    // Make one bound street person a walker for the pin; stock scenes vary.
    std::size_t idx = SIZE_MAX;
    int a = 0, b = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            !all[i].aboard && !all[i].custody && !mv.walk_dir(i, a, b)) {
            mv.ensure_agent(i);
            idx = i;
            break;
        }
    EXPECT(idx != SIZE_MAX);
    if (idx == SIZE_MAX) return;
    all[idx].raw_tag = 12;
    FixedRng one(1);
    mv.weekly_stop_reroll(store, one);
    EXPECT_EQ(mv.stopped_count(), std::size_t{0});
    FixedRng zero(0);
    mv.weekly_stop_reroll(store, zero);
    EXPECT(mv.stopped_count() >= 1u);
    const auto c0 = all[idx].fine_col, r0 = all[idx].fine_row;
    const auto s0 = all[idx].sub_x, t0 = all[idx].sub_y;
    goc::core::DefaultRng rng(3);
    for (int i = 0; i < 400; ++i) mv.tick(store, rng, 1);
    EXPECT_EQ(all[idx].fine_col, c0);
    EXPECT_EQ(all[idx].fine_row, r0);
    EXPECT_EQ(static_cast<int>(all[idx].sub_x), static_cast<int>(s0));
    EXPECT_EQ(static_cast<int>(all[idx].sub_y), static_cast<int>(t0));
    // A mounted walker takes the draw but not the stop.
    all[idx].aboard = true;
    mv.weekly_stop_reroll(store, zero);
    all[idx].aboard = false;
    const std::size_t after = mv.stopped_count();
    mv.weekly_stop_reroll(store, one);
    EXPECT(mv.stopped_count() < after + 1u);
}

// --- the weekly police allocators ------------------
GOC_TEST(sim4_police_allocator_targets) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::ifstream ef(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx",
                     std::ios::binary);
    std::vector<std::uint8_t> eraw{std::istreambuf_iterator<char>(ef),
                                   std::istreambuf_iterator<char>()};
    const auto edec = goc::data::xtx_decode(eraw);
    auto econ = goc::data::EconomicsTable::parse(std::string(edec.begin(), edec.end()));
    EXPECT(econ.has_value());
    if (!econ) return;
    w->set_economics_table(&*econ);
    const auto* tbl = &*econ;
    EXPECT(tbl->rows().size() > 156u);
    EXPECT(tbl->rows()[156].name == "City Hall");   // city[629], read live
    CityGrid* g = grid_of(*w);
    Cell* c = nullptr;
    for (Cell& q : g->cells_mutable()) {
        if (q.type != 3 || q.master_col != 0xFFFF || q.master_row != 0xFFFF) continue;
        if (q.biz_kind >= tbl->rows().size()) continue;
        const auto& row = tbl->rows()[q.biz_kind];
        if (row.max_police_guard >= row.min_police_guard + 3) { c = &q; break; }
    }
    if (!c) { std::printf("  (skipped: no such business)\n"); return; }
    const auto& row = tbl->rows()[c->biz_kind];
    const int mn = row.min_police_guard, mx = row.max_police_guard;
    for (Cell& q : g->cells_mutable()) q.fire_flags = 0;
    w->police_details_step();
    EXPECT_EQ(w->police_detail_target(1, c->fine_col, c->fine_row), mn);
    c->fire_flags = 1;
    c->works_state = 3;
    w->police_details_step();
    EXPECT_EQ(w->police_detail_target(1, c->fine_col, c->fine_row), std::min(mn + 2, mx));
    w->police_details_step();
    EXPECT_EQ(w->police_detail_target(1, c->fine_col, c->fine_row), std::min(mn + 4, mx));
    c->fire_flags = 0;
    c->works_state = 0;
    for (int i = 0; i < 7; ++i) {
        w->police_details_step();
        EXPECT(w->police_detail_target(1, c->fine_col, c->fine_row) > mn);
    }
    w->police_details_step();   // the 8th quiet week
    EXPECT_EQ(w->police_detail_target(1, c->fine_col, c->fine_row), mn);
}

// --- the ambient destination and the trip -------
GOC_TEST(sweep28_destination_0x606AF0) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    goc::core::DefaultRng rng(11);
    const int fc = 100, fr = 100;
    int lv_sum = 0, picks = 0;
    for (int i = 0; i < 300; ++i) {
        int dc = 0, dr = 0;
        EXPECT(t.pick_destination(&fc, &fr, rng, dc, dr));
        const Cell* c = w->grid()->at(static_cast<std::uint32_t>(dc),
                                      static_cast<std::uint32_t>(dr));
        EXPECT(c && c->type == 0);
        // A door cell has a building beside it.
        bool beside = false;
        for (const auto& d : {std::pair<int, int>{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const Cell* b = w->grid()->at(static_cast<std::uint32_t>(dc + d.first),
                                          static_cast<std::uint32_t>(dr + d.second));
            if (b && b->type >= 1 && b->type <= 11) beside = true;
        }
        EXPECT(beside);
        if (c) {
            lv_sum += c->land_value;
            ++picks;
        }
    }
    EXPECT(picks > 0);
}

GOC_TEST(sweep28_cars_follow_trips_and_they_save) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_ticks(1);
    auto& t = w->traffic_mutable();
    EXPECT(t.vehicle_count() > 0u);
    goc::core::DefaultRng rng(5);
    int planned = 0;
    for (std::size_t k = 0; k < t.vehicle_count(); ++k)
        if (t.debug_plan(k, rng)) ++planned;
    std::printf("  trips planned for %d of %zu cars\n", planned,
                t.vehicle_count());
    EXPECT(planned * 10 >= static_cast<int>(t.vehicle_count()) * 8);
    w->debug_run_ticks(2000);
    EXPECT(t.plans_made() > 1);
    EXPECT(t.routed_count() > 0u);
    const std::size_t routed = t.routed_count();
    const std::string tmp = goctest::temp_fixture("goc_rt2_trips");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->traffic().routed_count(), routed);
    std::error_code ec;
    fs::remove(tmp, ec);
}
