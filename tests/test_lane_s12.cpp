// (on): the held pacing stack on one combined state. The AI's
// recruits are paid what the hire register 0x6D8D10 pays: the 0x460A20 quote.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/move/traffic.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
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
    wire_app_chargen_table(w);
    return w;
}

auto& people_of(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

}  // namespace

// 0x6D7080 (the AI's weekly hire loop) hands each man it takes to the hire register
// 0x6D8D10 (L302, L421, L510), and the register stamps the gang into +0x84, quotes him
// with 0x460A20 (L32 via the thunk 0x404A16) and pays exactly that: +0x7E := +0x9A
// (L34). The recode's hire wave drew 24 + 8 * rand(4) and left the demand at 0, so the
// first weekly reset (0x460300 L131-L135) raised the demand to the quote and the man,
// paid a quarter to a half of it, lost 16 to 32 loyalty a week and walked out.
GOC_TEST(s12_ai_weekly_hire_pays_the_quote) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    int hires = 0, at_quote = 0, demand_is_wage = 0, low_band = 0;
    // Set-up and count re-pinned for S24 (main's approval): the HQ spawn that minted the
    // hires is retired (113cc6df); 0x6D7080 hires only from the gang's +0x27C list, which a
    // Recruit order fills and a 400-tick week never lets one finish. So, after the opening
    // plan, two free hoods are listed on each rival's list, and the hires counted are those
    // men, by id: the same turn's binding may make one a tag-28 head (retail's 0x6D5870),
    // so the count no longer reads the tag.
    w->advance(w->scheduler().tick_seconds());
    std::vector<std::size_t> listed;
    {
        auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
        for (std::size_t g = 1; g <= 3; ++g)
            for (int k = 0; k < 2; ++k) {
                const auto& gd = w->gangs()[g];
                Entity fa;
                fa.id = 0xFA241000u + static_cast<std::uint32_t>(g * 8 + static_cast<std::size_t>(k));
                fa.kind = EntityKind::Person;
                fa.raw_tag = 29;
                fa.source_section = 0xFE;
                fa.gang = -1;
                fa.fine_col = static_cast<std::uint16_t>(gd.hq_col + 1);
                fa.fine_row = static_cast<std::uint16_t>(gd.hq_row + 1);
                fa.intelligence = static_cast<std::uint8_t>(40 + 10 * k);   // CharGen's scale
                fa.stealth = static_cast<std::uint8_t>(20 + 5 * k);
                fa.intimidation = 30;
                fa.firearms = static_cast<std::uint8_t>(25 + 9 * k);
                ents.add(fa);
                listed.push_back(ents.all().size() - 1);
                w->debug_list_recruit(g, static_cast<std::uint32_t>(ents.all().size()));
            }
    }
    std::vector<bool> counted(listed.size(), false);
    int guard = 0;
    while (w->week() < 4 && ++guard < 40000) {
        const std::uint32_t wk = w->week();
        w->advance(w->scheduler().tick_seconds());
        if (w->week() == wk) continue;
        // The rollover just ran the weekly hire: a listed man now in a rival gang is a hire.
        const auto& all = people_of(*w);
        for (std::size_t n = 0; n < listed.size(); ++n) {
            const Entity& e = all[listed[n]];
            if (counted[n] || e.gang < 1 || e.gang > 3) continue;
            counted[n] = true;
            ++hires;
            // The quote at hire. 0x6D8D10 quotes class 29; a hire the same
            // weekly makes a quota head is class 31 now, and 0x499F80 kept his wage.
            Entity q = e;
            q.type_index = 29;
            if (e.wage == goc::core::wage_quote(q)) ++at_quote;
            if (e.wage_demand == e.wage) ++demand_is_wage;
            if (e.wage >= 24 && e.wage <= 48 && e.wage % 8 == 0) ++low_band;
        }
    }
    std::printf("  %d AI hires by week 4: %d paid their quote, %d with demand == wage, %d on the "
                "old 24 + 8n draw\n", hires, at_quote, demand_is_wage, low_band);
    EXPECT(hires > 0);
    EXPECT_EQ(at_quote, hires);
    EXPECT_EQ(demand_is_wage, hires);
}

