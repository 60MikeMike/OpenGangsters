// (wave 47): WANTED-REACH.
//  - Retail sends nobody after a man because he is wanted: no person brain, squad, detail,
//    former or planner reads +0x84 bit 0x40 (the readers are the prisoner walks 0x56D5E0 /
//    0x4F4340, the suspect release 0x724DD0 and the UI). The constable's 64-tick scan
//    (0x516A70 @0x516C7F-@0x516CE9) and the F.B.I. agent's (0x425A90 @0x425C98-@0x425CCD) test
//    0x20 (arrest-on-sight) only; a man inside a building is never in their sight (vt+0x44
//    0x5199B0: line of sight, |dx|, |dy| < 10; the sweeps 0x519C30 / 0x519F20 visit street
//    cells only). So the released hood, idle at his HQ, is not re-arrested in retail either.
//  - Ported: a crime deleted at the end of its state-3 countdown clears its suspects' wanted
//    bit (0x40381E = 0x724DD0 @0x724F9A-@0x724FAE, from both dockets' "Crime deleted"); the
//    duplicate delete (0x723040 only) and a later state-4 crime (0x723FC0 case 4) do not.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/orders/order_system.h"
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

std::optional<goc::data::CrimeTable> j1_crime_table() {
    return goc::data::CrimeTable::load_from_dir((fs::path(GOC_GAME_ROOT) / "Data").string());
}

class J1FixedRng final : public goc::core::IRng {
public:
    explicit J1FixedRng(std::uint32_t v) : v_(v) {}
    std::uint32_t next_u32() override { return v_; }
    void seed(std::uint32_t) override {}

private:
    std::uint32_t v_;
};

std::size_t j1_person(EntityStore& ents, std::uint8_t tag, int gang) {
    Entity e;
    e.id = 0xA7000000u + static_cast<std::uint32_t>(ents.size());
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

CrimeEvent j1_crime(JusticeSystem& js, int kind, CrimeState st, std::size_t suspect) {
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

const CrimeEvent* j1_find(const JusticeSystem& js, std::uint32_t serial) {
    for (const CrimeEvent& c : js.crimes())
        if (c.serial == serial) return &c;
    return nullptr;
}

std::optional<goc::core::World> j1_scene1(const goc::data::CrimeTable* ct) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (ct) w.set_crime_table(ct);
    if (!w.load(secs)) return std::nullopt;
    return w;
}

}  // namespace

// 0x56D5E0 (the call @0x56E3DB; the F.B.I.'s 0x4F4340 @0x4F4B69 the same): a state-3 crime
// whose +0x28 is 0 is deleted through 0x724DD0, which clears 0x40 (and 0x80) on each suspect for any state
// but 6. Two suspects, both wanted and free; the crime goes and so does their wanted bit.
GOC_TEST(j1_dropped_crime_delete_clears_its_suspects_wanted) {
    EntityStore ents;
    const std::size_t a = j1_person(ents, 29, 0);
    const std::size_t b = j1_person(ents, 29, 0);
    ents.all_mutable()[a].wanted = true;
    ents.all_mutable()[b].wanted = true;
    JusticeSystem js;
    CrimeEvent c = j1_crime(js, 18, CrimeState::Dropped, a);
    c.suspects.push_back(i1(b));
    c.grace = 0;
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    J1FixedRng rng(0);
    (void)js.weekly_tick(ents, nullptr, rng);
    std::printf("  crime %s, wanted %d / %d\n", j1_find(js, serial) ? "kept" : "deleted",
                ents.all()[a].wanted ? 1 : 0, ents.all()[b].wanted ? 1 : 0);
    EXPECT(j1_find(js, serial) == nullptr);
    EXPECT(!ents.all()[a].wanted);
    EXPECT(!ents.all()[b].wanted);
}

// The countdown first: +0x28 = 1 steps to 0 and the crime stays (0x56D5E0's state-3 arm), the man
// still wanted; the next weekly deletes it and clears him.
GOC_TEST(j1_dropped_crime_clears_wanted_only_at_its_delete) {
    EntityStore ents;
    const std::size_t a = j1_person(ents, 29, 0);
    ents.all_mutable()[a].wanted = true;
    JusticeSystem js;
    CrimeEvent c = j1_crime(js, 18, CrimeState::Dropped, a);
    c.grace = 1;
    const std::uint32_t serial = c.serial;
    js.crimes_mutable().push_back(c);
    J1FixedRng rng(0);
    (void)js.weekly_tick(ents, nullptr, rng);
    EXPECT(j1_find(js, serial) != nullptr);
    EXPECT(ents.all()[a].wanted);
    (void)js.weekly_tick(ents, nullptr, rng);
    EXPECT(j1_find(js, serial) == nullptr);
    EXPECT(!ents.all()[a].wanted);
}

