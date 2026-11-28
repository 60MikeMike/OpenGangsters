// (batch 5, 2026-11-05): the last open sim rows - the pins of each
// row.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/economy/gang_finance.h"
#include "core/move/vehicle_aux.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "game/ui/book/hire_page.h"
#include "game/world_queries.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"
#include "deep49_play.h"

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;

namespace {

bool soak_enabled() {   // GOC_SOAK=1, as in test_politics.cpp
#if defined(_MSC_VER)
    char buf[8];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), "GOC_SOAK") == 0 && len != 0;
#else
    return std::getenv("GOC_SOAK") != nullptr;
#endif
}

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

}  // namespace

// --- crime +0x14 bits 5-6 --------------------------------------
// Both ctors set 2 (@0x722DB6 / @0x722E35), 0x723DA0 takes 1 off per run, and
// 0x596640 @0x596B59 counts fresh police-list crimes with no state test, so
// the ninth fresh bombing fills the front page whatever its state.
GOC_TEST(regrade38_decay_gates_mayor_slams) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(static_cast<int>(CrimeEvent{}.decay), 2);
    auto& crimes = w->justice().crimes_mutable();
    crimes.clear();
    const auto filed = [&](int n, CrimeState st, std::uint8_t fresh) {
        for (int i = 0; i < n; ++i) {
            CrimeEvent c;
            c.order_type = 25;
            c.state = st;
            c.decay = fresh;
            c.col = static_cast<std::uint16_t>(i);
            crimes.push_back(c);
        }
    };
    filed(8, CrimeState::Pending, 2);
    EXPECT(w->news_front_slot_free());   // 8 is not more than 8
    filed(1, CrimeState::Dropped, 1);    // no state test: a dropped one counts
    EXPECT(!w->news_front_slot_free());
    crimes.back().decay = 0;             // no longer fresh
    EXPECT(w->news_front_slot_free());

    // 0x723DA0 runs on Pending survivors and states 2/4/5/7, not on 3.
    crimes.clear();
    filed(1, CrimeState::Dropped, 2);
    crimes.back().grace = 3;
    filed(1, CrimeState::Pending, 2);
    crimes.back().suspects.push_back(1);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    goc::core::DefaultRng rng(1234);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(w->justice().crimes()[0].decay), 2);
    // One week lowers it by exactly 1: one store, not the docket pass plus a
    // second one at the head of weekly_tick.
    EXPECT_EQ(static_cast<int>(w->justice().crimes()[1].decay), 1);
    w->justice().weekly_tick(ents, &gangs, rng);
    EXPECT_EQ(static_cast<int>(w->justice().crimes()[1].decay), 0);
}

GOC_TEST(regrade38_decay_round_trip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CrimeEvent c;
    c.order_type = 26;
    c.decay = 1;
    w->justice().crimes_mutable().push_back(c);
    const std::string tmp = goctest::temp_fixture("goc_savestate_decay");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(!w2->justice().crimes().empty());
    if (!w2->justice().crimes().empty())
        EXPECT_EQ(static_cast<int>(w2->justice().crimes().back().decay), 1);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the door wait ---------------------------------------------
// 0x615410: the side's part from the cursor; the x axis at heading 0 / half.
GOC_TEST(regrade12_door_pick_side_and_cursor) {
    goc::core::VehicleAuxTable t;
    t.max.resize(1);
    t.off.resize(1);
    t.max[0] = {{3, 3, 3, 3}, {3, 3, 3, 3}};
    using Off = goc::core::VehicleAuxTable::Off;
    // Part 0 on the +x / +y side, part 1 on the -x / -y side.
    t.off[0] = {{Off{10, 10}, Off{10, 10}, Off{10, 10}, Off{10, 10}},
                {Off{-10, -10}, Off{-10, -10}, Off{-10, -10}, Off{-10, -10}}};
    Entity car;
    car.kind = EntityKind::Vehicle;
    car.raw_tag = 13;
    car.sprite_row = 0;
    car.facing = 0;   // x axis
    car.fine_col = 50;
    car.fine_row = 50;
    Entity p;
    p.fine_col = 51;
    p.fine_row = 50;
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, p, t)), 0);
    EXPECT_EQ(static_cast<int>(car.aux_cursor), 1);
    p.fine_col = 49;
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, p, t)), 1);
    // Facing 1 is off the x axis: the row delta decides.
    car.facing = 1;
    p.fine_col = 49;
    p.fine_row = 51;
    EXPECT_EQ(static_cast<int>(goc::core::aux_pick_door(car, p, t)), 0);
    // 0x615B90 closes every part.
    goc::core::aux_open(car, 0);
    goc::core::aux_step(car, t);
    goc::core::aux_step(car, t);
    EXPECT(goc::core::aux_phase(car, 0) > 0);
    goc::core::aux_reseat(car, t);
    EXPECT_EQ(goc::core::aux_phase(car, 0), -1);
}

