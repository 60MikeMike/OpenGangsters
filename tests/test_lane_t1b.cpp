// (wave 44, 2026-11-26): SQUAD-HEAD-FALL - every death of a class-28 / 31 head with a
// squad runs his vt+0x30 team arm, not only the entry's ('s follow-up).
// The head's vt+0x30 (class 31 0x496FF0 via vtable 0x77E848, class 28 0x4C7700 via 0x77EF60)
// is his Die: the street fire calls it when the roll kills (0x516A70 @0x517328), the strike
// 0x4E0220 on its target (@0x4E0288), the burning run at its end (0x5D2740 case 9, @0x5D4D65 /
// @0x5D4DA8 / @0x5D4DB4; 0x496FF0's gate takes the burning state 0x20000000), the street
// bomb's walk (0x722610 @0x722710) and a set-on-fire with no door (0x5DC080 @0x5DC203). In
// each, his first live +0x114 man takes a copy of his order (0x4C8450) and the rest of the
// team (+0xBC := the new head). A burning head keeps his order: 0x5DC080 pushes goal 9 over his
// +0x54 order (L38-L48), so the hand-over at the run's end still has it to copy.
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

bool t1b_install() {
    std::error_code ec;
    return fs::is_directory(fs::path(GOC_GAME_ROOT) / "Scenarios", ec);
}

struct T1bCtx {
    World w;
    std::optional<goc::data::HitDamageTables> combat;
    std::optional<goc::data::CrimeTable> crime;
};

