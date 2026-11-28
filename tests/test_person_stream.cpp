// The person-stream bytes and their consumers —
// (+0xC4 weapon), (+0x9A demand), (+0x80 Intelligence),
// (home-cell gate + lanes), (power share), (appearance
// pools), (1) (newspaper orgs), (LUCKY'S IN TOWN!) and the
// GOCS v37 ladder.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "hire_helper.h"
#include "data/scenario/section15.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<std::vector<goc::data::Section>> sections_of(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    return secs;
}

std::optional<goc::core::World> world_of(const std::string& scene) {
    auto secs = sections_of(scene);
    if (!secs) return std::nullopt;
    goc::core::World w;
    if (!w.load(*secs)) return std::nullopt;
    return w;
}

const Bytes* section(const std::vector<goc::data::Section>& secs, int id) {
    for (const auto& s : secs)
        if (s.id == id) return &s.data;
    return nullptr;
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

const goc::data::HitDamageTables* combat_tables() {
    static auto t = goc::data::HitDamageTables::load_from_dir(
        (fs::path(GOC_GAME_ROOT) / "Data").string());
    return t ? &*t : nullptr;
}

std::size_t first_gang_hood(const goc::core::World& w, int g) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive &&
            all[i].on_map() && all[i].gang == g && all[i].raw_tag == 29)
            return i;
    return SIZE_MAX;
}

}  // namespace

// ---- the stream bytes land on the entities ---------------------
// Stock data (§3 census): nobody starts armed, the demand equals
// the wage for every gang person (Scene1), and every AO2 person carries a
// non-zero Intelligence byte.
GOC_TEST(person_stream_bytes_scene1_census) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int gang_people = 0, homed = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person) continue;
        EXPECT_EQ(static_cast<int>(e.weapon), 0);           // census
        if (e.source_section >= 6 && e.source_section <= 9) {
            ++gang_people;
            EXPECT(e.intelligence != 0);                    // census
            EXPECT_EQ(static_cast<int>(e.wage_demand),
                      static_cast<int>(e.baked_wage));      // census
            EXPECT(!e.underpaid());
            if (e.has_home) ++homed;
        }
    }
    EXPECT(gang_people > 0);
    EXPECT_EQ(homed, gang_people);
}

// Lucky is the Scene2 s5 tag-29 free agent with ethnic
// 14 / first 0 / surname 0 and Intelligence 255 (id 6702).
GOC_TEST(person_stream_lucky_in_scene2_pool) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto secs = sections_of("Scene2");
    EXPECT(secs.has_value());
    if (!secs) return;
    const Bytes* s5 = section(*secs, 5);
    EXPECT(s5 != nullptr);
    if (!s5) return;
    const goc::data::Section5 p = goc::data::parse_section5(*s5);
    EXPECT(p.ok);
    int lucky = 0;
    for (const auto* list : {&p.dormant_hoods, &p.reserve})
        for (const goc::data::MobileRecord& m : *list)
            if (m.ethnic == 14 && m.first_name == 0 && m.second_name == 0) {
                ++lucky;
                EXPECT_EQ(m.id, 6702u);
                EXPECT_EQ(static_cast<int>(m.intelligence), 255);
                EXPECT_EQ(static_cast<int>(m.weapon), 0);
            }
    EXPECT_EQ(lucky, 1);
}

// ---- Kill without a gun becomes Assault (0x4D6E40 ph0) ------------
GOC_TEST(ord15_unarmed_kill_retypes_to_assault) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t a = first_gang_hood(*w, 0);
    const std::size_t b = first_gang_hood(*w, 1);
    EXPECT(a != SIZE_MAX && b != SIZE_MAX);
    if (a == SIZE_MAX || b == SIZE_MAX) return;
    w->set_combat_tables(combat_tables());   // the kill exec runs for real
    for (const std::uint8_t code : {std::uint8_t{0}, std::uint8_t{9}}) {
        all[a].weapon = code;
        // The target stands unseen in his gang's HQ, and a Kill
        // on such a man now ends at the door (0x5DE990 L121-L216).
        // One of gang 0 has just seen him (person +0x5C + gang), so the armed Kill
        // still walks in and this test reads the weapon switch it is about.
        all[b].seen_cooldown[0] = 166;
        w->orders().clear(a);
        goc::core::Order o;
        o.kind = OrderKind::KillPerson;
        o.target_index1 = static_cast<std::uint32_t>(b) + 1;
        o.dest_col = all[b].fine_col;
        o.dest_row = all[b].fine_row;
        w->orders().assign(a, o);
        w->debug_tick_orders();

        const goc::core::OrderQueue* q = w->orders().queue(a);
        EXPECT(q != nullptr && q->has_current());
        if (!q || !q->has_current()) continue;
        // Code 0 (unarmed): `order+0x10 = 0x18`; code 9 (pistol) shoots.
        EXPECT(q->current()->kind == (code == 0 ? OrderKind::AssaultPerson
                                               : OrderKind::KillPerson));
    }
}

