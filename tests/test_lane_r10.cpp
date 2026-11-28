// (2026-11-14): the open SIM rows that need save fields (s7).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

std::optional<World> r10_scene1() {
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

std::vector<Entity>& r10_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A person on gang g's lists (the wage bill's set: a wage over 0).
bool r10_listed(const Entity& e, int g) {
    return e.kind == EntityKind::Person && e.alive && e.gang == g && e.wage > 0 &&
           ((e.raw_tag >= 26 && e.raw_tag <= 31) || e.source_section == 0xFF);
}

// The first `n` hoods on gang g's lists, at large.
std::vector<std::size_t> r10_hoods(World& w, int g, std::size_t n) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i) {
        const Entity& e = all[i];
        if (r10_listed(e, g) && e.raw_tag == 29 && !e.custody && !e.arrested) out.push_back(i);
    }
    return out;
}

void r10_set_list_loyalty(World& w, int g, int v) {
    for (Entity& e : r10_all(w))
        if (r10_listed(e, g)) e.loyalty = static_cast<std::uint8_t>(v);
}

}  // namespace

// The release 0x6D87A0 L38-L39 `if (man+0x84 & 0x200000)
// 0x6D40A0(-2)`: a man who has had a reset with his gang (the reset sets the bit at L106)
// costs every person on its lists 2 loyalty when he goes, himself included (he is still on
// his list). The recode's release took nothing.
GOC_TEST(r10_sim11_settled_leaver_costs_every_list_person_two) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    {
        int persons = 0, settled = 0, leaving = 0;
        for (const Entity& e : w->entities().all())
            if (e.kind == EntityKind::Person && e.gang >= 0) {
                ++persons;
                settled += e.settled ? 1 : 0;
                leaving += e.leaving ? 1 : 0;
            }
        std::printf("  load: %d gang persons, %d settled, %d leaving (the authored +0x84)\n",
                    persons, settled, leaving);
        EXPECT_EQ(leaving, 0);
    }
    w->debug_run_weekly_crew_morale();   // one reset: every employed man is settled
    const std::vector<std::size_t> men = r10_hoods(*w, 0, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    const std::size_t man = men[0];
    EXPECT(w->entities().all()[man].settled);
    r10_set_list_loyalty(*w, 0, 100);
    r10_set_list_loyalty(*w, 1, 100);
    w->dismiss(man);
    int g0 = 0, g0_98 = 0, g1_moved = 0;
    for (const Entity& e : w->entities().all()) {
        if (r10_listed(e, 0)) {
            ++g0;
            g0_98 += e.loyalty == 98 ? 1 : 0;
        }
        if (r10_listed(e, 1) && e.loyalty != 100) ++g1_moved;
    }
    std::printf("  g0 list %d, %d at 98; g1 moved %d\n", g0, g0_98, g1_moved);
    EXPECT(g0 > 10);
    EXPECT_EQ(g0_98, g0);
    EXPECT_EQ(g1_moved, 0);
    EXPECT_EQ(w->entities().all()[man].gang, -1);
    EXPECT(w->entities().all()[man].settled);   // 0x6D87A0 writes no bit
}

// No hire path writes 0x200000 (0x6D8D10 and the hire-screen commands do not), so a
// man hired this week and let go before his first reset costs nothing; after that reset he
// is settled.
GOC_TEST(r10_sim11_unsettled_hire_costs_nothing_until_his_first_reset) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    int human = -1;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = static_cast<int>(g);
    EXPECT(human >= 0);
    if (human < 0) return;
    w->debug_set_gang_cash(static_cast<std::size_t>(human), 100000);
    // The hire through the register (the pool is retired).
    const std::size_t n0 = w->entities().all().size();
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);
    const std::size_t man = n0;   // the hire appends him
    EXPECT(man < w->entities().all().size());
    if (man >= w->entities().all().size()) return;
    EXPECT_EQ(w->entities().all()[man].gang, human);
    EXPECT(!w->entities().all()[man].settled);
    r10_set_list_loyalty(*w, human, 100);
    w->dismiss(man);
    int moved = 0;
    for (const Entity& e : w->entities().all())
        if (r10_listed(e, human) && e.loyalty != 100) ++moved;
    EXPECT_EQ(moved, 0);
    // A second hire, then a reset: settled.
    const std::size_t n1 = w->entities().all().size();
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);
    if (n1 >= w->entities().all().size()) return;
    r10_all(*w)[n1].loyalty = 200;
    w->debug_run_weekly_crew_morale();
    EXPECT(w->entities().all()[n1].settled);
}

