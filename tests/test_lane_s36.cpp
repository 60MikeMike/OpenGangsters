// (2026-11-18): SIM-EXTORT-RESIST - the shopkeepers' attitude writers retail runs
// and the recode lacked (b.1, S36).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/fire/fire_system.h"
#include "core/map/gang_host.h"
#include "core/map/city_gen.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool s36_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<std::vector<goc::data::Section>> s36_sections(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"), std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

void s36_roll_weeks(World& w, int n) {
    for (int i = 0; i < n; ++i) {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 100000) w.advance(0.002);
    }
}

// A business master whose vt+0xA8 occupier is a class-15 shopkeeper (the order system's
// cell_occupier classification).
bool s36_keeper(const Cell& c) {
    if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) return false;
    int g = c.runner_gang;
    if (g < 0 && c.premises && c.premises->ill_type <= 14) g = c.premises->owner_gang;
    return g < 0 && c.occupied != 0;
}

// The four section-5 L1 class-24 records (the priests), in store order.
std::vector<const Entity*> s36_priests(const World& w) {
    std::vector<const Entity*> out;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Building && e.raw_tag == 24) out.push_back(&e);
    return out;
}

// The priests' +0x70/+0x72 cells in Scene1 (s36_scene1_priests_carry_their_cells_and_opinions).
constexpr int kS36Anchor[4][2] = {{118, 12}, {173, 82}, {123, 147}, {53, 82}};

bool s36_in_range(int i, int x, int y) {
    return std::abs(x - kS36Anchor[i][0]) <= 50 && std::abs(y - kS36Anchor[i][1]) <= 50;
}

}  // namespace

// S36: the priests' load. Retail's four class-24 priests 16281-16284 (the
// 0x660B70 +0x4 list, C18b OP patch at counters 12-15) stood at +0x70/+0x72 (118,12),
// (173,82), (123,147), (53,82) with hostility toward g0..g3 47/142/206/196,
// 60/138/173/179, 74/251/174/141, 107/168/218/178 and fear 8/74/33/53, 56/45/104/77,
// 59/110/23/8, 18/52/116/72. Scene1's section-5 L1 records carry the same cells (the Pos6
// read by 0x468BE0 -> 0x6062F0) and the same bytes (the M base, stream +14 / +18) but one
// pair: 16281's toward g1 is authored 178 / 68, where C18b read 142 / 74 at counter 12 (a
// retail writer of a priest's bytes before counter 12 is not established).
GOC_TEST(s36_scene1_priests_carry_their_cells_and_opinions) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    const auto pr = s36_priests(w);
    EXPECT_EQ(static_cast<int>(pr.size()), 4);
    if (pr.size() != 4) return;
    const int host[4][4] = {{47, 178, 206, 196}, {60, 138, 173, 179}, {74, 251, 174, 141},
                            {107, 168, 218, 178}};
    const int fear[4][4] = {{8, 68, 33, 53}, {56, 45, 104, 77}, {59, 110, 23, 8},
                            {18, 52, 116, 72}};
    for (std::size_t i = 0; i < 4; ++i) {
        const Entity& p = *pr[i];
        std::printf("  priest %u at (%u,%u) anchor (%d,%d) h %u %u %u %u f %u %u %u %u\n", p.id,
                    p.fine_col, p.fine_row, p.anchor_col, p.anchor_row,
                    p.attitude_hostility[0], p.attitude_hostility[1], p.attitude_hostility[2],
                    p.attitude_hostility[3], p.attitude_fear[0], p.attitude_fear[1],
                    p.attitude_fear[2], p.attitude_fear[3]);
        EXPECT_EQ(static_cast<int>(p.id), 16281 + static_cast<int>(i));
        EXPECT_EQ(static_cast<int>(p.anchor_col), kS36Anchor[i][0]);
        EXPECT_EQ(static_cast<int>(p.anchor_row), kS36Anchor[i][1]);
        for (std::size_t g = 0; g < 4; ++g) {
            EXPECT_EQ(static_cast<int>(p.attitude_hostility[g]), host[i][g]);
            EXPECT_EQ(static_cast<int>(p.attitude_fear[g]), fear[i][g]);
        }
    }
}

