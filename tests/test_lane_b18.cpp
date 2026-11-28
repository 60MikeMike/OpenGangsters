// (batch 4, 2026-11-05): the data models earlier lanes left the
// / SWEEP / REGRADE rows blocked on - the pins of each row.
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "present/views/rooftop_view.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::CityGrid;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::data::Bytes;
using goc::present::RooftopView;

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

std::vector<Entity>& people_of(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

CityGrid& grid_of(goc::core::World& w) {
    return *const_cast<CityGrid*>(w.grid());
}

}  // namespace

// --- the cell event byte + block counters ------------
// 0x61F7F0: a non-zero set bumps the block's +0x76 (even on a set cell), a
// zero set resets it; 0x65FA00 normalises +0x74 = 255*(+0x76)/max; 0x602E80
// clears every byte and counter but leaves +0x74.
GOC_TEST(ui17b_cell_event_byte_and_block_counters) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    CityGrid& g = grid_of(*w);
    Cell* a = g.at_mutable(7, 7);   // block (1,1)
    Cell* b = g.at_mutable(8, 6);   // block (1,1)
    Cell* c = g.at_mutable(2, 2);   // block (0,0)
    EXPECT(a && b && c);
    if (!a || !b || !c) return;
    g.or_event_flags(*a, 1);
    g.or_event_flags(*a, 4);   // an already-set cell still counts
    g.or_event_flags(*b, 2);
    g.or_event_flags(*c, 4);
    EXPECT_EQ(static_cast<int>(a->event_flags), 5);
    EXPECT_EQ(static_cast<int>(g.block_events(1, 1).count), 3);
    EXPECT_EQ(static_cast<int>(g.block_events(0, 0).count), 1);
    g.normalise_block_heat();
    EXPECT_EQ(static_cast<int>(g.block_events(1, 1).heat), 255);
    EXPECT_EQ(static_cast<int>(g.block_events(0, 0).heat), 85);   // 255*1/3
    EXPECT_EQ(static_cast<int>(g.block_events(2, 2).heat), 0);
    g.set_event_flags(*b, 0);   // any zero set resets the block's counter
    EXPECT_EQ(static_cast<int>(g.block_events(1, 1).count), 0);
    EXPECT_EQ(static_cast<int>(a->event_flags), 5);
    g.clear_event_flags();
    EXPECT_EQ(static_cast<int>(a->event_flags), 0);
    EXPECT_EQ(static_cast<int>(g.block_events(0, 0).count), 0);
    EXPECT_EQ(static_cast<int>(g.block_events(0, 0).heat), 85);
}

// A person newly lying dead marks the cell under him once (value 2, the
// 0x5D2740 / 0x6F22D0 death branches); the rollover clears the byte after
// normalising the block heat; GOCS v53 round-trips both.
GOC_TEST(ui17b_death_marks_cell_and_v53_ladder) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& all = people_of(*w);
    std::size_t v = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && v == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].on_map() &&
            all[i].raw_tag == 16)
            v = i;
    EXPECT(v != SIZE_MAX);
    if (v == SIZE_MAX) return;
    w->advance(0.0);   // seeds the marks (nothing dies)
    w->debug_kill_person(static_cast<std::uint32_t>(v) + 1, 2);
    const std::uint16_t col = all[v].fine_col, row = all[v].fine_row;
    w->advance(0.1);
    CityGrid& g = grid_of(*w);
    const Cell* c = g.at(col, row);
    EXPECT(c != nullptr);
    if (!c) return;
    EXPECT((c->event_flags & 2) != 0);
    const int n0 = g.block_events(col / 5u, row / 5u).count;
    EXPECT(n0 >= 1);
    w->advance(0.1);   // the corpse is marked once only
    EXPECT_EQ(static_cast<int>(g.block_events(col / 5u, row / 5u).count), n0);
    // v53: the byte and the counters survive a save / load.
    const std::string tmp = goctest::temp_fixture("goc_savestate_v53_events");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const Cell* c2 = w2->grid()->at(col, row);
    EXPECT(c2 && c2->event_flags == c->event_flags);
    EXPECT_EQ(static_cast<int>(w2->grid()->block_events(col / 5u, row / 5u).count),
              n0);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The Rooftop's vt+0xE4 security count (0x524720) and the 0x5A4400 record