// An accepted Recruit offer on a man of another gang sets +0x84
// 0x100000 and clears 0x200000 (0x4CF0A0 L348-L350); he stays on his old gang's lists and
// leaves at its next reset (0x460300 L201, released from his +0x74 gang), whose end clears
// the bit (L209). Before, the bit had no state and the man stayed until the poacher's weekly
// hire took him.
GOC_TEST(r10_sim12_poached_man_leaves_his_gang_at_its_next_reset) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = r10_all(*w);
    // An AI recruiter of g1 at large (outdoors when one is), and a g2 hood in his cell.
    std::size_t rec = SIZE_MAX;
    for (int outdoor = 1; outdoor >= 0 && rec == SIZE_MAX; --outdoor)
        for (std::size_t i = 0; i < all.size() && rec == SIZE_MAX; ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang == 1 && e.raw_tag == 29 &&
                !e.arrested && !e.custody &&
                (!outdoor || w->movement().walkable(e.fine_col, e.fine_row)))
                rec = i;
        }
    const std::vector<std::size_t> tv = r10_hoods(*w, 2, 1);
    EXPECT(rec != SIZE_MAX);
    EXPECT_EQ(tv.size(), 1u);
    if (rec == SIZE_MAX || tv.empty()) return;
    const std::size_t t = tv[0];
    EXPECT(!w->gangs()[1].human);
    all[rec].intelligence = 255;   // gate 255
    all[t].loyalty = 0;            // block 0 + the cell's fear byte < 255
    all[t].settled = true;
    all[t].fine_col = all[rec].fine_col;
    all[t].fine_row = all[rec].fine_row;
    all[t].sub_x = all[rec].sub_x;
    all[t].sub_y = all[rec].sub_y;
    w->orders().clear(t);
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Recruit;
    o.target_index1 = static_cast<std::uint32_t>(t) + 1;
    o.target_id = all[t].id;
    w->orders().clear(rec);
    w->orders().assign(rec, o);
    for (int k = 0; k < 2000 && w->orders().queue(rec)->has_current(); ++k) w->debug_run_ticks(1);
    const Entity& m = w->entities().all()[t];
    std::printf("  after the offer: gang %d leaving %d settled %d listed %d\n", m.gang,
                m.leaving ? 1 : 0, m.settled ? 1 : 0,
                w->recruit_list(1).empty() ? 0 : 1);
    EXPECT_EQ(m.gang, 2);            // still g2's
    EXPECT(m.leaving);
    EXPECT(!m.settled);
    bool on_list = false;
    for (const std::uint32_t v : w->recruit_list(1)) on_list |= v == t + 1;
    EXPECT(on_list);
    r10_all(*w)[t].loyalty = 200;   // loyal enough to stay but for the bit
    w->debug_run_weekly_crew_morale();
    const Entity& m2 = w->entities().all()[t];
    std::printf("  after g2's reset: gang %d deserted %d leaving %d\n", m2.gang,
                static_cast<int>(m2.deserted_gang), m2.leaving ? 1 : 0);
    EXPECT_EQ(m2.gang, -1);
    EXPECT_EQ(static_cast<int>(m2.deserted_gang), 2);
    EXPECT(!m2.leaving);
}

// A held man is walked by the reset too (0x460300's block is under `if (+0x74)`;
// bit 7 gates only the HQ walk and the leave), so a man in custody paid under his demand
// loses loyalty; the leave test keeps him (held), and L209 still clears the walk-out bit.
GOC_TEST(r10_sim12_custody_member_takes_the_loyalty_step) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<std::size_t> men = r10_hoods(*w, 0, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    Entity& e = r10_all(*w)[men[0]];
    e.arrested = true;
    e.custody = true;
    e.wage = 50;
    e.wage_demand = 100;   // ratio 50: -16
    e.loyalty = 10;
    e.leaving = true;
    const std::uint16_t col = e.fine_col, row = e.fine_row;
    w->debug_run_weekly_crew_morale();
    const Entity& a = w->entities().all()[men[0]];
    std::printf("  custody man: loyalty %d gang %d leaving %d\n", static_cast<int>(a.loyalty),
                a.gang, a.leaving ? 1 : 0);
    EXPECT_EQ(static_cast<int>(a.loyalty), 0);   // 10 - 16, floor 0 (was skipped: 10)
    EXPECT_EQ(a.gang, 0);                        // held: no walk-out
    EXPECT(!a.leaving);
    EXPECT(a.settled);
    EXPECT_EQ(a.fine_col, col);                  // no HQ walk for a held man
    EXPECT_EQ(a.fine_row, row);
}