// S36 (C18b.1 writer 1): the rollover's opinion spread 0x4692D0 (vt+0x50 of the class-24
// priests, 0x660B70 @0x660BD1). A shopkeeper within +/-50 cells of one priest only (16281,
// +0x70/+0x72 (118,12), hostility 47/178/206/196) is set to 0/255/200/100 and takes, at the
// rollover, hostility[g] += (priest[g] - keeper[g]) / 10 with C truncation (@0x4693B5 idiv):
// +4, -7 (-77 / 10), +0 (6 / 10), +9.
GOC_TEST(s36_priest_spread_pulls_a_keeper_toward_the_priest) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* k = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (!s36_keeper(c) || c.racket_gang >= 0 || c.type < 1 || c.type > 10) continue;
        if (!s36_in_range(0, c.fine_col, c.fine_row)) continue;
        bool other = false;
        for (int i = 1; i < 4; ++i) other = other || s36_in_range(i, c.fine_col, c.fine_row);
        if (other) continue;
        k = &c;
        break;
    }
    EXPECT(k != nullptr);
    if (!k) return;
    const std::uint8_t set[4] = {0, 255, 200, 100};
    for (std::size_t g = 0; g < 4; ++g) k->occ_hostility[g] = set[g];
    s36_roll_weeks(w, 1);
    std::printf("  keeper (%u,%u): racket %d, hostility %u %u %u %u\n", k->fine_col, k->fine_row,
                k->racket_gang, k->occ_hostility[0], k->occ_hostility[1], k->occ_hostility[2],
                k->occ_hostility[3]);
    EXPECT_EQ(static_cast<int>(k->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(k->occ_hostility[0]), 4);
    EXPECT_EQ(static_cast<int>(k->occ_hostility[1]), 248);
    EXPECT_EQ(static_cast<int>(k->occ_hostility[2]), 200);
    EXPECT_EQ(static_cast<int>(k->occ_hostility[3]), 109);
}

// S36 (C18b.1 writer 2): the violence cascade 0x4DE430's walk (the Torch exec 0x4D3AB0 calls
// it at 200, @0x4DE8E4 is the 0x5A2AE0 return) visits the inner 3x3 cells of every block in
// range. A type-3/9 part answers for its master (the 0x781260 part's vt+0x20 / vt+0xA8 /
// vt+0xB0 forward to +0x6C), so the master's class-15 keeper takes the fear add (8 * a2 / 100
// toward a perp whose gang does not hold the racket) and the hostility add (8 * a2 / 100 toward
// every gang claiming the walked block, 0x5A2AE0) once per walked cell of his shop. The recode
// booked the master cell alone.
GOC_TEST(s36_cascade_books_a_keeper_once_per_walked_cell_of_his_shop) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    Cell* m = nullptr;
    int n = 0;
    for (Cell& c : grid->cells_mutable()) {
        if (!s36_keeper(c) || (c.type != 3 && c.type != 9) || c.racket_gang == 2) continue;
        const int bx = c.fine_col / 5, by = c.fine_row / 5;
        const int sx = c.fine_col % 5, sy = c.fine_row % 5;
        if (sx < 1 || sx > 3 || sy < 1 || sy > 3) continue;
        int cells = 0;
        for (int y = 1; y <= 3; ++y)
            for (int x = 1; x <= 3; ++x) {
                const Cell* p = grid->at(static_cast<std::uint32_t>(bx * 5 + x),
                                         static_cast<std::uint32_t>(by * 5 + y));
                if (!p || p->type != c.type) continue;
                if (p == &c || (p->master_col == c.fine_col && p->master_row == c.fine_row))
                    ++cells;
            }
        if (cells >= 2) {
            m = &c;
            n = cells;
            break;
        }
    }
    EXPECT(m != nullptr);
    if (!m) return;
    auto* claims = grid->block_claims_mutable(m->fine_col / 5u, m->fine_row / 5u);
    EXPECT(claims != nullptr);
    if (!claims) return;
    (*claims)[1] = 1;
    m->occ_hostility[1] = 100;
    m->occ_fear[2] = 50;
    goc::core::FireContext fc;
    fc.grid = grid;
    goc::core::FireSystem::CascadeVictim v;
    v.cls = 15;   // a keeper victim with no attitude cell: the walk alone
    v.fine_col = m->fine_col;
    v.fine_row = m->fine_row;
    goc::core::FireSystem::violence_cascade(fc, 2, 200, v, true);
    std::printf("  keeper (%u,%u), %d cells of his shop walked: hostility g1 %u, fear g2 %u\n",
                m->fine_col, m->fine_row, n, m->occ_hostility[1], m->occ_fear[2]);
    EXPECT_EQ(static_cast<int>(m->occ_hostility[1]), 100 + 16 * n);
    EXPECT_EQ(static_cast<int>(m->occ_fear[2]), 50 + 16 * n);
}

