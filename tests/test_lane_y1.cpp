// (wave 39, 2026-11-21): SURVIVE-B (0x6D1410's survive path leftovers) and
// SEED-KNOWN-CENTRE (the scenario load's known bits).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_grid.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

bool y1_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> y1_scene(const char* name) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(name) + ".dat"),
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

std::vector<Entity>& y1_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// S45's C26b staging on Scene1's g3 (tests/test_lane_s45.cpp): 7 lieutenants (men[0..6]) with
// 37 men under them (men[7..43]), 6 heads under no lieutenant (men[44..49]), 28 of the 44 at
// loyalty 200, the books neutral, one heir (men[40]), cash 118,541. Its succession reads v194
// 44, the successor's +0x148 21, Block 47.
struct Y1Stage {
    std::vector<std::size_t> men;
    std::size_t heir = 0;
};

bool y1_stage_g3(World& w, Y1Stage& st) {
    w.debug_skip_opening_plan();
    const std::size_t g = 3;
    const int gi = static_cast<int>(g);
    if (w.gangs()[g].human || !w.gangs()[g].active) return false;
    auto& all = y1_people(w);
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 == 0) return false;
    const auto& gd = w.gangs()[g];
    const auto specialist = [&](std::size_t i) {
        return i + 1 == gd.accountant_index1 || i + 1 == gd.attorney_index1;
    };
    std::vector<std::size_t>& men = st.men;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != gi || i + 1 == b1) continue;
        if ((e.raw_tag != 28 && e.raw_tag != 29) || e.source_section == 15 || specialist(i))
            continue;
        men.push_back(i);
    }
    for (std::size_t i = 0; i < all.size() && men.size() < 50; ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.custody || e.arrested ||
            e.aboard || e.raw_tag != 29)
            continue;
        e.gang = gi;
        men.push_back(i);
    }
    if (men.size() < 50u) return false;
    while (men.size() > 50u) {
        w.dismiss(men.back());
        men.pop_back();
    }
    all[b1 - 1].alive = false;
    w.debug_set_gang_cash(g, 118541);
    for (const std::size_t i : men) {
        Entity& e = all[i];
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        e.lt_armory = {};
        e.crew_leader_index1 = 0;
    }
    for (std::size_t k = 0; k < 50; ++k) {
        Entity& e = all[men[k]];
        if (k < 7) {
            e.raw_tag = 28;
            e.type_index = 31;
        } else if (k < 44) {
            e.raw_tag = 29;
            e.type_index = 29;
            e.crew_leader_index1 = static_cast<std::uint32_t>(men[(k - 7) % 7]) + 1;
        } else {
            e.raw_tag = 28;
            e.type_index = 28;
        }
    }
    for (std::size_t k = 0; k < 3; ++k) all[men[k]].loyalty = 200;
    for (std::size_t k = 7; k < 32; ++k) all[men[k]].loyalty = 200;
    st.heir = men[40];
    all[st.heir].intelligence = 250;
    return true;
}

int y1_successor_men(const World& w, const Y1Stage& st) {
    int kept = 0;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != 3 || i == st.heir) continue;
        if (e.source_section == 15) continue;
        if (e.raw_tag == 29) ++kept;
    }
    return kept;
}

}  // namespace

