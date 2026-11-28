// (wave 37, 2026-11-20): the last movement / pursuit rows - the bomb throw's Stop(0, 166)
// hold, the intimidate site arm's area search (0x4D8950), and the reads behind the post squad's
// long route, the ambient drivers and the shot at a hidden rider.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "assets/pal/palette.h"
#include "assets/people/people.h"
#include "core/sim/save_state.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/actions_table.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/gen_tables.h"
#include "data/xtx/xtx.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"
#include "world_tables.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool w4_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

std::optional<World> w4_scene1() {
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

std::vector<Entity>& w4_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

// A live class-28 man of an AI gang standing on the map.
std::size_t w4_ai_lieutenant(World& w) {
    const auto& all = w.entities().all();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.on_map() || e.raw_tag != 28) continue;
        if (e.gang < 0 || static_cast<std::size_t>(e.gang) >= w.gangs().size()) continue;
        if (w.gangs()[static_cast<std::size_t>(e.gang)].human) continue;
        if (!w.orders().queue(i)) continue;
        return i;
    }
    return SIZE_MAX;
}

// The nearest business master 6..25 cells from `me` not run by his gang whose door the scan finds.
bool w4_pick_business(World& w, const Entity& me, int& dc, int& dr) {
    const auto& grid = *w.grid();
    int best = 1 << 20;
    dc = dr = -1;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const goc::core::Cell* c = grid.at(col, row);
            if (!c || !c->is_business()) continue;
            if ((c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
                (c->master_col != col || c->master_row != row))
                continue;
            if (c->runner_gang == me.gang) continue;
            const int d = std::max(std::abs(static_cast<int>(col) - me.fine_col),
                                   std::abs(static_cast<int>(row) - me.fine_row));
            if (d < 6 || d > 25 || d >= best) continue;
            if (!w.civilians().has_door(static_cast<int>(col), static_cast<int>(row), w.movement()))
                continue;
            best = d;
            dc = static_cast<int>(col);
            dr = static_cast<int>(row);
        }
    return dc >= 0;
}

}  // namespace

// W4.2: the bomb's throw arm (flags bit2 clear) holds Stop(0, 166) while an officer
// watches him at the end of his walk (0x4D2950 L318-L328: 0x403F44(this + 2), then 0x40124E(0,
// 166)); the phase runs again only once the Stop has counted down (vt+0xD0). An officer stands
// beside him as he arrives and walks away a few ticks into the hold: the man keeps holding for
// the Stop's length. The recode's case 0 cleared the slot's wait word every update, so the watch
// was re-tested each update and he threw as soon as the officer left.
GOC_TEST(w4_bomb_throw_holds_the_whole_stop_166) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w4_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = w4_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& all = w4_people(*w);
    int dc = -1, dr = -1;
    EXPECT(w4_pick_business(*w, all[lt], dc, dr));
    if (dc < 0) return;
    std::size_t cop = SIZE_MAX;
    for (std::size_t k = 0; k < all.size() && cop == SIZE_MAX; ++k)
        if (all[k].kind == EntityKind::Person && all[k].alive && !all[k].aboard &&
            (all[k].raw_tag == 18 || all[k].raw_tag == 20))
            cop = k;
    EXPECT(cop != SIZE_MAX);
    if (cop == SIZE_MAX) return;
    const std::uint16_t far_c = all[cop].fine_col, far_r = all[cop].fine_row;
    EXPECT(std::max(std::abs(static_cast<int>(far_c) - dc), std::abs(static_cast<int>(far_r) - dr)) >
           30);
    w->debug_set_armory(static_cast<std::size_t>(all[lt].gang), goc::core::kOrderBombSlot, 5);
    goc::core::Order o;
    o.kind = OrderKind::BombBusiness;
    o.flags = 0;   // the throw arm
    o.dest_col = static_cast<std::uint16_t>(dc);
    o.dest_row = static_cast<std::uint16_t>(dr);
    w->orders().assign(lt, o);
    // Phase A: the officer shadows him (his own cell) until he has stood still, at phase 0, for
    // a few ticks: the walk is spent and the hold has begun. Phase B: the officer is far away.
    int still = 0, hold_from = -1, released = -1;
    int pc = all[lt].fine_col, pr = all[lt].fine_row, psx = all[lt].sub_x, psy = all[lt].sub_y;
    for (int t = 0; t < 8000; ++t) {
        Entity& c = all[cop];
        if (hold_from < 0) {
            c.fine_col = all[lt].fine_col;
            c.fine_row = all[lt].fine_row;
        } else {
            c.fine_col = far_c;
            c.fine_row = far_r;
        }
        w->debug_run_ticks(1);
        const goc::core::OrderQueue* q = w->orders().queue(lt);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        const bool live = cur && cur->kind == OrderKind::BombBusiness;
        if (!live) break;
        const Entity& me = all[lt];
        const bool moved = me.fine_col != pc || me.fine_row != pr || me.sub_x != psx ||
                           me.sub_y != psy;
        pc = me.fine_col;
        pr = me.fine_row;
        psx = me.sub_x;
        psy = me.sub_y;
        if (hold_from < 0) {
            still = (cur->phase() == 0 && !moved && cur->door_col < 0xFFFE) ? still + 1 : 0;
            if (still >= 4) hold_from = t;
        } else if (cur->phase() != 0) {
            released = t;
            break;
        }
    }
    std::printf("  site (%d,%d): hold seen from tick %d, threw at tick %d (%d ticks after the "
                "officer left)\n",
                dc, dr, hold_from, released, released - hold_from);
    EXPECT(hold_from >= 0);
    EXPECT(released > hold_from);
    // The Stop is 166 counted down by the game speed; the officer left four ticks in.
    EXPECT(released - hold_from >= 40);
}