// S36 (C18b.1 writer 3): the weekly cell tick's racket stanza 0x527640 (called first by the
// business-master weekly 0x6272B0, from the 0x557A40 block walk of the rollover; the order
// flags clear 0x663A00 runs after it). A class-15 keeper whose cell has a racket owner and
// whose order flags (vt+0x88) have neither bit 0 (a collector served it) nor bit 3 (short /
// refused) loses 5 fear of the owner (0x5A2BB0(owner, -5)); a served or refused cell keeps it.
GOC_TEST(s36_unserved_racket_keeper_loses_five_fear_a_week) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    std::size_t h = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) h = g;
    w.advance(0.002);   // the order system's first tick has run (its weekly flag clear)
    auto* grid = const_cast<CityGrid*>(w.grid());
    std::vector<Cell*> k;
    for (Cell& c : grid->cells_mutable()) {
        if (!s36_keeper(c) || c.racket_gang >= 0 || !c.is_business()) continue;
        k.push_back(&c);
        if (k.size() == 3) break;
    }
    EXPECT_EQ(static_cast<int>(k.size()), 3);
    if (k.size() != 3) return;
    const std::uint8_t flags[3] = {0, 1, 8};
    for (std::size_t i = 0; i < 3; ++i) {
        k[i]->racket_gang = static_cast<std::int8_t>(h);
        k[i]->racket_level = 2;
        k[i]->occ_fear[h] = 100;
        k[i]->order_flags = flags[i];
    }
    s36_roll_weeks(w, 1);
    const int want[3] = {95, 100, 100};
    for (std::size_t i = 0; i < 3; ++i) {
        std::printf("  keeper (%u,%u) flags %u: racket %d, fear of g%zu %u\n", k[i]->fine_col,
                    k[i]->fine_row, flags[i], k[i]->racket_gang, h, k[i]->occ_fear[h]);
        EXPECT_EQ(static_cast<int>(k[i]->racket_gang), static_cast<int>(h));
        EXPECT_EQ(static_cast<int>(k[i]->occ_fear[h]), want[i]);
    }
}

