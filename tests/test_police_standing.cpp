// How long on-map police stand still in Scene1, with
// the app's table wiring, over a two-week run. GOC_POLICE_DUMP=<dir> writes
// the raw rows, which classifies the recode and
// the retail capture with one code path. GOC_POLICE_WEEKS overrides the length.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::data::Bytes;

namespace {

// One sample every 120 ticks: 40 per retail day (4800 ticks, 5 days a week).
constexpr std::uint32_t kPeriod = 120;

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

struct Tables {
    std::optional<goc::data::ActionsTable> actions;
    std::optional<goc::data::EconomicsTable> econ;
    std::optional<goc::assets::PeopleBank> bank;
};

std::optional<goc::core::World> police_world(Tables& t) {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    goc::core::World w;
    if (!w.load(secs)) return std::nullopt;
    t.actions = goc::data::ActionsTable::load(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "Actions.xtx").string());
    auto pal = goc::assets::Palette::load_jasc(
        (fs::path(GOC_GAME_ROOT) / "Graphics" / "game.pal").string());
    if (pal)
        t.bank = goc::assets::PeopleBank::load(
            (fs::path(GOC_GAME_ROOT) / "Graphics" / "PeopleSprites.dat").string(), *pal);
    std::ifstream ef(fs::path(GOC_GAME_ROOT) / "Data" / "Economics.xtx", std::ios::binary);
    if (ef) {
        const std::vector<std::uint8_t> eraw{std::istreambuf_iterator<char>(ef),
                                             std::istreambuf_iterator<char>()};
        const auto dec = goc::data::xtx_decode(eraw);
        t.econ = goc::data::EconomicsTable::parse(std::string(dec.begin(), dec.end()));
    }
    if (!t.actions || !t.bank || !t.econ) return std::nullopt;
    w.set_actions_table(&*t.actions);
    w.movement().set_actions(&*t.actions);
    w.set_economics_table(&*t.econ);
    goc::core::AnimBankShape shapes(t.bank->anim_count());
    for (std::size_t a = 0; a < t.bank->anim_count(); ++a) {
        const goc::assets::PeopleAnim& anim = t.bank->anim(a);
        shapes[a].resize(anim.size());
        for (std::size_t k = 0; k < anim.size(); ++k) {
            shapes[a][k].n_frames = static_cast<std::uint8_t>(anim[k].frames.size());
            shapes[a][k].strides.assign(anim[k].rates.begin(), anim[k].rates.end());
        }
    }
    w.set_anim_shapes(std::move(shapes));
    return w;
}

void write_rows(const goc::core::World& w, std::ofstream& out, std::uint64_t tick) {
    const auto& all = w.entities().all();
    const auto& ms = w.movement();
    const goc::core::CityGrid* g = w.grid();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || e.raw_tag < 17 || e.raw_tag > 20 ||
            (!e.on_map() && !e.aboard))
            continue;
        // Retail's rows read a rider at his car.
        const auto& at = e.aboard && e.vehicle_index1 != 0 ? all[e.vehicle_index1 - 1] : e;
        const goc::core::Cell* c = g ? g->at(at.fine_col, at.fine_row) : nullptr;
        const auto* q = w.orders().queue(i);
        const goc::core::Order* o = q && q->has_current() ? q->current() : nullptr;
        const auto d = w.police_duty_view(i);
        const auto wp = ms.walk_probe(i);
        out << tick << ',' << w.week() << ',' << w.week_progress_ticks() << ',' << i << ','
            << int(e.raw_tag) << ',' << at.fine_col << ',' << at.fine_row << ','
            << int(at.sub_x) << ',' << int(at.sub_y) << ',' << int(e.action) << ','
            << (c ? int(c->type) : -1) << ',' << (c ? int(c->shape) : -1) << ','
            << (c ? int(c->attr) : -1) << ',' << (ms.walkable(e.fine_col, e.fine_row) ? 1 : 0)
            << ',' << (o ? int(o->kind) : -1) << ',' << (o ? int(o->flags) : 0) << ','
            << (o ? int(o->dest_col) : -1) << ',' << (o ? int(o->dest_row) : -1) << ','
            << (w.orders().leg_active_of(i) ? 1 : 0) << ',' << w.orders().exec_phase_of(i) << ','
            << d.role << ',' << d.station << ',' << (d.authored ? 1 : 0) << ','
            << (e.patrol_area ? 1 : 0) << ',' << (wp.has_agent ? 1 : 0) << ','
            << (wp.walking ? 1 : 0) << ',' << (wp.directed ? 1 : 0) << ','
            << (wp.done ? 1 : 0) << ',' << (wp.arrived ? 1 : 0) << ','
            << (wp.controlled ? 1 : 0) << ',' << (wp.stop_bit ? 1 : 0) << ','
            << (wp.held ? 1 : 0) << ',' << int(wp.zone) << ',' << int(wp.plan_src) << ','
            << wp.dest_col << ',' << wp.dest_row << ',' << wp.path_len << '\n';
    }
}

}  // namespace

