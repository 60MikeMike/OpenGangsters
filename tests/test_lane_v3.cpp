// (wave 38, 2026-11-20): ASSETS-B (0x4B4500's bands 1 / 2), GEN-ROSTER-B (the
// generated roster men's own 0x460640 draws and the blob's face word).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/keeper_attitudes.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::GangDef;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool v3_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> v3_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// The gang's racket shops the keeper pass reads: its own master, type 1..11, a class-15
// keeper, inside a turf block's inner 3x3.
std::vector<Cell*> v3_keeper_shops(CityGrid& grid, std::size_t g) {
    std::vector<Cell*> out;
    for (Cell& c : grid.cells_mutable()) {
        if (c.racket_gang != static_cast<int>(g) || c.master_col != 0xFFFF) continue;
        if (c.type < 1 || c.type > 11 || !goc::core::keeper_is_class15(c)) continue;
        const int r = static_cast<int>(c.fine_row % 5), k = static_cast<int>(c.fine_col % 5);
        if (r < 1 || r > 3 || k < 1 || k > 3) continue;
        const auto* cl = grid.block_claims(c.fine_col / 5u, c.fine_row / 5u);
        if (!cl || (*cl)[g] == 0) continue;
        out.push_back(&c);
    }
    return out;
}

int cheb(const Cell& a, int col, int row) {
    return std::max(std::abs(static_cast<int>(a.fine_col) - col),
                    std::abs(static_cast<int>(a.fine_row) - row));
}

}  // namespace

// ASSETS-B (1): 0x4B4500 @0x4B479F / @0x4B4826. With a counted keeper and +0x4BA 1 (2), the
// pass plants Torch (28) (Bomb (25)) orders while its 200 x 160 bitmap holds a bit: each at
// a random bit (0x414140, rand(0x137) % count), the +-5 square round it cleared (0x413090),
// the point walked off the gangs' premises (0x60DCC0). Two keepers more than 5 cells apart
// give two orders; one within 5 of the first is cleared with it. Band 0 keeps its Intimidate
// tours. Red before: bands 1 / 2 planted nothing.
GOC_TEST(v3_keeper_pass_bands_plant_torch_and_bomb) {
    if (!v3_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int band = 1; band <= 2; ++band) {
        auto w = v3_scene1();
        EXPECT(w.has_value());
        if (!w || !w->grid()) return;
        wire_app_crime_table(*w);
        wire_app_economics_table(*w);
        CityGrid& grid = const_cast<CityGrid&>(*w->grid());
        const std::size_t g = 1;
        const auto shops = v3_keeper_shops(grid, g);
        EXPECT(shops.size() >= 2u);
        if (shops.size() < 2) return;
        Cell* a = shops[0];
        Cell* b = nullptr;   // more than 5 cells off a
        Cell* near = nullptr;   // within 5 of a
        for (Cell* s : shops)
            if (s != a && cheb(*a, s->fine_col, s->fine_row) > 5) {
                b = s;
                break;
            }
        EXPECT(b != nullptr);
        if (!b) return;
        for (Cell* s : shops)   // whichever is drawn first, a and it go together
            if (s != a && s != b && cheb(*a, s->fine_col, s->fine_row) <= 5 &&
                cheb(*b, s->fine_col, s->fine_row) > 5) {
                near = s;
                break;
            }
        for (Cell& c : grid.cells_mutable())
            for (std::size_t k = 0; k < 4; ++k) {
                c.occ_hostility[k] = 100;
                c.occ_fear[k] = 100;
            }
        GangDef& gd = const_cast<GangDef&>(w->gangs()[g]);
        gd.profile[6] = static_cast<std::uint8_t>(band);
        const OrderKind want = band == 1 ? OrderKind::TorchBusiness : OrderKind::BombBusiness;
        // One counted keeper: one order, near him.
        a->occ_hostility[g] = 250;
        a->occ_fear[g] = 0;
        std::vector<Order> orders;
        EXPECT_EQ(w->debug_ai_keeper_pass(g, &orders), 1);
        std::printf("  band %d: one keeper (%u,%u) -> %zu orders", band, a->fine_col,
                    a->fine_row, orders.size());
        for (const Order& o : orders)
            std::printf(" [kind %d at (%u,%u)]", static_cast<int>(o.kind), o.dest_col,
                        o.dest_row);
        std::printf("\n");
        EXPECT_EQ(orders.size(), 1u);
        for (const Order& o : orders) {
            EXPECT(o.kind == want);
            EXPECT(cheb(*a, o.dest_col, o.dest_row) <= 30);
            // 0x60DCC0's point: no gang man runs the cell there.
            const Cell* t = grid.at(o.dest_col, o.dest_row);
            EXPECT(t != nullptr);
            if (t && t->master_col != 0xFFFF)
                t = grid.at(t->master_col, t->master_row);
            if (t) EXPECT(t->runner_gang < 0);
        }
        // Two keepers more than 5 apart (and one within 5 of the first, if any): two orders.
        b->occ_hostility[g] = 250;
        b->occ_fear[g] = 0;
        int counted = 2;
        if (near) {
            near->occ_hostility[g] = 250;
            near->occ_fear[g] = 0;
            ++counted;
        }
        orders.clear();
        EXPECT_EQ(w->debug_ai_keeper_pass(g, &orders), counted);
        std::printf("  band %d: %d keepers -> %zu orders\n", band, counted, orders.size());
        EXPECT_EQ(orders.size(), 2u);
        for (const Order& o : orders) EXPECT(o.kind == want);
        // No man in the plan: the draws run, nothing is planted.
        orders.clear();
        EXPECT_EQ(w->debug_ai_keeper_pass(g, &orders, 0), counted);
        EXPECT_EQ(orders.size(), 0u);
        // Band 0: the Intimidate tours, as W1 ported.
        gd.profile[6] = 0;
        orders.clear();
        EXPECT_EQ(w->debug_ai_keeper_pass(g, &orders), counted);
        EXPECT(!orders.empty());
        for (const Order& o : orders) EXPECT(o.kind == OrderKind::IntimidatePerson);
    }
}

