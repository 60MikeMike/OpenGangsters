// Goal 13 through World, with the switch on. Scene1 with the
// real Actions, Cart, hit tables and animation bank. Every fight must end, nobody
// dies of it, and a save mid-fight carries on. The off path is pinned by the rest
// of the suite and by golden.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "core/combat/bout.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/codec/dat_codec.h"
#include "game/app_assets.h"
#include "platform/vfs/vfs.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

const goc::game::AppAssets& assets() {
    static goc::platform::Vfs vfs(GOC_GAME_ROOT);
    static goc::game::AppAssets a;
    static const bool ok = a.load(vfs);
    (void)ok;
    return a;
}

std::optional<World> fight_world(bool on) {
    using Bytes = std::vector<std::uint8_t>;
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    const auto& a = assets();
    if (a.combat) w.set_combat_tables(&*a.combat);
    if (a.cart_table) w.set_cart_table(&*a.cart_table);
    if (a.actions) w.set_actions_table(&*a.actions);
    if (!a.anim_shapes.empty()) w.set_anim_shapes(a.anim_shapes);
    w.set_suspicion_table(suspicion_table_for_tests());   // as the pinned pacing soaks
    w.set_close_combat(on);
    w.scheduler().set_speed_level(0);
    return w;
}

auto& mutable_all(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A hood of `gang`: a class 31, as the capture had, then 29s. Skip the 28 boss.
std::size_t find_hood(World& w, int gang, int skip = 0) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            (e.raw_tag == 31 || e.raw_tag == 29) && skip-- == 0)
            return i;
    }
    return all.size();
}

// Open ground nearest the attacker's own cell, so the fight is in the street.
void stage_adjacent(World& w, std::size_t att, std::size_t tgt) {
    auto& all = mutable_all(w);
    Entity& a = all[att];
    Entity& t = all[tgt];
    const auto* grid = w.grid();
    for (int r = 0; r < 200; ++r)
        for (int c = 0; c < 200; ++c) {
            const auto* c0 = grid->at(static_cast<std::uint32_t>(a.fine_col + c),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            const auto* c1 = grid->at(static_cast<std::uint32_t>(a.fine_col + c + 1),
                                      static_cast<std::uint32_t>(a.fine_row + r));
            if (c0 && c1 && c0->type == 0 && c1->type == 0) {
                a.fine_col = static_cast<std::uint16_t>(a.fine_col + c);
                a.fine_row = static_cast<std::uint16_t>(a.fine_row + r);
                t.fine_col = static_cast<std::uint16_t>(a.fine_col + 1);
                t.fine_row = a.fine_row;
                a.sub_x = a.sub_y = t.sub_x = t.sub_y = 48;
                return;
            }
        }
}

void issue_assault(World& w, std::size_t att, std::size_t tgt) {
    Order o;
    o.kind = OrderKind::AssaultPerson;
    o.target_index1 = static_cast<std::uint32_t>(tgt) + 1;
    o.target_id = w.entities().all()[tgt].id;
    w.orders().set_order(att, o);
}

void one_tick(World& w) { w.advance(w.scheduler().tick_seconds()); }

struct Run {
    int start = -1, end = -1;       // ticks the attacker's goal began / left
    int order_done = -1;
    int cues = 0, kicks = 0, coups = 0;
};

Run run_fight(World& w, std::size_t att, std::size_t tgt, int limit) {
    Run r;
    for (int t = 0; t < limit; ++t) {
        one_tick(w);
        for (const auto& c : w.orders().take_combat_cues()) {
            if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimStrike) ++r.cues;
            if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimKick) ++r.kicks;
            if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimCoup) ++r.coups;
        }
        const bool in = w.orders().in_close_combat(att) || w.orders().in_close_combat(tgt);
        if (in && r.start < 0) r.start = t;
        if (!in && r.start >= 0 && r.end < 0) r.end = t;
        const auto* q = w.orders().queue(att);
        const bool order_live = q && q->current() && q->current()->kind == OrderKind::AssaultPerson;
        if (!order_live && r.order_done < 0) r.order_done = t;
        if (r.order_done >= 0 && w.orders().bouts().empty()) break;
    }
    return r;
}

}  // namespace

