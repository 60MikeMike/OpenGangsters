// (2026-11-18): sim leftovers outside the AI planner.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "core/map/city_gen.h"
#include "core/rng/rng.h"
#include "core/sim/name_roll.h"
#include "core/sim/person_identity.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/names/names_dat.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;

namespace {

const goc::data::NamesDat* s35_names() {
    static std::optional<goc::data::NamesDat> n = [] {
        std::error_code ec;
        const fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / "Names" / "Names.dat";
        if (!fs::is_regular_file(p, ec)) return std::optional<goc::data::NamesDat>{};
        return goc::data::NamesDat::load(p.string());
    }();
    return n ? &*n : nullptr;
}

std::optional<goc::core::CityGenResult> s35_gen(std::uint32_t seed) {
    static std::optional<goc::data::EconomyTables> tables = [] {
        std::error_code ec;
        const fs::path d = fs::path(GOC_GAME_ROOT) / "Data";
        if (!fs::is_directory(d, ec)) return std::optional<goc::data::EconomyTables>{};
        return goc::data::EconomyTables::load_from_dir(d.string());
    }();
    if (!tables || !s35_names()) return std::nullopt;
    goc::core::CityGenParams p;
    p.seed = seed;
    p.width = 40;
    p.height = 32;
    std::vector<std::string> ver, hor;
    goc::core::load_street_pools((fs::path(GOC_GAME_ROOT) / "Data").string(), ver, hor);
    return goc::core::generate_city(p, *tables, nullptr, s35_names(), ver, hor, nullptr);
}

}  // namespace

// GEN-NAMES (.6): 0x58DD20 walks from the rolled pair to the next unmarked one
// (forename first, wrapping into the next surname), marks it, and clears the group's grid
// once it has stepped past count * surnames pairs. Group 14 (the predefined hoods' pool)
// has 2 male forenames and 2 surnames: four rolls hand out the four pairs, the fifth clears
// the grid and starts again.
GOC_TEST(s35_gen_names_roll_walks_the_used_pair_grid) {
    const goc::data::NamesDat* names = s35_names();
    if (!names) { std::printf("  (skipped: no install)\n"); return; }
    EXPECT(names->groups().size() > 14);
    if (names->groups().size() <= 14) return;
    const auto& g14 = names->groups()[14];
    std::printf("  group 14: %zu male, %zu surnames\n", g14.male.size(), g14.surname.size());
    EXPECT_EQ(g14.male.size() * g14.surname.size(), static_cast<std::size_t>(4));
    goc::core::NameRoller roller(names);
    goc::core::Msvc1998Rng rng(12345u);
    std::set<std::pair<int, int>> seen;
    for (int i = 0; i < 4; ++i) {
        std::uint8_t f = 0, s = 0;
        EXPECT(roller.roll(14, false, rng, f, s));
        seen.insert({f, s});
    }
    EXPECT_EQ(seen.size(), static_cast<std::size_t>(4));   // every pair once
    // The fifth: the grid is full, the walk clears it and marks one pair.
    std::uint8_t f = 0, s = 0;
    EXPECT(roller.roll(14, false, rng, f, s));
    // After the clear only that pair is marked: three more rolls hand out the other three.
    std::set<std::pair<int, int>> again{{f, s}};
    for (int i = 0; i < 3; ++i) {
        std::uint8_t a = 0, b = 0;
        EXPECT(roller.roll(14, false, rng, a, b));
        again.insert({a, b});
    }
    EXPECT_EQ(again.size(), static_cast<std::size_t>(4));
    // The female grid is its own: group 14 rolls no female pair when it has no female pool.
    std::uint8_t ff = 0, fs2 = 0;
    EXPECT_EQ(roller.roll(14, true, rng, ff, fs2), !g14.female.empty());
}