// The 0x6DBFE0 arming priority over a local snapshot (10 -> 3 -> 1
// -> 2 -> 9, fallback 9) — gang stocks unchanged; a death destroys the gun.
GOC_TEST(ord15_dispatch_arming_priority_and_death_decrement) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    std::vector<std::size_t> men;
    for (std::size_t i = 0; i < all.size() && men.size() < 4; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].gang == 1 &&
            (all[i].raw_tag == 29 || all[i].raw_tag == 28))
            men.push_back(i);
    EXPECT_EQ(men.size(), std::size_t{4});
    if (men.size() < 4) return;
    const std::int32_t* arm0 = w->armory(1);
    for (int s = 0; s < goc::core::World::kArmorySlots; ++s)
        w->debug_set_armory(1, s, 0);
    w->debug_set_armory(1, goc::core::gun_armory_slot(3), 1);   // one tommy
    w->debug_set_armory(1, goc::core::gun_armory_slot(2), 1);   // one shotgun
    std::vector<goc::core::CapturedOrder> planned;
    for (const std::size_t i : men) {
        goc::core::CapturedOrder c;
        c.unit_index1 = static_cast<std::uint32_t>(i) + 1;
        planned.push_back(c);
    }
    w->debug_arm_dispatched(1, planned);
    EXPECT_EQ(static_cast<int>(all[men[0]].weapon), 3);   // tommy first
    EXPECT_EQ(static_cast<int>(all[men[1]].weapon), 2);   // then the shotgun
    EXPECT_EQ(static_cast<int>(all[men[2]].weapon), 9);   // spent: pistol
    EXPECT_EQ(static_cast<int>(all[men[3]].weapon), 9);
    EXPECT_EQ(arm0[goc::core::gun_armory_slot(3)], 1);    // stocks unchanged
    EXPECT_EQ(arm0[goc::core::gun_armory_slot(2)], 1);
    w->debug_kill_person(static_cast<std::uint32_t>(men[0]) + 1, 2);
    w->debug_reap_dead_weapons();
    EXPECT_EQ(arm0[goc::core::gun_armory_slot(3)], 0);    // 0x6F84B0
    EXPECT_EQ(static_cast<int>(all[men[0]].weapon), 0);
}

// ---- GOCS v37: the person-stream tail ladder --------------------------------
GOC_TEST(savestate_v37_person_stream_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t a = first_gang_hood(*w, 0);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    const Entity authored = all[a];
    all[a].weapon = 10;
    all[a].wage_demand = static_cast<std::uint16_t>(authored.wage_demand + 77);
    all[a].intelligence = 7;
    all[a].ethnic = 14;
    const std::string tmp = goctest::temp_fixture("goc_savestate_v37_person");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        std::size_t img = 0, e36 = 0, e37 = 0;
        for (const auto& [name, end] : goc::core::debug_save_section_ends(*w, &img)) {
            if (name == "v36") e36 = end;
            if (name == "v37") e37 = end;
        }
        EXPECT(e36 > 0 && e36 < e37 && e37 <= img);
    }
    {
        auto w2 = world_of("Scene1");
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        const Entity& e = w2->entities().all()[a];
        EXPECT_EQ(static_cast<int>(e.weapon), 10);
        EXPECT_EQ(static_cast<int>(e.wage_demand), authored.wage_demand + 77);
        EXPECT_EQ(static_cast<int>(e.intelligence), 7);
        EXPECT_EQ(static_cast<int>(e.ethnic), 14);
        EXPECT(e.underpaid());
    }
    EXPECT(restamp(tmp, 36));   // a v36 file: the scene's authored bytes
    {
        auto w3 = world_of("Scene1");
        EXPECT(w3.has_value());
        if (!w3) return;
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        const Entity& e = w3->entities().all()[a];
        EXPECT_EQ(static_cast<int>(e.weapon), 0);
        EXPECT_EQ(static_cast<int>(e.wage_demand),
                  static_cast<int>(authored.wage_demand));
        EXPECT_EQ(static_cast<int>(e.intelligence),
                  static_cast<int>(authored.intelligence));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// ---- the per-person demand gate + the 0x460300 floor --------------
GOC_TEST(econ6_underpaid_is_wage_below_demand) {
    Entity e;
    e.wage = 100;
    e.wage_demand = 100;
    EXPECT(!e.underpaid());
    e.wage_demand = 101;
    EXPECT(e.underpaid());                 // 0x4C3AA0: +0x7E < +0x9A
    e.wage = 0;                            // scenario unit: baked payroll
    e.baked_wage = 166;
    e.wage_demand = 273;                   // Scene10 id 5780's stream pair
    EXPECT(e.underpaid());
    e.baked_wage = 273;
    EXPECT(!e.underpaid());
}

GOC_TEST(econ6_weekly_floor_raises_demand_to_wage) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t a = first_gang_hood(*w, 0);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    all[a].wage = 300;
    all[a].wage_demand = 120;
    // (main's approval): the floor and ratchet run once, in the reset 0x460300
    // (run_weekly_crew_morale); the person upkeep no longer repeats them.
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(static_cast<int>(all[a].wage_demand), 300);   // L131-133
    all[a].wage_demand = 400;
    w->debug_run_weekly_crew_morale();   // The reset 0x460300
    EXPECT_EQ(static_cast<int>(all[a].wage_demand), 400);   // only rises
}