// A real week: riders open a door through the part model, the door is still
// open when they leave, and the rollover closes it.
GOC_TEST(regrade12_riders_open_doors_and_rollover_closes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::VehicleAuxTable t;
    t.max.resize(64);
    t.off.resize(64);
    for (std::size_t ty = 0; ty < t.max.size(); ++ty) {
        t.max[ty].assign(2, std::vector<std::uint8_t>(16, 4));
        t.off[ty] = {std::vector<goc::core::VehicleAuxTable::Off>(16, {10, 10}),
                     std::vector<goc::core::VehicleAuxTable::Off>(16, {-10, -10})};
    }
    w->set_vehicle_aux_table(std::move(t));
    w->set_ticks_per_week(1500);
    w->scheduler().set_speed_level(4);
    int opened = 0;
    const auto open_count = [&] {
        int n = 0;
        for (const Entity& e : w->entities().all())
            if (goc::core::aux_vehicle(e) && goc::core::aux_phase(e, 0) +
                                                     goc::core::aux_phase(e, 1) >
                                                 -2)
                ++n;
        return n;
    };
    const std::uint32_t start_week = w->week();
    for (int i = 0; i < 400 && w->week() < start_week + 2; ++i) {
        w->advance(0.25);
        opened = std::max(opened, open_count());
    }
    // The trips in flight finish through the door wait (the bounded stages of
    // driving_week_commutes_end_no_orphans).
    for (int i = 0; i < 220 && w->driving().active_journeys() > 0; ++i) {
        w->debug_run_ticks(250);
        opened = std::max(opened, open_count());
    }
    std::printf("  doors seen open=%d journeys completed=%d aborted=%d\n", opened,
                w->driving().journeys_completed, w->driving().journeys_aborted);
    EXPECT(opened > 0);
    EXPECT(w->driving().journeys_completed > 0);
}

// --- the supply flows and the crowd dispatcher --------------------
namespace {
struct FlowFixture {
    goc::core::Cell* still = nullptr;
    goc::core::Cell* spk = nullptr;
};
FlowFixture flow_fixture(goc::core::World& w, int gang, int stock) {
    FlowFixture f;
    auto& grid = *const_cast<goc::core::CityGrid*>(w.grid());
    // Clear every premises of the gang so only the fixture flows.
    for (auto& c : grid.cells_mutable())
        if (c.premises && c.premises->owner_gang == gang) c.premises->status = 1;
    for (auto& c : grid.cells_mutable()) {
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.is_business())
            continue;
        if (c.premises || c.fine_col < 20 || c.fine_row < 20) continue;
        if (!f.still) f.still = &c;
        else if (!f.spk && c.fine_col > f.still->fine_col + 8) f.spk = &c;
    }
    if (!f.still || !f.spk) return f;
    goc::core::CellPremises a;
    a.ill_type = 8;
    a.owner_gang = static_cast<std::int8_t>(gang);
    a.liquor = static_cast<std::uint16_t>(stock);
    f.still->premises = a;
    f.still->runner_entity = 1;
    goc::core::CellPremises b;
    b.ill_type = 12;
    b.owner_gang = static_cast<std::int8_t>(gang);
    f.spk->premises = b;
    f.spk->runner_entity = 1;
    return f;
}
int crowd_walkers(const goc::core::World& w) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.raw_tag == 12 &&
            e.source_section == 0xFE)
            ++n;
    return n;
}
}  // namespace

// 0x41AC70: a still's whole cases go to a speakeasy by (N + 31) >> 5 crowds,
// one contract and one tag-12 walker each; the sum is capped by the sink.
GOC_TEST(sweep20_crowds_book_contracts_and_walkers) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->econ_state()) return;
    w->advance(0.0);   // re-binds the systems after the move out of world_of
    FlowFixture f = flow_fixture(*w, 1, 6550);
    EXPECT(f.still && f.spk);
    if (!f.still || !f.spk) return;
    const int cap = goc::core::speakeasy_liquor_capacity(*f.spk->premises,
                                                         *w->econ_state());
    EXPECT(cap > 0);
    const int cases = std::min(cap, 65);
    const int crowds = (cases + 31) >> 5;
    const int before = crowd_walkers(*w);
    w->debug_run_supply_flows();
    const auto& contracts = w->gangs()[1].depot.contracts;
    EXPECT_EQ(static_cast<int>(contracts.size()), crowds);
    int moved = 0;
    for (const auto& sc : contracts) {
        moved += sc.cases;
        EXPECT_EQ(static_cast<int>(sc.commodity), 0);
        EXPECT_EQ(static_cast<int>(sc.col), static_cast<int>(f.spk->fine_col));
    }
    EXPECT_EQ(moved, cases);
    EXPECT_EQ(static_cast<int>(f.still->premises->liquor), 6550 - 100 * cases);
    EXPECT_EQ(crowd_walkers(*w) - before, crowds);
    // The rollover's depot pass resolves them; the next dispatch recycles.
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[1].depot.contracts.clear();
    f.still->premises->liquor = 6550;
    w->debug_run_supply_flows();
    EXPECT_EQ(crowd_walkers(*w) - before, crowds);
}