// SURVIVE-B (1): the +0x27C walk 0x6D1410 L355-L372 (@0x6D1699-@0x6D1712), between 0x6D6DA0
// and v194: every man on the dead command's +0x27C leaves it (0x4A8430), and one with no
// employer (+0x74 null) takes faction 15 and goes on the city's reserve city+0x124 (0x40829C =
// 0x434960, add-unique). The successor's command (0x6CAB20) starts with an empty list. Red
// before: the list rode on to slot g's successor and the reserve did not get the two men.
GOC_TEST(y1_survive_frees_the_dead_commands_recruit_list) {
    if (!y1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = y1_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Y1Stage st;
    EXPECT(y1_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = y1_people(*w);
    std::vector<std::uint32_t> listed;
    for (std::size_t i = 0; i < all.size() && listed.size() < 2; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang >= 0 || e.raw_tag != 29) continue;
        const auto i1 = static_cast<std::uint32_t>(i) + 1;
        const auto& res = w->reserve_list();
        if (std::find(res.begin(), res.end(), i1) != res.end()) continue;
        listed.push_back(i1);
    }
    EXPECT_EQ(listed.size(), 2u);
    for (const std::uint32_t i1 : listed) w->debug_list_recruit(3, i1);
    const std::size_t res0 = w->reserve_list().size();

    w->debug_run_succession();

    const auto& res = w->reserve_list();
    std::printf("  recruit list %zu, reserve %zu -> %zu\n", w->recruit_list(3).size(), res0,
                res.size());
    EXPECT(w->gangs()[3].active);
    EXPECT_EQ(w->designated_boss_index1(3), static_cast<std::uint32_t>(st.heir) + 1);
    EXPECT(w->recruit_list(3).empty());
    for (const std::uint32_t i1 : listed) {
        EXPECT(std::count(res.begin(), res.end(), i1) == 1);
        EXPECT(all[i1 - 1].gang < 0);
    }
}

// SURVIVE-B (2): a lieutenant's +0x1E0 men (held at his weekly, 0x48E140 @0x48EEF6 /
// @0x48F056) go to the command's +0x15C in his vt+0x158 (0x48D8F0 @0x48DA35), not the pool:
// +0x148 does not count them (v194 43), the pool walk does not take them, and 0x6E01B0 gives
// each his vt+0x108 (@0x6E068D-@0x6E06E8) once the first successor is built. men[35]
// (loyalty 100, under lieutenant men[0]) is held: the successor keeps 20 men, Block
// 100 * 20 / 43 = 46. Red before: he joined the pool and the successor (v194 44, 21 men,
// Block 47).
GOC_TEST(y1_survive_parks_a_lieutenants_held_man) {
    if (!y1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = y1_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Y1Stage st;
    EXPECT(y1_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = y1_people(*w);
    const std::size_t held = st.men[35];
    all[held].arrested = true;

    w->debug_run_succession();

    const std::int64_t cash = w->gangs()[3].cash;
    const int kept = y1_successor_men(*w, st);
    std::printf("  cash after %lld, successor's men %d, held man's gang %d parked %d\n",
                static_cast<long long>(cash), kept, all[held].gang, all[held].parked ? 1 : 0);
    EXPECT(w->gangs()[3].active);
    EXPECT_EQ(w->designated_boss_index1(3), static_cast<std::uint32_t>(st.heir) + 1);
    EXPECT_EQ(all[held].gang, -1);
    EXPECT(!all[held].parked);
    EXPECT_EQ(kept, 20);
    EXPECT_EQ(cash, 118541LL * (100 * 20 / 43) / 100);   // Block 46: 54,528
}

// SURVIVE-B (4): a posted head (+0x150 bit 0; the recode's posted manager, a cell's runner)
// stands on the command's +0x1BC (0x48E140 @0x48F0CD-@0x48F0FF), which 0x6D6DA0 does not walk:
// the +0x1BC walk past L384 re-makes him, so +0x148 does not count him. Head men[44] is put
// under lieutenant men[0] and named the runner of one of g3's cells. Red before: 0x6D6DA0's
// port re-made him with his lieutenant (v194 45, Block 100 * 21 / 45 = 46).
GOC_TEST(y1_survive_posted_head_walks_in_the_1bc_walk) {
    if (!y1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = y1_scene("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    Y1Stage st;
    EXPECT(y1_stage_g3(*w, st));
    if (st.men.size() != 50u) return;
    auto& all = y1_people(*w);
    const std::size_t head = st.men[44];
    all[head].crew_leader_index1 = static_cast<std::uint32_t>(st.men[0]) + 1;
    Cell* post = nullptr;
    for (Cell& c : const_cast<goc::core::CityGrid*>(w->grid())->cells_mutable())
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && (c.type == 3 || c.type == 9) &&
            c.runner_gang == 3 && !c.premises) {
            post = &c;
            break;
        }
    EXPECT(post != nullptr);
    if (!post) return;
    post->runner_entity = static_cast<std::uint32_t>(head) + 1;

    w->debug_run_succession();

    const std::int64_t cash = w->gangs()[3].cash;
    const int kept = y1_successor_men(*w, st);
    std::printf("  cash after %lld, successor's men %d, head rank %d\n",
                static_cast<long long>(cash), kept, all[head].raw_tag);
    EXPECT(w->gangs()[3].active);
    EXPECT_EQ(cash, 118541LL * 47 / 100);   // v194 44, as S45's staging: 55,714
    EXPECT_EQ(kept, 21);
    EXPECT_EQ(static_cast<int>(all[head].raw_tag), 29);
}

// SEED-KNOWN-CENTRE: every type 1..10 cell deserializer opens with 0x5241B0 (vt thunk
// 0x407E64), which writes the pack's byte 0 low nibble over the known bits +0x28 & 0xF; the
// scenario load installs no occupier (0x524500 writes +0x2C / +0x30 by id), so nothing reveals
// a racket's block centre (0x525710's class-30 arm @0x5260EA) or sets the civic ctors' 0xF.
// Each stock scene loads every cell's known bits as its pack has them; Scene1's 434 rackets
// carry their own bits, and 4 of their 430 block centres their gang's. Red before: the load
// took no nibble; seed_knownness set every type 6 / 7 / 8 cell 0xF (Scene1's 144 warehouse and
// 10 soup kitchen / church cells read 0 in the pack) and left out the bits a scene authors
// beyond a gang's own assets. (Its racket block-centre reveal found no stock racket: the
// section-12 racket bind, bind_stock_rackets, runs after it.)
GOC_TEST(y1_scene_loads_the_authored_known_bits) {
    if (!y1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const char* scene : {"Scene1", "Scene2", "Scene3", "Scene4", "Scene5", "Scene6",
                              "Scene7", "Scene8", "Scene9", "Scene10"}) {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (std::string(scene) + ".dat"),
                        std::ios::binary);
        EXPECT(static_cast<bool>(f));
        if (!f) continue;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        const goc::data::Section* s2 = nullptr;
        for (const auto& s : secs)
            if (s.id == 2) s2 = &s;
        EXPECT(s2 != nullptr);
        if (!s2) continue;
        // The pack's byte 0 low nibble, read straight from section 2's cell bodies.
        auto grid = goc::core::CityGrid::from_section2(s2->data);
        auto w = y1_scene(scene);
        EXPECT(grid.has_value() && w.has_value());
        if (!grid || !w || !w->grid()) continue;
        const auto& gc = grid->cells();
        const auto& wc = w->grid()->cells();
        EXPECT_EQ(gc.size(), wc.size());
        if (gc.size() != wc.size()) continue;
        int differ = 0, nz = 0;
        for (std::size_t i = 0; i < gc.size(); ++i) {
            if (gc[i].known_mask != wc[i].known_mask) ++differ;
            if (wc[i].known_mask) ++nz;
        }
        std::printf("  %s: %d cells known to a gang, %d differ from the pack\n", scene, nz, differ);
        EXPECT(nz > 0);
        EXPECT_EQ(differ, 0);
        if (std::string(scene) != "Scene1") continue;
        int rackets = 0, own = 0, centres = 0, centres_known = 0;
        for (const Cell& c : wc) {
            if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
            if (c.racket_gang < 0 || c.racket_gang > 3) continue;
            ++rackets;
            if (c.known_to(c.racket_gang)) ++own;
            const Cell* bc =
                w->grid()->at((c.fine_col / 5u) * 5u + 2u, (c.fine_row / 5u) * 5u + 2u);
            if (!bc || bc == &c) continue;
            ++centres;
            if (bc->known_to(c.racket_gang)) ++centres_known;
        }
        std::printf("  Scene1 rackets %d (own bit %d), block centres known %d / %d\n", rackets,
                    own, centres_known, centres);
        EXPECT_EQ(rackets, 434);
        EXPECT_EQ(own, 434);
        EXPECT_EQ(centres, 430);
        EXPECT_EQ(centres_known, 4);
    }
}

// RUINS-KNOWN-BITS (main's ruling): 0x527640's state-3 arm runs vt+0xF0, ending in
// vt+0xAC(0); 0x525710 returns at once when the new occupier is the one the cell holds
// (@0x525742), so a blazing civilian master with no occupier (no keeper, no runner) keeps its
// known bits, closure count and vacant flag, and 0x557A40's raze copies them into the Lot.
// W6's staging (w6_ruins_lots_copy_their_own_cell) with the keeper taken off. Red before: the
// ruins arm ran vacate_cell on every master (known 0).
GOC_TEST(y1_ruins_master_without_occupier_keeps_its_known_bits) {
    if (!y1_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    World w;   // loaded in place: the order system keeps references into its World
    {
        std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
        EXPECT(static_cast<bool>(f));
        if (!f) return;
        goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        goc::data::Bytes decomp = goc::data::decompress(raw);
        std::vector<goc::data::Section> secs;
        goc::data::parse_sections(decomp, secs);
        EXPECT(w.load(secs));
    }
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    if (!grid) return;
    Cell* m = nullptr;
    for (Cell& c : grid->cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.type != 3 || c.runner_gang >= 0 || c.premises || c.works_weeks != 0) continue;
        const std::size_t blk = grid->cell_index_of(c) / 25;
        bool part = false;
        for (int sub = 0; sub < 25 && !part; ++sub) {
            Cell& p = grid->cell_at_slot(blk, sub);
            part = &p != &c && p.master_col == c.fine_col && p.master_row == c.fine_row;
        }
        if (part) {
            m = &c;
            break;
        }
    }
    EXPECT(m != nullptr);
    if (!m) return;
    m->works_state = 3;
    m->works_weeks = 4;
    m->works_marked = true;
    m->known_mask = 0x3;
    m->occupied = 0;      // the keeper gone
    m->runner_entity = 0;
    const std::uint16_t mc = m->fine_col, mr = m->fine_row;
    w.set_ticks_per_week(200);
    const std::uint32_t wk = w.week();
    for (int guard = 0; w.week() == wk && guard < 100000; ++guard) w.advance(0.002);
    const Cell* lm = grid->at(mc, mr);
    std::printf("  ruins lot (%u,%u): type %d known %u flags 0x%03X\n", mc, mr, lm->type,
                lm->known_mask, lm->order_flags);
    EXPECT_EQ(static_cast<int>(lm->type), 1);
    EXPECT_EQ(static_cast<int>(lm->known_mask), 3);
}
