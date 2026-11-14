// PRE-WEEK PLANNING phase tests (core/sim/week_plan.h contract): the weekly
// rollover halts the sim into GamePhase::Planning when enabled (the original
// city+0x16E8 week-complete latch / sim-thread park), the held
// per-gang WeekPlan is editable during the halt, begin_working_week()
// releases the plan through the crew-rendezvous muster and
// resumes the sim, the AI gangs plan inside the same halted window, and the
// GOCS v12 save round-trips the phase + held plan.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/sim/save_state.h"
#include "core/sim/week_plan.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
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

int human_gang_of(const goc::core::World& w) {
    for (std::size_t g = 0; g < w.gangs().size(); ++g)
        if (w.gangs()[g].human) return static_cast<int>(g);
    return 0;
}

// Park an entity on the nearest walkable cell to (c,r).
bool park_walkable(goc::core::World& w, goc::core::Entity& e, int c, int r) {
    auto& mv = w.movement();
    for (int rad = 0; rad <= 8; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (mv.walkable(c + dx, r + dy)) {
                    e.fine_col = static_cast<std::uint16_t>(c + dx);
                    e.fine_row = static_cast<std::uint16_t>(r + dy);
                    return true;
                }
            }
    return false;
}

// Synthesize a walkable field unit for the plan machine (stock scenes ship
// most gang hoods as roster data; hired members carry source 0xFF).
std::size_t spawn_unit(goc::core::World& w, int gang, std::uint8_t tag) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    goc::core::Entity e;
    e.id = 0xEC000000u + static_cast<std::uint32_t>(ents.size());
    e.kind = goc::core::EntityKind::Person;
    e.raw_tag = tag;
    e.source_section = 0xFF;
    e.gang = gang;
    e.loyalty = 200;
    if (!park_walkable(w, e, 100, 80)) return SIZE_MAX;
    ents.add(e);
    w.movement().bind(ents);
    w.orders().bind(ents, /*preserve=*/true);
    return ents.size() - 1;
}

// Advance real frames until the target week (or the loop budget runs out).
void advance_to_week(goc::core::World& w, std::uint32_t week, int budget) {
    while (w.week() < week && budget-- > 0) w.advance(0.031);
}

// Pump ONLY the meeting system (members are pre-parked at the anchor).
void pump_meetings(goc::core::World& w, int times) {
    auto& ents = const_cast<goc::core::EntityStore&>(w.entities());
    auto& gangs = const_cast<std::vector<goc::core::GangDef>&>(w.gangs());
    for (int i = 0; i < times; ++i)
        w.meetings().tick(ents, w.orders(), w.movement(), gangs, w.grid(),
                          w.ticks_per_week());
}

}  // namespace

// Default policy: planning disabled -> the rollover keeps the continuous
// flow (every pre-existing sim test drives weeks unchanged).
GOC_TEST(weekplan_disabled_default_keeps_flow) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(!w->planning_enabled());
    w->set_ticks_per_week(40);
    w->scheduler().set_speed_level(4);   // 10 units/tick
    advance_to_week(*w, 1, 400);
    EXPECT(w->week() >= 1);
    EXPECT(w->phase() == goc::core::GamePhase::Working);
    EXPECT(!w->planning());
}

// Enabled: the rollover halts into Planning (speed slammed to 1X, the
// 0x65FA00 step-4 reset), advance() runs NOTHING while parked, and
// begin_working_week() releases the latch.
GOC_TEST(weekplan_rollover_halts_and_begin_resumes) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_planning_enabled(true);
    w->set_ticks_per_week(40);
    w->scheduler().set_speed_level(4);
    advance_to_week(*w, 1, 400);
    EXPECT_EQ(w->week(), 1u);
    EXPECT(w->planning());
    EXPECT_EQ(w->scheduler().speed_level(), 0);   // speed reset to 1X

    // Parked: no ticks run, the clock is frozen, the week holds.
    const std::uint64_t held = w->sim_ticks();
    for (int i = 0; i < 8; ++i) EXPECT_EQ(w->advance(0.25), 0);
    EXPECT_EQ(w->sim_ticks(), held);
    EXPECT_EQ(w->week(), 1u);

    // The commit resumes the working week.
    w->begin_working_week();
    EXPECT(!w->planning());
    int ran = 0;
    for (int i = 0; i < 8; ++i) ran += w->advance(0.031);
    EXPECT(ran > 0);
    EXPECT(w->sim_ticks() > held);
    std::printf("  held at %llu ticks through planning; resumed +%d ticks\n",
                static_cast<unsigned long long>(held), ran);
}

