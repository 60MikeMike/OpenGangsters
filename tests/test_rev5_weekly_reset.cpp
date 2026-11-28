// (third part): the weekly person reset. Retail's 0x460300 runs, for a person
// with an employer (+0x74), the wage demand ratchet, the loyalty step and the leave
// test in one block (L104-L207); World::run_weekly_crew_morale is the recode's port of
// that block. Each case sets up employed hoods of Scene1's human gang by hand and
// runs the pass once; all skip without the install.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/scenario/scenario_load.h"
#include "data/scenario/section15.h"
#include "test_framework.h"

namespace rev5_reset_test {

using goc::core::Entity;
using goc::core::EntityKind;

inline std::optional<std::vector<goc::data::Section>> scene1_sections() {
    namespace fs = std::filesystem;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

// The first `n` hoods of gang 0's own lists (sections 6-9: employed, on the wage
// bill), as indices into the entity store.
inline std::vector<std::size_t> roster_hoods(goc::core::World& w, std::size_t n) {
    std::vector<std::size_t> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && !e.custody && e.gang == 0 &&
            e.raw_tag == 29 && e.source_section == 6 && e.wage > 0)
            out.push_back(i);
    }
    return out;
}

// A hood whose role figure (wage_quote, 0x460A20's formula) is the bare class base,
// 50: no Intelligence, no skill, no feeling for his own gang.
inline void plain_hood(Entity& e, int wage, int demand, int loyalty) {
    e.intelligence = 0;
    e.stealth = e.intimidation = e.firearms = e.business = e.organisation = 0;
    e.skills_aux = {0, 0, 0, 0, 0};
    e.attitude_hostility[0] = 0;
    e.attitude_fear[0] = 0;
    e.arrested = false;
    e.wage = static_cast<std::uint16_t>(wage);
    e.wage_demand = static_cast<std::uint16_t>(demand);
    e.loyalty = static_cast<std::uint8_t>(loyalty);
}

// Scene1's gang people by where they stand: 0 the gang's own lists (sections 6-9,
// the command's person apart), 1 the city's mobile list (section 15), 2 the
// command's own person. -1 = not a gang person.
inline int standing(const Entity& e) {
    if (e.kind != EntityKind::Person || !e.alive || e.gang < 0 || e.gang > 3) return -1;
    if (e.raw_tag < 26 || e.raw_tag > 31) return -1;
    if (e.source_section == 15) return 1;
    if (e.raw_tag == 31) return 2;
    return 0;
}
inline constexpr int kListed[4] = {25, 19, 23, 26};     // 93: the lists less the command
inline constexpr int kLoose[4] = {10, 8, 11, 15};       // 44: the mobile list's units

}  // namespace rev5_reset_test

// 0x460300 L139-L153 (0x460594-0x4605BF): a member paid his demand gains 4, and the
// byte saturates: v = +0x9C + 4, over 255 stores 255. (The recode added 4 only under
// 251, so 251..255 never moved and the byte topped out at 254.)
GOC_TEST(rev5_reset_paid_member_heals_four_up_to_255) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    const std::vector<std::size_t> men = roster_hoods(w, 7);
    EXPECT_EQ(men.size(), 7u);
    if (men.size() != 7) return;
    static const int kFrom[7] = {100, 250, 251, 252, 253, 254, 255};
    static const int kTo[7] = {104, 254, 255, 255, 255, 255, 255};
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t k = 0; k < 7; ++k) plain_hood(all[men[k]], 600, 600, kFrom[k]);
    w.debug_run_weekly_crew_morale();
    for (std::size_t k = 0; k < 7; ++k) {
        EXPECT_EQ(static_cast<int>(all[men[k]].loyalty), kTo[k]);
        EXPECT_EQ(all[men[k]].gang, 0);
    }
}

