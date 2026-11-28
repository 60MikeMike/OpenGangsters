// (2026-11-17): the AI Collect's take reaches the books at the order's end, and the
// Collect's per-block timeline (retail capture).
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/move/movement.h"
#include "core/orders/group_time.h"
#include "core/sim/ai_teams.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Cell;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool s34_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> s34_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

bool s34_env(const char* name) {
#ifdef _MSC_VER
    char buf[16];
    std::size_t len = 0;
    return getenv_s(&len, buf, sizeof(buf), name) == 0 && len != 0;
#else
    return std::getenv(name) != nullptr;
#endif
}

// The people bank's walk shapes, as game/app_assets.cpp builds them and game/session.cpp
// hands them to the world (the probe below reads the app's strides; the harness helper
// does the same for the pacing readers).
void s34_people_bank(World& w) {
    static const goc::core::AnimBankShape shapes = [] {
        goc::core::AnimBankShape out;
        const auto pal = goc::assets::Palette::load_jasc(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
        if (!pal) return out;
        const auto bank = goc::assets::PeopleBank::load(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal);
        if (!bank) return out;
        out.resize(bank->anim_count());
        for (std::size_t a = 0; a < bank->anim_count(); ++a) {
            const goc::assets::PeopleAnim& anim = bank->anim(a);
            out[a].resize(anim.size());
            for (std::size_t f = 0; f < anim.size(); ++f) {
                goc::core::AnimFacingShape sh;
                sh.n_frames = static_cast<std::uint8_t>(anim[f].frames.size());
                sh.strides.assign(anim[f].rates.begin(), anim[f].rates.end());
                out[a][f] = std::move(sh);
            }
        }
        return out;
    }();
    static const auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    if (shapes.empty() || !actions) return;
    w.set_actions_table(&*actions);
    w.set_anim_shapes(shapes);
}

// One AI Collect's cycles: ph0 (walk to the block) -> ph3 (serve, then CrimeTime[7]) -> ph0.
struct S34Cycle {
    std::uint64_t t0 = 0, t1 = 0, t2 = 0;   // walk start, at the block, dwell end (sim ticks)
    std::uint64_t tw = 0;                   // the walk to the door spent (ph2 entry; 0: none)
    int from_col = 0, from_row = 0, to_col = 0, to_row = 0;
    int cells = 0;        // cells crossed on the walk
    int diagonal = 0;     // of them, crossings that moved both axes
    unsigned src = 0;     // the walk's planners (bit n: MovementSystem plan_src n)
};

int s34_median(std::vector<int> v) {
    if (v.empty()) return -1;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace

// Probe (GOC_S34_PROBE=1; GOC_S34_SPEED=0..4, default 0 = speed 1): every AI Collect of
// Scene1's week 0, cut at the exec's phase steps, against C16's table (.3,
// speed 1: walk0 median 694 ticks, 122 a Manhattan cell; walk1 86; dwell 334; block 1,116).
GOC_TEST(s34_probe_ai_collect_block_timeline) {
    if (!s34_env("GOC_S34_PROBE")) { std::printf("  (skipped: GOC_S34_PROBE unset)\n"); return; }
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    wire_app_combat_tables(*w);
    s34_people_bank(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    int level = 0;
#ifdef _MSC_VER
    {
        char buf[8];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_S34_SPEED") == 0 && len != 0)
            level = std::atoi(buf);
    }
#endif
    w->scheduler().set_speed_level(level);
    int probe_week = 0;
#ifdef _MSC_VER
    {
        char buf[8];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_S34_WEEK") == 0 && len != 0)
            probe_week = std::atoi(buf);
    }
#endif
    {
        int g0 = 0;
        while (w->week() < static_cast<std::uint32_t>(probe_week) && ++g0 < 400000) w->advance(0.25);
    }
    std::array<int, 4> g_orders{}, g_cycles{};
    struct Track {
        bool live = false;
        std::uint8_t phase = 0xFF;
        S34Cycle cur;
        std::uint64_t issued = 0;
        int cycles = 0;
        int col = 0, row = 0;
    };
    std::vector<Track> tr;
    std::vector<S34Cycle> done;
    std::vector<int> ends;   // order end, permille of the week
    int orders = 0, hoods = 0, heads = 0;
    const std::uint32_t wk0 = w->week();
    int guard = 0;
    const double dt = w->scheduler().tick_seconds();
    while (w->week() == wk0 && ++guard < 2000000) {
        w->advance(dt);   // about one base tick a call
        const auto& all = w->entities().all();
        if (tr.size() < all.size()) tr.resize(all.size());
        const std::uint64_t now = w->week_progress_ticks();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            const auto* q = w->orders().queue(i);
            const Order* o = q && q->has_current() ? q->current() : nullptr;
            const bool ai_collect = o && o->kind == OrderKind::CollectProtection && e.gang >= 1 &&
                                    e.gang <= 3;
            Track& t = tr[i];
            if (!ai_collect) {
                if (t.live) {
                    ends.push_back(static_cast<int>(now * 1000 / 24000));
                    t.live = false;
                }
                continue;
            }
            const std::uint8_t ph = o->phase();
            if (!t.live) {
                t = Track{};
                t.live = true;
                t.issued = now;
                ++orders;
                ++g_orders[static_cast<std::size_t>(e.gang)];
                if (e.raw_tag == 29) ++hoods;
                else ++heads;
            }
            if (ph <= 1 && t.phase <= 1) {
                if (e.fine_col != t.col || e.fine_row != t.row) {
                    ++t.cur.cells;
                    if (e.fine_col != t.col && e.fine_row != t.row) ++t.cur.diagonal;
                }
                const auto wp = w->movement().walk_probe(i);
                if (wp.plan_src < 8) t.cur.src |= 1u << wp.plan_src;
            }
            t.col = e.fine_col;
            t.row = e.fine_row;
            if (ph != t.phase) {
                if (ph == 0) {   // a walk to the next block begins
                    if (t.phase == 3) {
                        t.cur.t2 = now;
                        done.push_back(t.cur);
                        ++t.cycles;
                        ++g_cycles[static_cast<std::size_t>(e.gang)];
                    }
                    t.cur = S34Cycle{};
                    t.cur.t0 = now;
                    t.cur.from_col = e.fine_col;
                    t.cur.from_row = e.fine_row;
                } else if (ph == 2) {
                    t.cur.tw = now;
                } else if (ph == 3) {
                    t.cur.t1 = now;
                    t.cur.to_col = o->dest_col;
                    t.cur.to_row = o->dest_row;
                }
                t.phase = ph;
            }
        }
    }
    std::vector<int> walk, dwell, per_cell, block, per_step, man_v, cells_v, walk0, walk1;
    int diag = 0, crossed = 0;
    std::array<int, 16> srcs{};
    for (const S34Cycle& c : done) {
        crossed += c.cells;
        diag += c.diagonal;
        ++srcs[c.src & 15u];
        cells_v.push_back(c.cells);
        const std::uint64_t we = c.tw ? c.tw : c.t1;   // the walk's end
        walk0.push_back(static_cast<int>(we - c.t0));
        walk1.push_back(static_cast<int>(c.t1 - we));
        if (c.cells > 0) per_step.push_back(static_cast<int>(we - c.t0) / c.cells);
        const int man = std::abs(c.to_col - c.from_col) + std::abs(c.to_row - c.from_row);
        const int wk = static_cast<int>(c.t1 - c.t0), dw = static_cast<int>(c.t2 - c.t1);
        walk.push_back(wk);
        dwell.push_back(dw);
        block.push_back(wk + dw);
        if (man > 0) per_cell.push_back(wk / man);
        man_v.push_back(man);
    }
    std::printf("  walk cells crossed median %d (Manhattan median %d), a crossed cell %d ticks; "
                "%d of %d crossings diagonal; planner masks:",
                s34_median(cells_v), s34_median(man_v), s34_median(per_step), diag, crossed);
    for (unsigned m = 0; m < 16; ++m)
        if (srcs[m]) std::printf(" %u:%d", m, srcs[m]);
    std::printf("\n");
    std::printf("  walk0 (to the door) median %d, walk1 (in) median %d\n", s34_median(walk0),
                s34_median(walk1));
    std::sort(ends.begin(), ends.end());
    std::printf("  speed level %d: %d AI Collects (%d on hoods, %d on heads), %zu full cycles\n",
                level, orders, hoods, heads, done.size());
    std::printf("  walk to the block median %d, a Manhattan cell %d; dwell %d; block %d (sim ticks)\n",
                s34_median(walk), s34_median(per_cell), s34_median(dwell), s34_median(block));
    std::printf("  week %d: Collects / full cycles g1 %d / %d, g2 %d / %d, g3 %d / %d\n", probe_week,
                g_orders[1], g_cycles[1], g_orders[2], g_cycles[2], g_orders[3], g_cycles[3]);
    std::printf("  ends (permille of the week):");
    for (const int e : ends) std::printf(" %d", e);
    std::printf("\n");
    EXPECT(orders > 0);
}

namespace {

// A racket shop for gang g on its own block (only it pays g there), with a till that covers
// the demand and a backlog, so the take is the demand plus the backlog (0x626EE0 modes 1 / 2).
Cell* s34_racket_shop(World& w, int g) {
    auto* grid = const_cast<goc::core::CityGrid*>(w.grid());
    const auto G = static_cast<std::size_t>(g);
    for (Cell& c : grid->cells_mutable()) {
        const int sa = c.fine_col % 5, sb = c.fine_row % 5;
        if (sa < 1 || sa > 3 || sb < 1 || sb > 3) continue;
        if ((c.type != 3 && c.type != 9) || !c.occupied) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.runner_gang >= 0 || c.runner_entity != 0 || c.premises || c.closed_weeks != 0 ||
            c.biz_kind == 0x80)
            continue;
        const int bx = c.fine_col / 5, by = c.fine_row / 5;
        for (int a = 0; a < 5; ++a)
            for (int b = 0; b < 5; ++b) {
                Cell* o = grid->at_mutable(static_cast<std::uint32_t>(bx * 5 + a),
                                           static_cast<std::uint32_t>(by * 5 + b));
                if (o && o != &c && o->racket_gang == g) o->racket_gang = -1;
            }
        c.racket_gang = static_cast<std::int8_t>(g);
        c.racket_level = 2;
        c.occ_fear[G] = 255;
        c.occ_hostility[G] = 0;
        c.biz_till = 5000;
        c.biz_backlog = 3000;
        return &c;
    }
    return nullptr;
}

bool s34_park_near(World& w, std::size_t ent, int tc, int tr) {
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    for (int r = 1; r <= 5; ++r)
        for (int dy = -r; dy <= r; ++dy)
            for (int dx = -r; dx <= r; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                if (mv.walkable(tc + dx, tr + dy)) {
                    all[ent].fine_col = static_cast<std::uint16_t>(tc + dx);
                    all[ent].fine_row = static_cast<std::uint16_t>(tr + dy);
                    return true;
                }
            }
    return false;
}

// Runs an AI Collect (task 7's order as World::run_weekly_gang_ai plants it: kOrderAutoIssued)
// for `runner` on `shop` until it ends. Returns the take (-1: it did not end).
long long s34_run_ai_collect(World& w, std::size_t runner, Cell& shop) {
    if (!s34_park_near(w, runner, shop.fine_col, shop.fine_row)) return -1;
    const long long till0 = shop.biz_till;
    Order col;
    col.kind = OrderKind::CollectProtection;
    col.flags = goc::core::kOrderAutoIssued;
    col.dest_col = shop.fine_col;
    col.dest_row = shop.fine_row;
    w.orders().clear(runner);
    w.orders().assign(runner, col);
    for (int t = 0; t < 4000; ++t) {
        w.debug_run_ticks(1);
        if (!w.orders().queue(runner)->has_current()) return till0 - shop.biz_till;
    }
    return -1;
}

}  // namespace

// / (.4): retail's AI Collect hands its take in at the order's end.
// 0x4C5D70 calls 0x402040 -> 0x495770 when R+0xC & 0x20, (!0x80 || 0x8000) and the runner's
// +0xC0 is set (04C/004C5D70.txt L64-L68), with ecx = his +0xC0: kind 7 moves his +0x134 into
// the head's +0x180 and zeroes it. C16's run (counter 4) logged 29 hand-ins, and the runners'
// order words carry no 0x80 (0x20, 0x420, 0x1021, ...). A hood under a head: his take lands in
// the head's box. Before S34 the recode's gate read its own kOrderAutoIssued (bit 7) on the
// planted order as retail's 0x80, so no AI Collect handed in and the take stayed on the man.
GOC_TEST(s34_ai_collect_hands_its_take_to_the_head_at_the_end) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t hood = SIZE_MAX, head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 29 || e.gang < 1 ||
            e.gang > 3)
            continue;
        const std::uint32_t h1 =
            goc::core::crew_head_of(all, static_cast<std::uint32_t>(i) + 1);
        if (h1 == 0 || h1 == i + 1) continue;
        hood = i;
        head = h1 - 1;
    }
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    Cell* shop = s34_racket_shop(*w, all[hood].gang);
    EXPECT(shop != nullptr);
    if (!shop) return;
    all[hood].till = 0;
    all[head].team_box = 0;
    const long long take = s34_run_ai_collect(*w, hood, *shop);
    std::printf("  hood #%zu (head #%zu): take %lld, hood till %d, head box %d\n", hood, head, take,
                static_cast<int>(all[hood].till), static_cast<int>(all[head].team_box));
    EXPECT(take >= 3000);
    EXPECT_EQ(all[hood].till, 0);
    EXPECT_EQ(static_cast<long long>(all[head].team_box), take);
}