// 0x460300 L72-L91: the weekly person reset deletes the member's order and, for a
// person with an employer who is not held, sets his position (vt+0x04, the canonical
// setPos 0x7125C0) to the employer's +0x2D0, the gang's HQ cell. Retail's run 2 / run 3
// ROSTER rows (+0x04 / +0x06) put 85-95% of every gang on its HQ cell at each dumped
// rollover; the recode left its men wherever the week ended. The reset has no
// player-gang exception (0x460300 tests none; its caller, the gang weekly 0x6CFB30,
// runs for all four gangs at the rollover's step 27), so the human's men
// stand in his HQ at the week's start too, their orders gone. A held man (+0x84 bit 7,
// set by Person_Arrest 0x4616D0 and by a kidnap's seize, 0x4D45B0) keeps his place (L90).
GOC_TEST(s12_weekly_reset_puts_the_members_at_the_hq) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    int guard = 0;
    while (w->week() < 1 && ++guard < 40000) w->advance(w->scheduler().tick_seconds());
    EXPECT_EQ(w->week(), 1u);
    // One of the human's men gets a walk order away from the HQ; one of g1's men is
    // held (cuffed where he stands, a few cells off his HQ). Both before the rollover.
    auto& all_m = people_of(*w);
    const auto first_member = [&](int g, std::size_t skip) {
        for (std::size_t i = 0; i < all_m.size(); ++i) {
            const Entity& e = all_m[i];
            if (i != skip && e.kind == EntityKind::Person && e.alive && e.gang == g &&
                e.raw_tag == 29 && e.wage > 0 && !e.custody && !e.arrested && !e.aboard)
                return i;
        }
        return SIZE_MAX;
    };
    const std::size_t mine = first_member(0, SIZE_MAX);
    const std::size_t held = first_member(1, SIZE_MAX);
    EXPECT(mine != SIZE_MAX && held != SIZE_MAX);
    if (mine == SIZE_MAX || held == SIZE_MAX) return;
    int held_c = -1, held_r = -1;
    {
        const auto& g1 = w->gangs()[1];
        for (int d = 4; d <= 12 && held_c < 0; ++d)
            if (w->movement().walkable(g1.hq_col + d, g1.hq_row)) {
                held_c = g1.hq_col + d;
                held_r = g1.hq_row;
            }
        EXPECT(held_c >= 0);
        all_m[held].fine_col = static_cast<std::uint16_t>(held_c);
        all_m[held].fine_row = static_cast<std::uint16_t>(held_r);
        all_m[held].arrested = true;   // the +0x84 bit 7 the reset tests (L90)
        w->orders().clear(held);
    }
    goc::core::Order walk;
    walk.kind = goc::core::OrderKind::GoTo;
    // A short walk (inside the walking range, so no car journey takes him aboard).
    int walk_c = -1;
    for (int d = 6; d <= 12 && walk_c < 0; ++d)
        if (w->movement().walkable(w->gangs()[0].hq_col + d, w->gangs()[0].hq_row)) walk_c = d;
    EXPECT(walk_c > 0);
    walk.dest_col = static_cast<std::uint16_t>(w->gangs()[0].hq_col + walk_c);
    walk.dest_row = static_cast<std::uint16_t>(w->gangs()[0].hq_row);
    w->orders().clear(mine);
    w->orders().assign(mine, walk);
    std::size_t before = 0;   // the people who stood somewhere before this rollover
    while (w->week() < 2 && ++guard < 40000) {
        before = w->entities().all().size();
        // The held man stands cuffed where he is until the rollover (nothing in the
        // week moves him): only the reset could.
        all_m[held].fine_col = static_cast<std::uint16_t>(held_c);
        all_m[held].fine_row = static_cast<std::uint16_t>(held_r);
        all_m[held].arrested = true;
        w->advance(w->scheduler().tick_seconds());
    }
    EXPECT_EQ(w->week(), 2u);
    // L72-L78: the human's man lost the walk with his order; L91: he is in the HQ.
    EXPECT(!w->orders().queue(mine) || !w->orders().queue(mine)->has_current());
    EXPECT_EQ(static_cast<int>(w->entities().all()[mine].fine_col), w->gangs()[0].hq_col);
    EXPECT_EQ(static_cast<int>(w->entities().all()[mine].fine_row), w->gangs()[0].hq_row);
    // L90: the held man stays where he was held.
    EXPECT_EQ(static_cast<int>(w->entities().all()[held].fine_col), held_c);
    EXPECT_EQ(static_cast<int>(w->entities().all()[held].fine_row), held_r);
    // Who the reset reaches: wage earners other than the command's own person, not a
    // manager posted at a cell, not held, not riding a car.
    std::vector<char> posted(w->entities().all().size(), 0);
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.runner_entity > 0 && c.runner_entity <= posted.size()) posted[c.runner_entity - 1] = 1;
    for (std::size_t g = 0; g < 4; ++g) {
        const auto& gd = w->gangs()[g];
        if (!gd.active) continue;
        int reached = 0, at_hq = 0;
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < before; ++i) {   // the rollover's own hires aside
            const Entity& e = all[i];
            if (e.kind != EntityKind::Person || !e.alive || e.custody || e.arrested || e.aboard)
                continue;
            if (e.gang != static_cast<int>(g) || e.wage == 0 || e.raw_tag == 31) continue;
            if (!(e.raw_tag >= 26 && e.raw_tag <= 31) && e.source_section != 0xFF) continue;
            if (e.raw_tag == 28 && posted[i]) continue;
            ++reached;
            if (e.fine_col == gd.hq_col && e.fine_row == gd.hq_row) ++at_hq;
        }
        std::printf("  g%zu: %d of %d reset members on the HQ cell (%d,%d) after the week-2 rollover\n",
                    g, at_hq, reached, gd.hq_col, gd.hq_row);
        EXPECT(reached > 0);
        EXPECT_EQ(at_hq, reached);
    }
}