GOC_TEST(close_combat_assault_runs_to_its_end_through_world) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT(w->close_combat());
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    EXPECT(a < w->entities().all().size() && t < w->entities().all().size());
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    const Run r = run_fight(*w, a, t, 6000);
    EXPECT(r.start >= 0);
    EXPECT(r.end >= r.start);
    EXPECT(r.order_done >= 0);
    EXPECT(w->orders().bouts().empty());
    const auto& all = w->entities().all();
    EXPECT(all[a].alive);   // Nobody dies of a beating
    EXPECT(all[t].alive);
    std::printf("  fight: start t%d end t%d order done t%d, strikes %d kicks %d coups %d\n",
                r.start, r.end, r.order_done, r.cues, r.kicks, r.coups);
}

// A spread of match-ups over RNG states: every one ends, nobody dies, the mover
// has them back. The bound is the recode's cap (2048 person updates) in base ticks
// plus the walk in; anything near it would be a hang the cap hid, so the longest is
// printed for the report.
GOC_TEST(close_combat_every_fight_ends) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    int longest = 0, fights = 0;
    std::vector<int> lengths;   // contact to end, base ticks, for the report
    for (int n = 0; n < 12; ++n) {
        const std::size_t a = find_hood(*w, n % 2 == 0 ? 0 : 1, n / 4);
        const std::size_t t = find_hood(*w, n % 2 == 0 ? 1 : 2, n / 3);
        if (a >= w->entities().all().size() || t >= w->entities().all().size()) continue;
        stage_adjacent(*w, a, t);
        issue_assault(*w, a, t);
        const Run r = run_fight(*w, a, t, 5000);
        EXPECT(r.order_done >= 0);
        EXPECT(w->orders().bouts().empty());
        EXPECT(w->entities().all()[a].alive && w->entities().all()[t].alive);
        if (r.start >= 0 && r.end > r.start) {
            ++fights;
            lengths.push_back(r.end - r.start);
            if (r.end - r.start > longest) longest = r.end - r.start;
        }
    }
    EXPECT(fights > 0);
    std::printf("  %d fights, longest %d ticks; each:", fights, longest);
    for (int len : lengths) std::printf(" %d", len);
    std::printf("\n");
}

GOC_TEST(close_combat_opponent_dies_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    EXPECT(w->orders().in_close_combat(a));
    mutable_all(*w)[t].alive = false;
    for (int i = 0; i < 200 && !w->orders().bouts().empty(); ++i) one_tick(*w);
    EXPECT(!w->orders().in_close_combat(a));
    EXPECT(!w->orders().in_close_combat(t));
    EXPECT(w->entities().all()[a].alive);
}

GOC_TEST(close_combat_fighter_arrested_or_vanished_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int mode = 0; mode < 2; ++mode) {
        auto w = fight_world(true);
        EXPECT(w.has_value());
        if (!w) return;
        const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
        stage_adjacent(*w, a, t);
        issue_assault(*w, a, t);
        for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
        EXPECT(w->orders().in_close_combat(a));
        if (mode == 0) mutable_all(*w)[a].arrested = true;
        else mutable_all(*w)[t].custody = true;
        for (int i = 0; i < 200 && !w->orders().bouts().empty(); ++i) one_tick(*w);
        EXPECT(!w->orders().in_close_combat(a));
        EXPECT(!w->orders().in_close_combat(t));
    }
}

