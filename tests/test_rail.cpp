// W19-1 rail movers (core/move/rail): the s14 baked fleet — 64 tag-8 median
// trams + the tag-9 viaduct train with its 4 runtime tag-10 carriages —
// MOVES as sim entities. Pins: fleet adoption + carriage spawn, continuous
// deterministic movement, line confinement, the 0x52B940 station stop,
// the carriage pitch behind the head, and the GOCS mid-route round-trip
// (fresh-process load resumes the exact timeline).
//
// Review 2026-11 (retail rail): trams run EDGE TO EDGE and switch
// rails one cell past the map edge with the 40-col / 32-row re-entry hold
// (0x621020 + the 0x53A520 layout); the viaduct train runs 0x52B940 — top
// speed 8, a 100-tick dwell, the crawl state, 2..4 carriages at the 132 px
// pitch and through-runs re-entering from a RANDOM edge (0x52B680), no
// shuttling. Several W19-1 pins encoded the shuttle model and are re-pinned
// below with the finding id.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/move/rail.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;
using goc::core::RailSystem;

namespace {

bool install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<goc::core::World> load_world(const std::string& scene) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / (scene + ".dat"),
                    std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f),
              std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    return w;
}

struct TrainPose {
    std::uint32_t idx = 0;
    std::uint8_t tag = 0;
    int col = 0, row = 0, sx = 0, sy = 0;
};

// Signed fine coords (rail units park at -1 off the map: u16 0xFFFF).
inline int s16(std::uint16_t v) {
    return static_cast<int>(static_cast<std::int16_t>(v));
}

std::vector<TrainPose> train_poses(const goc::core::World& w) {
    std::vector<TrainPose> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Vehicle) continue;
        if (e.raw_tag != 8 && e.raw_tag != 9 && e.raw_tag != 10) continue;
        out.push_back({static_cast<std::uint32_t>(i), e.raw_tag,
                       s16(e.fine_col), s16(e.fine_row), e.sub_x, e.sub_y});
    }
    return out;
}

// Rail-only ticking (fast): the mover is deterministic (its run-start draws
// ride a private, scene-seeded LCG), so stepping just the RailSystem walks
// the same trajectory the full sim would.
void rail_ticks(goc::core::World& w, int n) {
    for (int i = 0; i < n; ++i)
        w.rail_mutable().tick(w.entities_mutable(), *w.grid(), 1);
}

int rail_column(const goc::core::CityGrid& grid) {
    std::vector<int> count(grid.fine_width(), 0);
    for (const auto& c : grid.cells())
        if (c.ground_overlay != 0xFF) ++count[c.fine_col];
    int best = 0, col = -1;
    for (std::size_t i = 0; i < count.size(); ++i)
        if (count[i] > best) {
            best = count[i];
            col = static_cast<int>(i);
        }
    return col;
}

const goc::core::Entity& head_of(const goc::core::World& w) {
    for (const auto& e : w.entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 9)
            return e;
    return w.entities().all().front();
}

int head_v(const goc::core::World& w) {
    const auto& h = head_of(w);
    return 96 * s16(h.fine_row) + h.sub_y;
}

}  // namespace

GOC_TEST(rail_fleet_adopts_with_carriages) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    std::size_t trams = 0, masters = 0, carriages = 0;
    for (const auto& e : w->entities().all()) {
        if (e.kind != goc::core::EntityKind::Vehicle) continue;
        if (e.raw_tag == 8) ++trams;
        if (e.raw_tag == 9) ++masters;
        if (e.raw_tag == 10) {
            ++carriages;
            EXPECT_EQ(static_cast<int>(e.source_section),
                      static_cast<int>(goc::core::RailSystem::kRailSource));
        }
    }
    std::printf("  fleet: %zu trams, %zu master, %zu carriages\n", trams,
                masters, carriages);
    EXPECT_EQ(trams, 64u);      // the stock fleet
    EXPECT_EQ(masters, 1u);     // the singleton city[134]
    EXPECT_EQ(carriages, 4u);   // runtime-spawned behind the master
    EXPECT_EQ(w->rail().tram_count(), 64u);
    EXPECT(w->rail().train_active());
}