GOC_TEST(sweep20_contracts_v56_round_trip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w || !w->econ_state()) return;
    w->advance(0.0);
    FlowFixture f = flow_fixture(*w, 1, 3000);
    if (!f.still || !f.spk) return;
    w->debug_run_supply_flows();
    const std::size_t n = w->gangs()[1].depot.contracts.size();
    EXPECT(n > 0u);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v56_contracts");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->gangs()[1].depot.contracts.size(), n);
    EXPECT_EQ(crowd_walkers(*w2), crowd_walkers(*w));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the task tree ----------------------------------
using goc::core::GangStrategy;
using goc::core::GangTask;

// 0x6773F0: result 0 destroys every child and replans; result 2 destroys that
// child and skips the one that slid down; a planned non-force task returns
// children ? 1 : 2 without dispatching.
GOC_TEST(sweep14_executor_protocol) {
    GangStrategy st;
    st.set_root(49);
    EXPECT(st.root != nullptr);
    EXPECT_EQ(static_cast<int>(st.active[49]), 1);
    GangTask& root = *st.root;
    std::vector<int> ran;
    int child_result = 1;
    const GangStrategy::Handler h = [&](GangTask& t) -> int {
        ran.push_back(t.type);
        return t.type == 49 ? 1 : child_result;
    };
    EXPECT(st.adopt(root, st.make(14)));
    EXPECT(st.adopt(root, st.make(15)));
    EXPECT(st.adopt(root, st.make(24)));
    EXPECT_EQ(static_cast<int>(st.active[15]), 1);
    // All keep: every child runs, then the root's own handler.
    EXPECT_EQ(st.execute(root, h), 1);
    EXPECT(ran == std::vector<int>({14, 15, 24, 49}));
    // Result 2: child 14 goes, 15 slides into its slot and waits a pass, 24
    // runs and goes too; child_done keeps a non-force root from dispatching.
    ran.clear();
    child_result = 2;
    EXPECT_EQ(st.execute(root, h), 1);
    EXPECT(ran == std::vector<int>({14, 24}));
    EXPECT_EQ(root.children.size(), 1u);
    EXPECT_EQ(static_cast<int>(root.children[0]->type), 15);
    EXPECT_EQ(static_cast<int>(st.active[14]), 0);
    // A planned non-force task is finished without its handler.
    GangTask& kid = *root.children[0];
    kid.planned = true;
    ran.clear();
    EXPECT_EQ(st.execute(kid, h), 2);
    EXPECT(ran.empty());
    // Result 0 destroys every child, clears planned and dispatches.
    EXPECT(st.adopt(root, st.make(24)));
    root.planned = true;
    ran.clear();
    child_result = 0;
    kid.planned = false;
    EXPECT_EQ(st.execute(root, h), 1);
    EXPECT(root.children.empty());
    EXPECT(!root.planned);
    EXPECT(ran.back() == 49);
    // The 20-child cap.
    for (int i = 0; i < 20; ++i) EXPECT(st.adopt(root, st.make(15)));
    EXPECT(!st.adopt(root, st.make(15)));
    EXPECT(root.has_descendant(15));
    EXPECT(!root.has_descendant(49));
    // 0x674590: serials bump only for the byte_7B9F60 set; 26..29 default 15.
    const std::uint32_t s0 = st.serial_ctr;
    auto a = st.make(15);
    EXPECT_EQ(st.serial_ctr, s0);
    auto b = st.make(29);
    EXPECT_EQ(st.serial_ctr, s0 + 1);
    EXPECT_EQ(b->p8, 15);
    st.destroy(std::move(a));
    st.destroy(std::move(b));
}

namespace {
void tree_types(const GangTask& t, std::vector<int>& out) {
    out.push_back(t.type);
    for (const auto& c : t.children) tree_types(*c, out);
}
bool has_type(const std::vector<int>& v, int t) {
    return std::find(v.begin(), v.end(), t) != v.end();
}
}  // namespace

