// (wave 46): CONSTABLE-CUFF-SOLVE.
//  - The street escort's cuff and station bank solve nothing: the bank is the tag-18 squad's
//    goal 32 (0x746950 case 3): the custody append and the police docket's press record
//    (0x578A30 -> 0x438C80, @0x746FA8 / @0x746FB9).
//  - A police crime is solved by its investigation squad's weekly (0x7425E0's goal-33 arm,
//    @0x742FE4-@0x74325F): the witness loop (0x723BB0, value / 5), the roll value + rand % 50
//    + squad +0x70 > 300 with a witness left, the +0x28 refill (0x724750), the out-of-time
//    drop at +0x28 == 0; a cop murder's suspects take +4 on the +0xA0 low five bits.
//  - +0x28 (CrimeEvent::grace) counts down at 0x723FC0's end in every state the docket hands
//    it (a pending crime wraps at 0); state 4 waits for an arrest inside it (case 4).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::JusticeSystem;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::data::CrimeTable> h1_crime_table() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

// A scripted rand: every draw is `v` (below(n) = v % n for a small v).
class H1FixedRng final : public goc::core::IRng {
public:
    explicit H1FixedRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override { return v_; }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t v_;
};

class H1CountingRng final : public goc::core::IRng {
public:
    explicit H1CountingRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override {
        ++draws;
        return v_;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t v_;
};

std::size_t h1_person(EntityStore& ents, std::uint8_t tag, int gang) {
    Entity e;
    e.id = 0xA1000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.loyalty = 250;
    e.fine_col = 40;
    e.fine_row = 40;
    ents.add(e);
    return ents.size() - 1;
}

std::uint32_t i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

CrimeEvent h1_crime(JusticeSystem& js, int kind, CrimeState st, std::size_t suspect) {
    CrimeEvent c;
    c.serial = js.next_serial();
    js.set_next_serial(c.serial + 1);
    c.order_type = static_cast<std::uint8_t>(kind);
    c.state = st;
    c.owner = 0;
    c.gang = 0;
    c.col = 40;
    c.row = 40;
    c.suspects.push_back(i1(suspect));
    return c;
}

const CrimeEvent* h1_find(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

}  // namespace

// 0x7425E0 goal 33: two neutral witnesses (hostility 128 = fear 128, squad +0x70 255): slot 0
// goes (255 >> 2 + 0 > 0; value 1000 -> 800 -> 160), the shift brings slot 1 to 0 and the walk
// ends; one is left, so the roll 160 + 0 + 255 > 300 solves it. +0x28 := the kill row's 8, and
// 0x723FC0 case 4 then seats the default jury, marks the free suspect wanted, waits (nobody
// held) and steps +0x28 to 7.
GOC_TEST(h1_squad_roll_solves_with_a_witness_left) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t crook = h1_person(ents, 29, 0);
    const std::size_t w0 = h1_person(ents, 16, -1);
    const std::size_t w1 = h1_person(ents, 16, -1);
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent c = h1_crime(js, 26, CrimeState::Pending, crook);
    c.suspicion = 1000;
    c.grace = 5;
    c.witnesses = {i1(w0), i1(w1)};
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    EXPECT(js.assign_investigator(serial, 255));
    H1FixedRng rng(0);
    const auto r = js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = h1_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    std::printf("  state %d value %d witnesses %zu grace %d squad_solved %d\n",
                static_cast<int>(got->state), got->suspicion, got->witnesses.size(),
                got->grace, r.squad_solved);
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(got->suspicion, 160);
    EXPECT_EQ(got->witnesses.size(), std::size_t{1});
    EXPECT_EQ(got->witnesses.front(), i1(w1));
    EXPECT_EQ(got->grace, 7);
    EXPECT_EQ(r.squad_solved, 1);
    EXPECT(ents.all()[crook].wanted);
}

