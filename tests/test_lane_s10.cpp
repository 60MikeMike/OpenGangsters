// The rivals' attack planner and the enter-building fight
// as retail reads. Task 12's candidates, the 55 / 56 / 57 style roll and bodies,
// task 59's gates, and the gang leader who never defends a building.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/map/city_gen.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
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

struct ScriptRng final : goc::core::IRng {
    std::vector<std::uint32_t> v;
    std::size_t i = 0;
    std::uint32_t next_u32() override { return i < v.size() ? v[i++] : 0; }
    void seed(std::uint32_t) override {}
};

auto& gangs_of(World& w) {
    return const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
}
goc::core::CityGrid& grid_of(World& w) {
    return *const_cast<goc::core::CityGrid*>(w.grid());
}
auto& people_of(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

constexpr std::uint16_t kFrontCol = 112, kFrontRow = 91;   // Scene1's front

bool flag4(const World::AiAttackNote& n) { return (n.flags & goc::core::kOrderAreaSmall) != 0; }

// The type-3 / 9 masters of a block that no gang runs: style 4's candidates.
int free_shops(const World& w, std::uint32_t bx, std::uint32_t by) {
    int n = 0;
    for (std::uint32_t col = 1; col <= 3; ++col)
        for (std::uint32_t row = 1; row <= 3; ++row) {
            const Cell* x = w.grid()->at(bx * 5 + col, by * 5 + row);
            if (x && (x->type == 3 || x->type == 9) && x->master_col == 0xFFFF &&
                x->master_row == 0xFFFF && x->runner_gang < 0)
                ++n;
        }
    return n;
}

}  // namespace

// 0x73C4A9 / 0x73D59A / 0x73DFD9: the stance switch has no breaks, so the last
// table decides whatever the earlier draws were, and each stance above Cease-fire
// spends one more draw. Below Cease-fire nothing is drawn.
GOC_TEST(s10_income_style_roll_falls_through) {
    static const int want_sites[10] = {1, 2, 2, 3, 3, 3, 4, 4, 4, 4};   // 55 / 57
    static const int want_prot[10] = {1, 1, 2, 2, 2, 3, 3, 3, 3, 3};    // 56
    for (int stance = 2; stance <= 4; ++stance)
        for (std::uint32_t r = 0; r < 10; ++r)
            for (int child : {55, 56, 57}) {
                ScriptRng rng;
                // The earlier tables would give style 0 on a 0: it must not survive.
                for (int k = 2; k < stance; ++k) rng.v.push_back(0);
                rng.v.push_back(r);
                const int got = World::debug_ai_income_style(child, stance, rng);
                EXPECT_EQ(got, child == 56 ? want_prot[r] : want_sites[r]);
                EXPECT_EQ(rng.i, static_cast<std::size_t>(stance - 1));
            }
    for (int stance : {0, 1}) {
        ScriptRng rng;
        EXPECT_EQ(World::debug_ai_income_style(55, stance, rng), 4);
        EXPECT_EQ(World::debug_ai_income_style(57, stance, rng), 4);
        EXPECT_EQ(World::debug_ai_income_style(56, stance, rng), 3);
        EXPECT_EQ(rng.i, 0u);
    }
}

// 0x6911E0 @0x69145D: the master test holds in block (0, 0) alone, so task 12 has
// no candidate anywhere else, at any stance.
GOC_TEST(s10_rob_business_has_no_candidate_off_block_zero) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    for (std::size_t g = 1; g < 4 && g < gangs.size(); ++g) {
        EXPECT(w->debug_rob_candidates(g).empty());
        for (auto& s : gangs[g].stance) s = goc::core::kStanceWar;
        EXPECT(w->debug_rob_candidates(g).empty());
    }
    // A type-3 master in block (0, 0): a candidate while nobody runs it, or while a
    // gang the robber stands at Aggression or War with runs it. PLANNER-SITE-PROBE (lane
    // O3): 0x6911E0 then runs the full 0x609F40 on the cell (@0x6914DA), so it must have a
    // door onto pavement; the first inner cell (column order) that has one as a type-3
    // master is used ((1, 1) has none).
    Cell* c = nullptr;
    for (std::uint32_t col = 1; col <= 3 && !c; ++col)
        for (std::uint32_t row = 1; row <= 3 && !c; ++row) {
            if (col == 2 && row == 2) continue;   // a block centre: 0x609F40's ring arm
            Cell* x = grid_of(*w).at_mutable(col, row);
            if (!x) continue;
            const Cell keep = *x;
            x->type = 3;
            x->master_col = x->master_row = 0xFFFF;
            x->runner_gang = -1;
            if (w->debug_site_has_door(static_cast<int>(col), static_cast<int>(row)))
                c = x;
            else
                *x = keep;
        }
    EXPECT(c != nullptr);
    if (!c) return;
    const auto got = w->debug_rob_candidates(2);
    EXPECT_EQ(got.size(), 1u);
    if (!got.empty())
        EXPECT_EQ(got[0], (static_cast<std::uint32_t>(c->fine_row) << 16) | c->fine_col);
    c->runner_gang = 0;
    gangs[2].stance[0] = goc::core::kStancePeace;
    EXPECT(w->debug_rob_candidates(2).empty());
    gangs[2].stance[0] = goc::core::kStanceCeaseFire;
    EXPECT(w->debug_rob_candidates(2).empty());
    gangs[2].stance[0] = goc::core::kStanceAggression;
    EXPECT_EQ(w->debug_rob_candidates(2).size(), 1u);
    c->runner_gang = 2;   // his own
    EXPECT(w->debug_rob_candidates(2).empty());
}

