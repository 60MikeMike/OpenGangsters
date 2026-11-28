// (2026-11-19): ROSTER-B3, a generated city's roster model (main's
// ruling A1). Retail's 0x654C50 builds four 0x844 commands (0x6CAB20; 0x6CBE10 rolls each
// one's person bytes through 0x460640), and 0x6CC190 (thunk 0x407432, a __thiscall on the
// command) then gives each its roster: the 0x284 v74 on the command's +0xFC with the team
// name (L246-L330, L413-L440), the 0xCC hood v73 with +0xC0 = v74 on v74's +0x1A0
// (L456-L492), and crew - 3 more hoods on the pool +0x13C. The recode had merged the
// command and v74 into one tag-31 boss and ranked the 0xCC hood 28.
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "assets/locations_dat.h"
#include "core/map/city_gen.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "game/world_queries.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;

namespace {

struct G2Fixture {
    bool ok = false;
    goc::data::EconomyTables tables;
    goc::core::AppearanceTables app;
    std::vector<std::string> ver_pool, hor_pool;
    std::optional<goc::data::NamesDat> names;
};

G2Fixture& g2_fixture() {
    static G2Fixture f = [] {
        G2Fixture x;
        std::error_code ec;
        const fs::path root(GOC_GAME_ROOT);
        if (!fs::is_directory(root, ec)) return x;
        auto t = goc::data::EconomyTables::load_from_dir((root / "Data").string());
        if (!t) return x;
        x.tables = std::move(*t);
        if (auto loc = goc::assets::LocationsDat::load(
                (root / "Graphics" / "Map Graphics" / "locations.dat").string())) {
            x.app.cat_base = loc->category_base();
            x.app.table_d = loc->table_d();
            x.app.table_e = loc->table_e();
            for (const auto& bt : loc->build_templates())
                x.app.defs.push_back({bt.variants, bt.base_tile});
            for (const auto& cg : loc->choice_groups())
                x.app.groups.push_back({cg.tiles0, cg.tiles1, cg.tiles2});
        }
        goc::core::load_street_pools((root / "Data").string(), x.ver_pool, x.hor_pool);
        x.names = goc::data::NamesDat::load((root / "Data" / "Names" / "Names.dat").string());
        x.ok = x.names.has_value();
        return x;
    }();
    return f;
}

std::optional<goc::core::CityGenResult> g2_gen(const goc::core::CityGenParams& p) {
    G2Fixture& f = g2_fixture();
    if (!f.ok) return std::nullopt;
    return goc::core::generate_city(p, f.tables, f.app.ok() ? &f.app : nullptr, &*f.names,
                                    f.ver_pool, f.hor_pool, nullptr);
}

bool g2_install(goc::core::World& w, const goc::core::CityGenParams& p) {
    auto r = g2_gen(p);
    if (!r) return false;
    w.set_names(&*g2_fixture().names);
    return w.load_generated(std::move(r->grid), std::move(r->econ), std::move(r->gangs),
                            std::move(r->entities), r->victory);
}

std::string g2_team_of(const goc::data::NamesDat* names, const Entity& e) {
    const std::string fore = goc::core::person_forename(names, e);
    return fore.empty() ? std::string() : fore + (fore.back() == 's' ? "' team" : "'s team");
}

}  // namespace

