// Scene1's team names and the person names under them.
// Retail: capture C13 (.1) read gang 0's team list as 2610 / 16157 / 16158 with
// +352 "Li Jian's team" / "Elijah's team" / "Norbert's team"; 0x499F80 / 0x495A00 build the
// default "<forename>'s team" from 0x58DEC0(+0x3C, ethnic, 1, gender).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "game/ui/book/gang_page.h"
#include "rev3_rig.h"

namespace book = goc::game::ui::book;
using goc::core::EntityKind;
using rev3::BookRig;

namespace {

constexpr const char* kSkipT1 = "  (no install - skip)\n";

std::size_t index_of_id(const BookRig& r, std::uint32_t id) {
    const auto& all = r.world.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].id == id) return i;
    return SIZE_MAX;
}

struct Lt {
    std::uint32_t id;
    const char* team;
};
constexpr Lt kScene1Lts[] = {
    {2610, "Li Jian's team"}, {16157, "Elijah's team"}, {16158, "Norbert's team"}};

}  // namespace

// The book's rows are the gang's own lists: no section-15 record (city mobile list,
// 0x450F80 cases 28 / 31), and the three lieutenants C13 read are on it.
GOC_TEST(t1_scene1_roster_is_the_gang_lists) {
    BookRig r("t1rost");
    if (!r.load()) {
        std::printf(kSkipT1);
        return;
    }
    const auto& all = r.world.entities().all();
    for (std::size_t ri : r.st.roster)
        EXPECT(!(all[ri].source_section == 15 && all[ri].raw_tag == 28));
    for (const Lt& lt : kScene1Lts) {
        const std::size_t i = index_of_id(r, lt.id);
        EXPECT(i != SIZE_MAX);
        EXPECT(std::find(r.st.roster.begin(), r.st.roster.end(), i) != r.st.roster.end());
    }
}

// A fresh Scene1's card banners for the three lieutenants: their authored +352 (0x687170).
GOC_TEST(t1_scene1_card_banners_are_the_authored_team_names) {
    BookRig r("t1ban");
    if (!r.load()) {
        std::printf(kSkipT1);
        return;
    }
    r.st.left_mode = goc::game::ui::BookLeft::Gang;
    for (const Lt& lt : kScene1Lts) {
        const std::size_t i = index_of_id(r, lt.id);
        const auto it = std::find(r.st.roster.begin(), r.st.roster.end(), i);
        EXPECT(it != r.st.roster.end());
        if (it == r.st.roster.end()) continue;
        r.st.roster_sel = static_cast<int>(it - r.st.roster.begin());
        book::team_line_sync(r.bx());
        EXPECT_EQ(r.st.team_ent, i);
        EXPECT_EQ(r.st.team_text, std::string(lt.team));
        EXPECT_EQ(r.world.entities().all()[i].team_name, std::string(lt.team));
    }
}

// 0x499F80: the forename is the whole pool cell and the suffix is lower-case; a final 's'
// takes "' team". Scene1's authored names are this build of each record's own bytes.
GOC_TEST(t1_default_team_name_is_retail_forename_and_s_rule) {
    BookRig r("t1def");
    if (!r.load()) {
        std::printf(kSkipT1);
        return;
    }
    const auto& all = r.world.entities().all();
    for (const Lt& lt : kScene1Lts) {
        const std::size_t i = index_of_id(r, lt.id);
        EXPECT(i != SIZE_MAX);
        if (i != SIZE_MAX) EXPECT_EQ(r.world.default_team_name(all[i]), std::string(lt.team));
    }
    int authored = 0, with_s = 0;
    for (const goc::core::Entity& e : all) {
        if (e.kind != EntityKind::Person || e.team_name.empty()) continue;
        EXPECT_EQ(r.world.default_team_name(e), e.team_name);
        ++authored;
        if (e.team_name.size() > 6 && e.team_name.compare(e.team_name.size() - 7, 7, "s' team") == 0)
            ++with_s;
    }
    EXPECT(authored >= 20);
    EXPECT(with_s >= 2);   // "Silas' team", "Tobias' team", "Adolphus' team"
}