// 0x73DEE0: a Cease-fire rival that knows the human's front. Each run of Attack
// Legal is one style over the whole list: a Raid at the front, a Kill on its
// occupier, an Explore of its block, or a Torch with flag 4 at each shop of that
// block that no gang runs, never the front itself.
GOC_TEST(s10_attack_legal_orders_follow_the_read) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    Cell* front = grid_of(*w).at_mutable(kFrontCol, kFrontRow);
    EXPECT(front != nullptr);
    if (!front) return;
    EXPECT_EQ(static_cast<int>(front->runner_gang), 0);
    front->known_mask |= static_cast<std::uint8_t>(1u << 2);
    const std::uint32_t runner1 = front->runner_entity;
    EXPECT(runner1 != 0);
    const int shops = free_shops(*w, kFrontCol / 5u, kFrontRow / 5u);
    int raid = 0, kill = 0, explore = 0, torch = 0;
    gangs[2].stance[0] = goc::core::kStanceCeaseFire;
    for (int run = 0; run < 60; ++run) {
        const auto notes = w->debug_plan_attack(2, 0, 57);
        if (notes.empty()) {   // only a Torch style with no free shop makes nothing
            EXPECT_EQ(shops, 0);
            ++torch;
            continue;
        }
        const OrderKind kind = notes[0].kind;
        for (const auto& n : notes) {
            EXPECT_EQ(static_cast<int>(n.gang), 2);
            EXPECT_EQ(static_cast<int>(n.target), 0);
            EXPECT(n.kind == kind);   // one style a run
        }
        switch (kind) {
            case OrderKind::Raid:
                ++raid;
                EXPECT_EQ(notes.size(), 1u);   // one per known site
                EXPECT_EQ(notes[0].col, kFrontCol);
                EXPECT_EQ(notes[0].row, kFrontRow);
                EXPECT(!flag4(notes[0]));
                break;
            case OrderKind::KillPerson:
                ++kill;
                EXPECT_EQ(notes.size(), 1u);
                EXPECT_EQ(notes[0].target_index1, runner1);
                break;
            case OrderKind::Explore:
                ++explore;
                EXPECT_EQ(notes.size(), 1u);
                EXPECT_EQ(notes[0].col / 5, kFrontCol / 5);
                EXPECT_EQ(notes[0].row / 5, kFrontRow / 5);
                break;
            case OrderKind::TorchBusiness:
                ++torch;
                EXPECT_EQ(static_cast<int>(notes.size()), shops < 27 ? shops : 27);
                for (const auto& n : notes) {
                    EXPECT(flag4(n));
                    EXPECT_EQ(n.col / 5, kFrontCol / 5);
                    EXPECT_EQ(n.row / 5, kFrontRow / 5);
                    EXPECT(n.col != kFrontCol || n.row != kFrontRow);
                    const Cell* x = w->grid()->at(n.col, n.row);
                    EXPECT(x != nullptr);
                    if (!x) continue;
                    EXPECT(x->type == 3 || x->type == 9);
                    EXPECT(x->master_col == 0xFFFF && x->master_row == 0xFFFF);
                    EXPECT(x->runner_gang < 0);
                }
                break;
            default:
                EXPECT(false);   // no Smash, no Bomb: not among 57's styles
                break;
        }
    }
    std::printf("  60 runs at Cease-fire: kill %d, explore %d, raid %d, torch %d; %d free shop(s) "
                "in the front's block\n", kill, explore, raid, torch, shops);
    // 10 / 20 / 30 / 40 % by the last table; loose bounds over 60 runs.
    EXPECT(raid >= 8 && raid <= 30);
    EXPECT(torch >= 12 && torch <= 36);
    EXPECT(explore >= 3 && explore <= 24);
    EXPECT(kill <= 16);
    // Below Cease-fire nothing is drawn and the default style stands: Torch.
    gangs[2].stance[0] = goc::core::kStancePeace;
    for (int run = 0; run < 4; ++run)
        for (const auto& n : w->debug_plan_attack(2, 0, 57))
            EXPECT(n.kind == OrderKind::TorchBusiness && flag4(n));
    // At War the second round is the style below the first's: Kill then style 0 (a
    // Torch at each site, no flag), Explore then Kill, Raid then Explore, the
    // flag-4 Torches then Raid.
    gangs[2].stance[0] = goc::core::kStanceWar;
    int site_torch_runs = 0;
    for (int run = 0; run < 60; ++run) {
        const auto notes = w->debug_plan_attack(2, 0, 57);
        bool k = false, e = false, r = false, t0 = false, t4 = false;
        for (const auto& n : notes) {
            if (n.kind == OrderKind::KillPerson) k = true;
            if (n.kind == OrderKind::Explore) e = true;
            if (n.kind == OrderKind::Raid) r = true;
            if (n.kind == OrderKind::TorchBusiness) {
                if (flag4(n)) {
                    t4 = true;
                } else {
                    t0 = true;
                    EXPECT_EQ(n.col, kFrontCol);
                    EXPECT_EQ(n.row, kFrontRow);
                }
            }
        }
        if (t0) {
            ++site_torch_runs;
            EXPECT(k && !e && !r && !t4);
        } else if (k) {
            EXPECT(e && !r && !t4);
        } else if (e) {
            EXPECT(r && !t4);
        } else {
            EXPECT(r);   // the flag-4 Torches (none with no free shop), then the Raid
        }
    }
    std::printf("  60 runs at War: %d began with the Kill style\n", site_torch_runs);
}

// 0x73C3B0 and 0x73D500 on the human's illegal site and territory: the kinds each
// may make, and 55's second strike at the premises' front tile.
GOC_TEST(s10_attack_illegal_and_protection_kinds) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    // The human's illegal premises, made known to g2.
    Cell* site = nullptr;
    for (const Cell& c : w->grid()->cells())
        if (c.premises && c.premises->owner_gang == 0 && c.premises->ill_type <= 14 &&
            c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.type >= 1 && c.type <= 10) {
            site = grid_of(*w).at_mutable(c.fine_col, c.fine_row);
            break;
        }
    if (!site) { std::printf("  (no illegal premises of the human in Scene1)\n"); return; }
    site->known_mask |= static_cast<std::uint8_t>(1u << 2);
    gangs[2].stance[0] = goc::core::kStanceCeaseFire;
    const Cell* host = w->grid()->at(site->premises->tile_col, site->premises->tile_row);
    const bool has_host = host && host->type == 3;
    int raid = 0, kill = 0, explore = 0, bomb = 0, none = 0;
    for (int run = 0; run < 60; ++run) {
        const auto notes = w->debug_plan_attack(2, 0, 55);
        if (w->intel(2, 0).illegal.empty()) { ++none; continue; }
        if (notes.empty()) { ++bomb; continue; }   // style 4 with no free shop
        const OrderKind kind = notes[0].kind;
        for (const auto& n : notes) EXPECT(n.kind == kind);
        if (kind == OrderKind::Raid) {
            ++raid;
            EXPECT_EQ(notes.size(), has_host ? 2u : 1u);
            EXPECT_EQ(notes[0].col, site->fine_col);
            EXPECT_EQ(notes[0].row, site->fine_row);
        } else if (kind == OrderKind::KillPerson) {
            ++kill;
            EXPECT(notes.size() <= 2u);
        } else if (kind == OrderKind::Explore) {
            ++explore;
        } else if (kind == OrderKind::BombBusiness) {
            ++bomb;
            for (const auto& n : notes) EXPECT(flag4(n));
        } else {
            EXPECT(false);   // no Torch at round one, no Smash
        }
    }
    std::printf("  55, 60 runs: kill %d, explore %d, raid %d, bomb %d, list empty %d; site (%u,%u) "
                "host type-3 %d\n", kill, explore, raid, bomb, none, site->fine_col, site->fine_row,
                has_host ? 1 : 0);
    EXPECT_EQ(none, 0);
    EXPECT(raid > 0);
    // 56: Raid off the protection list, Patrol or Extort over the known territory.
    for (int run = 0; run < 40; ++run)
        for (const auto& n : w->debug_plan_attack(2, 0, 56))
            EXPECT(n.kind == OrderKind::Raid || n.kind == OrderKind::Patrol ||
                   n.kind == OrderKind::ExtortBusiness);
}

// 0x73F0F0: nothing on a stance alone. A wave needs the rival near the game's
// target, running for mayor, or gone straight.
GOC_TEST(s10_stop_them_winning_needs_a_reason) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = gangs_of(*w);
    Cell* front = grid_of(*w).at_mutable(kFrontCol, kFrontRow);
    EXPECT(front != nullptr);
    if (!front) return;
    front->known_mask |= static_cast<std::uint8_t>(1u << 2);
    for (std::uint8_t st : {goc::core::kStanceCeaseFire, goc::core::kStanceAggression,
                            goc::core::kStanceWar}) {
        gangs[2].stance[0] = st;
        for (int run = 0; run < 6; ++run) EXPECT(w->debug_plan_attack(2, 0, 59).empty());
    }
    // A territory game the human is within 80% of winning.
    goc::core::VictoryInfo v = w->victory();
    v.type = 1;
    v.target_blocks = w->grid()->claimed_blocks(0) + 1;
    w->set_victory(v);
    EXPECT(w->grid()->claimed_blocks(0) > 80 * v.target_blocks / 100);
    gangs[2].stance[0] = goc::core::kStanceCeaseFire;
    for (int run = 0; run < 6; ++run)
        for (const auto& n : w->debug_plan_attack(2, 0, 59))
            EXPECT(n.kind == OrderKind::ExtortBusiness);
    gangs[2].stance[0] = goc::core::kStanceWar;
    int torch_waves = 0;
    for (int run = 0; run < 24; ++run) {
        const auto notes = w->debug_plan_attack(2, 0, 59);
        bool torch = false;
        for (const auto& n : notes) {
            EXPECT(n.kind == OrderKind::ExtortBusiness || n.kind == OrderKind::TorchBusiness);
            if (n.kind == OrderKind::TorchBusiness) {
                torch = true;
                EXPECT(!flag4(n));
            }
        }
        if (torch) {
            ++torch_waves;
            // One order per known legal site, then per known illegal site.
            EXPECT_EQ(notes.size(), w->intel(2, 0).legal.size() + w->intel(2, 0).illegal.size());
        }
    }
    std::printf("  24 runs at War, human near the block target: %d Torch waves\n", torch_waves);
    EXPECT(torch_waves >= 4 && torch_waves <= 20);
}

