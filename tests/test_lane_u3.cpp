// (2026-11-12): the play-test report "pedestrians / gangsters pathing into
// buildings": a man drawn against the ground floor of an arcaded corner building,
// inside its outline and above the pavement line.
//
// Three causes were possible. Each is settled here by a run.
//   1. The walk cache of the city loaded before ('s fix, f1f61ab2).
//   2. A walk that steps onto a cell nobody can walk.
//   3. The street compose.
// Part 1 watches every walker on every tick in four load cases: no cell is read
// wrong and no stride ends on a cell nobody can walk (1 and 2 do not exist). The
// people who are on built cells were set there: the errand's end, an order's "step
// inside". That is where the sim keeps a man who is indoors, as retail does (his
// cell is all that says so, 0x7125C0 / 0x5D1E50).
// Part 2 is the report: the street view drew those people.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/furniture/furniture.h"
#include "assets/locations_dat.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "assets/tyl/tyl.h"
#include "core/map/city_gen.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/xtx_tables.h"
#include "present/camera/camera.h"
#include "present/views/iso_view.h"
#include "test_framework.h"

namespace u3_test {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::World;

inline bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

inline const std::vector<goc::data::Section>* scene_sections(const std::string& scene) {
    static std::map<std::string, std::vector<goc::data::Section>> cache;
    const auto it = cache.find(scene);
    if (it != cache.end()) return &it->second;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return nullptr;
    const goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    const goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return &(cache[scene] = std::move(secs));
}

inline bool load_scene(World& w, const std::string& scene) {
    const auto* secs = scene_sections(scene);
    return secs && w.load(*secs);
}

// The generator's inputs, as tests/test_citygen.cpp wires them.
struct GenTables {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

inline GenTables& gen_tables() {
    static GenTables t = [] {
        GenTables x;
        const fs::path root(GOC_GAME_ROOT);
        auto e = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!e) return x;
        x.tables = std::move(*e);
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
    return t;
}

inline bool load_city(World& w, std::uint32_t seed) {
    GenTables& t = gen_tables();
    if (!t.ok) return false;
    goc::core::CityGenParams p;
    p.seed = seed;
    auto r = goc::core::generate_city(p, t.tables, t.app.ok() ? &t.app : nullptr,
                                      t.names ? &*t.names : nullptr, t.ver_pool, t.hor_pool,
                                      nullptr);
    return r && w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                                 std::move(r->entities), r->victory);
}

// ---------------------------------------------------------------------------
// Part 1: the walkers.

// The city's own rule for a cell a pedestrian may stand on (movement.cpp
// cell_walkable; retail 0x606450): flat, and pavement / road-net attr bits or a
// nonzero section-11 row. Read off the grid, not the mover's cache.
inline bool city_walkable(const World& w, const Cell& c) {
    if (c.type != 0) return false;
    if ((c.attr & 0x03) != 0) return true;
    const auto& rows = w.movement().walk_quad_rows();
    return c.shape < rows.size() && rows[c.shape] != 0;
}

// Cells the mover reads differently from the city's own rule.
inline int cells_read_wrong(const World& w) {
    int wrong = 0;
    for (const Cell& c : w.grid()->cells())
        if (w.movement().walkable(c.fine_col, c.fine_row) != city_walkable(w, c)) ++wrong;
    return wrong;
}

struct Walked {
    int ticks = 0, walkers = 0;
    int wrong_at_load = 0, wrong_at_end = 0;
    long long strides = 0;          // cell changes made by a stride
    long long strides_in = 0;       // ... onto a cell nobody can walk
    long long set_in = 0;           // set from the street onto a built cell
    long long set_out = 0;          // set from a built cell onto the street
    long long hops = 0;             // set from one pavement cell to another
    long long indoor_strides = 0;   // walker-ticks moved by a stride inside a built cell
    int most_indoors = 0, last_indoors = 0;   // walkers on a built cell
    int most_on_green = 0;          // walkers on a flat cell nobody can walk (green, water)
};

// Every tick, every person the mover walks: where he is and how he got there. A
// stride moves a few pixels; a set (an errand's end, an order's "step inside", a
// set-down, a pocket hop) moves more than `stride_px` on an axis.
inline Walked walk_and_watch(World& w, int ticks_wanted) {
    Walked r;
    r.wrong_at_load = cells_read_wrong(w);
    w.scheduler().set_speed_level(1);
    const int stride_px = 12 * w.scheduler().tick_scale() + 4;
    struct Spot {
        bool on = false, walk = false, built = false;
        int col = 0, row = 0, wx = 0, wy = 0;
    };
    std::vector<Spot> prev;
    while (r.ticks < ticks_wanted) {
        r.ticks += w.advance(w.scheduler().tick_seconds());
        const auto& all = w.entities().all();
        if (prev.size() != all.size()) prev.assign(all.size(), Spot{});
        int indoors = 0, on_green = 0, walkers = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            Spot now;
            if (e.kind == EntityKind::Person && e.on_map() &&
                w.movement().walk_probe(i).has_agent) {
                if (const Cell* c = w.grid()->at(e.fine_col, e.fine_row)) {
                    now.on = true;
                    now.walk = city_walkable(w, *c);
                    now.built = c->type != 0;
                    now.col = e.fine_col;
                    now.row = e.fine_row;
                    now.wx = e.fine_col * 96 + e.sub_x;
                    now.wy = e.fine_row * 96 + e.sub_y;
                }
            }
            const Spot was = prev[i];
            prev[i] = now;
            if (!now.on) continue;
            ++walkers;
            if (now.built) ++indoors;
            if (!now.walk && !now.built) ++on_green;
            if (!was.on) continue;
            const int ax = now.wx > was.wx ? now.wx - was.wx : was.wx - now.wx;
            const int ay = now.wy > was.wy ? now.wy - was.wy : was.wy - now.wy;
            const bool stride = ax <= stride_px && ay <= stride_px;
            const bool changed = now.col != was.col || now.row != was.row;
            if (!changed) {
                if ((ax != 0 || ay != 0) && stride && now.built) ++r.indoor_strides;
                continue;
            }
            if (stride) {
                ++r.strides;
                if (!now.walk) ++r.strides_in;
            } else if (now.built && !was.built) {
                ++r.set_in;
            } else if (!now.built && was.built) {
                ++r.set_out;
            } else if (now.walk && was.walk) {
                ++r.hops;
            }
        }
        r.most_indoors = std::max(r.most_indoors, indoors);
        r.most_on_green = std::max(r.most_on_green, on_green);
        r.last_indoors = indoors;
        r.walkers = walkers;
    }
    r.wrong_at_end = cells_read_wrong(w);
    return r;
}

