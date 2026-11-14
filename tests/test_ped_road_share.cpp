// The on-road share of walking civilians, the same
// probe as the retail Frida read (scratch capture sec. 1).
//
// A sample is a pair of position reads GAP ticks apart, every PERIOD ticks.
// The person is "walking" when the pair differs. The bucket comes from the
// second read: the section-11 quadrant plane (0x606450, game+0x1220 +
// 4*shape + 2*(subX>=48) + (subY>=48)) says pavement or not, and the shape
// names the road class when not. GOC_PED_DUMP=<dir> writes the raw rows and
// the grid in the capture's format, which
// classifies retail and recode with one code path. GOC_PED_TICKS overrides
// the probe length.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/move/ped_router.h"
#include "core/move/river_course.h"
#include "core/move/walk_quads.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

constexpr int kPeriod = 200, kGap = 8;

std::string env_or(const char* name) {
#if defined(_WIN32)
    char buf[512];
    std::size_t len = 0;
    if (getenv_s(&len, buf, sizeof(buf), name) != 0 || len == 0) return {};
    return buf;
#else
    const char* v = std::getenv(name);
    return v ? v : "";
#endif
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

enum Bucket { kPavement, kCarriage, kBoulevard, kTram, kOtherRoad, kOffStreet, kBuckets };

struct Census {
    std::array<long, kBuckets> n{};
    long along = 0, across = 0, junction = 0;   // on-road samples only
    // On-road and all walking samples by planner (MovementSystem::plan_source).
    std::array<long, 4> road_by_src{}, walking_by_src{};
    long walking() const {
        long t = 0;
        for (long v : n) t += v;
        return t;
    }
    long on_road() const { return n[kCarriage] + n[kBoulevard] + n[kTram] + n[kOtherRoad]; }
    double road_share() const {
        const long w = walking();
        return w ? 100.0 * static_cast<double>(on_road()) / static_cast<double>(w) : 0.0;
    }
};

// One classifier, mirrored
Bucket bucket_of(const goc::core::Cell* c, int sx, int sy) {
    if (!c || c->type != 0) return kOffStreet;
    const int bit = 2 * (sx >= 48 ? 1 : 0) + (sy >= 48 ? 1 : 0);
    const std::uint8_t row =
        c->shape < goc::core::kWalkQuadShapes ? goc::core::kStockQuadRows[c->shape] : 0;
    if ((row >> bit) & 1u) return kPavement;
    const int s = c->shape;
    if (s <= 7 || (s >= 16 && s <= 19)) return kCarriage;
    if ((s >= 8 && s <= 15) || s == 54 || s == 55) return kBoulevard;
    if (s == 37 || s == 38 || s == 39) return kTram;
    return kOtherRoad;
}

// The road's own axis: 0 = x, 1 = y, -1 = a junction piece.
int road_axis(int shape, int x, int y) {
    switch (shape) {
        case 0: case 1: case 8: case 9: case 38: return 1;
        case 2: case 3: case 10: case 11: case 37: return 0;
        case 54: {
            const bool xb = x % 5 == 1 || x % 5 == 3, yb = y % 5 == 1 || y % 5 == 3;
            if (xb && !yb) return 1;
            if (yb && !xb) return 0;
            return -1;
        }
        default: return -1;
    }
}

struct Snap {
    std::uint32_t idx;
    int tag, x, y, sx, sy, act;
};

std::vector<Snap> snap_all(const goc::core::World& w) {
    std::vector<Snap> out;
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || !e.alive || !e.on_map()) continue;
        if (e.raw_tag != 16 && e.raw_tag != 12) continue;
        if (e.aboard) continue;
        out.push_back({static_cast<std::uint32_t>(i), e.raw_tag, e.fine_col, e.fine_row,
                       e.sub_x, e.sub_y, e.action});
    }
    return out;
}

void dump_grid(const goc::core::CityGrid& g, const fs::path& dir) {
    std::ofstream f(dir / "grid.csv");
    f << "x,y,type,shape,attr,ov\n";
    for (std::uint32_t y = 0; y < g.fine_height(); ++y)
        for (std::uint32_t x = 0; x < g.fine_width(); ++x) {
            const goc::core::Cell* c = g.at(x, y);
            if (!c) {
                f << x << ',' << y << ",-1,0,0,0\n";
                continue;
            }
            f << x << ',' << y << ',' << static_cast<int>(c->type) << ','
              << static_cast<int>(c->shape) << ',' << static_cast<int>(c->attr) << ','
              << static_cast<int>(c->ground_overlay) << '\n';
        }
}

