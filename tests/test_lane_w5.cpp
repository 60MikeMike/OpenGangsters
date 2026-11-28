// (wave 37): the gang page's tabs (CLASS30-READERS group D), the Clipboard's
// rival-boss list, the Set Up hover's predicate and the generated city's command.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "core/sim/command_tabs.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "game/ui/book/clipboard_panel.h"
#include "game/ui/book/setup_picker.h"
#include "rev3_rig.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::unique_ptr<World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto w = std::make_unique<World>();
    if (!w->load(secs)) return nullptr;
    return w;
}

std::size_t human_of(const World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

std::vector<Entity>& store(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A live pool hood of gang g (tag 29, no crew head); SIZE_MAX if none.
std::size_t pool_hood(const World& w, std::size_t g) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(g) && all[i].raw_tag == 29 &&
            all[i].crew_leader_index1 == 0)
            return i;
    return SIZE_MAX;
}

}  // namespace

// ---- item 1: the gang page's tabs (0x5FF5E0, 0x682980, 0x680980) ----------------

// 0x5FF5E0 @0x5FF644-@0x5FF66F fills the tabs from the command's +0xFC list: Scene1's human has
// three 0x284 records there and the boss (class 30) is none of them.
GOC_TEST(w5_page_tabs_are_the_commands_list_without_the_boss) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = human_of(*w);
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, static_cast<int>(h));
    EXPECT_EQ(tabs.size(), static_cast<std::size_t>(3));
    const std::uint32_t boss1 = w->designated_boss_index1(h);
    EXPECT(boss1 != 0);
    for (const std::size_t t : tabs) {
        EXPECT(t + 1 != boss1);
        EXPECT_EQ(static_cast<int>(w->entities().all()[t].raw_tag), 28);
    }
    EXPECT(!goc::core::is_command_tab(*w, static_cast<int>(h), boss1 - 1));
}

// The team assignment's leader is the selected tab (0x67ED30): a hood dropped on the
// boss is refused; on a tab he joins. Red before W5: the boss (raw_tag 31) led.
GOC_TEST(w5_a_hood_cannot_join_the_bosss_team) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = human_of(*w);
    const std::uint32_t boss1 = w->designated_boss_index1(h);
    const std::size_t hood = pool_hood(*w, h);
    EXPECT(boss1 != 0 && hood != SIZE_MAX);
    if (boss1 == 0 || hood == SIZE_MAX) return;
    EXPECT_EQ(w->assign_to_team(hood, boss1 - 1), World::kTeamRefused);
    EXPECT_EQ(w->entities().all()[hood].crew_leader_index1, 0u);
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, static_cast<int>(h));
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    EXPECT_EQ(w->assign_to_team(hood, tabs[0]), 0);
    EXPECT_EQ(w->entities().all()[hood].crew_leader_index1,
              static_cast<std::uint32_t>(tabs[0]) + 1);
}

// 0x680980 @0x680996 / @0x680B79: the Team hire goes to the selected tab's 0x284 (0x48DE90). With
// the boss as the leader the hire is refused and the man stays listed. Red before W5.
GOC_TEST(w5_the_team_hire_takes_no_boss_leader) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = human_of(*w);
    const std::uint32_t boss1 = w->designated_boss_index1(h);
    const std::size_t man = w->debug_mint_free_person(29);
    EXPECT(boss1 != 0 && man != SIZE_MAX);
    if (boss1 == 0 || man == SIZE_MAX) return;
    w->debug_list_recruit(h, static_cast<std::uint32_t>(man) + 1);
    EXPECT(!w->hire_listed(man, World::ListedHire::Team, boss1 - 1));
    EXPECT(w->entities().all()[man].gang != static_cast<int>(h));
    const std::vector<std::size_t> tabs = goc::core::command_tabs(*w, static_cast<int>(h));
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    EXPECT(w->hire_listed(man, World::ListedHire::Team, tabs[0]));
    EXPECT_EQ(w->entities().all()[man].crew_leader_index1,
              static_cast<std::uint32_t>(tabs[0]) + 1);
}