inline void expect_walks_keep_to_the_street(World& w, const char* label) {
    const Walked r = walk_and_watch(w, 2000);
    std::printf("  [%s] %d ticks, %d walkers: cells read wrong %d at load, %d at the end\n", label,
                r.ticks, r.walkers, r.wrong_at_load, r.wrong_at_end);
    std::printf("    strides across a cell edge %lld, onto a cell nobody can walk %lld\n", r.strides,
                r.strides_in);
    std::printf("    set indoors %lld, set outdoors %lld, pavement hops %lld, strides inside a "
                "built cell %lld\n",
                r.set_in, r.set_out, r.hops, r.indoor_strides);
    std::printf("    walkers on a built cell: most %d, last %d; on a green or water cell: most %d\n",
                r.most_indoors, r.last_indoors, r.most_on_green);
    EXPECT_EQ(r.wrong_at_load, 0);   // cause 1
    EXPECT_EQ(r.wrong_at_end, 0);
    EXPECT_EQ(r.strides_in, 0);      // cause 2
    EXPECT_EQ(r.most_on_green, 0);
    EXPECT(r.strides > 10000);       // the run did walk
    EXPECT(r.most_indoors > 0);      // and the people indoors are on built cells
}

// ---------------------------------------------------------------------------
// Part 2: the frame.