// Runs `ticks` from the load, skipping the first `settle` (every civilian
// starts indoors and walks out at once: sec. 0).
Census run_census(goc::core::World& w, int ticks, int settle, int tag_filter,
                  const char* dump_dir) {
    Census c;
    const goc::core::CityGrid* g = w.grid();
    std::ofstream rows;
    if (dump_dir) {
        fs::create_directories(dump_dir);
        dump_grid(*g, dump_dir);
        rows.open(fs::path(dump_dir) / "rows.bin", std::ios::binary);
    }
    for (int t = 0; t < ticks; t += kPeriod) {
        w.debug_run_ticks(kPeriod - kGap);
        const std::vector<Snap> a = snap_all(w);
        w.debug_run_ticks(kGap);
        const std::vector<Snap> b = snap_all(w);
        std::size_t j = 0;
        for (const Snap& p : a) {
            while (j < b.size() && b[j].idx < p.idx) ++j;
            if (j >= b.size() || b[j].idx != p.idx) continue;
            const Snap& q = b[j];
            if (rows.is_open()) {
                const std::int32_t row[15] = {t + kPeriod, p.tag, static_cast<std::int32_t>(p.idx),
                                              p.x, p.y, p.sx, p.sy, p.act, q.x, q.y,
                                              q.sx, q.sy, q.act, 0, 0};
                rows.write(reinterpret_cast<const char*>(row), sizeof row);
            }
            if (t < settle || (tag_filter && p.tag != tag_filter)) continue;
            const int dx = (q.x - p.x) * 96 + q.sx - p.sx;
            const int dy = (q.y - p.y) * 96 + q.sy - p.sy;
            if (dx == 0 && dy == 0) continue;
            const goc::core::Cell* cell =
                g->at(static_cast<std::uint32_t>(q.x), static_cast<std::uint32_t>(q.y));
            const Bucket bk = bucket_of(cell, q.sx, q.sy);
            ++c.n[bk];
            const std::uint8_t src = w.movement().plan_source(q.idx);
            ++c.walking_by_src[src & 3u];
            if (bk != kPavement && bk != kOffStreet) ++c.road_by_src[src & 3u];
            if (bk != kPavement && bk != kOffStreet) {
                const int ra = road_axis(cell->shape, q.x, q.y);
                const int ma = std::abs(dx) > std::abs(dy) ? 0 : 1;
                if (ra < 0) ++c.junction;
                else if (ra == ma) ++c.along;
                else ++c.across;
            }
        }
    }
    return c;
}

void print_census(const char* name, const Census& c) {
    std::printf(
        "  %s: walking %ld, pavement %ld, carriageway %ld, boulevard %ld, tram/median %ld, "
        "other road %ld, off-street %ld; on-road %.2f%% (along %ld, across %ld, junction %ld)\n",
        name, c.walking(), c.n[kPavement], c.n[kCarriage], c.n[kBoulevard], c.n[kTram],
        c.n[kOtherRoad], c.n[kOffStreet], c.road_share(), c.along, c.across, c.junction);
    std::printf(
        "  %s by planner, on-road/walking: none %ld/%ld, router %ld/%ld, BFS %ld/%ld, ring %ld/%ld\n",
        name, c.road_by_src[0], c.walking_by_src[0], c.road_by_src[1], c.walking_by_src[1],
        c.road_by_src[2], c.walking_by_src[2], c.road_by_src[3], c.walking_by_src[3]);
}

}  // namespace