// Mid-fight save: the records and the beaten bits come back, and both worlds
// carry on through identical decisions to the same ending.
GOC_TEST(close_combat_survives_a_save_mid_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    for (int i = 0; i < 12; ++i) one_tick(*w);
    EXPECT(!w->orders().bouts().empty());
    const auto before = w->orders().bouts();
    const std::string tmp = goctest::temp_fixture("goc_close_combat_midfight");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = fight_world(true);
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    const auto& after = w2->orders().bouts();
    EXPECT_EQ(after.size(), before.size());
    for (std::size_t k = 0; k < after.size() && k < before.size(); ++k) {
        EXPECT_EQ(after[k].self, before[k].self);
        EXPECT_EQ(after[k].opp1, before[k].opp1);
        EXPECT_EQ(after[k].phase, before[k].phase);
        EXPECT_EQ(after[k].word, before[k].word);
    }
    const Run r1 = run_fight(*w, a, t, 3000);
    const Run r2 = run_fight(*w2, a, t, 3000);
    EXPECT(w->orders().bouts().empty());
    EXPECT(w2->orders().bouts().empty());
    EXPECT_EQ(r1.order_done, r2.order_done);
    const Entity& x = w->entities().all()[a];
    const Entity& y = w2->entities().all()[a];
    EXPECT_EQ(x.fine_col, y.fine_col);
    EXPECT_EQ(x.fine_row, y.fine_row);
    EXPECT_EQ(x.beaten, y.beaten);
    std::error_code ec;
    fs::remove(tmp, ec);
}

// One save with no fight stays loadable by the v59-shaped default: no records.
GOC_TEST(close_combat_switch_off_makes_no_records) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(false);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    for (int i = 0; i < 800; ++i) {
        one_tick(*w);
        EXPECT(w->orders().bouts().empty());
    }
}

// The cues: one per event frame, and the strike rows do not repeat frame after
// frame while an animation sits clamped on its last frame.
GOC_TEST(close_combat_event_frames_are_one_shots) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    const Run r = run_fight(*w, a, t, 6000);
    EXPECT(r.start >= 0);
    // A move runs at most once per pick; the cap says what a repeat would look
    // like: hundreds, not a handful.
    EXPECT(r.cues + r.kicks + r.coups < 64);
}