struct Banks {
    std::optional<goc::assets::Palette> pal;
    std::optional<goc::assets::TileBank> atlas;
    std::optional<goc::assets::LocationsDat> tpl;
    std::optional<goc::assets::FurnitureBank> furn;
    std::optional<goc::assets::PeopleBank> people;
    bool ok = false;
};

inline Banks& banks() {
    static Banks b = [] {
        Banks x;
        const fs::path root(GOC_GAME_ROOT);
        x.pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
        if (!x.pal) return x;
        x.atlas = goc::assets::TileBank::load_locations(
            (root / "Graphics" / "Map Graphics" / "locations.tyl").string(), *x.pal);
        x.tpl = goc::assets::LocationsDat::load(
            (root / "Graphics" / "Map Graphics" / "locations.dat").string());
        x.furn = goc::assets::FurnitureBank::load(
            (root / "Graphics" / "VehicleAndStreetFurnitureSprites.dat").string(), *x.pal);
        x.people = goc::assets::PeopleBank::load(
            (root / "Graphics" / "PeopleSprites.dat").string(), *x.pal);
        x.ok = x.atlas && x.tpl && x.furn && x.people;
        return x;
    }();
    return b;
}

// The street view of `store`, centred on a cell.
inline goc::present::Framebuffer frame(const World& w, const EntityStore& store, bool cutaway,
                                       int fc, int fr, int width = 640, int height = 480) {
    Banks& b = banks();
    goc::present::IsoView view(*w.grid(), *b.atlas, *b.tpl);
    view.set_furniture(&*b.furn);
    view.set_people(&*b.people);
    view.set_entities(&store);
    view.set_cutaway(cutaway);
    goc::present::Camera cam;
    cam.set_zoom(1.0f);
    int sx, sy;
    goc::present::IsoView::cell_to_iso(fc, fr, sx, sy);
    cam.set_focus(static_cast<float>(sx + 48), static_cast<float>(sy + 16));
    goc::present::Framebuffer fb;
    fb.w = width;
    fb.h = height;
    fb.px.assign(static_cast<std::size_t>(width) * height, goc::assets::Rgba{10, 12, 18, 255});
    view.render(fb, cam);
    return fb;
}

inline std::size_t diff_px(const goc::present::Framebuffer& a, const goc::present::Framebuffer& b) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < a.px.size(); ++i)
        if (a.px[i].r != b.px[i].r || a.px[i].g != b.px[i].g || a.px[i].b != b.px[i].b) ++n;
    return n;
}

inline bool indoors(const World& w, const Entity& e) {
    if (e.kind != EntityKind::Person || !e.on_map()) return false;
    const Cell* c = w.grid()->at(e.fine_col, e.fine_row);
    return c && c->type != 0;
}

// The block of the report's look: Scene1 as loaded, the arcaded building whose
// cells (76..78, 73) hold five residents, in the cut-away band of a view centred
// on (80, 71).
constexpr int kViewCol = 80, kViewRow = 71;

// A person of the scene with art to draw, by class.
inline const Entity* drawable(const World& w, int tag) {
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.raw_tag == tag &&
            banks().people->valid_row(e.sprite_row) && banks().people->valid_anim(e.anim_id))
            return &e;
    return nullptr;
}

inline Entity put(Entity e, int col, int row, int sub_x, int sub_y) {
    e.fine_col = static_cast<std::uint16_t>(col);
    e.fine_row = static_cast<std::uint16_t>(row);
    e.sub_x = static_cast<std::int8_t>(sub_x);
    e.sub_y = static_cast<std::int8_t>(sub_y);
    e.alive = true;
    e.aboard = false;
    e.custody = false;
    return e;
}

}  // namespace u3_test

// Causes 1 and 2, Scene1 in a fresh World.
GOC_TEST(u3_walkers_keep_to_the_street_scene1) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(load_scene(w, "Scene1"));
    expect_walks_keep_to_the_street(w, "Scene1");
}

// A generated city in a fresh World.
GOC_TEST(u3_walkers_keep_to_the_street_generated_city) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(load_city(w, 7));
    expect_walks_keep_to_the_street(w, "city 7");
}