// 0x460300 L200-L201: `(+0x84 & 0x80) == 0 && (+0x9C < 0x10 || +0x84 & 0x100000)`.
// Bit 0x80 is the arrest bit: a member under arrest does not walk out, whatever his
// loyalty; the same man at large does. (Custody was already passed over by the pass.)
GOC_TEST(rev5_reset_arrested_member_does_not_walk_out) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    const std::vector<std::size_t> men = roster_hoods(w, 2);
    EXPECT_EQ(men.size(), 2u);
    if (men.size() != 2) return;
    auto& all = w.entities_mutable().all_mutable();
    plain_hood(all[men[0]], 600, 600, 0);
    plain_hood(all[men[1]], 600, 600, 0);
    all[men[0]].arrested = true;
    w.debug_run_weekly_crew_morale();
    EXPECT_EQ(all[men[0]].gang, 0);                               // held: he stays
    EXPECT_EQ(static_cast<int>(all[men[0]].deserted_gang), -1);
    // Re-pinned (main's approval): the step (+4), then men[1]'s
    // walk-out costs the lists 2. 0x460300 L104-L107 sets +0x84 0x200000 for every
    // employed person ahead of the step; the leave at L201 goes to the release 0x6D87A0,
    // whose L38-L39 calls 0x6D40A0(-2) on every list person, men[0] (held, still listed)
    // included. Walk order: men[0] is stepped before men[1] leaves, because the recode
    // walks the store in index order and men[0] has the lower index (both are section-6
    // hoods, loaded in the file's list order). Retail walks the gang's lists in 0x6CFB30's
    // order (L936-L1228); that the store order is that order is not established here.
    EXPECT_EQ(static_cast<int>(all[men[0]].loyalty), 2);          // the step, then the toll
    EXPECT_EQ(all[men[1]].gang, -1);                              // at large: he leaves
    EXPECT_EQ(static_cast<int>(all[men[1]].deserted_gang), 0);
}

// 0x460300 L131-L199: the step reads the stored demand +0x9A against the wage +0x7E.
// diff = demand - wage: none or negative +4, up to 20 nothing, over 20 by the ratio
// 100 * wage / demand: over 76 -4, over 51 -8, over 26 -16, over 1 -32, else -64.
// (The recode compared the wage with the bare class figure, 50 or 100, so a man paid
// 100 against a demand of 150 gained 4.)
GOC_TEST(rev5_reset_loyalty_step_reads_the_stored_demand) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    struct Case { int wage, demand, step; };
    static const Case kCases[10] = {
        {600, 600, 4},      // paid his demand
        {100, 115, 0},      // short by 15
        {100, 120, 0},      // short by 20
        {100, 129, -4},     // ratio 77
        {100, 130, -8},     // ratio 76
        {100, 150, -8},     // ratio 66
        {51, 100, -16},     // ratio 51
        {26, 100, -32},     // ratio 26
        {2, 100, -32},      // ratio 2
        {1, 100, -64},      // ratio 1
    };
    const std::vector<std::size_t> men = roster_hoods(w, 10);
    EXPECT_EQ(men.size(), 10u);
    if (men.size() != 10) return;
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t k = 0; k < 10; ++k)
        plain_hood(all[men[k]], kCases[k].wage, kCases[k].demand, 128);
    w.debug_run_weekly_crew_morale();
    for (std::size_t k = 0; k < 10; ++k) {
        EXPECT_EQ(static_cast<int>(all[men[k]].loyalty), 128 + kCases[k].step);
        EXPECT_EQ(static_cast<int>(all[men[k]].wage_demand), kCases[k].demand);
        EXPECT_EQ(all[men[k]].gang, 0);
    }
}