// Re-pin: the old pin confined trams to the median-shape run they
// started on (the shuttle). Retail trams ride their whole LINE edge to edge
// (waypoints one cell past each edge), over crossings and the plain road
// beyond a median's end: they keep their line coordinate and sit on a rail
// sub (24/72), anywhere from -1 to 5W / 5H along the axis.
GOC_TEST(rail_trains_move_and_stay_on_rails) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto* grid = w->grid();
    EXPECT(grid != nullptr);
    if (!grid) return;
    const int FW = static_cast<int>(grid->fine_width());
    const int FH = static_cast<int>(grid->fine_height());

    const auto before = train_poses(*w);
    rail_ticks(*w, 4000);
    const auto after = train_poses(*w);
    EXPECT_EQ(before.size(), after.size());

    std::size_t moved = 0, parked = 0;
    for (std::size_t i = 0; i < before.size() && i < after.size(); ++i) {
        const bool same = before[i].col == after[i].col &&
                          before[i].row == after[i].row &&
                          before[i].sx == after[i].sx &&
                          before[i].sy == after[i].sy;
        if (same) ++parked;
        else ++moved;
    }
    std::printf("  moved %zu / parked %zu of %zu units\n", moved, parked,
                before.size());
    EXPECT(moved >= 60u);

    const int rail_col = rail_column(*grid);
    for (std::size_t i = 0; i < before.size() && i < after.size(); ++i) {
        const auto& b = before[i];
        const auto& p = after[i];
        if (p.tag == 8) {
            // The authored pose fixes the line: a shape-38 cell = N-S.
            const auto* c = grid->at(static_cast<std::uint32_t>(b.col),
                                     static_cast<std::uint32_t>(b.row));
            const bool vert = c && c->shape == 38;
            if (vert) {
                EXPECT_EQ(p.col, b.col);
                EXPECT(p.sx == 24 || p.sx == 72);
                EXPECT(p.row >= -1 && p.row <= FH);
            } else {
                EXPECT_EQ(p.row, b.row);
                EXPECT(p.sy == 24 || p.sy == 72);
                EXPECT(p.col >= -1 && p.col <= FW);
            }
        } else {
            EXPECT_EQ(p.col, rail_col);
            EXPECT_EQ(p.sx, 48);
        }
    }
}

// Re-pin (was: every carriage within the 168 px art pitch, a
// shuttle reversal allowed to compress the consist): the run's consist of
// 2..4 carriages sits EXACTLY at the 0x52B940 132 px pitch in the head's
// own 96*row+sub units — southbound head-132(k+1), northbound
// head+116+132k — parked at row -1 when outside the map; the unused slots
// stay parked off the map.
GOC_TEST(rail_carriages_trail_the_head) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int FH = static_cast<int>(w->grid()->fine_height());
    for (int probe = 0; probe < 6; ++probe) {
        rail_ticks(*w, 1700);
        const auto poses = train_poses(*w);
        std::optional<TrainPose> head;
        std::vector<TrainPose> cars;
        for (const auto& p : poses) {
            if (p.tag == 9) head = p;
            if (p.tag == 10) cars.push_back(p);
        }
        EXPECT(head.has_value());
        EXPECT_EQ(cars.size(), 4u);
        if (!head) return;
        const int n = w->rail().train_carriages();
        EXPECT(n >= 2 && n <= 4);
        const bool south = w->rail().train_dir() > 0;
        const int hv = 96 * head->row + head->sy;
        for (int k = 0; k < static_cast<int>(cars.size()); ++k) {
            const auto& c = cars[static_cast<std::size_t>(k)];
            if (k >= n) {
                EXPECT_EQ(c.row, -1);
                continue;
            }
            int erow = -1, esub = 48;
            if (south) {
                const int cv = hv - 132 * (k + 1);
                if (cv >= 0) { erow = cv / 96; esub = cv % 96; }
            } else {
                const int cv = hv + 116 + 132 * k;
                if (cv < 96 * FH) { erow = cv / 96; esub = cv % 96; }
            }
            EXPECT_EQ(c.row, erow);
            EXPECT_EQ(c.sy, esub);
        }
        std::printf("  probe %d: head v=%d %s, %d carriages\n", probe, hv,
                    south ? "south" : "north", n);
    }
}