// W4.5: the intimidate exec's site arm (no target, 0x4D1200 L136-L310) is an area
// machine: phase 0 takes the nearest candidate of the order's area (0x403143 = 0x4D8950, rings
// around the man, 0x4D8EA0 case 0x13), walks to it, rolls on its occupier after the phase-3
// countdown and goes back to phase 0 for the next building (LABEL_152); no candidate left ends the
// order. An order over two shops visits both, the nearer first. The recode took the order's one
// cell, rolled once and ended.
GOC_TEST(w4_intimidate_site_area_visits_each_building) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w4_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    wire_app_combat_tables(*w);
    w->reanchor_systems();
    const std::size_t lt = w4_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    const auto& all = w->entities().all();
    const Entity& me = all[lt];
    const auto& grid = *w->grid();
    // Two business masters (type 3 / 9, 0x4D8EA0 case 0x13's) with doors, 6..25 cells from him,
    // 2..8 apart.
    struct Shop { int c, r, d; };
    std::vector<Shop> shops;
    for (std::uint32_t row = 0; row < grid.fine_height(); ++row)
        for (std::uint32_t col = 0; col < grid.fine_width(); ++col) {
            const goc::core::Cell* c = grid.at(col, row);
            if (!c || (c->type != 3 && c->type != 9)) continue;
            if ((c->master_col != 0xFFFF || c->master_row != 0xFFFF) &&
                (c->master_col != col || c->master_row != row))
                continue;   // a part of a bigger building
            if (c->runner_gang == me.gang || c->racket_gang == me.gang) continue;
            if (c->order_flags & (4 | 2 | 0x10)) continue;
            const int d = std::max(std::abs(static_cast<int>(col) - me.fine_col),
                                   std::abs(static_cast<int>(row) - me.fine_row));
            if (d < 6 || d > 25) continue;
            if (!w->civilians().has_door(static_cast<int>(col), static_cast<int>(row),
                                         w->movement()))
                continue;
            shops.push_back({static_cast<int>(col), static_cast<int>(row), d});
        }
    std::sort(shops.begin(), shops.end(), [](const Shop& a, const Shop& b) { return a.d < b.d; });
    int ia = -1, ib = -1;
    for (std::size_t i = 0; i < shops.size() && ia < 0; ++i)
        for (std::size_t j = i + 1; j < shops.size(); ++j) {
            const int sep = std::max(std::abs(shops[i].c - shops[j].c),
                                     std::abs(shops[i].r - shops[j].r));
            if (sep >= 2 && sep <= 8 && shops[j].d > shops[i].d) {
                ia = static_cast<int>(i);
                ib = static_cast<int>(j);
                break;
            }
        }
    EXPECT(ia >= 0);
    if (ia < 0) return;
    const Shop near = shops[static_cast<std::size_t>(ia)], far = shops[static_cast<std::size_t>(ib)];
    goc::core::Order o;
    o.kind = OrderKind::IntimidatePerson;
    o.dest_col = static_cast<std::uint16_t>(far.c);   // the job card's point: the farther shop
    o.dest_row = static_cast<std::uint16_t>(far.r);
    o.area.resize(static_cast<std::uint16_t>(grid.width() * 5),
                  static_cast<std::uint16_t>(grid.height() * 5));
    o.area.set(near.c, near.r);
    o.area.set(far.c, far.r);
    w->orders().assign(lt, o);
    std::vector<std::pair<int, int>> rolled;   // the dests he counted down at (phase 3)
    bool ended = false;
    for (int t = 0; t < 12000; ++t) {
        w->debug_run_ticks(1);
        const goc::core::OrderQueue* q = w->orders().queue(lt);
        const goc::core::Order* cur = q ? q->current() : nullptr;
        if (!cur || cur->kind != OrderKind::IntimidatePerson) {
            ended = true;
            break;
        }
        if (cur->phase() == 3) {
            const std::pair<int, int> at{cur->dest_col, cur->dest_row};
            if (rolled.empty() || rolled.back() != at) rolled.push_back(at);
        }
    }
    std::printf("  near (%d,%d) d %d, far (%d,%d) d %d: %zu building(s) visited", near.c, near.r,
                near.d, far.c, far.r, far.d, rolled.size());
    for (const auto& p : rolled) std::printf(" (%d,%d)", p.first, p.second);
    std::printf(", ended %d\n", ended ? 1 : 0);
    EXPECT_EQ(rolled.size(), 2u);
    if (rolled.size() >= 2) {
        EXPECT_EQ(rolled[0].first, near.c);   // 0x4D8950: the nearer first
        EXPECT_EQ(rolled[0].second, near.r);
        EXPECT_EQ(rolled[1].first, far.c);
        EXPECT_EQ(rolled[1].second, far.r);
    }
    EXPECT(ended);   // no candidate left: the done bit
}