// The book's one tab on a seed-7 city is the lieutenant v74, and its team line reads his
// team name (0x6CC190 L413-L440: forename + "'s team" / "' team"), not "No name" (the
// empty +352 of the 0xCC hood the recode had ranked 28).
GOC_TEST(g2_seed7_book_tab_reads_the_team_name) {
    goc::core::World w;
    goc::core::CityGenParams p;
    p.seed = 7;
    if (!g2_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    const auto roster = goc::game::gang_roster(w);
    EXPECT_EQ(roster.size(), 1u);
    if (roster.empty()) return;
    const Entity& lt = w.entities().all()[roster[0]];
    std::printf("  tab: id %u tag %d class %d team '%s'\n", lt.id, lt.raw_tag,
                static_cast<int>(lt.type_index), lt.team_name.c_str());
    EXPECT_EQ(static_cast<int>(lt.raw_tag), 28);
    EXPECT_EQ(static_cast<int>(lt.type_index), 31);   // the 0x284's class byte
    EXPECT(!lt.team_name.empty());
    EXPECT_EQ(lt.team_name, g2_team_of(&*g2_fixture().names, lt));
    EXPECT_EQ(static_cast<int>(lt.intelligence), 160);   // L276 (@0x6CC60D)
}

// The 0xCC v73 is a hood (tag / class 29, +0x80 = 112, L472) whose +0xC0 is v74
// (@0x6CCBD1) on v74's +0x1A0 (@0x6CCC06); the other crew - 3 hoods have +0xC0 = 0
// (@0x6CCC98) on the pool +0x13C. A crew of 6 is the command, v74 and four hoods.
GOC_TEST(g2_seed7_first_hood_is_under_the_lieutenant) {
    goc::core::CityGenParams p;
    p.seed = 7;
    auto r = g2_gen(p);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    for (int gi = 0; gi < static_cast<int>(r->gangs.size()); ++gi) {
        int boss = 0, lts = 0, hoods = 0, under = 0;
        std::size_t lt_i = SIZE_MAX;
        for (std::size_t i = 0; i < r->entities.size(); ++i) {
            const Entity& e = r->entities[i];
            if (e.kind != EntityKind::Person || e.gang != gi || e.source_section != 6 + gi)
                continue;
            if (e.raw_tag == 31) ++boss;
            if (e.raw_tag == 28) { ++lts; lt_i = i; }
            if (e.raw_tag == 29) ++hoods;
        }
        EXPECT_EQ(boss, 1);
        EXPECT_EQ(lts, 1);
        EXPECT_EQ(hoods, 4);
        if (lt_i == SIZE_MAX) continue;
        for (const Entity& e : r->entities) {
            if (e.kind != EntityKind::Person || e.gang != gi || e.raw_tag != 29) continue;
            if (e.crew_leader_index1 == 0) continue;
            ++under;
            EXPECT_EQ(e.crew_leader_index1, static_cast<std::uint32_t>(lt_i) + 1);
            EXPECT_EQ(static_cast<int>(e.type_index), 29);
            EXPECT_EQ(static_cast<int>(e.intelligence), 112);
            EXPECT(e.order_ended);   // the hood ctor 0x6F1AC0, +0xB8 |= 2
        }
        EXPECT_EQ(under, 1);
    }
}

// The gang's boss is its 0x844 command (main's ruling A1): tag 31 with the class byte 30
// 0x6CBE10 writes (this[10] = 30), the person bytes 0x460640 rolls (+0x9C = 64 + rand %
// 192, +0x80 = abs(rand) & 0xFF, +0x9A / +0x7E / +0x9D zero) and no skill bytes (the
// command's +172 is its second base's vtable, 0x6CAB20 this[43] = off_781410: the recode's
// default, as on the authored boss); his home is
// the HQ (L230-L236). An AI gang's name is 0x46C010's "<forename initial>. <surname>" of the
// command (+700, from his +2036 / +2050, 0x6CBE10's 0x461A90(15) / 0x461AC0(15)).
GOC_TEST(g2_seed7_boss_is_the_command) {
    goc::core::World w;
    goc::core::CityGenParams p;
    p.seed = 7;
    if (!g2_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::NamesDat* names = &*g2_fixture().names;
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        const std::uint32_t b1 = w.designated_boss_index1(g);
        EXPECT(b1 != 0);
        if (b1 == 0) continue;
        const Entity& b = w.entities().all()[b1 - 1];
        EXPECT_EQ(static_cast<int>(b.raw_tag), 31);
        EXPECT_EQ(static_cast<int>(b.type_index), 30);
        EXPECT(b.team_name.empty());
        // No skill bytes: the recode's default for a person without the HOODREC tail, as
        // the authored boss (stream kind 30) carries (section15.h MobileRecord / Entity).
        const goc::core::Entity none{};
        EXPECT(b.hood_skills() == none.hood_skills());
        EXPECT(b.loyalty >= 64);
        EXPECT_EQ(static_cast<int>(b.age_base), 0);
        EXPECT_EQ(static_cast<int>(b.wage), 0);
        EXPECT_EQ(static_cast<int>(b.wage_demand), 0);
        EXPECT(b.has_home);
        EXPECT_EQ(static_cast<int>(b.home_col), w.gangs()[g].hq_col);
        EXPECT_EQ(static_cast<int>(b.home_row), w.gangs()[g].hq_row);
        goc::core::PersonName n;
        EXPECT(goc::core::person_name_parts(names, b, n));
        std::printf("  g%zu boss id %u '%s %s' int %d loy %d -> gang '%s'\n", g, b.id,
                    n.first.c_str(), n.sur.c_str(), b.intelligence, b.loyalty,
                    w.gangs()[g].name.c_str());
        if (g == 0) continue;   // the human's is the New Game leader's (params.player_name)
        EXPECT_EQ(w.gangs()[g].name, std::string(1, n.first[0]) + ". " + n.sur);
    }
}

// GOCS v80: a "New City #<seed>" save replays generation positionally, so a pre-v80 save
// regenerates the merged roster (CityGenParams::merged_roster_pre_v80) and still loads;
// the v80 generator's store has four more persons and refuses it.
GOC_TEST(g2_v79_generated_city_save_loads) {
    goc::core::CityGenParams p;
    p.seed = 4243;
    p.merged_roster_pre_v80 = true;
    goc::core::World w;
    if (!g2_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const std::string tmp = goctest::temp_fixture("goc_g2_v79_city");
    EXPECT(goc::core::save_world_state(w, "New City #4243", tmp));
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(b, 79));
        std::ofstream(tmp, std::ios::binary | std::ios::trunc)
            .write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, 79u);
    EXPECT(goc::core::regen_merged_roster(gi));
    // The regeneration chain with the file's generator.
    goc::core::CityGenParams p2;
    p2.seed = 4243;
    p2.merged_roster_pre_v80 = goc::core::regen_merged_roster(gi);
    goc::core::World w2;
    EXPECT(g2_install(w2, p2));
    w2.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w2, "New City #4243", tmp));
    EXPECT_EQ(w2.entities().all().size(), w.entities().all().size());
    // The v80 generator's city refuses the v79 image (the entity-count gate).
    goc::core::CityGenParams p3;
    p3.seed = 4243;
    goc::core::World w3;
    EXPECT(g2_install(w3, p3));
    w3.set_ticks_per_week(400);
    EXPECT_EQ(w3.entities().all().size(), w.entities().all().size() + 4);
    EXPECT(!goc::core::load_world_state(w3, "New City #4243", tmp));
    // A v80 save of the v80 city replays the v80 generator.
    EXPECT(goc::core::save_world_state(w3, "New City #4243", tmp));
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT(!goc::core::regen_merged_roster(gi));
    goc::core::World w4;
    EXPECT(g2_install(w4, p3));
    w4.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w4, "New City #4243", tmp));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The hire register 0x6D8D10 that 0x6CC190 runs on v74, v73 and every crew hood (L288 / L483 /
// L531) quotes +0x9A := 0x460A20 (L32, sub_404A16) and pays +0x7E := +0x9A (L34). The command
// takes none (0x460640: +0x7E / +0x9A := 0). Before, a generated roster started on 0 / 0.
GOC_TEST(g2_generated_roster_starts_on_its_quote) {
    goc::core::CityGenParams p;
    p.seed = 7;
    auto r = g2_gen(p);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    int quoted = 0;
    for (const Entity& e : r->entities) {
        if (e.kind != EntityKind::Person || e.gang < 0 || e.source_section < 6 ||
            e.source_section > 9)
            continue;
        if (e.raw_tag == 31) {
            EXPECT_EQ(static_cast<int>(e.wage), 0);
            EXPECT_EQ(static_cast<int>(e.wage_demand), 0);
            continue;
        }
        EXPECT_EQ(static_cast<int>(e.wage_demand), goc::core::wage_quote(e));
        EXPECT_EQ(e.wage, e.wage_demand);
        EXPECT(e.wage > 0);
        ++quoted;
    }
    std::printf("  %d roster men quoted\n", quoted);
    EXPECT_EQ(quoted, static_cast<int>(r->gangs.size()) * 5);   // v74, v73 and 3 hoods
}

// G2B (C20 capture 2): the roster's attitude rolls and the front host's wage. 0x6F1BE0 /
// 0x6F1CD0 end with four {hostility := HOOD base + rand % 256, fear := HOOD fear base + rand %
// 128}; 0x6CC190 then sets v74's and v73's slot dword_9028F0 (Constants 6, 1) to 128 / 128
// (L266-L267 / L465-L466). The host (0x6566A0 L427-L428: 128 / 128 toward his gang) goes through
// the hire register (L441) onto +0x1BC: quote 96, wage == demand, +0x9D 100 (C20: 96 in both
// sessions). Before, every roster man kept 128 / 128 and the host was unpaid.
GOC_TEST(g2b_generated_roster_rolls_attitudes_and_pays_the_host) {
    goc::core::CityGenParams p;
    p.seed = 7;
    auto r = g2_gen(p);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    int rolled = 0, men = 0, hosts = 0;
    for (const Entity& e : r->entities) {
        if (e.kind != EntityKind::Person || e.gang < 0) continue;
        if (e.source_section == 15 && e.raw_tag == 28) {   // the HQ front's host
            ++hosts;
            EXPECT_EQ(static_cast<int>(e.wage_demand), 96);
            EXPECT_EQ(e.wage, e.wage_demand);
            EXPECT_EQ(static_cast<int>(e.age_base), 100);
            continue;
        }
        if (e.source_section < 6 || e.source_section > 9 || e.raw_tag == 31) continue;
        ++men;
        bool any = false;
        for (std::size_t k = 0; k < 4; ++k) {
            EXPECT(e.attitude_fear[k] < 128 || (k == 1 && e.attitude_fear[k] == 128));
            if (e.attitude_hostility[k] != 128 || e.attitude_fear[k] != 128) any = true;
        }
        if (any) ++rolled;
        if (e.raw_tag == 28 || (e.raw_tag == 29 && e.crew_leader_index1 != 0)) {
            EXPECT_EQ(static_cast<int>(e.attitude_hostility[1]), 128);
            EXPECT_EQ(static_cast<int>(e.attitude_fear[1]), 128);
        }
        EXPECT_EQ(static_cast<int>(e.wage_demand), goc::core::wage_quote(e));
    }
    std::printf("  %d roster men, %d rolled, %d hosts\n", men, rolled, hosts);
    EXPECT_EQ(hosts, static_cast<int>(r->gangs.size()));
    EXPECT_EQ(rolled, men);
}

// G2B (W5.4, GOCS v88). (a) 0x6CBE10's named arm: the human command takes the New Game blob's
// gender, ethnic group and name strings (+2036 / +2064 / +2050), +0x3C = +0x3D = +0x70 = 0; the
// name surfaces read the strings. (b) 0x460640's per-gang draws give each command fear +0x1C =
// rand % 128 and +0x20 = 0 (0x6DA1B0); 0x6CC190 makes every roster man's identity known to every
// gang (0x4615A0 x 4). (c) 0x6CC190's first loop: Constants[6] (1) model-0 cars a gang on the
// garage +0x19C, no staged minimum of 2.
GOC_TEST(g2b_v88_blob_identity_command_draws_and_starting_cars) {
    goc::core::CityGenParams p;
    p.seed = 7;
    p.leader.first = "Vito";
    p.leader.nick = "Fingers";
    p.leader.last = "Fresco";
    p.leader.female = false;
    p.leader.ethnic = 2;
    p.player_name = "V. Fresco";
    goc::core::World w;
    if (!g2_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    const auto& all = w.entities().all();
    std::size_t human = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { human = g; break; }
    const std::uint32_t b1 = w.designated_boss_index1(human);
    EXPECT(b1 != 0);
    if (b1 == 0) return;
    const Entity& hc = all[b1 - 1];
    EXPECT_EQ(hc.name_first, std::string("Vito"));
    EXPECT_EQ(hc.name_nick, std::string("Fingers"));
    EXPECT_EQ(hc.name_last, std::string("Fresco"));
    EXPECT_EQ(static_cast<int>(hc.gender), 1);
    EXPECT_EQ(static_cast<int>(hc.ethnic), 2);
    EXPECT_EQ(static_cast<int>(hc.first_name) + hc.second_name + hc.nick_name, 0);
    EXPECT_EQ(goc::core::person_full_name(&*g2_fixture().names, hc), std::string("Vito Fresco"));
    EXPECT_EQ(w.gangs()[human].name, std::string("V. Fresco"));
    std::array<int, 4> cars{};
    for (const Entity& e : all) {
        if (e.kind == EntityKind::Person && e.raw_tag == 31 && e.gang >= 0) {
            for (std::size_t k = 0; k < 4; ++k) {
                EXPECT(e.attitude_fear[k] < 128);
                EXPECT_EQ(static_cast<int>(e.attitude_crime[k]), 0);
            }
        }
        if (e.kind == EntityKind::Person && e.gang >= 0 && e.source_section >= 6 &&
            e.source_section <= 9 && e.raw_tag != 31)
            EXPECT_EQ(static_cast<int>(e.identity_known_mask), 0x0F);
        if (e.kind == EntityKind::Vehicle && e.raw_tag == 13 && e.gang >= 0 && e.gang < 4 &&
            e.id >= 0xFDA00000u && e.id < 0xFDA00100u) {
            ++cars[static_cast<std::size_t>(e.gang)];
            EXPECT_EQ(static_cast<int>(e.type_index), 0);
        }
    }
    for (std::size_t g = 0; g < w.gangs().size(); ++g) {
        std::printf("  g%zu: %d starting cars, garage %d\n", g, cars[g],
                    static_cast<int>(w.gangs()[g].garage_vehicles));
        EXPECT_EQ(cars[g], 1);
        EXPECT_EQ(static_cast<int>(w.gangs()[g].garage_vehicles), 1);
    }
}

// GOCS v88: a pre-v88 "New City" save regenerates the pre-v88 generator (the staged garage of 2
// cars a gang, no command draws) and loads; the v88 generator's store refuses it; a v88 save
// round-trips the human command's strings and replays its blob from the header.
GOC_TEST(g2b_v87_generated_city_save_loads_and_v88_keeps_the_blob) {
    goc::core::CityGenParams p;
    p.seed = 4244;
    p.generator_pre_v88 = true;
    goc::core::World w;
    if (!g2_install(w, p)) { std::printf("  (skipped: no install)\n"); return; }
    w.set_ticks_per_week(400);
    const std::string tmp = goctest::temp_fixture("goc_g2b_v87_city");
    EXPECT(goc::core::save_world_state(w, "New City #4244", tmp));
    const auto restamp = [&](std::uint32_t v) {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(b, v));
        std::ofstream(tmp, std::ios::binary | std::ios::trunc)
            .write(b.data(), static_cast<std::streamsize>(b.size()));
    };
    restamp(87);
    goc::core::SaveGenIdentity gi;
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT_EQ(gi.version, 87u);
    EXPECT(goc::core::regen_pre_v88(gi));
    goc::core::CityGenParams p2;
    p2.seed = 4244;
    p2.generator_pre_v88 = goc::core::regen_pre_v88(gi);
    goc::core::World w2;
    EXPECT(g2_install(w2, p2));
    w2.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w2, "New City #4244", tmp));
    goc::core::CityGenParams p3;
    p3.seed = 4244;
    goc::core::World w3;
    EXPECT(g2_install(w3, p3));
    w3.set_ticks_per_week(400);
    EXPECT(w3.entities().all().size() != w.entities().all().size());
    EXPECT(!goc::core::load_world_state(w3, "New City #4244", tmp));
    // v88: the blob rides the header and the strings the body.
    goc::core::CityGenParams p4;
    p4.seed = 4244;
    p4.leader.first = "Vito";
    p4.leader.nick = "Fingers";
    p4.leader.last = "Fresco";
    p4.leader.ethnic = 2;
    goc::core::World w4;
    EXPECT(g2_install(w4, p4));
    w4.set_ticks_per_week(400);
    EXPECT(goc::core::save_world_state(w4, "New City #4244", tmp));
    EXPECT(goc::core::peek_generation_identity(tmp, &gi));
    EXPECT(!goc::core::regen_pre_v88(gi));
    EXPECT_EQ(gi.leader_first, std::string("Vito"));
    EXPECT_EQ(gi.leader_nick, std::string("Fingers"));
    EXPECT_EQ(gi.leader_last, std::string("Fresco"));
    EXPECT_EQ(gi.leader_ethnic, 2);
    goc::core::CityGenParams p5;
    p5.seed = 4244;
    p5.leader.first = gi.leader_first;
    p5.leader.nick = gi.leader_nick;
    p5.leader.last = gi.leader_last;
    p5.leader.female = gi.leader_female;
    p5.leader.ethnic = gi.leader_ethnic;
    goc::core::World w5;
    EXPECT(g2_install(w5, p5));
    w5.set_ticks_per_week(400);
    EXPECT(goc::core::load_world_state(w5, "New City #4244", tmp));
    bool found = false;
    for (const Entity& e : w5.entities().all())
        if (e.name_last == "Fresco" && e.name_first == "Vito") found = true;
    EXPECT(found);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// G2B (C21 capture): 0x6566A0's vt+0x128(85 / 118 / 113 / 108) on the HQ front is 0x628D20, the