GOC_TEST(rail_deterministic_across_worlds) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto a = load_world("Scene1");
    auto b = load_world("Scene1");
    EXPECT(a.has_value() && b.has_value());
    if (!a || !b) return;
    rail_ticks(*a, 1500);
    rail_ticks(*b, 1500);
    const auto pa = train_poses(*a);
    const auto pb = train_poses(*b);
    EXPECT_EQ(pa.size(), pb.size());
    std::size_t mismatch = 0;
    for (std::size_t i = 0; i < pa.size() && i < pb.size(); ++i)
        if (pa[i].col != pb[i].col || pa[i].row != pb[i].row ||
            pa[i].sx != pb[i].sx || pa[i].sy != pb[i].sy)
            ++mismatch;
    EXPECT_EQ(mismatch, 0u);
}

// 0x52B8C0's +0x54 flicker while the train moves (state && speed):
// a set bit 7 clears on the next tick (never two set ticks in a row); a
// fresh bit 0 (the iso bob) is set 1 time in 8; nothing changes at rest.
GOC_TEST(regrade30_train_flicker_bits) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    int moving = 0, b7 = 0, b7_twice = 0, bob = 0, rest_changes = 0;
    int prev = w->rail().train_flags54();
    for (int t = 0; t < 4000; ++t) {
        rail_ticks(*w, 1);
        const int f = w->rail().train_flags54();
        const bool mv = w->rail().train_state() != 0 && w->rail().train_speed() != 0;
        if (mv) {
            ++moving;
            if (f & 0x80) ++b7;
            if ((f & 0x80) && (prev & 0x80)) ++b7_twice;
            if (f & 1) ++bob;
        } else if (f != prev) {
            ++rest_changes;
        }
        prev = f;
    }
    std::printf("  flicker: %d moving ticks, bit7 %d, bob %d\n", moving, b7, bob);
    EXPECT(moving > 1000);
    EXPECT_EQ(b7_twice, 0);
    EXPECT(b7 > 0 && b7 < moving / 2);
    EXPECT(bob > 0 && bob < moving / 2);
    EXPECT_EQ(rest_changes, 0);
}
// Re-pin (was: the shuttle's state 4 "stop" then any resume): the
// 0x52B940 states — the run brakes (3) into the station, DWELLS (0) at speed
// 0 for the 100-word count-down (99 tick ends in state 0: the entry tick
// already decrements), accelerates (1) and resumes the run (2).
GOC_TEST(rail_terminal_stop_cycles) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    EXPECT_EQ(w->rail().train_state(), static_cast<int>(RailSystem::kRun));
    bool braked = false, dwelt = false, accel = false, resumed = false;
    int dwell_ticks = 0, still_v = -1;
    bool moved_while_dwelling = false;
    for (int t = 0; t < 6000 && !resumed; ++t) {
        rail_ticks(*w, 1);
        const int st = w->rail().train_state();
        if (st == RailSystem::kBrake) braked = true;
        if (st == RailSystem::kDwell && braked) {
            dwelt = true;
            ++dwell_ticks;
            const int hv = head_v(*w);
            if (still_v >= 0 && hv != still_v) moved_while_dwelling = true;
            still_v = hv;
            EXPECT(w->rail().train_arrived());
            EXPECT_EQ(w->rail().train_speed(), 0);
        }
        if (st == RailSystem::kAccel && dwelt) accel = true;
        if (st == RailSystem::kRun && accel) resumed = true;
    }
    std::printf("  terminal: braked=%d dwell=%d ticks accel=%d resumed=%d\n",
                braked ? 1 : 0, dwell_ticks, accel ? 1 : 0, resumed ? 1 : 0);
    EXPECT(braked);
    EXPECT(dwelt);
    EXPECT_EQ(dwell_ticks, 99);
    EXPECT(!moved_while_dwelling);
    EXPECT(accel);
    EXPECT(resumed);
}