GOC_TEST(ped_road_share_scene1) {
    auto w = world_of("Scene1");
    if (!w) return;
    // The app's walk model: the Actions table and the anim bank's strides. A
    // world without them walks every row at 2 px, so a Run (retail 16.5 px
    // per 8 ticks across 54 and the medians) would not run and the boulevards
    // would be over-counted twice over.
    auto actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    auto bank = pal ? goc::assets::PeopleBank::load(
                          (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(),
                          *pal)
                    : std::nullopt;
    EXPECT(actions.has_value() && bank.has_value());
    if (!actions || !bank) return;
    w->set_actions_table(&*actions);
    w->movement().set_actions(&*actions);
    goc::core::AnimBankShape shapes(bank->anim_count());
    for (std::size_t a = 0; a < bank->anim_count(); ++a) {
        const goc::assets::PeopleAnim& anim = bank->anim(a);
        shapes[a].resize(anim.size());
        for (std::size_t f = 0; f < anim.size(); ++f) {
            shapes[a][f].n_frames = static_cast<std::uint8_t>(anim[f].frames.size());
            shapes[a][f].strides.assign(anim[f].rates.begin(), anim[f].rates.end());
        }
    }
    w->set_anim_shapes(std::move(shapes));
    const std::string dump = env_or("GOC_PED_DUMP");
    const std::string tk = env_or("GOC_PED_TICKS");
    const int ticks = tk.empty() ? 6000 : std::atoi(tk.c_str());
    if (!env_or("GOC_PED_NOLANES").empty()) w->movement().set_ped_lanes(false);
    const Census c16 = run_census(*w, ticks, 1000, 16, dump.empty() ? nullptr : dump.c_str());
    print_census("tag16", c16);
    EXPECT(c16.walking() > 0);
    // Pin, the shares of sec. 1 (retail Scene1, week 1): on
    // road 20.73% of walking samples, along the road 0.04%, across 6.76%,
    // junction pieces 13.93%. Before the lane bytes the recode read 47.78%
    // on road, 20% along. The bands are the sampling noise of a short run on
    // top of the residual difference named sec. 4.
    const double w16 = static_cast<double>(c16.walking());
    EXPECT(c16.road_share() >= 17.0 && c16.road_share() <= 25.0);
    EXPECT(100.0 * static_cast<double>(c16.along) / w16 <= 1.5);
    EXPECT(100.0 * static_cast<double>(c16.n[kPavement]) / w16 >= 72.0);
    // Every walking civilian's walk came from the System A router, the BFS
    // and the ring hop are the rare fallback (retail has neither).
    EXPECT(c16.walking_by_src[1] * 100 >= c16.walking() * 98);
    // Section 14's tag-12 records are vans: none walks.
    long tag12_on_foot = 0;
    for (const auto& e : w->entities().all())
        if (e.raw_tag == 12 && e.kind == goc::core::EntityKind::Person && !e.aboard) ++tag12_on_foot;
    EXPECT_EQ(tag12_on_foot, 0L);
}

// 0x607D90: the goal's own axis takes 18..29 when the quadrant at the other
// sub is walkable, else 66..77. Shape 0 (southbound, row 3) is walkable at
// subX < 48, shape 2 (westbound, row 5) at subY < 48.
GOC_TEST(sim1c_lane_roll_bands) {
    auto w = world_of("Scene1");
    if (!w) return;
    const auto& g = *w->grid();
    const auto rc = goc::core::RiverCourse::from_grid(g);
    goc::core::PedRouter r(g, rc, 7u);
    int checked = 0;
    for (std::uint32_t y = 0; y < g.fine_height() && checked < 400; ++y)
        for (std::uint32_t x = 0; x < g.fine_width() && checked < 400; ++x) {
            const goc::core::Cell* c = g.at(x, y);
            if (!c || c->type != 0 || c->shape > 3) continue;
            const int ix = static_cast<int>(x), iy = static_cast<int>(y);
            const std::uint8_t row = goc::core::kStockQuadRows[c->shape];
            goc::core::PedPos a{ix, iy, 48, 48};
            r.lane_roll(a, true);   // along x: quadrant (0, 1)
            const bool wx = ((row >> 1) & 1u) != 0;
            EXPECT(wx ? (a.sx >= 18 && a.sx <= 29) : (a.sx >= 66 && a.sx <= 77));
            EXPECT_EQ(a.sy, 48);
            goc::core::PedPos b{ix, iy, 24, 48};
            r.lane_roll(b, false);   // along y: quadrant (0, 0)
            const bool wy = (row & 1u) != 0;
            EXPECT(wy ? (b.sy >= 18 && b.sy <= 29) : (b.sy >= 66 && b.sy <= 77));
            EXPECT_EQ(b.sx, 24);
            ++checked;
        }
    EXPECT_EQ(checked, 400);
}

// The router's goals: a leg along a lane piece keeps its cross byte on the
// lane's pavement half. The cell-granular chain walked those legs on the kerb
// line or in the carriageway half; that was 20% of retail-comparable samples.
GOC_TEST(sim1c_router_legs_keep_the_pavement_half) {
    auto w = world_of("Scene1");
    if (!w) return;
    const auto& g = *w->grid();
    const auto rc = goc::core::RiverCourse::from_grid(g);
    std::vector<std::pair<int, int>> pav;
    for (std::uint32_t y = 0; y < g.fine_height(); ++y)
        for (std::uint32_t x = 0; x < g.fine_width(); ++x) {
            const goc::core::Cell* c = g.at(x, y);
            if (c && c->type == 0 && c->shape <= 3)
                pav.emplace_back(static_cast<int>(x), static_cast<int>(y));
        }
    EXPECT(pav.size() > 1000u);
    if (pav.size() <= 1000u) return;
    long on_lane = 0, off_half = 0;
    int routed = 0;
    for (std::size_t k = 0; k < 400; ++k) {
        const auto& a = pav[(k * 7919u) % pav.size()];
        const auto& b = pav[(k * 104729u + 13u) % pav.size()];
        goc::core::PedRouter r(g, rc, static_cast<std::uint32_t>(k));
        goc::core::PedPos from{a.first, a.second, 48, 48}, to{b.first, b.second, 48, 48};
        r.quad_align(from);
        r.quad_align(to);
        if (!r.route(from, to, 0)) continue;
        ++routed;
        int x = from.x, y = from.y;
        for (auto it = r.goals().rbegin(); it != r.goals().rend(); ++it) {
            const goc::core::PedGoal& gl = *it;
            while (x != gl.x || y != gl.y) {
                if (x != gl.x) x += gl.x > x ? 1 : -1;
                else y += gl.y > y ? 1 : -1;
                const goc::core::Cell* c = g.at(static_cast<std::uint32_t>(x), static_cast<std::uint32_t>(y));
                if (!c || c->shape > 3) continue;
                const bool lane_axis_x = c->shape >= 2;
                if (lane_axis_x != (gl.dx != 0)) continue;   // crossing it
                ++on_lane;
                // The leg's cross byte is the corner's, sy for an x leg.
                const int cross = gl.dx != 0 ? gl.sy : gl.sx;
                const int bit = gl.dx != 0 ? cross / 48 : 2 * (cross / 48);
                const int alt = gl.dx != 0 ? 2 + cross / 48 : 2 * (cross / 48) + 1;
                const std::uint8_t row = goc::core::kStockQuadRows[c->shape];
                if (!((row >> bit) & 1u) && !((row >> alt) & 1u)) ++off_half;
            }
        }
    }
    std::printf("  routed %d, lane steps %ld, off the pavement half %ld\n", routed, on_lane, off_half);
    EXPECT(routed > 300);
    EXPECT(on_lane > 1000);
    EXPECT(off_half * 50 <= on_lane);   // 1.2% on the stock map: the river-band legs
}

// GOCS v57: a walk in hand survives a save with its lane bytes: the twin that
// loaded walks the same cells at the same sub bytes as the one that did not.
GOC_TEST(sim1c_lane_state_round_trips) {
    auto w = world_of("Scene1");
    if (!w) return;
    w->debug_run_ticks(600);
    const std::string tmp = goctest::temp_fixture("goc_sim1c_v57");
    EXPECT(goc::core::save_world_state(*w, "Scene1", tmp));
    auto w2 = world_of("Scene1");
    EXPECT(w2.has_value());
    if (!w2) return;
    EXPECT(goc::core::load_world_state(*w2, "Scene1", tmp));
    w->debug_run_ticks(400);
    w2->debug_run_ticks(400);
    const auto& a = w->entities().all();
    const auto& b = w2->entities().all();
    EXPECT_EQ(a.size(), b.size());
    long diff = 0, off_centre = 0;
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        if (a[i].raw_tag != 16) continue;
        if (a[i].fine_col != b[i].fine_col || a[i].fine_row != b[i].fine_row ||
            a[i].sub_x != b[i].sub_x || a[i].sub_y != b[i].sub_y)
            ++diff;
        if (a[i].sub_x != 48 && a[i].sub_y != 48) ++off_centre;
    }
    EXPECT_EQ(diff, 0L);
    EXPECT(off_centre > 100);   // the lanes are in play
    std::error_code ec;
    fs::remove(tmp, ec);
}