// 0x724DD0 tests no other crime: the man loses the bit at the delete, and a state-4 crime that
// names him later in the same loop marks him again (0x723FC0 case 4 seats the jury and sets
// 0x40 on every suspect each pass, waiting while nobody is held).
GOC_TEST(j1_solved_crime_later_in_the_loop_marks_him_again) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = j1_crime_table();
    EXPECT(ct.has_value());
    if (!ct) return;
    EntityStore ents;
    const std::size_t a = j1_person(ents, 29, 0);
    ents.all_mutable()[a].wanted = true;
    JusticeSystem js;
    js.set_crime_table(&*ct);
    CrimeEvent dropped = j1_crime(js, 18, CrimeState::Dropped, a);
    dropped.grace = 0;
    CrimeEvent solved = j1_crime(js, 26, CrimeState::Solved, a);
    solved.grace = 5;
    const std::uint32_t s_drop = dropped.serial, s_sol = solved.serial;
    js.crimes_mutable().push_back(dropped);
    js.crimes_mutable().push_back(solved);
    J1FixedRng rng(0);
    (void)js.weekly_tick(ents, nullptr, rng);
    const CrimeEvent* sol = j1_find(js, s_sol);
    EXPECT(j1_find(js, s_drop) == nullptr);
    EXPECT(sol != nullptr && sol->state == CrimeState::Solved);
    EXPECT(ents.all()[a].wanted);
}

// The duplicate delete ("Duplicate crime deleted" in 0x56D5E0) frees the record with
// 0x723040 alone and does not call 0x724DD0: the man keeps his bit.
GOC_TEST(j1_duplicate_delete_keeps_wanted) {
    EntityStore ents;
    const std::size_t a = j1_person(ents, 29, 0);
    ents.all_mutable()[a].wanted = true;
    JusticeSystem js;
    CrimeEvent c1 = j1_crime(js, 18, CrimeState::Pending, a);
    c1.grace = 5;
    CrimeEvent c2 = j1_crime(js, 18, CrimeState::Pending, a);
    c2.grace = 5;
    const std::uint32_t s1 = c1.serial, s2 = c2.serial;
    js.crimes_mutable().push_back(c1);
    js.crimes_mutable().push_back(c2);
    J1FixedRng rng(0);
    (void)js.weekly_tick(ents, nullptr, rng);
    EXPECT(j1_find(js, s1) != nullptr);
    EXPECT(j1_find(js, s2) == nullptr);
    EXPECT(ents.all()[a].wanted);
}

