// (2026-11-16): Kill's search phase and the small sim rows.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <vector>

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

bool s31_install_present() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Data", ec);
}

std::optional<World> s31_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return std::nullopt;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    World w;
    if (!w.load(secs)) return std::nullopt;
    w.set_suspicion_table(suspicion_table_for_tests());
    wire_app_combat_tables(w);
    return w;
}

auto& s31_people(World& w) {
    return const_cast<goc::core::EntityStore&>(w.entities()).all_mutable();
}

const Cell* s31_master(const World& w, int c, int r) {
    if (c < 0 || r < 0) return nullptr;
    const Cell* x = w.grid()->at(static_cast<std::uint32_t>(c), static_cast<std::uint32_t>(r));
    if (x && (x->master_col != 0xFFFF || x->master_row != 0xFFFF))
        x = w.grid()->at(x->master_col, x->master_row);
    return x;
}

// 0x60B900 / 0x60BA00: the cell's object is type 3 and its vt+0x12C kind is 57 or 91
// (Economics rows 57 Gym and 91 Pool hall).
bool s31_bar(const World& w, int c, int r) {
    const Cell* m = s31_master(w, c, r);
    return m && m->type == 3 && (m->biz_kind == 57 || m->biz_kind == 91);
}

// 0x4E2130 / 0x4E1F00's HQ test: a type-2 object whose +0x54 is 10 (a premises cell of
// the recode, not type 4, with illegal type 10).
bool s31_hq(const World& w, int c, int r) {
    const Cell* m = s31_master(w, c, r);
    return m && m->premises && m->type != 4 && m->premises->ill_type == 10;
}

// The nearest walkable cell of a building cell's radius 1..2 ring (the recode's door).
bool s31_door(World& w, int c, int r, int& dc, int& dr) {
    for (int rad = 1; rad <= 2; ++rad)
        for (int dy = -rad; dy <= rad; ++dy)
            for (int dx = -rad; dx <= rad; ++dx) {
                if (std::max(std::abs(dx), std::abs(dy)) != rad) continue;
                if (!w.movement().walkable(c + dx, r + dy)) continue;
                dc = c + dx;
                dr = r + dy;
                return true;
            }
    return false;
}

std::vector<std::pair<int, int>> s31_bars(const World& w) {
    std::vector<std::pair<int, int>> out;
    const int W = static_cast<int>(w.grid()->fine_width());
    const int H = static_cast<int>(w.grid()->fine_height());
    for (int r = 0; r < H; ++r)
        for (int c = 0; c < W; ++c)
            if (s31_bar(w, c, r)) out.emplace_back(c, r);
    return out;
}

double s31_cells(int c0, int r0, int c1, int r1) {
    return std::sqrt(static_cast<double>((c1 - c0) * (c1 - c0) + (r1 - r0) * (r1 - r0)));
}

// An indoor gang man of gang `g` and class `tag` (not his gang's boss), or 0.
std::uint32_t s31_indoor_man(World& w, int g, int tag, bool allow_hq) {
    const auto& all = w.entities().all();
    const std::uint32_t boss1 = g >= 0 ? w.designated_boss_index1(static_cast<std::size_t>(g)) : 0;
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang != g ||
            e.raw_tag != tag || i + 1 == boss1)
            continue;
        if (w.movement().walkable(e.fine_col, e.fine_row)) continue;
        if (!allow_hq && s31_hq(w, e.fine_col, e.fine_row)) continue;
        return static_cast<std::uint32_t>(i) + 1;
    }
    return 0;
}

// A class-29 hood of gang `g`, armed, his orders and walk cleared, stood at (c, r).
std::size_t s31_hunter(World& w, int g, std::uint32_t not1, int c, int r) {
    auto& all = s31_people(w);
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (i + 1 == not1 || e.kind != EntityKind::Person || !e.alive || !e.on_map() ||
            e.gang != g || e.raw_tag != 29)
            continue;
        w.orders().clear(i);
        w.movement().cancel_goto(i);
        e.fine_col = static_cast<std::uint16_t>(c);
        e.fine_row = static_cast<std::uint16_t>(r);
        e.sub_x = e.sub_y = 48;
        e.weapon = 9;   // a pistol: the Kill stays a Kill (0x4D6E40 ph0)
        e.firearms = 255;
        return i;
    }
    return all.size();
}