// The roll fails (value too low) and the window is not spent: the crime stays under
// investigation and +0x28 steps down; at 0 the squad drops it "no more time for
// investigation" before the step. With no witness left no rand is drawn (@0x74310D).
GOC_TEST(h1_squad_drops_when_the_window_is_spent) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t crook = h1_person(ents, 29, 0);
    const std::size_t w0 = h1_person(ents, 16, -1);
    // A witness who fears gang 0 stays on the list (255 >> 2 + 0 - 200 <= 0).
    ents.all_mutable()[w0].attitude_hostility[0] = 0;
    ents.all_mutable()[w0].attitude_fear[0] = 200;
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent c = h1_crime(js, 18, CrimeState::Pending, crook);
    c.suspicion = 20;
    c.grace = 1;
    c.witnesses = {i1(w0)};
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    CrimeEvent bare = h1_crime(js, 18, CrimeState::Pending, crook);
    bare.suspicion = 20;
    bare.grace = 1;
    const std::uint32_t bare_serial = bare.serial;
    js.crimes_mutable().push_back(bare);
    EXPECT(js.assign_investigator(serial, 255));
    EXPECT(js.assign_investigator(bare_serial, 255));
    H1CountingRng rng(0);
    js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = h1_find(js, serial);
    const CrimeEvent* got_bare = h1_find(js, bare_serial);
    EXPECT(got != nullptr && got_bare != nullptr);
    if (!got || !got_bare) return;
    // 20 + 0 + 255 = 275, not above 300: the witness is kept, the window steps 1 -> 0.
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Investigating));
    EXPECT_EQ(got->witnesses.size(), std::size_t{1});
    EXPECT_EQ(got->suspicion, 20);
    EXPECT_EQ(got->grace, 0);
    EXPECT_EQ(static_cast<int>(got_bare->state), static_cast<int>(CrimeState::Investigating));
    // The bare crime draws nothing: the same weekly over it alone draws one fewer.
    {
        JusticeSystem js2;
        js2.set_crime_table(&*ct);
        CrimeEvent b2 = h1_crime(js2, 18, CrimeState::Pending, crook);
        b2.suspicion = 20;
        b2.grace = 1;
        const std::uint32_t s2 = b2.serial;
        js2.crimes_mutable().push_back(b2);
        EXPECT(js2.assign_investigator(s2, 255));
        H1CountingRng rng2(0);
        js2.weekly_tick(ents, nullptr, rng2);
        EXPECT_EQ(rng.draws - rng2.draws, 1);
    }
    js.weekly_tick(ents, nullptr, rng);
    got = h1_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Dropped));
    EXPECT_EQ(got->investigator_skill, -1);
}

// 0x723FC0 LABEL_143 in state 1: the byte steps down every weekly and wraps at 0.
GOC_TEST(h1_pending_window_counts_down_and_wraps) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t crook = h1_person(ents, 29, 0);
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent c = h1_crime(js, 18, CrimeState::Pending, crook);
    c.grace = js.crime_window(18);
    EXPECT_EQ(c.grace, 2);   // Crime row 18 (extort), investigation 2 (0x722DF0)
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    goc::core::DefaultRng rng(7);
    const int expect[3] = {1, 0, 255};
    for (int k = 0; k < 3; ++k) {
        js.weekly_tick(ents, nullptr, rng);
        const CrimeEvent* got = h1_find(js, serial);
        EXPECT(got != nullptr);
        if (!got) return;
        EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Pending));
        EXPECT_EQ(got->grace, expect[k]);
    }
}

// 0x723FC0 case 4: a solved crime with nobody held waits inside its +0x28 window with its
// suspects wanted, goes to court the week one is held (and +0x28 := the row's byte), and with
// the byte spent drops "couldn't arrest anoyone".
GOC_TEST(h1_solved_waits_for_an_arrest_inside_its_window) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t crook = h1_person(ents, 29, 0);
    const std::size_t lone = h1_person(ents, 29, 1);
    h1_person(ents, 21, -1);   // a judge
    h1_person(ents, 22, -1);   // an attorney
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent c = h1_crime(js, 26, CrimeState::Solved, crook);
    c.suspicion = 100;
    c.grace = 3;
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    CrimeEvent spent = h1_crime(js, 26, CrimeState::Solved, lone);
    spent.suspicion = 100;
    spent.grace = 0;
    const std::uint32_t spent_serial = spent.serial;
    js.crimes_mutable().push_back(spent);
    goc::core::DefaultRng rng(11);
    js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = h1_find(js, serial);
    const CrimeEvent* got_spent = h1_find(js, spent_serial);
    EXPECT(got != nullptr && got_spent != nullptr);
    if (!got || !got_spent) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(got->grace, 2);
    EXPECT(ents.all()[crook].wanted);
    EXPECT_EQ(static_cast<int>(got_spent->state), static_cast<int>(CrimeState::Dropped));
    // He is held: the next weekly opens court and refills the window (8, then the step).
    ents.all_mutable()[crook].arrested = true;
    ents.all_mutable()[crook].custody = true;
    const auto r = js.weekly_tick(ents, nullptr, rng);
    got = h1_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::InCourt));
    EXPECT_EQ(r.to_court, 1);
    EXPECT_EQ(got->grace, 7);
}