// The Recruit order 0x4CF0A0 does not set a wage: an accepted offer puts the man on the
// recruiter's gang pool (+0x27C, L209-L345 targeted, L728-L866 at a site) and the weekly
// 0x6D7080 hires him from it through the same register 0x6D8D10. The recode's executor
// joins him at once (pool-insert = join, documented there), so the register's wage and
// demand are stamped at the join. Before: a free man (wage 0) drew 24 + 8 * rand(4) and
// kept demand 0; a man poached from another gang kept his old wage.
GOC_TEST(s12_recruit_order_hire_pays_the_quote) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    // A rival's hood is the recruiter (one standing outdoors when there is one).
    std::size_t rec = SIZE_MAX;
    for (int outdoor = 1; outdoor >= 0 && rec == SIZE_MAX; --outdoor)
        for (std::size_t i = 0; i < all.size() && rec == SIZE_MAX; ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == 1 && e.raw_tag == 29 &&
                !e.arrested && !e.custody &&
                (!outdoor || w->movement().walkable(e.fine_col, e.fine_row)))
                rec = i;
        }
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    w->debug_set_gang_budget(1, 5000);
    // Set-up re-pinned for S24 (main's approval): the spot is the nearest type-3 site of
    // kind 91 / 57 / 124 (its master cell), the free men on the next cell. An AI order with
    // no person runs 0x4CF0A0's area form, and 0x4D8EA0's kind-15 arm takes only a type
    // 3 / 9 building, so the street cell the pin used is never offered.
    int dest_c = -1, dest_r = -1, best = 1 << 30;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_kind != 91 && c.biz_kind != 57 && c.biz_kind != 124) continue;
        const int d = std::abs(c.fine_col - all[rec].fine_col) + std::abs(c.fine_row - all[rec].fine_row);
        if (d < best) {
            best = d;
            dest_c = c.fine_col;
            dest_r = c.fine_row;
        }
    }
    EXPECT(dest_c >= 0);
    if (dest_c < 0) return;
    // Three free hoods beside the spot, as the weekly supply 0x661160 stations them, with
    // skills on Character Generation's scale (0..63) so the quote is not the base alone.
    // S25 set-up re-pin (main's approval): 0x4CF0A0 ph3 (L553-L861) sweeps the occupant chain
    // of the type 1..10 building at the order's cell, so the men stand on the site itself, and
    // it refuses a hood whose top skill passes (40 + Intelligence) / 4 (L600-L604), so their
    // skills sit low on that scale (top = Intelligence / 4, 10..15).
    const std::size_t first = all.size();
    for (int k = 0; k < 3; ++k) {
        Entity fa;
        fa.id = 0xFA120000u + static_cast<std::uint32_t>(k);
        fa.kind = EntityKind::Person;
        fa.raw_tag = 29;
        fa.source_section = 0xFE;
        fa.gang = -1;
        fa.fine_col = static_cast<std::uint16_t>(dest_c);
        fa.fine_row = static_cast<std::uint16_t>(dest_r);
        fa.intelligence = static_cast<std::uint8_t>(40 + 10 * k);
        fa.stealth = static_cast<std::uint8_t>(5 + 2 * k);
        fa.intimidation = 8;
        fa.firearms = static_cast<std::uint8_t>(6 + 2 * k);
        fa.business = 4;
        fa.organisation = 5;
        fa.skills_aux = {3, 4, 5, 6, 7};
        ents.add(fa);
    }
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int t = 0; t < 3000 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(rec)->has_current());
    // Set-up re-pinned for S23 (main's approval): an AI gang's Recruit order lists the men on
    // its +0x27C (0x4CF0A0), and the weekly hire 0x6D7080 takes them through the register
    // 0x6D8D10, which stamps the quote. A byte above 3 skips the cull (L111, LABEL_13), and a
    // treasury / (22 - a) over the wage bill keeps the third clause open (L272), so all three
    // listed men are hired.
    std::printf("  listed on g1's +0x27C: %zu\n", w->recruit_list(1).size());
    goc::core::VictoryInfo v = w->victory();
    v.opponents_ai = 4;   // set_victory takes the raw byte (no 0..3 clamp)
    w->set_victory(v);
    w->debug_set_gang_cash(1, 1000000);
    // S24 set-up re-pin (main's approval): a failed Explore on +0x828 (C4: retail's opening plan
    // drops 13-15 Explores a gang), which 0x6F9F60 reads for a free man (0x6D7080 L285-L286).
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    w->debug_run_ai_recruit(1);
    int hired = 0;
    for (std::size_t i = first; i < first + 3; ++i) {
        const Entity& e = w->entities().all()[i];
        if (e.gang != 1) continue;
        ++hired;
        const int quote = goc::core::wage_quote(e);
        std::printf("  hire %zu: wage %u demand %u quote %d\n", i, e.wage, e.wage_demand, quote);
        EXPECT_EQ(static_cast<int>(e.wage), quote);
        EXPECT_EQ(e.wage_demand, e.wage);
    }
    EXPECT_EQ(hired, 3);
}

