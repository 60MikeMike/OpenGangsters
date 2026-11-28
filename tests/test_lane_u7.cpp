// (2026-11-14): the human half, the human queue's
// manpower drop.
//
//  . Widget 107 with the team list shown and no hood sheet up: the
//     hit pre-pass 0x58F810 L41-L43 lays it out (rec+62), and 0x5E5E70 case
//     107 (@0x5E6198) runs 0x417390(1), which takes the list down and puts
//     the selected lieutenant's skills sheet up (rec+50 = 1, +5203 = 1)..
//  The human's Recruit order lists the man on the human's
//     +0x27C (0x4CF0A0 has no human arm); the hire screen's cmd 15 / 16 / 26 / 47
//     (0x680980 / 0x680E40 / 0x681460 / 0x681980) register him through 0x6D8D10;
//     the next Begin frees the rest (0x6D6860 @0x6D6A28-@0x6D6AA0).
//  ORD follow-up. The meeting's crew prune drops by the kind's authored manpower
//     (0x522EA0 L86-L101) and cuts a kept order's crew to the men (0x494D50 L444).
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

#include "core/entity/entity.h"
#include "core/orders/orders.h"
#include "core/rng/rng.h"
#include "core/sim/command_tabs.h"
#include "core/sim/meetings.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "game/ui/book/gang_page.h"
#include "game/ui/book_layout.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace book = goc::game::ui::book;
using goc::game::ui::PageSpace;
using rev3::press;

namespace {

// A tag-28 lieutenant row with `n` of the human gang's hoods on his team, the
// gang / map spread up on him (as test_lane_u6's stage). Returns the hoods.
std::vector<std::size_t> u7_stage_team(rev3::BookRig& r, std::size_t n) {
    std::vector<std::size_t> hoods;
    const std::size_t row = r.roster_row_with_tag(28);
    if (row == SIZE_MAX) return hoods;
    const std::size_t lead = r.st.roster[row];
    const auto& all = r.world.entities().all();
    const int h = r.human();
    for (std::size_t i = 0; i < all.size(); ++i) {
        goc::core::Entity& e = r.ent(i);
        if (e.kind != goc::core::EntityKind::Person || i == lead) continue;
        if (e.crew_leader_index1 == static_cast<std::uint32_t>(lead) + 1)
            e.crew_leader_index1 = 0;
    }
    for (std::size_t i = 0; i < all.size() && hoods.size() < n; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang == h &&
            all[i].raw_tag == 29 && i != lead) {
            r.ent(i).crew_leader_index1 = static_cast<std::uint32_t>(lead) + 1;
            hoods.push_back(i);
        }
    r.st.roster_sel = static_cast<int>(row);
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    r.st.right_mode = goc::game::ui::BookRight::Map;
    return hoods;
}

bool u7_laid_out(const book::GangPage& page, const PageSpace& ps, int id) {
    goc::game::ui::WidgetList wl;
    page.layout(ps, wl);
    return rev3::find_widget(wl, id) != nullptr;
}

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> u7_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

int u7_human(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return -1;
}

// A free man of `tag` at (c, r), as the weekly supply 0x661160 stations one, with
// skills on Character Generation's scale (the sweep's 0x4CF0A0 L600-L614 gates).
std::size_t u7_free_man(World& w, std::uint8_t tag, int c, int r, std::uint32_t id) {
    goc::core::EntityStore& ents = w.entities_mutable();
    Entity fa;
    fa.id = id;
    fa.kind = EntityKind::Person;
    fa.raw_tag = tag;
    fa.source_section = 0xFE;
    fa.gang = -1;
    fa.fine_col = static_cast<std::uint16_t>(c);
    fa.fine_row = static_cast<std::uint16_t>(r);
    fa.intelligence = 50;
    fa.stealth = fa.intimidation = fa.firearms = fa.business = fa.organisation = 10;
    fa.skills_aux = {6, 7, 8, 9, 10};
    ents.add(fa);
    return ents.all().size() - 1;
}

bool u7_listed(const World& w, std::size_t g, std::size_t i) {
    for (const std::uint32_t v : w.recruit_list(g))
        if (v == i + 1) return true;
    return false;
}

int u7_members(const World& w, int g) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.alive && e.gang == g) ++n;
    return n;
}

}  // namespace