// the live set-up (test_justice.cpp justice_live_arrest_convicts_end_to_end) without its
// re-arrest stand-in. The human gang's hood is cuffed in the act, banked, released home at
// wk+1 (not wanted), and made wanted by the squad's solve at wk+2. He then stands at his HQ
// cell (a built cell) for good: the weekly dispatch pairs a constable with him, whose chase
// ends at the HQ's door point and never comes within the cuff's one cell, so no arrest. That
// is retail's outcome by retail's own path too (nobody pursues the wanted bit; a man inside a
// building is out of every officer's sight): the solved crime waits out its window, drops at
// wk+10 ("couldn't arrest anyone") and is deleted at wk+12, where 0x724DD0 clears his wanted
// bit. Before the port he stayed wanted for good and a constable was sent after him every
// week the pool had one free.
GOC_TEST(j1_released_wanted_hood_at_his_hq_drops_and_clears) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ct = j1_crime_table();
    EXPECT(ct.has_value());
    auto w = j1_scene1(ct ? &*ct : nullptr);
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<EntityStore&>(w->entities());
    auto& all = ents.all_mutable();
    goc::core::DefaultRng rng(20260713);

    std::size_t cop = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && cop == SIZE_MAX; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 17) cop = i;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    std::size_t human_g = 0;
    for (std::size_t g = 0; g < w->gangs().size(); ++g)
        if (w->gangs()[g].human) { human_g = g; break; }
    std::size_t crook = SIZE_MAX;
    {
        Entity e;
        e.id = 0xEE100000u + static_cast<std::uint32_t>(ents.size());
        e.kind = EntityKind::Person;
        e.raw_tag = 29;
        e.source_section = 0xFF;
        e.gang = static_cast<int>(human_g);
        e.loyalty = 250;
        e.fine_col = 100;
        e.fine_row = 80;
        ents.add(e);
        crook = ents.size() - 1;
    }
    auto& mv = w->movement();
    bool placed = false;
    for (int r = 1; r <= 6 && !placed; ++r)
        for (int dy = -r; dy <= r && !placed; ++dy)
            for (int dx = -r; dx <= r && !placed; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(ents.all()[cop].fine_col + dx, ents.all()[cop].fine_row + dy)) {
                    all[crook].fine_col = static_cast<std::uint16_t>(all[cop].fine_col + dx);
                    all[crook].fine_row = static_cast<std::uint16_t>(all[cop].fine_row + dy);
                    placed = true;
                }
            }
    EXPECT(placed);
    w->set_ticks_per_week(400);
    w->scheduler().set_speed_level(0);
    {
        const std::uint32_t wk_start = w->week();
        int warm = 0;
        while (w->week() == wk_start && ++warm < 40000) w->advance(0.002);
    }
    const std::uint32_t serial = w->justice().file_crime(
        0x1A, ents, crook, 0, all[crook].fine_col, all[crook].fine_row, w->grid(), rng);
    EXPECT(serial != 0);
    for (auto& c : w->justice().crimes_mutable())
        if (c.serial == serial) c.suspicion = 260;
    {
        std::size_t wit = SIZE_MAX;
        for (std::size_t i = 0; i < all.size() && wit == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 16 &&
                all[i].on_map())
                wit = i;
        EXPECT(wit != SIZE_MAX);
        if (wit == SIZE_MAX) return;
        all[wit].attitude_hostility[human_g] = 0;
        all[wit].attitude_fear[human_g] = 255;
        for (auto& c : w->justice().crimes_mutable())
            if (c.serial == serial) {
                c.witnesses.clear();
                c.witnesses.push_back(i1(wit));
            }
    }
    {
        goc::core::CrimeAlert al;
        al.col = all[crook].fine_col;
        al.row = all[crook].fine_row;
        al.perp_index1 = i1(crook);
        w->justice().alerts().push_back(al);
    }
    int guard = 0;
    while (!ents.all()[crook].custody && ++guard < 20000) w->advance(0.002);
    EXPECT(ents.all()[crook].custody);
    if (!ents.all()[crook].custody) return;

    const std::uint32_t wk0 = w->week();
    std::uint32_t solved_wk = 0, dropped_wk = 0, deleted_wk = 0, unwanted_wk = 0;
    int escorts = 0, escorts_after_delete = 0, min_reach = 1 << 30;
    std::size_t last_esc = SIZE_MAX;
    guard = 0;
    while (w->week() < wk0 + 14 && ++guard < 400000) {
        const std::uint32_t wb = w->week();
        w->advance(0.002);
        const Entity& cr = ents.all()[crook];
        std::size_t esc = SIZE_MAX;
        for (std::size_t i = 0; i < ents.all().size(); ++i) {
            const auto* q = w->orders().queue(i);
            if (q && q->has_current() &&
                q->current()->kind == goc::core::OrderKind::ArrestEscort &&
                q->current()->target_index1 == i1(crook))
                esc = i;
        }
        if (esc != SIZE_MAX) {
            const Entity& o = ents.all()[esc];
            min_reach = std::min(min_reach, std::max(std::abs(o.fine_col - cr.fine_col),
                                                     std::abs(o.fine_row - cr.fine_row)));
        }
        if (esc != last_esc && esc != SIZE_MAX) {
            ++escorts;
            if (deleted_wk) ++escorts_after_delete;
        }
        last_esc = esc;
        if (w->week() != wb) {
            const CrimeEvent* cc = nullptr;
            for (const auto& c : w->justice().crimes())
                if (c.serial == serial) cc = &c;
            const std::uint32_t k = w->week() - wk0;
            if (cc && cc->state == CrimeState::Solved && !solved_wk) solved_wk = k;
            if (cc && cc->state == CrimeState::Dropped && !dropped_wk) dropped_wk = k;
            if (!cc && !deleted_wk) deleted_wk = k;
            if (deleted_wk && !cr.wanted && !unwanted_wk) unwanted_wk = k;
            std::printf("  wk+%u: crime %d grace %d | wanted %d custody %d at (%u,%u) hq (%d,%d)\n",
                        k, cc ? static_cast<int>(cc->state) : -1, cc ? cc->grace : -1,
                        cr.wanted ? 1 : 0, cr.custody ? 1 : 0, cr.fine_col, cr.fine_row,
                        w->gangs()[human_g].hq_col, w->gangs()[human_g].hq_row);
        }
    }
    const Entity& cr = ents.all()[crook];
    std::printf("  solved wk+%u dropped wk+%u deleted wk+%u unwanted wk+%u; escorts %d (after the "
                "delete %d), nearest approach %d cells\n",
                solved_wk, dropped_wk, deleted_wk, unwanted_wk, escorts, escorts_after_delete,
                min_reach);
    EXPECT_EQ(solved_wk, 2u);
    EXPECT_EQ(dropped_wk, 10u);
    EXPECT_EQ(deleted_wk, 12u);
    EXPECT(!cr.convicted);
    EXPECT(!cr.custody);
    EXPECT(escorts > 0);             // the recode's weekly dispatch did pair him
    EXPECT(min_reach > 1);           // ... and its chase never came within the cuff
    EXPECT(!cr.wanted);              // 0x724DD0 at the delete
    EXPECT_EQ(unwanted_wk, 12u);
    EXPECT_EQ(escorts_after_delete, 0);
}