// Staged (World::debug_stage_fight): an opponent who is down at a pick takes the
// kick (move 14, action 12); with a pistol in hand, his stamina at 1 and a landed
// swing, the coup (move 15, action 14). Each plays its one-shot at its event frame
// and nobody dies of either. In play neither pick is reached: the walk the
// knock-down pushes on the attacker ends the pairing first.
GOC_TEST(close_combat_staged_kick_and_coup) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    for (int coup = 0; coup < 2; ++coup) {
        bool seen = false;
        int tries = 0;
        for (; tries < 24 && !seen; ++tries) {
            auto w = fight_world(true);
            EXPECT(w.has_value());
            if (!w) return;
            w->debug_burn_rng(tries * 7);
            one_tick(*w);   // the order system takes its world context at the first tick
            const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
            stage_adjacent(*w, a, t);
            auto& all = mutable_all(*w);
            all[a].skills_aux[1] = 255;   // Fists and Knives: the swing lands
            all[a].skills_aux[4] = 255;
            all[t].stealth = 0;
            if (coup) all[a].weapon = 9;
            w->debug_stage_fight(a, t, 0x8000u | ((coup ? 1u : 15u) << 10));
            int kicks = 0, coups = 0;
            for (int i = 0; i < 600 && !w->orders().bouts().empty(); ++i) {
                one_tick(*w);
                for (const auto& c : w->orders().take_combat_cues()) {
                    if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimKick) ++kicks;
                    if (c.category == goc::core::OrderSystem::CombatSoundCue::kAnimCoup) ++coups;
                }
            }
            EXPECT(w->orders().bouts().empty());
            EXPECT(w->entities().all()[a].alive);
            EXPECT(w->entities().all()[t].alive);
            EXPECT(coups <= 1);   // stamina 1: the coup is the last blow
            seen = coup ? coups == 1 : kicks > 0;
        }
        EXPECT(seen);
        std::printf("  %s seen after %d staged fight(s)\n", coup ? "coup" : "kick", tries);
    }
}
// ---- the soak measurement (GOC_SOAK class, -s9) --------------------
namespace {

struct SoakRead {
    int end_week = 0, outcome = 0, best_w5 = -1, best_w10 = -1, best_w14 = -1, pass100 = -1;
    int cap_hits = 0;
    long long cash_w5 = 0, cash_w10 = 0;   // the human's
    int assault_orders = 0, records_made = 0, peak_records = 0, longest_updates = 0;
    int left_fighting = 0, beaten_left = 0;
    int sets[16] = {};   // a hood's fighting set as his record is made (0x5D7110 case 0xD)
};

// An idle Scene1 like the pacing tests (the app's week, retail's scenario byte),
// but with the real tables, so the switch is live. `crew_fights`: the player also
// sends a hood at a rival hood every week.
SoakRead soak_read(bool on, int weeks, bool crew_fights, std::uint32_t seed = 0) {
    SoakRead out;
    auto w = fight_world(on);
    if (!w || !w->grid()) return out;
    wire_app_chargen_table(*w);   // the men the app's gangs hire
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    w->set_opponents_ai(0);
    if (seed != 0) w->debug_burn_rng(static_cast<int>(seed));
    std::vector<std::uint8_t> was_on_assault;
    std::vector<std::uint8_t> had_record;
    was_on_assault.resize(w->entities().all().size());
    had_record.resize(w->entities().all().size());
    while (static_cast<int>(w->week()) < weeks && w->outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w->week();
        if (crew_fights) {
            for (int k = 0; k < 3; ++k) {
                const std::size_t a = find_hood(*w, 0, k + 1), t = find_hood(*w, 1 + (k % 2), k + 1);   // not the boss
                if (a < w->entities().all().size() && t < w->entities().all().size())
                    issue_assault(*w, a, t);
            }
        }
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) {
            w->advance(0.25);
            (void)w->orders().take_combat_cues();
            const auto& all = w->entities().all();
            if (was_on_assault.size() < all.size()) {
                was_on_assault.resize(all.size());
                had_record.resize(all.size());
            }
            for (std::size_t i = 0; i < all.size(); ++i) {
                if (all[i].kind != EntityKind::Person || all[i].gang < 0) continue;
                const auto* q = w->orders().queue(i);
                const bool assault = q && q->current() && q->current()->kind == OrderKind::AssaultPerson;
                if (assault && !was_on_assault[i]) ++out.assault_orders;
                was_on_assault[i] = assault ? 1 : 0;
            }
            std::fill(had_record.begin(), had_record.end(), std::uint8_t{0});
            for (const auto& r : w->orders().bouts()) {
                if (r.age > out.longest_updates) out.longest_updates = r.age;
                if (r.age == 1) {
                    ++out.records_made;
                    const Entity& f = all[r.self];
                    if (f.raw_tag == 28 || f.raw_tag == 29 || f.raw_tag == 31) ++out.sets[f.anim_set & 15];
                }
            }
            if (static_cast<int>(w->orders().bouts().size()) > out.peak_records)
                out.peak_records = static_cast<int>(w->orders().bouts().size());
        }
        if (guard >= 30000) break;
        int best = 0;
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g) {
            if (!w->gangs()[g].active || w->gangs()[g].human) continue;
            const int b = w->grid()->claimed_blocks(static_cast<int>(g));
            if (b > best) best = b;
        }
        if (w->week() == 5) out.best_w5 = best;
        if (w->week() == 10) out.best_w10 = best;
        if (w->week() == 14) out.best_w14 = best;
        if (out.pass100 < 0 && best >= 100) out.pass100 = static_cast<int>(w->week());
        if (w->week() == 5) out.cash_w5 = static_cast<long long>(w->gangs()[0].cash);
        if (w->week() == 10) out.cash_w10 = static_cast<long long>(w->gangs()[0].cash);
    }
    out.end_week = static_cast<int>(w->week());
    out.outcome = static_cast<int>(w->outcome());
    for (int i = 0; i < 2000 && !w->orders().bouts().empty(); ++i) w->advance(0.25);
    out.left_fighting = static_cast<int>(w->orders().bouts().size());
    out.cap_hits = static_cast<int>(w->orders().bout_cap_hits());
    for (const Entity& e : w->entities().all())
        if (e.beaten != 0) ++out.beaten_left;
    return out;
}