// L131-L135, the ratchet ahead of the step: the demand never sits under the wage,
// and when it runs more than $20 behind the role figure (0x460A20's formula, here
// wage_quote) it jumps to it. The step then reads the raised demand in the same pass.
GOC_TEST(rev5_reset_demand_ratchets_before_the_step) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    const std::vector<std::size_t> men = roster_hoods(w, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    auto& all = w.entities_mutable().all_mutable();
    // A: Intelligence 200 lifts the figure to 50 + (50 + 4 + 200) / 4 = 113; a demand
    // of 60 is more than 20 behind it.
    plain_hood(all[men[0]], 60, 60, 128);
    all[men[0]].intelligence = 200;
    const int figure = goc::core::wage_quote(all[men[0]]);
    EXPECT_EQ(figure, 113);
    // B: the same man asking 95: within 20 of the figure, the demand stays.
    plain_hood(all[men[1]], 95, 95, 128);
    all[men[1]].intelligence = 200;
    // C: a demand under the wage rises to the wage.
    plain_hood(all[men[2]], 300, 120, 128);
    w.debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(all[men[0]].wage_demand), 113);
    EXPECT_EQ(static_cast<int>(all[men[0]].loyalty), 128 - 8);    // ratio 6000 / 113 = 53
    EXPECT_EQ(static_cast<int>(all[men[1]].wage_demand), 95);
    EXPECT_EQ(static_cast<int>(all[men[1]].loyalty), 128 + 4);
    EXPECT_EQ(static_cast<int>(all[men[2]].wage_demand), 300);
    EXPECT_EQ(static_cast<int>(all[men[2]].loyalty), 128 + 4);
}

// The order in the week. Retail's gang weekly 0x6CFB30 calls every member's reset
// (L956-L1228: ratchet, loyalty step, leave test) and only then its pay ladder
// (L1248, 0x6D3D20: a week nobody is paid takes 48 off every list member). A man the
// week's no-pay hit takes under 16 is still in the gang when that rollover ends, and
// walks out at the next one. (The recode ran the ladder first and lost him at once.)
GOC_TEST(rev5_reset_runs_before_the_pay_ladder) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    w.set_ticks_per_week(1200);
    w.set_opponents_ai(0);
    w.scheduler().set_speed_level(4);
    const std::vector<std::size_t> men = roster_hoods(w, 1);
    EXPECT_EQ(men.size(), 1u);
    if (men.size() != 1) return;
    const std::size_t man = men[0];
    // A wage the treasury cannot half-pay: the ladder pays nobody (a bill over 30000
    // against 10000 in hand).
    plain_hood(w.entities_mutable().all_mutable()[man], 30000, 30000, 40);
    w.debug_set_gang_cash(0, 10000);
    const auto roll = [&] {
        const std::uint32_t wk = w.week();
        int guard = 0;
        while (w.week() == wk && ++guard < 200000) w.advance(0.25);
    };
    roll();
    EXPECT_EQ(w.week(), 1u);
    {
        const Entity& e = w.entities().all()[man];
        std::printf("  after rollover 1: gang %d loyalty %d pay level %d\n", e.gang,
                    static_cast<int>(e.loyalty),
                    static_cast<int>(w.last_week().gang_ledgers[0].pay_level));
        EXPECT_EQ(static_cast<int>(w.last_week().gang_ledgers[0].pay_level), 0);
        EXPECT_EQ(e.gang, 0);                           // reset first: 40 + 4, he stays
        EXPECT_EQ(static_cast<int>(e.loyalty), 0);      // then the ladder: 44 - 48, floor 0
    }
    roll();
    EXPECT_EQ(w.week(), 2u);
    {
        const Entity& e = w.entities().all()[man];
        std::printf("  after rollover 2: gang %d\n", e.gang);
        EXPECT_EQ(e.gang, -1);                          // the next reset: 0 + 4 is under 16
        EXPECT_EQ(static_cast<int>(e.deserted_gang), 0);
    }
}