// ---- the bribe / recruit reads use +0x80 Intelligence -------------
// The rolled pool and its 0x460640 Intelligence roll are retired; the
// register 0x6D8D10 keeps the man's own +0x80 and stamps the rest.
GOC_TEST(ord16_intelligence_rides_the_hire) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t human = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) human = g;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    gangs[human].cash = 1000000;
    const std::size_t n0 = w->entities().size();
    EXPECT(goctest::hire_test_man(*w, 29) != SIZE_MAX);
    EXPECT_EQ(w->entities().size(), n0 + 1);
    const Entity& h = w->entities().all().back();
    EXPECT_EQ(static_cast<int>(h.wage_demand), static_cast<int>(h.wage));
    EXPECT_EQ(static_cast<int>(h.weapon), 0);
    EXPECT_EQ(h.joined_week, w->week() + 1);
}


// ---- remainder: the 0x4C3AA0 home-cell gate + lane split -----------
GOC_TEST(flow3_home_gate_and_lanes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const goc::core::CityGrid* grid = w->grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    auto gangs = w->gangs();
    // A tag-31 lieutenant homed on a type-2 cell run by someone else (the
    // census: 14 in Scene1) is refused; a tag-28 Owner homed on
    // his own 3/9 business banks into the legal lane.
    std::size_t lt = SIZE_MAX, own = SIZE_MAX;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.has_home || e.gang < 0) continue;
        const goc::core::Cell* c = grid->at(e.home_col, e.home_row);
        if (!c) continue;
        const goc::core::Cell* m = c;
        if (c->master_col != 0xFFFF || c->master_row != 0xFFFF)
            m = grid->at(c->master_col, c->master_row);
        if (!m) continue;
        const bool runs = m->runner_entity == i + 1;
        if (lt == SIZE_MAX && e.raw_tag == 31 && c->type == 2 && !runs) lt = i;
        if (own == SIZE_MAX && e.raw_tag == 28 && (c->type == 3 || c->type == 9) &&
            runs)
            own = i;
    }
    EXPECT(lt != SIZE_MAX);
    goc::core::MeetingSystem ms;
    if (lt != SIZE_MAX) {
        Entity& e = all[lt];
        e.till = 500;
        const auto g = static_cast<std::size_t>(e.gang);
        const std::int64_t cash0 = gangs[g].cash;
        ms.debug_bank_till(e, static_cast<std::uint32_t>(lt) + 1, gangs, grid);
        EXPECT_EQ(e.till, 500);                       // till kept
        EXPECT_EQ(static_cast<std::int64_t>(gangs[g].cash), cash0);
    }
    if (own != SIZE_MAX) {
        Entity& e = all[own];
        e.till = 400;
        e.attitude_hostility.fill(128);
        e.attitude_fear.fill(128);                    // content: no cut
        const auto g = static_cast<std::size_t>(e.gang);
        const std::int64_t cash0 = gangs[g].cash;
        const std::int64_t legal0 = gangs[g].ledger.legal_income;
        const std::int64_t ill0 = gangs[g].ledger.illegal_income;
        ms.debug_bank_till(e, static_cast<std::uint32_t>(own) + 1, gangs, grid);
        EXPECT_EQ(e.till, 0);
        EXPECT_EQ(static_cast<std::int64_t>(gangs[g].cash), cash0 + 400);
        EXPECT_EQ(gangs[g].ledger.legal_income, legal0 + 400);
        EXPECT_EQ(gangs[g].ledger.illegal_income, ill0);
    }
    // Disgruntled (h - f > 64) AND underpaid: the 0x5A4400 cut.
    {
        Entity e;
        e.kind = EntityKind::Person;
        e.gang = 0;
        e.till = 1000;
        e.attitude_hostility[0] = 228;
        e.attitude_fear[0] = 128;                     // d = 100
        e.wage = 50;
        e.wage_demand = 60;
        const std::int64_t cash0 = gangs[0].cash;
        ms.debug_bank_till(e, 0, gangs, grid);
        // cut = 1000 * (u8)((100 + 256) >> 1 = 178) >> 8 = 695
        EXPECT_EQ(e.skim_kept, 695);
        EXPECT_EQ(static_cast<std::int64_t>(gangs[0].cash), cash0 + 305);
    }
}
// ---- the 0x6608E0 power share ------------------------------------------
GOC_TEST(ai4_power_share_formula) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w->gangs());
    w->compute_power_share();
    std::int64_t own[4] = {}, total = 0;
    for (std::size_t g = 0; g < 4 && g < gangs.size(); ++g) {
        if (!gangs[g].active) continue;
        const std::int64_t cash = gangs[g].cash;
        // 0x6D8B80: the command, the specialists and the gang's own lists. The
        // section-15 tag-28 owners stand on none of them.
        std::int64_t members = 0;
        for (const Entity& e : w->entities().all())
            if (e.kind == EntityKind::Person && e.alive && !e.convicted &&
                e.gang == static_cast<int>(g) &&
                !(e.source_section == 15 && e.raw_tag == 28))
                ++members;
        // Retail's live +0x528 on Scene1.
        static const std::int64_t kRetail[4] = {26, 20, 24, 27};
        EXPECT_EQ(members, kRetail[g]);
        own[g] = (cash >= 20000000 ? 20000 : cash / 1000) + members +
                 w->grid()->claimed_blocks(static_cast<int>(g)) / 3;
        total += own[g];
    }
    int sum = 0;
    for (std::size_t g = 0; g < 4; ++g) {
        EXPECT_EQ(w->power_share(g),
                  static_cast<std::int32_t>(100 * own[g] / (total > 0 ? total : 1)));
        sum += w->power_share(g);
    }
    EXPECT(sum <= 100 && sum >= 96);   // truncated percentages
    // The cash term caps at 20000 (cash >= $20M).
    gangs[0].cash = 2000000000;
    w->compute_power_share();
    const std::int32_t capped = w->power_share(0);
    gangs[0].cash = 25000000;
    w->compute_power_share();
    EXPECT_EQ(w->power_share(0), capped);
}