void print_read(const char* name, std::uint32_t seed, const SoakRead& r) {
    std::printf(
        "  %s seed %u: end wk %d outcome %d, best w5 %d w10 %d w14 %d, 100 blocks wk %d; assault "
        "orders %d, records %d, peak %d, longest %d updates, cap hits %d, left fighting %d; human "
        "cash w5 %lld w10 %lld\n",
        name, seed, r.end_week, r.outcome, r.best_w5, r.best_w10, r.best_w14, r.pass100,
        r.assault_orders, r.records_made, r.peak_records, r.longest_updates, r.cap_hits,
        r.left_fighting, r.cash_w5, r.cash_w10);
    std::printf("    hood sets:");
    for (int s = 0; s < 16; ++s)
        if (r.sets[s] != 0) std::printf(" set %d x%d", s, r.sets[s]);
    std::printf("\n");
}

bool soak_on() {
    char buf[8] = {};
    std::size_t n = 0;
#ifdef _MSC_VER
    return getenv_s(&n, buf, sizeof(buf), "GOC_SOAK") == 0 && n != 0;
#else
    (void)buf; (void)n;
    return std::getenv("GOC_SOAK") != nullptr;
#endif
}

}  // namespace

GOC_TEST(close_combat_switch_on_soak_reads) {
    if (!install_present() || !soak_on()) {
        std::printf("  (skipped: GOC_SOAK=1 runs this)\n");
        return;
    }
    // Four RNG streams of Scene1, 20 weeks, close combat on. "idle": nobody plays,
    // as in retail's idle capture, where the AI ran no fight in 15 weeks. "crew": a
    // scripted player also sends three hoods at rival hoods every week, so each
    // stream holds real fights. GOC_CC_SEEDS=1 adds the idle streams with it off, for
    // the before/after table
    char more[4] = {};
    std::size_t more_n = 0;
    (void)getenv_s(&more_n, more, sizeof(more), "GOC_CC_SEEDS");
    int fights = 0;
    for (std::uint32_t seed : {0u, 11u, 22u, 33u}) {
        if (more_n != 0) print_read("off ", seed, soak_read(false, 20, false, seed));
        const SoakRead idle = soak_read(true, 20, false, seed);
        print_read("idle", seed, idle);
        const SoakRead crew = soak_read(true, 20, true, seed);
        print_read("crew", seed, crew);
        // Every fight ended by itself: nobody left in a goal, and no record lived to
        // the recode's update cap.
        EXPECT_EQ(idle.left_fighting, 0);
        EXPECT_EQ(idle.cap_hits, 0);
        EXPECT_EQ(crew.left_fighting, 0);
        EXPECT_EQ(crew.cap_hits, 0);
        fights += crew.records_made;
    }
    EXPECT(fights > 0);
}

// ---- review of the S9 / S10 code ----------------------------
namespace {

int px_x(const Entity& e) { return 96 * static_cast<int>(e.fine_col) + e.sub_x; }
int px_y(const Entity& e) { return 96 * static_cast<int>(e.fine_row) + e.sub_y; }

}  // namespace

