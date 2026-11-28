// (2026-11-13), retail's team binding (0x6D4690 L173-L438,
// onward). The pure parts: the group merge 0x6D4290, the sizing
// 0x6D5BA0, the two picks 0x6D55E0 / 0x6D5870 and the three binding passes.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "core/sim/ai_teams.h"
#include "test_framework.h"

using goc::core::AiGroup;
using goc::core::AiPlanItem;
using goc::core::AiPoolMan;

namespace {

AiPlanItem item(std::uint8_t kind, std::uint8_t crew, std::uint32_t key, int prio = 0, int pri = 0) {
    AiPlanItem it;
    it.kind = kind;
    it.crew = crew;
    it.key = key;
    it.prio = prio;
    it.priority_byte = pri;
    return it;
}

AiPoolMan man(std::size_t entity, int intelligence, int skill_all = 0) {
    AiPoolMan m;
    m.entity = entity;
    m.intelligence = static_cast<std::uint8_t>(intelligence);
    m.skills.fill(static_cast<std::uint8_t>(skill_all));
    return m;
}

}  // namespace

// 0x6D4290: orders sharing the creating task's serial (+4) join one group while its
// crew is under 10; a full group with the key adds 4 to the next new group's start
// (v30), and the new group's start is the penalty plus the kind's priority byte.
GOC_TEST(s13_group_merge_keys_on_the_task_serial) {
    std::vector<AiPlanItem> v;
    for (int k = 0; k < 10; ++k) v.push_back(item(0x0F, 1, 7, 0, 3));   // a batch of Extorts
    v.push_back(item(0x0F, 1, 7, 0, 3));                                 // the 11th: group full
    v.push_back(item(0x0C, 1, 9, 2, 5));                                 // another task
    v.push_back(item(0x0C, 1, 9, 0, 5));
    const auto g = goc::core::ai_group_orders(v);
    std::printf("  %zu groups: sizes", g.size());
    for (const AiGroup& x : g) std::printf(" %zu(key %u start %d crew %d)", x.items.size(), x.key, x.start, x.crew);
    std::printf("\n");
    EXPECT_EQ(g.size(), 3u);
    if (g.size() != 3) return;
    EXPECT_EQ(g[0].items.size(), 10u);
    EXPECT_EQ(g[0].crew, 10);
    EXPECT_EQ(g[0].start, 3);          // min(+0x54 + priority) over its orders
    EXPECT_EQ(g[1].key, 7u);           // the overflow
    EXPECT_EQ(g[1].start, 4 + 3);      // penalty 4 + the priority byte, +0x54 not added
    EXPECT_EQ(g[2].key, 9u);
    EXPECT_EQ(g[2].items.size(), 2u);
    EXPECT_EQ(g[2].start, 5);          // first order 2 + 5 is not taken at creation; the join's 0 + 5
}

// 0x6D4290 L45-L66: the crew an order brings is read only for the listed kinds and
// never reset, so a Guard (0x1B, not listed) brings the order before it's crew.
GOC_TEST(s13_group_merge_carries_the_last_listed_crew) {
    std::vector<AiPlanItem> v{item(0x0C, 4, 1), item(0x1B, 1, 1), item(0x1B, 1, 2)};
    const auto g = goc::core::ai_group_orders(v);
    EXPECT_EQ(g.size(), 2u);
    if (g.size() != 2) return;
    EXPECT_EQ(g[0].crew, 8);   // 4 + the Guard's carried 4
    EXPECT_EQ(g[1].crew, 4);   // a new group with the carried 4
}