// The held plan: assign/count/remove during the halt, then the commit
// releases the booked orders through the crew rendezvous into the live
// order system (planned units attended -> they carry their own orders).
GOC_TEST(weekplan_hold_commit_release_into_orders) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    auto& ents = const_cast<goc::core::EntityStore&>(w->entities());
    const int hg = human_gang_of(*w);

    // A parked crew: lieutenant + hood together on one walkable cell.
    const std::size_t lt = spawn_unit(*w, hg, 28);
    const std::size_t hd = spawn_unit(*w, hg, 29);
    EXPECT(lt != SIZE_MAX && hd != SIZE_MAX);
    if (lt == SIZE_MAX || hd == SIZE_MAX) return;
    auto& all = ents.all_mutable();
    all[hd].fine_col = all[lt].fine_col;
    all[hd].fine_row = all[lt].fine_row;
    all[hd].crew_leader_index1 = static_cast<std::uint32_t>(lt) + 1;

    w->set_ticks_per_week(64);   // watchdog = max(60, tpw/4) for the muster
    w->enter_planning();
    EXPECT(w->planning());

    // Book: 2 orders for the hood, 1 for the lieutenant; drop one again.
    goc::core::Order o1;
    o1.kind = goc::core::OrderKind::CollectProtection;
    o1.dest_col = all[lt].fine_col;
    o1.dest_row = all[lt].fine_row;
    w->plan_assign(static_cast<std::size_t>(hg), hd, o1);
    goc::core::Order o2;
    o2.kind = goc::core::OrderKind::Explore;
    o2.dest_col = all[lt].fine_col;
    o2.dest_row = all[lt].fine_row;
    w->plan_assign(static_cast<std::size_t>(hg), hd, o2);
    goc::core::Order o3;
    o3.kind = goc::core::OrderKind::Patrol;
    o3.dest_col = all[lt].fine_col;
    o3.dest_row = all[lt].fine_row;
    w->plan_assign(static_cast<std::size_t>(hg), lt, o3);
    const auto& plan = w->week_plan(static_cast<std::size_t>(hg));
    EXPECT_EQ(plan.entries.size(), 3u);
    EXPECT_EQ(plan.count_for(static_cast<std::uint32_t>(hd) + 1), 2);
    EXPECT_EQ(plan.count_for(static_cast<std::uint32_t>(lt) + 1), 1);
    EXPECT(w->plan_remove(static_cast<std::size_t>(hg), 1));   // drop Explore
    EXPECT_EQ(plan.entries.size(), 2u);
    EXPECT_EQ(plan.count_for(static_cast<std::uint32_t>(hd) + 1), 1);

    // Commit: plan cleared, phase Working, the muster releases the booked
    // orders. Park the crew at the ACTUAL anchor (create() anchors at the
    // host's cell but may nudge it clear of the roadway, SG5-01) ->
    // instant check-in, whose queue clear means the released orders land
    // as each attendee's CURRENT order; any far-away roster stragglers
    // bound to the crew fall to the watchdog finish.
    w->begin_working_week();
    EXPECT(!w->planning());
    EXPECT(w->week_plan(static_cast<std::size_t>(hg)).empty());
    for (const goc::core::Meeting& m : w->meetings().meetings()) {
        if (m.gang != hg) continue;
        for (std::size_t u : {lt, hd}) {
            all[u].fine_col = m.anchor_col;
            all[u].fine_row = m.anchor_row;
        }
    }
    pump_meetings(*w, 120);
    const int releases = w->meetings().releases;
    const auto scan = [&](std::size_t u, goc::core::OrderKind k) {
        const auto* q = w->orders().queue(u);
        return q && q->has_current() && q->current()->kind == k;
    };
    const bool hood_got_collect =
        scan(hd, goc::core::OrderKind::CollectProtection);
    const bool lt_got_patrol = scan(lt, goc::core::OrderKind::Patrol);
    std::printf("  releases=%d hood_collect=%d lt_patrol=%d\n", releases,
                hood_got_collect ? 1 : 0, lt_got_patrol ? 1 : 0);
    EXPECT(releases >= 2);
    EXPECT(hood_got_collect);
    EXPECT(lt_got_patrol);
}

// The AI gangs plan their week INSIDE the halted window: when the rollover
// parks the sim, the AI planners have already run — their crews hold
// mustered meetings / booked orders before the player commits.
GOC_TEST(weekplan_ai_plans_in_window) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    w->set_planning_enabled(true);
    w->set_ticks_per_week(40);
    w->scheduler().set_speed_level(4);
    advance_to_week(*w, 1, 400);
    EXPECT(w->planning());

    int ai_meetings = 0;
    for (const goc::core::Meeting& m : w->meetings().meetings())
        if (m.gang >= 0 && !w->gangs()[static_cast<std::size_t>(m.gang)].human)
            ++ai_meetings;
    int ai_ordered = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const goc::core::Entity& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive) continue;
        if (e.gang < 0 ||
            static_cast<std::size_t>(e.gang) >= w->gangs().size())
            continue;
        const goc::core::GangDef& gd =
            w->gangs()[static_cast<std::size_t>(e.gang)];
        if (gd.human || !gd.active) continue;
        const auto* q = w->orders().queue(i);
        if (q && q->has_current()) ++ai_ordered;
    }
    std::printf("  in-window AI evidence: %d meetings, %d ordered units\n",
                ai_meetings, ai_ordered);
    EXPECT(ai_meetings + ai_ordered > 0);

    // The player commit releases the human side only; the sim resumes and
    // the AI crews walk their (already planned) week.
    w->begin_working_week();
    EXPECT(!w->planning());
}

