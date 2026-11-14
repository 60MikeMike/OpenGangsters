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
    // gang the robber stands at Aggression or War with runs it.
    Cell* c = grid_of(*w).at_mutable(1, 1);
    EXPECT(c != nullptr);
    if (!c) return;
    c->type = 3;
    c->master_col = c->master_row = 0xFFFF;
    c->runner_gang = -1;
    const auto got = w->debug_rob_candidates(2);
    EXPECT_EQ(got.size(), 1u);
    if (!got.empty()) EXPECT_EQ(got[0], (1u << 16) | 1u);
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

// 0x6F1BE0 / 0x6F1CD0: an AI gang's recruit is rolled off Character Generation.txt,
// whose stock rows keep every skill inside 0..63. The staged roll
// gave 60..179, which won every round of the HQ entry fight.
GOC_TEST(s10_ai_recruits_roll_on_retails_scale) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto cg = goc::data::CharGenTable::load(
        (fs::path(GOC_GAME_ROOT) / "Data" / "Character Generation.xtx").string());
    EXPECT(cg.has_value());
    if (!cg) return;
    int top = 0;
    for (std::size_t i = 0; i < cg->size(); ++i)
        for (int k = 0; k < 10; ++k) {
            const auto& r = cg->record(i);
            const int hi = r.skill_min[static_cast<std::size_t>(k)] +
                           std::max(1, r.skill_range[static_cast<std::size_t>(k)]) - 1;
            if (hi > top) top = hi;
        }
    EXPECT_EQ(top, 63);   // the stock file's ceiling
    // Hoods.txt's forty predefined men are read as bytes, uncapped (0x6A23A0 ->
    // 0x6A24C0); the stock file's own range, for the report.
    if (const auto hoods = goc::data::HoodsTable::load(
            (fs::path(GOC_GAME_ROOT) / "Data" / "Hoods.xtx").string())) {
        int lo = 255, hi = 0, over = 0;
        for (std::size_t i = 0; i < hoods->size(); ++i)
            for (const std::uint8_t v : hoods->record(i).skills) {
                lo = std::min<int>(lo, v);
                hi = std::max<int>(hi, v);
                if (v > 63) ++over;
            }
        std::printf("  Hoods.xtx: %zu men, skills %d..%d, %d of %zu values over 63\n", hoods->size(), lo,
                    hi, over, hoods->size() * 10);
    }
    for (int with_table = 0; with_table < 2; ++with_table) {
        auto w = scene1();
        EXPECT(w.has_value());
        if (!w) return;
        if (with_table) w->set_chargen_table(&*cg);
        w->set_ticks_per_week(400);
        w->scheduler().set_speed_level(0);
        int guard = 0;
        while (w->week() < 4 && ++guard < 20000) w->advance(w->scheduler().tick_seconds());
        int hires = 0, hi = 0;
        for (const Entity& e : w->entities().all()) {
            if (e.kind != EntityKind::Person || e.source_section != 0xFF || e.raw_tag != 29) continue;
            if (e.gang < 1 || e.gang > 3) continue;
            ++hires;
            EXPECT(e.order_ended);   // the hood ctor 0x6F1AC0 sets +0xB8 bit 1
            // Off the table all ten are rolled; without it the three channels are.
            if (with_table)
                for (const std::uint8_t v : e.hood_skills()) hi = std::max<int>(hi, v);
            else
                hi = std::max({hi, static_cast<int>(e.stealth), static_cast<int>(e.firearms),
                               static_cast<int>(e.intimidation)});
        }
        std::printf("  %s: %d AI hires by week 4, highest skill %d (%s)\n",
                    with_table ? "table wired" : "no table", hires, hi,
                    with_table ? "all ten" : "the three channels");
        EXPECT(hires > 0);
        EXPECT(hi <= (with_table ? 63 : 39));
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
            if (e.raw_tag == 31) {
                ++bosses;
                EXPECT(e.hood_skills() == (Ten{8, 20, 20, 4, 35, 12, 20, 32, 32, 40}));
                EXPECT_EQ(static_cast<int>(e.intelligence), 160);
            } else if (e.raw_tag == 28 && e.has_home) {   // the front's manager has no home
                ++lts;
                EXPECT(e.order_ended);   // new(0xCC), the hood ctor 0x6F1AC0
                EXPECT(e.hood_skills() == (Ten{12, 32, 32, 4, 12, 12, 40, 20, 20, 12}));
                EXPECT_EQ(static_cast<int>(e.intelligence), 112);
            } else if (e.raw_tag == 29) {
                ++crew;
                EXPECT(e.order_ended);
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
    std::size_t pick = w->hire_pool().size();
    for (std::size_t i = 0; i < w->hire_pool().size(); ++i)
        if (w->hire_pool()[i].tag == 29) { pick = i; break; }
    EXPECT(pick < w->hire_pool().size());
    if (pick >= w->hire_pool().size()) return;
    EXPECT(w->hire(pick));
    EXPECT_EQ(static_cast<int>(w->entities().all().back().raw_tag), 29);
    EXPECT(w->entities().all().back().order_ended);
}