// GOCS v67 carries both bits; a v66 image saved after a rollover reads
// every employed person as settled and nobody as leaving (the CHOICE in the version note).
GOC_TEST(r10_savestate_v67_person_bits_ladder) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_weekly_crew_morale();
    w->debug_set_week(3);
    auto& all = r10_all(*w);
    const std::vector<std::size_t> men = r10_hoods(*w, 1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    all[men[0]].settled = false;
    all[men[1]].leaving = true;
    const std::string tmp = goctest::temp_fixture("goc_r10_v67_bits");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = r10_scene1();
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const auto& b = w2->entities().all();
        EXPECT(!b[men[0]].settled);
        EXPECT(b[men[1]].settled);
        EXPECT(b[men[1]].leaving);
        int same = 0, n = 0;
        for (std::size_t i = 0; i < all.size() && i < b.size(); ++i) {
            ++n;
            same += (all[i].settled == b[i].settled && all[i].leaving == b[i].leaving) ? 1 : 0;
        }
        EXPECT_EQ(same, n);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 66));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = r10_scene1();
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const auto& c = w3->entities().all();
        EXPECT(c[men[0]].settled);    // employed, week 3: settled
        EXPECT(!c[men[1]].leaving);
        int wrong = 0;
        for (const Entity& e : c)
            if (e.kind == EntityKind::Person &&
                e.settled != (e.gang >= 0 && e.wage > 0))
                ++wrong;
        EXPECT_EQ(wrong, 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

namespace {

// A hood of the human gang at large.
std::size_t r10_human_hood(World& w, int* human_out) {
    int human = -1;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) human = static_cast<int>(g);
    if (human_out) *human_out = human;
    if (human < 0) return SIZE_MAX;
    const std::vector<std::size_t> h = r10_hoods(w, human, 1);
    return h.empty() ? SIZE_MAX : h[0];
}

}  // namespace

// The hire screen's promotion (cmd 6, apply 0x67DC90 L37-L48) builds a
// class-31 0x284 lieutenant and sets wage := 0x460870(31), demand := wage. The recode kept
// the class at 29 -> 28 with no class byte (wage_quote read base 50 afterwards) and stored
// the wage the confirm passed in.
GOC_TEST(r10_sim14_promotion_takes_the_class_31_quote) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t h = r10_human_hood(*w, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    Entity& e = r10_all(*w)[h];
    const int q31 = goc::core::wage_quote_for_class(e, 31);
    const int q29 = goc::core::wage_quote(e);
    e.wage_demand = static_cast<std::uint16_t>(q31 - 40);
    e.wage = e.wage_demand;
    EXPECT_EQ(goc::core::wage_quote_for_class(e, 31), q31);   // 40 behind: the figure
    EXPECT(w->promote_member(h, 175));
    const Entity& p = w->entities().all()[h];
    std::printf("  hood quote %d, class-31 quote %d; after: wage %d demand %d class %d\n", q29,
                q31, static_cast<int>(p.wage), static_cast<int>(p.wage_demand),
                static_cast<int>(p.type_index));
    EXPECT_EQ(q31, q29 + 50);
    EXPECT_EQ(static_cast<int>(p.raw_tag), 28);
    EXPECT_EQ(static_cast<int>(p.type_index), 31);
    EXPECT_EQ(static_cast<int>(p.wage), q31);
    EXPECT_EQ(static_cast<int>(p.wage_demand), q31);
    EXPECT_EQ(goc::core::wage_quote(p), q31);   // base 100 from the class byte
}