// The same hand-in when the head runs the Collect himself: 0x495770's ecx is his own +0xC0,
// which is himself (C16: 4 of the 29 hand-ins, e.g. 31/19225: 2,090 into his own +0x180).
GOC_TEST(s34_ai_collect_head_hands_in_to_himself) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && head == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 28 || e.gang < 1 ||
            e.gang > 3)
            continue;
        if (goc::core::crew_head_of(all, static_cast<std::uint32_t>(i) + 1) != i + 1) continue;
        head = i;
    }
    EXPECT(head != SIZE_MAX);
    if (head == SIZE_MAX) return;
    Cell* shop = s34_racket_shop(*w, all[head].gang);
    EXPECT(shop != nullptr);
    if (!shop) return;
    all[head].till = 0;
    all[head].team_box = 0;
    const long long take = s34_run_ai_collect(*w, head, *shop);
    std::printf("  head #%zu: take %lld, till %d, box %d\n", head, take,
                static_cast<int>(all[head].till), static_cast<int>(all[head].team_box));
    EXPECT(take >= 3000);
    EXPECT_EQ(all[head].till, 0);
    EXPECT_EQ(static_cast<long long>(all[head].team_box), take);
}

// Reader (GOC_S34_LANES=1; GOC_S34_STREAMS, default 1; GOC_S34_WEEKS, default 6): each AI
// gang's lanes (legal / illegal) at each rollover, s2's set-up (the app's tables, week 24000,
// scenario byte 0, speed 4) with the people bank, streams burning 11 * k as Q1's do. Retail:
// C3 week 5 g1 22,650 illegal / 1,432 legal; C3 counter 4 illegal 18,311 / 17,975 / 23,320;
// C16 counter 4 24,921 / 17,355 / 21,815.
GOC_TEST(s34_read_ai_lanes_by_week) {
    if (!s34_env("GOC_S34_LANES")) { std::printf("  (skipped: GOC_S34_LANES unset)\n"); return; }
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    int streams = 1, weeks = 6;
#ifdef _MSC_VER
    {
        char buf[8];
        std::size_t len = 0;
        if (getenv_s(&len, buf, sizeof(buf), "GOC_S34_STREAMS") == 0 && len != 0)
            streams = std::max(1, std::atoi(buf));
        if (getenv_s(&len, buf, sizeof(buf), "GOC_S34_WEEKS") == 0 && len != 0)
            weeks = std::max(1, std::atoi(buf));
    }
#endif
    // [week][gang]: the illegal lane per stream.
    std::vector<std::array<std::vector<int>, 4>> ill(static_cast<std::size_t>(weeks) + 1);
    for (int k = 0; k < streams; ++k) {
        auto w = s34_scene1();
        EXPECT(w.has_value());
        if (!w) return;
        wire_app_crime_table(*w);
        wire_app_economics_table(*w);
        s34_people_bank(*w);
        w->set_ticks_per_week(24000);
        w->set_opponents_ai(0);
        w->scheduler().set_speed_level(4);
        if (k != 0) w->debug_burn_rng(11 * k);
        int guard = 0;
        for (int wk = 1; wk <= weeks; ++wk) {
            while (w->week() < static_cast<std::uint32_t>(wk) && ++guard < 400000) w->advance(0.25);
            if (w->week() < static_cast<std::uint32_t>(wk)) break;
            std::printf("  stream %d wk %d:", k, wk);
            for (int g = 1; g <= 3; ++g) {
                const auto& led = w->last_week().gang_ledgers[static_cast<std::size_t>(g)];
                std::printf(" g%d %lld / %lld;", g, static_cast<long long>(led.legal_income),
                            static_cast<long long>(led.illegal_income));
                ill[static_cast<std::size_t>(wk)][static_cast<std::size_t>(g)].push_back(
                    static_cast<int>(led.illegal_income));
            }
            std::printf("\n");
            // What waits on the men after the remit: boxes (held / on men in custody) and tills.
            std::printf("    carried:");
            for (int g = 1; g <= 3; ++g) {
                long long box = 0, box_held = 0, till = 0;
                for (const Entity& e : w->entities().all()) {
                    if (e.kind != EntityKind::Person || e.gang != g || !e.alive) continue;
                    box += e.team_box;
                    if (e.arrested || e.custody) box_held += e.team_box;
                    till += e.till;
                }
                std::printf(" g%d box %lld (held %lld) till %lld;", g, box, box_held, till);
            }
            std::printf("\n");
        }
    }
    for (int wk = 1; wk <= weeks; ++wk)
        std::printf("  median illegal wk %d: g1 %d g2 %d g3 %d\n", wk,
                    s34_median(ill[static_cast<std::size_t>(wk)][1]),
                    s34_median(ill[static_cast<std::size_t>(wk)][2]),
                    s34_median(ill[static_cast<std::size_t>(wk)][3]));
}