// The planned shape against the runtime census and the AILog
// capture sweep14_ailog_gang1_week3.txt: root 49, then 50 / 25, 22 / 23, the
// Assets branch with GainMoney under it; no never-planted type ever.
GOC_TEST(sweep14_tree_shape_and_v56_round_trip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    for (int week = 0; week < 3; ++week) w->debug_run_gang_ai();
    int checked = 0;
    for (std::size_t g = 0; g < 4 && g < w->gangs().size(); ++g) {
        if (w->gangs()[g].human || !w->gangs()[g].active) continue;
        const GangStrategy& st = w->debug_strategy(g);
        EXPECT(st.root != nullptr);
        if (!st.root) continue;
        ++checked;
        EXPECT_EQ(static_cast<int>(st.root->type), 49);
        std::vector<int> types;
        tree_types(*st.root, types);
        EXPECT(has_type(types, 25));
        EXPECT(has_type(types, 22));
        EXPECT(has_type(types, 41));
        EXPECT(has_type(types, 1));
        // 0x4B0C40 and 0x4B10F0 keep +0x44 clear and +0x46 set: one object each
        // re-plans every week (census: 24 x 4, 31 x 4 in 8 weeks).
        EXPECT(has_type(types, 24));
        EXPECT(has_type(types, 31));
        for (const int dead : {2, 16, 17, 27, 28, 47, 48, 51, 52})
            EXPECT(!has_type(types, dead));
    }
    EXPECT(checked > 0);
    // v56: the tree survives a save / load, node for node.
    const std::string tmp = goctest::temp_fixture("goc_savestate_v56_tree");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    for (std::size_t g = 0; g < 4; ++g) {
        const GangStrategy& a = w->debug_strategy(g);
        const GangStrategy& b = w2->debug_strategy(g);
        EXPECT_EQ(a.serial_ctr, b.serial_ctr);
        EXPECT(a.active == b.active);
        EXPECT_EQ(a.root != nullptr, b.root != nullptr);
        if (!a.root || !b.root) continue;
        std::vector<int> ta, tb;
        tree_types(*a.root, ta);
        tree_types(*b.root, tb);
        EXPECT(ta == tb);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// 0x6761B0's marked blocks each hold an unknown footprint master of type
// 1..10, and its batch sends at most 10 kind-12 orders. Re-pin: the batch
// 0x6753B0 / 0x6756F0 fills each order with several marked blocks (areas of
// 3-12), so the checks read the order's area, not one destination cell.
GOC_TEST(sweep14_scouts_mark_unknown_blocks) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    std::size_t g = 99;
    for (std::size_t i = 0; i < w->gangs().size() && i < 4; ++i)
        if (!w->gangs()[i].human && w->gangs()[i].active) { g = i; break; }
    EXPECT(g != 99u);
    if (g == 99u) return;
    const std::size_t rival = (g + 1) % 4;
    const auto orders = w->debug_plan_scouts(g, static_cast<int>(rival), 40);
    EXPECT(!orders.empty());
    EXPECT(orders.size() <= 10u);
    for (const auto& o : orders) {
        EXPECT(o.kind == goc::core::OrderKind::Explore);
        EXPECT(o.area.count() >= 1);
        for (int by = 0; by < o.area.h; ++by)
            for (int bx = 0; bx < o.area.w; ++bx) {
                if (!o.area.test(bx, by)) continue;
                EXPECT(bx > 0);   // the callback skips column 0
                // a marked block: an unknown footprint master of type 1..10 in
                // rows 1-3, columns 0-3
                bool hit = false;
                for (int row = 1; row <= 3 && !hit; ++row)
                    for (int col = 0; col <= 3 && !hit; ++col) {
                        const auto* c = w->grid()->at(static_cast<std::uint32_t>(bx * 5 + col),
                                                      static_cast<std::uint32_t>(by * 5 + row));
                        hit = c && c->type >= 1 && c->type <= 10 && c->master_col == 0xFFFF &&
                              c->master_row == 0xFFFF && !c->known_to(static_cast<int>(g));
                    }
                EXPECT(hit);
            }
    }
}

// +0x81E is 0 on a scenario load, so the first 0x6DD950 pass halves
// Scene1's War row and every AI stance lands on Peace (retail: 232 -> 116).
GOC_TEST(sweep14_first_stance_pass_halves_the_authored_row) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(static_cast<int>(w->gangs()[3].stance[0]), 4);
    EXPECT_EQ(static_cast<int>(w->gangs()[3].hostility_snapshot[0]), 0);
    w->advance(0.0);   // the opening plan is the first pass
    for (std::size_t g = 1; g < 4; ++g)
        for (std::size_t r = 0; r < 4; ++r)
            if (r != g) EXPECT_EQ(static_cast<int>(w->gangs()[g].stance[r]), 1);
    EXPECT(w->gangs()[1].hostility[3] < 156);
}

// The first wage bill is the sum of every authored +0x7E on the gang
// lists, the lieutenants' nested hoods included. Retail's 0x6D3B20 at load reads
// 3138 / 2604 / 2931 / 3417.
GOC_TEST(deep49_scene1_wage_bill_is_retails) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(w->weekly_wages(0), 3138l);
    EXPECT_EQ(w->weekly_wages(1), 2604l);
    EXPECT_EQ(w->weekly_wages(2), 2931l);
    EXPECT_EQ(w->weekly_wages(3), 3417l);
    // Gang 3's five lieutenants lead four hoods each.
    int led = 0;
    for (const Entity& e : w->entities().all())
        if (e.source_section == 9 && e.raw_tag == 29 && e.crew_leader_index1 != 0) ++led;
    EXPECT_EQ(led, 20);
}