// 0x6D5BA0: +0x28 sums the crews of the listed kinds and keeps the largest
// otherwise; +0x2A the largest crew; +0x2C the skill bits of the picks.
GOC_TEST(s13_group_sizing_sums_or_keeps_the_largest) {
    std::vector<AiPlanItem> v{item(0x0F, 1, 1), item(0x0F, 1, 1), item(0x0F, 3, 1),   // Extort: sums
                              item(0x1A, 2, 2), item(0x1A, 4, 2),                      // Kill: largest
                              item(0x06, 2, 3), item(0x19, 1, 3)};                     // Buy + Bomb
    AiGroup a, b, c;
    a.items = {0, 1, 2};
    b.items = {3, 4};
    c.items = {5, 6};
    goc::core::ai_size_group(a, v);
    goc::core::ai_size_group(b, v);
    goc::core::ai_size_group(c, v);
    EXPECT_EQ(a.wanted, 5);
    EXPECT_EQ(a.largest, 3);
    EXPECT_EQ(a.criteria, 0);
    EXPECT_EQ(b.wanted, 4);
    EXPECT_EQ(b.largest, 4);
    EXPECT_EQ(b.criteria, 0xD0);           // Stealth, Intimidation, Firearms
    EXPECT_EQ(c.wanted, 2);                // the Buy's 2; the Bomb's 1 is not larger
    EXPECT_EQ(c.criteria, 0x208 | 0x20);   // Organisation + Business, the Bomb's bit 5
}

// 0x6D55E0: (+0x80 + the criteria's skills) / (1 + bits), the first best; 0x6D5870
// adds Organisation (+0xB5) to the same score.
GOC_TEST(s13_picks_score_as_retail) {
    std::vector<AiPoolMan> pool{man(10, 100, 50), man(11, 60, 90), man(12, 100, 50)};
    pool[0].skills[9] = 0;
    pool[2].skills[9] = 200;
    // Draft on Firearms (bit 7): 75, 75, 75 -> the first.
    EXPECT_EQ(goc::core::ai_pick_man(pool, 0x80, false), 0u);
    // Promote on Firearms: + Organisation -> man 12.
    EXPECT_EQ(goc::core::ai_pick_man(pool, 0x80, true), 2u);
    // No bits: the +0x80 byte alone.
    EXPECT_EQ(goc::core::ai_pick_man(pool, 0, false), 0u);
    EXPECT_EQ(goc::core::ai_pick_man({}, 0, false), SIZE_MAX);
}

// 0x6D4690 L249-L438: pass 1 up to each group's largest crew, pass 2 the staircase
// (round r serves the first r groups still wanting), pass 3 the rest one a group.
GOC_TEST(s13_binding_passes_fill_as_retail) {
    std::vector<AiGroup> g(3);
    g[0].wanted = 3; g[0].largest = 1;
    g[1].wanted = 2; g[1].largest = 2;
    g[2].wanted = 0; g[2].largest = 0;   // nothing wanted: pass 3 only
    std::vector<AiPoolMan> pool;
    for (std::size_t i = 0; i < 8; ++i) pool.push_back(man(100 + i, 50));
    goc::core::ai_assign_men(g, pool);
    std::printf("  men: %zu / %zu / %zu\n", g[0].men.size(), g[1].men.size(), g[2].men.size());
    // Pass 1: 1 and 2; pass 2: two more to group 0 (rounds 1 and 2); pass 3: the
    // last 3 one a group in turn.
    EXPECT_EQ(g[0].men.size(), 4u);
    EXPECT_EQ(g[1].men.size(), 3u);
    EXPECT_EQ(g[2].men.size(), 1u);
    EXPECT_EQ(g[0].men.front(), 100u);   // the pool's first, promoted
    // A pool smaller than the wants: pass 1 alone, groups in order.
    std::vector<AiGroup> h(2);
    h[0].wanted = 4; h[0].largest = 4;
    h[1].wanted = 4; h[1].largest = 4;
    goc::core::ai_assign_men(h, {man(1, 50), man(2, 50), man(3, 50)});
    EXPECT_EQ(h[0].men.size(), 3u);
    EXPECT_EQ(h[1].men.size(), 0u);
}

