// (2026-11-06): the rival money path. Task 7's batch (0x694CF0, 0x6753B0,
// 0x6756F0), task 8 (0x694A70) and the Set Up Illegal site rule (0x6923E0). Before
// these a Scene1 rival collected from under half of its rackets and went broke with
// 180 blocks, where retail's (run 2) bank 20,000-30,000 a week.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/group_time.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Order;
using goc::core::OrderArea;
using goc::core::OrderKind;
using goc::core::OrderTimeEnv;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> scene1() {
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

void to_week(goc::core::World& w, std::uint32_t week) {
    w.scheduler().set_speed_level(4);
    int guard = 0;
    while (w.week() < week && ++guard < 200000) w.advance(0.25);
}

Order collect_order() {
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.area.resize(40, 32);
    return o;
}

}  // namespace

// 0x6756F0: blocks move across nearest-next until the 0x5679E0 case 7 tour beats
// 12000. With CrimeTime[7] = 0 a tour along a row costs 400 a block and 240 a step,
// from the from-block: 640 per block after the first. The block that overflows stays
// in the work set for the next order.
GOC_TEST(s2_collect_tour_fill_trims_to_the_week) {
    OrderArea work;
    work.resize(40, 32);
    for (int x = 0; x < 40; ++x) work.set(x, 10);
    OrderTimeEnv env;   // no crime table: CT 0
    Order o = collect_order();
    // A from-cell of (0, 50) reads as block (0, 10): first block costs 400.
    goc::core::collect_tour_fill(o, work, 0, 50, env);
    const int taken = o.area.count();
    EXPECT_EQ(taken, 19);   // 400 + 18 * 640 = 11920; the 20th would be 12560
    EXPECT_EQ(work.count(), 40 - taken);
    EXPECT(goc::core::order_time_cost(o, 0, 50, false, env) <= goc::core::kGroupTimeBudget);
    for (int x = 0; x < taken; ++x) {
        EXPECT(o.area.test(x, 10));
        EXPECT(!work.test(x, 10));
    }
    EXPECT(work.test(taken, 10));
    // o.dest is the 0x5674D0 location: the mean block, cell 2,2.
    EXPECT_EQ(static_cast<int>(o.dest_col), 5 * ((taken - 1) / 2) + 2);
    EXPECT_EQ(static_cast<int>(o.dest_row), 5 * 10 + 2);
    // The next order carries on down the row, and the set runs dry.
    Order next = collect_order();
    goc::core::collect_tour_fill(next, work, 0, 50, env);
    EXPECT(next.area.test(taken, 10));
    EXPECT(next.area.count() > 0);
    EXPECT_EQ(o.area.count() + next.area.count() + work.count(), 40);
}

// The plan books task 7's orders one to a unit (retail: one team each:
// 2-10 kind-7 orders a week). A planned unit that misses the muster hands its order
// to the host (meetings.cpp), so a few can still double up. The stack this replaced
// put four on a unit, and three collectors held the whole book.
GOC_TEST(s2_scene1_collect_orders_spread_over_the_gang) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    to_week(*w, 3);
    const std::uint32_t wk = w->week();
    int guard = 0, best_people = 0, best_orders = 0;
    while (w->week() == wk && ++guard < 400) {
        w->advance(0.25);
        const auto& all = w->entities().all();
        for (int g = 1; g <= 3; ++g) {
            int orders = 0, people = 0;
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (all[i].kind != goc::core::EntityKind::Person || all[i].gang != g) continue;
                const auto* q = w->orders().queue(i);
                if (!q) continue;
                int mine = 0;
                if (q->has_current() && q->current()->kind == OrderKind::CollectProtection)
                    ++mine;
                for (const Order& o : q->pending())
                    if (o.kind == OrderKind::CollectProtection) ++mine;
                if (mine > 0) ++people;
                orders += mine;
            }
            EXPECT(orders <= 10);
            if (orders > best_orders) best_orders = orders;
            if (people > best_people) best_people = people;
        }
    }
    std::printf("  most orders %d, most collectors %d\n", best_orders, best_people);
    EXPECT(best_orders >= 2);
    EXPECT(best_people * 2 >= best_orders);
}