// GEN-NAMES: a generated city's gang rosters carry rolled identity bytes (Mobile_init2's
// ethnic table never gives 14; 0x460640's names and nickname; the boss and the first
// lieutenant made male and rolled again, 0x6CC190 L269-L271 / L466-L468), no two men of a
// group and gender share a pair while the grid has room, and the gang's name is the boss's
// team name from his forename (0x6CC190 L428-L452). Before, every roster man had no bytes
// and read the id-keyed Names.dat pick.
GOC_TEST(s35_gen_names_generated_roster_rolls_identity_bytes) {
    auto r = s35_gen(7);
    if (!r) { std::printf("  (skipped: no install)\n"); return; }
    const goc::data::NamesDat* names = s35_names();
    int roster = 0, rolled = 0, female = 0;
    std::set<std::tuple<int, int, int, int>> pairs;
    int dup = 0;
    for (const Entity& e : r->entities) {
        if (e.kind != EntityKind::Person || e.gang < 0 || e.source_section < 6 ||
            e.source_section > 9)
            continue;
        ++roster;
        if (e.ethnic != 0 || e.first_name != 0 || e.second_name != 0) ++rolled;
        EXPECT(e.ethnic < 14);
        EXPECT(e.gender == 1 || e.gender == 2);
        EXPECT(e.nick_name < names->nicknames().size());
        if (e.gender == 2) ++female;
        // G2 re-pin (main's approval): v74 (rank 28) and v73 (the crew-led hood) are made male
        // (0x6CC190 L269-L271 / L466-L468); the command is not (0x6CBE10 -> 0x460640 only).
        if (e.raw_tag == 28 || (e.raw_tag == 29 && e.crew_leader_index1 != 0))
            EXPECT_EQ(static_cast<int>(e.gender), 1);
        if (!pairs.insert({e.ethnic, e.gender, e.first_name, e.second_name}).second) ++dup;
    }
    std::printf("  roster %d, rolled %d, female %d, shared pairs %d\n", roster, rolled, female,
                dup);
    EXPECT(roster > 0);
    EXPECT(rolled >= roster - 1);   // ethnic 0 with pair (0, 0) is a legal roll
    EXPECT_EQ(dup, 0);
    for (std::size_t gi = 1; gi < r->gangs.size(); ++gi) {
        const Entity* boss = nullptr;
        for (const Entity& e : r->entities)
            if (e.raw_tag == 31 && e.gang == static_cast<int>(gi)) { boss = &e; break; }
        EXPECT(boss != nullptr);
        if (!boss) continue;
        // G2 re-pin (main's approval): the gang's name is 0x46C010's "F. Surname" of the tag-31
        // command (0x6CC190 -> sub_402D8D); the team name is v74's (rank 28, L413-L440), the
        // command has none.
        goc::core::PersonName pn;
        EXPECT(goc::core::person_name_parts(names, *boss, pn));
        EXPECT_EQ(r->gangs[gi].name, std::string(1, pn.first[0]) + ". " + pn.sur);
        EXPECT(boss->team_name.empty());
        const Entity* v74 = nullptr;
        for (const Entity& e : r->entities)
            if (e.raw_tag == 28 && e.gang == static_cast<int>(gi) &&
                e.source_section == 6 + static_cast<int>(gi)) { v74 = &e; break; }
        EXPECT(v74 != nullptr);
        if (!v74) continue;
        const std::string fore = goc::core::person_forename(names, *v74);
        EXPECT_EQ(v74->team_name, fore + (fore.back() == 's' ? "' team" : "'s team"));
        std::printf("  g%zu boss '%s' -> '%s'\n", gi,
                    goc::core::person_full_name(names, *boss).c_str(),
                    r->gangs[gi].name.c_str());
    }
}

// ---- (.3, S35.1): the walk-in case ----------------------------------