// The menu's New Game: a generated city loaded into the World that booted Scene1.
// the case (f1f61ab2): before it 4276 of the 32000 cells read Scene1's map.
GOC_TEST(u3_walkers_keep_to_the_street_city_after_scene1) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;
    EXPECT(load_scene(w, "Scene1"));
    for (int i = 0; i < 20; ++i) w.advance(0.25);
    EXPECT(load_city(w, 7));
    expect_walks_keep_to_the_street(w, "city 7 after Scene1");
}

// A GOCS save loaded after another city: the scene is rebuilt and the snapshot
// applied over it, in a World that walked a generated city.
GOC_TEST(u3_walkers_keep_to_the_street_save_after_another_city) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const std::string path = goctest::temp_fixture("goc_u3_scene1");
    {
        World made;
        EXPECT(load_scene(made, "Scene1"));
        for (int i = 0; i < 300; ++i) made.advance(made.scheduler().tick_seconds());
        EXPECT(goc::core::save_world_state(made, "Scene1", path));
    }
    World w;
    EXPECT(load_city(w, 7));
    for (int i = 0; i < 20; ++i) w.advance(0.25);
    EXPECT(load_scene(w, "Scene1"));
    EXPECT(goc::core::load_world_state(w, "Scene1", path));
    std::error_code ec;
    fs::remove(path, ec);
    expect_walks_keep_to_the_street(w, "Scene1 save after city 7");
}

// U3-1, the report. Retail's populate 0x5C2C30 makes no render entry for a person
// on a built cell: branch A (cell vt+0x20 > 0, @0x5C3007) walks the cell's chain
// for subtypes 9 / 10 / 6 and the exterior decals only and returns (@0x5C3175).
// 0x5C7430 draws from that chain only the interior decals (L745-752). The recode
// drew everyone on a cut cell after the cell's levels: the residents of the
// arcaded building stood painted over its ground floor.
GOC_TEST(u3_people_indoors_are_not_drawn) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(banks().ok);
    if (!banks().ok) return;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    // The same people, the ones indoors without their art.
    EntityStore no_art;
    int in_the_building = 0, indoors_all = 0;
    for (Entity e : w.entities().all()) {
        if (indoors(w, e)) {
            ++indoors_all;
            if (e.fine_row == 73 && e.fine_col >= 76 && e.fine_col <= 78) ++in_the_building;
            e.sprite_row = 0xFFFF;
        }
        no_art.add(e);
    }
    EXPECT_EQ(in_the_building, 5);
    EXPECT(indoors_all > 1000);
    for (const bool cut : {true, false}) {
        const std::size_t d = diff_px(frame(w, w.entities(), cut, kViewCol, kViewRow, 900, 700),
                                      frame(w, no_art, cut, kViewCol, kViewRow, 900, 700));
        std::printf("  cut-away %d: %zu px of people who are indoors\n", cut ? 1 : 0, d);
        EXPECT_EQ(d, std::size_t{0});
    }
}

// U3-1: one man, cell by cell round the same building, at the cell centre and in
// its front half (where a one-level built cell's own art does not cover him). He
// shows on flat cells and on no built cell, cut-away or not.
GOC_TEST(u3_a_man_shows_on_flat_cells_only) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(banks().ok);
    if (!banks().ok) return;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    const Entity* man = drawable(w, 16);
    EXPECT(man != nullptr);
    if (!man) return;
    for (const bool cut : {true, false}) {
        int flat = 0, flat_shown = 0, low = 0, low_shown = 0, tall = 0, tall_shown = 0;
        for (int row = 70; row <= 75; ++row)
            for (int col = 75; col <= 81; ++col)
                for (const int front : {0, 1}) {
                    const Cell* c = w.grid()->at(col, row);
                    if (!c) continue;
                    Entity e = put(*man, col, row, front ? 20 : 48, front ? 76 : 48);
                    EntityStore with, without;
                    with.add(e);
                    e.sprite_row = 0xFFFF;
                    without.add(e);
                    const bool shown = diff_px(frame(w, with, cut, 79, 72),
                                               frame(w, without, cut, 79, 72)) > 0;
                    int& n = c->type == 0 ? flat : c->levels.size() <= 1 ? low : tall;
                    int& s = c->type == 0 ? flat_shown : c->levels.size() <= 1 ? low_shown : tall_shown;
                    ++n;
                    if (shown) ++s;
                }
        std::printf("  cut-away %d: shown on flat cells %d of %d, one-level built %d of %d, "
                    "taller built %d of %d\n",
                    cut ? 1 : 0, flat_shown, flat, low_shown, low, tall_shown, tall);
        EXPECT(flat_shown > 0);
        EXPECT(low > 0);
        EXPECT(tall > 0);
        EXPECT_EQ(low_shown, 0);
        EXPECT_EQ(tall_shown, 0);
    }
}