// (sec. 8): the vehicles on the map, in the rows of the retail
// probe (tags 13 and 12). GOC_VEH_DUMP=<dir>, GOC_PED_TICKS as above.
GOC_TEST(vehicle_census_scene1) {
    auto w = world_of("Scene1");
    if (!w) return;
    const std::string dump = env_or("GOC_VEH_DUMP");
    const std::string tk = env_or("GOC_PED_TICKS");
    const int ticks = tk.empty() ? 400 : std::atoi(tk.c_str());
    std::ofstream rows;
    if (!dump.empty()) {
        fs::create_directories(dump);
        dump_grid(*w->grid(), dump);
        rows.open(fs::path(dump) / "rows.bin", std::ios::binary);
    }
    struct V {
        std::uint32_t idx;
        int tag, x, y, sx, sy, sprite;
    };
    const auto snap = [&] {
        std::vector<V> out;
        const auto& all = w->entities().all();
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Vehicle || !e.on_map()) continue;
            if (e.raw_tag != 13 && e.raw_tag != 12) continue;
            out.push_back({static_cast<std::uint32_t>(i), e.raw_tag, e.fine_col, e.fine_row,
                           e.sub_x, e.sub_y, e.sprite_row});
        }
        return out;
    };
    std::array<long, 2> samples{}, moving{};
    long sampled = 0;
    for (int t = 0; t < ticks; t += kPeriod) {
        w->debug_run_ticks(kPeriod - kGap);
        const auto a = snap();
        w->debug_run_ticks(kGap);
        const auto b = snap();
        ++sampled;
        for (std::size_t k = 0; k < a.size() && k < b.size(); ++k) {
            const V& p = a[k];
            const V& q = b[k];
            const std::size_t slot = p.tag == 13 ? 0 : 1;
            ++samples[slot];
            if (p.x != q.x || p.y != q.y || p.sx != q.sx || p.sy != q.sy) ++moving[slot];
            if (rows.is_open()) {
                const std::int32_t row[15] = {t + kPeriod, p.tag, static_cast<std::int32_t>(p.idx),
                                              p.x, p.y, p.sx, p.sy, 0, q.x, q.y, q.sx, q.sy, 0,
                                              p.sprite << 8, 0};
                rows.write(reinterpret_cast<const char*>(row), sizeof row);
            }
        }
    }
    int by_src13[256] = {}, gang13 = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.raw_tag == 13) {
            ++by_src13[e.source_section];
            if (e.gang >= 0) ++gang13;
        }
    std::printf("  tag13 on map %ld, moving %ld; tag12 on map %ld, moving %ld (per sample, %ld samples)\n",
                samples[0] / (sampled ? sampled : 1), moving[0] / (sampled ? sampled : 1),
                samples[1] / (sampled ? sampled : 1), moving[1] / (sampled ? sampled : 1), sampled);
    std::printf("  tag13 by source:");
    for (int k = 0; k < 256; ++k)
        if (by_src13[k]) std::printf(" %d=%d", k, by_src13[k]);
    std::printf(" gang=%d; traffic agents %zu, driving %zu\n", gang13, w->traffic().vehicle_count(),
                w->traffic().driving_count());
    EXPECT(samples[0] > 0);
    // pin: the lanes hold section 14's stock and nothing else. Retail
    // Scene1 keeps 111 of the 150 (sec. 8 names the other 39); the old
    // top-up gave 587.
    EXPECT_EQ(w->traffic().vehicle_count(), 151u);
    EXPECT_EQ(by_src13[goc::core::TrafficSystem::kAmbientSource] - gang13, 0);
    long standing = 0;
    for (const auto& e : w->entities().all())
        if (e.kind == goc::core::EntityKind::Vehicle && e.source_section == 14 &&
            (e.raw_tag == 12 || e.raw_tag == 13) && e.pcore_suppressed)
            ++standing;
    std::printf("  section-14 stop bits: %ld\n", standing);
    EXPECT(standing > 0);   // retail keeps 9 + 9 standing on its lists
}