// The card's edit still commits and saves (0x687030; GOCS v70 tail).
GOC_TEST(t1_scene1_team_name_edit_saves) {
    BookRig r("t1sav");
    if (!r.load()) {
        std::printf(kSkipT1);
        return;
    }
    const std::size_t i = index_of_id(r, 2610);
    EXPECT(i != SIZE_MAX);
    if (i == SIZE_MAX) return;
    EXPECT(r.cmd.set_team_name({static_cast<std::uint32_t>(i), "The Parrots"}).ok);
    const std::string tmp = goctest::temp_fixture("goc_t1_team_save");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    r.ent(i).team_name = "scratch";
    EXPECT(goc::core::load_world_state(r.world, "Scene1", tmp));
    EXPECT_EQ(r.world.entities().all()[i].team_name, std::string("The Parrots"));
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}

// ---- Step 3: person names from retail's getters (main's ruling) -------------

// vt+0x70 / +0x74 = 0x461A90 / 0x461AC0 (groups[ethnic].{male | female}[+0x3C],
// surname[+0x3D]) and 0x461AF0 (nicks[+0x70]). C13's frame: "Li Jian 'Parrot' Chau", and the
// hood row "'Greasy' Wardrup".
GOC_TEST(t1_scene1_person_names_are_retail_getters) {
    BookRig r("t1names");
    if (!r.load() || !r.assets.names_dat) {
        std::printf(kSkipT1);
        return;
    }
    struct Want {
        std::uint32_t id;
        const char* first;
        const char* sur;
    };
    const Want want[] = {{2610, "Li Jian", "Chau"}, {16157, "Elijah", "Benson"},
                         {16158, "Norbert", "Carter"}};
    for (const Want& w : want) {
        const std::size_t i = index_of_id(r, w.id);
        EXPECT(i != SIZE_MAX);
        if (i == SIZE_MAX) continue;
        std::string first, nick, sur;
        EXPECT(r.wq->person_triple(r.world.entities().all()[i], first, nick, sur));
        EXPECT_EQ(first, std::string(w.first));
        EXPECT_EQ(sur, std::string(w.sur));
        EXPECT_EQ(r.wq->person_name(r.world.entities().all()[i]),
                  std::string(w.first) + " " + w.sur);
        if (w.id == 2610) EXPECT_EQ(nick, std::string("Parrot"));
    }
    bool greasy = false;
    for (const goc::core::Entity& e : r.world.entities().all()) {
        if (e.kind != EntityKind::Person || e.gang != r.human()) continue;
        std::string first, nick, sur;
        if (r.wq->person_triple(e, first, nick, sur) && nick == "Greasy" && sur == "Wardrup")
            greasy = true;
    }
    EXPECT(greasy);
}

// GOCS v75: the nickname index rides the save; a v70 image keeps the scene rebuild's bytes.
GOC_TEST(t1_savestate_v75_nickname_ladder) {
    BookRig r("t1lad");
    if (!r.load()) {
        std::printf(kSkipT1);
        return;
    }
    const std::size_t lt = index_of_id(r, 2610);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const std::uint8_t authored = r.world.entities().all()[lt].nick_name;
    EXPECT(authored != goc::core::Entity::kNoNick);
    const std::uint8_t edited = static_cast<std::uint8_t>(authored == 7 ? 8 : 7);
    r.ent(lt).nick_name = edited;
    const std::string tmp = goctest::temp_fixture("goc_t1_v75_nick");
    EXPECT(goc::core::save_world_state(r.world, "Scene1", tmp));
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        std::uint32_t stamp = 0;
        if (bytes.size() >= 8) std::memcpy(&stamp, bytes.data() + 4, 4);
        EXPECT_EQ(stamp, 103u);   // S38: v78; S40: v79 (tip marks); waves 36-45: v80-v103
    }
    {
        BookRig r2("t1lad2");
        EXPECT(r2.load());
        EXPECT(goc::core::load_world_state(r2.world, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(r2.world.entities().all()[lt].nick_name), static_cast<int>(edited));
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 70));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        BookRig r3("t1lad3");
        EXPECT(r3.load());
        EXPECT(goc::core::load_world_state(r3.world, "Scene1", tmp));
        EXPECT_EQ(static_cast<int>(r3.world.entities().all()[lt].nick_name), static_cast<int>(authored));
    }
    std::error_code ec;
    std::filesystem::remove(tmp, ec);
}