// ---- GEN-ROSTER-B (GOCS v91) -------------------------------------------------------------

namespace {

struct V3GenFixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

V3GenFixture& v3_gen_fixture() {
    static V3GenFixture f = [] {
        V3GenFixture x;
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
        x.ok = x.names.has_value();
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> v3_gen(const goc::core::CityGenParams& p) {
    V3GenFixture& f = v3_gen_fixture();
    if (!f.ok) return std::nullopt;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                    f.ver_pool, f.hor_pool, nullptr);
}

bool v3_install(World& w, const goc::core::CityGenParams& p) {
    auto r = v3_gen(p);
    if (!r) return false;
    w.set_names(&*v3_gen_fixture().names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

bool v3_roster_man(const Entity& e) {
    return e.kind == EntityKind::Person && e.gang >= 0 && e.source_section >= 6 &&
           e.source_section <= 9 && e.raw_tag != 31;
}

}  // namespace

// GEN-ROSTER-B (1): every generated roster man (v74, v73, the crew) runs 0x460640 (through
// 0x495A00 / 0x6F1BE0 / 0x6F1CD0), whose loop ends each k with 0x5A43B0(k, vt+0x78(k)): the
// +0x20 byte from the bytes just drawn (0x49B4A0 on the 0x284 v74, 0x6F9720 on the 0xCC
// hoods), before the HOOD pair overwrites the hostility and fear. The commands' draws are
// unchanged (they come first), so their identities match the pre-v91 generator's. Red
// before: every roster man's +0x20 was 0.
GOC_TEST(v3_generated_roster_men_take_their_own_460640_draws) {
    goc::core::CityGenParams p;
    p.seed = 7;
    auto r = v3_gen(p);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::CityGenParams p0 = p;
    p0.generator_pre_v91 = true;
    auto r0 = v3_gen(p0);
    EXPECT(r0.has_value());
    if (!r0) return;
    EXPECT_EQ(r->entities.size(), r0->entities.size());
    int men = 0, drawn = 0, men0 = 0, zero0 = 0, commands_same = 0, commands = 0;
    for (std::size_t i = 0; i < r->entities.size() && i < r0->entities.size(); ++i) {
        const Entity& e = r->entities[i];
        const Entity& e0 = r0->entities[i];
        if (e.kind == EntityKind::Person && e.raw_tag == 31 && e.gang >= 0 &&
            e.source_section >= 6 && e.source_section <= 9) {
            ++commands;
            if (e.first_name == e0.first_name && e.second_name == e0.second_name &&
                e.attitude_fear == e0.attitude_fear)
                ++commands_same;
            for (std::size_t k = 0; k < 4; ++k)
                EXPECT_EQ(static_cast<int>(e.attitude_crime[k]), 0);
        }
        if (v3_roster_man(e)) {
            ++men;
            bool any = false;
            for (std::size_t k = 0; k < 4; ++k) any = any || e.attitude_crime[k] != 0;
            if (any) ++drawn;
        }
        if (v3_roster_man(e0)) {
            ++men0;
            bool none = true;
            for (std::size_t k = 0; k < 4; ++k) none = none && e0.attitude_crime[k] == 0;
            if (none) ++zero0;
        }
    }
    std::printf("  %d roster men, %d with a +0x20 draw; pre-v91 %d / %d zero; commands %d / %d"
                " unchanged\n", men, drawn, zero0, men0, commands_same, commands);
    EXPECT(men > 0);
    EXPECT_EQ(drawn, men);
    EXPECT_EQ(zero0, men0);
    EXPECT_EQ(commands_same, commands);
}

// GEN-ROSTER-B (2): 0x6CBE10's named arm copies the blob's face word a2 + 12 onto the human
// command's +0x24 bits 0..14 (masks 0x3F / 0xC0 / 0x700 / 0x800 / 0x7000). Red before: the
// command's face word stayed 0.
GOC_TEST(v3_human_command_takes_the_blob_face_word) {
    goc::core::CityGenParams p;
    p.seed = 7;
    p.leader.first = "Vito";
    p.leader.last = "Fresco";
    p.leader.face = 0x5A5A5u;   // bits over 14 are not the blob's to write
    World w;
    if (!v3_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    std::size_t human = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { human = g; break; }
    const std::uint32_t b1 = w.designated_boss_index1(human);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    const Entity& hc = w.entities().all()[b1 - 1];
    std::printf("  human command #%u face 0x%X\n", b1, hc.face_bits);
    EXPECT_EQ(hc.face_bits & 0x7FFFu, 0x5A5A5u & 0x7FFFu);
    EXPECT_EQ(hc.face_bits & ~0x7FFFu, 0u);
    // The pre-v91 generator leaves it.
    goc::core::CityGenParams p0 = p;
    p0.generator_pre_v91 = true;
    World w0;
    EXPECT(v3_install(w0, p0));
    const std::uint32_t c1 = w0.designated_boss_index1(human);
    EXPECT(c1 != 0);
    if (c1 != 0) EXPECT_EQ(w0.entities().all()[c1 - 1].face_bits, 0u);
}

// GOCS v91: a "New City" save stamped v89 / v90 reads as the pre-v91 generator's
// (regen_pre_v91; not pre-v88) and loads onto that generator's city; a v91 save does not.
GOC_TEST(v3_v90_generated_city_save_loads) {
    goc::core::CityGenParams p;
    p.seed = 4244;
    p.generator_pre_v91 = true;
    World w;
    if (!v3_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const std::string tmp = goctest::temp_fixture("goc_v3_v90_city");
    for (const std::uint32_t v : {89u, 90u}) {
        EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
        {
            std::ifstream f(tmp, std::ios::binary);
            std::vector<char> b{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
            f.close();
            EXPECT(goctest::downgrade_gocs_image(b, v));
            std::ofstream(tmp, std::ios::binary | std::ios::trunc)
                .write(b.data(), static_cast<std::streamsize>(b.size()));
        }
        goc::core::SaveGenIdentity gi;
        EXPECT(goc::core::peek_generation_identity(tmp, &gi));
        EXPECT_EQ(gi.version, v);
        EXPECT(goc::core::regen_pre_v91(gi));
        EXPECT(!goc::core::regen_pre_v88(gi));
        goc::core::CityGenParams p2;
        p2.seed = 4244;
        p2.generator_pre_v88 = goc::core::regen_pre_v88(gi);
        p2.generator_pre_v91 = goc::core::regen_pre_v91(gi);
        World w2;
        EXPECT(v3_install(w2, p2));
        w2.set_ticks_per_week(400);
        EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
        int crime = 0;
        for (const Entity& e : w2.entities().all())
            if (v3_roster_man(e))
                for (const std::uint8_t c : e.attitude_crime) crime += c;
        std::printf("  v%u: loaded, roster +0x20 sum %d\n", v, crime);
        EXPECT_EQ(crime, 0);
    }
    goc::core::CityGenParams p3;
    p3.seed = 4244;
    World w3;
    EXPECT(v3_install(w3, p3));
    w3.set_ticks_per_week(400);
    EXPECT(goc::core::save_world_state(w3, "New City #4244", tmp));
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, goc::core::current_save_version());
    EXPECT(!goc::core::regen_pre_v91(gi));
    std::error_code ec;
    fs::remove(tmp, ec);
}