// S34 (.1 / C16.3): the Collect walks to the block's door and in. ph0 moves R+0x14 to
// the business cell's door point (0x607530) and pushes the walk there; ph1, the walk spent,
// walks him onto the business cell (0x4C56E0(0)); ph2 is one update; ph3's first call serves.
// C16's speed-1 cycles: walk to the door median 694 ticks (95 a crossed cell, axis by axis),
// the walk in 86, the dwell 334. The recode's man stands at the door for the walk in (its
// walkers do not enter built cells). Before S34 the leg stopped within 2 cells of the shop and
// served at once: a cell short of the door, with no walk in.
GOC_TEST(s34_collect_walks_to_the_door_then_in) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t runner = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && runner == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind == EntityKind::Person && e.alive && e.raw_tag == 29 && e.gang >= 1 &&
            e.gang <= 3)
            runner = i;
    }
    EXPECT(runner != SIZE_MAX);
    if (runner == SIZE_MAX) return;
    Cell* shop = s34_racket_shop(*w, all[runner].gang);
    EXPECT(shop != nullptr);
    if (!shop) return;
    // Start him on a street cell 8-12 cells (Manhattan) from the shop.
    bool placed = false;
    for (int d = 8; d <= 12 && !placed; ++d)
        for (int dx = -d; dx <= d && !placed; ++dx) {
            const int dy = d - std::abs(dx);
            const int c = shop->fine_col + dx, r = shop->fine_row + dy;
            if (!w->movement().walkable(c, r)) continue;
            all[runner].fine_col = static_cast<std::uint16_t>(c);
            all[runner].fine_row = static_cast<std::uint16_t>(r);
            placed = true;
        }
    EXPECT(placed);
    if (!placed) return;
    const long long till0 = shop->biz_till;
    Order col;
    col.kind = OrderKind::CollectProtection;
    col.flags = goc::core::kOrderAutoIssued;
    col.dest_col = shop->fine_col;
    col.dest_row = shop->fine_row;
    w->orders().clear(runner);
    w->orders().assign(runner, col);
    int last_move = -1, served = -1, serve_col = -1, serve_row = -1;
    int pc = all[runner].fine_col, pr = all[runner].fine_row, psx = all[runner].sub_x,
        psy = all[runner].sub_y;
    for (int t = 0; t < 6000 && served < 0; ++t) {
        w->debug_run_ticks(1);
        const Entity& e = all[runner];
        if (e.fine_col != pc || e.fine_row != pr || e.sub_x != psx || e.sub_y != psy) last_move = t;
        pc = e.fine_col;
        pr = e.fine_row;
        psx = e.sub_x;
        psy = e.sub_y;
        if (shop->biz_till < till0) {
            served = t;
            serve_col = e.fine_col;
            serve_row = e.fine_row;
        }
    }
    const int gap = std::max(std::abs(serve_col - shop->fine_col), std::abs(serve_row - shop->fine_row));
    std::printf("  served @%d from (%d,%d), %d from the shop (%d,%d); stood %d ticks first\n", served,
                serve_col, serve_row, gap, shop->fine_col, shop->fine_row, served - last_move);
    EXPECT(served >= 0);
    EXPECT_EQ(gap, 1);
    EXPECT(w->movement().walkable(serve_col, serve_row));
    EXPECT(served - last_move >= 40);   // the walk in: >= 52 px at 2 px an update
}