GOC_TEST(police_standing_probe) {
    const std::string dump = env_or("GOC_POLICE_DUMP");
    if (dump.empty()) return;   // the probe proper; the pin is below
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    const std::string wk = env_or("GOC_POLICE_WEEKS");
    const std::uint32_t weeks = wk.empty() ? 2u : static_cast<std::uint32_t>(std::atoi(wk.c_str()));
    fs::create_directories(dump);
    std::ofstream out(fs::path(dump) / "rows.csv");
    out << "tick,week,wtick,idx,tag,x,y,sx,sy,action,ctype,shape,attr,walkable,kind,flags,"
           "ocol,orow,leg,phase,role,station,authored,beat,agent,walking,directed,done,"
           "arrived,controlled,stop,held,zone,plan,dcol,drow,pathlen\n";
    {
        std::ofstream gf(fs::path(dump) / "grid.csv");
        gf << "x,y,type,shape,attr\n";
        const auto* g = w->grid();
        for (std::uint32_t y = 0; y < g->fine_height(); ++y)
            for (std::uint32_t x = 0; x < g->fine_width(); ++x) {
                const auto* c = g->at(x, y);
                if (c)
                    gf << x << ',' << y << ',' << int(c->type) << ',' << int(c->shape) << ','
                       << int(c->attr) << '\n';
            }
    }
    // GOC_POLICE_SPEED=4: the golden_sim session's clock (--speed 4 --fixed-dt 0.24).
    const std::string sp = env_or("GOC_POLICE_SPEED");
    const int level = sp.empty() ? 0 : std::atoi(sp.c_str());
    w->scheduler().set_speed_level(level);
    const double dt = sp.empty() ? 0.02 : 0.24;
    const std::uint32_t w0 = w->week();
    std::uint64_t next = 0;
    int guard = 0;
    long directed[3] = {0, 0, 0}, starved[3] = {0, 0, 0};
    while (w->week() < w0 + weeks && ++guard < 4000000) {
        w->advance(dt);
        const std::uint64_t tick = w->scheduler().tick_count();
        if (tick >= next) {
            write_rows(*w, out, tick);
            next = tick + kPeriod;
            const auto& all = w->entities().all();
            for (std::size_t i = 0; i < all.size(); ++i) {
                const auto& e = all[i];
                if (e.kind != goc::core::EntityKind::Person || !e.on_map()) continue;
                const auto wp = w->movement().walk_probe(i);
                if (!wp.has_agent || !wp.directed) continue;
                const int cls = e.raw_tag >= 17 && e.raw_tag <= 20 ? 0 : e.raw_tag == 16 || e.raw_tag == 12 ? 1 : 2;
                ++directed[cls];
                if (!wp.walking && wp.path_len == 0) ++starved[cls];
            }
        }
    }
    std::printf("  directed samples, unplanned and still: police %ld/%ld civilians %ld/%ld others %ld/%ld\n",
                starved[0], directed[0], starved[1], directed[1], starved[2], directed[2]);
    const auto n = w->police_roster_counts();
    std::printf("  rosters: guard=%d posts=%d patrol=%d invest=%d backup=%d\n", n.guard, n.posts,
                n.patrol, n.investigation, n.backup);
}

