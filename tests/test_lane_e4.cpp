// (wave 45, 2026-11-26): BURNING-STRIKE - a strike on a burning man ends him ('s
// read, E4). Every person Die takes a live or a burning man: the gate
// `state & 0x38000000` is 0 or 0x20000000 (class 31 0x496FF0 L108-L110, class 28 0x4C7700
// L74-L75, the hood 0x4C0150 L28-L29, the base 0x5DB940 L47-L48). The strike 0x4E0220 calls its
// target's vt+0x30 with no test of its own (@0x4E0288), so a burning head struck by a Kill at its
// strike phase dies there and his first live man takes his order and team (0x4C8450). The Kill
// exec's phase 1 (0x4D6E40 L294-L316) ends the order over a target whose state is set, and files
// Msg_OrderFailed (0x40818E) unless that state is the dead 0x10000000 or the falling 0x08000000:
// a burning target fails the order, it does not complete it.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <vector>

#include "core/combat/choreo.h"
#include "core/rng/rng.h"
#include "core/sim/world.h"
#include "data/codec/dat_codec.h"
#include "data/xtx/combat_tables.h"
#include "data/xtx/xtx_tables.h"
#include "test_framework.h"

namespace fs = std::filesystem;
using goc::core::Entity;
using goc::core::EntityKind;
using goc::core::Order;
using goc::core::OrderKind;
using goc::core::World;

namespace {

bool e4_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct E4Ctx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<E4Ctx> e4_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<E4Ctx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

const Order* e4_current(const World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}

// A staged crew (as the pins): a tag-28 head (class 28, not his gang's boss) on a street
// cell with a crew-3 Kill on a far rival hood, and a squad of three men of his gang on his cell.
struct E4Crew {
    std::size_t head = SIZE_MAX;
    std::size_t target = SIZE_MAX;
    std::vector<std::uint32_t> party;
};

E4Crew e4_stage_crew(World& w) {
    E4Crew c;
    auto& all = w.entities_mutable().all_mutable();
    auto& mv = w.movement();
    for (std::size_t i = 0; i < all.size() && c.head == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 28 &&
            p.type_index == 28 && p.gang >= 0 && p.gang < 4 && p.squad.empty() &&
            p.squad_leader1 == 0 && mv.walkable(p.fine_col, p.fine_row) &&
            w.designated_boss_index1(static_cast<std::size_t>(p.gang)) != i + 1)
            c.head = i;
    }
    if (c.head == SIZE_MAX) return c;
    const int hg = all[c.head].gang;
    for (std::size_t i = 0; i < all.size() && c.target == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.gang != hg)
            c.target = i;
    }
    for (std::size_t i = 0; i < all.size() && c.party.size() < 3; ++i) {
        const Entity& p = all[i];
        if (i == c.head || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (p.gang != hg || (p.raw_tag != 29 && p.raw_tag != 28) || p.type_index == 31) continue;
        if (!p.squad.empty() || p.squad_leader1 != 0) continue;
        if (w.designated_boss_index1(static_cast<std::size_t>(hg)) == i + 1) continue;
        c.party.push_back(static_cast<std::uint32_t>(i) + 1);
    }
    if (c.target == SIZE_MAX || c.party.size() != 3) return c;
    for (const std::uint32_t m1 : c.party) {
        w.orders().clear(m1 - 1);
        all[m1 - 1].fine_col = all[c.head].fine_col;
        all[m1 - 1].fine_row = all[c.head].fine_row;
        all[m1 - 1].weapon = 9;   // armed: 0x4D6E40 phase 0 keeps a Kill
    }
    all[c.head].weapon = 9;
    Order o;
    o.kind = OrderKind::KillPerson;
    o.crew = 3;
    o.target_index1 = static_cast<std::uint32_t>(c.target) + 1;
    o.target_id = all[c.target].id;
    w.orders().clear(c.head);
    w.orders().assign(c.head, o);
    w.orders().form_squad(c.head, c.party, w.entities_mutable());
    return c;
}

// Sets `who` on fire on his street cell and keeps him standing with the timer at 0, so his run
// cannot end by itself inside a few order ticks (0x5D2740 case 9 dies at timer >= 100).
bool e4_set_burning(World& w, Entity& who) {
    goc::core::BurnEnv be;
    be.grid = w.grid();
    goc::core::DefaultRng rng(0xE4u);
    if (!goc::core::set_on_fire(who, be, rng) || !who.burning) return false;
    who.burn_timer = 0;
    who.burn_dx = 0;
    who.burn_dy = 0;
    return true;
}