// S34 / C17.1: 0x4917D0 costs each AI order from team+0x250, which held the gang's HQ cell at
// every call of C17's run, not the group lead's cell. A Collect whose tour from the HQ fills
// most of the week (task 7's own trim, 0x6756F0 against 12,000) is kept even when every free man
// of the gang stands at the far end of the map; costed from the lead's cell it ran over the week
// and was dropped ("order time over the week"), which C17 never saw (0x492160 never fired).
GOC_TEST(s34_bind_costs_the_collect_from_the_hq) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t g = 2;
    const auto& gd = w->gangs()[g];
    const int hc = gd.hq_col, hr = gd.hq_row;
    EXPECT(hc >= 0 && hr >= 0);
    if (hc < 0 || hr < 0) return;
    const auto bw = static_cast<std::uint16_t>(w->grid()->width());
    const auto bh = static_cast<std::uint16_t>(w->grid()->height());
    goc::core::OrderArea work;
    work.resize(bw, bh);
    for (std::uint16_t br = 0; br < bh; ++br)
        for (std::uint16_t bc = 0; bc < bw; ++bc) {
            const auto* claims = w->grid()->block_claims(bc, br);
            if (claims && (*claims)[g] > 0) work.set(bc, br);
        }
    goc::core::OrderTimeEnv env;   // no Crime table, as the world here (both price alike)
    env.grid = w->grid();
    env.entities = &w->entities();
    Order o;
    o.kind = OrderKind::CollectProtection;
    o.flags = goc::core::kOrderAutoIssued;
    o.area.resize(bw, bh);
    goc::core::collect_tour_fill(o, work, hc, hr, env);
    const int from_hq = goc::core::order_time_cost(o, hc, hr, false, env);
    EXPECT(o.area.count() > 0);
    // Every free man of g at the map corner farthest from the HQ.
    const int fw = static_cast<int>(bw) * 5, fh = static_cast<int>(bh) * 5;
    const int tc = hc < fw / 2 ? fw - 3 : 2, tr = hr < fh / 2 ? fh - 3 : 2;
    int far_c = -1, far_r = -1;
    for (int r = 0; r < 40 && far_c < 0; ++r)
        for (int d = -r; d <= r && far_c < 0; ++d)
            for (const auto& [c, rr] : {std::pair{tc + d, tr - r}, std::pair{tc + d, tr + r},
                                       std::pair{tc - r, tr + d}, std::pair{tc + r, tr + d}})
                if (far_c < 0 && w->movement().walkable(c, rr)) {
                    far_c = c;
                    far_r = rr;
                }
    EXPECT(far_c >= 0);
    if (far_c < 0) return;
    const int from_far = goc::core::order_time_cost(o, far_c, far_r, false, env);
    auto& all = w->entities_mutable().all_mutable();
    for (Entity& e : all)
        if (e.kind == EntityKind::Person && e.alive && e.gang == static_cast<int>(g)) {
            e.fine_col = static_cast<std::uint16_t>(far_c);
            e.fine_row = static_cast<std::uint16_t>(far_r);
        }
    goc::core::CapturedOrder c;
    c.order = o;
    const auto kept = w->debug_ai_schedule_week(g, {c});
    std::printf("  tour %d blocks: %d from the HQ (%d,%d), %d from (%d,%d); kept %zu\n",
                o.area.count(), from_hq, hc, hr, from_far, far_c, far_r, kept.size());
    EXPECT(from_hq <= goc::core::kGroupTimeBudget);
    EXPECT(from_far > goc::core::kGroupTimeBudget);   // the set-up: the lead's cell would drop it
    EXPECT_EQ(kept.size(), 1u);
}