namespace {

// A rival's field unit standing on the map, and a planned order for him.
// (The one nearest his gang's HQ, so an order far from him is far from the HQ too.)
std::size_t rival_unit(World& w, int g) {
    const auto& all = w.entities().all();
    const auto& gd = w.gangs()[static_cast<std::size_t>(g)];
    std::size_t best = SIZE_MAX;
    int best_d = 1 << 30;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == g &&
            (e.raw_tag == 29 || e.raw_tag == 28) && !e.custody && !e.arrested) {
            const int d = std::abs(e.fine_col - gd.hq_col) + std::abs(e.fine_row - gd.hq_row);
            if (d < best_d) {
                best_d = d;
                best = i;
            }
        }
    }
    return best;
}
goc::core::CapturedOrder plan(std::size_t unit, goc::core::OrderKind k, int col, int row) {
    goc::core::CapturedOrder c;
    c.unit_index1 = static_cast<std::uint32_t>(unit) + 1;
    c.order.kind = k;
    c.order.dest_col = static_cast<std::uint16_t>(col);
    c.order.dest_row = static_cast<std::uint16_t>(row);
    c.order.crew = 1;
    return c;
}

}  // namespace

// 0x4917D0 (group_time.h): an order fails the week only when its 0x5679E0 time
// (here the walk, 48 a fine cell from the team's position) passes 12000 (-1), or
// it fits no slot (-2), and a -3 / -2 takes a car from the garage (0x6D4690 step 6)
// and runs again with it (16 a cell). The recode dropped any order over 40 cells
// from the HQ when the garage was empty, and spent the garage's car on the first.
GOC_TEST(s12_ai_week_keeps_far_orders_that_fit_the_time) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int g = 1;
    const std::size_t u = rival_unit(*w, g);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    auto& gd = const_cast<std::vector<goc::core::GangDef>&>(w->gangs())[g];
    const Entity& e = w->entities().all()[u];
    // About 100 fine cells off: 4,800 of the week on foot, 10 of the 24 slots.
    const int dc = e.fine_col + 60 < 200 ? 60 : -60;
    const int dr = e.fine_row + 40 < 160 ? 40 : -40;
    const int col = e.fine_col + dc, row = e.fine_row + dr;
    std::printf("  unit %zu at (%u,%u), HQ (%d,%d), orders to (%d,%d)\n", u, e.fine_col,
                e.fine_row, gd.hq_col, gd.hq_row, col, row);
    EXPECT(std::max(std::abs(col - gd.hq_col), std::abs(row - gd.hq_row)) > 40);   // past the old gate
    // One order with an empty garage: it fits the week on foot and is kept.
    gd.garage_vehicles = 0;
    const auto one = w->debug_ai_schedule_week(
        static_cast<std::size_t>(g), {plan(u, goc::core::OrderKind::DeliverMoney, col, row)});
    EXPECT_EQ(one.size(), 1u);
    // Three of them with one car in the garage: two fit on foot (20 slots), the
    // third does not (-2), takes the car and fits at 16 a cell (4 slots).
    gd.garage_vehicles = 1;
    const auto three = w->debug_ai_schedule_week(
        static_cast<std::size_t>(g), {plan(u, goc::core::OrderKind::DeliverMoney, col, row),
                                      plan(u, goc::core::OrderKind::DeliverMoney, col, row),
                                      plan(u, goc::core::OrderKind::DeliverMoney, col, row)});
    std::printf("  kept %zu of 1, %zu of 3; garage left %d\n", one.size(), three.size(),
                static_cast<int>(gd.garage_vehicles));
    EXPECT_EQ(three.size(), 3u);
    // Re-pin: the car is the team's for the week and the garage keeps its count
    // (0x6D6DA0 -> 0x48D8F0 hands it back at the next plan); it read 0 before B3.
    EXPECT_EQ(static_cast<int>(gd.garage_vehicles), 1);
    // The next week's plan finds the car in the garage again.
    const auto again = w->debug_ai_schedule_week(
        static_cast<std::size_t>(g), {plan(u, goc::core::OrderKind::DeliverMoney, col, row),
                                      plan(u, goc::core::OrderKind::DeliverMoney, col, row),
                                      plan(u, goc::core::OrderKind::DeliverMoney, col, row)});
    EXPECT_EQ(again.size(), 3u);
}