// ---- the human's Recruit order lists his man ---------------------

// 0x4CF0A0 (L553-L866, the sweep at the order's building) appends the men it talks
// round to the recruiter's gang +0x27C and sets their faction bits (L862), human or
// AI alike. The recode joined the human's at once (the reduction).
GOC_TEST(u7_human_recruit_order_lists_the_man_not_the_roster) {
    auto w = u7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int h = u7_human(*w);
    EXPECT(h >= 0);
    if (h < 0) return;
    const auto hg = static_cast<std::size_t>(h);
    std::size_t rec = SIZE_MAX;
    {
        const auto& all0 = w->entities().all();
        for (int outdoor = 1; outdoor >= 0 && rec == SIZE_MAX; --outdoor)
            for (std::size_t i = 0; i < all0.size() && rec == SIZE_MAX; ++i) {
                const Entity& e = all0[i];
                if (e.kind == EntityKind::Person && e.alive && e.gang == h &&
                    (e.raw_tag == 29 || e.raw_tag == 28) && !e.arrested && !e.custody &&
                    (!outdoor || w->movement().walkable(e.fine_col, e.fine_row)))
                    rec = i;
            }
    }
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    // The nearest type-3 hood site (kind 91 / 57 / 124, its master cell).
    int dc = -1, dr = -1, best = 1 << 30;
    const int rc = w->entities().all()[rec].fine_col, rr = w->entities().all()[rec].fine_row;
    for (const auto& c : w->grid()->cells()) {
        if (c.type != 3 || c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.biz_kind != 91 && c.biz_kind != 57 && c.biz_kind != 124) continue;
        const int d = std::abs(c.fine_col - rc) + std::abs(c.fine_row - rr);
        if (d < best) { best = d; dc = c.fine_col; dr = c.fine_row; }
    }
    EXPECT(dc >= 0);
    if (dc < 0) return;
    std::vector<std::size_t> men;
    for (int k = 0; k < 2; ++k)
        men.push_back(u7_free_man(*w, 29, dc, dr, 0xFA770000u + static_cast<std::uint32_t>(k)));
    const int members = u7_members(*w, h);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int t = 0; t < 3000 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(rec)->has_current());
    int listed = 0;
    for (const std::size_t i : men) {
        const Entity& e = w->entities().all()[i];
        std::printf("  man %zu: gang %d listed %d\n", i, e.gang, u7_listed(*w, hg, i) ? 1 : 0);
        EXPECT_EQ(e.gang, -1);
        if (u7_listed(*w, hg, i)) ++listed;
    }
    EXPECT_EQ(listed, 2);
    EXPECT_EQ(u7_members(*w, h), members);
    // The page's list (0x602230 walks playerGang+636).
    const std::vector<std::size_t> page = w->human_listed();
    for (const std::size_t i : men)
        EXPECT(std::find(page.begin(), page.end(), i) != page.end());
    if (listed < 2) return;
    // cmd 26 on the first: registered (0x6D8D10), off the list, a pool hood at the HQ.
    EXPECT(w->hire_listed(men[0], World::ListedHire::Pool));
    const Entity& m0 = w->entities().all()[men[0]];
    EXPECT_EQ(m0.gang, h);
    EXPECT_EQ(m0.crew_leader_index1, 0u);
    EXPECT(!u7_listed(*w, hg, men[0]));
    EXPECT(u7_listed(*w, hg, men[1]));
    const auto& gd = w->gangs()[hg];
    EXPECT_EQ(static_cast<int>(m0.fine_col), gd.hq_col);
    EXPECT_EQ(static_cast<int>(m0.fine_row), gd.hq_row);
    EXPECT_EQ(m0.wage, m0.wage_demand);
    EXPECT_EQ(static_cast<int>(m0.wage), goc::core::wage_quote(m0));
    EXPECT_EQ(static_cast<int>(m0.age_base), 100);
    // He is off the list: a second hire is refused.
    EXPECT(!w->hire_listed(men[0], World::ListedHire::Pool));
}