namespace {

// World::PoliceRole, as police_duty_view reports it.
constexpr int kRoleGuard = 2, kRolePost = 3;

// The block anchors read from the running game, 0x408AEE over every type-8 cell
// of Scene1.
const std::pair<int, int> kRetailCivicAnchors[] = {
    {46, 77},  {76, 111}, {81, 71},  {96, 52},   {106, 32},  {111, 107}, {111, 147}, {116, 32},
    {116, 52}, {121, 7},  {126, 62}, {132, 111}, {136, 102}, {161, 72},  {166, 87},  {166, 107}};

}  // namespace

// One crew per BUILDING. The formers' 0x5C4610 test on a municipal
// building. Before: every one of its nine cells was an "anchor", with a crew.
GOC_TEST(sim6_police_anchors_match_the_running_game) {
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    w->advance(0.0);
    std::vector<std::pair<int, int>> civic;
    int type3 = 0;
    for (const auto& c : w->grid()->cells()) {
        if (!w->debug_police_anchor(c)) continue;
        if (c.type == 8) civic.emplace_back(c.fine_col, c.fine_row);
        if (c.type == 3) ++type3;
    }
    std::sort(civic.begin(), civic.end());
    std::vector<std::pair<int, int>> want(std::begin(kRetailCivicAnchors),
                                          std::end(kRetailCivicAnchors));
    std::sort(want.begin(), want.end());
    for (const auto& a : civic)
        if (std::find(want.begin(), want.end(), a) == want.end())
            std::printf("  extra anchor %d,%d\n", a.first, a.second);
    for (const auto& a : want)
        if (std::find(civic.begin(), civic.end(), a) == civic.end())
            std::printf("  missing anchor %d,%d\n", a.first, a.second);
    EXPECT(civic == want);
    EXPECT_EQ(type3, 1197);
}

// Scene1's weekly formers against the capture: guards indoors on the four
// demanding anchors (retail 14 people, 8/2/2/2 including the squad's own man);
// 7 buildings post 2 men each at a door, on the pavement.
GOC_TEST(sim6_guards_stay_inside_and_posts_stand_at_doors) {
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    w->advance(0.0);
    w->debug_run_police_upkeep();
    std::map<std::pair<int, int>, int> guards;
    int posts = 0, guards_outdoors = 0, posts_indoors = 0;
    const auto& all = w->entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto& e = all[i];
        if (e.kind != goc::core::EntityKind::Person || e.raw_tag < 17 || e.raw_tag > 20 ||
            !e.on_map())
            continue;
        const auto d = w->police_duty_view(i);
        const auto* c = w->grid()->at(e.fine_col, e.fine_row);
        if (d.role == kRoleGuard) {
            ++guards[{e.fine_col, e.fine_row}];
            if (!c || c->type == 0) ++guards_outdoors;
        } else if (d.role == kRolePost) {
            ++posts;
            if (!c || c->type != 0) ++posts_indoors;
        }
    }
    const std::map<std::pair<int, int>, int> want = {
        {{96, 52}, 8}, {{106, 32}, 2}, {{113, 27}, 2}, {{116, 32}, 2}};
    EXPECT(guards == want);
    EXPECT_EQ(guards_outdoors, 0);
    EXPECT_EQ(posts, 14);
    EXPECT_EQ(posts_indoors, 0);
}

