// (2026-11-14): the pacing stack on lane/s13 (onward).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> s23_scene1() {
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

// A free man of `tag` at (c, r), as the weekly supply 0x661160 stations one.
std::size_t s23_free_man(World& w, std::uint8_t tag, int c, int r, std::uint32_t id) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    Entity fa;
    fa.id = id;
    fa.kind = EntityKind::Person;
    fa.raw_tag = tag;
    fa.source_section = 0xFE;
    fa.gang = -1;
    fa.fine_col = static_cast<std::uint16_t>(c);
    fa.fine_row = static_cast<std::uint16_t>(r);
    fa.intelligence = 50;
    fa.stealth = 20;
    fa.intimidation = 30;
    fa.firearms = 25;
    ents.add(fa);
    return ents.all().size() - 1;
}

int s23_gang_count(const World& w, int g) {
    int n = 0;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person && e.alive && e.gang == g) ++n;
    return n;
}

bool s23_listed(const World& w, std::size_t g, std::size_t i) {
    for (const std::uint32_t v : w.recruit_list(g))
        if (v == i + 1) return true;
    return false;
}

}  // namespace

// S23: an AI gang's Recruit order puts the man it talks round on the
// gang's +0x27C list ("people up for recruitment") and sets his faction bits (0x4CF0A0
// L601-L866, L862); he joins only when the weekly hire 0x6D7080 takes him. The recode
// joined him at once, past 0x6D7080's cull, cap and three clauses, so the AI rosters ran
// to 126-131 by week 19 of the war soak (retail strength 36-97, C10).
GOC_TEST(s23_ai_recruit_order_lists_the_man_not_the_roster) {
    auto w = s23_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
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
    // S25 set-up re-pin (main's approval): 0x4CF0A0 ph3 (L553-L861) sweeps the occupant chain
    // of the type 1..10 building at the order's cell, not the next cell, and refuses a hood
    // whose top skill passes (40 + Intelligence) / 4 or 0x6D8B80 + 45, or whose mean passes
    // 0x6D8B80 + 36 (L600-L614): the men stand on the site itself with skills on Character
    // Generation's scale.
    std::vector<std::size_t> men;
    for (int k = 0; k < 3; ++k) {
        men.push_back(s23_free_man(*w, 29, dest_c, dest_r, 0xFA230000u + static_cast<std::uint32_t>(k)));
        auto& fm = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable()[men.back()];
        fm.stealth = fm.intimidation = fm.firearms = fm.business = fm.organisation = 10;
        fm.skills_aux = {6, 7, 8, 9, 10};   // top 12 (I / 4) <= (40 + any Intelligence) / 4
    }
    const int before = s23_gang_count(*w, 1);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.dest_col = static_cast<std::uint16_t>(dest_c);
    o.dest_row = static_cast<std::uint16_t>(dest_r);
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int t = 0; t < 3000 && w->orders().queue(rec)->has_current(); ++t) w->debug_run_ticks(1);
    EXPECT(!w->orders().queue(rec)->has_current());
    int listed = 0;
    for (const std::size_t i : men) {
        const Entity& e = w->entities().all()[i];
        std::printf("  man %zu: gang %d listed %d\n", i, e.gang, s23_listed(*w, 1, i) ? 1 : 0);
        EXPECT_EQ(e.gang, -1);
        if (s23_listed(*w, 1, i)) ++listed;
    }
    EXPECT_EQ(listed, 3);
    EXPECT_EQ(s23_gang_count(*w, 1), before);
}

// S23: 0x6D7080 culls the list to count / 2 at opponents 0 (L111-L262, from the tail),
// then hires from its head while a clause holds (L268-L272; Scene1's g1 is under its
// 30 + a / 2 roster target). A hire goes through the register 0x6D8D10 (the quote) and
// debits +0x518 by his wage (L292). Only tag-29 men are hired here (L285, L414); tasks
// 39 / 53 take the 26 / 27s.
GOC_TEST(s23_weekly_hire_culls_the_list_then_hires_its_head) {
    auto w = s23_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& gd = w->gangs()[1];
    std::printf("  g1 opponents byte cull: members %d\n", s23_gang_count(*w, 1));
    const int hc = gd.hq_col, hr = gd.hq_row;
    std::vector<std::size_t> men;
    for (int k = 0; k < 6; ++k) {
        men.push_back(s23_free_man(*w, 29, hc + 1, hr + 1, 0xFA231000u + static_cast<std::uint32_t>(k)));
        w->debug_list_recruit(1, static_cast<std::uint32_t>(men.back()) + 1);
    }
    const std::size_t clerk = s23_free_man(*w, 26, hc + 1, hr + 1, 0xFA231100u);
    w->debug_list_recruit(1, static_cast<std::uint32_t>(clerk) + 1);
    w->debug_set_gang_budget(1, 50000);
    const std::int64_t budget0 = gd.ledger.ai_budget;
    // S24 set-up re-pin (main's approval): a failed Explore on +0x828 (C4: retail's opening plan
    // drops 13-15 Explores a gang), which 0x6F9F60 reads for a free man (0x6D7080 L285-L286).
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    w->debug_run_ai_recruit(1);
    // Seven listed, the cull keeps the head 3 (the tag-26 clerk is the tail).
    std::int64_t paid = 0;
    for (std::size_t k = 0; k < men.size(); ++k) {
        const Entity& e = w->entities().all()[men[k]];
        std::printf("  man %zu: gang %d wage %u listed %d\n", k, e.gang, e.wage,
                    s23_listed(*w, 1, men[k]) ? 1 : 0);
        if (k < 3) {
            EXPECT_EQ(e.gang, 1);
            EXPECT_EQ(static_cast<int>(e.wage), goc::core::wage_quote(e));
            paid += e.wage;
        } else {
            EXPECT_EQ(e.gang, -1);
        }
        EXPECT(!s23_listed(*w, 1, men[k]));
    }
    EXPECT_EQ(w->entities().all()[clerk].gang, -1);
    EXPECT_EQ(gd.ledger.ai_budget, budget0 - paid);
    // No hood is minted at the HQ: the list is 0x6D7080's only source.
    std::size_t minted = 0;
    for (const Entity& e : w->entities().all())
        if (e.alive && e.gang == 1 && e.source_section == 0xFF) ++minted;
    EXPECT_EQ(minted, 0u);
}

