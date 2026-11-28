// (2026-11-18), and .
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/xtx/gen_tables.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;

bool s38_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> s38_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

std::vector<Entity>& s38_people(goc::core::World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

std::size_t s38_first_ai_gang(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size() && g < 4; ++g)
        if (!w.gangs()[g].human && w.gangs()[g].active) return g;
    return SIZE_MAX;
}

// The first `n` live persons of gang g with tag `tag` (index + 1), or gang -1 for g < 0.
std::vector<std::uint32_t> s38_pick(goc::core::World& w, int g, std::uint8_t tag, std::size_t n) {
    std::vector<std::uint32_t> out;
    const auto& all = s38_people(w);
    for (std::size_t i = 0; i < all.size() && out.size() < n; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.custody) continue;
        if (g >= 0 ? (e.gang != g || e.raw_tag != tag) : (e.gang >= 0 || e.raw_tag != tag))
            continue;
        out.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    return out;
}

const CrimeEvent* s38_crime(const goc::core::World& w, std::uint32_t serial, CrimeState st) {
    for (const CrimeEvent& c : w.justice().crimes())
        if (c.serial == serial && c.state == st) return &c;
    return nullptr;
}

}  // namespace

// (.2): a held hood let go by his gang runs 0x668AD0 from his release
// callback 0x6F9300 (+0x84 low bits now 15). His solved police crime {man, co, civilian}
// loses him; the walk's index steps past the shifted co-suspect and makes the civilian (faction
// 15, as the man now) wanted. A state-7 copy with the old serial names him alone, with a
// guilty court record at the closing stage (timer 1), and the walk reaches that copy at the
// docket's tail, so he is wanted too. The ctor's serial is spent. The co-suspect keeps his gang
// (the copy's one suspect has no employer). Red before: the release left the crime as it was.
GOC_TEST(s38_sim26_held_mans_release_splits_his_open_crime) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = s38_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const auto hoods = s38_pick(*w, static_cast<int>(g), 29, 2);
    const auto civs = s38_pick(*w, -1, 16, 1);
    EXPECT(hoods.size() == 2 && civs.size() == 1);
    if (hoods.size() != 2 || civs.size() != 1) return;
    const std::uint32_t man = hoods[0], co = hoods[1], civ = civs[0];
    auto& all = s38_people(*w);
    all[man - 1].arrested = true;
    all[man - 1].custody = true;
    all[man - 1].wanted = false;
    all[civ - 1].wanted = false;
    all[co - 1].wanted = false;
    CrimeEvent c;
    c.serial = 990001;
    c.order_type = 0x18;
    c.state = CrimeState::Solved;
    c.owner = 0;
    c.suspicion = 77;
    c.gang = static_cast<int>(g);
    c.col = 10;
    c.row = 12;
    c.suspects = {man, co, civ};
    c.witnesses = {civ};
    c.investigator_skill = 90;
    w->justice().crimes_mutable().push_back(c);
    const std::size_t crimes0 = w->justice().crimes().size();
    const std::size_t cases0 = w->justice().court_cases().size();
    const std::uint32_t serial0 = w->justice().next_serial();

    w->dismiss(man - 1);

    const CrimeEvent* old_c = s38_crime(*w, 990001, CrimeState::Solved);
    EXPECT(old_c != nullptr);
    if (old_c) {
        std::printf("  old crime suspects %zu\n", old_c->suspects.size());
        EXPECT(old_c->suspects == (std::vector<std::uint32_t>{co, civ}));
    }
    const CrimeEvent* split = s38_crime(*w, 990001, CrimeState::Concluded);
    EXPECT(split != nullptr);
    EXPECT_EQ(w->justice().crimes().size(), crimes0 + 1);
    if (split) {
        EXPECT(split->suspects == (std::vector<std::uint32_t>{man}));
        EXPECT(split->witnesses.empty());
        EXPECT_EQ(split->gang, 15);
        EXPECT_EQ(split->suspicion, 77);
        EXPECT_EQ(split->order_type, 0x18);
        EXPECT_EQ(split->investigator_skill, -1);
        EXPECT_EQ(split->col, 10);
    }
    EXPECT_EQ(w->justice().court_cases().size(), cases0 + 1);
    if (w->justice().court_cases().size() == cases0 + 1) {
        const auto& cc = w->justice().court_cases().back();
        EXPECT_EQ(cc.crime_serial, 990001u);
        EXPECT_EQ(cc.state, 3);
        EXPECT_EQ(cc.timer, 1);
        EXPECT_EQ(cc.verdict, 2);
        EXPECT_EQ(cc.docket, 1);
    }
    EXPECT_EQ(w->justice().next_serial(), serial0 + 1);
    EXPECT(all[civ - 1].wanted);
    EXPECT(all[man - 1].wanted);
    EXPECT(!all[co - 1].wanted);
    EXPECT_EQ(all[co - 1].gang, static_cast<int>(g));
    EXPECT_EQ(all[man - 1].gang, -1);
}