// S34b / C17.1 step 2: the team sizes. C17GRP
// logged every group of 0x6D4690's bind before (want +0x28 clamped, big +0x2A) and after (the
// team's +0x1AC + 1) for Scene1 counters 0-5, g1-g3, with the free count. ai_assign_men's three
// passes give each of the 18 binds' 146 teams retail's size. So the recode's smaller Collect teams
// (g2 5-6 men against retail's 6-8) are not the bind's: its free pool is (b).
GOC_TEST(s34_assign_men_sizes_every_c17_team) {
    struct G { int want, big, size; };
    struct Bind { int counter, gang, avail; std::vector<G> groups; };
    const std::vector<Bind> binds = {
        {0, 1, 13, {{3, 1, 2}, {10, 4, 4}, {7, 2, 2}, {1, 1, 1}, {7, 1, 1}, {6, 1, 1}, {5, 1, 1}, {1, 1, 1}}},
        {0, 2, 17, {{2, 1, 2}, {10, 4, 6}, {7, 2, 4}, {1, 1, 1}, {6, 1, 1}, {7, 1, 1}, {4, 1, 1}, {1, 1, 1}}},
        {0, 3, 22, {{2, 1, 2}, {10, 1, 7}, {10, 4, 9}, {3, 2, 3}, {1, 1, 1}}},
        {1, 1, 18, {{10, 1, 4}, {3, 1, 3}, {10, 4, 4}, {4, 2, 2}, {1, 1, 1}, {6, 1, 1}, {5, 1, 1}, {7, 1, 1}, {1, 1, 1}}},
        {1, 2, 21, {{2, 1, 2}, {10, 1, 4}, {10, 1, 3}, {10, 4, 5}, {4, 2, 2}, {5, 1, 1}, {5, 1, 1}, {4, 1, 1}, {1, 1, 1}, {1, 1, 1}}},
        {1, 3, 26, {{6, 1, 7}, {2, 1, 3}, {10, 4, 11}, {4, 2, 4}, {1, 1, 1}}},
        {2, 1, 28, {{10, 1, 6}, {6, 1, 5}, {10, 4, 7}, {4, 2, 4}, {1, 1, 1}, {5, 1, 2}, {5, 1, 1}, {7, 1, 1}, {1, 1, 1}}},
        {2, 2, 26, {{10, 1, 6}, {10, 1, 4}, {10, 4, 6}, {4, 2, 3}, {1, 1, 1}, {5, 1, 1}, {5, 1, 1}, {6, 1, 1}, {1, 1, 1}, {1, 1, 1}, {1, 1, 1}}},
        {2, 3, 25, {{6, 1, 7}, {10, 4, 11}, {5, 2, 6}, {1, 1, 1}}},
        {3, 1, 39, {{10, 1, 8}, {7, 1, 7}, {10, 4, 9}, {4, 2, 4}, {6, 1, 4}, {5, 1, 3}, {7, 1, 3}, {1, 1, 1}}},
        {3, 2, 35, {{10, 1, 7}, {10, 1, 6}, {10, 4, 8}, {4, 2, 4}, {1, 1, 1}, {1, 1, 1}, {5, 1, 3}, {6, 1, 1}, {7, 1, 1}, {4, 1, 1}, {1, 1, 1}, {1, 1, 1}}},
        {3, 3, 25, {{10, 1, 7}, {10, 1, 5}, {10, 4, 7}, {5, 2, 4}, {1, 1, 1}, {1, 1, 1}}},
        {4, 1, 51, {{10, 1, 10}, {7, 1, 7}, {10, 4, 10}, {4, 2, 4}, {1, 1, 1}, {6, 1, 6}, {7, 1, 7}, {5, 1, 5}, {1, 1, 1}}},
        {4, 2, 42, {{10, 1, 8}, {10, 1, 7}, {10, 4, 9}, {4, 2, 4}, {1, 1, 1}, {5, 1, 4}, {8, 1, 3}, {5, 1, 3}, {5, 1, 1}, {1, 1, 1}, {1, 1, 1}}},
        {4, 3, 41, {{10, 1, 11}, {10, 1, 11}, {10, 4, 10}, {5, 2, 5}, {4, 1, 4}}},
        {5, 1, 62, {{10, 1, 12}, {5, 1, 7}, {10, 4, 11}, {5, 2, 6}, {1, 1, 2}, {4, 1, 5}, {7, 1, 8}, {8, 1, 9}, {1, 1, 2}}},
        {5, 2, 44, {{10, 1, 8}, {10, 1, 7}, {10, 4, 9}, {5, 2, 5}, {1, 1, 1}, {1, 1, 1}, {5, 1, 4}, {7, 1, 3}, {6, 1, 2}, {4, 1, 2}, {2, 1, 1}, {1, 1, 1}}},
        {5, 3, 52, {{10, 1, 15}, {10, 4, 14}, {6, 2, 10}, {1, 1, 5}, {4, 1, 8}}},
    };
    int teams = 0;
    for (const Bind& b : binds) {
        std::vector<goc::core::AiGroup> groups;
        for (const G& x : b.groups) {
            goc::core::AiGroup gr;
            gr.wanted = x.want;
            gr.largest = x.big;
            groups.push_back(gr);
        }
        std::vector<goc::core::AiPoolMan> pool(static_cast<std::size_t>(b.avail));
        for (std::size_t k = 0; k < pool.size(); ++k) pool[k].entity = k;
        goc::core::ai_assign_men(groups, pool);
        for (std::size_t n = 0; n < groups.size(); ++n) {
            if (static_cast<int>(groups[n].men.size()) != b.groups[n].size)
                std::printf("  c%d g%d group %zu: %zu men, retail %d\n", b.counter, b.gang, n,
                            groups[n].men.size(), b.groups[n].size);
            EXPECT_EQ(static_cast<int>(groups[n].men.size()), b.groups[n].size);
            ++teams;
        }
    }
    EXPECT_EQ(teams, 146);
}