// S23: 0x6D6070 L89-L107 empties the list after the AI's turn (0x6D7080, then the weekly
// turn 0x6D4690); a man left on it goes back to the free agents.
GOC_TEST(s23_ai_turn_empties_the_recruit_list) {
    auto w = s23_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->set_ticks_per_week(400);
    const auto& gd = w->gangs()[1];
    std::vector<std::size_t> men;
    for (int k = 0; k < 6; ++k) {
        men.push_back(s23_free_man(*w, 27, gd.hq_col + 1, gd.hq_row + 1,
                                   0xFA232000u + static_cast<std::uint32_t>(k)));
        w->debug_list_recruit(1, static_cast<std::uint32_t>(men.back()) + 1);
    }
    const std::uint32_t wk = w->week();
    for (int guard = 0; guard < 20000 && w->week() == wk; ++guard) w->advance(0.25);
    for (const std::size_t i : men) EXPECT(!s23_listed(*w, 1, i));
}

// S23: 0x6D4690 step 7 (L484-L668). With the recruit flag up and the pool count under the
// cap, task 30 plants Recruiting orders at the posting spots the gang knows, the list is
// culled to count / 2 at opponents 0 (at least 1) and each quota team takes what its week
// fits. At the cap (+0x148 >= 60 at opponents 0) nothing is planted. The recode had no
// wave: a quota team held no order and the HQ spawn stood in.
GOC_TEST(s23_recruit_wave_gives_the_quota_team_recruiting_orders) {
    auto w = s23_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const auto& all = w->entities().all();
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 1 &&
            all[i].raw_tag == 29 && all[i].on_map())
            lt = i;
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    // Task 30 reads no knowledge (0x675F50): Scene1's posting spots stand from the load.
    int spots = 0;
    for (const auto& c : w->grid()->cells())
        if (c.master_col == 0xFFFF && c.master_row == 0xFFFF && c.type == 3 &&
            (c.biz_kind == 91 || c.biz_kind == 57 || c.biz_kind == 124))
            ++spots;
    std::printf("  Scene1 posting spots (gyms, pool halls, docks) %d\n", spots);
    EXPECT(spots > 0);
    if (spots > 10) spots = 10;
    const auto teams = w->debug_ai_recruit_wave(1, 20, {lt});
    std::size_t orders = 0;
    for (const auto& [man, list] : teams) {
        EXPECT_EQ(man, lt);
        for (const auto& c : list) {
            EXPECT(c.order.kind == goc::core::OrderKind::Recruit);
            EXPECT_EQ(c.unit_index1, static_cast<std::uint32_t>(lt) + 1);
            ++orders;
        }
    }
    std::printf("  wave: %zu team(s), %zu order(s)\n", teams.size(), orders);
    EXPECT_EQ(teams.size(), 1u);
    EXPECT(orders >= 1);
    EXPECT(orders <= static_cast<std::size_t>(spots > 1 ? spots / 2 : 1));
    EXPECT(w->debug_ai_recruit_wave(1, 60, {lt}).empty());
}

// GOCS v64: the four lists survive a save; a v63 file loads them empty.
GOC_TEST(s23_savestate_v64_recruit_list_ladder) {
    auto w = s23_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t a = s23_free_man(*w, 29, 10, 10, 0xFA233000u);
    const std::size_t b = s23_free_man(*w, 29, 10, 11, 0xFA233001u);
    w->debug_list_recruit(2, static_cast<std::uint32_t>(a) + 1);
    w->debug_list_recruit(2, static_cast<std::uint32_t>(b) + 1);
    w->debug_list_recruit(3, static_cast<std::uint32_t>(b) + 1);
    const std::string tmp = goctest::temp_fixture("goc_s23_v64_recruit");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = s23_scene1();
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT(w2->recruit_list(2) == w->recruit_list(2));
        EXPECT(w2->recruit_list(3) == w->recruit_list(3));
        EXPECT(w2->recruit_list(1).empty());
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 63));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = s23_scene1();
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (std::size_t g = 0; g < 4; ++g) EXPECT(w3->recruit_list(g).empty());
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