// 0x460300 L104: the block (ratchet, loyalty step, leave test) runs for a person with
// an employer (+0x74) only. Scene1: the 93 people of the gangs' own lists have their
// command as employer in the section-12 stream; the 44 units of the city's mobile
// list have none, and the command's own person has no person reset. With everyone on
// 100, one pass moves list people to 104 and nobody else.
// Re-pinned with the posted-manager commit: of the 93, the one owner a gang posts at
// its front is passed over by the class weekly 0x4C3AA0 (see
// rev5_reset_passes_over_a_posted_manager), so 24 / 18 / 22 / 25 move, 89 in all.
// Before that commit this case had all 93 moving, which was the employer gate alone.
GOC_TEST(rev5_reset_step_is_for_people_with_an_employer) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    auto& all = w.entities_mutable().all_mutable();
    std::vector<char> posted(all.size(), 0);
    if (w.grid())
        for (const goc::core::Cell& c : w.grid()->cells())
            if (c.runner_entity > 0 && c.runner_entity <= all.size())
                posted[c.runner_entity - 1] = 1;
    for (Entity& e : all)
        if (standing(e) >= 0) e.loyalty = 100;
    w.debug_run_weekly_crew_morale();
    int n[3][4] = {}, moved[3][4] = {}, post[4] = {};
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        const int s = standing(e);
        if (s < 0) continue;
        ++n[s][e.gang];
        moved[s][e.gang] += e.loyalty != 100 ? 1 : 0;
        if (s == 0 && posted[i]) {
            ++post[e.gang];
            EXPECT_EQ(static_cast<int>(e.loyalty), 100);
        } else if (s == 0) {
            EXPECT_EQ(static_cast<int>(e.loyalty), 104);
        }
    }
    for (int g = 0; g < 4; ++g) {
        std::printf("  g%d: lists %d (%d moved, %d posted), mobile list %d (%d moved), "
                    "command %d (%d moved)\n", g, n[0][g], moved[0][g], post[g], n[1][g],
                    moved[1][g], n[2][g], moved[2][g]);
        EXPECT_EQ(n[0][g], kListed[g]);
        EXPECT_EQ(post[g], 1);
        EXPECT_EQ(moved[0][g], kListed[g] - 1);
        EXPECT_EQ(n[1][g], kLoose[g]);
        EXPECT_EQ(moved[1][g], 0);
        EXPECT_EQ(n[2][g], 1);
        EXPECT_EQ(moved[2][g], 0);
    }
}

// The pay ladder's hits (0x6D3D20: half pay 0x6D3E70(+8) and 0x6D40A0(-16), no pay
// +32 and -48) walk the lists the bill 0x6D3B20 walks, so they reach the same 93 and
// neither the mobile list's units nor the command's own person.
GOC_TEST(rev5_pay_ladder_hits_the_list_people_only) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    std::vector<goc::core::GangDef> gangs = w.gangs();
    goc::core::EntityStore ents = w.entities();
    for (goc::core::GangDef& g : gangs) g.cash = 0;       // nobody can be paid
    for (Entity& e : ents.all_mutable())
        if (standing(e) >= 0) {
            e.loyalty = 200;
            e.attitude_hostility[static_cast<std::size_t>(e.gang)] = 100;
        }
    std::vector<goc::core::GangLedger> led;
    goc::core::weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &led, 0);
    EXPECT_EQ(led.size(), gangs.size());
    int n[3][4] = {}, hit[3][4] = {};
    for (const Entity& e : ents.all()) {
        const int s = standing(e);
        if (s < 0) continue;
        const int host = e.attitude_hostility[static_cast<std::size_t>(e.gang)];
        ++n[s][e.gang];
        if (e.loyalty == 152 && host == 132) ++hit[s][e.gang];
        else EXPECT(e.loyalty == 200 && host == 100);     // hit in full or not at all
    }
    for (int g = 0; g < 4; ++g) {
        if (static_cast<std::size_t>(g) < led.size())
            EXPECT_EQ(static_cast<int>(led[static_cast<std::size_t>(g)].pay_level), 0);
        std::printf("  g%d: lists %d (%d hit), mobile list %d (%d hit), command %d (%d hit)\n",
                    g, n[0][g], hit[0][g], n[1][g], hit[1][g], n[2][g], hit[2][g]);
        EXPECT_EQ(hit[0][g], kListed[g]);
        EXPECT_EQ(hit[1][g], 0);
        EXPECT_EQ(hit[2][g], 0);
    }
}