// ---- cmd 15 / 16 / 26 on listed men -------------------------------------

GOC_TEST(u7_hire_commands_register_listed_men) {
    auto w = u7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int h = u7_human(*w);
    if (h < 0) return;
    const auto hg = static_cast<std::size_t>(h);
    // W5 (main's approval): the leader is a page tab (0x5FF5E0 @0x5FF644-@0x5FF66F).
    const auto tabs = goc::core::command_tabs(*w, h);
    const std::size_t lt = tabs.empty() ? SIZE_MAX : tabs[0];
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const int hc = w->gangs()[hg].hq_col + 3, hr = w->gangs()[hg].hq_row;
    const std::size_t a = u7_free_man(*w, 29, hc, hr, 0xFA771000u);
    const std::size_t b = u7_free_man(*w, 29, hc, hr, 0xFA771001u);
    const std::size_t acc = u7_free_man(*w, 26, hc, hr, 0xFA771002u);
    const std::uint32_t old_acc = w->gangs()[hg].accountant_index1;
    for (const std::size_t i : {a, b, acc})
        w->debug_list_recruit(hg, static_cast<std::uint32_t>(i + 1));
    // A man not on the list: refused.
    EXPECT(!w->hire_listed(lt, World::ListedHire::Pool));
    // cmd 15 needs a live team head of the human's (0x680980 reads rec+20).
    EXPECT(!w->hire_listed(a, World::ListedHire::Team, a));
    EXPECT(u7_listed(*w, hg, a));
    EXPECT(w->hire_listed(a, World::ListedHire::Team, lt));
    EXPECT_EQ(w->entities().all()[a].gang, h);
    EXPECT_EQ(w->entities().all()[a].crew_leader_index1, static_cast<std::uint32_t>(lt + 1));
    EXPECT_EQ(static_cast<int>(w->entities().all()[a].raw_tag), 29);
    // cmd 16: a 0x284 class-31 record - tag 28, the quote at base 100 (the "$50
    // extra" 0x5EDC40 warns of).
    EXPECT(w->hire_listed(b, World::ListedHire::Lieutenant));
    const Entity& eb = w->entities().all()[b];
    EXPECT_EQ(static_cast<int>(eb.raw_tag), 28);
    EXPECT_EQ(eb.crew_leader_index1, 0u);
    Entity as29 = eb;
    as29.raw_tag = 29;
    as29.type_index = 0;
    EXPECT_EQ(goc::core::wage_quote(eb), goc::core::wage_quote(as29) + 50);
    EXPECT_EQ(static_cast<int>(eb.wage), goc::core::wage_quote(eb));
    // An accountant takes the slot by any command (here cmd 15); the old one is
    // released (0x50F510 + 0x6D87A0).
    EXPECT(w->hire_listed(acc, World::ListedHire::Team, lt));
    EXPECT_EQ(w->gangs()[hg].accountant_index1, static_cast<std::uint32_t>(acc + 1));
    EXPECT_EQ(w->entities().all()[acc].gang, h);
    EXPECT_EQ(w->entities().all()[acc].crew_leader_index1, 0u);
    if (old_acc != 0 && old_acc != acc + 1)
        EXPECT_EQ(w->entities().all()[old_acc - 1].gang, -1);
    EXPECT(w->recruit_list(hg).empty());
}

// ---- cmd 47 ------------------------------------------------------------