void s31_kill(World& w, std::size_t hunter, std::uint32_t target1, const Order* base = nullptr) {
    auto& all = s31_people(w);
    for (Entity& e : all) e.seen_cooldown = {};
    Order o = base ? *base : Order{};
    o.kind = OrderKind::KillPerson;
    o.flags = goc::core::kOrderAutoIssued;
    o.target_index1 = target1;
    o.target_id = all[target1 - 1].id;
    w.orders().clear_feedback();
    w.orders().set_order(hunter, o);
}

const Order* s31_live_kill(World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    if (!q || !q->current() || q->current()->kind != OrderKind::KillPerson) return nullptr;
    return q->current();
}

}  // namespace

// An unseen gang man indoors, none of 0x5DE990's walk-in cases, far
// off: the pursuit goal goes to its search phase (phase 0 L205-L216 -> phase 1) and stays
// there; not at a bar, the hunter walks to 0x4E2130(man): the man 15 cells or more away (or
// in an HQ), the point moves toward him by d * intelligence / 256 cells and 0x60B950 picks
// the nearest bar not yet picked from there (marked in the order's bitmap +0x28). Before,
// the order ended unreported on its first tick.
GOC_TEST(s31_sim10_unseen_far_man_indoors_is_searched_bar_to_bar) {
    if (!s31_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s31_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->scheduler().set_speed_level(0);
    w->advance(w->scheduler().tick_seconds());   // the order system's world is set
    const auto bars = s31_bars(*w);
    std::printf("  Scene1 bar cells (Gym / Pool hall): %zu\n", bars.size());
    EXPECT(!bars.empty());
    std::uint32_t t1 = s31_indoor_man(*w, 1, 26, true);
    if (t1 == 0) t1 = s31_indoor_man(*w, 1, 29, true);
    EXPECT(t1 != 0);
    if (t1 == 0) return;
    const Entity& tgt = w->entities().all()[t1 - 1];
    // A street cell 20 to 40 cells from him.
    int hc = -1, hr = -1;
    for (int rad = 20; rad <= 40 && hc < 0; ++rad)
        for (int dx = -rad; dx <= rad && hc < 0; ++dx) {
            const int c = tgt.fine_col + dx, r = tgt.fine_row + rad;
            if (c >= 0 && r >= 0 && w->movement().walkable(c, r)) { hc = c; hr = r; }
        }
    EXPECT(hc >= 0);
    if (hc < 0) return;
    const std::size_t att = s31_hunter(*w, 0, t1, hc, hr);
    EXPECT(att < w->entities().all().size());
    if (att >= w->entities().all().size()) return;
    s31_kill(*w, att, t1);
    // S32: 6 ticks, 3 person updates (Person_Tick 0x4C3DD0 on 0x663EF0's heavy phase).
    for (int t = 0; t < 6; ++t) w->advance(w->scheduler().tick_seconds());
    const Order* o = s31_live_kill(*w, att);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT_EQ(static_cast<int>(o->phase()), static_cast<int>(goc::core::kOrderPhaseKillSearch));
    EXPECT_EQ(o->area.count(), 1);
    int bc = -1, br = -1;
    for (int r = 0; r < o->area.h && bc < 0; ++r)
        for (int c = 0; c < o->area.w && bc < 0; ++c)
            if (o->area.test(c, r)) { bc = c; br = r; }
    std::printf("  hunter (%d,%d) -> bar (%d,%d); man (%d,%d)\n", hc, hr, bc, br, tgt.fine_col,
                tgt.fine_row);
    EXPECT(s31_bar(*w, bc, br));
    const double d0 = s31_cells(hc, hr, bc, br);
    for (int t = 0; t < 400; ++t) w->advance(w->scheduler().tick_seconds());
    o = s31_live_kill(*w, att);
    EXPECT(o != nullptr);
    const Entity& h = w->entities().all()[att];
    const double d1 = s31_cells(h.fine_col, h.fine_row, bc, br);
    std::printf("  after 400 ticks: %.1f cells from the bar (was %.1f), phase %d\n", d1, d0,
                o ? static_cast<int>(o->phase()) : -1);
    EXPECT(d1 < d0);
}

namespace {

// the ask set-up: an indoor gang man not in an HQ, a bar at least 17 cells off with
// the hunter (a class-29 of another gang, intelligence 0 so 0x60B2D0 moves the point by
// nothing and 0x60B950 starts at his own cell) on its door cell.
struct AskSetup {
    std::uint32_t t1 = 0;
    std::size_t hunter = 0;
    int bar_c = -1, bar_r = -1;
    int start_c = -1, start_r = -1;   // the hunter's door cell
    bool ok = false;
};

AskSetup s31_ask_setup(World& w, int skill) {
    AskSetup a;
    w.scheduler().set_speed_level(0);
    w.advance(w.scheduler().tick_seconds());
    const auto bars = s31_bars(w);
    // g1's accountant (Scene1 keeps him in the HQ, where 0x4E1F00 never gives his cell), set
    // down in a type-3 business that is not a bar, with a door and a bar 17+ cells off.
    a.t1 = s31_indoor_man(w, 1, 26, true);
    if (a.t1 == 0) return a;
    const int W = static_cast<int>(w.grid()->fine_width());
    const int H = static_cast<int>(w.grid()->fine_height());
    int xc = -1, xr = -1;
    for (int r = 0; r < H && a.bar_c < 0; ++r)
        for (int c = 0; c < W && a.bar_c < 0; ++c) {
            const Cell* m = s31_master(w, c, r);
            if (!m || m->type != 3 || s31_bar(w, c, r) || s31_hq(w, c, r) ||
                w.movement().walkable(c, r))
                continue;
            int tdc = 0, tdr = 0;
            if (!s31_door(w, c, r, tdc, tdr)) continue;
            for (const auto& [bc, br] : bars) {
                int dc = 0, dr = 0;
                if (s31_cells(bc, br, c, r) < 17.0 || !s31_door(w, bc, br, dc, dr)) continue;
                if (s31_cells(dc, dr, c, r) < 17.0) continue;
                xc = c;
                xr = r;
                a.bar_c = bc;
                a.bar_r = br;
                a.start_c = dc;
                a.start_r = dr;
                break;
            }
        }
    if (a.bar_c < 0) return a;
    {
        Entity& tgt = s31_people(w)[a.t1 - 1];
        w.orders().clear(a.t1 - 1);
        w.movement().cancel_goto(a.t1 - 1);
        tgt.fine_col = static_cast<std::uint16_t>(xc);
        tgt.fine_row = static_cast<std::uint16_t>(xr);
        tgt.sub_x = tgt.sub_y = 48;
    }
    a.hunter = s31_hunter(w, 0, a.t1, a.start_c, a.start_r);
    if (a.hunter >= w.entities().all().size()) return a;
    Entity& h = s31_people(w)[a.hunter];
    h.intelligence = 0;
    h.intimidation = static_cast<std::uint8_t>(skill);
    a.ok = true;
    return a;
}

// A free class-29 of the reserve (minted at a site, gang -1), moved onto the man's cell.
std::size_t s31_free_hood_at(World& w, std::uint32_t t1) {
    auto& all = s31_people(w);
    const Entity& tgt = all[t1 - 1];
    for (std::size_t i = 0; i < all.size(); ++i) {
        Entity& e = all[i];
        if (e.kind != EntityKind::Person || !e.alive || !e.on_map() || e.gang >= 0 ||
            e.raw_tag != 29 || e.source_section != 0xFE)
            continue;
        w.orders().clear(i);
        w.movement().cancel_goto(i);
        e.fine_col = tgt.fine_col;
        e.fine_row = tgt.fine_row;
        e.sub_x = e.sub_y = 48;
        return i;
    }
    return all.size();
}

}  // namespace

// The ask 0x4E1F00 at a bar. A free class-29 (faction 15) in the man's cell whose
// resistance toward the man's gang exceeds that toward the asker's by 255 gives v = skill
// + 255 / 8 = 40 + 31 = 71 >= 48, and the man is not in an HQ: 2, his cell, phase 2.
GOC_TEST(s31_sim10_a_free_hood_with_the_man_gives_the_lead) {
    if (!s31_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s31_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    w->debug_run_weekly_population();   // the supply's free hoods
    const AskSetup a = s31_ask_setup(*w, 40);
    EXPECT(a.ok);
    if (!a.ok) return;
    const std::size_t occ = s31_free_hood_at(*w, a.t1);
    EXPECT(occ < w->entities().all().size());
    if (occ >= w->entities().all().size()) return;
    Entity& o_ = s31_people(*w)[occ];
    const int tg = w->entities().all()[a.t1 - 1].gang;
    const int hg = w->entities().all()[a.hunter].gang;
    o_.attitude_hostility[static_cast<std::size_t>(tg)] = 255;
    o_.attitude_fear[static_cast<std::size_t>(tg)] = 0;
    o_.attitude_hostility[static_cast<std::size_t>(hg)] = 0;
    o_.attitude_fear[static_cast<std::size_t>(hg)] = 255;
    s31_kill(*w, a.hunter, a.t1);
    int lead_tick = -1, bars_at_lead = -1;
    for (int t = 0; t < 300 && lead_tick < 0; ++t) {
        w->advance(w->scheduler().tick_seconds());
        const Order* o = s31_live_kill(*w, a.hunter);
        if (!o) break;
        if (o->phase() == 2) {
            lead_tick = t;
            bars_at_lead = o->area.count();
        }
    }
    std::printf("  lead at tick %d after %d bar(s)\n", lead_tick, bars_at_lead);
    EXPECT(lead_tick >= 0);
    EXPECT_EQ(bars_at_lead, 1);
}

// With no lead (an asker of Intimidation 0: v <= 31 for any occupant) the ask
// gives 0 or 1, and the goal walks on to the next bar not yet picked, still searching.
GOC_TEST(s31_sim10_no_lead_moves_on_to_the_next_bar) {
    if (!s31_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s31_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const AskSetup a = s31_ask_setup(*w, 0);
    EXPECT(a.ok);
    if (!a.ok) return;
    s31_kill(*w, a.hunter, a.t1);
    int picked = 0;
    const Order* o = nullptr;
    for (int t = 0; t < 120 && picked < 2; ++t) {
        w->advance(w->scheduler().tick_seconds());
        o = s31_live_kill(*w, a.hunter);
        if (!o) break;
        picked = o->area.count();
    }
    EXPECT(o != nullptr);
    EXPECT_EQ(picked, 2);
    if (o) EXPECT_EQ(static_cast<int>(o->phase()), static_cast<int>(goc::core::kOrderPhaseKillSearch));
}

// 0x60B950 / 0x60BA00 with every bar already picked: the spiral finds none, the
// bitmap had bits (0x4125C0), so it is cleared (0x411F40) and the spiral runs again: one
// bit, the nearest bar to the hunter.
GOC_TEST(s31_sim10_every_bar_picked_clears_the_bitmap) {
    if (!s31_install_present()) { std::printf("  (skipped: no install)\n"); return; }
    auto w = s31_scene1();
    EXPECT(w.has_value());
    if (!w) return;
    const AskSetup a = s31_ask_setup(*w, 0);
    EXPECT(a.ok);
    if (!a.ok) return;
    Order base;
    base.area.resize(200, 160);
    for (const auto& [c, r] : s31_bars(*w)) base.area.set(c, r);
    s31_kill(*w, a.hunter, a.t1, &base);
    // S32: 4 ticks, 2 person updates (Person_Tick 0x4C3DD0 on 0x663EF0's heavy phase).
    for (int t = 0; t < 4; ++t) w->advance(w->scheduler().tick_seconds());
    const Order* o = s31_live_kill(*w, a.hunter);
    EXPECT(o != nullptr);
    if (!o) return;
    EXPECT_EQ(o->area.count(), 1);
    int bc = -1, br = -1;
    for (int r = 0; r < o->area.h && bc < 0; ++r)
        for (int c = 0; c < o->area.w && bc < 0; ++c)
            if (o->area.test(c, r)) { bc = c; br = r; }
    // The nearest bar cell to him (Chebyshev rings, as 0x60AD60 walks them).
    int best = 1 << 30;
    for (const auto& [c, r] : s31_bars(*w))
        best = std::min(best, std::max(std::abs(c - a.start_c), std::abs(r - a.start_r)));
    const int ring = std::max(std::abs(bc - a.start_c), std::abs(br - a.start_r));
    std::printf("  picked (%d,%d), ring %d (nearest ring %d)\n", bc, br, ring, best);
    EXPECT_EQ(ring, best);
}