// @0x743194-@0x7431EB: a solved murder of a constable gives each suspect +4 on the +0xA0 low
// five bits, wrapping (30 + 4 -> 2), the high three bits kept.
GOC_TEST(h1_squad_solve_of_a_cop_murder_adds_four) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t crook = h1_person(ents, 29, 0);
    const std::size_t mate = h1_person(ents, 29, 0);
    const std::size_t cop = h1_person(ents, 17, -1);
    const std::size_t w0 = h1_person(ents, 16, -1);
    ents.all_mutable()[w0].attitude_hostility[0] = 0;
    ents.all_mutable()[w0].attitude_fear[0] = 255;
    ents.all_mutable()[crook].cop_kills = 0x20 | 3;
    ents.all_mutable()[mate].cop_kills = 30;
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent c = h1_crime(js, 26, CrimeState::Pending, crook);
    c.suspects.push_back(i1(mate));
    c.victim_index1 = i1(cop);
    c.suspicion = 400;
    c.grace = 5;
    c.witnesses = {i1(w0)};
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    EXPECT(js.assign_investigator(serial, 100));
    H1FixedRng rng(0);
    js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = h1_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(static_cast<int>(ents.all()[crook].cop_kills), 0x20 | 7);
    EXPECT_EQ(static_cast<int>(ents.all()[mate].cop_kills), 2);
}

// The live street path (justice_live_arrest_convicts_end_to_end's set-up): the alert's
// constable cuffs and banks the man; his crime stays Pending (no cuff solve) and the bank
// books the police docket's press record on it (0x746950 case 3).
GOC_TEST(h1_street_cuff_solves_nothing_and_banks_the_police_press) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = h1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    w.set_crime_table(&*ct);
    EXPECT(w.load(secs));
    auto& ents = const_cast<EntityStore&>(w.entities());
    auto& all = ents.all_mutable();
    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    int human_g = 0;
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) { human_g = static_cast<int>(g); break; }
    Entity hood;
    hood.id = 0xA1EE0000u + static_cast<std::uint32_t>(ents.size());
    hood.kind = EntityKind::Person;
    hood.raw_tag = 29;
    hood.source_section = 0xFF;
    hood.gang = human_g;
    hood.loyalty = 250;
    ents.add(hood);
    const std::size_t crook = ents.size() - 1;
    auto& all2 = ents.all_mutable();
    auto& mv = w.movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(all2[cop].fine_col + dx, all2[cop].fine_row + dy)) {
                    all2[crook].fine_col = static_cast<std::uint16_t>(all2[cop].fine_col + dx);
                    all2[crook].fine_row = static_cast<std::uint16_t>(all2[cop].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    w.set_ticks_per_week(400);
    w.scheduler().set_speed_level(0);
    {
        const std::uint32_t wk_start = w.week();
        int warm = 0;
        while (w.week() == wk_start && ++warm < 40000) w.advance(0.002);
    }
    goc::core::DefaultRng rng(20261127);
    auto& all3 = ents.all_mutable();
    const std::uint32_t serial = w.justice().file_crime(
        0x1A, ents, crook, 0, all3[crook].fine_col, all3[crook].fine_row, w.grid(), rng);
    EXPECT(serial != 0);
    {
        goc::core::CrimeAlert al;
        al.col = all3[crook].fine_col;
        al.row = all3[crook].fine_row;
        al.perp_index1 = i1(crook);
        w.justice().alerts().push_back(al);
    }
    const std::uint32_t wk = w.week();
    int guard = 0;
    while (!ents.all()[crook].custody && w.week() == wk && ++guard < 20000) w.advance(0.002);
    std::printf("  custody=%d after %d slices (week +%u)\n", ents.all()[crook].custody ? 1 : 0,
                guard, w.week() - wk);
    EXPECT(ents.all()[crook].custody);
    if (!ents.all()[crook].custody) return;
    const CrimeEvent* got = h1_find(w.justice(), serial);
    EXPECT(got != nullptr);
    if (!got) return;
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Pending));
    bool booked = false;
    for (const auto& a : w.justice().news_arrests())
        if (a.person_index1 == i1(crook) && a.crime_serial == serial) booked = true;
    EXPECT(booked);
}
