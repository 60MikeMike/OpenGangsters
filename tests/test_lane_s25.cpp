// (2026-11-14): the +0x27C port on lane/s13, continued (onward).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

std::optional<goc::data::CrimeTable> s25_crimes() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

std::optional<World> s25_scene1(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::size_t s25_by_id(const World& w, std::uint32_t id) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].id == id) return i;
    return SIZE_MAX;
}

std::vector<std::uint32_t> s25_listed_ids(const World& w, std::size_t g) {
    std::vector<std::uint32_t> ids;
    for (const std::uint32_t i1 : w.recruit_list(g)) ids.push_back(w.entities().all()[i1 - 1].id);
    std::sort(ids.begin(), ids.end());
    return ids;
}

// One Recruit order at (c, r) for the recruiter `rid`, run until it ends.
bool s25_sweep(World& w, std::size_t rec, int c, int r) {
    Order o;
    o.kind = OrderKind::Recruit;
    o.dest_col = static_cast<std::uint16_t>(c);
    o.dest_row = static_cast<std::uint16_t>(r);
    w.orders().clear(rec);
    w.orders().assign(rec, o);
    for (int t = 0; t < 6000 && w.orders().queue(rec)->has_current(); ++t) w.debug_run_ticks(1);
    return !w.orders().queue(rec)->has_current();
}

}  // namespace