// S34b / C17.1: one task 7 plants a gang's Collects and Extorts under one serial, so 0x6D4290
// puts them in one group until its crew reaches 10 (c3 g2: [9 Collects, 1 Extort], then
// [9 Extorts]); a full group pushes the next one with the key.
GOC_TEST(s34_collects_and_extorts_share_the_serials_group) {
    std::vector<goc::core::AiPlanItem> v;
    for (int i = 0; i < 9; ++i) v.push_back({7, 1, 34, 0, 0});
    for (int i = 0; i < 10; ++i) v.push_back({18, 1, 34, 0, 0});
    const auto g = goc::core::ai_group_orders(v);
    EXPECT_EQ(g.size(), 2u);
    if (g.size() != 2) return;
    EXPECT_EQ(g[0].items.size(), 10u);
    EXPECT_EQ(g[0].crew, 10);
    EXPECT_EQ(g[1].items.size(), 9u);
    EXPECT_EQ(static_cast<int>(v[g[0].items.back()].kind), 18);
}

// S34b / C17.2 (step 3): at an AI week's schedule commit each row's man becomes a class-28 head
// whose +0xC0 is the team (0x48FF60 -> 0x496310 -> 0x495C00, copy 0x4D9C20 @0x495D47, hand-over
// 0x4C8BB0 @0x496A44); the team's own row is run by its class-31 record. C17 counters 0-5: the
// first 0x4CD730 call of every AI Collect ran on class 28 (87) or 31 (14), never a hood. Scene1's
// first AI weeks, s2's set-up: every man seen running an AI Collect is rank 28 (type 28 under a
// team, or the team's own type 31), none a hood.
GOC_TEST(s34_ai_collects_run_on_heads_never_hoods) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    std::vector<int> seen(w->entities().all().size() * 2 + 4096, 0);
    int heads28 = 0, teams31 = 0, hoods = 0, linked = 0;
    int guard = 0;
    while (w->week() < 2 && ++guard < 400000) {
        w->advance(0.25);
        const auto& all = w->entities().all();
        if (seen.size() < all.size()) seen.resize(all.size(), 0);
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (seen[i] || e.kind != EntityKind::Person || e.gang < 1 || e.gang > 3) continue;
            const auto* q = w->orders().queue(i);
            if (!q || !q->has_current() || q->current()->kind != OrderKind::CollectProtection)
                continue;
            seen[i] = 1;
            if (e.raw_tag == 28 && e.type_index == 28) {
                ++heads28;
                const std::uint32_t l1 = e.crew_leader_index1;
                if (l1 != 0 && l1 <= all.size() && all[l1 - 1].raw_tag == 28 &&
                    all[l1 - 1].type_index == 31)
                    ++linked;
            } else if (e.raw_tag == 28 && e.type_index == 31) {
                ++teams31;
            } else {
                ++hoods;
            }
        }
    }
    std::printf("  AI Collect runners (weeks 0-1): class-28 heads %d (under a class-31 team: %d), "
                "class-31 teams %d, others %d\n", heads28, linked, teams31, hoods);
    EXPECT(heads28 + teams31 >= 10);
    EXPECT_EQ(hoods, 0);
    EXPECT_EQ(linked, heads28);
}