// 0x460870 returns the stored demand when it is within $20 of the figure
// (`demand + 20 >= q`), so a promotion keeps such a man's demand as his wage.
GOC_TEST(r10_sim14_promotion_keeps_a_demand_within_twenty) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t h = r10_human_hood(*w, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    Entity& e = r10_all(*w)[h];
    const int q31 = goc::core::wage_quote_for_class(e, 31) ;
    e.wage_demand = static_cast<std::uint16_t>(q31 - 20);
    e.wage = 10;
    EXPECT(w->promote_member(h, 0));
    const Entity& p = w->entities().all()[h];
    EXPECT_EQ(static_cast<int>(p.wage), q31 - 20);
    EXPECT_EQ(static_cast<int>(p.wage_demand), q31 - 20);
}

// The demand ratchet runs once, in the reset (run_weekly_crew_morale, 0x460300
// L131-L135); the later person upkeep no longer repeats it.
GOC_TEST(r10_sim14_person_upkeep_does_not_ratchet_the_demand) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<std::size_t> men = r10_hoods(*w, 1, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.empty()) return;
    Entity& e = r10_all(*w)[men[0]];
    const int q = goc::core::wage_quote(e);
    e.wage = 1;
    e.wage_demand = static_cast<std::uint16_t>(q > 30 ? q - 30 : 0);
    const int before = e.wage_demand;
    w->debug_run_weekly_person_upkeep();
    EXPECT_EQ(static_cast<int>(w->entities().all()[men[0]].wage_demand), before);
    e.loyalty = 255;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(w->entities().all()[men[0]].wage_demand), q);
}

// GOCS v68 carries the class byte; a v67 image reads the rebuild's.
GOC_TEST(r10_savestate_v68_class_byte_ladder) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t h = r10_human_hood(*w, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    const int authored = w->entities().all()[h].type_index;
    EXPECT(w->promote_member(h, 0));
    const std::string tmp = goctest::temp_fixture("goc_r10_v68_class");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = r10_scene1();
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(w2->entities().all()[h].type_index), 31);
        EXPECT_EQ(static_cast<int>(w2->entities().all()[h].raw_tag), 28);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 67));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = r10_scene1();
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        std::printf("  authored class %d; v67 load reads %d\n", authored,
                    static_cast<int>(w3->entities().all()[h].type_index));
        EXPECT_EQ(static_cast<int>(w3->entities().all()[h].type_index), authored);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ('s last item): +0x9D is kept live. 0x460300 L97-L99 adds a
// week of service for every person whose weekly reaches it; a manager posted at his cell
// (0x4C3AA0 L45) and the command person never reach it and stand still; a man in custody
// is walked and ages. The recode derived every person's byte from the week.
GOC_TEST(r10_age_posted_and_command_stand_still) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = r10_all(*w);
    std::size_t posted = SIZE_MAX, command = SIZE_MAX;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (posted == SIZE_MAX && c.runner_entity > 0 && c.runner_entity <= all.size() &&
            all[c.runner_entity - 1].raw_tag == 28 && all[c.runner_entity - 1].gang == 0)
            posted = c.runner_entity - 1;
    for (std::size_t i = 0; i < all.size() && command == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 31)
            command = i;
    const std::vector<std::size_t> men = r10_hoods(*w, 0, 2);
    EXPECT(posted != SIZE_MAX);
    EXPECT(command != SIZE_MAX);
    EXPECT_EQ(men.size(), 2u);
    if (posted == SIZE_MAX || command == SIZE_MAX || men.size() != 2) return;
    all[men[1]].arrested = true;
    all[men[1]].custody = true;
    all[men[0]].loyalty = all[men[1]].loyalty = 200;
    all[men[0]].age_base = 40;
    all[men[1]].age_base = 255;
    const int a_post = all[posted].age_base, a_cmd = all[command].age_base;
    w->debug_run_weekly_crew_morale();
    w->debug_set_week(1);
    const auto age = [&](std::size_t i) { return w->entities().all()[i].age_weeks(w->week()); };
    std::printf("  posted %d -> %d, command %d -> %d, hood 40 -> %d, custody 255 -> %d\n", a_post,
                age(posted), a_cmd, age(command), age(men[0]), age(men[1]));
    EXPECT_EQ(age(posted), a_post);
    EXPECT_EQ(age(command), a_cmd);
    EXPECT_EQ(age(men[0]), 41);
    EXPECT_EQ(age(men[1]), 255);   // cap
}