// hostility.
GOC_TEST(ui17b_rooftop_security_and_hostility) {
    Cell m;
    m.fine_col = 12;
    m.fine_row = 9;
    std::vector<Entity> ents;
    const auto person = [&](int tag, int gang, int col, int row) {
        Entity e;
        e.kind = EntityKind::Person;
        e.raw_tag = static_cast<std::uint8_t>(tag);
        e.gang = gang;
        e.fine_col = static_cast<std::uint16_t>(col);
        e.fine_row = static_cast<std::uint16_t>(row);
        ents.push_back(e);
    };
    person(0x11, -1, 12, 9);   // police
    person(0x13, -1, 12, 9);   // FBI
    person(0x1C, 2, 12, 9);    // gang 2 member
    person(0x11, -1, 13, 9);   // next cell: off the chain
    person(0x10, -1, 12, 9);   // civilian: never counts
    // Unowned (15): the police / FBI count.
    EXPECT_EQ(RooftopView::security(m, &ents), 2);
    // Racket-owned by gang 2: its members count, the law does not.
    m.racket_gang = 2;
    EXPECT_EQ(RooftopView::security(m, &ents), 1);
    // The 15 cap.
    for (int i = 0; i < 20; ++i) person(0x1D, 2, 12, 9);
    EXPECT_EQ(RooftopView::security(m, &ents), 15);
    // A riding member is off the chain.
    ents.back().aboard = true;
    EXPECT_EQ(RooftopView::security(m, &ents), 15);
    // Hostility: no record -> -1; the tag-15 occupier's (h - f + 256) >> 1.
    Cell h;
    EXPECT_EQ(RooftopView::hostility(h, 1, nullptr), -1);
    h.occupied = 1;
    h.occ_hostility[1] = 200;
    h.occ_fear[1] = 40;
    EXPECT_EQ(RooftopView::hostility(h, 1, nullptr), 208);   // (200-40+256)>>1
    EXPECT_EQ(RooftopView::hostility(h, 0, nullptr), 128);
}

// --- the rival ring's visible-to-me byte (0x5C8F80 L1528) -------
// A rival unit (or the rival occupant of a car, L1209) rings while its
// +0x5C+local byte - Entity::seen_cooldown, the street look's 166
// count-down - is non-zero; selection no longer stands in for it.
GOC_TEST(sweep10_rival_ring_reads_the_visible_to_me_byte) {
    const CityGrid g;
    const goc::assets::TileBank atlas;
    const goc::assets::LocationsDat tpl;
    goc::present::IsoView v(g, atlas, tpl);
    Entity rival;
    rival.gang = 2;
    v.set_local_gang(1);
    EXPECT(!v.seen_by_local(rival));
    rival.seen_cooldown[2] = 166;   // seen by gang 2 itself: not by me
    EXPECT(!v.seen_by_local(rival));
    rival.seen_cooldown[1] = 1;     // one of my men slotted him
    EXPECT(v.seen_by_local(rival));
    v.set_local_gang(-1);
    EXPECT(!v.seen_by_local(rival));
}

