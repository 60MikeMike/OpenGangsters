// The D.A. bribe's marks (0x75F940), the walk-out's record on the
// Deaths report (0x460300), the event book's type-2 node (0x4386E0), the prisoner
// record's report state, and their GOCS v58 tail.
#include <algorithm>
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
#include "game/target_gate.h"
#include "test_framework.h"

namespace fs = std::filesystem;

namespace {
using Bytes = std::vector<std::uint8_t>;
bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}
std::optional<goc::core::World> scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}
std::size_t human_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return g;
    return 0;
}
// A case against the human gang with a D.A., two witnesses and two jurors drawn from
// the civilians. Returns the D.A.'s index + 1.
struct Staged {
    std::uint32_t da1 = 0, w1 = 0, w2 = 0, j1 = 0, j2 = 0;
};
Staged stage_case(goc::core::World& w, std::size_t human) {
    Staged s;
    auto& all = w.entities_mutable().all_mutable();
    std::uint32_t suspect1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto idx1 = static_cast<std::uint32_t>(i) + 1;
        auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (!s.da1 && e.raw_tag == 22) s.da1 = idx1;
        if (!suspect1 && e.gang == static_cast<int>(human)) suspect1 = idx1;
        if (e.raw_tag == 16 && e.gang < 0) {
            if (!s.w1) s.w1 = idx1;
            else if (!s.w2) s.w2 = idx1;
            else if (!s.j1) s.j1 = idx1;
            else if (!s.j2) s.j2 = idx1;
        }
    }
    goc::core::CrimeEvent c;
    c.gang = static_cast<int>(human);
    c.state = goc::core::CrimeState::InCourt;
    c.attorney_index1 = s.da1;
    c.suspects = {suspect1};
    c.witnesses = {s.w1, s.w2};
    c.jurors = {s.j1, s.j2};
    w.justice().crimes_mutable().push_back(c);
    return s;
}
}  // namespace

// 0x75F940 case 0x16: a D.A. with a case marks his witnesses and jurors for the
// first gang with a perpetrator on it, pays, and moves no favour.
GOC_TEST(b24_da_bribe_marks_the_case_lists) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    const Staged s = stage_case(*w, human);
    EXPECT(s.da1 && s.w1 && s.w2 && s.j1 && s.j2);
    if (!(s.da1 && s.w1 && s.w2 && s.j1 && s.j2)) return;
    auto& all = w->entities_mutable().all_mutable();
    const auto bit = static_cast<std::uint8_t>(1u << human);
    all[s.w1 - 1].identity_known_mask = 0;
    all[s.j1 - 1].identity_known_mask = 0;
    all[s.j1 - 1].official_favor[human] = 90;
    all[s.da1 - 1].official_favor[human] = 80;
    w->debug_set_gang_cash(human, 1000000);
    const std::int64_t cash0 = w->gangs()[human].cash;
    const int q = w->bribe_official_quote(human, goc::core::World::BribeTarget::DA);
    EXPECT(w->bribe_official(human, goc::core::World::BribeTarget::DA, s.da1));
    EXPECT_EQ(w->gangs()[human].cash, cash0 - q);
    const auto mark = static_cast<int>(human) + 1;
    EXPECT_EQ(static_cast<int>(all[s.w1 - 1].case_witness_mark), mark);
    EXPECT_EQ(static_cast<int>(all[s.w2 - 1].case_witness_mark), mark);
    EXPECT_EQ(static_cast<int>(all[s.j1 - 1].case_juror_mark), mark);
    EXPECT_EQ(static_cast<int>(all[s.j1 - 1].case_witness_mark), 0);
    // Retail's reveal is that field: the identity bit and the favours do not move.
    EXPECT(!(all[s.w1 - 1].identity_known_mask & bit));
    EXPECT_EQ(static_cast<int>(all[s.j1 - 1].official_favor[human]), 90);
    EXPECT_EQ(static_cast<int>(all[s.da1 - 1].official_favor[human]), 80);
    // 0x70C6D0: the marked witness can now be picked on the map.
    EXPECT(goc::game::stage_person_ok(all[s.w1 - 1], static_cast<int>(human)));
    // Another D.A. has no case: the favour arm, on him alone.
    std::uint32_t other1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].raw_tag == 22 && i + 1 != s.da1) {
            other1 = static_cast<std::uint32_t>(i) + 1;
            break;
        }
    EXPECT(other1 != 0);
    if (other1) {
        all[other1 - 1].official_favor[human] = 100;
        EXPECT(w->bribe_official(human, goc::core::World::BribeTarget::DA, other1));
        EXPECT_EQ(static_cast<int>(all[other1 - 1].official_favor[human]), 50);
    }
}