namespace {

struct W4Tables {
    std::optional<goc::data::ActionsTable> actions;
    std::optional<goc::data::EconomicsTable> econ;
    std::optional<goc::assets::PeopleBank> bank;
};

// Scene1 wired as test_police_standing.cpp's police_world (actions, economics, anim shapes,
// the hit tables).
std::optional<World> w4_police_world(W4Tables& t) {
    auto w = w4_scene1();
    if (!w) return std::nullopt;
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
    w->set_actions_table(&*t.actions);
    w->movement().set_actions(&*t.actions);
    w->set_economics_table(&*t.econ);
    goc::core::AnimBankShape shapes(t.bank->anim_count());
    for (std::size_t a = 0; a < t.bank->anim_count(); ++a) {
        const goc::assets::PeopleAnim& anim = t.bank->anim(a);
        shapes[a].resize(anim.size());
        for (std::size_t k = 0; k < anim.size(); ++k) {
            shapes[a][k].n_frames = static_cast<std::uint8_t>(anim[k].frames.size());
            shapes[a][k].strides.assign(anim[k].rates.begin(), anim[k].rates.end());
        }
    }
    w->set_anim_shapes(std::move(shapes));
    wire_app_combat_tables(*w);
    return w;
}

// After the week-0 police upkeep: a post squad whose head stands on his post cell, one of his
// men (not the head) on that cell too, and a walkable street spot 2..4 cells from the cell along
// a row or a column, where the man is moved before the squad's first tick.
struct W4OffCell {
    bool ok = false;
    std::size_t head = 0, man = 0;
    int post_c = 0, post_r = 0, off_c = 0, off_r = 0;
};

W4OffCell w4_move_a_post_man_off(World& w) {
    W4OffCell r;
    auto& all = w4_people(w);
    for (std::size_t i = 0; i < all.size() && !r.ok; ++i) {
        if (all[i].kind != EntityKind::Person || !all[i].on_map()) continue;
        if (w.police_duty_view(i).role != 3) continue;   // kRolePost
        const goc::core::OrderQueue* q = w.orders().queue(i);
        const goc::core::Order* o = q ? q->current() : nullptr;
        if (!o || o->target_index1 == 0 || o->target_index1 - 1 == i) continue;
        const std::size_t head = o->target_index1 - 1;
        const goc::core::OrderQueue* hq = w.orders().queue(head);
        const goc::core::Order* ho = hq ? hq->current() : nullptr;
        if (!ho || ho->kind != OrderKind::GuardPosition) continue;
        const int pc = ho->dest_col, pr = ho->dest_row;
        if (all[head].fine_col != pc || all[head].fine_row != pr) continue;
        if (all[i].fine_col != pc || all[i].fine_row != pr) continue;
        for (int d = 2; d <= 4 && !r.ok; ++d)
            for (int k = 0; k < 4 && !r.ok; ++k) {
                const int c = pc + (k == 0 ? d : k == 1 ? -d : 0);
                const int rr = pr + (k == 2 ? d : k == 3 ? -d : 0);
                if (!w.movement().walkable(c, rr)) continue;
                if (!w.movement().street_quadrant(c, rr, all[i].sub_x, all[i].sub_y)) continue;
                r.ok = true;
                r.head = head;
                r.man = i;
                r.post_c = pc;
                r.post_r = pr;
                r.off_c = c;
                r.off_r = rr;
            }
    }
    if (!r.ok) return r;
    Entity& m = all[r.man];
    m.fine_col = static_cast<std::uint16_t>(r.off_c);
    m.fine_row = static_cast<std::uint16_t>(r.off_r);
    return r;
}

struct W4CountRng final : goc::core::IRng {
    std::uint32_t draws = 0;
    std::uint32_t next_u32() override {
        ++draws;
        return 0u;   // rand % 2 == 0 (down), % 4 == 0: every roll keeps the goal's byte
    }
    void seed(std::uint32_t) override {}
};

}  // namespace