// --- LUCKY'S IN TOWN! off the human gang's +0x27C list ----------
// 0x59BAF0 walks the recruitment list +0x27C: Hoods #1 (ethnic 14 / 0 / 0)
// listed leads the paper every week he stays listed (no latch); the photo is
// the matched person. (re-pinned on main's approval): the list is the
// human's real +0x27C (World::recruit_list), not the retired rolled pool.
GOC_TEST(sweep8_lucky_from_the_hire_pool) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    for (std::size_t g = 0; g < 4; ++g) w->debug_set_news_latch(g, 0xFFFFFFFFu);
    std::size_t hg = 0;
    while (hg < w->gangs().size() && !w->gangs()[hg].human) ++hg;
    EXPECT(hg < w->gangs().size());
    if (hg >= w->gangs().size()) return;
    const auto free_man = [&](std::uint8_t ethnic, std::uint32_t id) {
        Entity e;
        e.id = id;
        e.kind = goc::core::EntityKind::Person;
        e.raw_tag = 29;
        e.gang = -1;
        e.fine_col = 10;
        e.fine_row = 10;
        e.ethnic = ethnic;
        w->entities_mutable().add(e);
        return static_cast<std::uint32_t>(people_of(*w).size());   // index + 1
    };
    const std::uint32_t other = free_man(3, 0xFB180001u);
    const std::uint32_t lucky = free_man(14, 0xFB180002u);   // first / second 0
    w->debug_list_recruit(hg, other);
    w->debug_list_recruit(hg, lucky);
    w->debug_news_at_rollover();
    EXPECT(w->news_lead().headline == "LUCKY'S IN TOWN!");
    EXPECT(w->news_lead().subline.find(" ENTICES TOP HITMAN TO JOIN GANG") !=
           std::string::npos);
    EXPECT_EQ(w->news_lead().subject_index1, lucky);   // 0x59BAF0: the matched person
    // Still listed a week later: it fires again (no latch).
    w->debug_news_at_rollover();
    EXPECT(w->news_lead().headline == "LUCKY'S IN TOWN!");
    // Hired away (off the list, cmd 26): no story.
    EXPECT(w->hire_listed(lucky - 1, goc::core::World::ListedHire::Pool));
    w->debug_news_at_rollover();
    EXPECT(w->news_lead().headline != "LUCKY'S IN TOWN!");
}

// --- the era fallback's rand() & 7 at the rollover ---------------
// 0x59D4A0 runs only when every earlier generator left the lead slot empty
// (@0x597E65), then draws `rand() & 7` on the shared stream: the late lead
// carries one of the eight era stories exactly when the slot was free.
GOC_TEST(sweep8_era_draw_at_the_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_planning_enabled(false);
    w->set_ticks_per_week(60);
    int guard = 0;
    while (w->week() < 1 && ++guard < 4000) w->advance(0.05);
    EXPECT_EQ(w->week(), 1u);
    const auto& late = w->news_late_lead();
    const bool victims = !late.photos.empty();
    if (!victims) {
        // Whichever generator took the slot, the late lead is either the
        // draw (slot free) or empty (claimed before the draw).
        EXPECT_EQ(!late.empty(), w->news_front_slot_free());
        if (!late.empty()) {
            bool known = false;
            for (std::uint32_t k = 0; k < 8; ++k)
                if (goc::core::World::news_era_story(1, k).headline == late.headline)
                    known = true;
            EXPECT(known);
        }
    }
    // The rollover's selection is the composer's answer for its own digest.
    EXPECT(w->news_front_page().headline ==
           w->compose_front_page(w->news_digest()).headline);
    // The table order is retail's switch: case 0 / case 7.
    EXPECT(goc::core::World::news_era_story(3, 0).headline ==
           "GANG WARFARE \"SET TO RISE\"!");
    EXPECT(goc::core::World::news_era_story(3, 7).headline ==
           "CRIME IN AMERICA \"HAS DOUBLED\"!");
}

// --- the press event book (rows l / n / p / q) --------------------
// Records live through the week, 0x437D70 closes them at the rollover (the
// paper reads the closed list), and GOCS v53 round-trips both lists.
GOC_TEST(sweep7_press_book_closes_at_the_rollover_and_saves) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    using Ev = goc::core::OrderSystem::NewsEvent;
    auto& orders = const_cast<goc::core::OrderSystem&>(w->orders());
    Ev don;
    don.type = 12;
    don.gang = 1;
    don.amount = 750;
    orders.book_news_event(don);
    Ev raid;
    raid.type = 8;
    raid.col = 12;
    raid.row = 13;
    raid.flag = 1;
    orders.book_news_event(raid);
    EXPECT_EQ(orders.news_events().size(), std::size_t{2});
    EXPECT(w->news_closed_events().empty());
    orders.close_news_week();
    EXPECT(orders.news_events().empty());
    EXPECT_EQ(w->news_closed_events().size(), std::size_t{2});
    Ev live;
    live.type = 14;
    live.col = 3;
    orders.book_news_event(live);
    const std::string tmp = goctest::temp_fixture("goc_savestate_v53_press");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT_EQ(w2->orders().news_events().size(), std::size_t{1});
    const auto& closed = w2->news_closed_events();
    EXPECT_EQ(closed.size(), std::size_t{2});
    if (closed.size() == 2) {
        EXPECT_EQ(closed[0].amount, 750);
        EXPECT(closed[1].col == 12 && closed[1].row == 13 && closed[1].flag == 1);
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}

