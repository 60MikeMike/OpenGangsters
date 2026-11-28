// (wave 47): JUSTICE-WEEKLY.
//  - CRIME-KIND-WEEKLY-SKIP: the crime weekly 0x723DA0 hands 0x723FC0 (the case pipeline and
//    the +0x28 countdown) only the kinds of its switch (@0x723DC3-@0x723DEF): 0, 3-29, 31-37,
//    41, 44-60. Kinds 1, 2, 30, 38-40, 42, 43 and above 60 keep the head alone (the decay step
//    and the 0x724770 prune, whose tail sends a state-2 crime with no squad back to state 1).
//  - SK01-ORDER: 0x56D5E0 runs the squads' weeklies, then the prisoner walk (@0x56DC49-
//    @0x56DEBC), then the crime loop (@0x56E249); 0x4F4340 runs its custody walk (@0x4F4710-
//    @0x4F493C) before its crime loop (@0x4F4A06). A held man not wanted is released before
//    his solved crime's case 4 marks him wanted, and the crime waits for a re-arrest.
//  - FBI-DETAIL-ROLL: the F.B.I. detail's weekly 0x580360 solves its crime with value + detail
//    +0x70 + rand % 32 > 255 for a kind below 0x2C (@0x580EB0-@0x580ED9), refills +0x28
//    (0x724750 @0x580F99), and drops it "investigation out of time" with +0x28 at 0; a held
//    suspect solves nothing.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "core/police/justice.h"
#include "core/rng/rng.h"
#include "test_framework.h"

using goc::core::CrimeEvent;
using goc::core::CrimeState;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::EntityStore;
using goc::core::JusticeSystem;