// 0x665A90 collects classes 28 / 29 / 31: the leader is the gang's class-30
// command object and never stands among a building's defenders. A rival sent to
// kill the human's accountant fights the men in the HQ; the leader is not one.
GOC_TEST(s10_gang_leader_is_not_a_building_defender) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int defenders_down = 0, intruders_down = 0, entered = 0;
    for (int burn = 0; burn < 16; ++burn) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        w->scheduler().set_speed_level(0);
        w->advance(w->scheduler().tick_seconds());   // the order system's world is set
        if (burn != 0) w->debug_burn_rng(burn * 5);
        auto& all = people_of(*w);
        const std::uint32_t boss1 = w->designated_boss_index1(0);
        const std::uint32_t acct1 = w->gangs()[0].accountant_index1;
        EXPECT(boss1 != 0 && acct1 != 0);
        if (boss1 == 0 || acct1 == 0) return;
        std::size_t att = all.size();
        for (std::size_t i = 0; i < all.size(); ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 2 &&
                all[i].on_map() && all[i].raw_tag == 29) {
                att = i;
                break;
            }
        EXPECT(att < all.size());
        if (att >= all.size()) return;
        // The street nearest the accountant's building.
        const Entity& acct = all[acct1 - 1];
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dc = -r; dc <= r && !placed; ++dc)
                for (int dr = -r; dr <= r && !placed; ++dr) {
                    const int c = acct.fine_col + dc, rr = acct.fine_row + dr;
                    if (c < 0 || rr < 0) continue;
                    if (!w->movement().walkable(c, rr)) continue;
                    all[att].fine_col = static_cast<std::uint16_t>(c);
                    all[att].fine_row = static_cast<std::uint16_t>(rr);
                    all[att].sub_x = all[att].sub_y = 48;
                    placed = true;
                }
        EXPECT(placed);
        if (!placed) return;
        all[att].weapon = 9;       // a pistol: the Kill stays a Kill (0x4D6E40 ph0)
        all[att].firearms = 255;   // he wins most rounds, so the head defender falls
        // Re-pin: one of g2 has just seen the accountant. Unseen, a
        // Kill on a gang's man indoors now ends at the door (0x5DE990 L121-L216: the
        // pursuit goes straight in only for the cases of); this test
        // is about who defends once the hunter is in.
        all[acct1 - 1].seen_cooldown[2] = 166;
        const int before = static_cast<int>(std::count_if(
            all.begin(), all.end(), [](const Entity& e) { return e.gang == 0 && e.alive; }));
        Order o;
        o.kind = OrderKind::KillPerson;
        o.target_index1 = acct1;
        o.target_id = all[acct1 - 1].id;
        w->orders().set_order(att, o);
        for (int t = 0; t < 4000; ++t) {
            w->advance(w->scheduler().tick_seconds());
            const auto* q = w->orders().queue(att);
            const bool live = q && q->current() && q->current()->kind == OrderKind::KillPerson;
            if (!live || !w->entities().all()[att].alive) break;
        }
        const auto& now = w->entities().all();
        const int after = static_cast<int>(std::count_if(
            now.begin(), now.end(), [](const Entity& e) { return e.gang == 0 && e.alive; }));
        if (after < before || !now[att].alive) ++entered;
        defenders_down += before - after;
        if (!now[att].alive) ++intruders_down;
        EXPECT(now[boss1 - 1].alive);
    }
    std::printf("  16 entries: %d fought, %d of the human's men down, %d intruders down, leader "
                "alive in all\n", entered, defenders_down, intruders_down);
    EXPECT(entered >= 8);
    EXPECT(defenders_down > 0);
}

// 0x4D6E40's approach-fail: a Kill whose walk to the target gives up ends, and
// fails. (52,77) is a walkable cell of Scene1 no route reaches (the soak's
// "walk gave up" cell); before the fix the leg was ordered again every time it
// gave up and the order never ended.
GOC_TEST(s10_kill_ends_when_the_walk_gives_up) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = people_of(*w);
    EXPECT(w->movement().walkable(52, 77));
    std::size_t att = all.size(), tgt = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
        if (e.gang == 2 && att == all.size()) att = i;
        if (e.gang == 3 && tgt == all.size()) tgt = i;
    }
    EXPECT(att < all.size() && tgt < all.size());
    if (att >= all.size() || tgt >= all.size()) return;
    // The hunter on the street by his own door; the target on the cell.
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dc = -r; dc <= r && !placed; ++dc)
            for (int dr = -r; dr <= r && !placed; ++dr) {
                const int c = all[att].fine_col + dc, rr = all[att].fine_row + dr;
                if (c < 0 || rr < 0 || !w->movement().walkable(c, rr)) continue;
                all[att].fine_col = static_cast<std::uint16_t>(c);
                all[att].fine_row = static_cast<std::uint16_t>(rr);
                all[att].sub_x = all[att].sub_y = 48;
                placed = true;
            }
    EXPECT(placed);
    all[att].weapon = 9;
    w->orders().clear(tgt);
    all[tgt].fine_col = 52;
    all[tgt].fine_row = 77;
    all[tgt].sub_x = all[tgt].sub_y = 48;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = goc::core::kOrderAggressive;   // as the street look sets it
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = all[tgt].id;
    w->orders().set_order(att, o);
    int t = 0;
    bool live = true;
    for (; t < 20000 && live; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const auto* q = w->orders().queue(att);
        live = q && q->current() && q->current()->kind == OrderKind::KillPerson;
    }
    std::printf("  Kill on a man no route reaches: ended after %d ticks\n", t);
    EXPECT(!live);
    EXPECT(w->entities().all()[tgt].alive);
    EXPECT(w->entities().all()[att].alive);
}