// SimCommands::hire_as_member (net cmd 15, 0x6808C0 / 0x680980) gates on the same
// selected tab: the boss is refused before the register is reached. Red before W5.
GOC_TEST(w5_hire_as_member_refuses_the_boss) {
    rev3::BookRig rig{"w5_hire_member"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    World& w = rig.world;
    const int h = rig.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    const std::uint32_t boss1 = w.designated_boss_index1(static_cast<std::size_t>(h));
    const std::size_t man = w.debug_mint_free_person(29);
    EXPECT(boss1 != 0 && man != SIZE_MAX);
    if (boss1 == 0 || man == SIZE_MAX) return;
    w.debug_list_recruit(static_cast<std::size_t>(h), static_cast<std::uint32_t>(man) + 1);
    EXPECT(!rig.cmd.hire_as_member({static_cast<std::int32_t>(man), boss1 - 1}).ok);
    EXPECT(w.entities().all()[man].gang != h);
    const std::vector<std::size_t> tabs = goc::core::command_tabs(w, h);
    EXPECT(!tabs.empty());
    if (tabs.empty()) return;
    EXPECT(rig.cmd.hire_as_member({static_cast<std::int32_t>(man),
                                   static_cast<std::uint32_t>(tabs[0])}).ok);
    EXPECT_EQ(w.entities().all()[man].gang, h);
}

// 0x682980 @0x682985: the Assault's Fists / Intelligence are the tabs' best. A boss with
// Fists 200 does not count: one blow takes 10 off (the tabs' Fists) and adds
// (4 * 10 - 32) / 32 + 8 = 8. Red before W5 (the boss's 200 was read).
GOC_TEST(w5_the_assault_reads_the_page_tabs_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w != nullptr);
    if (!w) return;
    const std::size_t h = human_of(*w);
    std::size_t rival = SIZE_MAX;
    for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
        if (g != h && w->gangs()[g].active) { rival = g; break; }
    const std::uint32_t boss1 = w->designated_boss_index1(h);
    EXPECT(rival != SIZE_MAX && boss1 != 0);
    if (rival == SIZE_MAX || boss1 == 0) return;
    auto& all = store(*w);
    std::uint32_t captor1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(h)) continue;
        e.intimidation = 10;
        e.skills_aux[1] = 10;
        e.intelligence = 32;
        if (!captor1 && i + 1 != boss1) captor1 = static_cast<std::uint32_t>(i) + 1;
    }
    all[boss1 - 1].skills_aux[1] = 200;
    all[boss1 - 1].intelligence = 0;
    std::uint32_t captive1 = 0;
    for (std::size_t i = 0; i < all.size() && !captive1; ++i) {
        Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(rival) &&
            e.raw_tag == 29) {
            e.arrested = true;
            e.loyalty = 250;
            captive1 = static_cast<std::uint32_t>(i) + 1;
        }
    }
    EXPECT(captor1 != 0 && captive1 != 0);
    if (!captor1 || !captive1) return;
    goc::core::Abduction ab;
    ab.captor_index1 = captor1;
    ab.captive_index1 = captive1;
    w->orders().abductions_mutable().push_back(ab);
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerAssault, h));
    EXPECT_EQ(static_cast<int>(all[captive1 - 1].loyalty), 240);
    EXPECT_EQ(w->orders().abductions()[0].progress, 8);
}

// ---- item 2: the Clipboard's list 11 (0x4FE990 -> 0x501C80) -----------------