// Phase 7's approach is 0x4089C2 / 0x403B98 on the heading 0x4056BE gives: 4 px an
// update along it. A pair a cell apart with a 2 px cross offset closes at that
// pace; the man does not jump.
GOC_TEST(close_combat_approach_never_jumps) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    one_tick(*w);
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    mutable_all(*w)[t].sub_y = 50;
    issue_assault(*w, a, t);
    int worst = 0, moved = 0;
    for (int i = 0; i < 600; ++i) {
        const bool had_a = w->orders().in_close_combat(a), had_t = w->orders().in_close_combat(t);
        const Entity ea = w->entities().all()[a], et = w->entities().all()[t];
        one_tick(*w);
        (void)w->orders().take_combat_cues();
        const Entity& na = w->entities().all()[a];
        const Entity& nt = w->entities().all()[t];
        if (had_a && w->orders().in_close_combat(a)) {
            const int d = std::max(std::abs(px_x(na) - px_x(ea)), std::abs(px_y(na) - px_y(ea)));
            worst = std::max(worst, d);
            moved += d;
        }
        if (had_t && w->orders().in_close_combat(t)) {
            const int d = std::max(std::abs(px_x(nt) - px_x(et)), std::abs(px_y(nt) - px_y(et)));
            worst = std::max(worst, d);
            moved += d;
        }
        if (i > 20 && w->orders().bouts().empty()) break;
    }
    std::printf("  largest move in one tick of the fight: %d px (moved %d px in all)\n", worst, moved);
    EXPECT(moved > 0);
    EXPECT(worst <= 4);
}

// A fight beside a wall: the approach, the picker's 5 px step and the sidestep walk
// do not carry a man off the street into a cell nobody can walk.
GOC_TEST(close_combat_by_a_wall_stays_on_the_street) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int stranded = 0, fights = 0;
    for (int seed = 0; seed < 16; ++seed) {
        auto w = fight_world(true);
        EXPECT(w.has_value());
        if (!w) return;
        if (seed != 0) w->debug_burn_rng(seed * 7);
        one_tick(*w);
        const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
        auto& all = mutable_all(*w);
        // A street cell whose east neighbour cannot be walked, nearest the attacker.
        bool placed = false;
        for (int r = 0; r < 120 && !placed; ++r)
            for (int c = 0; c < 120 && !placed; ++c) {
                const int cc = all[a].fine_col + c, rr = all[a].fine_row + r;
                if (!w->movement().walkable(cc, rr) || w->movement().walkable(cc + 1, rr)) continue;
                all[a].fine_col = all[t].fine_col = static_cast<std::uint16_t>(cc);
                all[a].fine_row = all[t].fine_row = static_cast<std::uint16_t>(rr);
                all[a].sub_x = 60;
                all[t].sub_x = 90;
                all[a].sub_y = all[t].sub_y = 48;
                placed = true;
            }
        EXPECT(placed);
        if (!placed) return;
        issue_assault(*w, a, t);
        const Run r = run_fight(*w, a, t, 5000);
        if (r.start >= 0) ++fights;
        for (const std::size_t i : {a, t}) {
            const Entity& e = w->entities().all()[i];
            if (!w->movement().walkable(e.fine_col, e.fine_row)) ++stranded;
        }
    }
    std::printf("  %d fights by a wall, %d men left on a cell nobody can walk\n", fights, stranded);
    EXPECT(fights > 0);
    EXPECT_EQ(stranded, 0);
}