// S24 (replaces s10_ai_recruits_roll_on_retails_scale on main's ruling: its subject, the
// retired HQ spawn's roll, 113cc6df). A rival's recruit is a free hood the weekly supply
// 0x661160 mints at a recruiting site (L635-L642 / L1184-L1191 / L1476-L1483: new(0xCC),
// the ctor 0x6F1AC0 (+0xB8 |= 2), vt+0x0C = 0x6F1BE0 -> 0x4F2730(this, -1)), and 0x6D7080
// hires him from the gang's +0x27C list as he is. 0x4F2730 draws a Character Generation
// row, +0x80 = intMin + rand % intRange and the ten skills min[i] + rand % range[i]; the
// stock file keeps every skill inside 0..63. With no table wired the
// supply draws nothing (its CHOICE, world.cpp), so only the wired case is pinned.
GOC_TEST(s24_supply_mints_hoods_off_character_generation) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto cg = goc::data::CharGenTable::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Character Generation.xtx").string());
    EXPECT(cg.has_value());
    if (!cg) return;
    int top = 0, ilo = 255, ihi = 0;
    for (std::size_t i = 0; i < cg->size(); ++i) {
        const auto& r = cg->record(i);
        for (int k = 0; k < 10; ++k) {
            const int hi = r.skill_min[static_cast<std::size_t>(k)] +
                           std::max(1, r.skill_range[static_cast<std::size_t>(k)]) - 1;
            if (hi > top) top = hi;
        }
        ilo = std::min(ilo, r.int_min);
        ihi = std::max(ihi, r.int_min + std::max(1, r.int_range) - 1);
    }
    EXPECT_EQ(top, 63);   // the stock file's ceiling
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_chargen_table(&*cg);
    // The scene's own free men (section 5 L6, S24) already hold the sites' quotas; they are
    // taken off the city so the supply mints.
    for (Entity& e : const_cast<goc::core::EntityStore&>(w->entities()).all_mutable())
        if (e.kind == EntityKind::Person && e.gang < 0 &&
            (e.raw_tag == 26 || e.raw_tag == 27 || e.raw_tag == 29))
            e.alive = false;
    const std::size_t before = w->entities().all().size();
    w->debug_run_weekly_population();
    int minted = 0, hi = 0, int_out = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = before; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.raw_tag != 29 || e.gang >= 0) continue;
        ++minted;
        EXPECT(e.order_ended);   // the hood ctor 0x6F1AC0 sets +0xB8 bit 1
        for (const std::uint8_t v : e.hood_skills()) hi = std::max<int>(hi, v);
        if (e.intelligence < ilo || e.intelligence > ihi) ++int_out;
    }
    std::printf("  %d hoods minted at the sites, highest skill %d, %d with +0x80 outside %d..%d\n",
                minted, hi, int_out, ilo, ihi);
    EXPECT(minted > 0);
    EXPECT(hi <= 63);
    EXPECT_EQ(int_out, 0);
}

// 0x6D6070 runs 0x6D6DA0 ahead of 0x6D7080 and 0x6D4690. 0x6D6DA0 releases every
// lieutenant on +0xFC and +0x11C into the pool +0x13C (vt+0x158, a new 0xCC hood record
// each), so 0x6D7080's quota pass (L436-L466) finds no team on +0x11C: while the team
// count +0x128 is under clamp(15 * (2 * pool +0x148) / 100, 1, 3) it promotes the pool's
// first best by Intelligence (0x6D55E0(0)) into a fresh 0x284 team. Those men leave the
// pool, so 0x6D4690's free count (L213-L229, the 0x40000-clear members of +0x13C) is the
// pool less the quota (S14; retail's counter 0 on Scene1: 13 / 17 / 22 free men).
// Re-pinned for S23 on main's approval: the quota teams sit out the binding, but 0x6D4690
// step 7 (L484-L668, the recruit wave) then offers them its Recruiting orders, so a quota
// man may hold the week's muster as the host of a team whose captured orders are all
// Recruiting ones, and no other order. The pin read "no order at all" ('s reduction:
// the wave was not ported).
GOC_TEST(s14_ai_quota_lieutenants_sit_out_the_week_binding) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_gang_ai();
    const auto& all = w->entities().all();
    for (std::size_t g = 1; g <= 3; ++g) {
        const auto& free_men = w->debug_ai_week_free(g);
        const auto& quota = w->debug_ai_week_quota(g);
        const std::size_t pool = free_men.size() + quota.size();
        std::size_t want = 15 * (2 * pool) / 100;
        want = want < 1 ? 1 : (want > 3 ? 3 : want);
        int best_free = -1, worst_quota = 256, tag28 = 0, with_order = 0, in_free = 0;
        for (const std::size_t i : free_men) best_free = std::max<int>(best_free, all[i].intelligence);
        for (const std::size_t i : quota) {
            worst_quota = std::min<int>(worst_quota, all[i].intelligence);
            if (all[i].raw_tag == 28) ++tag28;
            const auto* q = w->orders().queue(i);
            if (q && q->has_current()) {
                bool wave_team = false;
                for (const auto& m : w->meetings().meetings()) {
                    if (m.host_index1 != i + 1 || m.captured.empty()) continue;
                    wave_team = true;
                    for (const auto& c : m.captured)
                        if (c.order.kind != OrderKind::Recruit) wave_team = false;
                }
                if (!wave_team) ++with_order;
            }
            if (std::find(free_men.begin(), free_men.end(), i) != free_men.end()) ++in_free;
        }
        std::printf("  g%zu: pool %zu, quota %zu (want %zu), free %zu; quota Intelligence >= %d, "
                    "free <= %d\n", g, pool, quota.size(), want, free_men.size(), worst_quota,
                    best_free);
        EXPECT_EQ(quota.size(), want);
        EXPECT_EQ(tag28, static_cast<int>(quota.size()));
        EXPECT_EQ(with_order, 0);
        EXPECT_EQ(in_free, 0);
        EXPECT(worst_quota >= best_free);
    }
}

// The shared approach-fail (Assault 0x4D6060 / Kidnap 0x4D45B0 phase 1, and the
// same arm in Kill, Guard and Torch): a chase whose leg gives up ends the order,
// it is not ordered again for ever. (52,77) is the Scene1 cell no route reaches.
GOC_TEST(s10_chase_ends_when_the_walk_gives_up) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const OrderKind kind : {OrderKind::TailPerson, OrderKind::Kidnap, OrderKind::AssaultPerson}) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        w->scheduler().set_speed_level(0);
        w->advance(w->scheduler().tick_seconds());
        auto& all = people_of(*w);
        std::size_t att = all.size(), tgt = all.size();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.raw_tag != 29) continue;
            if (e.gang == 2 && att == all.size()) att = i;
            if (e.gang == 3 && tgt == all.size()) tgt = i;
        }
        EXPECT(att < all.size() && tgt < all.size());
        if (att >= all.size() || tgt >= all.size()) return;
        bool placed = false;
        for (int r = 1; r <= 4 && !placed; ++r)
            for (int dc = -r; dc <= r && !placed; ++dc)
                for (int dr = -r; dr <= r && !placed; ++dr) {
                    const int c = all[att].fine_col + dc, rr = all[att].fine_row + dr;
                    if (c < 0 || rr < 0 || !w->movement().walkable(c, rr)) continue;
                    all[att].fine_col = static_cast<std::uint16_t>(c);
                    all[att].fine_row = static_cast<std::uint16_t>(rr);
                    all[att].sub_x = all[att].sub_y = 48;
                    placed = true;
                }
        EXPECT(placed);
        w->orders().clear(tgt);
        all[tgt].fine_col = 52;
        all[tgt].fine_row = 77;
        all[tgt].sub_x = all[tgt].sub_y = 48;
        Order o;
        o.kind = kind;
        o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
        o.target_id = all[tgt].id;
        w->orders().set_order(att, o);
        int t = 0;
        bool live = true;
        for (; t < 6000 && live; ++t) {
            w->advance(w->scheduler().tick_seconds());
            const auto* q = w->orders().queue(att);
            live = q && q->current() && q->current()->kind == kind;
        }
        std::printf("  kind %d toward a man no route reaches: ended after %d ticks\n",
                    static_cast<int>(kind), t);
        EXPECT(!live);
        EXPECT(w->entities().all()[tgt].alive);
    }
    // The officer's arrest walks its own copy of the leg (execute_arrest): it gives
    // up the same way and the man is not cuffed.
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    auto& all = people_of(*w);
    std::size_t cop = all.size(), tgt = all.size(), near = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive) continue;
        if (e.raw_tag == 17 && cop == all.size()) cop = i;
        if (!e.on_map() || e.raw_tag != 29) continue;
        if (e.gang == 3 && tgt == all.size()) tgt = i;
        if (e.gang == 2 && near == all.size()) near = i;
    }
    EXPECT(cop < all.size() && tgt < all.size() && near < all.size());
    if (cop >= all.size() || tgt >= all.size() || near >= all.size()) return;
    // The officer starts on the street by a hood (Scene1's force starts indoors).
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dc = -r; dc <= r && !placed; ++dc)
            for (int dr = -r; dr <= r && !placed; ++dr) {
                const int c = all[near].fine_col + dc, rr = all[near].fine_row + dr;
                if (c < 0 || rr < 0 || !w->movement().walkable(c, rr)) continue;
                all[cop].fine_col = static_cast<std::uint16_t>(c);
                all[cop].fine_row = static_cast<std::uint16_t>(rr);
                all[cop].sub_x = all[cop].sub_y = 48;
                placed = true;
            }
    EXPECT(placed);
    w->orders().clear(tgt);
    all[tgt].fine_col = 52;
    all[tgt].fine_row = 77;
    all[tgt].sub_x = all[tgt].sub_y = 48;
    Order o;
    o.kind = OrderKind::ArrestEscort;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = all[tgt].id;
    w->orders().set_order(cop, o);
    int t = 0;
    bool live = true;
    for (; t < 6000 && live; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const auto* q = w->orders().queue(cop);
        live = q && q->current() && q->current()->kind == OrderKind::ArrestEscort &&
               q->current()->target_index1 == o.target_index1;
    }
    std::printf("  arrest of a man no route reaches: ended after %d ticks\n", t);
    EXPECT(!live);
    EXPECT(!w->entities().all()[tgt].arrested);
}