// An in-court crime. The man leaves it, its court record (here in trial) closes guilty
// at stage 3 with timer 1, the crime takes state 7, and every employed suspect left on it loses
// his held bit and his gang (L404-L470). Red before: the record stayed in trial and both kept
// their gang.
GOC_TEST(s38_sim26_in_court_release_closes_the_case_and_frees_co_suspects) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = s38_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const auto hoods = s38_pick(*w, static_cast<int>(g), 29, 3);
    EXPECT_EQ(hoods.size(), static_cast<std::size_t>(3));
    if (hoods.size() != 3) return;
    auto& all = s38_people(*w);
    for (const std::uint32_t h : hoods) {
        all[h - 1].arrested = true;
        all[h - 1].custody = true;
    }
    CrimeEvent c;
    c.serial = 990002;
    c.state = CrimeState::InCourt;
    c.gang = static_cast<int>(g);
    c.suspects = {hoods[0], hoods[1], hoods[2]};
    w->justice().crimes_mutable().push_back(c);
    goc::core::CourtCase cc;
    cc.state = 1;
    cc.timer = 3;
    cc.crime_serial = 990002;
    w->justice().court_cases_mutable().push_back(cc);
    const std::size_t crimes0 = w->justice().crimes().size();

    w->dismiss(hoods[0] - 1);

    EXPECT_EQ(w->justice().crimes().size(), crimes0);
    const CrimeEvent* done = s38_crime(*w, 990002, CrimeState::Concluded);
    EXPECT(done != nullptr);
    if (done) EXPECT(done->suspects == (std::vector<std::uint32_t>{hoods[1], hoods[2]}));
    const auto& cases = w->justice().court_cases();
    const auto it = std::find_if(cases.begin(), cases.end(), [](const goc::core::CourtCase& r) {
        return r.crime_serial == 990002;
    });
    EXPECT(it != cases.end());
    if (it != cases.end()) {
        EXPECT_EQ(it->state, 3);
        EXPECT_EQ(it->timer, 1);
        EXPECT_EQ(it->verdict, 2);
    }
    for (const std::uint32_t h : hoods) EXPECT_EQ(all[h - 1].gang, -1);
    EXPECT(!all[hoods[1] - 1].arrested);
    EXPECT(!all[hoods[2] - 1].arrested);
    EXPECT(all[hoods[1] - 1].custody);   // still in the cells: only the gang let them go
}