// A man the site supply mints (0x40829C -> 0x434960, the ctor zeroes
// +0x9D) starts at 0 whatever the week; the recode read the week as his service.
GOC_TEST(r10_age_minted_man_starts_at_zero) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_set_week(6);
    const std::size_t n0 = w->entities().all().size();
    w->debug_run_weekly_population();
    int minted = 0, zero = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = n0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || e.source_section != 0xFE) continue;
        ++minted;
        zero += e.age_weeks(w->week()) == 0 ? 1 : 0;
    }
    std::printf("  week 6: %d minted, %d at 0\n", minted, zero);
    EXPECT(minted > 0);
    EXPECT_EQ(zero, minted);
}

// GOCS v69 keeps the v59 field as the live byte; a v68 image read it as the
// authored / hire byte with the week added (Entity::legacy_age at the saved week).
GOC_TEST(r10_savestate_v69_live_age_ladder) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::vector<std::size_t> men = r10_hoods(*w, 1, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    auto& all = r10_all(*w);
    all[men[0]].age_base = 40;   // an authored byte
    all[men[0]].joined_week = 0;
    all[men[1]].age_base = 100;  // a hire in week index 2 (joined_week = 3)
    all[men[1]].joined_week = 3;
    w->debug_set_week(5);
    const std::string tmp = goctest::temp_fixture("goc_r10_v69_age");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = r10_scene1();
        EXPECT(w2.has_value());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(w2->entities().all()[men[0]].age_base), 40);
        EXPECT_EQ(static_cast<int>(w2->entities().all()[men[1]].age_base), 100);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 68));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = r10_scene1();
        EXPECT(w3.has_value());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        // A v68 file keeps its men's ages: legacy_age at the saved week, not the stored byte.
        EXPECT_EQ(static_cast<int>(w3->entities().all()[men[0]].age_base), 45);    // 40 + 5
        EXPECT_EQ(static_cast<int>(w3->entities().all()[men[1]].age_base), 103);   // 100 + 3
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The pre-v69 derivation, kept for the old saves' load (the numbers b25 pinned on it).
GOC_TEST(r10_legacy_age_derivation) {
    Entity e;
    e.age_base = 10;
    EXPECT_EQ(e.legacy_age(0), 10);
    EXPECT_EQ(e.legacy_age(5), 15);
    e.age_base = 0;
    e.joined_week = 4;   // hired in week index 3
    EXPECT_EQ(e.legacy_age(3), 0);
    EXPECT_EQ(e.legacy_age(9), 6);
    e.age_base = 250;
    e.joined_week = 0;
    EXPECT_EQ(e.legacy_age(100), 255);
}

// An unposted lieutenant's weekly 0x48E140 stages his +0x180 box into
// the illegal lane (L270-L300) before it reaches his reset (the tail L1312 -> 0x4C3AA0 ->
// 0x6F9950 -> 0x460300), so one who walks out has banked it. The recode released him first
// and the finance pass, which no longer saw him as a member, never booked the box.
GOC_TEST(r10_sim13_leaving_lieutenant_banks_his_box) {
    auto w = r10_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& all = r10_all(*w);
    std::vector<char> posted(all.size(), 0);
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.runner_entity > 0 && c.runner_entity <= all.size()) posted[c.runner_entity - 1] = 1;
    std::size_t lt = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && lt == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (r10_listed(e, 1) && e.raw_tag == 28 && e.type_index == 31 && !posted[i] &&
            !e.arrested && !e.custody)
            lt = i;
    }
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    Entity& e = all[lt];
    e.wage_demand = e.wage;   // paid his demand: no cut, the step +4
    e.loyalty = 10;           // 14 after the step: under 16, he walks out
    e.team_box = 800;
    const std::int64_t cash0 = w->gangs()[1].cash;
    const long long ill0 = w->gangs()[1].ledger.illegal_income;
    w->debug_run_weekly_crew_morale();
    const Entity& a = w->entities().all()[lt];
    std::printf("  lieutenant: gang %d box %d; g1 cash +%lld, illegal +%lld\n", a.gang,
                static_cast<int>(a.team_box), static_cast<long long>(w->gangs()[1].cash - cash0),
                static_cast<long long>(w->gangs()[1].ledger.illegal_income - ill0));
    EXPECT_EQ(a.gang, -1);
    EXPECT_EQ(a.team_box, 0);
    EXPECT_EQ(static_cast<long long>(w->gangs()[1].cash - cash0), 800LL);
    EXPECT_EQ(static_cast<long long>(w->gangs()[1].ledger.illegal_income - ill0), 800LL);
}