// 0x681980 L146-L150: every listed man not a tag 26 / 27 is registered and goes to the
// hood pool; the accountant stays listed (coverage_10 and the row called it a
// dismiss; corrects that).
GOC_TEST(u7_cmd47_hires_the_hoods_and_keeps_the_specialists_listed) {
    auto w = u7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int h = u7_human(*w);
    if (h < 0) return;
    const auto hg = static_cast<std::size_t>(h);
    const int hc = w->gangs()[hg].hq_col + 3, hr = w->gangs()[hg].hq_row;
    std::vector<std::size_t> hoods;
    for (int k = 0; k < 3; ++k)
        hoods.push_back(u7_free_man(*w, 29, hc, hr, 0xFA772000u + static_cast<std::uint32_t>(k)));
    const std::size_t acc = u7_free_man(*w, 26, hc, hr, 0xFA772010u);
    w->debug_list_recruit(hg, static_cast<std::uint32_t>(hoods[0] + 1));
    w->debug_list_recruit(hg, static_cast<std::uint32_t>(acc + 1));
    w->debug_list_recruit(hg, static_cast<std::uint32_t>(hoods[1] + 1));
    w->debug_list_recruit(hg, static_cast<std::uint32_t>(hoods[2] + 1));
    EXPECT_EQ(w->hire_listed_all_to_pool(), 3);
    for (const std::size_t i : hoods) {
        const Entity& e = w->entities().all()[i];
        EXPECT_EQ(e.gang, h);
        EXPECT_EQ(e.crew_leader_index1, 0u);
        EXPECT_EQ(static_cast<int>(e.raw_tag), 29);
    }
    EXPECT_EQ(w->entities().all()[acc].gang, -1);
    EXPECT_EQ(w->recruit_list(hg).size(), std::size_t{1});
    EXPECT(u7_listed(*w, hg, acc));
}

// ---- Begin frees the unhired --------------------------------------------

// 0x6D6860 L132-L149: every man left on the human's +0x27C leaves it at the end of the
// planning window; one with no employer takes faction 15 and goes back on the city's
// reserve (0x40829C -> 0x434960).
GOC_TEST(u7_begin_frees_the_unhired_recruits) {
    auto w = u7_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const int h = u7_human(*w);
    if (h < 0) return;
    const auto hg = static_cast<std::size_t>(h);
    const int hc = w->gangs()[hg].hq_col + 3, hr = w->gangs()[hg].hq_row;
    const std::size_t m = u7_free_man(*w, 29, hc, hr, 0xFA773000u);
    w->debug_list_recruit(hg, static_cast<std::uint32_t>(m + 1));
    w->enter_planning();
    EXPECT(w->phase() == goc::core::GamePhase::Planning);
    w->begin_working_week();
    EXPECT(w->recruit_list(hg).empty());
    EXPECT_EQ(w->entities().all()[m].gang, -1);
    const auto& res = w->reserve_list();
    EXPECT(std::find(res.begin(), res.end(), static_cast<std::uint32_t>(m + 1)) != res.end());
    EXPECT(!w->hire_listed(m, World::ListedHire::Pool));
}

// ---- ORD follow-up: the queue's manpower drop ------------------------------------