// The run words and speed envelope. Scene1's terminal is on block
// row 22: a southbound run's stop word = 66(n-4) + 480*22 and its brake word
// sits 616..647 px before it; the speed word never exceeds 8 and does reach
// it; the crawl (state 4) moves at 2.
GOC_TEST(rail_city12_run_words_and_speed_envelope) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& r = w->rail();
    EXPECT_EQ(r.train_dir(), 1);   // the authored row-0 pose runs south
    const int n = r.train_carriages();
    EXPECT(n >= 2 && n <= 4);
    EXPECT_EQ(r.train_stop_v(), 66 * (n - 4) + 480 * 22);
    EXPECT(r.train_brake_v() <= r.train_stop_v() - 616);
    EXPECT(r.train_brake_v() >= r.train_stop_v() - 647);
    int max_speed = 0;
    bool crawl_ok = true;
    for (int t = 0; t < 5000; ++t) {
        const int v0 = head_v(*w);
        rail_ticks(*w, 1);
        max_speed = std::max(max_speed, r.train_speed());
        if (r.train_state() == RailSystem::kCrawl) {
            const int dv = head_v(*w) - v0;
            if (dv != 2 * r.train_dir()) crawl_ok = false;
        }
    }
    std::printf("  stop %d brake %d carriages %d max speed %d\n",
                r.train_stop_v(), r.train_brake_v(), n, max_speed);
    EXPECT_EQ(max_speed, 8);
    EXPECT(crawl_ok);
}

// No shuttling — once a run has stopped and its head + consist are
// off the map, a NEW run starts from a random edge (row 0 sub 0 southbound
// or row 5H-1 sub 94 northbound) with a fresh 2..4 consist; the direction
// never flips mid-line.
GOC_TEST(rail_city12_through_runs_reenter_from_random_edges) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const auto& r = w->rail();
    const int FH = static_cast<int>(w->grid()->fine_height());
    std::set<int> dirs, consists;
    int last_dir = r.train_dir();
    std::uint32_t last_runs = r.train_runs();
    bool bad_start = false, flip_midline = false;
    for (int t = 0; t < 60000; ++t) {
        rail_ticks(*w, 1);
        if (r.train_runs() != last_runs) {
            last_runs = r.train_runs();
            const auto& h = head_of(*w);
            const bool south = r.train_dir() > 0;
            if (south && !(s16(h.fine_row) == 0 && h.sub_y == 0))
                bad_start = true;
            if (!south && !(s16(h.fine_row) == FH - 1 && h.sub_y == 94))
                bad_start = true;
            if (r.train_state() != RailSystem::kRun || r.train_arrived())
                bad_start = true;
            dirs.insert(r.train_dir());
            consists.insert(r.train_carriages());
            last_dir = r.train_dir();
            continue;
        }
        if (r.train_dir() != last_dir) flip_midline = true;
    }
    std::printf("  runs %u: dirs seen %zu, consist sizes seen %zu\n",
                r.train_runs(), dirs.size(), consists.size());
    EXPECT(r.train_runs() >= 10u);
    EXPECT(!bad_start);
    EXPECT(!flip_midline);
    EXPECT_EQ(dirs.size(), 2u);        // both edges used
    for (int c : consists) EXPECT(c >= 2 && c <= 4);
    EXPECT(consists.size() >= 2u);
}