// W4.1: 0x747F90 -> 0x565F00 for a post man off the squad's first goal's cell. The
// prefix 0x565E40 pushes is 0x564060(his Pos6, that goal's Pos6, speed, 0); across cells that is
// 0x5642C0's route (0x563DB0 -> the crawler 0x564850), whose goals carry +4 = 0, so 0x562990
// rolls every one of them and every squad goal after them (2 draws a try, at least one try a
// goal), and 0x563670 merges and cuts the lot. The copy's goals step a cell at most each, lead
// from his cell to the post cell, and (rolls of 0) end on the squad's last goal. The old port
// drew one roll per axis (4 draws) and walked the ped router to that spot. New API: this does not
// build at base.
GOC_TEST(w4_lane_far_rolls_each_goal_of_the_long_route) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    W4Tables t;
    auto w = w4_police_world(t);
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const W4OffCell oc = w4_move_a_post_man_off(*w);
    EXPECT(oc.ok);
    if (!oc.ok) return;
    const auto& all = w->entities().all();
    const Entity& hd = all[oc.head];
    const goc::core::Order* ho = w->orders().queue(oc.head)->current();
    // The squad's goals: 0x565120 inside the post cell, from the head to the door point.
    std::vector<goc::core::MovementSystem::WorldGoal> squad;
    for (const auto& g :
         goc::core::MovementSystem::lane_route(hd.sub_x, hd.sub_y, ho->dest_sub_x, ho->dest_sub_y))
        squad.push_back({oc.post_c * 96 + g.sx, oc.post_r * 96 + g.sy, g.gx, g.gy, g.cut});
    if (squad.empty())   // the head on the door point already: one goal to it from his spot
        squad.push_back({oc.post_c * 96 + ho->dest_sub_x, oc.post_r * 96 + ho->dest_sub_y, 1, 0,
                         false});
    const Entity& me = all[oc.man];
    std::vector<goc::core::MovementSystem::WorldGoal> route;
    EXPECT(w->movement().route_goals(oc.man, me.fine_col, me.fine_row, me.sub_x, me.sub_y,
                                     squad.front().x / 96, squad.front().y / 96,
                                     squad.front().x % 96, squad.front().y % 96, 0, route));
    W4CountRng rng;
    std::vector<goc::core::MovementSystem::LaneGoal> lane;
    EXPECT(w->movement().lane_far(oc.man, me.fine_col, me.fine_row, me.sub_x, me.sub_y, squad,
                                  rng, lane));
    int c = me.fine_col, r = me.fine_row, big_step = 0;
    for (const auto& g : lane) {
        if (std::abs(g.dc) > 1 || std::abs(g.dr) > 1) ++big_step;
        c += g.dc;
        r += g.dr;
    }
    std::printf("  man (%u,%u) -> post (%d,%d): route %zu goals + squad %zu, %u draws, %zu lane "
                "goals ending (%d,%d) sub (%d,%d)\n",
                static_cast<unsigned>(me.fine_col), static_cast<unsigned>(me.fine_row), oc.post_c,
                oc.post_r, route.size(), squad.size(), rng.draws, lane.size(), c, r,
                lane.empty() ? -1 : lane.back().sx, lane.empty() ? -1 : lane.back().sy);
    EXPECT(!route.empty());
    EXPECT(rng.draws >= 2u * static_cast<std::uint32_t>(route.size() + squad.size()));
    EXPECT(rng.draws % 2u == 0u);
    EXPECT_EQ(big_step, 0);
    EXPECT_EQ(c, oc.post_c);
    EXPECT_EQ(r, oc.post_r);
    EXPECT(!lane.empty());
    if (!lane.empty()) {
        EXPECT_EQ(static_cast<int>(lane.back().sx), squad.back().x % 96);
        EXPECT_EQ(static_cast<int>(lane.back().sy), squad.back().y % 96);
    }
}