// --- the +0x24 face word -----------------------------------
// The loader carries the M stream's bytes 34..39 (0x44CC60 L55-L69): every
// Scene1 gang person now has a stream face whose head indexes the 62-head
// catalog range.
GOC_TEST(regrade46_stream_face_bits_loaded) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int gang_people = 0, with_face = 0;
    for (const Entity& e : w->entities().all()) {
        if (e.kind != EntityKind::Person || e.raw_tag < 26 || e.raw_tag > 31) continue;
        ++gang_people;
        if (e.face_bits != 0) {
            ++with_face;
            EXPECT((e.face_bits & 0x3Fu) < 62u);
            EXPECT((e.face_bits & 0xFFFF0000u) == 0u);
            EXPECT(e.gender == 1 || e.gender == 2);
        }
    }
    std::printf("  gang persons %d, with a stream face %d\n", gang_people, with_face);
    EXPECT(gang_people > 0);
    EXPECT(with_face * 2 > gang_people);
}

// Mobile_init2 0x5A2CD0's roll: list[(r % n) & 0x3F], then hair/eyes/nose/
// mouth = r % the head's feat counts 4/3/2/5, bits 15-19 cleared; exactly
// five draws; no tables = no draws.
GOC_TEST(regrade46_mobile_init2_face_roll) {
    struct Seq final : goc::core::IRng {
        std::vector<std::uint32_t> v;
        std::size_t i = 0;
        std::uint32_t next_u32() override { return v[i++ % v.size()]; }
        void seed(std::uint32_t) override {}
    } rng;
    rng.v = {7, 5, 4, 3, 9};
    goc::core::PersonLookTables t;
    t.categories.resize(3);
    t.categories[2].male = {10, 11, 12};
    t.categories[2].female = {20};
    t.heads.resize(21);
    t.heads[11].feat_count = {1, 1, 2, 3, 4, 5};   // [2] nose 2, [3] eyes 3, [4] hair 4, [5] mouth 5
    Entity e;
    e.ethnic = 2;
    e.gender = 1;
    e.face_bits = 0x000F8000u | 0x01000000u;   // bits 15-19 drop, bit 24 stays
    EXPECT(goc::core::roll_mobile_face(e, t, rng));
    EXPECT_EQ(rng.i, std::size_t{5});
    // head = list[7 % 3 = 1] = 11; hair 5%4=1; eyes 4%3=1; nose 3%2=1; mouth 9%5=4
    const std::uint32_t want = 11u | (1u << 6) | (1u << 8) | (1u << 11) | (4u << 12) |
                               0x01000000u;
    EXPECT_EQ(e.face_bits, want);
    goc::core::PersonLookTables none;
    Entity f;
    EXPECT(!goc::core::roll_mobile_face(f, none, rng));
    EXPECT_EQ(rng.i, std::size_t{5});
}

// --- the printed headline is the rollover's selection --------------
// Retail builds the paper once. World state moving during the printed week
// (a docket filling, the books changing) must not change the frozen lead;
// GOCS v55 carries it across a load, where the digest is rebased empty.
GOC_TEST(sweep8_front_page_frozen_at_the_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = world_of("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_planning_enabled(false);
    w->set_ticks_per_week(60);
    EXPECT(w->news_front_page().empty());   // the opening paper composes
    int guard = 0;
    while (w->week() < 1 && ++guard < 4000) w->advance(0.05);
    EXPECT_EQ(w->week(), 1u);
    const goc::core::World::NewsLead fp = w->news_front_page();
    EXPECT(!fp.empty());
    const std::string tmp = goctest::temp_fixture("goc_savestate_v55_front");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    EXPECT(w2->news_front_page().headline == fp.headline);
    EXPECT(w2->news_front_page().subline == fp.subline);
    EXPECT(w2->news_front_page().subject_index1 == fp.subject_index1);
    EXPECT(w2->news_front_page().photos == fp.photos);
    // The load rebased the digest; a re-composition need not agree, the
    // stored selection is what the page reads.
    EXPECT_EQ(w2->news_digest().election_result, 0);
    std::filesystem::remove(tmp);
}
