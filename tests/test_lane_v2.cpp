// (wave 38, 2026-11-20): the reactive Shoot's target test (SHOOT-ONMAP), the Employ
// Police squad side and barks (EMPLOY-POLICE-SQUAD), 0x585CB0's tag-30 arm (RAID-RECLASS).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/combat.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool v2_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct V2Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the tables.
std::unique_ptr<V2Ctx> v2_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<V2Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

std::vector<Entity>& v2_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A live gang hood (tag 29) of a gang other than `not_gang`, skipping `skip`.
std::size_t v2_hood(World& w, std::size_t skip = SIZE_MAX, int not_gang = -2) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (i == skip) continue;
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang < 0 || e.gang == not_gang) continue;
        return i;
    }
    return SIZE_MAX;
}

bool v2_place_near(World& w, std::size_t i, int c, int r) {
    auto& all = v2_people(w);
    auto& mv = w.movement();
    for (int radius = 0; radius <= 4; ++radius)
        for (int dy = -radius; dy <= radius; ++dy)
            for (int dx = -radius; dx <= radius; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                if (!mv.walkable(c + dx, r + dy)) continue;
                all[i].fine_col = static_cast<std::uint16_t>(c + dx);
                all[i].fine_row = static_cast<std::uint16_t>(r + dy);
                all[i].sub_x = 48;
                all[i].sub_y = 48;
                return true;
            }
    return false;
}

}  // namespace

// SHOOT-ONMAP (.1, W4.4): the reactive Shoot (goal 3 of the hood tick 0x6F22D0)
// tests its target's +0x24 & 0x38000000 (dead / held) and vt+0x44 (0x6F6660: alive, the
// deltas under 10, the line 0x609200); no test reads the car (vt+0xA4). A rider keeps his
// boarding Pos (M1.2), so a shooter in range with a line to that cell keeps his Shoot. The
// recode's on_map() gate dropped the goal as soon as the target was aboard.
GOC_TEST(v2_shoot_keeps_a_target_who_rides) {
    if (!v2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = v2_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = v2_people(w);
    const std::size_t atk = v2_hood(w);
    EXPECT(atk != SIZE_MAX);
    if (atk == SIZE_MAX) return;
    const std::size_t vic = v2_hood(w, atk, all[atk].gang);
    EXPECT(vic != SIZE_MAX);
    if (vic == SIZE_MAX) return;
    EXPECT(v2_place_near(w, atk, 60, 60));
    EXPECT(v2_place_near(w, vic, all[atk].fine_col + 2, all[atk].fine_row));
    all[atk].firearms = 8;
    all[atk].weapon = 9;
    all[vic].stealth = 255;
    w.orders().clear(atk);
    w.orders().clear(vic);
    // The rider: hidden in a car, his Pos the cell he boarded at (M1.2).
    all[vic].aboard = true;
    goc::core::Order o;
    o.kind = OrderKind::Shoot;
    o.target_index1 = static_cast<std::uint32_t>(vic) + 1;
    o.target_id = all[vic].id;
    w.orders().assign(atk, o);
    w.debug_run_ticks(2);   // the reactive_los_blocks_shot cadence: the exec has run
    const auto* q = w.orders().queue(atk);
    const bool kept = q && q->has_current() && q->current()->kind == OrderKind::Shoot &&
                      q->current()->target_index1 == static_cast<std::uint32_t>(vic) + 1;
    std::printf("  shooter kept the Shoot on the rider: %d (victim alive %d)\n", kept ? 1 : 0,
                all[vic].alive ? 1 : 0);
    EXPECT(kept || !all[vic].alive);
    // Held (custody, +0x24 state 3) still ends it: the 0x38000000 test.
    if (all[vic].alive) {
        all[vic].custody = true;
        w.debug_run_ticks(2);
        const auto* q2 = w.orders().queue(atk);
        EXPECT(!(q2 && q2->has_current() && q2->current()->kind == OrderKind::Shoot));
        all[vic].custody = false;
    }
    all[vic].aboard = false;
}

namespace {

std::optional<World> v2_load_plain(const char* scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

// test_lane_x5's employ rig, with the lawyer in gang `g`: a street officer (tag 17 / 18 on a
// type-0 cell once the beats walk) and a lawyer on his cell with an Employ Police order over
// that block.
struct V2EmployRig {
    std::size_t cop = SIZE_MAX;
    std::size_t law = SIZE_MAX;
};

V2EmployRig v2_employ_rig(World& w, int g) {
    V2EmployRig r;
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const goc::core::CityGrid& grid = *w.grid();
    for (std::size_t i = 0; i < ents.all().size() && r.cop == SIZE_MAX; ++i) {
        const Entity& p = ents.all()[i];
        if (p.kind != EntityKind::Person || !p.alive || !p.on_map() ||
            (p.raw_tag != 17 && p.raw_tag != 18))
            continue;
        const goc::core::Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) r.cop = i;
    }
    if (r.cop == SIZE_MAX || g < 0) return r;
    Entity law;
    law.id = 0xEE600000u + static_cast<std::uint32_t>(ents.size());
    law.kind = EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = g;
    law.loyalty = 200;
    law.fine_col = ents.all()[r.cop].fine_col;
    law.fine_row = ents.all()[r.cop].fine_row;
    ents.add(law);
    r.law = ents.size() - 1;
    w.orders().bind(ents, true);
    goc::core::Order o;
    o.kind = OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()),
                  static_cast<std::uint16_t>(grid.height()));
    o.area.set(law.fine_col / 5, law.fine_row / 5);
    w.orders().clear(r.law);
    w.orders().assign(r.law, o);
    return r;
}