// The callback runs only for a held man (+0x84 bit 7), and a lawyer keeps his faction
// bits (0x760170 never writes 15): suspects of his old gang are made wanted, a civilian is not.
GOC_TEST(s38_sim26_only_a_held_man_and_the_lawyers_faction) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = s38_first_ai_gang(*w);
    EXPECT(g != SIZE_MAX);
    if (g == SIZE_MAX) return;
    const auto hoods = s38_pick(*w, static_cast<int>(g), 29, 3);
    const auto civs = s38_pick(*w, -1, 16, 1);
    EXPECT(hoods.size() == 3 && civs.size() == 1);
    if (hoods.size() != 3 || civs.size() != 1) return;
    auto& all = s38_people(*w);
    // Not held: nothing moves.
    CrimeEvent c;
    c.serial = 990003;
    c.state = CrimeState::Pending;
    c.suspects = {hoods[0], civs[0]};
    w->justice().crimes_mutable().push_back(c);
    const std::size_t crimes0 = w->justice().crimes().size();
    w->dismiss(hoods[0] - 1);
    EXPECT_EQ(w->justice().crimes().size(), crimes0);
    const CrimeEvent* same = s38_crime(*w, 990003, CrimeState::Pending);
    EXPECT(same != nullptr);
    if (same) EXPECT_EQ(same->suspects.size(), static_cast<std::size_t>(2));
    // A held man made the gang's lawyer (tag 27): faction g at the call.
    const std::uint32_t law = hoods[1];
    all[law - 1].raw_tag = 27;
    all[law - 1].arrested = true;
    all[hoods[2] - 1].wanted = false;
    all[civs[0] - 1].wanted = false;
    CrimeEvent d;
    d.serial = 990004;
    d.state = CrimeState::Pending;
    d.suspects = {civs[0], hoods[2], law};
    w->justice().crimes_mutable().push_back(d);
    w->dismiss(law - 1);
    EXPECT(all[hoods[2] - 1].wanted);
    EXPECT(!all[civs[0] - 1].wanted);
    const CrimeEvent* split = s38_crime(*w, 990004, CrimeState::Concluded);
    EXPECT(split != nullptr);
    if (split) EXPECT_EQ(split->gang, static_cast<int>(g));
}

namespace {

// Scene1 with gang g's leader dead, its cash set, every hood's, lieutenant's and class-28
// head's book toward g neutral (hostility = fear = 128), loyalty 100, intelligence and
// organisation 0. Returns the rank-29 hoods (index + 1, store order); the lieutenants and the
// heads are not included (S45: 0x6D6DA0 puts the lieutenants in the pool too).
std::vector<std::uint32_t> s38_stage_survive(goc::core::World& w, std::size_t g,
                                             std::int64_t cash) {
    auto& all = s38_people(w);
    const std::uint32_t b1 = w.designated_boss_index1(g);
    if (b1 != 0) all[b1 - 1].alive = false;
    w.debug_set_gang_cash(g, cash);
    std::vector<std::uint32_t> hoods;
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        const bool head = e.raw_tag == 28 && e.type_index != 31 && e.source_section != 15;
        const bool lt = e.raw_tag == 28 && e.type_index == 31 && e.source_section != 15;
        if (e.raw_tag != 29 && !head && !lt) continue;
        e.attitude_hostility[g] = 128;
        e.attitude_fear[g] = 128;
        e.loyalty = 100;
        e.intelligence = 0;
        e.organisation = 0;
        if (e.raw_tag == 29) hoods.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    return hoods;
}

// S45: v194 is the pool's count after 0x6D6DA0 (0x6D1410 L354): the hoods, the lieutenants
// (rank 28, class 31) and the heads under them. The heads under no lieutenant walk after it
// (the +0x1BC walk). Returns {v194, the +0x1BC heads}.
std::pair<int, int> s38_pool(goc::core::World& w, std::size_t g) {
    const auto& all = s38_people(w);
    const auto lt = [&](std::uint32_t i1) {
        if (i1 == 0 || i1 > all.size()) return false;
        const Entity& e = all[i1 - 1];
        return e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
               e.raw_tag == 28 && e.type_index == 31 && e.source_section != 15 && !e.parked;
    };
    int pool = 0, free_heads = 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag == 29 || lt(static_cast<std::uint32_t>(i) + 1)) ++pool;
        else if (e.raw_tag == 28 && e.source_section != 15)
            (lt(e.crew_leader_index1) ? pool : free_heads) += 1;
    }
    return {pool, free_heads};
}

goc::core::CityGrid& s38_grid(goc::core::World& w) {
    return const_cast<goc::core::CityGrid&>(*w.grid());
}

int s38_heads(goc::core::World& w, std::size_t g) {
    int heads = 0;
    for (const Entity& e : s38_people(w))
        if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g) &&
            e.raw_tag == 28 && e.type_index != 31 && e.source_section != 15)
            ++heads;
    return heads;
}