// S36 / W19-8 (main's ruling): the racket-tier attitude drift is the business master's
// weekly cell tick 0x6272B0 (vt+0x18 of vt 0x780AC0, called only by the rollover's 0x557A40
// block walk, 0x65FA00 L433), so it books once a week: hostility toward the racket owner
// -16 at tier 0, +10 at tier 4 (block +0x79 + owner). The recode booked 7 x that (a "daily"
// reading). Two keepers outside every priest's +/-50 cells (no 0x4692D0 write) are put under
// the human's racket at the tiers Adjust Protection (0x4C9820) writes, served (flag 1, no
// 0x527640 fear decay - which touches fear only anyway).
GOC_TEST(s36_racket_tier_drift_books_once_a_week) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    w.set_ticks_per_week(200);
    w.scheduler().set_speed_level(0);
    std::size_t h = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) h = g;
    w.advance(0.002);
    auto* grid = const_cast<CityGrid*>(w.grid());
    std::vector<Cell*> k;
    for (Cell& c : grid->cells_mutable()) {
        if (!s36_keeper(c) || c.racket_gang >= 0 || !c.is_business()) continue;
        bool near = false;
        for (int i = 0; i < 4; ++i) near = near || s36_in_range(i, c.fine_col, c.fine_row);
        if (near) continue;
        bool same_block = false;
        for (const Cell* o : k)
            same_block = same_block || (o->fine_col / 5 == c.fine_col / 5 &&
                                        o->fine_row / 5 == c.fine_row / 5);
        if (same_block) continue;
        k.push_back(&c);
        if (k.size() == 2) break;
    }
    EXPECT_EQ(static_cast<int>(k.size()), 2);
    if (k.size() != 2) return;
    const std::uint8_t tier[2] = {0, 4};
    const std::uint8_t start[2] = {200, 100};
    for (std::size_t i = 0; i < 2; ++i) {
        k[i]->racket_gang = static_cast<std::int8_t>(h);
        k[i]->racket_level = tier[i];
        if (auto* t = grid->block_prot_levels_mutable(k[i]->fine_col / 5u, k[i]->fine_row / 5u))
            (*t)[h] = tier[i];
        k[i]->occ_hostility[h] = start[i];
        k[i]->order_flags = 1;
    }
    s36_roll_weeks(w, 1);
    const int want[2] = {184, 110};
    for (std::size_t i = 0; i < 2; ++i) {
        std::printf("  keeper (%u,%u) tier %u: racket %d, hostility toward g%zu %u -> %u\n",
                    k[i]->fine_col, k[i]->fine_row, tier[i], k[i]->racket_gang, h, start[i],
                    k[i]->occ_hostility[h]);
        EXPECT_EQ(static_cast<int>(k[i]->racket_gang), static_cast<int>(h));
        EXPECT_EQ(static_cast<int>(k[i]->occ_hostility[h]), want[i]);
    }
}

