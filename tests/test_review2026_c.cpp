// The (RE-C) ports — (the human arming
// 0x494410 + the Give/Take Weapon armory), (the 0x460A20 quote and
// the 0x460300 ratchet), (1), and the GOCS v38
// ladder.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/heads/heads.h"
#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/entity/appearance.h"
#include "core/orders/order_system.h"
#include "core/rng/rng.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<char> slurp(const std::string& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

bool restamp(const std::string& path, std::uint32_t version) {
    std::vector<char> b = slurp(path);
    if (!goctest::downgrade_gocs_image(b, version)) return false;
    std::ofstream f(path, std::ios::binary);
    f.write(b.data(), static_cast<std::streamsize>(b.size()));
    return static_cast<bool>(f);
}

std::size_t human_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}

// The first tag-31 lieutenant of gang g with `need` of the gang's free
// tag-29 hoods assigned to his crew (the recode loads no stock crew lists;
// the team-assign verb writes the same +0xBC backref).
std::size_t crew_head(goc::core::World& w, int g, std::size_t need,
                      std::vector<std::size_t>* men_out) {
    auto& all = const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
    std::size_t h = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && h == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == g &&
            all[i].raw_tag == 31 && all[i].crew_leader_index1 == 0)
            h = i;
    if (h == SIZE_MAX) return SIZE_MAX;
    const auto h1 = static_cast<std::uint32_t>(h + 1);
    std::vector<std::size_t> men;
    for (std::size_t m = 0; m < all.size() && men.size() < need; ++m)
        if (all[m].kind == EntityKind::Person && all[m].alive && all[m].gang == g &&
            all[m].raw_tag == 29 && all[m].crew_leader_index1 == 0) {
            all[m].crew_leader_index1 = h1;
            men.push_back(m);
        }
    if (men.size() < need) return SIZE_MAX;
    if (men_out) *men_out = men;
    return h;
}

}  // namespace

// ---- the Give/Take Weapon moves (cmd27 0x683270 / cmd28 0x683530) --
GOC_TEST(ord15_give_take_weapon_moves_gang_stock_to_head_armory) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t h = crew_head(*w, static_cast<int>(hg), 1, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    const auto h1 = static_cast<std::uint32_t>(h + 1);
    const std::int32_t* arm = w->armory(hg);
    w->debug_set_armory(hg, goc::core::gun_armory_slot(3), 2);   // two tommies
    EXPECT(w->give_weapon(h1, 1));        // type 1: +0x33C -> +0x194
    EXPECT_EQ(arm[goc::core::gun_armory_slot(3)], 1);
    EXPECT_EQ(w->entities().all()[h].lt_armory[4], 1);
    EXPECT(w->take_weapon(h1, 1));        // the inverse
    EXPECT_EQ(arm[goc::core::gun_armory_slot(3)], 2);
    EXPECT_EQ(w->entities().all()[h].lt_armory[4], 0);
    EXPECT(!w->take_weapon(h1, 1));       // nothing held
    w->debug_set_armory(hg, goc::core::gun_armory_slot(1), 0);
    EXPECT(!w->give_weapon(h1, 2));       // no rifle in stock
    // A hood is no crew head.
    std::vector<std::size_t> men;
    (void)crew_head(*w, static_cast<int>(hg), 1, &men);
    if (!men.empty())
        EXPECT(!w->give_weapon(static_cast<std::uint32_t>(men[0] + 1), 1));
}