// The user's report, as a two-week Scene1 run sampled like the capture.
// Retail over 8 weeks: no officer off a post stood on a street cell longer than
// 2,880 ticks, 14 officers on posts stand the whole week, none stood on a park
// shape (41, 56+) longer than 360. Before: 110 guards stood or shuffled round
// four buildings, 8 of them on one spot for 21,120 ticks; and at this clock 36
// patrols stood frozen a mean 15,945 ticks, starved by the path-plan budget.
GOC_TEST(sim6_no_police_officer_stuck_over_two_weeks) {
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    // The golden_sim window's clock (--speed 4 --fixed-dt 0.24), where the plan budget froze
    // the patrols; level 0 never ran out of it.
    w->scheduler().set_speed_level(4);
    struct Run {
        int x = -1, y = -1, sx = -1, sy = -1;
        std::uint64_t first = 0, last = 0;
    };
    std::map<std::size_t, Run> runs, post_at;
    int post_moves = 0;
    std::uint64_t longest_off_post = 0, longest_park = 0;
    int most_street_guards = 0, posts_seen = 0;
    const std::uint32_t w0 = w->week();
    std::uint64_t next = 0;
    int guard = 0;
    while (w->week() < w0 + 2 && ++guard < 4000000) {
        w->advance(0.24);
        const std::uint64_t tick = w->scheduler().tick_count();
        if (tick < next) continue;
        next = tick + kPeriod;
        const auto& all = w->entities().all();
        int street_guards = 0, posts = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || e.raw_tag < 17 || e.raw_tag > 20 ||
                !e.on_map())
                continue;
            const auto* c = w->grid()->at(e.fine_col, e.fine_row);
            if (!c || c->type != 0) {
                runs.erase(i);
                continue;
            }
            const auto d = w->police_duty_view(i);
            if (d.role == kRoleGuard) ++street_guards;
            if (d.role == kRolePost) {
                ++posts;
                runs.erase(i);
                // A post holds its door point until the rollover.
                Run& pr = post_at[i];
                if (pr.first != 0 && pr.first == w->week() + 1 &&
                    (pr.x != e.fine_col || pr.y != e.fine_row || pr.sx != e.sub_x ||
                     pr.sy != e.sub_y))
                    ++post_moves;
                pr = Run{e.fine_col, e.fine_row, e.sub_x, e.sub_y, w->week() + 1u, tick};
                continue;
            }
            Run& r = runs[i];
            if (r.x != e.fine_col || r.y != e.fine_row || r.sx != e.sub_x || r.sy != e.sub_y) {
                r = Run{e.fine_col, e.fine_row, e.sub_x, e.sub_y, tick, tick};
            } else {
                r.last = tick;
                longest_off_post = std::max(longest_off_post, r.last - r.first);
                if (c->shape == 41 || c->shape >= 56)
                    longest_park = std::max(longest_park, r.last - r.first);
            }
        }
        most_street_guards = std::max(most_street_guards, street_guards);
        posts_seen = std::max(posts_seen, posts);
    }
    std::printf("  longest stand off a post %llu ticks, on a park shape %llu; posts %d\n",
                static_cast<unsigned long long>(longest_off_post),
                static_cast<unsigned long long>(longest_park), posts_seen);
    EXPECT(longest_off_post <= 2880);
    EXPECT(longest_park <= 2880);
    EXPECT_EQ(most_street_guards, 0);
    EXPECT_EQ(posts_seen, 14);
    EXPECT_EQ(post_moves, 0);
}

// The pacing curve with the app's Economics table wired (the soak pins in
// test_politics.cpp run without it, so they never reach the formers' quota
// path). GOC_POLICE_PACE=1 prints; compare a base build with this one.
GOC_TEST(police_standing_pacing_probe) {
    if (env_or("GOC_POLICE_PACE").empty()) return;
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    w->set_ticks_per_week(24000);
    w->scheduler().set_speed_level(4);
    w->set_opponents_ai(0);
    w->set_suspicion_table(suspicion_table_for_tests());
    const std::string burn = env_or("GOC_POLICE_BURN");
    if (!burn.empty()) w->debug_burn_rng(std::atoi(burn.c_str()));
    std::uint32_t crossed = 0;
    while (w->week() < 25 && w->outcome() == goc::core::Outcome::None) {
        const std::uint32_t wk = w->week();
        int guard = 0;
        while (w->week() == wk && ++guard < 30000) w->advance(0.25);
        if (guard >= 30000) break;
        int best = 0;
        for (std::size_t g = 0; g < w->gangs().size() && g < 4; ++g)
            if (w->gangs()[g].active)
                best = std::max(best, w->grid()->claimed_blocks(static_cast<int>(g)));
        if (crossed == 0 && best >= 100) crossed = w->week();
        int arrested = 0;
        for (const auto& e : w->entities().all())
            if (e.kind == goc::core::EntityKind::Person && e.alive && e.custody) ++arrested;
        std::printf("  wk %u best %d crossed %u human cash %lld crimes %zu custody %d\n", w->week(),
                    best, crossed, static_cast<long long>(w->gangs()[0].cash),
                    w->justice().crimes().size(), arrested);
    }
    std::printf("  ended wk %u outcome %d\n", w->week(), static_cast<int>(w->outcome()));
}