// +0x4C income scale (Cell::biz_size), not the kind. The front keeps its own business (C21: a
// Tenement block, +0x4C 85, netting 377 a week under its class-28 head). The pre-v88 generator
// overwrote the kind with that number.
GOC_TEST(g2b_front_takes_the_scale_and_keeps_its_kind) {
    goc::core::CityGenParams p;
    p.seed = 20260715;
    auto r = g2_gen(p);
    goc::core::CityGenParams p0 = p;
    p0.generator_pre_v88 = true;
    auto r0 = g2_gen(p0);
    if (!r || !r0) { std::printf("  (skipped: no install)\n"); return; }
    int fronts = 0;
    for (std::size_t i = 0; i < r->grid.cells().size(); ++i) {
        const goc::core::Cell& c = r->grid.cells()[i];
        if (c.runner_gang < 0 || c.runner_entity == 0 || c.master_col != 0xFFFF) continue;
        const goc::core::Cell& c0 = r0->grid.cells()[i];
        ++fronts;
        std::printf("  front %u,%u type %d: kind %d scale %d (pre-v88 kind %d scale %d)\n",
                    c.fine_col, c.fine_row, c.type, c.biz_kind, c.biz_size, c0.biz_kind,
                    c0.biz_size);
        EXPECT(c.biz_size == 85 || c.biz_size == 118 || c.biz_size == 113 || c.biz_size == 108);
        if (c.type == 9) EXPECT_EQ(static_cast<int>(c.biz_size), 85);
        EXPECT_EQ(static_cast<int>(c0.biz_kind), static_cast<int>(c.biz_size));
        EXPECT(c.biz_kind != c0.biz_kind || c.biz_kind == c.biz_size);
    }
    EXPECT_EQ(fronts, static_cast<int>(r->gangs.size()));
}