// Moves `who` onto the street cell of the first live person standing on one (the outdoor branch
// of 0x5DC080 needs no door).
bool e4_to_street(World& w, Entity& who) {
    for (const Entity& p : w.entities().all()) {
        if (&p == &who || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (!w.movement().walkable(p.fine_col, p.fine_row)) continue;
        who.fine_col = p.fine_col;
        who.fine_row = p.fine_row;
        return true;
    }
    return false;
}

// A man of `gang` (tag 29, free of any squad) other than `skip`, moved onto `at`'s cell, armed.
std::size_t e4_pick_hunter(World& w, int gang, std::size_t skip, const Entity& at) {
    auto& all = w.entities_mutable().all_mutable();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const Entity& p = all[i];
        if (i == skip || p.kind != EntityKind::Person || !p.alive || !p.on_map()) continue;
        if (p.raw_tag != 29 || p.gang != gang || !p.squad.empty() || p.squad_leader1 != 0)
            continue;
        all[i].fine_col = at.fine_col;
        all[i].fine_row = at.fine_row;
        all[i].weapon = 9;
        return i;
    }
    return SIZE_MAX;
}

}  // namespace

// The strike on a burning head (0x4E0220 -> his vt+0x30 0x4C7700, whose gate takes 0x20000000):
// he dies at the strike, his burning is over (the Die writes 0x10000000, 0x4C7700 L338 / L361),
// and his first live man takes a copy of his order and the other two (0x4C8450, @0x497652 /
// @0x497661 in the class-31 twin). Before the port kill_strike tested `alive` only: the burning
// head was not struck, kept burning, and his team waited for the run's end.
GOC_TEST(e4_struck_burning_head_dies_and_hands_his_order_and_team_on) {
    if (!e4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = e4_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const E4Crew c = e4_stage_crew(w);
    EXPECT(c.head != SIZE_MAX && c.target != SIZE_MAX && c.party.size() == 3);
    if (c.head == SIZE_MAX || c.target == SIZE_MAX || c.party.size() != 3) return;
    w.debug_tick_orders();
    EXPECT_EQ(all[c.head].squad.size(), 3u);
    const std::size_t striker = e4_pick_hunter(w, all[c.target].gang, c.target, all[c.head]);
    EXPECT(striker != SIZE_MAX);
    if (striker == SIZE_MAX) return;
    const Order* hc = e4_current(w, c.head);
    EXPECT(hc != nullptr);
    if (!hc) return;
    const OrderKind kind = hc->kind;   // the copy 0x4C8450 makes is of this order
    EXPECT(e4_set_burning(w, all[c.head]));
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(c.head) + 1;
    k.target_id = all[c.head].id;
    k.set_phase(goc::core::kOrderPhaseKillStrike);
    w.orders().clear(striker);
    w.orders().assign(striker, k);
    int t = 0;
    for (; t < 6 && all[c.head].burning; ++t) w.debug_tick_orders();
    const std::size_t heir = c.party[0] - 1;
    const Order* ho = e4_current(w, heir);
    std::printf("  head #%zu burning %d alive %d action %u after %d order ticks (timer %u); "
                "heir #%zu order %d (want %d) target %u (want %zu), team %zu; men +0xBC %u %u\n",
                c.head, all[c.head].burning ? 1 : 0, all[c.head].alive ? 1 : 0,
                static_cast<unsigned>(all[c.head].action), t,
                static_cast<unsigned>(all[c.head].burn_timer), heir,
                ho ? static_cast<int>(ho->kind) : -1, static_cast<int>(kind),
                ho ? ho->target_index1 : 0u, c.target + 1, all[heir].squad.size(),
                all[c.party[1] - 1].head_index1, all[c.party[2] - 1].head_index1);
    // Struck, not burnt out: the run's timer is far from 100.
    EXPECT(all[c.head].burn_timer < 100);
    EXPECT(!all[c.head].burning);
    EXPECT(!all[c.head].alive);
    EXPECT_EQ(static_cast<unsigned>(all[c.head].action), 13u);   // the body
    // The team arm: the heir runs a copy of the head's order, the other two are his.
    EXPECT(all[heir].alive);
    EXPECT(ho != nullptr && ho->kind == kind && ho->target_index1 == c.target + 1);
    EXPECT_EQ(all[heir].squad_leader1, 0u);
    EXPECT_EQ(all[heir].squad.size(), 2u);
    for (std::size_t m = 1; m < c.party.size(); ++m) {
        const Entity& man = all[c.party[m] - 1];
        EXPECT_EQ(man.head_index1, static_cast<std::uint32_t>(heir) + 1);
        EXPECT_EQ(man.squad_leader1, static_cast<std::uint32_t>(heir) + 1);
    }
}

// The strike on a burning man with no squad (a hood: 0x4C0150's gate L28-L29 takes 0x20000000)
// ends him too; the strike's Kill is then done.
GOC_TEST(e4_struck_burning_hood_dies) {
    if (!e4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = e4_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && victim == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.squad.empty() && p.squad_leader1 == 0)
            victim = i;
    }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    EXPECT(e4_to_street(w, all[victim]));
    int other = -1;
    for (std::size_t i = 0; i < all.size() && other < 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang < 4 && all[i].gang != all[victim].gang)
            other = all[i].gang;
    EXPECT(other >= 0);
    if (other < 0) return;
    const std::size_t striker = e4_pick_hunter(w, other, victim, all[victim]);
    EXPECT(striker != SIZE_MAX);
    if (striker == SIZE_MAX) return;
    w.orders().clear(victim);
    EXPECT(e4_set_burning(w, all[victim]));
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    k.target_id = all[victim].id;
    k.set_phase(goc::core::kOrderPhaseKillStrike);
    w.orders().clear(striker);
    w.orders().assign(striker, k);
    w.debug_tick_orders();
    const Order* so = e4_current(w, striker);
    std::printf("  victim #%zu burning %d alive %d action %u; striker #%zu order %d\n", victim,
                all[victim].burning ? 1 : 0, all[victim].alive ? 1 : 0,
                static_cast<unsigned>(all[victim].action), striker,
                so ? static_cast<int>(so->kind) : -1);
    EXPECT(!all[victim].burning);
    EXPECT(!all[victim].alive);
    EXPECT_EQ(static_cast<unsigned>(all[victim].action), 13u);
    EXPECT(so == nullptr || so->kind != OrderKind::KillPerson);   // the Kill is over
}