// ---- 0x494410 arms the human's men from the head's armory ---------
// Ranking = W(head) + 20 + Firearms for the head, W(head) + Firearms for his
// men (descending); the armory goes 10/3/1/2/9 and the rest are unarmed.
GOC_TEST(ord15_human_arming_ranks_by_firearms_and_falls_back_unarmed) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    std::vector<std::size_t> men;
    const std::size_t h = crew_head(*w, static_cast<int>(hg), 2, &men);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[h].firearms = 0;
    for (const std::size_t m : men) { all[m].firearms = 0; all[m].weapon = 9; }
    all[men[0]].firearms = 250;   // ranks above the head (0 + 20)
    all[men[1]].firearms = 10;    // below the head
    all[h].lt_armory = {0, 1, 0, 0, 1, 0};   // one pistol, one tommy
    w->arm_human_gang(hg, {});
    EXPECT_EQ(static_cast<int>(all[men[0]].weapon), 3);   // the tommy first
    EXPECT_EQ(static_cast<int>(all[h].weapon), 9);        // then the pistol
    EXPECT_EQ(static_cast<int>(all[men[1]].weapon), 0);   // spent: unarmed
    EXPECT_EQ(all[h].lt_armory[4], 1);                    // levels unchanged
    EXPECT_EQ(all[h].lt_armory[1], 1);
    // A booked Ambush on men[1] (kind 0x17: +30, +2 nobody's block) adds his
    // planning-book node at 32 + 10 = 42 ahead of men[0] (40); his crew node
    // (W(head) 0 + 10) still follows and re-arms him from the spent stock
    // (0x494410 keeps both nodes): the tommy goes to him, then is replaced.
    all[h].lt_armory = {0, 1, 0, 0, 1, 0};
    all[men[0]].firearms = 40;
    goc::core::CapturedOrder c;
    c.unit_index1 = static_cast<std::uint32_t>(men[1] + 1);
    c.order.kind = goc::core::OrderKind::Ambush;
    w->arm_human_gang(hg, {c});
    EXPECT_EQ(static_cast<int>(all[men[0]].weapon), 9);   // 40: the pistol
    EXPECT_EQ(static_cast<int>(all[h].weapon), 0);        // 20: spent
    EXPECT_EQ(static_cast<int>(all[men[1]].weapon), 0);   // 42 then 10
    // The AI path is untouched: muster on a non-human gang still arms with
    // the 0x6DBFE0 pistol fallback (test_person_stream pins the priority).
}

// ---- Person_DropWeapon 0x6F8D70 — the head's armory first --------
GOC_TEST(ord15_drop_weapon_consumes_head_armory_then_gang_stock) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    std::vector<std::size_t> men;
    const std::size_t h = crew_head(*w, static_cast<int>(hg), 1, &men);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::int32_t* arm = w->armory(hg);
    w->debug_set_armory(hg, goc::core::gun_armory_slot(2), 1);
    all[h].lt_armory = {0, 0, 1, 0, 0, 0};   // one shotgun (+0x18C)
    all[men[0]].weapon = 2;
    w->drop_weapon_stock(all[men[0]]);
    EXPECT_EQ(all[h].lt_armory[2], 0);
    EXPECT_EQ(arm[goc::core::gun_armory_slot(2)], 1);
    w->drop_weapon_stock(all[men[0]]);
    EXPECT_EQ(arm[goc::core::gun_armory_slot(2)], 0);
    EXPECT_EQ(static_cast<int>(all[men[0]].weapon), 2);   // +0xC4 untouched
}