// A generated city's starting crews (0x6CC190): the boss and the first lieutenant
// take the two fixed stat blocks; the rest roll off Character Generation.txt, the
// first seven on their class's row, the others on the weighted pick. Nobody is off
// the file's 0..63, with the table or without it.
GOC_TEST(s10_generated_crews_roll_on_retails_scale) {
    const fs::path root(GOC_GAME_ROOT);
    const auto tables = goc::data::EconomyTables::load_from_dir((root / "Data").string());
    const auto cg = goc::data::CharGenTable::load((root / "Data" / "Character Generation.xtx").string());
    if (!tables || !cg) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((root / "Data").string(), ver, hor);
    for (const bool with_table : {true, false}) {
        goc::core::CityGenParams p;
        p.seed = 7;
        p.width = 40;
        p.height = 32;
        p.starting_crew = 14;   // past the seven typed men, so plain hoods exist
        const auto r = goc::core::generate_city(p, *tables, nullptr, nullptr, ver, hor, nullptr,
                                                with_table ? &*cg : nullptr);
        EXPECT(r.has_value());
        if (!r) return;
        int crew = 0, top = 0, bosses = 0, lts = 0, int_lo = 255, int_hi = 0;
        using Ten = std::array<std::uint8_t, 10>;
        for (const Entity& e : r->entities) {
            if (e.kind != EntityKind::Person || e.gang < 0) continue;
            // G2 re-pin (main's approval): the arms re-keyed to the ROSTER-B3 model.
            if (e.raw_tag == 31) {
                // The 0x844 command: no skill bytes (0x6CAB20: +172 is his second base), the
                // recode's no-HOODREC default as on the authored boss; +0x80 is 0x460640's
                // abs(rand(0x192)) & 0xFF.
                ++bosses;
                EXPECT(e.hood_skills() == Entity{}.hood_skills());
            } else if (e.raw_tag == 28 && e.has_home) {   // the front's manager has no home
                // v74, the 0x284 (ctor 0x48C950): the template L246-L282, +0x80 = 160 (L276
                // @0x6CC60D).
                ++lts;
                EXPECT(e.hood_skills() == (Ten{8, 20, 20, 4, 35, 12, 20, 32, 32, 40}));
                EXPECT_EQ(static_cast<int>(e.intelligence), 160);
            } else if (e.raw_tag == 29) {
                ++crew;
                EXPECT(e.order_ended);
                if (e.crew_leader_index1 != 0) {
                    // v73, the 0xCC under v74 (+0xC0 @0x6CCBD1): the template L472-L481,
                    // +0x80 = 112 (@0x6CCB40); the hood ctor 0x6F1AC0's +0xB8 bit 1 above.
                    EXPECT(e.hood_skills() == (Ten{12, 32, 32, 4, 12, 12, 40, 20, 20, 12}));
                    EXPECT_EQ(static_cast<int>(e.intelligence), 112);
                }
                if (with_table)
                    for (const std::uint8_t v : e.hood_skills()) top = std::max<int>(top, v);
                else
                    top = std::max({top, static_cast<int>(e.stealth), static_cast<int>(e.intimidation),
                                    static_cast<int>(e.firearms)});
                int_lo = std::min<int>(int_lo, e.intelligence);
                int_hi = std::max<int>(int_hi, e.intelligence);
            }
        }
        std::printf("  %s: %d bosses, %d lieutenants, %d crew, top skill %d, intelligence %d..%d\n",
                    with_table ? "table" : "no table", bosses, lts, crew, top, int_lo, int_hi);
        EXPECT(bosses > 0 && lts > 0 && crew > 0);
        EXPECT(top <= 63);
    }
}

// +0xB8 bit 1 (the fighting set's switch, 0x5D7110 case 0xD): the hood ctor
// 0x6F1AC0 sets it, an order ending sets it (0x4C5D70), Assault ph0 clears it for a
// leader out with his men, and the hood record reader 0x449F00 takes it from the
// byte two after the ten skills. So a scenario's men carry what the file says, and
// a man the game makes starts with it set.
GOC_TEST(s10_order_ended_bit_starts_as_retail_has_it) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    int set[4] = {}, clear[4] = {};   // by class: 28, 29, 31, and 30 (the leader)
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || e.gang < 0) continue;
        const int k = e.raw_tag == 28 ? 0 : e.raw_tag == 29 ? 1 : e.raw_tag == 31 ? 2 : e.raw_tag == 30 ? 3 : -1;
        if (k < 0) continue;
        (e.order_ended ? set : clear)[k]++;
    }
    std::printf("  Scene1 +0xB8 bit 1 set / clear: class 28 %d / %d, class 29 %d / %d, class 31 %d / %d, "
                "class 30 %d / %d\n",
                set[0], clear[0], set[1], clear[1], set[2], clear[2], set[3], clear[3]);
    // By the section the record came from: section 15's top-level records do not
    // carry the hood record's bytes yet, the gang lists' men do.
    for (const int tag : {28, 29, 31}) {
        int by_sec[2][2] = {};   // [top-level 15 / other][set / clear]
        for (const Entity& e : w->entities().all())
            if (e.kind == EntityKind::Person && e.gang >= 0 && e.raw_tag == tag)
                ++by_sec[e.source_section == 15 ? 0 : 1][e.order_ended ? 0 : 1];
        std::printf("    class %d: section-15 top level %d set / %d clear; gang lists %d set / %d clear\n", tag,
                    by_sec[0][0], by_sec[0][1], by_sec[1][0], by_sec[1][1]);
    }
    EXPECT(set[1] + set[2] > 0);   // the file's byte reaches the hoods read through the gang lists
    // A man hired off the pool.
    std::size_t g = 0;
    while (g < w->gangs().size() && !w->gangs()[g].human) ++g;
    EXPECT(g < w->gangs().size());
    if (g >= w->gangs().size()) return;
    w->debug_set_gang_cash(g, 100000);
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);   // Through the register
    EXPECT_EQ(static_cast<int>(w->entities().all().back().raw_tag), 29);
    EXPECT(w->entities().all().back().order_ended);
}