namespace {

// A scripted rand: every draw is `v` (below(n) = v % n for v < n).
class J2FixedRng final : public goc::core::IRng {
public:
    explicit J2FixedRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override {
        ++draws;
        return v_;
    }
    void seed(std::uint32_t) override {}
    int draws = 0;

private:
    std::uint32_t v_;
};

std::size_t j2_person(EntityStore& ents, std::uint8_t tag, int gang) {
    Entity e;
    e.id = 0xA2000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = EntityKind::Person;
    e.raw_tag = tag;
    e.gang = gang;
    e.loyalty = 250;
    e.fine_col = 40;
    e.fine_row = 40;
    ents.add(e);
    return ents.size() - 1;
}

std::uint32_t j2_i1(std::size_t i) { return static_cast<std::uint32_t>(i) + 1; }

CrimeEvent j2_crime(JusticeSystem& js, int kind, CrimeState st, std::uint8_t owner) {
    CrimeEvent c;
    c.serial = js.next_serial();
    js.set_next_serial(c.serial + 1);
    c.order_type = static_cast<std::uint8_t>(kind);
    c.state = st;
    c.owner = owner;
    c.gang = 0;
    c.col = 40;
    c.row = 40;
    return c;
}

const CrimeEvent* j2_find(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

}  // namespace

// 0x723DA0's jumptable (byte_723E10 / jpt_723DD0): the default case takes 1, 2, 30, 38-40,
// 42, 43 and everything above 0x3C.
GOC_TEST(j2_crime_kind_weekly_switch) {
    for (const int k : {1, 2, 30, 38, 39, 40, 42, 43, 61, 62, 200, 255})
        EXPECT(!JusticeSystem::crime_kind_weekly(k));
    for (const int k : {0, 3, 7, 17, 18, 26, 29, 31, 37, 41, 44, 57, 58, 59, 60})
        EXPECT(JusticeSystem::crime_kind_weekly(k));
}

// Police and F.B.I. dockets alike (0x56D5E0 @0x56E36D, 0x4F4340 @0x4F4A06): a crime of a
// skipped kind is not dropped for no perps, does not count +0x28 down and is not stepped
// through case 4, while a weekly kind (18) beside it is. The decay bits step for both (the
// 0x723DA0 head), and a state-2 crime with no squad goes back to state 1 (0x724770's tail).
GOC_TEST(j2_skipped_kinds_keep_their_state_and_window) {
    EntityStore ents;
    const std::size_t crook = j2_person(ents, 29, 0);
    JusticeSystem js;   // no Crime table: crime_window 4, the default jury fills the seats
    std::vector<std::uint32_t> serials;
    // 38 (employ police), Pending, no suspect: 0x723FC0 would drop it "no perps".
    CrimeEvent a = j2_crime(js, 38, CrimeState::Pending, 0);
    a.grace = 2;
    serials.push_back(a.serial);
    js.crimes_mutable().push_back(a);
    // 39 (go straight), Solved with +0x28 spent: case 4 would drop it "couldn't arrest".
    CrimeEvent b = j2_crime(js, 39, CrimeState::Solved, 0);
    b.grace = 0;
    b.suspects.push_back(j2_i1(crook));
    serials.push_back(b.serial);
    js.crimes_mutable().push_back(b);
    // 30 (wait), Investigating with no squad on the F.B.I. docket: back to Pending.
    CrimeEvent d = j2_crime(js, 30, CrimeState::Investigating, 1);
    d.grace = 5;
    d.suspects.push_back(j2_i1(crook));
    serials.push_back(d.serial);
    js.crimes_mutable().push_back(d);
    // 2 (own business), Pending on the F.B.I. docket with a suspect: no countdown.
    CrimeEvent f = j2_crime(js, 2, CrimeState::Pending, 1);
    f.grace = 0;
    f.suspects.push_back(j2_i1(crook));
    serials.push_back(f.serial);
    js.crimes_mutable().push_back(f);
    // 18 (extort), the control: counts down and wraps in state 1.
    CrimeEvent g = j2_crime(js, 18, CrimeState::Pending, 0);
    g.grace = 0;
    g.suspects.push_back(j2_i1(crook));
    const std::uint32_t control = g.serial;
    js.crimes_mutable().push_back(g);

    goc::core::DefaultRng rng(5);
    js.weekly_tick(ents, nullptr, rng);

    const CrimeEvent* ga = j2_find(js, serials[0]);
    const CrimeEvent* gb = j2_find(js, serials[1]);
    const CrimeEvent* gd = j2_find(js, serials[2]);
    const CrimeEvent* gf = j2_find(js, serials[3]);
    const CrimeEvent* gg = j2_find(js, control);
    EXPECT(ga && gb && gd && gf && gg);
    if (!ga || !gb || !gd || !gf || !gg) return;
    std::printf("  38: st %d g %d | 39: st %d g %d | 30: st %d g %d | 2: st %d g %d | 18: st %d g %d\n",
                static_cast<int>(ga->state), ga->grace, static_cast<int>(gb->state), gb->grace,
                static_cast<int>(gd->state), gd->grace, static_cast<int>(gf->state), gf->grace,
                static_cast<int>(gg->state), gg->grace);
    EXPECT_EQ(static_cast<int>(ga->state), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(ga->grace, 2);
    EXPECT_EQ(static_cast<int>(gb->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(gb->grace, 0);
    EXPECT(gb->jurors.empty());                 // case 4 never seated anyone
    EXPECT(!ents.all()[crook].wanted);          // nor marked the suspect wanted
    EXPECT_EQ(static_cast<int>(gd->state), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gd->grace, 5);
    EXPECT_EQ(static_cast<int>(gf->state), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gf->grace, 0);
    EXPECT_EQ(static_cast<int>(gg->state), static_cast<int>(CrimeState::Pending));
    EXPECT_EQ(gg->grace, 255);
    // The 0x723DA0 head's decay step runs for every kind (2 -> 1).
    EXPECT_EQ(static_cast<int>(ga->decay), 1);
    EXPECT_EQ(static_cast<int>(gg->decay), 1);
}

// SK01-ORDER, police: the man is held (custody) but not wanted, and his crime is already
// solved. The prisoner walk releases him first; the crime loop's case 4 then seats the jury,
// marks him wanted and, with nobody held, waits (the docket-first order sent him to court).
GOC_TEST(j2_police_walk_releases_before_the_crime_loop) {
    EntityStore ents;
    const std::size_t crook = j2_person(ents, 29, 0);
    j2_person(ents, 21, -1);   // a judge
    j2_person(ents, 22, -1);   // an attorney
    ents.all_mutable()[crook].custody = true;
    ents.all_mutable()[crook].arrested = true;
    JusticeSystem js;
    CrimeEvent c = j2_crime(js, 26, CrimeState::Solved, 0);
    c.suspicion = 100;
    c.grace = 3;
    c.suspects.push_back(j2_i1(crook));
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    goc::core::DefaultRng rng(3);
    const auto r = js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = j2_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    const Entity& m = ents.all()[crook];
    std::printf("  state %d grace %d custody %d wanted %d to_court %d releases %d\n",
                static_cast<int>(got->state), got->grace, m.custody ? 1 : 0, m.wanted ? 1 : 0,
                r.to_court, r.releases);
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(r.to_court, 0);
    EXPECT_EQ(r.releases, 1);
    EXPECT(!m.custody);
    EXPECT(m.wanted);
    EXPECT_EQ(got->grace, 2);
}

// SK01-ORDER, F.B.I.: the same on the F.B.I.'s custody list (+0xB0) and docket. The custody
// walk (0x4F4340 @0x4F4710) sends the man home before the F.B.I. crime loop's case 4.
GOC_TEST(j2_fbi_custody_walk_runs_before_its_crime_loop) {
    EntityStore ents;
    const std::size_t crook = j2_person(ents, 29, 0);
    j2_person(ents, 21, -1);
    j2_person(ents, 22, -1);
    ents.all_mutable()[crook].custody = true;
    ents.all_mutable()[crook].arrested = true;
    JusticeSystem js;
    js.fbi_custody().push_back(j2_i1(crook));
    CrimeEvent c = j2_crime(js, 26, CrimeState::Solved, 1);
    c.suspicion = 100;
    c.grace = 3;
    c.suspects.push_back(j2_i1(crook));
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    goc::core::DefaultRng rng(3);
    const auto r = js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* got = j2_find(js, serial);
    EXPECT(got != nullptr);
    if (!got) return;
    const Entity& m = ents.all()[crook];
    std::printf("  state %d custody %d wanted %d listed %zu walked %zu\n",
                static_cast<int>(got->state), m.custody ? 1 : 0, m.wanted ? 1 : 0,
                js.fbi_custody().size(), r.fbi_walked.size());
    EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
    EXPECT_EQ(r.to_court, 0);
    EXPECT(!m.custody);
    EXPECT(m.wanted);
    EXPECT(js.fbi_custody().empty());
    EXPECT_EQ(r.fbi_walked.size(), 1u);
}

// FBI-DETAIL-ROLL: kind 18 (below 0x2C), value 100, the detail's +0x70 128 (the recode's stand-in
// for the drawn agent). rand % 32 = 27 gives 255, not above 255: no solve, +0x28 3 -> 2 (the
// crime loop's step). 28 gives 256: solved, +0x28 := the row's byte (4 with no table), then
// case 4 seats the default jury, marks the suspect wanted, waits (nobody held) and steps it to 3.
GOC_TEST(j2_fbi_detail_roll_solves_above_255) {
    for (const std::uint32_t v : {27u, 28u}) {
        EntityStore ents;
        const std::size_t crook = j2_person(ents, 29, 0);
        JusticeSystem js;
        CrimeEvent c = j2_crime(js, 18, CrimeState::Pending, 1);
        c.suspicion = 100;
        c.grace = 3;
        c.suspects.push_back(j2_i1(crook));
        const std::uint32_t serial = c.serial;
        js.crimes_mutable().push_back(c);
        EXPECT(js.assign_investigator(serial, 128));
        J2FixedRng rng(v);
        const auto r = js.weekly_tick(ents, nullptr, rng);
        const CrimeEvent* got = j2_find(js, serial);
        EXPECT(got != nullptr);
        if (!got) return;
        std::printf("  rand %u: state %d grace %d fbi_solved %d wanted %d\n", v,
                    static_cast<int>(got->state), got->grace, r.fbi_solved,
                    ents.all()[crook].wanted ? 1 : 0);
        if (v == 27u) {
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Investigating));
            EXPECT_EQ(got->grace, 2);
            EXPECT_EQ(r.fbi_solved, 0);
        } else {
            EXPECT_EQ(static_cast<int>(got->state), static_cast<int>(CrimeState::Solved));
            EXPECT_EQ(got->grace, 3);
            EXPECT_EQ(r.fbi_solved, 1);
            EXPECT(ents.all()[crook].wanted);
        }
    }
}

// FBI-DETAIL-ROLL: a held suspect solves nothing (the captured-suspect stand-in is gone), and a
// failed roll with +0x28 at 0 drops the crime "investigation out of time" (+0x28 := 1, state 3,
// the detail gone; the crime loop then steps the state-3 byte to 0), whatever the Crime row's
// week budget says.
GOC_TEST(j2_fbi_detail_drops_when_the_window_is_spent) {
    EntityStore ents;
    const std::size_t crook = j2_person(ents, 29, 0);
    ents.all_mutable()[crook].custody = true;
    ents.all_mutable()[crook].arrested = true;
    ents.all_mutable()[crook].wanted = true;   // the police walk holds him (named)
    JusticeSystem js;
    CrimeEvent held = j2_crime(js, 21, CrimeState::Pending, 1);
    held.suspicion = 0;
    held.grace = 5;
    held.suspects.push_back(j2_i1(crook));
    const std::uint32_t held_serial = held.serial;
    js.crimes_mutable().push_back(held);
    EXPECT(js.assign_investigator(held_serial, 128));
    CrimeEvent spent = j2_crime(js, 21, CrimeState::Pending, 1);
    spent.suspicion = 0;
    spent.grace = 0;
    spent.suspects.push_back(j2_i1(crook));
    const std::uint32_t spent_serial = spent.serial;
    js.crimes_mutable().push_back(spent);
    EXPECT(js.assign_investigator(spent_serial, 128));
    J2FixedRng rng(31);   // 0 + 128 + 31 = 159
    const auto r = js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* gh = j2_find(js, held_serial);
    const CrimeEvent* gs = j2_find(js, spent_serial);
    EXPECT(gh != nullptr && gs != nullptr);
    if (!gh || !gs) return;
    std::printf("  held: state %d grace %d | spent: state %d grace %d skill %d\n",
                static_cast<int>(gh->state), gh->grace, static_cast<int>(gs->state), gs->grace,
                gs->investigator_skill);
    EXPECT_EQ(static_cast<int>(gh->state), static_cast<int>(CrimeState::Investigating));
    EXPECT_EQ(gh->grace, 4);
    EXPECT_EQ(static_cast<int>(gs->state), static_cast<int>(CrimeState::Dropped));
    EXPECT_EQ(gs->grace, 0);   // +0x28 := 1, then the crime loop's state-3 step (0x4F4340)
    EXPECT_EQ(gs->investigator_skill, -1);
    EXPECT_EQ(r.fbi_solved, 0);
}