// S34b / C17.3 (step 4): the release 0x6D6DA0 at each AI turn re-makes every
// class-31 team as a class-29 hood (C17REMAKE: 11-32 a counter) and last week's class-28 heads
// come back as hoods too: roster +0x13C is all class 29 before the plan. So at Scene1's week-1
// turn none of week 0's heads is still a rank-28 head, and no man is left in a released crew.
GOC_TEST(s34_ai_release_makes_last_weeks_heads_hoods) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    wire_app_economics_table(*w);
    w->set_ticks_per_week(24000);
    w->set_opponents_ai(0);
    w->scheduler().set_speed_level(4);
    std::vector<std::size_t> heads;
    int guard = 0;
    while (w->week() < 1 && ++guard < 400000) {
        heads.clear();
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const Entity& e = all[i];
            if (e.kind == EntityKind::Person && e.alive && e.gang >= 1 && e.gang <= 3 &&
                e.raw_tag == 28 && e.type_index == 28 && e.source_section != 15)
                heads.push_back(i);
        }
        w->advance(0.25);
    }
    EXPECT_EQ(w->week(), 1u);
    const auto& all = w->entities().all();
    int still = 0, to29 = 0, to31 = 0, stale = 0;
    for (const std::size_t i : heads) {
        const Entity& e = all[i];
        if (e.raw_tag == 28 && e.type_index == 28) ++still;
        else if (e.raw_tag == 29 && e.type_index == 29) ++to29;
        else if (e.raw_tag == 28 && e.type_index == 31) ++to31;   // this week's team again
    }
    for (const Entity& e : all) {
        if (e.kind != EntityKind::Person || e.gang < 1 || e.gang > 3 || e.crew_leader_index1 == 0 ||
            e.crew_leader_index1 > all.size())
            continue;
        const Entity& l = all[e.crew_leader_index1 - 1];
        if (l.raw_tag == 29) ++stale;   // a crew link to a hood
    }
    std::printf("  week 0's heads %zu: still heads %d, hoods %d, this week's teams %d; links to a "
                "hood %d\n", heads.size(), still, to29, to31, stale);
    EXPECT(heads.size() >= 5);
    EXPECT_EQ(still, 0);
    EXPECT_EQ(to29 + to31, static_cast<int>(heads.size()));
    EXPECT_EQ(stale, 0);
}