// 0x4917D0 checks a team's guns only for a non-AI gang (kinds 0x17 / 0x1A, -12
// @0x491E91) and bombs only for a Bomb (++team+0x19C > team+0x198, -6 @0x491F8A).
// The recode dropped any violent AI order once its gang's three gun slots were
// used up, and cut the crew to the guns left.
GOC_TEST(s12_ai_week_has_no_armed_crew_gate) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int g = 1;
    const std::size_t u = rival_unit(*w, g);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const Entity& e = w->entities().all()[u];
    for (int s = 0; s < World::kArmorySlots; ++s) w->debug_set_armory(static_cast<std::size_t>(g), s, 0);
    // S28 (main's approval): the -6 bump raises the gang's +0x340 word, the bomb stock
    // (0x6D4690 L669-L670 @0x6D542E), not GangDef::armory_budget.
    const int before = w->armory(static_cast<std::size_t>(g))[World::kArmoryBomb];
    auto raid = plan(u, goc::core::OrderKind::Raid, e.fine_col + 3, e.fine_row);
    raid.order.crew = 4;
    auto kill = plan(u, goc::core::OrderKind::KillPerson, e.fine_col + 3, e.fine_row);
    kill.order.crew = 3;
    const auto bomb = plan(u, goc::core::OrderKind::BombBusiness, e.fine_col + 3, e.fine_row);
    const auto kept = w->debug_ai_schedule_week(static_cast<std::size_t>(g), {raid, kill, bomb});
    int raids = 0, kills = 0, bombs = 0, crew_cut = 0;
    for (const auto& c : kept) {
        if (c.order.kind == goc::core::OrderKind::Raid) { ++raids; if (c.order.crew != 4) ++crew_cut; }
        if (c.order.kind == goc::core::OrderKind::KillPerson) { ++kills; if (c.order.crew != 3) ++crew_cut; }
        if (c.order.kind == goc::core::OrderKind::BombBusiness) ++bombs;
    }
    std::printf("  no guns, no bombs: kept raid %d kill %d bomb %d, crews cut %d, +0x340 bombs +%d\n",
                raids, kills, bombs, crew_cut,
                w->armory(static_cast<std::size_t>(g))[World::kArmoryBomb] - before);
    EXPECT_EQ(raids, 1);
    EXPECT_EQ(kills, 1);
    EXPECT_EQ(crew_cut, 0);
    // Retail 0x6D4690 L835-L840 keeps a -6 Bomb (++team+0x198, re-offered);
    // 1790cbc7's drop was a misreading.
    EXPECT_EQ(bombs, 1);
    EXPECT_EQ(w->armory(static_cast<std::size_t>(g))[World::kArmoryBomb] - before, 5);   // +0x340 += 5, once
    // Two Bombs with one bomb in the gang's stock (the stock is no longer read).
    w->debug_set_armory(static_cast<std::size_t>(g), World::kArmoryBomb, 1);
    const auto two = w->debug_ai_schedule_week(static_cast<std::size_t>(g), {bomb, bomb});
    // Retail 0x6D4690 L835-L840 keeps a -6 Bomb (++team+0x198, re-offered);
    // 1790cbc7's drop was a misreading. Both are kept.
    EXPECT_EQ(two.size(), 2u);
}