// The front at (112,91) is hosted by g0's tag-28 owner (wage 97), so it
// earns income. Retail's first three weeks book +870 / +886 / +901 legal against the
// $420 running cost alone. The ledger word is rolled, so this pins the band.
GOC_TEST(deep49_scene1_front_host_earns_the_legal_lane) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* c = w->grid()->at(112, 91);
    EXPECT(c != nullptr);
    if (!c) return;
    EXPECT_EQ(static_cast<int>(c->runner_gang), 0);
    EXPECT(c->runner_entity != 0);
    if (c->runner_entity == 0) return;
    const Entity& host = w->entities().all()[c->runner_entity - 1];
    EXPECT_EQ(static_cast<int>(host.raw_tag), 28);
    EXPECT_EQ(static_cast<int>(host.wage), 97);
    w->scheduler().set_speed_level(4);
    int guard = 0;
    while (w->week() < 1 && ++guard < 100000) w->advance(0.25);
    const auto& led = w->last_week().gang_ledgers[0];
    EXPECT(led.legal_income >= 800 && led.legal_income <= 950);
    EXPECT_EQ(static_cast<long long>(led.wages_paid), 3138ll);
    EXPECT_EQ(static_cast<long long>(led.illegal_income), -130ll);
}

// Retail plans at the end of the opening planning window too. By the
// first rollover g3, whose GainMoney row starts with Extort, has racketeered new
// cells, and the others hold their row's first task instead.
GOC_TEST(deep49_scene1_opening_plan_runs_before_the_first_week) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(!w->debug_strategy(3).root);
    w->advance(0.0);
    EXPECT(static_cast<bool>(w->debug_strategy(3).root));
    w->scheduler().set_speed_level(4);
    const int g3_before = w->grid()->claimed_blocks(3);
    int guard = 0;
    while (w->week() < 1 && ++guard < 100000) w->advance(0.25);
    EXPECT(w->grid()->claimed_blocks(3) > g3_before + 20);
}

// Wages now cost an idle human about $2,400 a week. A player who works his
// rackets has to stay ahead of that: each week his people collect what he holds and
// extort the nearest free shops.
//
// R11 (DEEP49-ANCHOR.1; main's set-up ruling): the plan runs as retail can
// book it. Scene1's human has 3 lieutenants (1 / 0 / 0 hoods) and 18 pool hoods
// (gang +0x13C), and retail books every order on a team, priced against its man-weeks
// ((+0x1AC + 1) x 12,000, 0x4917D0). So at the week-0 planning screen the pool hoods go
// round-robin to the lieutenants through the book's assign (0x67ED30: 0x4A2910 unlink,
// 0x48DE90 attach; World::assign_to_team, the SimCommands::assign_team rule), and every
// week the orders are booked in the planning window through World::plan_assign (the
// 0x5B9C00 gate: 0x48F860 / 0x4917D0, the 0x492E80 trim re-booked on -10, a refusal
// dropped as 0x48FAE0 drops it) and released by begin_working_week()'s muster. The crew
// is the class-29 hoods on the human's teams. C18 read retail on this plan: 0 refusals,
// 19 orders a week, $14,694 / 15 blocks and no outcome at counter 20.
namespace {

using deep49::Deep49Play;
using deep49::Deep49Week;
using deep49::deep49_active_play;

void deep49_print(const Deep49Play& r) {
    std::printf("  deep49 burn %3d: teams", r.burn);
    for (const int t : r.team_sizes) std::printf(" %d", t);
    std::printf(" pool %d (assign refused %d); ended wk %d outcome %d; cash %lld blocks %d\n",
                r.pool_left, r.assign_refused, r.end_week, r.outcome, r.cash, r.blocks);
    std::printf("    rivals at the end: g1 $%lld / %d, g2 $%lld / %d, g3 $%lld / %d\n",
                r.rival_cash[1], r.rival_blocks[1], r.rival_cash[2], r.rival_blocks[2],
                r.rival_cash[3], r.rival_blocks[3]);
    for (const Deep49Week& k : r.weeks)
        std::printf("    wk %2d: $%lld blocks %d | L %lld I %lld wages %lld | crew %d held %d free %d"
                    " | booked %d refused %d trimmed %d | extorts won %d/%d\n",
                    k.week, k.cash, k.blocks, k.legal, k.illegal, k.wages, k.crew, k.held,
                    k.free_cells, k.booked, k.refused, k.trimmed, k.extorts_won, k.extorts);
}

int deep49_env_int(const char* name, int fallback) {
#if defined(_MSC_VER)
    char buf[16];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
#else
    if (const char* v = std::getenv(name)) return std::atoi(v);
#endif
    return fallback;
}

}  // namespace