// Who walks the street, by the formers' lists. Retail,
// FAT CHANCE, idle human, week 1: 14 on posts, 64 backup men (16 squads of a head
// and 3, the men in their head's cell, mean 0.06 cells), 8 anchor patrols + 41 beats
// from the mayor scale. Before: 26 beats shared with the anchors and no backup
// squad, 41 on the street. 0x4C2FD0 bounds the bytes: 128..255 +-32 and 0..127 +-32.
GOC_TEST(sim7_street_police_lists_match_the_running_game) {
    Tables t;
    auto w = police_world(t);
    if (!w) return;
    w->scheduler().set_speed_level(4);
    const std::uint32_t w0 = w->week();
    int guard = 0;
    double street_sum = 0, gap_sum = 0;
    int samples = 0, gaps = 0;
    std::uint64_t next = 0;
    int week0_backup = -1, week0_posts = -1;
    int on_foot_men = 0, car_moves = 0, car_samples = 0;
    std::map<std::size_t, std::pair<int, int>> car_at;
    int backup = 0, patrol = 0, post = 0;
    while (w->week() < w0 + 2 && ++guard < 4000000) {
        w->advance(0.24);
        const std::uint64_t tick = w->scheduler().tick_count();
        if (tick < next) continue;
        next = tick + kPeriod;
        const auto& all = w->entities().all();
        backup = patrol = post = 0;
        int street = 0;
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& e = all[i];
            if (e.kind != goc::core::EntityKind::Person || e.raw_tag < 17 || e.raw_tag > 20 ||
                (!e.on_map() && !e.aboard))
                continue;
            const auto& at = e.aboard && e.vehicle_index1 != 0 ? all[e.vehicle_index1 - 1] : e;
            const auto* c = w->grid()->at(at.fine_col, at.fine_row);
            if (c && c->type == 0) ++street;
            const auto d = w->police_duty_view(i);
            if (d.role == 5) {
                ++backup;
                const auto* q = w->orders().queue(i);
                const goc::core::Order* o = q && q->has_current() ? q->current() : nullptr;
                if (o && o->target_index1 != 0 && !e.aboard) ++on_foot_men;
                if (o && o->target_index1 == 0 && o->money != 0) {
                    const auto& car = all[static_cast<std::size_t>(o->money) - 1];
                    if (car.fine_col != car_at[i].first || car.fine_row != car_at[i].second)
                        ++car_moves;
                    car_at[i] = {car.fine_col, car.fine_row};
                    ++car_samples;
                }
                if (o && o->target_index1 != 0 && w->week_progress_ticks() > 4800) {
                    const auto& h = all[o->target_index1 - 1];
                    const auto& hat = h.aboard && h.vehicle_index1 != 0 ? all[h.vehicle_index1 - 1] : h;
                    gap_sum += std::max(std::abs(int(hat.fine_col) - int(at.fine_col)),
                                        std::abs(int(hat.fine_row) - int(at.fine_row)));
                    ++gaps;
                }
            }
            if (d.role == 1 && !d.authored) ++patrol;
            if (d.role == 3) ++post;
        }
        if (w->week() == w0 && week0_backup < 0) {
            week0_backup = backup;
            week0_posts = post;
        }
        if (w->week() == w0 + 1) {
            street_sum += street;
            ++samples;
        }
    }
    EXPECT_EQ(week0_backup, 64);    // the build pass: retail's first sample has them
    EXPECT_EQ(week0_posts, 0);      // and no door posts
    EXPECT_EQ(backup, 64);
    EXPECT_EQ(post, 14);
    const int beats = w->debug_last_patrol_budget();
    // 100 * (sum/4 + 355) / 1320 with each gang's pair inside the roll's bounds.
    EXPECT(beats >= 17 && beats <= 46);
    EXPECT_EQ(patrol, 8 + beats);
    EXPECT(gaps > 1000);
    const double gap = gap_sum / std::max(gaps, 1);
    const double street = street_sum / std::max(samples, 1);
    std::printf("  beats %d patrol %d, street police week 1 %.1f (retail 125), man-head gap %.2f (retail 0.06)\n",
                beats, patrol, street, gap);
    std::printf("  cars moving %d of %d samples (retail 75%%), men on foot %d\n", car_moves, car_samples,
                on_foot_men);
    EXPECT(car_samples > 1000);
    EXPECT(car_moves * 2 > car_samples);
    EXPECT(gap < 1.5);
    EXPECT(street > 100.0 && street < 160.0);
}