// 0x522EA0 L86-L101 drops a queued order only when its kind's AUTHORED manpower
// (Crime.xtx +4) passes the group's men; 0x494D50 L440-L444 cuts a kept order's crew
// to the men. The recode's prune tested the order's own crew, so a human card booked
// for more men than came was dropped though its kind needs fewer.
// Every stock Crime.xtx row authors manpower 1, so with the stock file retail drops
// only for a group with no man; the table here authors 3 on Kidnap to show the drop.
GOC_TEST(u7_meeting_prune_reads_the_authored_manpower) {
    std::string text;
    for (int k = 0; k < 61; ++k)
        text += std::string("166\t") + (k == static_cast<int>(goc::core::OrderKind::Kidnap) ? "3" : "1") +
                "\t4\t0\t0\t0\t0\t0\t10\tx\t0\n";
    const auto ct = goc::data::CrimeTable::parse(text);
    EXPECT(ct.has_value());
    if (!ct) return;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) { std::printf("  (skipped: no install)\n"); return; }
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    w.set_crime_table(&*ct);
    EXPECT(w.load(secs));
    const int h = u7_human(w);
    if (h < 0) return;
    const int light = static_cast<int>(goc::core::OrderKind::Patrol);
    const int heavy = static_cast<int>(goc::core::OrderKind::Kidnap);
    goc::core::EntityStore& ents = w.entities_mutable();
    const int hc = w.gangs()[static_cast<std::size_t>(h)].hq_col + 3;
    const int hr = w.gangs()[static_cast<std::size_t>(h)].hq_row;
    const std::size_t host = u7_free_man(w, 28, hc, hr, 0xFA774000u);
    ents.all_mutable()[host].gang = h;
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    goc::core::DefaultRng rng(11);
    // One meeting of the lieutenant alone (capacity 1) with one captured order.
    const auto run = [&](int kind, int crew) -> const goc::core::Order* {
        w.orders().clear(host);
        std::vector<goc::core::CapturedOrder> captured;
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(host + 1);
        c.order.kind = static_cast<goc::core::OrderKind>(kind);
        c.order.crew = static_cast<std::uint8_t>(crew);
        c.order.dest_col = static_cast<std::uint16_t>(hc);
        c.order.dest_row = static_cast<std::uint16_t>(hr);
        captured.push_back(c);
        const std::uint32_t mid = w.meetings().create(
            h, static_cast<std::uint32_t>(host + 1), {static_cast<std::uint32_t>(host + 1)},
            std::move(captured), ents, w.orders(), w.movement(), rng);
        EXPECT(mid != 0);
        if (mid == 0) return nullptr;
        const goc::core::Meeting& m = w.meetings().meetings().back();
        ents.all_mutable()[host].fine_col = m.anchor_col;
        ents.all_mutable()[host].fine_row = m.anchor_row;
        for (int i = 0; i < 64 && !w.meetings().meetings().empty(); ++i)
            w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid(),
                              w.ticks_per_week());
        const goc::core::OrderQueue* q = w.orders().queue(host);
        return (q && q->has_current() && static_cast<int>(q->current()->kind) == kind)
                   ? q->current()
                   : nullptr;
    };
    // The card asked four; one came; the kind needs one: kept, cut to one.
    const goc::core::Order* lo = run(light, 4);
    std::printf("  light kept %d crew %d\n", lo ? 1 : 0, lo ? static_cast<int>(lo->crew) : -1);
    EXPECT(lo != nullptr);
    if (lo) EXPECT_EQ(static_cast<int>(lo->crew), 1);   // 0x494D50 L444
    // The card asked one; the kind needs more than the one man there: dropped.
    const goc::core::Order* hi = run(heavy, 1);
    EXPECT(hi == nullptr);
}

// ---- widget 107 with no sheet up -----------------------------------

GOC_TEST(u7_widget107_with_the_list_shows_the_skills_sheet) {
    rev3::BookRig r("u7_107");
    if (!r.load()) {
        std::puts("  (no install - skip)");
        return;
    }
    const std::vector<std::size_t> hoods = u7_stage_team(r, 2);
    EXPECT_EQ(hoods.size(), std::size_t{2});
    if (hoods.size() < 2) return;
    const PageSpace ps = goc::game::ui::page_space(640, 480);
    const book::GangPage& gang = r.screen->gang;
    // The list is shown, no sheet is up: 107 is laid out (0x58F810 L41-L43).
    EXPECT(!r.st.show_skills);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT(u7_laid_out(gang, ps, book::kTeamRowId0));
    EXPECT(press(gang, ps, book::kSheetBackId));
    // 0x417390(1): the list goes down, the lieutenant's skills sheet comes up.
    EXPECT(r.st.show_skills);
    EXPECT_EQ(r.st.team_sel, SIZE_MAX);
    EXPECT(!u7_laid_out(gang, ps, book::kTeamRowId0));
    // With the skills sheet up neither the list nor a hood sheet is shown, so
    // 0x58F810 tests 107 no more (rec+62 and the row flag both down).
    EXPECT(!u7_laid_out(gang, ps, book::kSheetBackId));
}