int v2_gang(const World& w, bool human) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && w.gangs()[g].human == human) return static_cast<int>(g);
    return -1;
}

}  // namespace

// EMPLOY-POLICE-SQUAD, the barks (.2): 0x75E0E0 plays 0x401F32 at the lawyer
// (a5 = his +0x28 bit 0) when his gang +0x74 is the local gang city+0x210: the consent
// accepted, sound 13 alone; refused, 13 with 66 in the second slot (a7 = 0). 0x75FFF0 ph1's
// enlist plays 49 + rand() % 3 (the CRT rand). A rival gang's lawyer barks nothing. The
// recode had no order-system lane for them.
GOC_TEST(v2_employ_police_barks_for_the_local_lawyer) {
    if (!v2_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool refuse : {false, true}) {
        for (const bool human : {true, false}) {
            auto w = v2_load_plain("Scene1");
            EXPECT(w.has_value());
            if (!w) return;
            w->advance(0.0);
            w->debug_run_ticks(600);   // the beats leave their stations
            const int g = v2_gang(*w, human);
            EXPECT(g >= 0);
            if (g < 0) return;
            const V2EmployRig r = v2_employ_rig(*w, g);
            EXPECT(r.cop != SIZE_MAX && r.law != SIZE_MAX);
            if (r.cop == SIZE_MAX || r.law == SIZE_MAX) return;
            const auto G = static_cast<std::size_t>(g);
            for (Entity& p : v2_people(*w))
                if (p.kind == EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
                    p.attitude_hostility[G] = refuse ? 200 : 128;
                    p.attitude_fear[G] = refuse ? 0 : 128;
                    p.attitude_crime[G] = 0;
                }
            (void)w->orders().take_employ_police_barks();
            std::vector<goc::core::OrderSystem::EmployPoliceBark> rows;
            bool enlisted = false;
            for (int t = 0; t < 3000 && !enlisted; ++t) {
                w->debug_run_ticks(1);
                for (const auto& b : w->orders().take_employ_police_barks()) rows.push_back(b);
                enlisted = !w->entities().all()[r.law].payroll.empty();
                if (refuse && t > 400) break;
            }
            int consent = 0, refused = 0, enlist = 0;
            for (const auto& b : rows) {
                EXPECT_EQ(b.entity_index, static_cast<std::uint32_t>(r.law));
                if (b.first == 13 && b.second == 0) ++consent;
                if (b.first == 13 && b.second == 66) ++refused;
                if (b.first == 49 && b.second == 0) ++enlist;
            }
            std::printf("  refuse=%d human=%d: consent %d refused %d enlist %d (rows %zu)\n",
                        refuse ? 1 : 0, human ? 1 : 0, consent, refused, enlist, rows.size());
            if (!human) {
                EXPECT(rows.empty());
            } else if (refuse) {
                EXPECT(refused >= 1);
                EXPECT_EQ(consent + enlist, 0);
            } else {
                EXPECT(enlisted);
                EXPECT(consent >= 1);
                EXPECT_EQ(enlist, 1);
                EXPECT_EQ(refused, 0);
            }
        }
    }
}