// ---- GOCS v38 ladder ---------------------------------------------------------
GOC_TEST(savestate_v38_review2026_c_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t h = crew_head(*w, static_cast<int>(hg), 1, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[h].lt_armory = {3, 0, 2, 0, 1, 7};
    const std::string tmp = goctest::temp_fixture("goc_savestate_v38_review_c");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e37 = 0, e38 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v37") e37 = end;
            if (name == "v38") e38 = end;
        }
        EXPECT(e37 > 0 && e37 < e38 && e38 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const Entity& e = w2->entities().all()[h];
        EXPECT_EQ(e.lt_armory[0], 3);
        EXPECT_EQ(e.lt_armory[2], 2);
        EXPECT_EQ(e.lt_armory[4], 1);
        EXPECT_EQ(e.lt_armory[5], 7);
    }
    EXPECT(restamp(tmp, 37));   // a v37 file: no armories
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (const std::int32_t v : w3->entities().all()[h].lt_armory) EXPECT_EQ(v, 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
// ---- GOCS v39 ladder (lt_vehicles) ------------------------
GOC_TEST(savestate_v39_sweep2_lt_vehicles_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t hg = human_gang(*w);
    const std::size_t h = crew_head(*w, static_cast<int>(hg), 1, nullptr);
    EXPECT(h != SIZE_MAX);
    if (h == SIZE_MAX) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    all[h].lt_vehicles = {2, 0, 1};
    const std::string tmp = goctest::temp_fixture("goc_savestate_v39_f11");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e38 = 0, e39 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v38") e38 = end;
            if (name == "v39") e39 = end;
        }
        EXPECT(e38 > 0 && e38 < e39 && e39 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const Entity& e = w2->entities().all()[h];
        EXPECT_EQ(e.lt_vehicles[0], 2);
        EXPECT_EQ(e.lt_vehicles[1], 0);
        EXPECT_EQ(e.lt_vehicles[2], 1);
    }
    EXPECT(restamp(tmp, 38));   // a v38 file: no person vehicle lists
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        for (const std::int32_t v : w3->entities().all()[h].lt_vehicles) EXPECT_EQ(v, 0);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
// ---- the 0x460A20 quote ------------------------------
GOC_TEST(econ6_wage_quote_formula) {
    Entity e;
    e.kind = EntityKind::Person;
    e.raw_tag = 29;
    e.gang = 0;
    e.intelligence = 100;                       // I/4 = 25
    e.skills_aux = {60, 60, 60, 60, 60};
    e.business = e.stealth = e.intimidation = e.organisation = 60;
    e.firearms = 200;
    e.attitude_fear[0] = 100;
    e.attitude_hostility[0] = 40;
    // mean (25 + 9*60 + 200) / 11 = 69, top 200, stars 10:
    // 50 + (200 - 100 + 40 + 69 + 100) / 4 + 100 = 227.
    EXPECT_EQ(goc::core::wage_quote(e), 227);
    e.firearms = 52;                            // not a star (> 52 only)
    // mean (25 + 9*60 + 52) / 11 = 56, top 60, stars 9:
    // 50 + (60 - 100 + 40 + 56 + 100) / 4 + 90 = 179.
    EXPECT_EQ(goc::core::wage_quote(e), 179);
    e.raw_tag = 31;                             // base 100
    EXPECT_EQ(goc::core::wage_quote(e), 229);
    e.raw_tag = 26;                             // I/4, I/4, 0
    // 100 + (25 - 100 + 40 + 25 + 100) / 4 = 122.
    EXPECT_EQ(goc::core::wage_quote(e), 122);
    e.intelligence = 0;
    e.attitude_fear[0] = 255;
    e.attitude_hostility[0] = 0;
    EXPECT_EQ(goc::core::wage_quote(e), 100 + (-255) / 4);   // C truncation: 37
    e.gang = 5;                                 // no attitude terms
    EXPECT_EQ(goc::core::wage_quote(e), 100);
    e.raw_tag = 30;
    EXPECT_EQ(goc::core::wage_quote(e), 0);
}

// ---- the 0x460300 +20 ratchet ---------------------------------------
GOC_TEST(econ6_weekly_ratchet_to_quote) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::size_t a = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 0 &&
            all[i].raw_tag == 29) { a = i; break; }
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    Entity& e = all[a];
    e.intelligence = 100;
    e.skills_aux = {60, 60, 60, 60, 60};
    e.business = e.stealth = e.intimidation = e.organisation = 60;
    e.firearms = 200;
    e.attitude_fear[0] = 100;
    e.attitude_hostility[0] = 40;
    e.wage = 100;
    e.wage_demand = 100;
    // (main's approval): the ratchet runs once, in the reset 0x460300 L131-L135
    // (run_weekly_crew_morale). Three underpaid resets each take 16 off his loyalty there
    // (0x460300 L158 ratio 100 * wage / demand, 27..51 -> L171 -16, written L188), so he
    // must not walk out.
    e.loyalty = 255;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(e.wage_demand), 227);   // 100 + 20 < 227
    // The loss week's +4 (0x460300 L196-L198): the first reset paid him 100 of 227.
    EXPECT_EQ(static_cast<int>(e.attitude_hostility[0]), 44);
    e.wage_demand = 207;                               // exactly 20 behind
    e.attitude_hostility[0] = 40;   // Set-up: undo the first reset's loss-week +4 (0x460300 L196-L198), which the figure reads
    w->debug_run_weekly_crew_morale();   // The reset 0x460300
    EXPECT_EQ(static_cast<int>(e.wage_demand), 207);   // not > 20: kept
    e.wage_demand = 206;
    e.attitude_hostility[0] = 40;   // Set-up: undo the second reset's loss-week +4 (0x460300 L196-L198)
    w->debug_run_weekly_crew_morale();   // The reset 0x460300
    EXPECT_EQ(static_cast<int>(e.wage_demand), 227);
}

