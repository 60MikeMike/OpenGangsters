// The AI's Torch / Bomb site picks (SIM-EXTORT-RESIST's next read)
// and the X6 / X5 police leftovers.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<World> scene1() {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

auto& gangs_of(World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}
goc::core::CityGrid& grid_of(World& w) {
    return *const_cast<goc::core::CityGrid*>(w.grid());
}

bool flag4(const World::AiAttackNote& n) { return (n.flags & goc::core::kOrderAreaSmall) != 0; }

}  // namespace

// 0x73D500 style 0 (a War planner's second round after the Raid style): the strike's
// point is the corner of a random block of the rival's known territory, moved by 0x60DCC0
// (thunk 0x402ABD): 0x60B040 offsets of radius n / 5 + 1 onto a building of type 1..10 that
// passes 0x609CF0, kept when vt+0x68 == 15 (no gang man occupies it). Band 1 (+0x4BA)
// strikes with a Torch. The recode put it on the block's first cell no gang ran, the
// corner's street cell, so no shop of the human's territory was ever hit.
GOC_TEST(w3_attack_protection_style0_strikes_a_building_off_the_corner) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    int known = 0;
    for (const Cell& c : w->grid()->cells())
        if (c.racket_gang == 0 && c.master_col == 0xFFFF && c.master_row == 0xFFFF) {
            grid_of(*w).at_mutable(c.fine_col, c.fine_row)->known_mask |=
                static_cast<std::uint8_t>(1u << 2);
            ++known;
        }
    EXPECT(known > 0);
    gangs[2].stance[0] = goc::core::kStanceWar;
    gangs[2].profile[6] = 1;   // band 1: the Torch
    int torches = 0, on_building = 0, off_gang = 0;
    for (int run = 0; run < 60; ++run)
        for (const auto& n : w->debug_plan_attack(2, 0, 56)) {
            if (n.kind != OrderKind::TorchBusiness || flag4(n)) continue;
            ++torches;
            const Cell* x = w->grid()->at(n.col, n.row);
            EXPECT(x != nullptr);
            if (!x) continue;
            if (x->type >= 1 && x->type <= 10) ++on_building;
            const Cell* m = x;
            if (x->master_col != 0xFFFF || x->master_row != 0xFFFF)
                m = w->grid()->at(x->master_col, x->master_row);
            if (m && m->runner_gang < 0 &&
                !(m->premises && m->premises->ill_type <= 14 && m->premises->owner_gang >= 0))
                ++off_gang;
        }
    std::printf("  56 style 0 over 60 War runs: %d Torches, %d on a building, %d off any gang "
                "(%d known racket cells)\n",
                torches, on_building, off_gang, known);
    EXPECT(torches > 0);
    EXPECT_EQ(on_building, torches);
    EXPECT_EQ(off_gang, torches);
}

namespace {

struct EmployRig {
    std::size_t cop = SIZE_MAX;
    std::size_t law = SIZE_MAX;
    int g = -1;
};

// test_lane_x5.cpp's rig: an AI lawyer on a beat officer's street cell with an
// EmployPolice order on that block.
EmployRig employ_rig(World& w) {
    EmployRig r;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (w.gangs()[g].active && !w.gangs()[g].human) {
            r.g = static_cast<int>(g);
            break;
        }
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    const goc::core::CityGrid& grid = *w.grid();
    for (std::size_t i = 0; i < ents.all().size() && r.cop == SIZE_MAX; ++i) {
        const goc::core::Entity& p = ents.all()[i];
        if (p.kind != goc::core::EntityKind::Person || !p.alive || !p.on_map() ||
            (p.raw_tag != 17 && p.raw_tag != 18))
            continue;
        const Cell* c = grid.at(p.fine_col, p.fine_row);
        if (c != nullptr && c->type == 0) r.cop = i;
    }
    if (r.cop == SIZE_MAX || r.g < 0) return r;
    goc::core::Entity law;
    law.id = 0xEE500000u + static_cast<std::uint32_t>(ents.size());
    law.kind = goc::core::EntityKind::Person;
    law.raw_tag = 27;
    law.source_section = 0xFF;
    law.gang = r.g;
    law.loyalty = 200;
    law.fine_col = ents.all()[r.cop].fine_col;
    law.fine_row = ents.all()[r.cop].fine_row;
    ents.add(law);
    r.law = ents.size() - 1;
    w.orders().bind(ents, true);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::EmployPolice;
    o.area.resize(static_cast<std::uint16_t>(grid.width()),
                  static_cast<std::uint16_t>(grid.height()));
    o.area.set(law.fine_col / 5, law.fine_row / 5);
    w.orders().clear(r.law);
    w.orders().assign(r.law, o);
    return r;
}

}  // namespace

// EMPLOY-POLICE-AREA's refusal (0x75E0E0 @0x75E2D8..0x75E329): when the refusing
// officer's +0x20 channel toward the gang runs over 200 (0x5A4380, ecx = him), the
// order's kind byte goes 17 for the 0x7615F0 crime file (+0x24 += 5, 0x43AED0) and then
// 0x4062A3 = 0x5A4780 sets his +0x24 bit 0x100000 << g: the tip mark (Entity::tip_marks,
// as S40's Bribe refusal). ecx is still the officer there (edi from 0x7607C0); the
// accepted arm alone reloads edi with the lawyer.
GOC_TEST(w3_employ_police_refusal_tips_the_officer) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_ticks(600);   // the beats leave their stations
    const EmployRig r = employ_rig(*w);
    EXPECT(r.cop != SIZE_MAX && r.law != SIZE_MAX);
    if (r.cop == SIZE_MAX || r.law == SIZE_MAX) return;
    const auto G = static_cast<std::size_t>(r.g);
    const std::uint8_t bit = static_cast<std::uint8_t>(1u << G);
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    for (goc::core::Entity& p : all)
        if (p.kind == goc::core::EntityKind::Person && (p.raw_tag == 17 || p.raw_tag == 18)) {
            p.attitude_hostility[G] = 200;   // 200 - 0 > the lawyer's +0x80: refuses
            p.attitude_fear[G] = 0;
            p.attitude_crime[G] = 255;       // over 200: the 0x7615F0 file and the mark
            p.tip_marks = static_cast<std::uint8_t>(p.tip_marks & ~bit);
        }
    for (int t = 0; t < 400; ++t) w->debug_run_ticks(1);
    int refused = 0, marked = 0;
    for (const goc::core::Entity& p : w->entities().all()) {
        if (p.kind != goc::core::EntityKind::Person || (p.raw_tag != 17 && p.raw_tag != 18))
            continue;
        if (p.attitude_hostility[G] > 200) {
            ++refused;
            if ((p.tip_marks & bit) != 0) ++marked;
        }
    }
    std::printf("  officers who refused: %d, tipped: %d\n", refused, marked);
    EXPECT(refused >= 1);
    EXPECT_EQ(marked, refused);
    EXPECT((w->entities().all()[r.cop].tip_marks & bit) != 0);
}