// 0x4C3AA0 L33-L102, the class-28 / 31 weekly: with +0x150 bit 0 set (a manager
// posted at a cell, the cell's occupier) it banks the cell's take and returns; only
// the other branch calls the base reset (L102 -> 0x6F9950 -> 0x460300). A posted
// manager takes no ratchet, no loyalty step and no leave test while he holds the
// post. Scene1 posts one list owner per gang (section 12's occupier OptId, the
// recode's Cell::runner_entity). The ladder still reaches him.
GOC_TEST(rev5_reset_passes_over_a_posted_manager) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    EXPECT(w.grid() != nullptr);
    if (!w.grid()) return;
    auto& all = w.entities_mutable().all_mutable();
    // The four posts: one business master a gang, its runner a rank-28 list person.
    std::size_t owner[4] = {SIZE_MAX, SIZE_MAX, SIZE_MAX, SIZE_MAX};
    goc::core::Cell* post[4] = {nullptr, nullptr, nullptr, nullptr};
    int posts = 0;
    for (goc::core::Cell& c : const_cast<goc::core::CityGrid*>(w.grid())->cells_mutable()) {
        if (c.runner_entity == 0 || c.runner_entity > all.size()) continue;
        const Entity& e = all[c.runner_entity - 1];
        ++posts;
        EXPECT_EQ(standing(e), 0);
        EXPECT_EQ(static_cast<int>(e.raw_tag), 28);
        EXPECT_EQ(static_cast<int>(e.type_index), 28);      // the file's class: an owner
        if (standing(e) != 0) continue;
        owner[e.gang] = c.runner_entity - 1;
        post[e.gang] = &c;
    }
    EXPECT_EQ(posts, 4);
    for (int g = 0; g < 4; ++g) EXPECT(owner[g] != SIZE_MAX);
    for (int g = 0; g < 4; ++g)
        if (owner[g] == SIZE_MAX) return;

    // Under 16, and paid 30 against a demand of 40 that sits far under his role
    // figure (97 / 105 / 128 / 119 as authored): the reset would raise the demand to
    // the figure, take 16 or 32 off him and send him away.
    for (int g = 0; g < 4; ++g) {
        Entity& e = all[owner[g]];
        e.loyalty = 5;
        e.wage = 30;
        e.wage_demand = 40;
        EXPECT(goc::core::wage_quote(e) > 60);
    }
    w.debug_run_weekly_crew_morale();
    for (int g = 0; g < 4; ++g) {
        const Entity& e = all[owner[g]];
        EXPECT_EQ(e.gang, g);                                    // no leave test
        EXPECT_EQ(static_cast<int>(e.loyalty), 5);               // no step
        EXPECT_EQ(static_cast<int>(e.wage_demand), 40);          // no ratchet
    }

    // The ladder is the gang's, not the reset's: a week nobody is paid still takes
    // 48 off him (he is on the list the bill walks).
    {
        std::vector<goc::core::GangDef> gangs = w.gangs();
        goc::core::EntityStore ents = w.entities();
        for (goc::core::GangDef& g : gangs) g.cash = 0;
        for (int g = 0; g < 4; ++g) ents.all_mutable()[owner[g]].loyalty = 200;
        std::vector<goc::core::GangLedger> led;
        goc::core::weekly_finance_pass(gangs, ents, nullptr, nullptr, nullptr, &led, 0);
        for (int g = 0; g < 4; ++g)
            EXPECT_EQ(static_cast<int>(ents.all()[owner[g]].loyalty), 152);
    }

    // Off the post he is a list member like any other: the same pass takes the 8
    // and he walks out.
    for (int g = 0; g < 4; ++g) post[g]->runner_entity = 0;
    w.debug_run_weekly_crew_morale();
    for (int g = 0; g < 4; ++g) {
        const Entity& e = all[owner[g]];
        EXPECT_EQ(e.gang, -1);
        EXPECT_EQ(static_cast<int>(e.deserted_gang), g);
    }
}