// 0x501C80 puts each rival gang's command on list 11 when he is known and not dead
// (+0x24 & 0x38000000 != 0x10000000): a burning boss (state 4) stays on it, and the
// list holds the bosses alone. Red before W5: the burning boss (alive false) fell off.
GOC_TEST(w5_clipboard_list_11_is_the_known_rival_commands) {
    rev3::BookRig rig{"w5_clip11"};
    if (!rig.load()) { std::puts("  SKIP: no scene"); return; }
    namespace bk = goc::game::ui::book;
    World& w = rig.world;
    const int h = rig.human();
    EXPECT(h >= 0);
    if (h < 0) return;
    auto& all = store(w);
    std::vector<std::uint32_t> bosses;
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g) {
        if (static_cast<int>(g) == h) continue;
        const std::uint32_t b1 = w.designated_boss_index1(g);
        if (b1 == 0) continue;
        all[b1 - 1].identity_known_mask |= static_cast<std::uint8_t>(1u << h);
        bosses.push_back(b1);
    }
    EXPECT(bosses.size() >= 2);
    if (bosses.size() < 2) return;
    // Every row is a rival command.
    const auto rows_of = [&] {
        std::vector<std::size_t> ents;
        for (const auto& r : bk::clipboard_people(rig.bx(), 11)) ents.push_back(r.ent);
        return ents;
    };
    std::vector<std::size_t> rows = rows_of();
    EXPECT_EQ(rows.size(), bosses.size());
    for (const std::size_t e : rows)
        EXPECT(std::find(bosses.begin(), bosses.end(), static_cast<std::uint32_t>(e) + 1) !=
               bosses.end());
    // A burning boss (life state 4) is listed; a dead one is not.
    Entity& burner = all[bosses[0] - 1];
    burner.alive = false;
    burner.burning = true;
    rows = rows_of();
    EXPECT_EQ(rows.size(), bosses.size());
    burner.burning = false;
    rows = rows_of();
    EXPECT_EQ(rows.size(), bosses.size() - 1);
    // An unknown boss is not listed.
    all[bosses[1] - 1].identity_known_mask &= static_cast<std::uint8_t>(~(1u << h));
    EXPECT_EQ(rows_of().size(), bosses.size() - 2);
}

// ---- item 3: the Set Up hover's predicate (0x756790 -> 0x401CC1) ------------

// 0x756790 tests the panel's +0x2E08, the staged row's mask: an illegal row (mode 2,
// size 1) lights a block centre in the mask whose land value is outside the type's
// LVMin..LVMax, which the card's setup_site_ok refuses. Red before W5 (the hover used
// setup_site_ok).
GOC_TEST(w5_setup_hover_tests_the_rows_mask_alone) {
    rev3::BookRig rig{"w5_hover"};
    if (!rig.load() || !rig.world.grid() || !rig.world.econ_state()) {
        std::puts("  SKIP: no scene");
        return;
    }
    namespace bk = goc::game::ui::book;
    const auto& g = *rig.world.grid();
    const int h = rig.human();
    const auto& recs = rig.world.econ_state()->illegal_records;
    // Block (2, 3)'s centre cell (12, 17).
    const int c = 12, r = 17;
    const goc::core::Cell* cell =
        g.at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    EXPECT(cell != nullptr);
    if (!cell) return;
    int kind = -1;
    for (std::size_t k = 0; k < recs.size() && kind < 0; ++k)
        if (cell->land_value < recs[k].lv_min || cell->land_value > recs[k].lv_max)
            kind = static_cast<int>(k);
    EXPECT(kind >= 0);
    if (kind < 0) return;
    bk::SetupPicker p;
    p.kind = kind;
    p.mode = 2;
    p.size = 1;
    p.sites.ill.reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
    p.sites.s1.reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
    p.sites.ill.set(c, r);
    EXPECT(!bk::setup_site_ok(rig.world, p, c, r, h));   // the card's land-value CHOICE
    const bk::SetupHover hv = bk::setup_hover(rig.world, p, h, 20 * c + 5, 20 * r + 5);
    EXPECT(hv.on);
    EXPECT_EQ(hv.x0, 20 * c);
    EXPECT_EQ(hv.y0, 20 * r);
    // The size-1 mask is not the one tested for a mode-2 row (0x5AAE30(0) last).
    p.sites.ill.reset(static_cast<int>(g.fine_width()), static_cast<int>(g.fine_height()));
    p.sites.s1.set(c, r);
    EXPECT(!bk::setup_hover(rig.world, p, h, 20 * c + 5, 20 * r + 5).on);
}