// ---- (onward) ------------------------------------

// The hood the weekly recruitment-site supply makes (0x661160 L635-L642, L1184-L1191,
// L1476-L1483): new(0xCC), the hood ctor 0x6F1AC0, then vt+0x0C, which for the hood class
// (vtable 0x781878) is 0x6F1BE0 -> 0x4F2730(this, -1): the weighted Character Generation
// row, Intelligence and the ten skills off it. Before, he kept the Entity's 128 on every
// skill, twice the file's ceiling of 63; taken on by a Recruit order he walked into the
// human's HQ with E = 125 - (128 - 32) = 29 and +0xB3 at 128 and cut down 21 men in one
// visit. The accountant and the lawyer the supply makes do not take the
// roll: their vt+0x0C (0x4BEF00, 0x75C850) calls no 0x4F2730.
// With no table wired (fixtures only; retail always has the file) his skills are left as
// they were and no draw is taken: CHOICE, so that no table-less fixture's random stream
// moves. The ctor's +0xB8 bit is set either way.
GOC_TEST(s11_supply_minted_hood_rolls_on_retails_scale) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool table : {true, false}) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        if (table) wire_app_chargen_table(*w);
        // Clear the sites, so the supply has to make every free hood it keeps.
        for (Entity& e : people_of(*w))
            if (e.kind == EntityKind::Person && e.gang < 0 && e.raw_tag == 29) e.alive = false;
        const std::size_t before = w->entities().all().size();
        w->debug_run_weekly_population();
        int hoods = 0, off_scale = 0, at_default = 0, ended = 0, others = 0, others_moved = 0;
        int lo = 255, hi = 0;
        for (std::size_t i = before; i < w->entities().all().size(); ++i) {
            const Entity& e = w->entities().all()[i];
            if (e.kind != EntityKind::Person || e.gang >= 0) continue;
            const std::uint8_t ten[10] = {e.stealth, e.intimidation, e.firearms, e.business,
                                          e.organisation, e.skills_aux[0], e.skills_aux[1],
                                          e.skills_aux[2], e.skills_aux[3], e.skills_aux[4]};
            if (e.raw_tag == 26 || e.raw_tag == 27) {
                ++others;
                for (const std::uint8_t s : ten) others_moved += s != 128;
                continue;
            }
            if (e.raw_tag != 29) continue;
            ++hoods;
            bool all_default = true;
            for (const std::uint8_t s : ten) {
                off_scale += s > 63;
                all_default = all_default && s == 128;
                lo = std::min<int>(lo, s);
                hi = std::max<int>(hi, s);
            }
            at_default += all_default;
            ended += e.order_ended;
        }
        std::printf("  %s: %d hoods made, skills %d..%d, %d bytes over 63, %d men at the default, "
                    "%d with +0xB8 bit 1; %d accountants / lawyers made, %d of their bytes moved\n",
                    table ? "table" : "no table", hoods, lo, hi, off_scale, at_default, ended,
                    others, others_moved);
        EXPECT(hoods > 0);
        EXPECT_EQ(others_moved, 0);
        EXPECT_EQ(ended, hoods);          // the ctor 0x6F1AC0: +0xB8 |= 2, table or none
        if (table) {
            EXPECT_EQ(off_scale, 0);
            EXPECT_EQ(at_default, 0);
            EXPECT(hi > lo);              // rolled, not one value
        } else {
            EXPECT_EQ(at_default, hoods);
        }
    }
}

// ---- the Kill's way in to a man indoors ---------------------------
//
// 0x4D6E40 phase 1 (04D/004D6E40.txt L293-L356) enters a building only when the target's
// cell is type 1..11 (0x6064C0) and is the hunter's own cell, and the pursuit goal
// 0x5DE990 (L121-L216) takes him there at once only when the target is
//   (i)   no gang person (0x712D30: class outside 26..31), or the hunter is of no gang,
//   (ii)  class 30, the gang's leader,
//   (iii) class 28 with +0x150 bit 0, a building's occupier,
//   (iv)  gangless and not class 29,
//   (v)   seen by the hunter's gang within 166 person ticks (person +0x5C + gang).
// Any other gang person sends the goal to its search (phase 0 L205-L216 -> phase 1,
//): bar to bar, asking about him (0x4E2130, 0x60B950, 0x4E1F00). Phase 1 never
// ends by itself (the reset 0x460300 L63-L67 deletes it). Not at a bar, the hunter walks to
// 0x4E2130(man), which for a man within 15 cells, not class 30 and not in an HQ is his own
// cell: standing in it in a building is L123-L137's way in.

namespace {

struct IndoorKill {
    bool ran = false;           // a hunter and a street cell beside the building were found
    bool order_ended = false;
    bool failed_msg = false;    // the Kill's failed feedback row
    bool hunter_alive = true;
    bool target_alive = true;
    int others_down = 0;        // people lost besides the hunter and the target
    bool searched = false;      // The order reached the goal's search phase
};

// A hood of `hunter_gang` stood on the street nearest `target1`'s building, a pistol in
// hand, given a Kill on him. Runs until the order ends or the hunter falls.
IndoorKill indoor_kill(World& w, int hunter_gang, std::uint32_t target1, bool seen,
                       std::uint16_t flags) {
    IndoorKill out;
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());   // the order system's world is set
    auto& all = people_of(w);
    if (target1 == 0 || target1 > all.size()) return out;
    std::size_t att = all.size();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (i + 1 != target1 && all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == hunter_gang && all[i].on_map() && all[i].raw_tag == 29) {
            att = i;
            break;
        }
    if (att >= all.size()) return out;
    const Entity& tgt = all[target1 - 1];
    if (w.movement().walkable(tgt.fine_col, tgt.fine_row)) return out;   // not indoors
    bool placed = false;
    for (int r = 1; r <= 4 && !placed; ++r)
        for (int dc = -r; dc <= r && !placed; ++dc)
            for (int dr = -r; dr <= r && !placed; ++dr) {
                const int c = tgt.fine_col + dc, rr = tgt.fine_row + dr;
                if (c < 0 || rr < 0) continue;
                if (!w.movement().walkable(c, rr)) continue;
                all[att].fine_col = static_cast<std::uint16_t>(c);
                all[att].fine_row = static_cast<std::uint16_t>(rr);
                all[att].sub_x = all[att].sub_y = 48;
                placed = true;
            }
    if (!placed) return out;
    all[att].weapon = 9;        // a pistol: the Kill stays a Kill (0x4D6E40 ph0)
    all[att].firearms = 255;    // he wins most rounds, so a fight shows
    for (Entity& e : all) e.seen_cooldown = {};
    if (seen && hunter_gang >= 0 && hunter_gang < 4)
        all[target1 - 1].seen_cooldown[static_cast<std::size_t>(hunter_gang)] = 166;
    std::vector<char> alive0;
    for (const Entity& e : w.entities().all())
        alive0.push_back(e.kind == EntityKind::Person && e.alive ? 1 : 0);
    Order o;
    o.kind = OrderKind::KillPerson;
    o.flags = flags;
    o.target_index1 = target1;
    o.target_id = all[target1 - 1].id;
    w.orders().clear_feedback();
    w.orders().set_order(att, o);
    out.ran = true;
    for (int t = 0; t < 4000 && !out.order_ended; ++t) {
        w.advance(w.scheduler().tick_seconds());
        for (const auto& fb : w.orders().feedback())
            if (fb.kind == OrderKind::KillPerson && fb.entity_index == att) out.failed_msg = true;
        const auto* q = w.orders().queue(att);
        const bool live = q && q->current() && q->current()->kind == OrderKind::KillPerson;
        if (live && q->current()->phase() == goc::core::kOrderPhaseKillSearch) out.searched = true;
        if (!live || !w.entities().all()[att].alive) out.order_ended = true;
    }
    const auto& now = w.entities().all();
    out.hunter_alive = now[att].alive;
    out.target_alive = now[target1 - 1].alive;
    // S32: only deaths within 10 cells of the hunter or the target count. The person-update
    // cadence (6c837f50) moved an unrelated street fight into the 4,000 ticks: g1 men died at
    // (106-107,45), 37-60 cells from the hunter and the target, the same men in every case
    // (each case replays the same Scene1 start), while the Kill under test searched quietly.
    const auto near = [](const Entity& a, const Entity& b) {
        return std::max(std::abs(static_cast<int>(a.fine_col) - static_cast<int>(b.fine_col)),
                        std::abs(static_cast<int>(a.fine_row) - static_cast<int>(b.fine_row))) <= 10;
    };
    out.others_down = 0;
    for (std::size_t i = 0; i < alive0.size() && i < now.size(); ++i)
        if (alive0[i] && !now[i].alive && i != att && i + 1 != target1 &&
            (near(now[i], now[att]) || near(now[i], now[target1 - 1])))
            ++out.others_down;
    return out;
}