// R1 — the session-boot planning stage (Level_InitSession 0x72BA90:
// the session build sets the week-complete latch city[1466]=1 and creates
// the management screen, so retail play BEGINS parked in planning): entering
// planning at week 0 parks the sim before any tick, orders are bookable in
// the parked window, the begin-week commit runs the working week, and the
// week-1 rollover re-enters planning — the full retail week loop
// boot -> plan -> run -> plan.
GOC_TEST(weekplan_week0_boot_planning) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang_of(*w);
    w->set_planning_enabled(true);
    w->set_ticks_per_week(40);

    // The boot hook: park at week 0 with ZERO ticks run.
    w->enter_planning();
    EXPECT(w->planning());
    EXPECT_EQ(w->week(), 0u);
    EXPECT_EQ(w->sim_ticks(), 0u);
    for (int i = 0; i < 6; ++i) EXPECT_EQ(w->advance(0.25), 0);
    EXPECT_EQ(w->sim_ticks(), 0u);   // parked BEFORE the first tick

    // Orders are bookable during the boot window.
    const std::size_t u = spawn_unit(*w, hg, 29);
    EXPECT(u != SIZE_MAX);
    if (u == SIZE_MAX) return;
    goc::core::Order o;
    o.kind = goc::core::OrderKind::Explore;
    o.dest_col = 100;
    o.dest_row = 80;
    w->plan_assign(static_cast<std::size_t>(hg), u, o);
    EXPECT_EQ(w->week_plan(static_cast<std::size_t>(hg)).entries.size(), 1u);

    // Begin-week commit: the plan clears and week 0 RUNS.
    w->begin_working_week();
    EXPECT(!w->planning());
    EXPECT(w->week_plan(static_cast<std::size_t>(hg)).empty());
    w->scheduler().set_speed_level(4);
    advance_to_week(*w, 1, 400);
    EXPECT_EQ(w->week(), 1u);
    // ...and the week-1 rollover re-parks into planning (the loop closes).
    EXPECT(w->planning());
    std::printf("  boot-parked at week 0, ran to week %u, re-parked=%d\n",
                w->week(), w->planning() ? 1 : 0);
}

// GOCS v12 round-trip: a save taken inside the planning window restores
// INTO the window — phase + the held plan (units, kinds, payloads) intact.
GOC_TEST(weekplan_save_roundtrip) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int hg = human_gang_of(*w);
    const std::size_t u1 = spawn_unit(*w, hg, 29);
    const std::size_t u2 = spawn_unit(*w, hg, 29);
    EXPECT(u1 != SIZE_MAX && u2 != SIZE_MAX);
    if (u1 == SIZE_MAX || u2 == SIZE_MAX) return;

    w->enter_planning();
    goc::core::Order k;
    k.kind = goc::core::OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(u2) + 1;
    k.target_id = 0xBEEF;
    k.money = 777;
    k.crew = 3;
    w->plan_assign(static_cast<std::size_t>(hg), u1, k);
    goc::core::Order s;
    s.kind = goc::core::OrderKind::SetUpBusiness;
    s.dest_col = 101;
    s.dest_row = 82;
    s.setup_mode = 2;
    s.bkind = 12;
    s.money = 2500;
    w->plan_assign(static_cast<std::size_t>(hg), u2, s);

    const std::string path = goctest::temp_fixture("goc_weekplan_test");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));

    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(w2->phase() == goc::core::GamePhase::Working);   // fresh boot
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    EXPECT(w2->planning());   // restored INTO the halted window
    const auto& plan = w2->week_plan(static_cast<std::size_t>(hg));
    EXPECT_EQ(plan.entries.size(), 2u);
    if (plan.entries.size() == 2) {
        const goc::core::CapturedOrder& c0 = plan.entries[0];
        EXPECT_EQ(c0.unit_index1, static_cast<std::uint32_t>(u1) + 1);
        EXPECT(c0.order.kind == goc::core::OrderKind::KillPerson);
        EXPECT_EQ(c0.order.target_index1, static_cast<std::uint32_t>(u2) + 1);
        EXPECT_EQ(c0.order.target_id, 0xBEEFu);
        EXPECT_EQ(c0.order.money, 777);
        EXPECT_EQ(c0.order.crew, 3u);
        const goc::core::CapturedOrder& c1 = plan.entries[1];
        EXPECT_EQ(c1.unit_index1, static_cast<std::uint32_t>(u2) + 1);
        EXPECT(c1.order.kind == goc::core::OrderKind::SetUpBusiness);
        EXPECT_EQ(c1.order.dest_col, 101u);
        EXPECT_EQ(c1.order.dest_row, 82u);
        EXPECT_EQ(c1.order.setup_mode, 2u);
        EXPECT_EQ(c1.order.bkind, 12u);
        EXPECT_EQ(c1.order.money, 2500);
    }
    // The sim stays parked after the load until the commit.
    EXPECT_EQ(w2->advance(0.25), 0);
    w2->begin_working_week();
    EXPECT(!w2->planning());
    EXPECT(w2->week_plan(static_cast<std::size_t>(hg)).empty());
    std::error_code ec;
    fs::remove(path, ec);
}