// The fighters are pinned the moment a save mid-fight is loaded, not one update
// later; and a save whose fight records are out of order or name a man twice is
// refused (bout_of searches them sorted by owner).
GOC_TEST(close_combat_load_pins_and_checks_the_records) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t a = find_hood(*w, 0), t = find_hood(*w, 1);
    stage_adjacent(*w, a, t);
    issue_assault(*w, a, t);
    for (int i = 0; i < 400 && !w->orders().in_close_combat(a); ++i) one_tick(*w);
    for (int i = 0; i < 12; ++i) one_tick(*w);
    const auto recs = w->orders().bouts();
    EXPECT_EQ(recs.size(), static_cast<std::size_t>(2));
    if (recs.size() != 2) return;
    const std::string tmp = goctest::temp_fixture("goc_close_combat_pins");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    {
        auto w2 = fight_world(true);
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
        for (const auto& r : w2->orders().bouts()) EXPECT(w2->movement().pinned(r.self));
    }
    // The two 26-byte records, found by their owner / opponent words.
    std::vector<std::uint8_t> img;
    {
        std::ifstream f(tmp, std::ios::binary);
        img.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    const auto le32 = [](std::uint32_t v) {
        return std::vector<std::uint8_t>{static_cast<std::uint8_t>(v), static_cast<std::uint8_t>(v >> 8),
                                         static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 24)};
    };
    std::vector<std::uint8_t> key = le32(recs[0].self);
    for (const std::uint8_t b : le32(recs[0].opp1)) key.push_back(b);
    std::vector<std::uint8_t> key2 = le32(recs[1].self);
    for (const std::uint8_t b : le32(recs[1].opp1)) key2.push_back(b);
    std::size_t at = img.size();
    for (std::size_t i = 12; i + 52 <= img.size(); ++i)
        if (std::equal(key.begin(), key.end(), img.begin() + static_cast<std::ptrdiff_t>(i)) &&
            std::equal(key2.begin(), key2.end(), img.begin() + static_cast<std::ptrdiff_t>(i + 26)))
            at = i;
    EXPECT(at < img.size());
    if (at >= img.size()) return;
    const auto stamp_and_load = [&](const std::vector<std::uint8_t>& bytes) {
        std::vector<std::uint8_t> out = bytes;
        std::uint32_t h = 2166136261u;   // FNV-1a-32 over the body, at bytes 8..11
        for (std::size_t i = 12; i < out.size(); ++i) { h ^= out[i]; h *= 16777619u; }
        for (int k = 0; k < 4; ++k) out[8 + static_cast<std::size_t>(k)] = static_cast<std::uint8_t>(h >> (8 * k));
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
        }
        auto w3 = fight_world(true);
        return w3 && goc::core::load_world_state(*w3, "Scene1", tmp);
    };
    EXPECT(stamp_and_load(img));   // the stamp is right: the untouched image loads
    std::vector<std::uint8_t> swapped = img;
    std::swap_ranges(swapped.begin() + static_cast<std::ptrdiff_t>(at),
                     swapped.begin() + static_cast<std::ptrdiff_t>(at + 26),
                     swapped.begin() + static_cast<std::ptrdiff_t>(at + 26));
    EXPECT(!stamp_and_load(swapped));
    std::vector<std::uint8_t> twice = img;
    std::copy(twice.begin() + static_cast<std::ptrdiff_t>(at), twice.begin() + static_cast<std::ptrdiff_t>(at + 26),
              twice.begin() + static_cast<std::ptrdiff_t>(at + 26));
    EXPECT(!stamp_and_load(twice));
    std::error_code ec;
    fs::remove(tmp, ec);
}

// The beaten man's Stop (0x5DE580): frames + 32 + rng & 0x1F on his knees, frames +
// 64 + rng & 0x3F down. The record keeps it in a byte; the longest the stock bank
// can ask for, by set.
GOC_TEST(close_combat_recover_wait_fits_its_byte) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    const auto& a = assets();
    EXPECT(a.actions.has_value());
    if (!a.actions) return;
    goc::core::BoutTables bt;
    bt.actions = &*a.actions;
    bt.shapes = &a.anim_shapes;
    int longest = 0, longest_set = -1, longest_action = 0;
    for (int set = 0; set < 16; ++set)
        for (const int action : {20, 19}) {
            const int row = a.actions->anim_for(set, action);
            for (int facing = 0; facing < 8; ++facing) {
                const int wait = goc::core::bout_anim_frames(bt, row, facing) + (action == 20 ? 32 + 31 : 64 + 63);
                if (wait > longest) { longest = wait; longest_set = set; longest_action = action; }
            }
        }
    std::printf("  longest Stop the stock bank asks for: %d updates (set %d, action %d)\n", longest,
                longest_set, longest_action);
    EXPECT(longest <= 255);
}