namespace {

std::optional<goc::core::World> s35_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

auto& s35_people(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

}  // namespace

// 0x5DF4C0 L123-L135 runs ahead of its phase switch on every call: a hunter standing in the
// man's own cell, a building, sets the goal's phase 4 at once (C15: g2's hunter 19296
// started in his accountant's HQ cell; the goal went to phase 4 on its first call and the
// executor ran to its end). An accountant in his HQ is none of the walk-in cases, so before,
// the recode put this hunter in the search: he walked out of the HQ and went bar to bar.
GOC_TEST(s35_sim10b_hunter_in_the_mans_cell_walks_in_at_once) {
    auto w = s35_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());   // the order system's world is set
    auto& all = s35_people(*w);
    // g1's accountant, indoors (Scene1 keeps him in his HQ).
    std::size_t acc = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.on_map() && e.gang == 1 &&
            e.raw_tag == 26 && !w->movement().walkable(e.fine_col, e.fine_row)) {
            acc = i;
            break;
        }
    }
    EXPECT(acc < all.size());
    if (acc >= all.size()) return;
    // An armed g0 hood set down in that same cell.
    std::size_t hunter = all.size();
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang != 0 ||
            e.raw_tag != 29)
            continue;
        w->orders().clear(i);
        w->movement().cancel_goto(i);
        e.fine_col = all[acc].fine_col;
        e.fine_row = all[acc].fine_row;
        e.sub_x = e.sub_y = 48;
        e.weapon = 9;
        e.firearms = 255;
        hunter = i;
        break;
    }
    EXPECT(hunter < all.size());
    if (hunter >= all.size()) return;
    for (Entity& e : all) e.seen_cooldown = {};
    goc::core::Order o{};
    o.kind = goc::core::OrderKind::KillPerson;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_index1 = static_cast<std::uint32_t>(acc + 1);
    o.target_id = all[acc].id;
    w->orders().set_order(hunter, o);
    bool searched = false, over = false;
    for (int t = 0; t < 40 && !over; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const auto* q = w->orders().queue(hunter);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (!cur || cur->kind != goc::core::OrderKind::KillPerson) {
            over = true;
            break;
        }
        if (cur->phase() == goc::core::kOrderPhaseKillSearch) searched = true;
    }
    const Entity& h = w->entities().all()[hunter];
    std::printf("  hunter %zu at (%d,%d), accountant %zu alive %d; searched %d, over %d\n",
                hunter, h.fine_col, h.fine_row, acc,
                static_cast<int>(w->entities().all()[acc].alive), static_cast<int>(searched),
                static_cast<int>(over));
    EXPECT(!searched);
    EXPECT(over);   // the entry resolved: the Kill ran to its end
}

// ---- (.4, S35.3): the retired hire pool's save fields --------------

// The rolled pool is gone, its GOCS fields are not (no bump): every pool site writes a count
// and that many records, 0 in play. A pre-S35 save carries real records at the v2 tail and
// the parallel tails (tags, v34 pair, v35 attitudes, v37 identity, v38 skills, v62
// hood index, v75 nickname); the loader reads and drops them, and the rest of the state is
// intact: the loaded world saves byte for byte as the same world with no pool records.
GOC_TEST(s35_sim22_a_pre_s35_saves_pool_records_are_read_and_dropped) {
    auto w = s35_scene1();
    if (!w) { std::printf("  (skipped: no install)\n"); return; }
    const std::string with = goctest::temp_fixture("goc_s35_pool_legacy");
    const std::string none = goctest::temp_fixture("goc_s35_pool_none");
    const std::string again = goctest::temp_fixture("goc_s35_pool_again");
    const auto bytes = [](const std::string& p) {
        std::ifstream f(p, std::ios::binary);
        return std::vector<char>{std::istreambuf_iterator<char>(f),
                                 std::istreambuf_iterator<char>()};
    };
    w->debug_set_legacy_hire_pool(3);
    EXPECT(goc::core::save_world_state(*w, "Scene1", with));
    w->debug_set_legacy_hire_pool(0);
    EXPECT(goc::core::save_world_state(*w, "Scene1", none));
    const std::vector<char> bw = bytes(with), bn = bytes(none);
    std::printf("  image with 3 pool records %zu bytes, with none %zu\n", bw.size(), bn.size());
    EXPECT(bw.size() > bn.size());   // the records are in the image
    auto w2 = s35_scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", with));
    EXPECT_EQ(w2->debug_legacy_hire_pool(), 0u);   // dropped: a re-save writes none
    EXPECT_EQ(w2->entities().all().size(), w->entities().all().size());
    EXPECT(goc::core::save_world_state(*w2, "Scene1", again));
    EXPECT(bytes(again) == bn);
    // The same image restamped as a v61 save (before the v62 hood-index rung): its pool
    // records still load and drop.
    {
        std::vector<char> b61 = bw;
        EXPECT(goctest::downgrade_gocs_image(b61, 61));
        std::ofstream(with, std::ios::binary | std::ios::trunc)
            .write(b61.data(), static_cast<std::streamsize>(b61.size()));
        auto w3 = s35_scene1();
        EXPECT(w3.has_value());
        if (w3) {
            EXPECT(goc::core::load_world_state(*w3, "Scene1", with));
            EXPECT_EQ(w3->debug_legacy_hire_pool(), 0u);
            EXPECT_EQ(w3->entities().all().size(), w->entities().all().size());
        }
    }
    std::error_code ec;
    fs::remove(with, ec);
    fs::remove(none, ec);
    fs::remove(again, ec);
}