// ---------------------------------------------------------------------------
// Task 29's batch 0x6753B0 fills each Explore order with
// marked blocks, nearest-first from the HQ, while its tour stays inside the
// week (0x6756F0), at most 10 orders. Retail's run: 16-18 Explore orders a gang
// over its tasks, areas of 3-12 blocks. The recode sent one block an order.
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

#include "core/orders/group_time.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"

namespace {

std::optional<goc::core::World> s13_scene1() {
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

GOC_TEST(s13_explore_batch_fills_orders_with_blocks) {
    auto w = s13_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_ticks_per_week(24000);   // the app's week (the scout budget reads it)
    w->advance(0.0);
    const std::size_t g = 1;
    const auto orders = w->debug_plan_scouts(g, 15, 40);   // self-scout, as week 0's
    goc::core::OrderTimeEnv env;
    env.grid = w->grid();
    env.entities = &w->entities();
    const auto& gd = w->gangs()[g];
    int largest = 0, total = 0;
    std::vector<int> areas;
    goc::core::OrderArea seen;
    for (const auto& o : orders) {
        EXPECT(o.kind == goc::core::OrderKind::Explore);
        EXPECT_EQ(static_cast<int>(o.crew), 1);
        const int n = o.area.count();
        areas.push_back(n);
        largest = std::max(largest, n);
        total += n;
        EXPECT(n >= 1);
        EXPECT(goc::core::order_time_cost(o, gd.hq_col, gd.hq_row, false, env) <= goc::core::kGroupTimeBudget);
        if (seen.w == 0) seen.resize(o.area.w, o.area.h);
        for (int by = 0; by < o.area.h; ++by)
            for (int bx = 0; bx < o.area.w; ++bx)
                if (o.area.test(bx, by)) {
                    EXPECT(!seen.test(bx, by));   // no block in two orders
                    seen.set(static_cast<std::uint16_t>(bx), static_cast<std::uint16_t>(by));
                }
    }
    std::printf("  %zu orders over %d blocks; areas", orders.size(), total);
    for (const int n : areas) std::printf(" %d", n);
    std::printf("\n");
    EXPECT(orders.size() >= 2u && orders.size() <= 10u);
    EXPECT(largest >= 3);                       // several blocks an order
    EXPECT(total > static_cast<int>(orders.size()));
}

// Retail's opening plan. Counter 0 of Scene1: g1 and g2 plant
// no Extort, and g3 plants 10 from ONE task-15 (serial 6, its second GainMoney's).
// task 6's step (0x6937D0) plants no Expand of its own; the recode's staged
// "a task-6 step also plants Expand" (reduction) gave every gang an
// extra batch: g1 / g2 10 each, g3 20.
GOC_TEST(s13_opening_plan_extort_as_retail) {
    auto w = s13_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_ticks_per_week(24000);
    w->advance(0.0);   // the opening plan
    int extort[4] = {};
    const auto& all = w->entities().all();
    for (const goc::core::Meeting& m : w->meetings().meetings())
        for (const goc::core::CapturedOrder& c : m.captured)
            if (c.order.kind == goc::core::OrderKind::ExtortBusiness && m.gang >= 0 && m.gang < 4)
                ++extort[m.gang];
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (all[i].gang < 0 || all[i].gang > 3) continue;
        const goc::core::OrderQueue* q = w->orders().queue(i);
        if (!q) continue;
        if (q->current() && q->current()->kind == goc::core::OrderKind::ExtortBusiness) ++extort[all[i].gang];
        for (const auto& o : q->pending())
            if (o.kind == goc::core::OrderKind::ExtortBusiness) ++extort[all[i].gang];
    }
    std::printf("  opening Extort orders kept: g1 %d, g2 %d, g3 %d\n", extort[1], extort[2], extort[3]);
    EXPECT_EQ(extort[1], 0);
    EXPECT_EQ(extort[2], 0);
    EXPECT(extort[3] > 0 && extort[3] <= 10);   // one batch of 10, less the week's refusals
}