// W4.1: the same in the sim. A post man moved off his post cell before the squad's first tick
// walks the copied goal list from the hand-off (no planned path: the ped router's legs are not
// his) and stops in the post cell on a Stand naming his head. The old port gave him one roll per
// axis and the ped router's planned legs (a path on his walk).
GOC_TEST(w4_post_man_off_the_cell_walks_the_copied_goals) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    W4Tables t;
    auto w = w4_police_world(t);
    EXPECT(w.has_value());
    if (!w) return;
    w->advance(0.0);
    w->debug_run_police_upkeep();
    const W4OffCell oc = w4_move_a_post_man_off(*w);
    EXPECT(oc.ok);
    if (!oc.ok) return;
    const auto& all = w->entities().all();
    const std::uint64_t t0 = w->sim_ticks();
    std::uint32_t max_path = 0;
    int walked_ticks = 0, guard = 0;
    while (w->sim_ticks() < t0 + 3000 && ++guard < 100000) {
        w->advance(0.03);
        const auto wp = w->movement().walk_probe(oc.man);
        if (wp.directed && !wp.done) {
            ++walked_ticks;
            max_path = std::max(max_path, wp.path_len);
        }
    }
    const Entity& me = all[oc.man];
    const goc::core::Order* o = w->orders().queue(oc.man)->current();
    std::printf("  man #%zu set off at (%d,%d), post (%d,%d): walked %d samples, longest planned "
                "path %u, ended (%u,%u) sub (%d,%d) on kind %d\n",
                oc.man, oc.off_c, oc.off_r, oc.post_c, oc.post_r, walked_ticks, max_path,
                static_cast<unsigned>(me.fine_col), static_cast<unsigned>(me.fine_row), me.sub_x,
                me.sub_y, o ? static_cast<int>(o->kind) : -1);
    EXPECT(walked_ticks > 0);
    EXPECT_EQ(max_path, 0u);   // the copied goals, not a planned path
    EXPECT_EQ(static_cast<int>(me.fine_col), oc.post_c);
    EXPECT_EQ(static_cast<int>(me.fine_row), oc.post_r);
    EXPECT(o != nullptr && o->kind == OrderKind::Stand && o->target_index1 == oc.head + 1);
}