// g1's first operational type-2 premises, handed to gang `to`.
bool s38_give_g1_premises(goc::core::World& w, int to) {
    for (goc::core::Cell& c : s38_grid(w).cells_mutable())
        if (c.premises && c.premises->owner_gang == 1 && c.type == 2 && c.premises->status == 0) {
            c.premises->owner_gang = static_cast<std::int8_t>(to);
            return true;
        }
    return false;
}

}  // namespace

// (.1): the survive path of 0x6D1410 with one successor. g3's leader dies
// behind passing gates. A hood of loyalty 200 (over Constants[126], 192) takes his release.
// The heir is the first maximum of intelligence + 4 * organisation (0x6D3810): the later of two
// tied men is passed over. The new command's book is the heir's, its own entry 106. The cash
// share is 100 * kept / the pool's count before the walks, which 0x6D6DA0 (L354) has filled
// with the lieutenants (S45, C26b: they stay with the successor as hoods). The old leader is
// deleted; the specialists are released by 0x6E01B0, and its scan leaves no racket of the
// code. Red before: the flat model picked the best stealth + intimidation + firearms among the
// lieutenants and kept everyone.
GOC_TEST(s38_sim16_first_successor_as_retail) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    EXPECT(!w->gangs()[g].human && w->gangs()[g].active);
    const std::uint32_t old_b1 = w->designated_boss_index1(g);
    EXPECT(old_b1 != 0);
    if (old_b1 == 0) return;
    auto hoods = s38_stage_survive(*w, g, 100000);
    EXPECT(hoods.size() >= 5);
    if (hoods.size() < 5) return;
    auto& all = s38_people(*w);
    const std::uint32_t rel = hoods[0], heir = hoods[1], tie = hoods[2];
    all[rel - 1].loyalty = 200;
    all[heir - 1].intelligence = 100;
    all[heir - 1].organisation = 50;   // 300
    all[tie - 1].intelligence = 200;
    all[tie - 1].organisation = 25;    // 300: not strictly greater
    all[heir - 1].attitude_hostility = {111, 122, 133, 144};
    std::vector<std::uint32_t> lts, specs;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.gang != static_cast<int>(g)) continue;
        if (e.raw_tag == 28 && e.type_index == 31) lts.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    if (w->gangs()[g].accountant_index1) specs.push_back(w->gangs()[g].accountant_index1);
    if (w->gangs()[g].attorney_index1) specs.push_back(w->gangs()[g].attorney_index1);
    const int heads = s38_heads(*w, g);
    const auto [v194, free_heads] = s38_pool(*w, g);   // S45
    const int kept = v194 + free_heads - 1 /*released*/ - 1 /*heir*/;
    const std::int64_t cash_want = 100000LL * (100 * kept / v194) / 100;
    std::printf("  pool %d, heads %d, lieutenants %zu, specialists %zu, kept %d -> cash %lld\n",
                v194, heads, lts.size(), specs.size(), kept, static_cast<long long>(cash_want));

    w->debug_run_succession();

    std::printf("  cash after %lld\n", static_cast<long long>(w->gangs()[g].cash));
    EXPECT(w->gangs()[g].active);
    EXPECT_EQ(w->designated_boss_index1(g), heir);
    EXPECT_EQ(all[heir - 1].raw_tag, 31);
    EXPECT_EQ(all[heir - 1].gang, static_cast<int>(g));
    EXPECT_EQ(all[tie - 1].gang, static_cast<int>(g));
    EXPECT_EQ(all[rel - 1].gang, -1);
    EXPECT(all[old_b1 - 1].kind != EntityKind::Person);
    EXPECT_EQ(w->gangs()[g].cash, cash_want);
    EXPECT_EQ(w->gangs()[g].hostility[0], 111);
    EXPECT_EQ(w->gangs()[g].hostility[2], 133);
    EXPECT_EQ(w->gangs()[g].hostility[3], 106);
    for (const std::uint32_t l : lts) {   // S45: in the pool, kept as hoods
        EXPECT_EQ(all[l - 1].gang, static_cast<int>(g));
        EXPECT_EQ(static_cast<int>(all[l - 1].raw_tag), 29);
    }
    for (const std::uint32_t s : specs) EXPECT_EQ(all[s - 1].gang, -1);
    EXPECT_EQ(w->gangs()[g].accountant_index1, 0u);
    EXPECT_EQ(s38_heads(*w, g), 0);   // each head was made a hood of the pool
    int rackets = 0;
    for (const goc::core::Cell& c : w->grid()->cells())
        if (c.racket_gang == static_cast<int>(g)) ++rackets;
    EXPECT_EQ(rackets, 0);
}