// S25: 0x4CF0A0 ph3 sweeps the occupant chain of the building at the
// order's cell (0x402851, chain +0x20 / +0x14), not the cells around it. In C11 g2's
// lieutenant 31/16230 swept (121,107) and listed its two L6 hoods 18741 / 18740; the L5
// hood 18680 on the kind-36 business next door, (121,106), was listed by nobody. The recode
// swept the 3 x 3 cells and listed him too.
GOC_TEST(s25_recruit_sweep_takes_the_buildings_men_only) {
    auto ct = s25_crimes();
    auto w = s25_scene1(ct ? &*ct : nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t rec = s25_by_id(*w, 16230);
    const std::size_t l5 = s25_by_id(*w, 18680);
    EXPECT(rec != SIZE_MAX && l5 != SIZE_MAX);
    if (rec == SIZE_MAX || l5 == SIZE_MAX) return;
    EXPECT_EQ(w->entities().all()[rec].gang, 2);
    EXPECT_EQ(static_cast<int>(w->entities().all()[l5].fine_col), 121);
    EXPECT_EQ(static_cast<int>(w->entities().all()[l5].fine_row), 106);
    EXPECT(s25_sweep(*w, rec, 121, 107));
    const auto ids = s25_listed_ids(*w, 2);
    for (const std::uint32_t id : ids) std::printf("  g2 listed %u\n", id);
    EXPECT(std::find(ids.begin(), ids.end(), 18680u) == ids.end());
    EXPECT(ids == (std::vector<std::uint32_t>{18740u, 18741u}));
}

// S25: the ph3 refusals (0x4CF0A0 L596-L614). A tag-29 man whose top skill (vt+0x110,
// 0x6F9620) exceeds (Constants[135] 40 + the recruiter's Intelligence) / 4 is refused; so
// is a man whose own hostility byte toward the recruiter's gang (0x5A2AB0, +0x18 + g)
// exceeds Intelligence / 2 + 128, and one whose mean (vt+0x10C) or top passes
// 0x6D8B80(gang) + 36 / + 45. Three free hoods stand in (121,107)'s building beside its
// two L6 men: one each over the first two lines, one under every line.
GOC_TEST(s25_recruit_sweep_refusals_0x4CF0A0) {
    auto ct = s25_crimes();
    auto w = s25_scene1(ct ? &*ct : nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::size_t rec = s25_by_id(*w, 16230);
    EXPECT(rec != SIZE_MAX);
    if (rec == SIZE_MAX) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    const int intel = ents.all()[rec].intelligence;
    const int line = (40 + intel) / 4;
    const int under = std::min(line, goc::core::gang_list_strength_of(ents.all(), 2) + 45);
    std::printf("  recruiter Intelligence %d: a hood's top must stay <= %d (%d)\n", intel, line,
                under);
    // The two L6 men leave the building, so the sweep's five are ours.
    for (const std::uint32_t id : {18740u, 18741u}) {
        const std::size_t i = s25_by_id(*w, id);
        if (i != SIZE_MAX) ents.all_mutable()[i].fine_row = 105;
    }
    const auto add = [&](std::uint32_t id, int top, std::uint8_t host) {
        Entity e;
        e.id = id;
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.source_section = 0xFE;
        e.gang = -1;
        e.fine_col = 121;
        e.fine_row = 107;
        e.intelligence = 40;
        e.stealth = e.intimidation = e.firearms = e.business = e.organisation =
            static_cast<std::uint8_t>(top);
        e.skills_aux = {0, 0, 0, 0, 0};
        e.attitude_hostility[2] = host;
        ents.add(e);
    };
    add(0xFA250001u, under, 100);        // under every line: listed
    add(0xFA250002u, line + 1, 100);    // top over (40 + I) / 4: refused
    EXPECT(intel / 2 + 129 <= 255);   // a byte can pass the line
    add(0xFA250003u, under, static_cast<std::uint8_t>(std::min(255, intel / 2 + 129)));   // refused
    EXPECT(s25_sweep(*w, rec, 121, 107));
    const auto ids = s25_listed_ids(*w, 2);
    EXPECT(ids == (std::vector<std::uint32_t>{0xFA250001u}));
}

// S25: task 30's site test 0x675F50 takes a type-8 Employment Exchange cell (0x6FD860 sub-kind
// 2) only when 0x408AEE (0x5C4610 case 8 -> 0x5C4A60) maps it to itself: the least x, then y,
// of the block's inner cells of the sub-kind that pass the door test 0x60A510. C11 reads
// Scene1's Exchange anchor at (111,107), the cell its five L6 hoods stand on; the recode took
// the block's first cell, (111,106).
GOC_TEST(s25_task30_exchange_anchor_0x5C4A60) {
    auto ct = s25_crimes();
    auto w = s25_scene1(ct ? &*ct : nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->debug_run_ticks(1);   // the door test reads through the bound grids
    std::vector<std::pair<int, int>> sites;
    for (const auto& c : w->grid()->cells())
        if (c.type == 8 && c.civic_kind == 2 && w->debug_ai_recruit_site(c))
            sites.emplace_back(c.fine_col, c.fine_row);
    for (const auto& s : sites) std::printf("  Exchange site (%d,%d)\n", s.first, s.second);
    EXPECT(std::find(sites.begin(), sites.end(), std::make_pair(111, 107)) != sites.end());
    EXPECT(std::find(sites.begin(), sites.end(), std::make_pair(111, 106)) == sites.end());
}

// S25 ('s +0x9D): the hire register 0x6D8D10 sets the man's +0x9D to 100 (L33,
// @0x6D8D8B); the weekly reset 0x460300 adds one up to 255 (@0x4603FC..0x460408) and the
// ctors 0x460120 / 0x460640 zero it. The prisoner ctor 0x4A6C60 draws +0x9D >> 3 men and
// >> 4 buildings, so a man hired this week tells 12 and 6. The recode counted a hire from 0.
GOC_TEST(s25_hire_register_sets_service_100) {
    auto ct = s25_crimes();
    auto w = s25_scene1(ct ? &*ct : nullptr);
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    const auto& gd = w->gangs()[1];
    Entity fa;
    fa.id = 0xFA250100u;
    fa.kind = EntityKind::Person;
    fa.raw_tag = 29;
    fa.source_section = 0xFE;
    fa.gang = -1;
    fa.fine_col = static_cast<std::uint16_t>(gd.hq_col + 1);
    fa.fine_row = static_cast<std::uint16_t>(gd.hq_row + 1);
    fa.intelligence = 50;
    ents.add(fa);
    const std::size_t man = ents.all().size() - 1;
    EXPECT_EQ(ents.all()[man].age_weeks(w->week()), 0);
    w->debug_list_recruit(1, static_cast<std::uint32_t>(man) + 1);
    w->debug_set_gang_budget(1, 50000);
    w->debug_set_gang_failed_kinds(1, 1u << 12);
    w->debug_run_ai_recruit(1);
    EXPECT_EQ(ents.all()[man].gang, 1);
    EXPECT_EQ(ents.all()[man].age_weeks(w->week()), 100);
    // One reset later: 101 (0x460300 L97-L99's ++; R10, main's approval: the byte is live).
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(ents.all()[man].age_weeks(w->week()), 101);
}