// The stock fleet IS the 0x53A520 layout (4 per rail, E-W trams at
// W/2 + kW = 20/60/100/140, N-S at H/2 + kH = 16/48/80/112, the +388 byte =
// the boulevard's rank) and a tram runs to one cell past the edge, switches
// to the other rail and reverses there — never mid-line, never on the same
// rail (the old shuttle ran head-on back down its own track).
GOC_TEST(rail_city13_trams_switch_rails_off_the_edge) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int FW = static_cast<int>(w->grid()->fine_width());
    const int FH = static_cast<int>(w->grid()->fine_height());
    const auto& el = w->scenario_extras().traffic.el_trains;
    std::vector<std::size_t> trams;
    for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
        const auto& e = w->entities().all()[i];
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 8)
            trams.push_back(i);
    }
    EXPECT_EQ(trams.size(), 64u);
    EXPECT_EQ(el.size(), 64u);
    if (trams.size() != 64 || el.size() != 64) return;
    for (std::size_t k = 0; k < 64; ++k) {
        const auto& e = w->entities().all()[trams[k]];
        const int j = static_cast<int>(k % 4);
        if (k < 32) {   // E-W lines: 4 x (4 east on y=72, 4 west on y=24)
            EXPECT_EQ(static_cast<int>(e.fine_col), 20 + 40 * j);
            EXPECT_EQ(static_cast<int>(e.sub_y), (k % 8) < 4 ? 72 : 24);
            EXPECT_EQ(static_cast<int>(el[k].line), static_cast<int>(k / 8));
        } else {        // N-S lines: 4 x (4 south on x=24, 4 north on x=72)
            EXPECT_EQ(static_cast<int>(e.fine_row), 16 + 32 * j);
            EXPECT_EQ(static_cast<int>(e.sub_x), (k % 8) < 4 ? 24 : 72);
            EXPECT_EQ(static_cast<int>(el[k].line),
                      static_cast<int>((k - 32) / 8));
        }
    }
    // Track every tram for long enough to cross the map twice.
    struct Track { int along = 0, rail = 0, dir = 0; bool vert = false; };
    std::vector<Track> tr(64);
    for (std::size_t k = 0; k < 64; ++k) {
        const auto& e = w->entities().all()[trams[k]];
        tr[k].vert = k >= 32;
        tr[k].along = tr[k].vert ? s16(e.fine_row) * 96 + e.sub_y
                                 : s16(e.fine_col) * 96 + e.sub_x;
        tr[k].rail = tr[k].vert ? e.sub_x : e.sub_y;
        tr[k].dir = 0;
    }
    int switches = 0;
    bool bad = false;
    for (int t = 0; t < 16000; ++t) {
        rail_ticks(*w, 1);
        for (std::size_t k = 0; k < 64; ++k) {
            const auto& e = w->entities().all()[trams[k]];
            const int along = tr[k].vert ? s16(e.fine_row) * 96 + e.sub_y
                                         : s16(e.fine_col) * 96 + e.sub_x;
            const int rail = tr[k].vert ? e.sub_x : e.sub_y;
            const int d = (along > tr[k].along) ? 1
                          : (along < tr[k].along) ? -1 : 0;
            if (rail != tr[k].rail) {
                // A switch happens only at a waypoint one cell off the map.
                const int span = tr[k].vert ? FH : FW;
                const int cell = (along >= 0) ? along / 96 : -1;
                if (cell != -1 && cell != span) bad = true;
                ++switches;
                tr[k].dir = 0;   // this tick's step still ran the old leg
            } else {
                if (d != 0 && tr[k].dir != 0 && d != tr[k].dir)
                    bad = true;   // reversed on the same rail
                // Rail <-> direction (0x621020): N-S south on 24 / north on
                // 72, E-W west on 24 / east on 72.
                if (d != 0) {
                    const int want = tr[k].vert ? (rail == 24 ? 1 : -1)
                                                : (rail == 24 ? -1 : 1);
                    if (d != want) bad = true;
                    tr[k].dir = d;
                }
            }
            tr[k].along = along;
            tr[k].rail = rail;
        }
    }
    std::printf("  rail switches observed: %d\n", switches);
    EXPECT(!bad);
    EXPECT(switches >= 64);
}

// The re-entry hold. Two eastbound trams 5 cols apart near the east
// edge: the leader switches first; the follower then sits in the off-map
// cell (col 5W) until its queue predecessor — the leader, now westbound —
// is >= 40 cols into the map (0x621020 head: this.col - pred.col >= 40).
GOC_TEST(rail_city13_reentry_hold_spacing) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int FW = static_cast<int>(w->grid()->fine_width());
    std::vector<std::size_t> trams;
    for (std::size_t i = 0; i < w->entities().all().size(); ++i) {
        const auto& e = w->entities().all()[i];
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 8)
            trams.push_back(i);
    }
    if (trams.size() < 8) { EXPECT(false); return; }
    // Line 0 eastbound slots 2/3 (cols 100/140 on y=72): pull them to the
    // east edge, 5 cols apart; the westbound queue's tail (slot 7, col 140
    // heading west) is >= 40 cols in, so the leader re-enters at once.
    auto& all = w->entities_mutable().all_mutable();
    all[trams[2]].fine_col = static_cast<std::uint16_t>(FW - 10);
    all[trams[3]].fine_col = static_cast<std::uint16_t>(FW - 5);
    w->rail_mutable().bind(w->entities_mutable(), *w->grid(),
                           std::vector<std::uint8_t>(
                               w->scenario_extras().traffic.el_trains.size(), 0));
    int held_ticks = 0, release_gap = -1;
    bool was_held = false, leader_switched = false;
    for (int t = 0; t < 4000; ++t) {
        rail_ticks(*w, 1);
        const auto& lead = w->entities().all()[trams[3]];
        const auto& fol = w->entities().all()[trams[2]];
        if (lead.sub_y == 24) leader_switched = true;
        const int fc = s16(fol.fine_col);
        if (fc == FW && fol.sub_y == 24) {
            ++held_ticks;
            was_held = true;
        } else if (was_held && fc < FW) {
            release_gap = FW - s16(lead.fine_col);
            break;
        }
    }
    std::printf("  follower held %d ticks, released at leader gap %d cols\n",
                held_ticks, release_gap);
    EXPECT(leader_switched);
    EXPECT(was_held);
    EXPECT(held_ticks > 1000);   // ~35 cols x 32 ticks/col at 3 px/tick
    EXPECT(release_gap >= 40);
    EXPECT(release_gap <= 41);
}