// Slots 1 and 2 closed, g3 survives: its own slot and both closed ones are free (var_6C 3), so
// a man whose hostility - fear toward g3 is over 64 splits off. The first successor takes slot
// 3; the first free byte is then 1, and retail builds the second at 1 + 1 = 2, which is free:
// it is built there, not at 1. A second premises is its HQ; it takes the split men and the
// rest of the cash. Red before: one successor, and slot 2 stayed closed.
GOC_TEST(s38_sim16_second_successor_takes_the_slot_after_the_free_byte) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    EXPECT(w->gangs()[0].human);
    EXPECT(s38_give_g1_premises(*w, 3));
    w->debug_set_gang_active(1, false);
    w->debug_set_gang_active(2, false);
    auto hoods = s38_stage_survive(*w, g, 100000);
    EXPECT(hoods.size() >= 5);
    if (hoods.size() < 5) return;
    auto& all = s38_people(*w);
    const std::uint32_t heir1 = hoods[0], heir2 = hoods[1], split = hoods[2];
    all[heir1 - 1].intelligence = 250;
    for (const std::uint32_t s : {heir2, split}) {
        all[s - 1].attitude_hostility[g] = 200;
        all[s - 1].attitude_fear[g] = 100;   // 100 over 64
    }
    all[heir2 - 1].organisation = 200;
    const std::int64_t cash0 = 100000;
    const auto [v194, free_heads] = s38_pool(*w, g);   // S45
    const int kept = v194 + free_heads - 2 /*split off*/ - 1 /*heir*/;
    const std::int64_t cash1 = cash0 * (100 * kept / v194) / 100;

    w->debug_run_succession();

    std::printf("  slots active: %d %d %d %d\n", w->gangs()[0].active ? 1 : 0,
                w->gangs()[1].active ? 1 : 0, w->gangs()[2].active ? 1 : 0,
                w->gangs()[3].active ? 1 : 0);
    EXPECT(w->gangs()[3].active);
    EXPECT(w->gangs()[2].active);
    EXPECT(!w->gangs()[1].active);
    EXPECT_EQ(w->designated_boss_index1(3), heir1);
    EXPECT_EQ(w->designated_boss_index1(2), heir2);
    EXPECT_EQ(all[split - 1].gang, 2);
    EXPECT_EQ(all[heir2 - 1].raw_tag, 31);
    EXPECT_EQ(w->gangs()[3].cash, cash1);
    EXPECT_EQ(w->gangs()[2].cash, cash0 - cash1);
    EXPECT_EQ(w->gangs()[2].hostility[2], 106);
    const goc::core::Cell* hq2 = w->grid()->at(static_cast<std::uint32_t>(w->gangs()[2].hq_col),
                                               static_cast<std::uint32_t>(w->gangs()[2].hq_row));
    EXPECT(hq2 && hq2->premises && hq2->premises->owner_gang == 2);
}