// 0x460300 L183-L198: a loss week writes the loyalty and then adds 4 to the member's
// hostility to his own gang (vt+0x6C). The role figure reads that hostility (a
// quarter of it), so it follows. A member short by 20 or less, or paid, gains none.
GOC_TEST(rev5_reset_loss_week_adds_four_hostility) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    const std::vector<std::size_t> men = roster_hoods(w, 3);
    EXPECT_EQ(men.size(), 3u);
    if (men.size() != 3) return;
    auto& all = w.entities_mutable().all_mutable();
    plain_hood(all[men[0]], 100, 150, 128);     // ratio 66: a loss of 8 a week
    plain_hood(all[men[1]], 100, 115, 128);     // short by 15: no step
    plain_hood(all[men[2]], 600, 600, 128);     // paid
    EXPECT_EQ(goc::core::wage_quote(all[men[0]]), 50);
    for (int week = 1; week <= 3; ++week) {
        w.debug_run_weekly_crew_morale();
        EXPECT_EQ(static_cast<int>(all[men[0]].loyalty), 128 - 8 * week);
        EXPECT_EQ(static_cast<int>(all[men[0]].attitude_hostility[0]), 4 * week);
        EXPECT_EQ(goc::core::wage_quote(all[men[0]]), 50 + week);
        EXPECT_EQ(static_cast<int>(all[men[1]].attitude_hostility[0]), 0);
        EXPECT_EQ(static_cast<int>(all[men[2]].attitude_hostility[0]), 0);
    }
    EXPECT_EQ(static_cast<int>(all[men[0]].wage_demand), 150);
}

// 0x460A20 switches on the class byte +0x0A: 26 / 27 / 31 take a base of 100, 28 / 29
// take 50. Scene1 authors every list person's demand as that formula's value, so
// wage_quote of the loaded person equals his authored demand: the 14 lieutenants
// (class 31, ranked 28 by the recode: they read 50 low before) and the other 79.
GOC_TEST(rev5_quote_scene1_list_people_match_their_authored_demand) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::GangSections gs = goc::data::parse_gang_sections(*secs);
    EXPECT(gs.ok);
    goc::core::World w;
    EXPECT(w.load(*secs));
    std::map<std::pair<int, std::uint32_t>, const Entity*> by_id;
    for (const Entity& e : w.entities().all())
        if (e.kind == EntityKind::Person)
            by_id[{static_cast<int>(e.source_section), e.id}] = &e;
    static const int kLieutenants[4] = {3, 3, 3, 5};
    int total = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        const goc::data::GangDetail& d = gs.gangs[g];
        int found = 0;
        const auto one = [&](const goc::data::MobileRecord& m) {
            const auto it = by_id.find({static_cast<int>(6 + g), m.id});
            EXPECT(it != by_id.end());
            if (it == by_id.end()) return;
            ++found;
            EXPECT_EQ(goc::core::wage_quote(*it->second), static_cast<int>(m.wage_demand));
            EXPECT_EQ(static_cast<int>(it->second->wage_demand), static_cast<int>(m.wage_demand));
        };
        EXPECT_EQ(d.lieutenants.size(), static_cast<std::size_t>(kLieutenants[g]));
        for (const goc::data::MobileRecord& m : d.lieutenants) {
            EXPECT_EQ(static_cast<int>(m.kind), 31);
            one(m);
        }
        const int lieutenants = found;
        if (d.has_accountant) one(d.accountant);
        if (d.has_lawyer) one(d.lawyer);
        for (const goc::data::MobileRecord& m : d.owners) one(m);
        for (const goc::data::MobileRecord& m : d.hoods) one(m);
        for (const goc::data::GangDetail::CrewHood& c : d.crew_hoods) one(c.record);
        std::printf("  g%zu: %d lieutenants, %d list people in all\n", g, lieutenants, found);
        EXPECT_EQ(lieutenants, kLieutenants[g]);
        EXPECT_EQ(found, kListed[g]);
        total += found;
    }
    EXPECT_EQ(total, 93);
}