// ---- a hire is paid exactly his quote (0x6D8D10) --------------------
GOC_TEST(econ6_hire_pays_the_quote) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[human_gang(*w)].cash = 1000000;
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);   // Through the register
    const Entity& h = w->entities().all().back();
    EXPECT_EQ(static_cast<int>(h.wage_demand), goc::core::wage_quote(h));
    EXPECT_EQ(static_cast<int>(h.wage), static_cast<int>(h.wage_demand));
    EXPECT(h.wage_demand > 0);
}

// ---- the stock tag-31 armories load (0x44AFB0 L283-295) -----------
GOC_TEST(ord15_stock_lieutenant_armories_census) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int lts = 0, armed = 0;
    long long total = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person) continue;
        bool any = false;
        for (const std::int32_t v : e.lt_armory) { total += v; any = any || v != 0; }
        if (e.raw_tag == 31) ++lts;
        if (any) { ++armed; EXPECT_EQ(e.gang, 3); }
    }
    // Scene1: two gang-3 lieutenants hold {2 twins, 2 shotguns} and {4
    // tommies}; the human gang starts with empty armories (unarmed men).
    EXPECT(lts > 0);
    EXPECT_EQ(armed, 2);
    EXPECT_EQ(total, 8LL);
}
// ---- the 0x666CC0 tables (Heads.dat + PeopleSprites.dat) ------------
namespace {
std::optional<goc::core::PersonLookTables> appearance_tables() {
    const fs::path root(GOC_GAME_ROOT);
    auto pal = goc::assets::Palette::load_jasc((root / "Graphics" / "game.pal").string());
    if (!pal) return std::nullopt;
    // The in-game catalog dword_7C0018 (0x72BA90 L98-104, 0x408E5E @0x72BC1C).
    auto heads = goc::assets::HeadsCatalog::load(
        (root / "Graphics" / "Interface" / "640" / "Heads.dat").string(),
        (root / "Graphics" / "Interface" / "640" / "Faces").string(), *pal, *pal);
    auto people = goc::assets::PeopleBank::load(
        (root / "Graphics" / "PeopleSprites.dat").string(), *pal);
    if (!heads || !people) return std::nullopt;
    goc::core::PersonLookTables t;
    for (const auto& c : heads->categories())
        t.categories.push_back({c.male_heads, c.female_heads});
    for (const auto& h : heads->heads()) {
        goc::core::PersonLookTables::Head th;
        for (std::size_t k = 0; k < th.feat_count.size() && k < h.feat_count.size(); ++k)
            th.feat_count[k] = h.feat_count[k];
        th.pool = static_cast<std::int16_t>(h.pool);
        t.heads.push_back(th);
    }
    for (const auto& p : people->pools()) t.pools.push_back({p.a, p.b});
    return t;
}
}  // namespace