// W4.1 (GOCS v87): a walker's lane goals carry their cell facts (dc, dr, pass) in the v82 tail's
// goal byte. A v87 image keeps them; the same image stamped v86 reads them as 0 (bit 0 the cut
// flag alone, as v82..v86 wrote it).
GOC_TEST(savestate_v87_lane_w4_far_lane_ladder) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = w4_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const std::size_t lt = w4_ai_lieutenant(*w);
    EXPECT(lt != SIZE_MAX);
    if (lt == SIZE_MAX) return;
    auto& mv = w->movement();
    mv.ensure_agent(lt);
    const auto& me = w->entities().all()[lt];
    EXPECT(mv.order_goto(lt, me.fine_col + 3, me.fine_row));
    std::vector<goc::core::MovementSystem::LaneGoal> lane(4);
    lane[0].gx = 1;
    lane[0].dc = 1;
    lane[0].pass = true;
    lane[1].gx = 1;
    lane[1].dc = 1;
    lane[1].sx = 30;
    lane[2].gy = -1;
    lane[2].dr = -1;
    lane[2].sy = 70;
    lane[3].gx = -1;
    lane[3].gy = 1;
    lane[3].dc = -1;
    lane[3].dr = 1;
    lane[3].cut = true;
    mv.set_lane(lt, lane);
    const std::string path = goctest::temp_fixture("goc_savestate_v87_w4");
    EXPECT(goc::core::save_world_state(*w, "Scene1", path));
    const auto same = [](const goc::core::MovementSystem::LaneGoal& a,
                         const goc::core::MovementSystem::LaneGoal& b, bool facts) {
        return a.sx == b.sx && a.sy == b.sy && a.gx == b.gx && a.gy == b.gy && a.cut == b.cut &&
               (facts ? (a.dc == b.dc && a.dr == b.dr && a.pass == b.pass)
                      : (a.dc == 0 && a.dr == 0 && !a.pass));
    };
    {
        auto w2 = w4_scene1();
        EXPECT(w2.has_value());
        if (!w2) return;
        EXPECT(goc::core::load_world_state(*w2, "Scene1", path));
        const auto got = w2->movement().lane_of(lt);
        EXPECT_EQ(got.size(), lane.size());
        for (std::size_t i = 0; i < got.size() && i < lane.size(); ++i)
            EXPECT(same(got[i], lane[i], true));
    }
    std::ifstream f(path, std::ios::binary);
    std::vector<char> b{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    f.close();
    EXPECT(goctest::downgrade_gocs_image(b, 86));
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    auto w3 = w4_scene1();
    EXPECT(w3.has_value());
    if (!w3) return;
    EXPECT(goc::core::load_world_state(*w3, "Scene1", path));
    const auto got = w3->movement().lane_of(lt);
    EXPECT_EQ(got.size(), lane.size());
    for (std::size_t i = 0; i < got.size() && i < lane.size(); ++i)
        EXPECT(same(got[i], lane[i], false));
    std::filesystem::remove(path);
}

namespace {

struct W4ViolCtx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// test_violence.cpp's scene1(): heap-held, the World points into the tables.
std::unique_ptr<W4ViolCtx> w4_violence_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<W4ViolCtx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

}  // namespace