// GOC_SOAK class.
GOC_TEST(deep49_scene1_active_player_stays_solvent) {
    if (!install_present() || !soak_enabled()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    const Deep49Play r = deep49_active_play(0);
    EXPECT(r.cash >= 0);   // Scene1 loaded
    if (r.cash < 0) return;
    deep49_print(r);
    EXPECT(r.outcome == static_cast<int>(goc::core::Outcome::None));   // no bankruptcy, no dead boss
    EXPECT(r.end_week >= 20);
    EXPECT(r.cash > 30000);                 // ahead of his starting cash
    EXPECT(r.blocks > 6);                   // he grew past his start
}

// R11: the same play over Q1's streams (burn 11 * k), printed for the
// coordinator's ruling. A read, not a gate: GOC_SOAK=1 with GOC_Q1_READS=1 runs it, and
// GOC_Q1_STREAMS / GOC_Q1_FIRST pick the streams as in test_lane_q1.cpp.
GOC_TEST(deep49_scene1_active_player_streams_read) {
    if (!install_present() || !soak_enabled() || deep49_env_int("GOC_Q1_READS", 0) == 0) {
        std::printf("  (skipped: GOC_SOAK=1 GOC_Q1_READS=1 runs this)\n");
        return;
    }
    const int n = std::max(1, deep49_env_int("GOC_Q1_STREAMS", 9));
    const int first = std::max(0, deep49_env_int("GOC_Q1_FIRST", 0));
    for (int k = first; k < first + n; ++k) {
        const Deep49Play r = deep49_active_play(11 * k);
        EXPECT(r.cash >= 0);
        deep49_print(r);
    }
}

// Retail's idle Scene1 keeps the human's boss alive through weeks 17-18, when
// the gang goes bankrupt (outcome 9). The recode's human burns at retail's rate
// while wages are paid: retail ends weeks 5 / 10 on 18133-18593 / 5607-7872, the recode
// on 17981 / 5824. A rival's raid and torch then finish the front. Retail
// is bankrupt at the end of week 18 / 17 / 14, the recode at 19, 1 week late. GOC_SOAK class.
GOC_TEST(sweep14_idle_scene1_soak_lasts_like_retail) {
    if (!install_present() || !soak_enabled()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(*w);   // the game the app runs
    wire_app_chargen_table(*w);   // and the men it hires
    wire_app_crime_table(*w);     // and its CrimeTime
    wire_app_economics_table(*w); // and its Economics
    wire_app_people_bank(*w);     // and its people bank's strides
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    int guard = 0;
    std::uint32_t last = w->week();
    while (w->outcome() == goc::core::Outcome::None && w->week() < 22 && ++guard < 800000) {
        w->advance(0.25);
        if (w->week() != last) {
            last = w->week();
            // Q1 (on main's ruling): the week-5 (17500..19000) and week-10
            // (5500..8500) cash bands are held on the median of 9 streams by
            // q1_idle_scene1_pacing_median_of_streams (test_lane_q1.cpp); this stream 0
            // is one of them, printed here.
            std::printf("  wk %u: human $%lld blocks %d %d %d %d stance-to-human %d %d %d\n",
                        last, static_cast<long long>(w->gangs()[0].cash),
                        w->grid()->claimed_blocks(0), w->grid()->claimed_blocks(1),
                        w->grid()->claimed_blocks(2), w->grid()->claimed_blocks(3),
                        w->gangs()[1].stance[0], w->gangs()[2].stance[0],
                        w->gangs()[3].stance[0]);
        }
    }
    std::printf("  ended wk %u outcome %d\n", w->week(), static_cast<int>(w->outcome()));
    // Q1 (on main's ruling): bankrupt (outcome 9) in weeks 13..19, retail's 14..18
    // +/-1, is held on the median of 9 streams by q1_idle_scene1_pacing_median_of_streams
    // (test_lane_q1.cpp; a stream that ends any other way counts as late).
}

// The idle human's weekly ledger, four RNG streams, to lay beside retail's
// MONEY rows (run 2, 2026-11-06 run 3). A read, with the one
// thing all three retail runs agree on pinned: the idle human's boss is never shot.
// GOC_SOAK class.
GOC_TEST(idle_scene1_weekly_ledger_read) {
    if (!install_present() || !soak_enabled()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    // GOC_LEDGER_STREAM=<n> reads that one stream alone. GOC_LEDGER_APP=1 wires
    // every table the app's session does (game/session.cpp inject_tables, less
    // the appearance and vehicle tables) in place of the pinned soak's set.
    bool app_tables = false;
    {
        char buf[8] = {};
        std::size_t len = 0;
#ifdef _MSC_VER
        app_tables = getenv_s(&len, buf, sizeof(buf), "GOC_LEDGER_APP") == 0 && len != 0;
#else
        (void)buf; (void)len;
        app_tables = std::getenv("GOC_LEDGER_APP") != nullptr;
#endif
    }
    // The pinned soak's set carries the people bank's animation shapes (the
    // GOC_LEDGER_BANK=1 switch that added them is gone with it).
    // GOC_LEDGER_STREAMS=<n> reads n streams (burns 0, 11, 22, ...) in place of four.
    const auto env_int = [](const char* name) {
        char buf[16] = {};
        std::size_t len = 0;
#ifdef _MSC_VER
        if (getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0) return std::atoi(buf);
#else
        (void)len;
        (void)buf;
        if (const char* v = std::getenv(name)) return std::atoi(v);
#endif
        return 0;
    };
    const int n_streams = env_int("GOC_LEDGER_STREAMS") > 0 ? env_int("GOC_LEDGER_STREAMS") : 4;
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets assets;
    if (app_tables) {
        static const bool loaded = assets.load(vfs);
        (void)loaded;
    }
    int only = -1;
    {
        char buf[16] = {};
        std::size_t len = 0;
#ifdef _MSC_VER
        if (getenv_s(&len, buf, sizeof(buf), "GOC_LEDGER_STREAM") == 0 && len != 0) only = std::atoi(buf);
#else
        (void)len;
        if (const char* v = std::getenv("GOC_LEDGER_STREAM")) only = std::atoi(v);
        (void)buf;
#endif
    }
    for (int stream = 0; stream < n_streams; ++stream) {
        const int seed = 11 * stream;
        if (only >= 0 && seed != only) continue;
        auto w = world_of("Scene1");
        EXPECT(w.has_value());
        if (!w) return;
        if (app_tables) {
            const auto& a = assets;
            if (a.actions) w->set_actions_table(&*a.actions);
            if (a.combat) w->set_combat_tables(&*a.combat);
            if (a.crime_table) w->set_crime_table(&*a.crime_table);
            if (a.game_constants) w->set_constants(&*a.game_constants);
            if (a.suspicion_table) w->set_suspicion_table(&*a.suspicion_table);
            if (a.cart_table) w->set_cart_table(&*a.cart_table);
            if (a.chargen_table) w->set_chargen_table(&*a.chargen_table);
            if (a.hoods_table) w->set_hoods_table(&*a.hoods_table);
            if (a.names_dat) w->set_names(&*a.names_dat);
            w->set_economics_table(a.econ ? &*a.econ : nullptr);
            if (!a.anim_shapes.empty()) w->set_anim_shapes(a.anim_shapes);
        } else {
            w->set_suspicion_table(suspicion_table_for_tests());
            wire_app_combat_tables(*w);
            wire_app_chargen_table(*w);
            wire_app_crime_table(*w);
            wire_app_economics_table(*w);
            wire_app_people_bank(*w);
        }
        w->set_ticks_per_week(24000);
        w->set_opponents_ai(0);
        w->scheduler().set_speed_level(4);
        if (seed != 0) w->debug_burn_rng(seed);
        const auto members = [&](int g) {
            int n = 0;
            for (const Entity& e : w->entities().all())
                if (e.kind == EntityKind::Person && e.alive && e.gang == g && e.raw_tag >= 26 &&
                    e.raw_tag <= 31)
                    ++n;
            return n;
        };
        std::printf("  stream %d\n", seed);
        if (seed == 0 || only >= 0) {   // who carries each gang's code at load
            for (int g = 0; g <= 3; ++g) {
                int by[4][32] = {};   // [s6-9 roster, s15, hired 0xFF, other][tag]
                for (const Entity& e : w->entities().all()) {
                    if (e.kind != EntityKind::Person || !e.alive || e.gang != g) continue;
                    const int k = e.source_section >= 6 && e.source_section <= 9 ? 0
                                  : e.source_section == 15 ? 1
                                  : e.source_section == 0xFF ? 2 : 3;
                    ++by[k][e.raw_tag & 31];
                }
                std::printf("   g%d people:", g);
                static const char* const kName[4] = {"s6-9", "s15", "hired", "other"};
                for (int k = 0; k < 4; ++k)
                    for (int t = 0; t < 32; ++t)
                        if (by[k][t]) std::printf(" %s tag %d x%d;", kName[k], t, by[k][t]);
                std::printf(" power share %d\n", w->power_share(static_cast<std::size_t>(g)));
            }
        }
        // The rivals' attack orders, counted as each becomes a man's current order:
        // [gang 1..3][Raid, Bomb, Kill, Smash, Torch] x {all, at the human's front block}.
        int atk[4][5][2] = {};
        std::vector<std::uint8_t> was(w->entities().all().size(), 0);
        const auto tally = [&] {
            const auto& all = w->entities().all();
            if (was.size() < all.size()) was.resize(all.size(), 0);
            for (std::size_t i = 0; i < all.size(); ++i) {
                const Entity& e = all[i];
                if (e.kind != EntityKind::Person || e.gang < 1 || e.gang > 3) continue;
                const auto* q = w->orders().queue(i);
                const goc::core::Order* o = q ? q->current() : nullptr;
                const int k = o ? static_cast<int>(o->kind) : 0;
                const int slot = k == 0x15 ? 0 : k == 0x19 ? 1 : k == 0x1A ? 2 : k == 0x1B ? 3 : k == 0x1C ? 4 : -1;
                const std::uint8_t now = slot < 0 ? 0 : static_cast<std::uint8_t>(slot + 1);
                if (now != 0 && was[i] != now) {
                    ++atk[e.gang][slot][0];
                    bool at_human = o->dest_col != 0xFFFF && o->dest_col / 5 == 112 / 5 &&
                                    o->dest_row / 5 == 91 / 5;
                    if (o->target_index1 != 0 && o->target_index1 <= all.size() &&
                        all[o->target_index1 - 1].gang == 0)
                        at_human = true;
                    if (at_human) ++atk[e.gang][slot][1];
                }
                was[i] = now;
            }
        };
        int guard = 0;
        std::uint32_t last = w->week();
        while (w->outcome() == goc::core::Outcome::None && w->week() < 24 && ++guard < 800000) {
            w->advance(0.25);
            tally();
            if (w->week() != last) {
                last = w->week();
                const auto& led = w->last_week().gang_ledgers[0];
                std::printf("   wk %u: cash %lld legal %lld illegal %lld wages %lld pay %d bill %ld "
                            "members %d/%d/%d/%d blocks %d/%d/%d/%d\n",
                            last, static_cast<long long>(w->gangs()[0].cash),
                            static_cast<long long>(led.legal_income),
                            static_cast<long long>(led.illegal_income),
                            static_cast<long long>(led.wages_paid), static_cast<int>(led.pay_level),
                            static_cast<long>(w->weekly_wages(0)), members(0), members(1),
                            members(2), members(3), w->grid()->claimed_blocks(0),
                            w->grid()->claimed_blocks(1), w->grid()->claimed_blocks(2),
                            w->grid()->claimed_blocks(3));
                const goc::core::Cell* front = w->grid()->at(112, 91);
                std::printf("      front block land value %d; men starting attack orders all/at human ",
                            front ? static_cast<int>(front->land_value) : -1);
                for (int g = 1; g <= 3; ++g)
                    std::printf(" g%d R%d/%d B%d/%d K%d/%d S%d/%d T%d/%d;", g, atk[g][0][0],
                                atk[g][0][1], atk[g][1][0], atk[g][1][1], atk[g][2][0], atk[g][2][1],
                                atk[g][3][0], atk[g][3][1], atk[g][4][0], atk[g][4][1]);
                std::printf("\n      rows ");
                for (int g = 0; g <= 3; ++g) {
                    const auto& gd = w->gangs()[static_cast<std::size_t>(g)];
                    std::printf(" g%d st%d%d%d%d h%d,%d,%d,%d", g, gd.stance[0], gd.stance[1],
                                gd.stance[2], gd.stance[3], gd.hostility[0], gd.hostility[1],
                                gd.hostility[2], gd.hostility[3]);
                }
                // The plan just made for the coming week: per gang, task > target, kind x n;
                // the ones at the human in full.
                std::printf("\n      plan ");
                const auto& notes = w->ai_attack_notes();
                for (std::size_t i = 0; i < notes.size(); ++i) {
                    bool seen = false;
                    for (std::size_t j = 0; j < i && !seen; ++j)
                        seen = notes[j].gang == notes[i].gang && notes[j].task == notes[i].task &&
                               notes[j].target == notes[i].target && notes[j].kind == notes[i].kind;
                    if (seen) continue;
                    int n = 0;
                    for (const auto& o : notes)
                        if (o.gang == notes[i].gang && o.task == notes[i].task &&
                            o.target == notes[i].target && o.kind == notes[i].kind)
                            ++n;
                    std::printf(" g%d:%d>g%d k%d x%d;", notes[i].gang, notes[i].task, notes[i].target,
                                static_cast<int>(notes[i].kind), n);
                }
                std::printf("\n");
                for (const auto& o : notes)
                    if (o.target == 0)
                        std::printf("        at human: g%d task %d kind %d flags 0x%x at (%d,%d) target %u\n",
                                    o.gang, o.task, static_cast<int>(o.kind), o.flags,
                                    o.col == 0xFFFF ? -1 : o.col, o.row == 0xFFFF ? -1 : o.row,
                                    o.target_index1);
                for (auto& a : atk)
                    for (auto& b : a) b[0] = b[1] = 0;
            }
        }
        std::printf("   ended wk %u outcome %d\n", w->week(), static_cast<int>(w->outcome()));
        EXPECT(static_cast<int>(w->outcome()) != 8);   // retail: bankrupt 18 / 17 / 14, never killed
    }
}