// Slot 1 closed only: the first successor takes slot 3, the first free byte is 1, and
// retail's slot 1 + 1 = 2 is a live gang's (its command would be orphaned). CHOICE (main's
// ruling): the no-build branch, so the split men take their release and slot 2 keeps its
// leader.
GOC_TEST(s38_sim16_second_successor_that_would_orphan_a_gang_is_not_built) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s38_scene1();
    EXPECT(w.has_value());
    if (!w || !w->grid()) return;
    w->debug_skip_opening_plan();
    const std::size_t g = 3;
    EXPECT(s38_give_g1_premises(*w, 3));
    w->debug_set_gang_active(1, false);
    const std::uint32_t boss2 = w->designated_boss_index1(2);
    auto hoods = s38_stage_survive(*w, g, 100000);
    EXPECT(hoods.size() >= 5);
    if (hoods.size() < 5) return;
    auto& all = s38_people(*w);
    const std::uint32_t heir2 = hoods[1], split = hoods[2];
    for (const std::uint32_t s : {heir2, split}) {
        all[s - 1].attitude_hostility[g] = 200;
        all[s - 1].attitude_fear[g] = 100;
    }

    w->debug_run_succession();

    EXPECT(w->gangs()[3].active);
    EXPECT(w->gangs()[2].active);
    EXPECT(!w->gangs()[1].active);
    EXPECT_EQ(w->designated_boss_index1(2), boss2);
    EXPECT_EQ(all[heir2 - 1].gang, -1);
    EXPECT_EQ(all[split - 1].gang, -1);
}

namespace {

const goc::data::HoodsTable* s38_hoods() {
    static std::optional<goc::data::HoodsTable> t = [] {
        std::error_code ec;
        const fs::path p = fs::path(GOC_GAME_ROOT) / "Data" / "Hoods.xtx";
        if (!fs::is_regular_file(p, ec)) return std::optional<goc::data::HoodsTable>{};
        return goc::data::HoodsTable::load(p.string());
    }();
    return t ? &*t : nullptr;
}

int s38_used(const goc::core::World& w) {
    int n = 0;
    for (const std::uint8_t f : w.hoods_used()) n += f ? 1 : 0;
    return n;
}

// Scene1 with the Hoods table, two of its ten L5 hoods dead, run to the first rollover.
std::optional<goc::core::World> s38_two_l5_deaths(std::vector<std::uint32_t>& dead, int& used0) {
    auto w = s38_scene1();
    if (!w || !w->grid() || !s38_hoods()) return std::nullopt;
    w->set_hoods_table(s38_hoods());
    w->debug_skip_opening_plan();
    w->set_ticks_per_week(200);
    w->scheduler().set_speed_level(0);
    if (w->hood_list().size() != 10) return std::nullopt;
    auto& all = s38_people(*w);
    dead = {w->hood_list()[0], w->hood_list()[1]};
    for (const std::uint32_t i1 : dead) all[i1 - 1].alive = false;
    used0 = s38_used(*w);
    int guard = 0;
    while (w->week() == 0 && ++guard < 100000) w->advance(0.002);
    return w;
}

}  // namespace

// (.3; C18c): two L5 hoods die; at the rollover the supply's head 0x661160
// L225-L265 tops city+0x64 up to 10 with two hoods minted from unused Hoods.xtx records
// (0x6A24C0: the record's identity, used byte set). Each is placed at the mint (0x5D1FB0's
// 0x606FF0(9) home and 0x606DC0 building cell), stands with no gang, and is on no hire list
// and not on the reserve. Red before: the list stayed at 8 and no record was used.
GOC_TEST(s38_sim25_two_dead_l5_hoods_are_topped_up_at_the_rollover) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<std::uint32_t> dead;
    int used0 = 0;
    auto w = s38_two_l5_deaths(dead, used0);
    EXPECT(w.has_value());
    if (!w) return;
    const auto& list = w->hood_list();
    std::printf("  hood list %zu, minted %zu, records used %d -> %d\n", list.size(),
                w->hood_mints().size(), used0, s38_used(*w));
    EXPECT_EQ(list.size(), static_cast<std::size_t>(10));
    EXPECT_EQ(w->hood_mints().size(), static_cast<std::size_t>(2));
    EXPECT_EQ(s38_used(*w), used0 + 2);
    for (const std::uint32_t d : dead)
        EXPECT(std::find(list.begin(), list.end(), d) == list.end());
    const auto& all = w->entities().all();
    for (const std::uint32_t i1 : w->hood_mints()) {
        EXPECT(i1 > 0 && i1 <= all.size());
        if (i1 == 0 || i1 > all.size()) continue;
        const Entity& e = all[i1 - 1];
        EXPECT(std::find(list.begin(), list.end(), i1) != list.end());
        EXPECT(e.kind == EntityKind::Person && e.alive);
        EXPECT_EQ(e.raw_tag, 29);
        EXPECT_EQ(e.gang, -1);
        EXPECT(e.has_home);
        const goc::core::Cell* home = w->grid()->at(e.home_col, e.home_row);
        EXPECT(home && home->type == 9);
        EXPECT(std::find(w->reserve_list().begin(), w->reserve_list().end(), i1) ==
               w->reserve_list().end());
        for (std::size_t g = 0; g < 4; ++g) {
            const auto& rl = w->recruit_list(g);
            EXPECT(std::find(rl.begin(), rl.end(), i1) == rl.end());
        }
        // The identity is one record's (its used byte now set).
        bool matched = false;
        for (std::size_t r = 0; r < s38_hoods()->size(); ++r) {
            const auto& rec = s38_hoods()->record(r);
            if (w->hoods_used()[r] && rec.intelligence == e.intelligence &&
                rec.first_idx == e.first_name && rec.second_idx == e.second_name &&
                rec.nick_idx == e.nick_name && rec.ethnic == e.ethnic)
                matched = true;
        }
        EXPECT(matched);
        EXPECT_EQ(e.attitude_hostility[1], 128);
        EXPECT_EQ(e.loyalty, 0x80);
        std::printf("  minted idx1 %u at (%u,%u), home (%u,%u)\n", i1,
                    static_cast<unsigned>(e.fine_col), static_cast<unsigned>(e.fine_row),
                    static_cast<unsigned>(e.home_col), static_cast<unsigned>(e.home_row));
    }
}