// ---- the weekly reset ends a fight ----------------
namespace {

// A tag-29 member on his gang's payroll: the people the weekly reset sends home.
std::size_t find_paid_hood(World& w, int gang) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.gang == gang && e.on_map() &&
            e.raw_tag == 29 && e.wage > 0 && !e.arrested && !e.aboard)
            return i;
    }
    return all.size();
}

}  // namespace

// Goal 13 sits on the person's order (vt+0xB0 0x5DE500 reads the top goal of the
// order's stack, order +0x54), and the weekly person reset 0x460300 deletes that
// order (L63-L67, @0x46038E) before it sets him in his gang's HQ (L74-L82): the
// fight ends with it. Before, the record outlived the reset: two rival hoods sent
// home to HQs 40 rows apart kept walking at each other in phase 7 until the
// recode's update cap (crew seed 22 of the soak, 2,044 updates).
GOC_TEST(s20_weekly_reset_ends_a_fight) {
    if (!install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = fight_world(true);
    EXPECT(w.has_value());
    if (!w) return;
    w->set_ticks_per_week(2400);
    one_tick(*w);
    const std::size_t a = find_paid_hood(*w, 0), t = find_paid_hood(*w, 1);
    EXPECT(a < w->entities().all().size());
    EXPECT(t < w->entities().all().size());
    if (a >= w->entities().all().size() || t >= w->entities().all().size()) return;
    // Up to the last tick of week 0, then the pair in contact.
    std::uint64_t step = 0;
    for (int guard = 0; guard < 100000 && w->week() == 0; ++guard) {
        const std::uint64_t before = w->week_progress_ticks();
        if (step != 0 && before + 2 * step >= w->ticks_per_week()) break;
        one_tick(*w);
        if (w->week() == 0) step = std::max<std::uint64_t>(step, w->week_progress_ticks() - before);
    }
    EXPECT_EQ(static_cast<int>(w->week()), 0);
    stage_adjacent(*w, a, t);
    w->debug_stage_fight(a, t, goc::core::bout_word::kStaminaMask);
    EXPECT(w->orders().in_close_combat(a));
    EXPECT(w->orders().in_close_combat(t));
    for (int guard = 0; guard < 200 && w->week() == 0; ++guard) one_tick(*w);
    EXPECT_EQ(static_cast<int>(w->week()), 1);
    const auto& all = w->entities().all();
    const auto& g0 = w->gangs()[0];
    const auto& g1 = w->gangs()[1];
    std::printf("  after the reset: a in goal 13 %d at (%d,%d) [HQ (%d,%d)], t in goal 13 %d at "
                "(%d,%d) [HQ (%d,%d)], records %zu\n",
                w->orders().in_close_combat(a) ? 1 : 0, all[a].fine_col, all[a].fine_row,
                g0.hq_col, g0.hq_row, w->orders().in_close_combat(t) ? 1 : 0, all[t].fine_col,
                all[t].fine_row, g1.hq_col, g1.hq_row, w->orders().bouts().size());
    EXPECT(!w->orders().in_close_combat(a));
    EXPECT(!w->orders().in_close_combat(t));
    EXPECT(std::none_of(w->orders().bouts().begin(), w->orders().bouts().end(),
                        [&](const goc::core::BoutRecord& r) { return r.self == a; }));
    EXPECT(std::none_of(w->orders().bouts().begin(), w->orders().bouts().end(),
                        [&](const goc::core::BoutRecord& r) { return r.self == t; }));
    // He stands at home: 0x460300 L75-L78 (action 2, its row, frame 0).
    EXPECT_EQ(static_cast<int>(all[a].fine_col), g0.hq_col);
    EXPECT_EQ(static_cast<int>(all[a].fine_row), g0.hq_row);
    EXPECT_EQ(static_cast<int>(all[a].action), 2);
}