// S34b (.3): AI Extorts hand in as AI Collects do. C18 read the flag word 0 at the
// bind and 0x1021 at the end of every AI Extort (no 0x80), and 0x495770 ran at every Extort's
// end, the +0xC0 team record's +0x180 rising by the man's +0x134. A hood under a head ends an
// AI Extort (the planted marker set) holding a till: it lands in the head's box. Before S34b the
// gate read the marker as retail's 0x80 for every kind but Collect, so the till stayed on him.
GOC_TEST(s34_ai_extort_hands_its_take_to_the_head_at_the_end) {
    if (!s34_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s34_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_crime_table(*w);
    auto& all = w->entities_mutable().all_mutable();
    std::size_t hood = SIZE_MAX, head = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && hood == SIZE_MAX; ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || e.raw_tag != 29 || e.gang < 1 ||
            e.gang > 3)
            continue;
        const std::uint32_t h1 =
            goc::core::crew_head_of(all, static_cast<std::uint32_t>(i) + 1);
        if (h1 == 0 || h1 == i + 1) continue;
        hood = i;
        head = h1 - 1;
    }
    EXPECT(hood != SIZE_MAX);
    if (hood == SIZE_MAX) return;
    Cell* shop = s34_racket_shop(*w, all[hood].gang);
    EXPECT(shop != nullptr);
    if (!shop || !s34_park_near(*w, hood, shop->fine_col, shop->fine_row)) return;
    all[hood].till = 1234;
    all[head].team_box = 0;
    Order ex;
    ex.kind = OrderKind::ExtortBusiness;
    ex.flags = goc::core::kOrderAutoIssued;
    ex.dest_col = shop->fine_col;
    ex.dest_row = shop->fine_row;
    w->orders().clear(hood);
    w->orders().assign(hood, ex);
    bool ended = false;
    for (int t = 0; t < 6000 && !ended; ++t) {
        w->debug_run_ticks(1);
        ended = !w->orders().queue(hood)->has_current();
    }
    std::printf("  hood #%zu (head #%zu): ended %d, hood till %d, head box %d\n", hood, head,
                ended ? 1 : 0, static_cast<int>(all[hood].till), static_cast<int>(all[head].team_box));
    EXPECT(ended);
    EXPECT_EQ(all[hood].till, 0);
    EXPECT(all[head].team_box >= 1234);
}