// A Kill on a man who is burning (0x4D6E40 phase 1, L294-L316): the order ends with
// Msg_OrderFailed (the state 0x20000000 is neither the dead 0x10000000 nor the falling
// 0x08000000), not as a completion over a body. Before the port the recode's `!alive` arm
// completed it with no feedback.
GOC_TEST(e4_kill_on_a_burning_target_fails) {
    if (!e4_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = e4_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    std::size_t victim = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && victim == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (p.kind == EntityKind::Person && p.alive && p.on_map() && p.raw_tag == 29 &&
            p.gang >= 0 && p.gang < 4 && p.squad.empty() && p.squad_leader1 == 0)
            victim = i;
    }
    EXPECT(victim != SIZE_MAX);
    if (victim == SIZE_MAX) return;
    EXPECT(e4_to_street(w, all[victim]));
    int other = -1;
    for (std::size_t i = 0; i < all.size() && other < 0; ++i)
        if (all[i].kind == EntityKind::Person && all[i].alive && all[i].raw_tag == 29 &&
            all[i].gang >= 0 && all[i].gang < 4 && all[i].gang != all[victim].gang)
            other = all[i].gang;
    EXPECT(other >= 0);
    if (other < 0) return;
    const std::size_t hunter = e4_pick_hunter(w, other, victim, all[victim]);
    EXPECT(hunter != SIZE_MAX);
    if (hunter == SIZE_MAX) return;
    w.orders().clear(victim);
    EXPECT(e4_set_burning(w, all[victim]));
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(victim) + 1;
    k.target_id = all[victim].id;
    w.orders().clear(hunter);
    w.orders().assign(hunter, k);
    w.debug_tick_orders();
    bool failed = false;
    for (const auto& f : w.orders().feedback())
        if (f.entity_index == hunter && f.kind == OrderKind::KillPerson &&
            f.reason == goc::core::kRefusalNone)
            failed = true;
    const Order* ho = e4_current(w, hunter);
    std::printf("  victim #%zu burning %d; hunter #%zu order %d, Msg_OrderFailed %d\n", victim,
                all[victim].burning ? 1 : 0, hunter, ho ? static_cast<int>(ho->kind) : -1,
                failed ? 1 : 0);
    EXPECT(all[victim].burning);   // nobody struck him: still running
    EXPECT(ho == nullptr || ho->kind != OrderKind::KillPerson);   // the order is over
    EXPECT(failed);
}