// U3-2. Retail picks a built cell's ground-floor grid from the cell alone:
// 0x5C7430 L455-459 takes the two extra grids of the 52-byte record when
// cell+0x38 bit 14 is set (0x529110) and the works state +0x38 & 7 (vt+0xC8,
// 0x5268B0) is 1 or 2. Bit 14 is set by the fire's block notify 0x528170
// (@0x5281A4) and cleared when works end (0x529120(0), four callers). No person
// code writes either: the vt+204 calls of 0x5DE990 / 0x5DF4C0 / 0x5E03A0 are on
// the person, not on a cell. The recode keyed those grids, the furnished floor
// 540 and the ground-cut room on who stood on the cell, so a man indoors still
// changed his building after U3-1 took his own art off it.
GOC_TEST(u3_people_indoors_leave_the_frame_as_it_is) {
    using namespace u3_test;
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(banks().ok);
    if (!banks().ok) return;
    World w;
    EXPECT(load_scene(w, "Scene1"));
    // Scene1 as loaded, and the same with nobody indoors.
    EntityStore outdoors;
    for (Entity e : w.entities().all()) {
        if (indoors(w, e)) e.custody = true;
        outdoors.add(e);
    }
    for (const bool cut : {true, false}) {
        const std::size_t d = diff_px(frame(w, w.entities(), cut, kViewCol, kViewRow, 900, 700),
                                      frame(w, outdoors, cut, kViewCol, kViewRow, 900, 700));
        std::printf("  cut-away %d: the people indoors change %zu px\n", cut ? 1 : 0, d);
        EXPECT_EQ(d, std::size_t{0});
    }
    // A resident, a hood standing and walking, and a car, on each built cell round
    // the building: the frame is the empty street's.
    const Entity* resident = drawable(w, 16);
    const Entity* hood = drawable(w, 29);
    const Entity* car = nullptr;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13) {
            car = &e;
            break;
        }
    EXPECT(resident != nullptr);
    EXPECT(hood != nullptr);
    EXPECT(car != nullptr);
    if (!resident || !hood || !car) return;
    Entity walking = *hood;
    walking.action = static_cast<std::uint8_t>(goc::data::PersonAction::Walk);
    Entity standing = *hood;
    standing.action = static_cast<std::uint8_t>(goc::data::PersonAction::Stand);
    const Entity cast[4] = {*resident, standing, walking, *car};
    EntityStore none;
    for (const bool cut : {true, false}) {
        const auto empty = frame(w, none, cut, 79, 72);
        int built = 0, changed = 0, flat_changed = 0;
        for (int row = 70; row <= 75; ++row)
            for (int col = 75; col <= 81; ++col) {
                const Cell* c = w.grid()->at(col, row);
                if (!c) continue;
                for (const Entity& who : cast) {
                    EntityStore one;
                    one.add(put(who, col, row, 48, 48));
                    const bool moved = diff_px(empty, frame(w, one, cut, 79, 72)) > 0;
                    if (c->type == 0) {
                        if (moved) ++flat_changed;
                    } else {
                        ++built;
                        if (moved) ++changed;
                    }
                }
            }
        std::printf("  cut-away %d: %d of %d placements on built cells change the frame "
                    "(%d on flat cells do)\n",
                    cut ? 1 : 0, changed, built, flat_changed);
        EXPECT(built > 0);
        EXPECT(flat_changed > 0);
        EXPECT_EQ(changed, 0);
    }
}