// 0x4917D0 / 0x492E80: an AI area order whose tour passes the week (-1) is dropped; the
// retry's trim misses the team's copy (re-pinned below). The recode once kept the
// whole area at one slot, so the tour ran past the week.
GOC_TEST(s12_ai_week_trims_an_over_week_tour) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const int g = 1;
    const std::size_t u = rival_unit(*w, g);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    const Entity& e = w->entities().all()[u];
    goc::core::CapturedOrder c = plan(u, goc::core::OrderKind::Explore, e.fine_col, e.fine_row);
    c.order.area.resize(40, 32);
    const int bx = e.fine_col / 5, by = e.fine_row / 5;
    for (int dy = -3; dy <= 3; ++dy)
        for (int dx = -3; dx <= 3; ++dx)
            if (bx + dx >= 0 && bx + dx < 40 && by + dy >= 0 && by + dy < 32)
                c.order.area.set(static_cast<std::uint16_t>(bx + dx), static_cast<std::uint16_t>(by + dy));
    goc::core::OrderTimeEnv env;   // the crime time alone is 0 here; the tour's own terms remain
    env.grid = w->grid();
    env.entities = &w->entities();
    const int before_blocks = c.order.area.count();
    const int before_t = goc::core::order_time_cost(c.order, e.fine_col, e.fine_row, false, env);
    const auto kept = w->debug_ai_schedule_week(static_cast<std::size_t>(g), {c});
    std::printf("  Explore over %d blocks: time %d -> kept %zu\n", before_blocks, before_t, kept.size());
    EXPECT(before_t > goc::core::kGroupTimeBudget);   // the case: a tour past the week
    // Re-pin (coordinator's ruling): retail's AI retry cannot trim. 0x492E80 trims
    // the GangOrder's +8 while 0x4917D0 tests the team's 0x74 copy (0x48F860 / 0x567220),
    // so the over-week tour is refused again (-1) and dropped; 123 of 123
    // retries failed. 5e66723c's trim-and-keep was a misreading for the AI path.
    EXPECT_EQ(kept.size(), 0u);
}
namespace {

// Scene1 run to the middle of week 1 at the app's week and speed, the city walking.
std::optional<World> scene1_mid_week1() {
    auto w = scene1();
    if (!w) return w;
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    int guard = 0;
    while (w->week() < 1 && ++guard < 400000) w->advance(0.25);
    while (w->week_progress_ticks() < w->ticks_per_week() / 2 && ++guard < 800000) w->advance(0.25);
    return w;
}

}  // namespace