// The generated fleet is the 0x53A520 layout too (4 per rail per
// boulevard, 64 in all on a stock-size city).
GOC_TEST(rail_city13_generated_fleet_layout) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    // A generated city needs the text tables — the World's generator path
    // is exercised by test_citygen; here only the spawn rule on a stock grid
    // is pinned through spawn_stock's synth arm on a tram-less copy.
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    goc::core::EntityStore store;
    const std::size_t n =
        RailSystem::spawn_stock(store, *w->grid(), /*synth_fleet=*/true);
    std::size_t trams = 0, heads = 0, cars = 0;
    for (const auto& e : store.all()) {
        if (e.raw_tag == 8) ++trams;
        if (e.raw_tag == 9) {
            ++heads;
            EXPECT_EQ(s16(e.fine_row), 0);   // 0x52B680(1) pose
            EXPECT_EQ(static_cast<int>(e.sub_y), 0);
        }
        if (e.raw_tag == 10) {
            ++cars;
            EXPECT_EQ(s16(e.fine_row), -1);  // behind the head, off the map
        }
    }
    std::printf("  synth fleet: %zu units (%zu trams, %zu head, %zu cars)\n",
                n, trams, heads, cars);
    EXPECT_EQ(trams, 64u);
    EXPECT_EQ(heads, 1u);
    EXPECT_EQ(cars, 4u);
    // Same positions as the authored s14 fleet (the stock files ARE the
    // generator's output): compare against the scenario's own trams.
    std::vector<std::pair<int, int>> a, b;
    for (const auto& e : store.all())
        if (e.raw_tag == 8)
            a.push_back({s16(e.fine_col) * 1000 + s16(e.fine_row),
                         e.sub_x * 1000 + e.sub_y});
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 8)
            b.push_back({s16(e.fine_col) * 1000 + s16(e.fine_row),
                         e.sub_x * 1000 + e.sub_y});
    EXPECT(a == b);
}

GOC_TEST(rail_mid_route_save_load_resumes) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Real integrated ticks (whole sim) so the save carries a genuinely
    // mid-route, mid-week world.
    w->debug_run_ticks(1200);

    const std::string save_path = goctest::temp_fixture("rail_midroute");
    EXPECT(goc::core::save_world_state(*w, "Scene1", save_path));

    // Continue the timeline 400 integrated ticks in-session.
    w->debug_run_ticks(400);
    const auto cont = train_poses(*w);

    // Fresh-process twin: load the scene, apply the snapshot, run the same
    // 400 ticks — identical train poses (the continuity contract).
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", save_path));
    w2->debug_run_ticks(400);
    const auto fresh = train_poses(*w2);

    EXPECT_EQ(cont.size(), fresh.size());
    std::size_t mismatch = 0;
    for (std::size_t i = 0; i < cont.size() && i < fresh.size(); ++i)
        if (cont[i].col != fresh[i].col || cont[i].row != fresh[i].row ||
            cont[i].sx != fresh[i].sx || cont[i].sy != fresh[i].sy)
            ++mismatch;
    std::printf("  mid-route replay: %zu/%zu poses agree\n",
                cont.size() - mismatch, cont.size());
    EXPECT_EQ(mismatch, 0u);
    std::error_code ec;
    fs::remove(save_path, ec);
}