// Heap-allocated: the World holds raw pointers into the table members.
std::unique_ptr<T1bCtx> t1b_scene1() {
    std::ifstream f(fs::path(GOC_GAME_ROOT) / "Scenarios" / "Scene1.dat", std::ios::binary);
    if (!f) return nullptr;
    goc::data::Bytes raw{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    goc::data::Bytes decomp = goc::data::decompress(raw);
    std::vector<goc::data::Section> secs;
    goc::data::parse_sections(decomp, secs);
    auto ctx = std::make_unique<T1bCtx>();
    const std::string dd = (fs::path(GOC_GAME_ROOT) / "Data").string();
    ctx->combat = goc::data::HitDamageTables::load_from_dir(dd);
    ctx->crime = goc::data::CrimeTable::load_from_dir(dd);
    if (ctx->combat) ctx->w.set_combat_tables(&*ctx->combat);
    if (ctx->crime) ctx->w.set_crime_table(&*ctx->crime);
    if (!ctx->w.load(secs)) return nullptr;
    return ctx;
}

const Order* t1b_current(const World& w, std::size_t i) {
    const auto* q = w.orders().queue(i);
    return q ? q->current() : nullptr;
}

// A staged crew: a tag-28 head (class 28, not his gang's boss) standing on a street cell with
// a crew-3 Kill on a far rival hood, and a squad of three men of his gang on his cell.
struct T1bCrew {
    std::size_t head = SIZE_MAX;
    std::size_t target = SIZE_MAX;
    std::vector<std::uint32_t> party;
};

T1bCrew t1b_stage_crew(World& w) {
    T1bCrew c;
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

// The team arm's marks on the heir (the first live man) and the other two.
// `kind`: the head's current order when he fell (the crew Kill, or the Assault his exec turned it
// into: an unarmed hunter's 0x4D6E40 phase 0).
void t1b_expect_handed_over(const World& w, const T1bCrew& c, OrderKind kind) {
    const auto& all = w.entities().all();
    const std::size_t heir = c.party[0] - 1;
    const Order* ho = t1b_current(w, heir);
    std::printf("  heir #%zu: order %d (want %d) target %u (want %zu), member of %u, team %zu; "
                "men +0xBC %u %u\n",
                heir, ho ? static_cast<int>(ho->kind) : -1, static_cast<int>(kind),
                ho ? ho->target_index1 : 0u, c.target + 1,
                all[heir].squad_leader1, all[heir].squad.size(),
                all[c.party[1] - 1].head_index1, all[c.party[2] - 1].head_index1);
    EXPECT(all[heir].alive);
    // 0x4C8450: the heir runs a copy of the fallen head's order himself.
    EXPECT(ho != nullptr && ho->kind == kind && ho->target_index1 == c.target + 1);
    EXPECT_EQ(all[heir].squad_leader1, 0u);
    // @0x497652 / @0x497661: the other men join the heir's +0x114 with +0xBC := the heir.
    EXPECT_EQ(all[heir].squad.size(), 2u);
    for (std::size_t k = 1; k < c.party.size(); ++k) {
        const Entity& m = all[c.party[k] - 1];
        EXPECT_EQ(m.head_index1, static_cast<std::uint32_t>(heir) + 1);
        EXPECT_EQ(m.squad_leader1, static_cast<std::uint32_t>(heir) + 1);
        EXPECT(std::find(all[heir].squad.begin(), all[heir].squad.end(), c.party[k]) !=
               all[heir].squad.end());
    }
}

}  // namespace

// The strike (0x4E0220 runs its target's vt+0x30, @0x4E0288). A rival gangster holds a Kill on
// the head at the strike phase (kOrderPhaseKillStrike, retail's phase 4): his next exec strikes
// the head wherever he stands. Retail: the head's 0x4C7700 gives his first live man a copy of
// his order and the other two. Before the port only the entry handed a team on: the men stayed
// members of a dead head and dropped their copies at their next tick.
GOC_TEST(t1b_struck_head_hands_his_order_and_team_to_his_first_live_man) {
    if (!t1b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = t1b_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const T1bCrew c = t1b_stage_crew(w);
    EXPECT(c.head != SIZE_MAX && c.target != SIZE_MAX && c.party.size() == 3);
    if (c.head == SIZE_MAX || c.target == SIZE_MAX || c.party.size() != 3) return;
    EXPECT_EQ(all[c.head].squad.size(), 3u);
    // The striker: a man of the target's gang, on the head's cell.
    std::size_t striker = SIZE_MAX;
    for (std::size_t i = 0; i < all.size() && striker == SIZE_MAX; ++i) {
        const Entity& p = all[i];
        if (i != c.target && p.kind == EntityKind::Person && p.alive && p.on_map() &&
            p.raw_tag == 29 && p.gang == all[c.target].gang && p.squad.empty() &&
            p.squad_leader1 == 0)
            striker = i;
    }
    EXPECT(striker != SIZE_MAX);
    if (striker == SIZE_MAX) return;
    all[striker].fine_col = all[c.head].fine_col;
    all[striker].fine_row = all[c.head].fine_row;
    all[striker].weapon = 9;
    Order k;
    k.kind = OrderKind::KillPerson;
    k.target_index1 = static_cast<std::uint32_t>(c.head) + 1;
    k.target_id = all[c.head].id;
    k.set_phase(goc::core::kOrderPhaseKillStrike);
    w.orders().clear(striker);
    w.orders().assign(striker, k);
    const Order* hc = t1b_current(w, c.head);
    EXPECT(hc != nullptr);
    if (!hc) return;
    const OrderKind kind = hc->kind;   // the copy 0x4C8450 makes is of this order
    int t = 0;
    for (; t < 8 && all[c.head].alive; ++t) w.debug_tick_orders();
    std::printf("  head #%zu alive %d after %d order ticks (striker #%zu)\n", c.head,
                all[c.head].alive ? 1 : 0, t, striker);
    EXPECT(!all[c.head].alive);
    if (all[c.head].alive) return;
    t1b_expect_handed_over(w, c, kind);
}

// The burning run (0x5D2740 case 9): a head set on fire (0x5DC080) burns with his order kept
// under goal 9 and his men still his; his vt+0x30 at the run's end (timer >= 100) hands the order
// and the team on. Before the port the recode cleared a burning man's order and squad at the
// next order tick (alive false = dead) and his men left at theirs, so nobody took the order.
GOC_TEST(t1b_burning_head_hands_his_order_on_when_the_run_ends) {
    if (!t1b_install()) { std::printf("  (skipped: no install)\n"); return; }
    auto ctx = t1b_scene1();
    EXPECT(ctx != nullptr);
    if (!ctx) return;
    World& w = ctx->w;
    auto& all = w.entities_mutable().all_mutable();
    const T1bCrew c = t1b_stage_crew(w);
    EXPECT(c.head != SIZE_MAX && c.target != SIZE_MAX && c.party.size() == 3);
    if (c.head == SIZE_MAX || c.target == SIZE_MAX || c.party.size() != 3) return;
    w.debug_tick_orders();
    EXPECT_EQ(all[c.head].squad.size(), 3u);
    goc::core::BurnEnv be;
    be.grid = w.grid();   // a street cell: the outdoor branch (no door needed)
    goc::core::DefaultRng rng(0x7151u);
    EXPECT(goc::core::set_on_fire(all[c.head], be, rng));
    EXPECT(all[c.head].burning);
    all[c.head].burn_timer = 90;
    all[c.head].burn_dx = 0;   // stand in place: the timer, not a wall, ends the run
    all[c.head].burn_dy = 0;
    const Order* hc = t1b_current(w, c.head);
    EXPECT(hc != nullptr);
    if (!hc) return;
    const OrderKind kind = hc->kind;   // kept under goal 9; the copy is of this order
    bool kept_while_burning = true;
    int t = 0;
    for (; t < 40 && all[c.head].burning; ++t) {
        w.debug_tick_orders();
        if (all[c.head].burning) {
            const Order* o = t1b_current(w, c.head);
            if (!o || o->kind != kind || all[c.head].squad.size() != 3)
                kept_while_burning = false;
        }
    }
    std::printf("  head #%zu burning %d alive %d after %d order ticks; kept while burning %d\n",
                c.head, all[c.head].burning ? 1 : 0, all[c.head].alive ? 1 : 0, t,
                kept_while_burning ? 1 : 0);
    EXPECT(!all[c.head].burning);
    EXPECT(!all[c.head].alive);
    EXPECT(kept_while_burning);   // 0x5DC080 keeps +0x54 under goal 9
    t1b_expect_handed_over(w, c, kind);
}