// The v58 tail carries every new byte, and the seen log empties with the event book.
GOC_TEST(b24_gocs_v58_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    const Staged s = stage_case(*w, human);
    w->debug_set_gang_cash(human, 1000000);
    EXPECT(w->bribe_official(human, goc::core::World::BribeTarget::DA, s.da1));
    auto& all = w->entities_mutable().all_mutable();
    std::size_t rival_man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && rival_man == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive && all[i].gang >= 0 &&
            all[i].gang != static_cast<int>(human) && all[i].raw_tag == 29)
            rival_man = i;
    EXPECT(rival_man != SIZE_MAX);
    if (rival_man == SIZE_MAX) return;
    all[s.w2 - 1].deserted_gang = 2;
    w->orders().book_seen_rival(s.w1, static_cast<std::uint32_t>(rival_man) + 1, 12, 34);
    goc::core::Abduction ab;
    ab.captor_index1 = s.da1;
    ab.captive_index1 = static_cast<std::uint32_t>(rival_man) + 1;
    ab.status = 1;
    ab.talked = true;
    ab.progress = 9;
    ab.read = true;
    ab.read_cursor = 1;
    ab.told_persons = {s.w1, s.w2};
    ab.told_cells.emplace_back(std::uint16_t{7}, std::uint16_t{8});
    w->orders().abductions_mutable().push_back(ab);

    const std::string tmp = goctest::temp_fixture("goc_b24_v58");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = scene1();
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& a2 = w2->entities().all();
    EXPECT_EQ(static_cast<int>(a2[s.w1 - 1].case_witness_mark), static_cast<int>(human) + 1);
    EXPECT_EQ(static_cast<int>(a2[s.j1 - 1].case_juror_mark), static_cast<int>(human) + 1);
    EXPECT_EQ(static_cast<int>(a2[s.w2 - 1].deserted_gang), 2);
    EXPECT_EQ(w2->orders().seen_rival_log().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w2->orders().seen_rival_log()[0].col), 12);
    bool found = false;
    for (const auto& b : w2->orders().abductions())
        if (b.progress == 9) {
            found = true;
            EXPECT_EQ(static_cast<int>(b.status), 1);
            EXPECT(b.talked && b.read);
            EXPECT_EQ(b.read_cursor, 1);
            EXPECT_EQ(b.told_persons.size(), std::size_t{2});
            EXPECT_EQ(b.told_cells.size(), std::size_t{1});
        }
    EXPECT(found);
}

// 0x460300 L201-206: the walk-out is recorded, so 0x4ADD10 can print "(DESERTED)".
GOC_TEST(b24_walkout_records_the_gang_it_left) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t man = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && man == SIZE_MAX; ++i)
        if (all[i].kind == goc::core::EntityKind::Person && all[i].alive &&
            all[i].gang == static_cast<int>(human) && all[i].raw_tag == 29)
            man = i;
    EXPECT(man != SIZE_MAX);
    if (man == SIZE_MAX) return;
    EXPECT_EQ(static_cast<int>(all[man].deserted_gang), -1);
    all[man].wage = 1;
    all[man].loyalty = 0;
    w->debug_run_weekly_crew_morale();
    EXPECT_EQ(all[man].gang, -1);
    EXPECT_EQ(static_cast<int>(all[man].deserted_gang), static_cast<int>(human));
}

// A closed record outlives the per-tick abduction upkeep: the card still reads
// "(Killed)" / "(Released)" until the rollover.
GOC_TEST(b24_closed_prisoner_record_stays_until_the_rollover) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t human = human_of(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::uint32_t captor1 = 0, captive1 = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (!captor1 && e.gang == static_cast<int>(human) && e.raw_tag == 28)
            captor1 = static_cast<std::uint32_t>(i) + 1;
        if (!captive1 && e.gang >= 0 && e.gang != static_cast<int>(human) && e.raw_tag == 29)
            captive1 = static_cast<std::uint32_t>(i) + 1;
    }
    EXPECT(captor1 != 0 && captive1 != 0);
    if (!captor1 || !captive1) return;
    goc::core::Abduction ab;
    ab.captor_index1 = captor1;
    ab.captive_index1 = captive1;
    ab.held = true;
    w->orders().abductions_mutable().push_back(ab);
    EXPECT(w->set_prisoner_action(0, goc::core::kPrisonerKill, human));
    w->debug_run_ticks(4);
    EXPECT_EQ(w->orders().abductions().size(), std::size_t{1});
    EXPECT_EQ(static_cast<int>(w->orders().abductions()[0].status), 2);
    w->debug_run_weekly_knowledge();
    EXPECT(w->orders().abductions().empty());
}