// A rival works its whole book: with the orders one to a team a week's sweeps reach
// nearly every racket on its claimed blocks, and the take is what the demand words
// say. Retail's Scene1 week 5: g1 22,650 + 1,432, g2 19,755 + 1,198, g3 25,721 + 1,142.
// Runs on retail's scenario byte, 0. Paid 127 of 129, 360 of 446,
// 485 of 528; lanes 10,520 - 210, 26,214 + 5,170, 40,623 - 130 (g1 low, g3 high).
// Retail's paid share (one run) at the end of counter 4, the week this
// test samples: g1 202 of 209 (96.7%), g2 243 of 360 (67.5%), g3 350 of 411 (85.2%); counters
// 3 / 5: 79.8-89.1% / 71.9-97.3%. Retail fails a 70% floor, so the floor is 60%, under retail's
// lowest (g2's 67.5%). Counter 4's lanes (legal / illegal) 1,339 / 18,311, 1,101 / 17,975,
// 1,072 / 23,320: 63,118 together.
GOC_TEST(s2_scene1_rivals_collect_most_of_their_rackets) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);   // the app's CrimeTime
    wire_app_economics_table(*w);   // and its Economics
    wire_app_people_bank(*w);       // and its people bank's strides
    // S39 (AI-HIRE, main's approval): retail always loads the table (0x6F1BE0 -> 0x4F2730);
    // the app wires it in Session::inject_tables.
    wire_app_chargen_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    to_week(*w, 4);
    const std::uint32_t wk = w->week();
    int guard = 0;
    std::array<int, 4> paid{}, held{};
    while (w->week() == wk && ++guard < 30000) {
        if (guard % 20 == 0) {
            paid = {};
            held = {};
            for (const Cell& c : w->grid()->cells()) {
                if (c.racket_gang < 0 || c.racket_gang > 3) continue;
                if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
                const auto* claims = w->grid()->block_claims(c.fine_col / 5, c.fine_row / 5);
                if (!claims || (*claims)[static_cast<std::size_t>(c.racket_gang)] == 0) continue;
                ++held[static_cast<std::size_t>(c.racket_gang)];
                if (c.order_flags & 1) ++paid[static_cast<std::size_t>(c.racket_gang)];
            }
        }
        w->advance(0.25);
    }
    long long income = 0;
    for (int g = 1; g <= 3; ++g) {
        const auto& led = w->last_week().gang_ledgers[static_cast<std::size_t>(g)];
        std::printf("  g%d: %d of %d rackets paid, lanes %lld + %lld\n", g,
                    paid[static_cast<std::size_t>(g)], held[static_cast<std::size_t>(g)],
                    static_cast<long long>(led.legal_income),
                    static_cast<long long>(led.illegal_income));
        // (on main's ruling): each rival's 60% paid-share floor, unchanged,
        // is held on the median of 9 RNG streams by q1_s2_paid_share_median_of_streams
        // (test_lane_q1.cpp, GOC_SOAK class). g2's share moves 59.7-68.7% between streams
        // (.2), so this one game prints its reading.
        income += led.legal_income + led.illegal_income;
    }
    EXPECT(income >= 40000);   // the three together; retail's week 4 is 61,000
}

// 0x694A70: the weekly task prices a block by its mean tolerance. An extort's -16/+16
// leaves a keeper at (h - f + 256) >> 1 = 112: under 120, so tier 3, at 3/2 of
// Protection. A plain set, so a later tier 2 can lower it (0x626D20).
GOC_TEST(s2_scene1_increase_protection_reprices_the_block) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    to_week(*w, 2);
    int tier3 = 0, checked = 0;
    const auto* econ = w->econ_state();
    EXPECT(econ != nullptr);
    if (!econ) return;
    for (const Cell& c : w->grid()->cells()) {
        if (c.racket_gang < 1 || c.racket_gang > 3 || c.runner_gang >= 0) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF || !c.occupied) continue;
        if (c.biz_kind >= econ->records.size()) continue;
        const auto* tiers = w->grid()->block_prot_levels(c.fine_col / 5, c.fine_row / 5);
        if (!tiers) continue;
        const int tier = (*tiers)[static_cast<std::size_t>(c.racket_gang)];
        EXPECT_EQ(static_cast<int>(c.racket_level), tier);
        if (tier == 3) ++tier3;
        ++checked;
    }
    EXPECT(checked > 100);
    EXPECT(tier3 > 0);
}

// 0x6923E0: a Set Up Illegal site is a block whose centre lot the gang owns. Scene1's
// rivals own none, so a rich gang's task 6 falls through to Expand (@0x6949C4) and it
// keeps extorting rather than buying a premises a week.
GOC_TEST(s2_scene1_rich_rival_keeps_extorting) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_opponents_ai(1);
    for (std::size_t g = 1; g <= 3; ++g) w->debug_set_gang_cash(g, 500000);
    const auto owned_sites = [&](int g) {
        int n = 0;
        for (const Cell& c : w->grid()->cells())
            if (c.premises && c.premises->owner_gang == g) ++n;
        return n;
    };
    const std::array<int, 4> sites{owned_sites(0), owned_sites(1), owned_sites(2), owned_sites(3)};
    const std::array<int, 4> blocks{w->grid()->claimed_blocks(0), w->grid()->claimed_blocks(1),
                                    w->grid()->claimed_blocks(2), w->grid()->claimed_blocks(3)};
    to_week(*w, 4);
    int grew = 0;
    for (int g = 1; g <= 3; ++g) {
        // Re-pin: retail's rich rival buys sites too, at about one
        // step a week: no more than one site for each of the four weeks.
        EXPECT(owned_sites(g) <= sites[static_cast<std::size_t>(g)] + 4);
        if (w->grid()->claimed_blocks(g) >= blocks[static_cast<std::size_t>(g)] + 20) ++grew;
    }
    EXPECT(grew >= 2);
}