// The demand ratchet (0x460300 L131-L135) sits in the reset's `if (+0x74)` block, and
// the reset is not reached at all by a manager posted at a cell (0x4C3AA0 L45). After
// a real rollover the stored demand of Scene1's 44 mobile-list units, four posted
// owners and four commands is still the authored word, though each one's feeling for
// his own gang was pushed as far as it goes first (hostility 255, fear 0: a role
// figure well past the demand). The same push raises the demand of the list people
// the reset does reach. (The copy of the ratchet in run_weekly_person_upkeep raised
// every gang person of rank 26..31.)
GOC_TEST(rev5_ratchet_leaves_the_people_the_reset_does_not_reach) {
    using namespace rev5_reset_test;
    const auto secs = scene1_sections();
    if (!secs) { std::printf("  (skipped: no install)\n"); return; }
    goc::core::World w;
    EXPECT(w.load(*secs));
    w.set_ticks_per_week(1200);
    w.set_opponents_ai(0);
    w.scheduler().set_speed_level(4);
    // Set-up only: the week's AI is kept off the list people, so the
    // reset alone acts on them. Two retail causes move a quote in week 0 otherwise:
    // the week's lieutenant release and promotion (0x6D6DA0 vt+0x158, 0x6D5870; in
    // the recode a team's muster makes an arriving old lieutenant a hood), which
    // takes a class-31 lieutenant's 0x460A20 base from 100 to 50, and task 58's Kill
    // on the gang's own accountant (0x73ED70), whose debrief sets his hostility
    // (violence_cascade's cls 26 host_set).
    w.debug_skip_opening_plan();
    for (std::size_t i = 0; i < w.entities().all().size(); ++i) {
        const int g = w.entities().all()[i].gang;
        if (g >= 0 && g < static_cast<int>(w.gangs().size()) && !w.gangs()[static_cast<std::size_t>(g)].human)
            w.orders().clear(i);
    }
    w.meetings().clear();
    struct Row { std::size_t i; std::uint32_t id; int cls; int authored; bool due; };
    std::vector<Row> rows;
    {
        auto& all = w.entities_mutable().all_mutable();
        std::vector<char> posted(all.size(), 0);
        if (w.grid())
            for (const goc::core::Cell& c : w.grid()->cells())
                if (c.runner_entity > 0 && c.runner_entity <= all.size())
                    posted[c.runner_entity - 1] = 1;
        for (std::size_t i = 0; i < all.size(); ++i) {
            Entity& e = all[i];
            const int s = standing(e);
            if (s < 0) continue;
            const std::size_t g = static_cast<std::size_t>(e.gang);
            e.attitude_hostility[g] = 255;
            e.attitude_fear[g] = 0;
            const int authored = e.wage_demand;
            const int floor = authored > e.paid_wage() ? authored : e.paid_wage();
            // class: 0 a list member the reset reaches, 1 the mobile list, 2 the
            // command's own person, 3 a posted owner
            rows.push_back({i, e.id, (s == 0 && posted[i]) ? 3 : s, authored,
                            goc::core::wage_quote(e) > floor + 20});
        }
    }
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (w.week() == wk && ++guard < 200000) w.advance(0.25);
    EXPECT_EQ(w.week(), 1u);
    int n[4] = {}, kept[4] = {}, due[4] = {}, raised = 0;
    const auto& all = w.entities().all();
    for (const Row& r : rows) {
        EXPECT(r.i < all.size());
        if (r.i >= all.size()) continue;
        const Entity& e = all[r.i];
        EXPECT_EQ(e.id, r.id);
        ++n[r.cls];
        due[r.cls] += r.due ? 1 : 0;
        if (static_cast<int>(e.wage_demand) == r.authored) ++kept[r.cls];
        if (r.cls == 0 && r.due && static_cast<int>(e.wage_demand) > r.authored) ++raised;
    }
    std::printf("  list members %d (%d due a raise, %d raised); mobile list %d (%d due, %d "
                "kept); commands %d (%d due, %d kept); posted owners %d (%d due, %d kept)\n",
                n[0], due[0], raised, n[1], due[1], kept[1], n[2], due[2], kept[2], n[3],
                due[3], kept[3]);
    EXPECT_EQ(n[0], 89);
    EXPECT_EQ(due[0], 81);                  // the push bites on most of them
    EXPECT_EQ(raised, due[0]);              // and every one of those is raised
    EXPECT_EQ(n[1], 44);
    EXPECT_EQ(due[1], 39);
    EXPECT_EQ(kept[1], 44);                 // the mobile list: the authored word
    EXPECT_EQ(n[2], 4);
    EXPECT_EQ(due[2], 4);
    EXPECT_EQ(kept[2], 4);                  // the commands: 0, as authored
    EXPECT_EQ(n[3], 4);
    EXPECT_EQ(due[3], 4);
    EXPECT_EQ(kept[3], 4);                  // the posted owners
}