// The week's reset (0x460300 L91) sets every man in his HQ cell, so a rival's whole crew
// leaves it in one tick and asks for its paths at once. The recode's per-tick plan budget
// (24, movement.cpp; retail has none) went to the city's civilians first, who
// re-plan on most legs, and the men stood directed with no path for the rest of the week.
// Each man must reach a short walk's end within twice 0x5679E0's time
// for it: 48 of the week's 12000 a fine cell.
GOC_TEST(s12_men_leaving_the_hq_together_all_arrive) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_mid_week1();
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    const auto eligible = [&](const Entity& e, int gang) {
        return e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == gang &&
               e.raw_tag == 29 && !e.custody && !e.arrested && !e.aboard;
    };
    // S33 (main's approval): the AI gang with the most eligible men at the sample (ties: the
    // lowest index), so the precondition does not hang on one gang's week-1 losses; it was g2,
    // which loses 4 of its 10 hoods by mid-week 1 once the meetings step on the person-update
    // tick (MEETING-CADENCE, 0x663EF0 L526-L540).
    int g = -1, g_men = -1;
    for (int k = 0; k < static_cast<int>(w->gangs().size()) && k < 4; ++k) {
        if (w->gangs()[static_cast<std::size_t>(k)].human) continue;
        int n = 0;
        for (const Entity& e : all) n += eligible(e, k) ? 1 : 0;
        if (n > g_men) { g = k; g_men = n; }
    }
    EXPECT(g >= 0);
    if (g < 0) return;
    std::printf("  gang g%d (%d eligible men)\n", g, g_men);
    const auto& gd = w->gangs()[static_cast<std::size_t>(g)];
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 12; ++i) {
        if (eligible(all[i], g)) men.push_back(i);
    }
    EXPECT(men.size() >= 8u);
    // Distinct walkable ends 6 to 12 cells (Manhattan) from the HQ.
    std::vector<std::pair<int, int>> ends;
    for (int r = 3; r <= 8 && ends.size() < men.size(); ++r)
        for (int dy = -r; dy <= r && ends.size() < men.size(); ++dy)
            for (int dx = -r; dx <= r && ends.size() < men.size(); ++dx) {
                const int c = gd.hq_col + dx, rr = gd.hq_row + dy;
                const int m = std::abs(dx) + std::abs(dy);
                if (std::max(std::abs(dx), std::abs(dy)) != r || m < 6 || m > 12) continue;
                if (!w->movement().walkable(c, rr)) continue;
                bool taken = false;
                for (const auto& p : ends) taken = taken || (p.first == c && p.second == rr);
                if (!taken) ends.push_back({c, rr});
            }
    EXPECT_EQ(ends.size(), men.size());
    if (ends.size() != men.size()) return;
    // The walk alone is timed: a GoTo whose man's gang car stands far from its end takes
    // the car (DrivingSystem::maybe_start_journey, 0x606670), a different path. g2's cars
    // are set aside for the test.
    for (Entity& c : all)
        if (c.kind == EntityKind::Vehicle && c.gang == g) c.gang = -1;
    // S19, on main's ruling: a man's distance is his planned path in nodes from
    // his first walkable cell outside the HQ, not the Manhattan cells from the HQ's centre. An end
    // on the side away from the door is a longer walk than its cells from the centre say (the
    // pairing of men to ends moved at 0486226f, and man 2726 drew (145,85): 13 nodes from the door
    // (139,80), 1,200 ticks at his normal pace, against a 6-cell bound of 1,152).
    std::vector<std::uint64_t> bound(men.size(), 0), arrived(men.size(), 0);
    std::vector<std::uint32_t> nodes(men.size(), 0);
    for (std::size_t k = 0; k < men.size(); ++k) {
        const std::size_t i = men[k];
        w->orders().clear(i);
        w->movement().cancel_goto(i);
        all[i].fine_col = static_cast<std::uint16_t>(gd.hq_col);
        all[i].fine_row = static_cast<std::uint16_t>(gd.hq_row);
        all[i].sub_x = 48;
        all[i].sub_y = 48;
        goc::core::Order o;
        o.kind = goc::core::OrderKind::GoTo;
        o.dest_col = static_cast<std::uint16_t>(ends[k].first);
        o.dest_row = static_cast<std::uint16_t>(ends[k].second);
        w->orders().assign(i, o);
    }
    const std::uint64_t t0 = w->sim_ticks();
    // A man who never leaves the HQ has no path length and never arrives; half a week caps it.
    const std::uint64_t cap = w->ticks_per_week() / 2;
    std::uint64_t longest = 0;
    // S33 (main's ruling): the bound counts the path's cells, not its nodes (a node can be a
    // straight leg of several cells), and allows one kerb wait of 480 for each roadway half
    // the walk steps onto (the modelled 0x5DC8C0-style crossing rule). S39 (.2):
    // retail's men leave g3's HQ (82,67) by the door (80,67) with no hold there (0x5D2740's
    // kerb scan runs on lane-to-lane quadrant crossings only, not on the step out of the
    // building); their holds come later, at corners such as (80,69), (80,74) and (85,65), a
    // held man re-scanning every 80, a hold lasting median 160, p90 360, max 760 (counters
    // 0-7). The 480 a roadway half stands for those corner holds. ('s trace read the
    // recode's old door cell (80,65), its radius-2 ring's first walkable cell, held about 240
    // at that kerb; the door is now the door scan's, 0x564060 -> 0x6071E0.)
    std::vector<std::uint32_t> cells(men.size(), 0), roads(men.size(), 0);
    std::vector<std::pair<int, int>> last(men.size(), {-1, -1});
    std::vector<bool> last_road(men.size(), false);
    // A roadway half: a drivable cell's quadrant its quad row does not mark walkable
    // (MovementSystem::ped_safe_at, the kerb-wait trigger).
    const auto on_road = [&](const Entity& e) {
        const goc::core::Cell* c = w->grid()->at(e.fine_col, e.fine_row);
        if (!goc::core::TrafficSystem::drivable(c)) return false;
        const auto& quads = w->movement().walk_quad_rows();
        const std::uint8_t mask = c->shape < quads.size() ? quads[c->shape] : 0;
        const int q = 2 * (e.sub_x >= 48 ? 1 : 0) + (e.sub_y >= 48 ? 1 : 0);
        return (mask & (1u << q)) == 0;
    };
    const auto bound_of = [&](std::size_t k) {
        const std::uint64_t n = std::max<std::uint64_t>(nodes[k], cells[k]);
        return 2ull * 48ull * n * w->ticks_per_week() / 12000ull + 480ull * roads[k];
    };
    int guard = 0;
    for (;;) {
        bool all_known = true;
        for (std::size_t k = 0; k < men.size(); ++k) all_known = all_known && nodes[k] != 0;
        const std::uint64_t t = w->sim_ticks() - t0;
        if ((all_known && t > longest) || t > cap || ++guard >= 200000) break;
        // S33: one tick a sample (was 0.25 s, several ticks), so each kerb step is seen.
        w->advance(w->scheduler().tick_seconds());
        for (std::size_t k = 0; k < men.size(); ++k) {
            const Entity& e = w->entities().all()[men[k]];
            const auto p = w->movement().walk_probe(men[k]);
            const bool outside = w->movement().walkable(e.fine_col, e.fine_row);
            // His planned path: the longest seen while he walks it (a sample can fall a few
            // nodes into the walk; the first plan is the whole path from the door).
            if (!arrived[k] && p.directed && p.path_len > nodes[k] && outside)
                nodes[k] = p.path_len;
            // The cells he walks from his first cell outside the HQ, and the roadway halves
            // he steps onto from a cell that is not one.
            if (!arrived[k] && outside) {
                const bool road = on_road(e);
                if (last[k].first >= 0) {
                    cells[k] += static_cast<std::uint32_t>(std::abs(e.fine_col - last[k].first) +
                                                           std::abs(e.fine_row - last[k].second));
                    if (road && !last_road[k]) ++roads[k];
                }
                last[k] = {e.fine_col, e.fine_row};
                last_road[k] = road;
            }
            if (nodes[k] != 0) {
                bound[k] = bound_of(k);
                longest = std::max(longest, bound[k]);
            }
            if (!arrived[k] && e.fine_col == ends[k].first && e.fine_row == ends[k].second)
                arrived[k] = w->sim_ticks() - t0;
        }
    }
    int in_time = 0;
    for (std::size_t k = 0; k < men.size(); ++k) {
        std::printf("  man %zu: %d cells, %u nodes from the door, %u cells walked, %u roadway "
                    "halves, bound %llu, arrived at %llu\n",
                    men[k], std::abs(ends[k].first - gd.hq_col) + std::abs(ends[k].second - gd.hq_row),
                    nodes[k], cells[k], roads[k], static_cast<unsigned long long>(bound[k]),
                    static_cast<unsigned long long>(arrived[k]));
        if (arrived[k] && arrived[k] <= bound[k]) ++in_time;
    }
    EXPECT_EQ(in_time, static_cast<int>(men.size()));
}