GOC_TEST(sim3_heads_pool_word_and_people_pools) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = appearance_tables();
    EXPECT(t.has_value());
    if (!t) return;
    EXPECT_EQ(t->categories.size(), std::size_t{14});
    EXPECT_EQ(t->heads.size(), std::size_t{62});
    int hist[6] = {};
    for (const auto& h : t->heads) {
        EXPECT(h.pool >= 0 && h.pool <= 5);
        if (h.pool >= 0 && h.pool <= 5) ++hist[h.pool];
    }
    // Histogram {0: 27, 1: 4, 2: 4, 3: 16, 4: 8, 5: 3}.
    EXPECT_EQ(hist[0], 27);
    EXPECT_EQ(hist[1], 4);
    EXPECT_EQ(hist[2], 4);
    EXPECT_EQ(hist[3], 16);
    EXPECT_EQ(hist[4], 8);
    EXPECT_EQ(hist[5], 3);
    for (const auto& c : t->categories) {   // male -> 0..2, female -> 3..5
        for (const std::uint32_t f : c.male) EXPECT(t->heads[f & 0x3F].pool <= 2);
        for (const std::uint32_t f : c.female) EXPECT(t->heads[f & 0x3F].pool >= 3);
    }
    EXPECT_EQ(t->pools.size(), std::size_t{6});
    if (t->pools.size() == 6)
        for (std::size_t p = 0; p < 6; ++p) {
            EXPECT_EQ(t->pools[p].a.size(), p < 3 ? std::size_t{108} : std::size_t{27});
            EXPECT_EQ(t->pools[p].b.size(), p < 3 ? std::size_t{1} : std::size_t{0});
        }
}

GOC_TEST(sim3_pick_appearance_follows_face_pool) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto t = appearance_tables();
    EXPECT(t.has_value());
    if (!t) return;
    goc::core::DefaultRng rng;
    rng.seed(7);
    for (int k = 0; k < 64; ++k) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = 16;
        e.ethnic = static_cast<std::uint8_t>(k % 14);
        e.gender = static_cast<std::uint8_t>(k % 3 == 0 ? 2 : 1);
        EXPECT(goc::core::pick_appearance(e, *t, rng));
        const std::uint32_t face = e.face_bits & 0x3F;
        const auto& cat = t->categories[e.ethnic];
        const auto& list = e.gender == 2 ? cat.female : cat.male;
        bool listed = false;
        for (const std::uint32_t f : list) listed = listed || (f & 0x3F) == face;
        EXPECT(listed);
        const auto& pool = t->pools[static_cast<std::size_t>(t->heads[face].pool)];
        bool in_a = false;
        for (const std::uint16_t g : pool.a) in_a = in_a || 4u * g == e.sprite_row;
        EXPECT(in_a);
        EXPECT(((e.face_bits >> 6) & 3u) < t->heads[face].feat_count[4]);    // hair
        EXPECT(((e.face_bits >> 8) & 7u) < t->heads[face].feat_count[3]);    // eyes
        EXPECT(((e.face_bits >> 12) & 7u) < t->heads[face].feat_count[5]);   // mouth
    }
    // Police (tags 17/18) re-pick from pool B: a male face -> 405..407.
    Entity cop;
    cop.kind = EntityKind::Person;
    cop.raw_tag = 17;
    cop.gender = 1;
    EXPECT(goc::core::pick_appearance(cop, *t, rng));
    EXPECT(cop.sprite_row >= 4u * 405u && cop.sprite_row <= 4u * 407u);
}

// ---- (1): the settle_buy key is the master's fine cell --
// The stock offices are stale editor carry-overs: only Scene3 (x2) and
// Scene10 (x1) keep offices on their own kind-139 Newspaper masters.
GOC_TEST(sim4_stock_newspaper_offices_match_scene3_scene10_only) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (const auto& [scene, want] : std::vector<std::pair<std::string, int>>{
             {"Scene1", 0}, {"Scene3", 2}, {"Scene10", 1}}) {
        auto w = world_of(scene);
        EXPECT(w.has_value());
        if (!w) continue;
        int hits = 0;
        for (const auto& org : w->newspaper_orgs()) {
            const goc::core::Cell* c = w->grid()->at(
                static_cast<std::uint32_t>(org.office_col),
                static_cast<std::uint32_t>(org.office_row));
            if (c && c->type == 3 && c->master_col == 0xFFFF && c->biz_kind == 139)
                ++hits;
        }
        EXPECT_EQ(hits, want);
    }
}