// W4.5 (main's ruling on the ord6 pin): 0x4D8EA0 case 0x13 skips a shop whose flag word has 4, 2
// or 0x10. A first site roll flags the shop (0x10 on the keeper's success, 4 on a resist,
//), so a second site order on that shop finds no candidate (0x4D8950) and ends with no
// roll until the word clears: the keeper's attitude and the racket stay as the first roll left
// them. The old one-cell arm rolled again on the same shop.
GOC_TEST(w4_a_flagged_shop_takes_no_second_site_roll) {
    if (!w4_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = w4_violence_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w4_people(w);
    auto& grid = const_cast<goc::core::CityGrid&>(*w.grid());
    auto& mv = w.movement();
    std::size_t thug = SIZE_MAX;   // test_violence's find_gangster: an outdoor field man first
    for (int tag : {29, 28, 27, 26, 31})
        for (std::size_t i = 0; i < all.size() && thug == SIZE_MAX; ++i)
            if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == tag &&
                mv.walkable(all[i].fine_col, all[i].fine_row))
                thug = i;
    EXPECT(thug != SIZE_MAX);
    if (thug == SIZE_MAX) return;
    const int g = all[thug].gang;
    EXPECT(g >= 0 && g < 4);
    if (g < 0 || g > 3) return;
    const auto G = static_cast<std::size_t>(g);
    all[thug].intimidation = 100;   // the roll's bar: resistance >= 220
    const auto run = [&](const goc::core::Order& o) {
        w.orders().clear(thug);
        w.orders().assign(thug, o);
        for (int t = 0; t < 2000 && w.orders().queue(thug)->has_current(); ++t)
            w.debug_run_ticks(1);
        EXPECT(!w.orders().queue(thug)->has_current());
    };
    const auto park_beside = [&](int col, int row) {
        for (int r = 1; r <= 4; ++r)
            for (int dy = -r; dy <= r; ++dy)
                for (int dx = -r; dx <= r; ++dx) {
                    if (std::max(std::abs(dx), std::abs(dy)) != r) continue;
                    if (!mv.walkable(col + dx, row + dy)) continue;
                    all[thug].fine_col = static_cast<std::uint16_t>(col + dx);
                    all[thug].fine_row = static_cast<std::uint16_t>(row + dy);
                    return true;
                }
        return false;
    };
    const auto pavement_beside = [&](const goc::core::Cell& c) {
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if ((dx != 0 || dy != 0) && mv.walkable(c.fine_col + dx, c.fine_row + dy))
                    return true;
        return false;
    };
    std::vector<goc::core::Cell*> shops;   // test_violence's site shops
    for (auto& c : grid.cells_mutable()) {
        if ((c.type != 3 && c.type != 9) || !c.occupied || c.premises) continue;
        if (c.master_col != 0xFFFF || c.master_row != 0xFFFF) continue;
        if (c.racket_gang >= 0 || c.runner_gang >= 0 || c.runner_entity != 0) continue;
        if (c.closed_weeks != 0 || !pavement_beside(c)) continue;
        shops.push_back(&c);
        if (shops.size() == 2) break;
    }
    EXPECT_EQ(shops.size(), 2u);
    if (shops.size() < 2) return;
    const auto site_order = [&](goc::core::Cell& k, int h, int fear) {
        k.occ_hostility[G] = static_cast<std::uint8_t>(h);
        k.occ_fear[G] = static_cast<std::uint8_t>(fear);
        EXPECT(park_beside(k.fine_col, k.fine_row));
        goc::core::Order o;
        o.kind = OrderKind::IntimidatePerson;   // no person named: the site branch
        o.dest_col = k.fine_col;
        o.dest_row = k.fine_row;
        return o;
    };
    // The keeper's success flags the shop 0x10; the next order takes no roll.
    goc::core::Cell& k1 = *shops[0];
    run(site_order(k1, 100, 40));
    EXPECT_EQ(static_cast<int>(k1.occ_hostility[G]), 68);
    EXPECT((k1.order_flags & 0x10) != 0);
    run(site_order(k1, 100, 40));
    EXPECT_EQ(static_cast<int>(k1.occ_hostility[G]), 100);
    EXPECT_EQ(static_cast<int>(k1.occ_fear[G]), 40);
    // A resist flags it 4; the next order (a roll that would pass) takes no roll.
    goc::core::Cell& k2 = *shops[1];
    run(site_order(k2, 184, 0));
    EXPECT_EQ(static_cast<int>(k2.occ_hostility[G]), 184);
    EXPECT((k2.order_flags & 4) != 0);
    run(site_order(k2, 182, 0));
    EXPECT_EQ(static_cast<int>(k2.occ_hostility[G]), 182);
    EXPECT_EQ(static_cast<int>(k2.racket_gang), -1);
    std::printf("  k1 (%u,%u) flags 0x%x, k2 (%u,%u) flags 0x%x: no second roll\n",
                static_cast<unsigned>(k1.fine_col), static_cast<unsigned>(k1.fine_row),
                static_cast<unsigned>(k1.order_flags), static_cast<unsigned>(k2.fine_col),
                static_cast<unsigned>(k2.fine_row), static_cast<unsigned>(k2.order_flags));
}