namespace {

std::vector<char> s36_read_file(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void s36_write_file(const std::string& p, const std::vector<char>& b) {
    std::ofstream o(p, std::ios::binary);
    o.write(b.data(), static_cast<std::streamsize>(b.size()));
}

std::uint32_t s36_stamp(const std::string& p) {
    const auto b = s36_read_file(p);
    std::uint32_t v = 0;
    if (b.size() >= 8) std::memcpy(&v, b.data() + 4, 4);
    return v;
}

Entity* s36_first_priest(World& w) {
    for (Entity& e : w.entities_mutable().all_mutable())
        if (e.kind == EntityKind::Building && e.raw_tag == 24) return &e;
    return nullptr;
}

}  // namespace

// GOCS v76: a class-24 record's +0x70/+0x72 cell rides the save (retail's
// class-24 save 0x468C30 writes it). An edited cell comes back from a v76 image; a v75 image
// keeps the scenario load's cell.
GOC_TEST(s36_savestate_v76_priest_anchor_ladder) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    Entity* p = s36_first_priest(w);
    EXPECT(p != nullptr);
    if (!p) return;
    EXPECT_EQ(static_cast<int>(p->anchor_col), 118);
    EXPECT_EQ(static_cast<int>(p->anchor_row), 12);
    p->anchor_col = 100;
    p->anchor_row = 20;
    const std::string tmp = goctest::temp_fixture("goc_s36_v76_anchor");
    EXPECT(goc::core::save_world_state(w, "Scene1", tmp));
    EXPECT_EQ(s36_stamp(tmp), 103u);   // the current stamp (v76 S36; chained to v103 at merge 45)
    {
        World w2;
        EXPECT(w2.load(*secs));
        EXPECT(goc::core::load_world_state(w2, "Scene1", tmp));
        const Entity* p2 = s36_first_priest(w2);
        EXPECT(p2 != nullptr);
        if (p2) {
            EXPECT_EQ(static_cast<int>(p2->anchor_col), 100);
            EXPECT_EQ(static_cast<int>(p2->anchor_row), 20);
        }
        int anchored = 0;
        for (const Entity& e : w2.entities().all())
            if (e.anchor_col != -1 || e.anchor_row != -1) ++anchored;
        EXPECT_EQ(anchored, 4);   // the four priests, nobody else
    }
    {
        auto bytes = s36_read_file(tmp);
        EXPECT(goctest::downgrade_gocs_image(bytes, 75));
        s36_write_file(tmp, bytes);
    }
    {
        World w3;
        EXPECT(w3.load(*secs));
        EXPECT(goc::core::load_world_state(w3, "Scene1", tmp));
        const Entity* p3 = s36_first_priest(w3);
        EXPECT(p3 != nullptr);
        if (p3) {   // v75: the scenario's cell
            EXPECT_EQ(static_cast<int>(p3->anchor_col), 118);
            EXPECT_EQ(static_cast<int>(p3->anchor_row), 12);
        }
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

namespace {

std::optional<goc::core::CityGenResult> s36_gen(std::uint32_t seed) {
    const fs::path root(GOC_GAME_ROOT);
    static const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    if (!tables) return std::nullopt;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    return goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr);
}

}  // namespace

// GOCS v76 on a generated city: its class-24 anchors keep the Pos6 ctor's -1 / -1 (0x606340)
// unless set; a set one rides a v76 save into the regenerated city.
GOC_TEST(s36_savestate_v76_generated_city_anchor_round_trip) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto r = s36_gen(76);
    EXPECT(r.has_value());
    if (!r) return;
    World w;
    EXPECT(w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory));
    Entity* p = s36_first_priest(w);
    EXPECT(p != nullptr);
    if (!p) return;
    EXPECT_EQ(static_cast<int>(p->anchor_col), -1);
    EXPECT_EQ(static_cast<int>(p->anchor_row), -1);
    p->anchor_col = 33;
    p->anchor_row = 44;
    const std::string tmp = goctest::temp_fixture("goc_s36_v76_gen_anchor");
    EXPECT(goc::core::save_world_state(w, "New City #76", tmp));
    EXPECT_EQ(s36_stamp(tmp), 103u);   // the current stamp (v76 S36; chained to v103 at merge 45)
    auto r2 = s36_gen(76);
    EXPECT(r2.has_value());
    if (!r2) return;
    World w2;
    EXPECT(w2.load_generated(std::move(r2->grid), std::move(r2->econ), std::move(r2->gangs),
                             std::move(r2->entities), r2->victory));
    EXPECT(goc::core::load_world_state(w2, "New City #76", tmp));
    const Entity* p2 = s36_first_priest(w2);
    EXPECT(p2 != nullptr);
    if (p2) {
        EXPECT_EQ(static_cast<int>(p2->anchor_col), 33);
        EXPECT_EQ(static_cast<int>(p2->anchor_row), 44);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// S36 / Gap 2 (main's ruling): retail's cell occupier setter 0x525710 steps the block's claim
// byte +0x6A+g for a gang occupier - up at the install of a class-28/31 man or the class-30
// GangCommand (L637 / L678, the +0x54C bit set by 0x405420), down at its teardown (L155 /
// L184, the bit cleared at 0 by 0x411EC0). The recode stepped claims only for rackets. A
// released front's manager takes the gang off the cell (one step down), and a business the
// gang builds on an unhosted Lot puts it on (one step up).
GOC_TEST(s36_gang_host_install_claims_and_teardown_releases) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    // Teardown: a stationed front of g0's (the tag-28 host at (112,91)).
    Cell* front = nullptr;
    for (Cell& c : grid->cells_mutable())
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.runner_gang == 0 &&
            c.runner_entity > 0) {
            front = &c;
            break;
        }
    EXPECT(front != nullptr);
    if (!front) return;
    const auto* cl0 = grid->block_claims(front->fine_col / 5u, front->fine_row / 5u);
    EXPECT(cl0 != nullptr);
    if (!cl0) return;
    const int before0 = (*cl0)[0];
    w.dismiss(front->runner_entity - 1);
    std::printf("  front (%u,%u): host %d, g0 claim byte %d -> %d\n", front->fine_col,
                front->fine_row, front->runner_gang, before0, (*cl0)[0]);
    // Merge 37 (main's ruling, 0x6D87A0 -> vt+0x108 = 0x4D93F0): a released class-28
    // manager installs his command on the cell (0x525710's class-30 arm), so the gang keeps the
    // host and the claim does not move. The teardown arm is then the null occupier (0x525710's
    // null arm, vacate_cell): the host goes and the claim steps down.
    EXPECT_EQ(static_cast<int>(front->runner_gang), 0);
    EXPECT_EQ(static_cast<int>((*cl0)[0]), before0);
    const int racket_steps = front->racket_gang == 0 ? 1 : 0;   // 0x526570 @0x5265E4 too
    goc::core::vacate_cell(*grid, *front);
    EXPECT_EQ(static_cast<int>(front->runner_gang), -1);
    EXPECT_EQ(static_cast<int>((*cl0)[0]), before0 - 1 - racket_steps);
    // Install: a g1 man buys an unhosted civilian business (the BuyPremises exec, 0x4CC8F0)
    // in a block g1 does not claim.
    std::size_t man = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 1 &&
            all[i].raw_tag == 29) {
            man = i;
            break;
        }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    w.debug_set_gang_cash(1, 50000);
    Cell* shop = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (!c.is_business() || c.biz_kind == 0x80 || c.runner_gang >= 0 || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || c.closed_weeks != 0) continue;
        const auto* cl = grid->block_claims(c.fine_col / 5u, c.fine_row / 5u);
        if (!cl || (*cl)[1] != 0) continue;
        bool parked = false;
        auto& am = w.entities_mutable().all_mutable();
        for (int r = 1; r <= 5 && !parked; ++r)
            for (int dy = -r; dy <= r && !parked; ++dy)
                for (int dx = -r; dx <= r && !parked; ++dx)
                    if (std::max(std::abs(dx), std::abs(dy)) == r &&
                        w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                        am[man].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                        am[man].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                        parked = true;
                    }
        if (!parked) continue;
        shop = &c;
        break;
    }
    EXPECT(shop != nullptr);
    if (!shop) return;
    const auto* cl1 = grid->block_claims(shop->fine_col / 5u, shop->fine_row / 5u);
    const int blocks1 = grid->claimed_blocks(1);
    goc::core::Order buy;
    buy.kind = goc::core::OrderKind::BuyPremises;
    buy.dest_col = shop->fine_col;
    buy.dest_row = shop->fine_row;
    buy.money = 800;
    // Merge 35 (main's ruling): the buyer stands on the shop's pavement anchor, but with X5's
    // median router (9eda4432) g1's car route is plannable, so the 0x4BFE00 gate (car vs the
    // street door, which 0x4CC470 hands BeginTravel via 0x607530) sends him to fetch a car
    // ~30 rows off and the drive outlasts the window. The pin is the 0x525710 claim step, not
    // the journey: g1's free cars are taken, so he walks the one cell.
    for (auto& v : w.entities_mutable().all_mutable())
        if (v.kind == goc::core::EntityKind::Vehicle && v.raw_tag == 13 && v.gang == 1 &&
            v.driver_index1 == 0)
            v.driver_index1 = 1;
    w.orders().clear(man);
    w.orders().assign(man, buy);
    for (int t = 0; t < 3000 && w.orders().queue(man)->has_current(); ++t) w.debug_run_ticks(1);
    // HUMAN-BUY-SETTLE: 0x4CC470 never settles; the buyer stands posted at phase 4
    // (@0x4CC7D2 / @0x4CC8A4) until the rollover's report settles him (0x49B700 -> 0x4C7DE0 case 6
    // @0x4C7EDB -> 0x4CC8F0), for every gang (no gang test in the exec).
    w.debug_settle_week_buys();
    std::printf("  g1 bought (%u,%u): host %d, g1 claim byte %d, blocks %d -> %d\n",
                shop->fine_col, shop->fine_row, shop->runner_gang, (*cl1)[1], blocks1,
                grid->claimed_blocks(1));
    EXPECT_EQ(static_cast<int>(shop->runner_gang), 1);
    // S41 re-pin (CLAIM-ARMS, main's approval): the install arm's racket follow-up
    // (0x525710 L637-L650 / L671-L676: !vt+0x60(g) -> vt+0xB4(command, 0); vt+0x60 =
    // 0x61FCA0, vt+0xB4 = 0x526570) steps the byte again: host +1, racket +1 @0x52682A.
    EXPECT_EQ(static_cast<int>((*cl1)[1]), 2);
    EXPECT_EQ(grid->claimed_blocks(1), blocks1 + 1);
}