// GOCS v29 -> v30 ladder: a v30 file round-trips the run words
// (consist, arrived, brake/stop, the LCG, tram queue order) across a run
// re-entry; a v29 restamp of the same bytes loads with the documented legacy
// mapping (4 carriages, the scene-seeded LCG) identically in a fresh world
// and in-session.
GOC_TEST(rail_v30_run_state_ladder) {
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    // Mid-hold / mid-run: far enough for rail switches and one re-entry.
    rail_ticks(*w, 5200);
    const std::string path = goctest::temp_fixture("rail_v30_ladder");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    {
        std::ifstream f(path, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
        std::uint32_t ver = 0;
        if (bytes.size() >= 8) std::memcpy(&ver, bytes.data() + 4, 4);
        EXPECT(ver >= 30u);   // the writer carries the v30 rail tail
    }
    rail_ticks(*w, 6000);   // crosses a run start (fresh draws on the LCG)
    const auto cont = train_poses(*w);
    const int cont_n = w->rail().train_carriages();
    auto w2 = load_world("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
    rail_ticks(*w2, 6000);
    const auto fresh = train_poses(*w2);
    std::size_t mismatch = 0;
    for (std::size_t i = 0; i < cont.size() && i < fresh.size(); ++i)
        if (cont[i].col != fresh[i].col || cont[i].row != fresh[i].row ||
            cont[i].sx != fresh[i].sx || cont[i].sy != fresh[i].sy)
            ++mismatch;
    EXPECT_EQ(cont.size(), fresh.size());
    EXPECT_EQ(mismatch, 0u);
    EXPECT_EQ(w2->rail().train_carriages(), cont_n);

    // v29 restamp (the last pre-rail stamp): legacy words, deterministic in both topologies.
    {
        std::ifstream f(path, std::ios::binary);
        std::vector<char> bytes{std::istreambuf_iterator<char>(f),
                                std::istreambuf_iterator<char>()};
        f.close();
        EXPECT(goctest::downgrade_gocs_image(bytes, 29));
        std::ofstream o(path, std::ios::binary | std::ios::trunc);
        o.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    auto w3 = load_world("Scene1");
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    EXPECT_EQ(w3->rail().train_carriages(), 4);   // the legacy consist
    EXPECT(goc::core::load_world_state(*w, "Scene1", path));   // in-session
    rail_ticks(*w3, 3000);
    rail_ticks(*w, 3000);
    const auto pa = train_poses(*w3);
    const auto pb = train_poses(*w);
    std::size_t legacy_mismatch = 0;
    for (std::size_t i = 0; i < pa.size() && i < pb.size(); ++i)
        if (pa[i].col != pb[i].col || pa[i].row != pb[i].row ||
            pa[i].sx != pb[i].sx || pa[i].sy != pb[i].sy)
            ++legacy_mismatch;
    EXPECT_EQ(legacy_mismatch, 0u);
    std::error_code ec;
    fs::remove(path, ec);
}

GOC_TEST(rail_soak_position_deltas_over_weeks) {
    // The W19-1 charter's soak probe: train fine-position deltas over a
    // multi-week window (gated like the other long verifies).
#if defined(_MSC_VER)
    {
        std::size_t len = 0;
        if (getenv_s(&len, nullptr, 0, "GOC_SOAK") != 0 || len == 0) {
            std::printf("  [skip] GOC_SOAK not set\n");
            return;
        }
    }
#else
    if (std::getenv("GOC_SOAK") == nullptr) {
        std::printf("  [skip] GOC_SOAK not set\n");
        return;
    }
#endif
    if (!install_present()) { std::printf("  [skip] no install\n"); return; }
    auto w = load_world("Scene1");
    EXPECT(w.has_value());
    if (!w) return;
    const int tpw = static_cast<int>(w->ticks_per_week());
    std::vector<TrainPose> last = train_poses(*w);
    std::size_t windows_with_movement = 0;
    const int kWeeks = 3;
    for (int wk = 0; wk < kWeeks; ++wk) {
        rail_ticks(*w, tpw);
        const auto now = train_poses(*w);
        std::size_t moved = 0;
        for (std::size_t i = 0; i < now.size() && i < last.size(); ++i)
            if (now[i].col != last[i].col || now[i].row != last[i].row ||
                now[i].sx != last[i].sx || now[i].sy != last[i].sy)
                ++moved;
        std::printf("  week %d: %zu/%zu units moved\n", wk + 1, moved,
                    now.size());
        if (moved >= 60u) ++windows_with_movement;
        last = now;
    }
    EXPECT_EQ(windows_with_movement, static_cast<std::size_t>(kWeeks));
}