// The first live person the predicate takes who stands in a cell no walker can stand on.
template <typename Pred>
std::uint32_t indoor_person(World& w, Pred pred) {
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());   // the movement grid is bound
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (w.movement().walkable(e.fine_col, e.fine_row)) continue;
        if (pred(e, static_cast<std::uint32_t>(i) + 1)) return static_cast<std::uint32_t>(i) + 1;
    }
    return 0;
}

bool walked_in(const IndoorKill& k) {
    return k.ran && (!k.hunter_alive || !k.target_alive || k.others_down > 0);
}
// The Kill went to its search and nobody fought at the house.
bool searched_quietly(const IndoorKill& k) {
    return k.ran && k.searched && !k.failed_msg && k.target_alive && k.others_down == 0;
}

// 0x4E2130 L26-L27 / 0x4E1F00 L52-L53: the man's cell object is type 2 with +0x54 == 10 (the
// recode's premises cell, not type 4, of illegal type 10).
bool in_hq_cell(World& w, const Entity& e) {
    const Cell* x = w.grid()->at(e.fine_col, e.fine_row);
    if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
        x = w.grid()->at(x->master_col, x->master_row);
    return x && x->premises && x->type != 4 && x->premises->ill_type == 10;
}

}  // namespace

// A gang's accountant, lawyer, lieutenant or hood who keeps indoors, and a free hood at
// his site, are none of (i) to (v): the Kill goes to the search (re-pin, main's
// approval). In an HQ, 0x4E2130 and 0x4E1F00 never offer his cell (0x5DE990 L205-L269): the
// hunter searches, no failed message, nobody fights. Not in an HQ and within 15 cells (the
// lieutenant, the free hood), 0x4E2130 gives his own cell and the hunter walks in. The
// rivals' planted order and the human's own run the same executor.
GOC_TEST(s11_kill_needs_a_lead_for_an_unseen_gang_man_indoors) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    struct Case { const char* name; int hunter_gang, target_gang; int tag; std::uint16_t flags; };
    const Case cases[] = {
        {"a rival at the human's accountant", 2, 0, 26, goc::core::kOrderAutoIssued},
        {"a rival at the human's lawyer", 2, 0, 27, goc::core::kOrderAutoIssued},
        {"a rival at the human's lieutenant", 2, 0, 28, goc::core::kOrderAutoIssued},
        {"a rival at the human's hood", 2, 0, 29, goc::core::kOrderAutoIssued},
        {"a rival at a free hood", 2, -1, 29, goc::core::kOrderAutoIssued},
        {"the human's hood at a rival's accountant", 0, 2, 26, 0},
        {"the human's hood at a rival's hood", 0, 2, 29, 0},
    };
    for (const Case& c : cases) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        if (c.target_gang < 0) w->debug_run_weekly_population();   // the supply's free hoods
        if (c.target_gang == 2 && c.tag == 29) {
            // Set-up (af50e21e): once the AI's week is scheduled on 0x4917D0's
            // order time, the opening plan keeps orders for every g2 hood and the first
            // tick walks them all out of their buildings, so this case found nobody
            // indoors. One g2 hood is put back indoors, in his gang's HQ cell, with no
            // order, after that tick; he is the same unseen class-29 gang man indoors the
            // case was written for, and the assertions are unchanged.
            w->scheduler().set_speed_level(0);
            w->advance(w->scheduler().tick_seconds());   // the opening plan's tick
            const auto& g2 = w->gangs()[2];
            const std::uint32_t b2 = w->designated_boss_index1(2);
            auto& ppl = people_of(*w);
            for (std::size_t i = 0; i < ppl.size(); ++i) {
                Entity& e = ppl[i];
                if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang != 2 ||
                    e.raw_tag != 29 || e.custody || e.arrested || e.aboard || i + 1 == b2)
                    continue;
                w->orders().clear(i);
                w->movement().cancel_goto(i);
                e.fine_col = static_cast<std::uint16_t>(g2.hq_col);
                e.fine_row = static_cast<std::uint16_t>(g2.hq_row);
                e.sub_x = 48;
                e.sub_y = 48;
                break;
            }
        }
        const std::uint32_t boss1 =
            c.target_gang >= 0 ? w->designated_boss_index1(static_cast<std::size_t>(c.target_gang)) : 0;
        const std::uint32_t t1 = indoor_person(*w, [&](const Entity& e, std::uint32_t i1) {
            if (e.gang != c.target_gang || e.raw_tag != c.tag || i1 == boss1) return false;
            if (c.tag == 28) {   // a lieutenant, not a building's occupier
                const Cell* x = w->grid()->at(e.fine_col, e.fine_row);
                if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
                    x = w->grid()->at(x->master_col, x->master_row);
                if (x && x->runner_entity == i1) return false;
            }
            return true;
        });
        EXPECT(t1 != 0);
        if (t1 == 0) continue;
        const bool hq = in_hq_cell(*w, w->entities().all()[t1 - 1]);
        const IndoorKill k = indoor_kill(*w, c.hunter_gang, t1, /*seen=*/false, c.flags);
        std::printf("  %s: in HQ %d, ran %d, ended %d, searched %d, failed message %d, hunter "
                    "alive %d, target alive %d, others down %d\n",
                    c.name, hq, k.ran, k.order_ended, k.searched, k.failed_msg, k.hunter_alive,
                    k.target_alive, k.others_down);
        if (hq)
            EXPECT(searched_quietly(k));
        else
            EXPECT(walked_in(k));
    }
}

// (i) A man who is no gang person: the hunter goes straight to his cell.
GOC_TEST(s11_kill_walks_in_on_a_man_of_no_gang_class) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_weekly_population();   // the bench: judges and attorneys at the civic cells
    std::uint32_t t1 = indoor_person(*w, [](const Entity& e, std::uint32_t) {
        return e.raw_tag == 22 || e.raw_tag == 23;
    });
    if (t1 == 0)
        t1 = indoor_person(*w, [](const Entity& e, std::uint32_t) {
            return e.raw_tag < 26 || e.raw_tag > 31;
        });
    EXPECT(t1 != 0);
    if (t1 == 0) return;
    const IndoorKill k = indoor_kill(*w, 2, t1, /*seen=*/false, goc::core::kOrderAutoIssued);
    std::printf("  target tag %u: ran %d, hunter alive %d, target alive %d, others down %d\n",
                w->entities().all()[t1 - 1].raw_tag, k.ran, k.hunter_alive, k.target_alive,
                k.others_down);
    EXPECT(walked_in(k));
}