// The walk step's off-plan drift rule (movement.cpp) dropped a walker's path whenever a
// diagonal leg crossed one axis first and left him beside the leg's target, because it
// read the node after the target. Most civilians' legs did that, and each such civilian
// planned again every second heavy tick. Over a stretch of the week a
// civilian now drops his path at that rule less than five times a hundred heavy ticks (the
// worst of them did about nineteen; none does now).
GOC_TEST(s12_a_diagonal_leg_keeps_its_path) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1_mid_week1();
    EXPECT(w.has_value());
    if (!w) return;
    const auto snapshot = [&] {
        std::vector<std::uint32_t> v(w->entities().all().size(), 0);
        for (std::size_t i = 0; i < v.size(); ++i) v[i] = w->movement().walk_probe(i).drift_replans;
        return v;
    };
    const auto before = snapshot();
    const std::uint64_t t0 = w->sim_ticks();
    for (int t = 0; t < 300; ++t) w->advance(0.25);
    const int scale = std::max(1, w->scheduler().tick_scale());
    const std::uint64_t heavy = (w->sim_ticks() - t0) / (2ull * static_cast<std::uint64_t>(scale));
    std::uint64_t drops = 0, worst = 0;
    std::size_t civilians = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        const Entity& e = w->entities().all()[i];
        const auto p = w->movement().walk_probe(i);
        if (!p.has_agent || e.kind != EntityKind::Person || e.gang >= 0 || e.raw_tag != 16) continue;
        ++civilians;
        // The counters restart when the movement system rebinds (a rollover's spawns).
        const std::uint64_t d = p.drift_replans >= before[i] ? p.drift_replans - before[i] : p.drift_replans;
        drops += d;
        worst = std::max(worst, d);
    }
    const double per100 = civilians && heavy ? 100.0 * static_cast<double>(drops) /
                                                   (static_cast<double>(civilians) * static_cast<double>(heavy))
                                             : 0.0;
    const double worst100 = heavy ? 100.0 * static_cast<double>(worst) / static_cast<double>(heavy) : 0.0;
    std::printf("  %zu civilians, %llu heavy ticks: %llu drift drops, %.2f a civilian a hundred heavy ticks, the worst %.2f\n",
                civilians, static_cast<unsigned long long>(heavy), static_cast<unsigned long long>(drops), per100, worst100);
    EXPECT(civilians > 100u);
    EXPECT(heavy > 100u);
    EXPECT(worst100 < 5.0);
}