// ---- (1): the newspaper orgs + the kind-139 buy bonus ------------------
GOC_TEST(sim4_newspaper_orgs_carry_their_office) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& orgs = w->newspaper_orgs();
    EXPECT_EQ(orgs.size(), std::size_t{4});
    // Scene1 offices, one per quadrant.
    const int want[4][2] = {{46, 48}, {171, 13}, {176, 148}, {18, 121}};
    for (const auto& p : want) {
        bool hit = false;
        for (const auto& o : orgs)
            if (o.office_col == p[0] && o.office_row == p[1]) hit = true;
        EXPECT(hit);
    }
    // NOTE (reported): on the stock data the offices sit on road / secondary
    // cells beside the buildings, never on a kind-139 master, so the
    // 0x4CC8F0 key org+0xCC == cell+4 is not the master's fine position —
    // the cell+4/+5 bytes stay an open RE question (the bonus is wired on
    // the fine position and cannot fire on stock maps).
}
// ---- LUCKY'S IN TOWN! (0x59BAF0) ----------------------------------
GOC_TEST(flow13b_lucky_in_town_lead) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = const_cast<goc::core::EntityStore&>(w->entities()).all_mutable();
    const std::size_t a = first_gang_hood(*w, 1);
    EXPECT(a != SIZE_MAX);
    if (a == SIZE_MAX) return;
    all[a].ethnic = 14;
    all[a].first_name = 0;
    all[a].second_name = 0;
    all[a].joined_week = w->week() + 1;   // joined this week
    w->debug_set_news_latch(0, 0xFFFFFFFFu);
    w->debug_set_news_latch(1, 0xFFFFFFFFu);
    w->debug_set_news_latch(2, 0xFFFFFFFFu);
    w->debug_set_news_latch(3, 0xFFFFFFFFu);
    w->debug_news_at_rollover();
    EXPECT(w->news_lead().headline == "LUCKY'S IN TOWN!");
    EXPECT(w->news_lead().subline.find(" ENTICES TOP HITMAN TO JOIN GANG") !=
           std::string::npos);
    EXPECT_EQ(w->news_lead().subject_index1, static_cast<std::uint32_t>(a) + 1);
    // A week later he is no longer news (the reduction's join window).
    w->debug_news_at_rollover();
    EXPECT(w->news_lead().headline != "LUCKY'S IN TOWN!");
}