// (ii) The leader, class 30: straight to the HQ, where the whole idle gang stands.
GOC_TEST(s11_kill_walks_in_on_the_leader) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t boss1 = w->designated_boss_index1(0);
    EXPECT(boss1 != 0);
    const IndoorKill k = indoor_kill(*w, 2, boss1, /*seen=*/false, goc::core::kOrderAutoIssued);
    std::printf("  ran %d, hunter alive %d, leader alive %d, others down %d\n", k.ran, k.hunter_alive,
                k.target_alive, k.others_down);
    EXPECT(walked_in(k));
    EXPECT(k.others_down > 0 || !k.hunter_alive);   // he met the men of the HQ first
}

// (iii) A class 28 who is a building's occupier (+0x150 bit 0): Scene1's front and its owner.
GOC_TEST(s11_kill_walks_in_on_a_buildings_occupier) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const Cell* front = w->grid()->at(kFrontCol, kFrontRow);
    EXPECT(front != nullptr && front->runner_entity != 0);
    if (!front || front->runner_entity == 0) return;
    const std::uint32_t t1 = front->runner_entity;
    EXPECT_EQ(static_cast<int>(w->entities().all()[t1 - 1].raw_tag), 28);
    const IndoorKill k = indoor_kill(*w, 2, t1, /*seen=*/false, goc::core::kOrderAutoIssued);
    std::printf("  ran %d, hunter alive %d, owner alive %d, others down %d\n", k.ran, k.hunter_alive,
                k.target_alive, k.others_down);
    EXPECT(walked_in(k));
}

// (iv) A gangless man who is not a hood: a free accountant or lawyer at his site.
GOC_TEST(s11_kill_walks_in_on_a_gangless_specialist) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_weekly_population();   // the supply stations them
    const std::uint32_t t1 = indoor_person(*w, [](const Entity& e, std::uint32_t) {
        return e.gang < 0 && (e.raw_tag == 26 || e.raw_tag == 27);
    });
    EXPECT(t1 != 0);
    if (t1 == 0) return;
    const IndoorKill k = indoor_kill(*w, 2, t1, /*seen=*/false, goc::core::kOrderAutoIssued);
    std::printf("  target tag %u: ran %d, hunter alive %d, target alive %d, others down %d\n",
                w->entities().all()[t1 - 1].raw_tag, k.ran, k.hunter_alive, k.target_alive,
                k.others_down);
    EXPECT(walked_in(k));
}

// (v) The accountant again, but one of the hunter's gang has just seen him.
GOC_TEST(s11_kill_walks_in_on_a_man_his_gang_has_seen) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::uint32_t acct1 = w->gangs()[0].accountant_index1;
    EXPECT(acct1 != 0);
    const IndoorKill k = indoor_kill(*w, 2, acct1, /*seen=*/true, goc::core::kOrderAutoIssued);
    std::printf("  ran %d, hunter alive %d, accountant alive %d, others down %d\n", k.ran,
                k.hunter_alive, k.target_alive, k.others_down);
    EXPECT(walked_in(k));
}

// Retail's g1 and g2 plant task 58's Kill on their own accountant every week (0x73A130
// and 0x73ED70 have no self test; run 3's census holds kind 26 x 1 for each from week 1),
// a hunter of the same gang would meet no defender (0x665A90 L413-L417 skips his own
// side), and both accountants stand in every ROSTER row to week 12. Sweep B5 is the same
// order from task 59: 0x73F0F0 has no self test either (L158-L165), so a gang that runs
// for mayor may name its own lawyer (L533-L542). Neither man is any of (i) to (v), and both
// stand in g1's HQ, so the Kill searches (0x5DE990 L205-L269; 0x4E2130 / 0x4E1F00 give no HQ
// cell) until the reset 0x460300 L63-L67 deletes it (re-pin, main's approval; C9:
// retail's accountants stand to week 12).
GOC_TEST(s11_a_gangs_kill_on_its_own_accountant_or_lawyer_fails) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const bool lawyer : {false, true}) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        const std::uint32_t t1 =
            lawyer ? w->gangs()[1].attorney_index1 : w->gangs()[1].accountant_index1;
        EXPECT(t1 != 0);
        if (t1 == 0) continue;
        const IndoorKill k = indoor_kill(*w, 1, t1, /*seen=*/false, goc::core::kOrderAutoIssued);
        std::printf("  g1 at its own %s: ran %d, ended %d, searched %d, failed message %d, "
                    "target alive %d\n",
                    lawyer ? "lawyer" : "accountant", k.ran, k.order_ended, k.searched,
                    k.failed_msg, k.target_alive);
        EXPECT(k.ran && k.searched && !k.failed_msg && k.target_alive);
    }
}

// Sweep B5, the planner's side: REJECTED as retail's own behaviour. 59 run with the
// planner as its own rival draws the mayor wave against itself and, one time in three,
// names its own lawyer (0x73F0F0 L272, L533-L542; no compare of task+8 with the planner).
GOC_TEST(s11_stop_winning_runs_against_the_planner_itself) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->politics().campaigning[1] = true;
    const std::uint32_t lawyer1 = w->gangs()[1].attorney_index1;
    EXPECT(lawyer1 != 0);
    int waves = 0, own_lawyer = 0;
    for (int run = 0; run < 48; ++run) {
        const auto notes = w->debug_plan_attack(1, 1, 59);
        if (!notes.empty()) ++waves;
        for (const auto& n : notes)
            if (n.kind == OrderKind::KillPerson) {
                ++own_lawyer;
                EXPECT_EQ(n.target_index1, lawyer1);
            }
    }
    std::printf("  48 runs of 59 by g1 against g1 while it campaigns: %d made orders, %d named its "
                "own lawyer\n", waves, own_lawyer);
    EXPECT(own_lawyer >= 6 && own_lawyer <= 28);   // one in three
}

// Task 58 against the planner itself. Scene1's g1 and g2 read Cease-fire on their own
// stance byte, 0x73A130 has no self test and plants 26 on them, and 0x73ED70 has none
// either: it makes a kind 26 on the accountant of the gang of task+8 (L72-L82). Retail's
// census holds kind 26 x 1 for g1 and for g2 in every week of runs 2 and 3, and none for
// g3 (self byte 1). The recode left that order out ("the self order isn't planted")
// because its Kill landed; it ends at the door now, so it is planted.
GOC_TEST(s11_raise_suspicion_names_the_planners_own_accountant) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_chargen_table(*w);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());
    w->debug_run_gang_ai();
    int own[4] = {};
    for (const auto& n : w->ai_attack_notes())
        if (n.task == 58 && n.kind == OrderKind::KillPerson && n.gang == n.target && n.gang < 4) {
            ++own[n.gang];
            EXPECT_EQ(n.target_index1, w->gangs()[n.gang].accountant_index1);
        }
    std::printf("  the first plan's 58 Kills on the planner's own accountant: g1 %d, g2 %d, g3 %d\n",
                own[1], own[2], own[3]);
    EXPECT_EQ(static_cast<int>(w->gangs()[1].stance[1]), static_cast<int>(goc::core::kStanceCeaseFire));
    EXPECT_EQ(static_cast<int>(w->gangs()[2].stance[2]), static_cast<int>(goc::core::kStanceCeaseFire));
    EXPECT_EQ(own[1], 1);
    EXPECT_EQ(own[2], 1);
    EXPECT_EQ(own[3], 0);
}