// S36 (d): 0x4DD9C0 tests the shop's occupier before the gate. A shop with no vt+0xA8
// occupier returns 0 @0x4DDA15 (retail's human Extorts from counter 13 failed this way on vacant
// shops). A human hood extorts a free shop whose keeper is gone: no racket, no attitude write.
// The recode's exec had no occupant test and won such shops.
GOC_TEST(s36_extort_fails_on_a_shop_with_no_keeper) {
    if (!s36_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = s36_sections("Scene1");
    EXPECT(secs.has_value());
    if (!secs) return;
    World w;
    EXPECT(w.load(*secs));
    if (!w.grid()) return;
    auto* grid = const_cast<CityGrid*>(w.grid());
    std::size_t man = SIZE_MAX;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 29 && all[i].intimidation >= 40) {
            man = i;
            break;
        }
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    // Two free shops near each other: one keeps its keeper, one has none.
    std::vector<Cell*> shops;
    for (Cell& c : grid->cells_mutable()) {
        if (!s36_keeper(c) || c.racket_gang >= 0 || !c.is_business() || c.closed_weeks != 0)
            continue;
        shops.push_back(&c);
        if (shops.size() == 2) break;
    }
    EXPECT_EQ(static_cast<int>(shops.size()), 2);
    if (shops.size() != 2) return;
    const auto try_extort = [&](Cell& c) {
        for (std::size_t g = 0; g < 4; ++g) {   // a shop that surely yields when it can
            c.occ_hostility[g] = 0;
            c.occ_fear[g] = 255;
        }
        auto& am = w.entities_mutable().all_mutable();
        bool parked = false;
        for (int r = 1; r <= 3 && !parked; ++r)
            for (int dy = -r; dy <= r && !parked; ++dy)
                for (int dx = -r; dx <= r && !parked; ++dx)
                    if (std::max(std::abs(dx), std::abs(dy)) == r &&
                        w.movement().walkable(c.fine_col + dx, c.fine_row + dy)) {
                        am[man].fine_col = static_cast<std::uint16_t>(c.fine_col + dx);
                        am[man].fine_row = static_cast<std::uint16_t>(c.fine_row + dy);
                        parked = true;
                    }
        goc::core::Order o;
        o.kind = goc::core::OrderKind::ExtortBusiness;
        o.dest_col = c.fine_col;
        o.dest_row = c.fine_row;
        o.area.resize(static_cast<std::uint16_t>(grid->fine_width()),
                      static_cast<std::uint16_t>(grid->fine_height()));
        o.area.set(c.fine_col, c.fine_row);
        w.orders().clear(man);
        w.orders().assign(man, o);
        for (int t = 0; t < 3000 && w.orders().queue(man)->has_current(); ++t)
            w.debug_run_ticks(1);
    };
    try_extort(*shops[0]);
    shops[1]->occupied = 0;   // the keeper is gone (retail: vt+0xA8 null)
    try_extort(*shops[1]);
    std::printf("  keeper shop (%u,%u): racket %d; empty shop (%u,%u): racket %d, h0 %u f0 %u\n",
                shops[0]->fine_col, shops[0]->fine_row, shops[0]->racket_gang,
                shops[1]->fine_col, shops[1]->fine_row, shops[1]->racket_gang,
                shops[1]->occ_hostility[0], shops[1]->occ_fear[0]);
    EXPECT_EQ(static_cast<int>(shops[0]->racket_gang), 0);
    EXPECT_EQ(static_cast<int>(shops[1]->racket_gang), -1);
    EXPECT_EQ(static_cast<int>(shops[1]->occ_hostility[0]), 0);
    EXPECT_EQ(static_cast<int>(shops[1]->occ_fear[0]), 255);
}