// GOCS v78: the minted hoods ride the runtime persons and the v78 tail names them, so
// a reload rebuilds the same list (L5 survivors, then the mints) with the same men on it and
// the same used records, and its next top-up has nothing to mint. A v75 image of the same
// game loads with an empty tail: the list is the L5 survivors alone.
GOC_TEST(s38_sim25_minted_hoods_ride_the_save) {
    if (!s38_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    std::vector<std::uint32_t> dead;
    int used0 = 0;
    auto w = s38_two_l5_deaths(dead, used0);
    EXPECT(w.has_value());
    if (!w) return;
    const std::vector<std::uint32_t> list0 = w->hood_list();
    const std::vector<std::uint32_t> mints0 = w->hood_mints();
    EXPECT_EQ(mints0.size(), static_cast<std::size_t>(2));
    if (mints0.size() != 2) return;
    const Entity m0 = w->entities().all()[mints0[0] - 1];
    const std::string tmp = goctest::temp_fixture("goc_s38_v78_mints");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = s38_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        w2->set_hoods_table(s38_hoods());
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        EXPECT(w2->hood_list() == list0);
        EXPECT(w2->hood_mints() == mints0);
        EXPECT_EQ(s38_used(*w2), used0 + 2);
        const Entity& m = w2->entities().all()[mints0[0] - 1];
        EXPECT_EQ(m.intelligence, m0.intelligence);
        EXPECT_EQ(m.first_name, m0.first_name);
        EXPECT_EQ(m.fine_col, m0.fine_col);
        EXPECT_EQ(m.raw_tag, 29);
        EXPECT_EQ(m.gang, -1);
        // The next week's top-up finds the list full.
        int guard = 0;
        const std::uint32_t wk = w2->week();
        while (w2->week() == wk && ++guard < 100000) w2->advance(0.002);
        EXPECT_EQ(w2->hood_mints().size(), static_cast<std::size_t>(2));
        EXPECT_EQ(s38_used(*w2), used0 + 2);
    }
    {
        std::ifstream f(tmp, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 75));
        std::ofstream o(tmp, std::ios::binary);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    {
        auto w3 = s38_scene1();
        EXPECT(w3.has_value());
        if (!w3) return;
        w3->set_hoods_table(s38_hoods());
        EXPECT(goc::core::load_world_state(*w3, "Scene1", tmp));
        EXPECT(w3->hood_mints().empty());
        EXPECT_EQ(w3->hood_list().size(), static_cast<std::size_t>(8));
    }
    std::error_code ec;
    fs::remove(tmp, ec);
}
